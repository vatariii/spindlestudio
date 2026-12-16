// SPDX-License-Identifier: GPL-2.0-or-later
//
// Stage 3 QA for Studio alerts with the owner's real alert pack (given by the
// QA script, read only; skipped when absent). Runs in the isolated QA config:
// a sanitized copy of the owner's imported collection (its held Twitch Alerts
// page keeps only its host and path, so it is recognised but never loaded) or,
// without one, an inert stand-in. Plays a private audition and TEST alerts on
// a QA program scene while recording it, so the QA script can check from the
// recording that the audition never reached the program and that picture and
// sound start together. Then exercises the queue with events run through the
// same intake as live ones (marked TEST): gift dedup, storms, thresholds,
// pause, clear, replay, skip, holding while off program, cut short.
// No request is made and nothing is sent anywhere.
#include "qa/QaRunner.hpp"

#include "alerts/AlertEngine.hpp"
#include "app/Studio.hpp"
#include "core/JsonStore.hpp"
#include "engine/BroadcastEngine.hpp"
#include "events/EventBus.hpp"
#include "events/TestEvents.hpp"
#include "ui/MainWindow.hpp"
#include "ui/alerts/AlertsPage.hpp"

#include <QCheckBox>
#include <QDir>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>

namespace spindle::qa {

using namespace engine;

namespace {

const QString kAlertsCopy = QStringLiteral("QA Alerts Copy");

struct Steps : std::enable_shared_from_this<Steps> {
	QVector<std::function<void(std::function<void()>)>> list;
	std::function<void()> done;
	int index = 0;
	void then(std::function<void(std::function<void()>)> s) { list.append(std::move(s)); }
	void run()
	{
		if (index >= list.size()) {
			if (done)
				done();
			return;
		}
		auto s = list.at(index++);
		auto self = shared_from_this();
		s([self]() { QTimer::singleShot(0, [self]() { self->run(); }); });
	}
};

QString compactJson(const QJsonObject &o)
{
	return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

QJsonObject parse(const QString &json)
{
	return QJsonDocument::fromJson(json.toUtf8()).object();
}

struct Diff {
	double changed = -1; // share of sampled pixels that differ clearly
	double fill = -1;    // changed share inside the changed pixels' bounding box
};

Diff diff(const QImage &a, const QImage &b)
{
	Diff out;
	if (a.isNull() || b.isNull() || a.size() != b.size())
		return out;
	int changed = 0, n = 0;
	int minX = a.width(), minY = a.height(), maxX = -1, maxY = -1;
	for (int y = 0; y < a.height(); y += 2)
		for (int x = 0; x < a.width(); x += 2) {
			const QRgb pa = a.pixel(x, y), pb = b.pixel(x, y);
			++n;
			if (qAbs(qRed(pa) - qRed(pb)) > 28 || qAbs(qGreen(pa) - qGreen(pb)) > 28 ||
			    qAbs(qBlue(pa) - qBlue(pb)) > 28) {
				++changed;
				minX = std::min(minX, x);
				minY = std::min(minY, y);
				maxX = std::max(maxX, x);
				maxY = std::max(maxY, y);
			}
		}
	out.changed = n ? double(changed) / n : -1;
	if (maxX >= 0) {
		const double boxSamples = double((maxX - minX) / 2 + 1) * double((maxY - minY) / 2 + 1);
		out.fill = boxSamples > 0 ? changed / boxSamples : -1;
	}
	return out;
}

double round4(double v)
{
	return std::round(v * 10000) / 10000;
}

events::BusEvent busEvent(const twitch::ActivityEvent &t)
{
	events::BusEvent ev;
	ev.origin = events::Origin::Test;
	ev.at = QDateTime::currentDateTimeUtc();
	ev.twitch = t;
	ev.kind = events::kindOf(t);
	return ev;
}

QString mediaStateName(MediaState s)
{
	switch (s) {
	case MediaState::None: return QStringLiteral("none");
	case MediaState::Playing: return QStringLiteral("playing");
	case MediaState::Opening: return QStringLiteral("opening");
	case MediaState::Buffering: return QStringLiteral("buffering");
	case MediaState::Paused: return QStringLiteral("paused");
	case MediaState::Stopped: return QStringLiteral("stopped");
	case MediaState::Ended: return QStringLiteral("ended");
	case MediaState::Error: return QStringLiteral("error");
	}
	return QString();
}

} // namespace

void QaRunner::stepAlerts()
{
	m_watchdog.start(300000);
	alerts::AlertEngine *ae = alerts::AlertEngine::instance();
	BroadcastEngine *eng = m_studio->engine();
	if (!ae || !eng)
		return fail(QStringLiteral("alert engine or broadcast engine missing"));
	const QString pack = m_script.value(QStringLiteral("alertPack")).toString();
	if (pack.isEmpty() || !QFileInfo(pack).isDir())
		return skip(QStringLiteral("The owner's alert pack folder was not given to this QA run."));

	auto d = std::make_shared<QJsonObject>();
	auto problems = std::make_shared<QStringList>();
	auto expect = [problems](bool ok, const QString &what) {
		if (!ok)
			problems->append(what);
		return ok;
	};
	QString err;

	// --- collection: the owner's collection, sanitized, or a stand-in ------------------
	const QString src = m_script.value(QStringLiteral("starCollection")).toString();
	bool ownerCopy = false;
	if (!src.isEmpty() && QFileInfo::exists(src)) {
		QFile in(src);
		QJsonObject report;
		if (in.open(QIODevice::ReadOnly)) {
			const QJsonObject copy = sanitizedCollectionCopy(QJsonDocument::fromJson(in.readAll()).object(), &report, true);
			QFile out(m_studio->collectionPath(kAlertsCopy));
			if (!copy.isEmpty() && out.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
			    out.write(QJsonDocument(copy).toJson()) > 0) {
				out.close();
				ownerCopy = m_studio->openCollection(kAlertsCopy, &err);
			}
		}
		(*d)[QStringLiteral("sanitized")] = report;
	}
	(*d)[QStringLiteral("collection")] = ownerCopy ? QStringLiteral("owner collection copy (sanitized)")
						       : QStringLiteral("QA collection with a stand-in");
	if (!ownerCopy) {
		const QJsonObject standin{{QStringLiteral("url"), QStringLiteral("about:blank")},
					  {QStringLiteral("spindle_review_url"), QStringLiteral("https://dashboard.twitch.tv/widgets/alertbox")},
					  {QStringLiteral("spindle_review_host"), QStringLiteral("dashboard.twitch.tv")},
					  {QStringLiteral("width"), 800},
					  {QStringLiteral("height"), 600}};
		eng->addSource(mainSceneUuid(), QStringLiteral("browser_source"), QStringLiteral("QA Twitch Alerts stand-in"),
			       compactJson(standin), &err);
	}

	// QA scenes: a plain backdrop that shows alerts, and one without them.
	const VideoConfig &v = m_studio->settings().profile().video;
	const QString backdrop = eng->createScene(QStringLiteral("QA alerts backdrop"), &err);
	const QString offScene = eng->createScene(QStringLiteral("QA no alerts"), &err);
	if (backdrop.isEmpty() || offScene.isEmpty())
		return fail(QStringLiteral("QA scenes not created: %1").arg(err), *d);
	eng->addSource(backdrop, QStringLiteral("color_source"), QStringLiteral("QA backdrop"),
		       compactJson({{QStringLiteral("color"), double(0xFF3A2A22u)},
				    {QStringLiteral("width"), int(v.baseWidth)},
				    {QStringLiteral("height"), int(v.baseHeight)}}),
		       &err);
	eng->addSource(offScene, QStringLiteral("color_source"), QStringLiteral("QA other"),
		       compactJson({{QStringLiteral("color"), double(0xFF22303Au)},
				    {QStringLiteral("width"), int(v.baseWidth)},
				    {QStringLiteral("height"), int(v.baseHeight)}}),
		       &err);
	{
		ProfileConfig p = m_studio->settings().profile();
		p.recording.directory = QDir(m_out).filePath(QStringLiteral("recordings"));
		p.recording.format = QStringLiteral("mkv");
		QDir().mkpath(p.recording.directory);
		m_studio->updateProfile(p);
	}
	const alerts::AlertLayout originalLayout = ae->layout();

	auto steps = std::make_shared<Steps>();
	auto twitchUuid = std::make_shared<QString>();
	auto twitchScenes = std::make_shared<QStringList>();
	steps->then([=](auto next) {
		m_window->showMaximized();
		m_window->showPage(QStringLiteral("alerts"));
		after(900, next); // scan settles, audition stage is created
	});

	// --- Twitch Alerts detection, one alert system, the pack ----------------------------
	steps->then([=](auto next) {
		QString why;
		const QVector<alerts::TwitchAlertsSource> tw = ae->twitchAlerts();
		QJsonArray found;
		for (const alerts::TwitchAlertsSource &t : tw)
			found.append(QJsonObject{{QStringLiteral("name"), t.name},
						 {QStringLiteral("visibleIn"), QJsonArray::fromStringList(t.visibleScenes)},
						 {QStringLiteral("held"), t.heldForReview}});
		(*d)[QStringLiteral("twitchAlerts")] = found;
		const bool detected = tw.size() == 1 && !tw.first().visibleScenes.isEmpty() && tw.first().heldForReview;
		expect(detected, QStringLiteral("Twitch Alerts source not detected as visible and held"));
		if (!tw.isEmpty()) {
			*twitchUuid = tw.first().sourceUuid;
			*twitchScenes = tw.first().visibleScenes;
		}
		const bool on = ae->setEnabled(true, &why);
		(*d)[QStringLiteral("enableRefusedWhileTwitchAlerts")] = !on;
		expect(!on, QStringLiteral("Studio alerts turned on while Twitch Alerts was still in charge"));

		// The pack is read off the UI thread: the call itself must return at
		// once, and the result arrives later.
		auto probe = std::make_shared<QElapsedTimer>();
		probe->start();
		ae->usePack(pack, this, [=](bool used, const QString &packWhy) {
			(*d)[QStringLiteral("packScanMs")] = double(probe->elapsed());
			expect(used, QStringLiteral("pack not used: %1").arg(packWhy));
			const alerts::PackSummary sum = ae->packSummary();
			(*d)[QStringLiteral("packName")] = sum.name;
			(*d)[QStringLiteral("packMapped")] = sum.mapped;
			(*d)[QStringLiteral("packTransparent")] = sum.transparent;
			(*d)[QStringLiteral("packProblems")] = QJsonArray::fromStringList(sum.problems);
			expect(sum.mapped == 5 && sum.transparent == 5 && sum.problems.isEmpty(),
			       QStringLiteral("pack: %1 mapped, %2 transparent, problems: %3")
				       .arg(sum.mapped)
				       .arg(sum.transparent)
				       .arg(sum.problems.join(QStringLiteral(" | "))));
			QJsonObject kinds;
			for (const alerts::KindRule &r : ae->rules()) {
				const alerts::MediaInfo vi = ae->media(r.video);
				const alerts::MediaInfo ai = ae->media(r.audio);
				kinds[r.key] = QJsonObject{
					{QStringLiteral("video"), QFileInfo(r.video).fileName()},
					{QStringLiteral("codec"), vi.codec},
					{QStringLiteral("size"), QStringLiteral("%1x%2").arg(vi.width).arg(vi.height)},
					{QStringLiteral("seconds"), vi.seconds},
					{QStringLiteral("alpha"), vi.alpha},
					{QStringLiteral("audio"), QFileInfo(r.audio).fileName()},
					{QStringLiteral("audioSeconds"), ai.seconds},
					{QStringLiteral("alignment"), r.video.isEmpty() ? QString() : alerts::alignmentNote(vi, ai)},
					{QStringLiteral("enabled"), r.enabled},
				};
			}
			(*d)[QStringLiteral("kinds")] = kinds;
			after(600, [=]() {
				(*d)[QStringLiteral("shotTwitchInCharge")] = shot(m_window, QStringLiteral("alerts-twitch-in-charge"));
				next();
			});
		});
		const double callMs = double(probe->nsecsElapsed()) / 1e6;
		(*d)[QStringLiteral("packCallMs")] = callMs;
		(*d)[QStringLiteral("packBusyDuringRead")] = ae->packBusy();
		expect(callMs < 20, QStringLiteral("choosing a pack held the UI thread for %1 ms").arg(callMs, 0, 'f', 1));
		expect(ae->packBusy(), QStringLiteral("the pack was not reported as being read"));
	});

	// --- switching to Studio alerts on the collection's own scenes ----------------------
	steps->then([=](auto next) {
		QString why;
		const bool created = ae->createAlertScene(&why);
		expect(created, QStringLiteral("alerts scene not created: %1").arg(why));
		const bool switched = ae->useStudioAlerts(&why);
		expect(switched, QStringLiteral("switch to Studio alerts failed: %1").arg(why));
		for (const SceneInfo &s : eng->scenes())
			if (twitchScenes->contains(s.name))
				expect(ae->addAlertsToScene(s.uuid, &why), QStringLiteral("alerts not added to %1: %2").arg(s.name, why));
		bool twitchHidden = true;
		for (const SceneInfo &s : eng->scenes())
			for (const SceneItemInfo &it : eng->sceneItems(s.uuid))
				if (it.sourceUuid == *twitchUuid && it.visible)
					twitchHidden = false;
		const bool unloads = parse(eng->sourceSettingsJson(*twitchUuid)).value(QStringLiteral("shutdown")).toBool();
		QJsonArray layers;
		bool layersHidden = true, layersLocked = true;
		for (const SceneItemInfo &it : eng->sceneItems(ae->alertSceneUuid())) {
			layers.append(QStringLiteral("%1 (%2)").arg(it.name, it.typeId));
			layersHidden = layersHidden && !it.visible;
			layersLocked = layersLocked && it.locked;
		}
		const QStringList with = ae->scenesWithAlerts();
		(*d)[QStringLiteral("switch")] = QJsonObject{
			{QStringLiteral("twitchHidden"), twitchHidden},
			{QStringLiteral("twitchUnloads"), unloads},
			{QStringLiteral("enabled"), ae->enabled()},
			{QStringLiteral("alertsIn"), QJsonArray::fromStringList(with)},
			{QStringLiteral("layersBottomToTop"), layers},
			{QStringLiteral("layersHiddenAndLocked"), layersHidden && layersLocked},
		};
		bool inTwitchScenes = !twitchScenes->isEmpty();
		for (const QString &s : *twitchScenes)
			inTwitchScenes = inTwitchScenes && with.contains(s);
		expect(twitchHidden && unloads && ae->enabled() && inTwitchScenes && layers.size() == 3 && layersHidden &&
			       layersLocked,
		       QStringLiteral("switch to Studio alerts incomplete"));
		expect(ae->addAlertsToScene(backdrop, &why), QStringLiteral("alerts not added to the backdrop: %1").arg(why));
		eng->setCurrentScene(backdrop);
		after(1200, next);
	});

	// --- record the program from here on ----------------------------------------------
	auto recClock = std::make_shared<QElapsedTimer>();
	steps->then([=](auto next) {
		QString why;
		if (!m_studio->startRecording(&why)) {
			expect(false, QStringLiteral("recording did not start: %1").arg(why));
			return next();
		}
		waitFor([eng]() { return eng->recordingStatus().phase == OutputPhase::Active; }, 15000, [=](bool ok) {
			recClock->start();
			expect(ok, QStringLiteral("recording did not become active"));
			after(1200, next);
		});
	});

	// --- private audition: seen in the stage, never on the program --------------------------
	auto auditionFrom = std::make_shared<qint64>(-1), auditionTo = std::make_shared<qint64>(-1);
	steps->then([=](auto next) {
		auto *page = m_window->findChild<ui::AlertsPage *>();
		if (!expect(page && page->auditionWidget(), QStringLiteral("Alerts page or its audition stage missing")))
			return next();
		// The audition's sound would play on the owner's speakers; QA keeps it muted.
		for (QCheckBox *box : page->findChildren<QCheckBox *>())
			if (box->accessibleName() == QLatin1String("Play audition sound"))
				box->setChecked(false);
		// The program preview is not on screen on this page: the program side is
		// checked through the on-stream alert layers here and through the
		// recording by the QA script.
		const QImage stageBase = nativeGrab(page->auditionWidget());
		QString why;
		const bool started = page->audition(QStringLiteral("follow"), &why);
		expect(started, QStringLiteral("audition did not start: %1").arg(why));
		*auditionFrom = recClock->elapsed();
		auto maxStage = std::make_shared<double>(0);
		auto programLayerShown = std::make_shared<bool>(false), sawPlaying = std::make_shared<bool>(false);
		auto programStates = std::make_shared<QStringList>();
		auto stageResized = std::make_shared<bool>(false);
		auto sampler = new QTimer(this);
		connect(sampler, &QTimer::timeout, this, [=]() {
			const QImage now = nativeGrab(page->auditionWidget());
			*stageResized = *stageResized || now.size() != stageBase.size();
			*maxStage = std::max(*maxStage, diff(stageBase, now).changed);
			for (const SceneItemInfo &it : eng->sceneItems(ae->alertSceneUuid()))
				*programLayerShown = *programLayerShown || it.visible;
			const AlertPlayback pb = ae->stagePlayback();
			const QString st = mediaStateName(pb.video) + QLatin1Char('/') + mediaStateName(pb.audio);
			if (!programStates->contains(st))
				programStates->append(st);
			*sawPlaying = *sawPlaying || page->auditionPlaying();
		});
		sampler->start(200);
		after(1600, [=]() { (*d)[QStringLiteral("shotAudition")] = shot(m_window, QStringLiteral("alerts-audition")); });
		after(3400, [=]() {
			sampler->stop();
			sampler->deleteLater();
			page->stopAudition();
			*auditionTo = recClock->elapsed();
			(*d)[QStringLiteral("audition")] = QJsonObject{
				{QStringLiteral("played"), *sawPlaying},
				{QStringLiteral("stageChangedMax"), round4(*maxStage)},
				{QStringLiteral("stageResized"), *stageResized},
				{QStringLiteral("programLayerShown"), *programLayerShown},
				{QStringLiteral("programStageStates"), QJsonArray::fromStringList(*programStates)},
			};
			expect(!*stageResized, QStringLiteral("the audition stage changed size when it started playing"));
			expect(*sawPlaying && *maxStage > 0.01, QStringLiteral("audition did not show the clip"));
			expect(!*programLayerShown, QStringLiteral("an on-stream alert layer showed during the audition"));
			next();
		});
	});

	// --- a TEST alert on the program: picture, transparency, sound, alignment ---------------------
	auto testAt = std::make_shared<qint64>(-1);
	steps->then([=](auto next) {
		alerts::AlertLayout l = originalLayout;
		l.caption = false; // the recording measures when the clip itself appears
		ae->setLayout(l);
		m_window->showPage(QStringLiteral("broadcast"));
		after(1200, [=]() {
			const QImage programBase = previewGrab();
			QString why;
			const quint64 historyBefore = ae->history().isEmpty() ? 0 : ae->history().first().id;
			QString soundUuid;
			for (const SceneItemInfo &it : eng->sceneItems(ae->alertSceneUuid()))
				if (it.name == QLatin1String("Alert sound"))
					soundUuid = it.sourceUuid;
			// The user's mixer fader for the alert sound; an alert must leave it alone.
			constexpr float kUserFaderDb = -3.0f;
			eng->setVolumeDb(soundUuid, kUserFaderDb);
			const bool queued = ae->playTestOnProgram(QStringLiteral("follow"), &why);
			expect(queued, QStringLiteral("test alert not queued: %1").arg(why));
			*testAt = recClock->elapsed();
			auto skew = std::make_shared<QVector<qint64>>();
			auto peak = std::make_shared<float>(-INFINITY);
			auto best = std::make_shared<Diff>();
			auto clock = std::make_shared<QElapsedTimer>();
			clock->start();
			auto sampler = new QTimer(this);
			connect(sampler, &QTimer::timeout, this, [=]() {
				const AlertPlayback pb = ae->stagePlayback();
				if (pb.video == MediaState::Playing && pb.audio == MediaState::Playing && pb.videoMs > 300 &&
				    pb.audioMs > 300)
					skew->append(pb.videoMs - pb.audioMs);
				const AudioLevels lv = eng->audioLevels(soundUuid);
				for (int c = 0; c < std::min(lv.channels, 2); ++c)
					*peak = std::max(*peak, lv.peakDb[c]);
			});
			sampler->start(40);
			after(2600, [=]() {
				const Diff dd = diff(programBase, previewGrab());
				*best = dd;
				(*d)[QStringLiteral("shotProgram")] = shot(m_window, QStringLiteral("alerts-program"));
			});
			waitFor(
				[ae, historyBefore]() {
					return !ae->hasCurrent() && ae->pending().isEmpty() && !ae->history().isEmpty() &&
					       ae->history().first().id != historyBefore;
				},
				20000, [=](bool finished) {
					sampler->stop();
					sampler->deleteLater();
					const alerts::AlertItem h = finished ? ae->history().first() : alerts::AlertItem();
					QVector<qint64> s = *skew;
					std::sort(s.begin(), s.end());
					const qint64 median = s.isEmpty() ? 0 : s.at(s.size() / 2);
					const qint64 worst = s.isEmpty() ? 0 : std::max(qAbs(s.first()), qAbs(s.last()));
					bool hidden = true;
					QString pictureUuid, soundUuid;
					for (const SceneItemInfo &it : eng->sceneItems(ae->alertSceneUuid())) {
						hidden = hidden && !it.visible;
						if (it.name == QLatin1String("Alert picture"))
							pictureUuid = it.sourceUuid;
						else if (it.name == QLatin1String("Alert sound"))
							soundUuid = it.sourceUuid;
					}
					// The silent picture layer stays out of the mixer; the sound layer is in it.
					bool mixerPicture = false, mixerSound = false;
					float faderDb = -999.0f;
					for (const AudioChannelInfo &ch : eng->audioChannels()) {
						mixerPicture = mixerPicture || (!pictureUuid.isEmpty() && ch.sourceUuid == pictureUuid);
						if (!soundUuid.isEmpty() && ch.sourceUuid == soundUuid) {
							mixerSound = true;
							faderDb = ch.volumeDb;
						}
					}
					const int listedFilters = int(eng->filters(soundUuid).size());
					eng->setVolumeDb(soundUuid, 0.0f);
					(*d)[QStringLiteral("programAlert")] = QJsonObject{
						{QStringLiteral("status"), alerts::statusLabel(h.status)},
						{QStringLiteral("note"), h.note},
						{QStringLiteral("test"), h.test},
						{QStringLiteral("playedMs"), double(clock->elapsed())},
						{QStringLiteral("programChanged"), round4(best->changed)},
						{QStringLiteral("changedBoxFill"), round4(best->fill)},
						{QStringLiteral("soundPeakDb"), std::isfinite(*peak) ? double(*peak) : -999.0},
						{QStringLiteral("mediaSkewSamples"), int(s.size())},
						{QStringLiteral("mediaSkewMedianMs"), double(median)},
						{QStringLiteral("mediaSkewWorstMs"), double(worst)},
						{QStringLiteral("layersHiddenAfter"), hidden},
						{QStringLiteral("mixerListsPicture"), mixerPicture},
						{QStringLiteral("mixerListsSound"), mixerSound},
						{QStringLiteral("userFaderDbAfter"), std::round(faderDb * 10.0) / 10.0},
						{QStringLiteral("soundFiltersListed"), listedFilters},
					};
					expect(finished && h.status == alerts::AlertStatus::Played && h.test && h.note.isEmpty(),
					       QStringLiteral("test alert did not play to the end (%1: %2)")
						       .arg(alerts::statusLabel(h.status), h.note));
					expect(best->changed > 0.004, QStringLiteral("the alert did not show on the program"));
					expect(best->fill > 0 && best->fill < 0.9,
					       QStringLiteral("the alert covered its whole box: transparency lost"));
					expect(std::isfinite(*peak) && *peak > -50.0f, QStringLiteral("no alert sound on the program"));
					expect(s.size() >= 10 && worst <= 120, QStringLiteral("picture and sound drifted apart"));
					expect(hidden, QStringLiteral("alert layers still visible after the alert"));
					expect(mixerSound && !mixerPicture,
					       QStringLiteral("the mixer should list the alert sound and not the silent alert picture"));
					expect(std::abs(faderDb - kUserFaderDb) < 0.1f,
					       QStringLiteral("the alert changed the user's mixer fader (%1 dB)").arg(faderDb));
					expect(listedFilters == 0,
					       QStringLiteral("Studio's alert level filter shows in the filter list"));
					next();
				});
		});
	});

	// --- a captioned alert, then Skip ---------------------------------------------------
	steps->then([=](auto next) {
		ae->setLayout(originalLayout);
		after(900, [=]() {
			QString why;
			expect(ae->playTestOnProgram(QStringLiteral("bits"), &why), QStringLiteral("bits test not queued: %1").arg(why));
			waitFor([ae]() { return ae->hasCurrent(); }, 5000, [=](bool started) {
				expect(started, QStringLiteral("bits test did not start"));
				after(1900, [=]() {
					(*d)[QStringLiteral("shotCaption")] = shot(m_window, QStringLiteral("alerts-program-caption"));
					ae->skip();
					after(400, [=]() {
						const alerts::AlertItem h = ae->history().isEmpty() ? alerts::AlertItem() : ae->history().first();
						bool hidden = true;
						for (const SceneItemInfo &it : eng->sceneItems(ae->alertSceneUuid()))
							hidden = hidden && !it.visible;
						(*d)[QStringLiteral("skip")] = QJsonObject{{QStringLiteral("status"), alerts::statusLabel(h.status)},
											   {QStringLiteral("caption"), h.caption},
											   {QStringLiteral("hiddenAfter"), hidden}};
						expect(h.kind == QLatin1String("bits") && h.status == alerts::AlertStatus::Skipped && hidden,
						       QStringLiteral("skip did not stop the alert"));
						expect(h.caption.contains(QStringLiteral("cheered")), QStringLiteral("caption not rendered"));
						m_window->showPage(QStringLiteral("alerts"));
						after(1500, next);
					});
				});
			});
		});
	});

	// --- stop recording; the QA script measures the file ------------------------------------
	steps->then([=](auto next) {
		m_studio->stopRecording();
		waitFor([eng]() { return eng->recordingStatus().phase == OutputPhase::Inactive ||
					 eng->recordingStatus().phase == OutputPhase::Failed; },
			30000, [=](bool) {
				const OutputStatus st = eng->recordingStatus();
				const alerts::KindRule follow = ae->rule(QStringLiteral("follow"));
				const QJsonObject rec{{QStringLiteral("recording"), QDir::toNativeSeparators(st.path)},
						      {QStringLiteral("video"), QDir::toNativeSeparators(follow.video)},
						      {QStringLiteral("audio"), QDir::toNativeSeparators(follow.audio)},
						      {QStringLiteral("auditionFromMs"), double(*auditionFrom)},
						      {QStringLiteral("auditionToMs"), double(*auditionTo)},
						      {QStringLiteral("testAtMs"), double(*testAt)}};
				QFile f(QDir(m_out).filePath(QStringLiteral("alert-recording.json")));
				if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
					f.write(QJsonDocument(rec).toJson());
				(*d)[QStringLiteral("recording")] = QFileInfo(st.path).fileName();
				expect(QFileInfo::exists(st.path), QStringLiteral("no recording file"));
				next();
			});
	});

	// --- queue behaviour with events through the live intake ------------------------------
	steps->then([=](auto next) {
		events::EventBus *bus = events::EventBus::instance();
		QJsonObject q;
		ae->setPaused(true);
		const quint64 ignored0 = ae->ignoredCount();
		auto countKind = [ae](const QString &kind) {
			int n = 0;
			for (const alerts::AlertItem &p : ae->pending())
				n += p.kind == kind ? 1 : 0;
			return n;
		};
		// One gift bomb, delivered twice, with a recipient's gifted subscribe.
		twitch::ActivityEvent gift = events::makeTestEvent(QStringLiteral("gift"));
		ae->qaIntake(busEvent(gift));
		ae->qaIntake(busEvent(gift));
		twitch::ActivityEvent recipient = events::makeTestEvent(QStringLiteral("sub"));
		recipient.isGift = true;
		ae->qaIntake(busEvent(recipient));
		q[QStringLiteral("giftAlerts")] = countKind(QStringLiteral("gift"));
		q[QStringLiteral("subAlertsFromGift")] = countKind(QStringLiteral("sub"));
		expect(countKind(QStringLiteral("gift")) == 1 && countKind(QStringLiteral("sub")) == 0,
		       QStringLiteral("gift bomb did not become exactly one alert"));
		// The same follower twice.
		twitch::ActivityEvent f1 = events::makeTestEvent(QStringLiteral("follow"));
		f1.userId = QStringLiteral("qa-follower-same");
		ae->qaIntake(busEvent(f1));
		ae->qaIntake(busEvent(f1));
		q[QStringLiteral("followAlertsSameUser")] = countKind(QStringLiteral("follow"));
		expect(countKind(QStringLiteral("follow")) == 1, QStringLiteral("a repeated follow played twice"));
		// Threshold.
		const alerts::KindRule bitsRule = ae->rule(QStringLiteral("bits"));
		alerts::KindRule high = bitsRule;
		high.minAmount = 500;
		ae->setRule(high);
		ae->qaIntake(busEvent(events::makeTestEvent(QStringLiteral("cheer")))); // 100 bits
		q[QStringLiteral("bitsUnderThreshold")] = countKind(QStringLiteral("bits"));
		expect(countKind(QStringLiteral("bits")) == 0, QStringLiteral("bits under the threshold queued"));
		ae->setRule(bitsRule);
		q[QStringLiteral("ignored")] = double(ae->ignoredCount() - ignored0);
		expect(ae->ignoredCount() - ignored0 == 3, QStringLiteral("ignored count is not 3"));
		// Test events from the bus never play on the program.
		const int before = ae->pending().size();
		bus->publishTwitch(events::makeTestEvent(QStringLiteral("raid")));
		q[QStringLiteral("busTestEventQueued")] = ae->pending().size() != before;
		expect(ae->pending().size() == before, QStringLiteral("a bus test event was queued"));
		// A follow storm merges.
		const quint64 merged0 = ae->mergedCount();
		for (int i = 0; i < 12; ++i) {
			twitch::ActivityEvent f = events::makeTestEvent(QStringLiteral("follow"));
			f.userId = QStringLiteral("qa-storm-%1").arg(i);
			f.userName = QStringLiteral("Test_Storm_%1").arg(i);
			ae->qaIntake(busEvent(f));
		}
		q[QStringLiteral("followStormPending")] = countKind(QStringLiteral("follow"));
		q[QStringLiteral("followStormMerged")] = double(ae->mergedCount() - merged0);
		expect(countKind(QStringLiteral("follow")) == 3 && ae->mergedCount() - merged0 == 10,
		       QStringLiteral("follow storm not merged"));
		// A cheer storm is capped.
		const quint64 dropped0 = ae->droppedCount();
		QElapsedTimer t;
		t.start();
		for (int i = 0; i < 80; ++i)
			ae->qaIntake(busEvent(events::makeTestEvent(QStringLiteral("cheer"))));
		q[QStringLiteral("storm80Ms")] = double(t.elapsed());
		q[QStringLiteral("pendingAfterStorm")] = ae->pending().size();
		q[QStringLiteral("droppedInStorm")] = double(ae->droppedCount() - dropped0);
		expect(ae->pending().size() == alerts::AlertEngine::kMaxPending, QStringLiteral("queue not capped"));
		expect(ae->droppedCount() - dropped0 == 34, QStringLiteral("dropped count is not 34"));
		after(700, [=]() {
			(*d)[QStringLiteral("shotQueue")] = shot(m_window, QStringLiteral("alerts-queue"));
			ae->clearPending();
			(*d)[QStringLiteral("queue")] = q;
			expect(ae->pending().isEmpty(), QStringLiteral("clear left alerts waiting"));
			ae->setPaused(false);
			next();
		});
	});

	// Replay a played alert, then skip it.
	steps->then([=](auto next) {
		quint64 playedId = 0;
		for (const alerts::AlertItem &h : ae->history())
			if (h.status == alerts::AlertStatus::Played && h.kind == QLatin1String("follow"))
				playedId = h.id;
		QString why;
		const bool ok = playedId && ae->replay(playedId, &why);
		expect(ok, QStringLiteral("replay refused: %1").arg(why));
		waitFor([ae]() { return ae->hasCurrent(); }, 6000, [=](bool started) {
			const bool replaying = started && ae->current().replay;
			after(800, [=]() {
				ae->skip();
				const alerts::AlertItem h = ae->history().isEmpty() ? alerts::AlertItem() : ae->history().first();
				(*d)[QStringLiteral("replay")] = replaying && h.replay && h.status == alerts::AlertStatus::Skipped;
				expect(replaying && h.replay && h.status == alerts::AlertStatus::Skipped,
				       QStringLiteral("replay did not play"));
				after(1000, next);
			});
		});
	});

	// Waits while alerts are off the program, then counts as missed.
	steps->then([=](auto next) {
		ae->qaSetHoldSeconds(2);
		eng->setCurrentScene(offScene);
		after(400, [=]() {
			ae->qaIntake(busEvent(events::makeTestEvent(QStringLiteral("raid"))));
			after(1200, [=]() {
				const bool waiting = ae->pending().size() == 1 && !ae->hasCurrent();
				after(2400, [=]() {
					const alerts::AlertItem h = ae->history().isEmpty() ? alerts::AlertItem() : ae->history().first();
					const bool missed = h.kind == QLatin1String("raid") && h.status == alerts::AlertStatus::Missed;
					(*d)[QStringLiteral("holdOffProgram")] =
						QJsonObject{{QStringLiteral("waited"), waiting}, {QStringLiteral("missedAfterHold"), missed},
							    {QStringLiteral("note"), h.note}};
					expect(waiting && missed, QStringLiteral("off-program hold did not wait and expire"));
					next();
				});
			});
		});
	});

	// Cut short when the alerts leave the program.
	steps->then([=](auto next) {
		ae->qaSetHoldSeconds(120);
		eng->setCurrentScene(backdrop);
		after(500, [=]() {
			ae->qaIntake(busEvent(events::makeTestEvent(QStringLiteral("sub"))));
			waitFor([ae]() { return ae->hasCurrent(); }, 6000, [=](bool started) {
				after(800, [=]() {
					eng->setCurrentScene(offScene);
					waitFor([ae]() { return !ae->hasCurrent(); }, 3000, [=](bool) {
						const alerts::AlertItem h =
							ae->history().isEmpty() ? alerts::AlertItem() : ae->history().first();
						const bool cut = started && h.kind == QLatin1String("sub") &&
								 h.status == alerts::AlertStatus::Skipped;
						(*d)[QStringLiteral("cutShort")] = QJsonObject{{QStringLiteral("ok"), cut},
											       {QStringLiteral("note"), h.note}};
						expect(cut, QStringLiteral("alert not cut short when it left the program"));
						eng->setCurrentScene(backdrop);
						next();
					});
				});
			});
		});
	});

	// Turned off: events are not queued.
	steps->then([=](auto next) {
		QString why;
		ae->setEnabled(false, &why);
		const quint64 ignored0 = ae->ignoredCount();
		twitch::ActivityEvent f = events::makeTestEvent(QStringLiteral("follow"));
		f.userId = QStringLiteral("qa-follow-while-off");
		ae->qaIntake(busEvent(f));
		const bool ignored = ae->pending().isEmpty() && ae->ignoredCount() == ignored0 + 1;
		(*d)[QStringLiteral("offIgnoresEvents")] = ignored;
		expect(ignored, QStringLiteral("an event was queued while alerts were off"));
		auto *dlg = new ui::AlertKindDialog(ae, QStringLiteral("raid"), m_window);
		dlg->setAttribute(Qt::WA_DeleteOnClose);
		dlg->show();
		after(600, [=]() {
			(*d)[QStringLiteral("shotKindDialog")] = shot(dlg, QStringLiteral("alerts-kind-dialog"));
			dlg->close();
			next();
		});
	});

	// Restore Twitch Alerts.
	steps->then([=](auto next) {
		QString why;
		const bool restored = ae->restoreTwitchAlerts(&why);
		bool visibleAgain = false;
		for (const SceneInfo &s : eng->scenes())
			for (const SceneItemInfo &it : eng->sceneItems(s.uuid))
				if (it.sourceUuid == *twitchUuid && it.visible && twitchScenes->contains(s.name))
					visibleAgain = true;
		const bool loadsAgain = !parse(eng->sourceSettingsJson(*twitchUuid)).value(QStringLiteral("shutdown")).toBool();
		(*d)[QStringLiteral("restore")] = QJsonObject{{QStringLiteral("visibleAgain"), visibleAgain},
							    {QStringLiteral("shutdownBack"), loadsAgain},
							    {QStringLiteral("studioAlertsOff"), !ae->enabled()}};
		expect(restored && visibleAgain && loadsAgain && !ae->enabled(), QStringLiteral("Twitch Alerts not restored"));
		after(700, [=]() {
			(*d)[QStringLiteral("shotRestored")] = shot(m_window, QStringLiteral("alerts-restored"));
			next();
		});
	});

	// Settings file: schema, no page address.
	steps->then([=](auto next) {
		QFile f(jsonstore::pathFor(QStringLiteral("alerts")));
		QByteArray bytes;
		if (f.open(QIODevice::ReadOnly))
			bytes = f.readAll();
		const QJsonObject o = QJsonDocument::fromJson(bytes).object();
		const bool clean = !bytes.contains("dashboard.twitch.tv") && !bytes.contains("alertbox");
		(*d)[QStringLiteral("prefs")] = QJsonObject{{QStringLiteral("bytes"), int(bytes.size())},
							  {QStringLiteral("withoutPageAddress"), clean},
							  {QStringLiteral("keys"), QJsonArray::fromStringList(o.keys())}};
		expect(!bytes.isEmpty() && clean, QStringLiteral("alerts settings missing or hold a page address"));
		next();
	});

	steps->done = [=]() {
		m_window->showPage(QStringLiteral("broadcast"));
		m_studio->saveCollectionNow();
		if (problems->isEmpty())
			pass(QStringLiteral("Owner's pack mapped; private audition stayed private; TEST alerts played with sound "
					    "on the program; queue, storms, replay, skip, hold and Twitch Alerts switch verified"),
			     *d);
		else
			fail(problems->join(QStringLiteral("; ")), *d);
	};
	steps->run();
}

// A/V sync calibration with generated media only: a white box and a 1 kHz tone
// that start together, 1.000 s and 2.500 s into each clip. Records the program
// while the same picture and tone play (a) as one file in an ordinary media
// source and (b) as a Studio alert (separate picture and sound sources), each
// started both long after loading and right after it. The QA script measures
// where box and tone land in the recording.
void QaRunner::stepAlertSync()
{
	m_watchdog.start(240000);
	alerts::AlertEngine *ae = alerts::AlertEngine::instance();
	BroadcastEngine *eng = m_studio->engine();
	if (!ae || !eng)
		return fail(QStringLiteral("alert engine or broadcast engine missing"));
	const QString pack = m_script.value(QStringLiteral("syncPack")).toString();
	const QString fileA = m_script.value(QStringLiteral("syncFileA")).toString();
	const QString fileB = m_script.value(QStringLiteral("syncFileB")).toString();
	if (pack.isEmpty() || !QFileInfo(pack).isDir() || !QFileInfo::exists(fileA) || !QFileInfo::exists(fileB))
		return skip(QStringLiteral("Sync calibration media was not generated for this QA run."));

	auto d = std::make_shared<QJsonObject>();
	auto problems = std::make_shared<QStringList>();
	auto expect = [problems](bool ok, const QString &what) {
		if (!ok)
			problems->append(what);
		return ok;
	};
	// A step before this one may still be finishing a recording.
	if (eng->outputsActive()) {
		waitFor([eng]() { return !eng->outputsActive(); }, 20000, [this](bool stopped) {
			if (!stopped)
				return fail(QStringLiteral("an output is still active; the QA collection cannot be opened"));
			stepAlertSync();
		});
		return;
	}
	QString err, err2;
	if (!m_studio->createCollection(QStringLiteral("QA Alert Sync"), false, &err) &&
	    !m_studio->openCollection(QStringLiteral("QA Alert Sync"), &err2))
		return fail(QStringLiteral("QA collection not opened: %1 / %2").arg(err, err2));

	const VideoConfig &v = m_studio->settings().profile().video;
	const QString backdrop = eng->createScene(QStringLiteral("QA sync backdrop"), &err);
	const QString fileScene = eng->createScene(QStringLiteral("QA sync file"), &err);
	if (backdrop.isEmpty() || fileScene.isEmpty())
		return fail(QStringLiteral("QA scenes not created: %1").arg(err));
	eng->addSource(backdrop, QStringLiteral("color_source"), QStringLiteral("QA backdrop"),
		       compactJson({{QStringLiteral("color"), double(0xFF3A2A22u)},
				    {QStringLiteral("width"), int(v.baseWidth)},
				    {QStringLiteral("height"), int(v.baseHeight)}}),
		       &err);
	auto mediaSettings = [](const QString &file) {
		return compactJson({{QStringLiteral("is_local_file"), true},
				    {QStringLiteral("local_file"), QDir::fromNativeSeparators(file)},
				    {QStringLiteral("looping"), false},
				    {QStringLiteral("restart_on_activate"), true},
				    {QStringLiteral("close_when_inactive"), false}});
	};
	eng->addSource(fileScene, QStringLiteral("ffmpeg_source"), QStringLiteral("QA sync clip"), mediaSettings(fileA), &err);
	QString clipUuid;
	for (const SceneItemInfo &it : eng->sceneItems(fileScene))
		if (it.name == QLatin1String("QA sync clip"))
			clipUuid = it.sourceUuid;
	if (clipUuid.isEmpty())
		return fail(QStringLiteral("QA sync clip not added: %1").arg(err));

	QString why;
	expect(ae->qaUsePackNow(pack, &why), QStringLiteral("sync pack not used: %1").arg(why));
	expect(ae->rule(QStringLiteral("follow")).video.endsWith(QStringLiteral(".webm")),
	       QStringLiteral("sync pack's follow clip not mapped"));
	alerts::AlertLayout layout = ae->layout();
	layout.caption = false;
	ae->setLayout(layout);
	expect(ae->createAlertScene(&why), QStringLiteral("alerts scene not created: %1").arg(why));
	expect(ae->addAlertsToScene(backdrop, &why), QStringLiteral("alerts not added to the backdrop: %1").arg(why));
	expect(ae->setEnabled(true, &why), QStringLiteral("alerts not turned on: %1").arg(why));
	eng->setCurrentScene(backdrop);
	{
		ProfileConfig p = m_studio->settings().profile();
		p.recording.directory = QDir(m_out).filePath(QStringLiteral("recordings"));
		p.recording.format = QStringLiteral("mkv");
		QDir().mkpath(p.recording.directory);
		m_studio->updateProfile(p);
	}

	auto steps = std::make_shared<Steps>();
	auto recClock = std::make_shared<QElapsedTimer>();
	auto segments = std::make_shared<QJsonArray>();
	auto mark = [=](const QString &label, const QString &how) {
		segments->append(QJsonObject{{QStringLiteral("label"), label},
					     {QStringLiteral("how"), how},
					     {QStringLiteral("atMs"), double(recClock->elapsed())}});
	};
	steps->then([=](auto next) {
		m_window->showMaximized();
		m_window->showPage(QStringLiteral("broadcast"));
		QString why;
		if (!m_studio->startRecording(&why)) {
			expect(false, QStringLiteral("recording did not start: %1").arg(why));
			return next();
		}
		waitFor([eng]() { return eng->recordingStatus().phase == OutputPhase::Active; }, 15000, [=](bool ok) {
			recClock->start();
			expect(ok, QStringLiteral("recording did not become active"));
			after(3500, next); // the file clip has been loaded for well over 2 s
		});
	});
	// One file, loaded long before it is shown.
	auto showFile = [=](const QString &label, const QString &how) {
		return [=](auto next) {
			mark(label, how);
			eng->setCurrentScene(fileScene);
			after(4300, [=]() {
				eng->setCurrentScene(backdrop);
				after(1500, next);
			});
		};
	};
	auto playAlert = [=](const QString &label) {
		return [=](auto next) {
			QString why;
			mark(label, QStringLiteral("alert"));
			expect(ae->playTestOnProgram(QStringLiteral("follow"), &why), QStringLiteral("test alert not queued: %1").arg(why));
			waitFor([ae]() { return ae->hasCurrent(); }, 5000, [=](bool started) {
				expect(started, QStringLiteral("%1 did not start").arg(label));
				waitFor([ae]() { return !ae->hasCurrent(); }, 12000, [=](bool ended) {
					const alerts::AlertItem h = ae->history().isEmpty() ? alerts::AlertItem() : ae->history().first();
					expect(ended && h.status == alerts::AlertStatus::Played,
					       QStringLiteral("%1 did not play to the end (%2)").arg(label, alerts::statusLabel(h.status)));
					after(1500, next);
				});
			});
		};
	};
	steps->then(showFile(QStringLiteral("file, loaded long before"), QStringLiteral("file-early")));
	steps->then(playAlert(QStringLiteral("alert, first play")));
	steps->then([=](auto next) {
		// Reload the clip (a second copy) right before showing it.
		QString why;
		expect(eng->updateSourceSettings(clipUuid, mediaSettings(fileB), &why),
		       QStringLiteral("clip not reloaded: %1").arg(why));
		after(300, next);
	});
	steps->then(showFile(QStringLiteral("file, loaded 0.3 s before"), QStringLiteral("file-late")));
	steps->then(playAlert(QStringLiteral("alert, second play")));
	steps->then([=](auto next) {
		QString why;
		expect(eng->updateSourceSettings(clipUuid, mediaSettings(fileA), &why),
		       QStringLiteral("clip not reloaded: %1").arg(why));
		after(3500, next);
	});
	steps->then(showFile(QStringLiteral("file, loaded long before (again)"), QStringLiteral("file-early")));
	steps->then([=](auto next) {
		m_studio->stopRecording();
		waitFor([eng]() { return eng->recordingStatus().phase == OutputPhase::Inactive ||
					 eng->recordingStatus().phase == OutputPhase::Failed; },
			30000, [=](bool) {
				const OutputStatus st = eng->recordingStatus();
				const QJsonObject rec{{QStringLiteral("recording"), QDir::toNativeSeparators(st.path)},
						      {QStringLiteral("segments"), *segments}};
				QFile f(QDir(m_out).filePath(QStringLiteral("alert-sync.json")));
				if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
					f.write(QJsonDocument(rec).toJson());
				(*d)[QStringLiteral("recording")] = QFileInfo(st.path).fileName();
				(*d)[QStringLiteral("segments")] = *segments;
				expect(QFileInfo::exists(st.path), QStringLiteral("no recording file"));
				next();
			});
	});
	steps->done = [=]() {
		QString why;
		ae->setEnabled(false, &why);
		m_studio->saveCollectionNow();
		if (problems->isEmpty())
			pass(QStringLiteral("Sync calibration recorded: one-file clip and alert, each started long after and "
					    "right after loading"),
			     *d);
		else
			fail(problems->join(QStringLiteral("; ")), *d);
	};
	steps->run();
}

void QaRunner::stepAlertStress()
{
	runAlertStress(false);
}

void QaRunner::stepAlertStressTone()
{
	runAlertStress(true);
}

// Twenty alerts on the program while recording: eight spaced out (each sound
// starts from a source idle for seconds) and three bursts of four queued at
// once (each starts 0.8 s after the one before, the case where a sound's
// timing used to be kept from the alert before). A plain one-file clip in the
// same recording is the baseline. The QA script measures every alert's
// picture/sound offset against that baseline, looks for gaps inside each tone
// (and, with the steady tone, anywhere) and reads the log for audio
// buffering added during the run. The mixer faders are sampled throughout and
// must not move.
void QaRunner::runAlertStress(bool withTone)
{
	m_watchdog.start(600000);
	alerts::AlertEngine *ae = alerts::AlertEngine::instance();
	BroadcastEngine *eng = m_studio->engine();
	if (!ae || !eng)
		return fail(QStringLiteral("alert engine or broadcast engine missing"));
	const QString pack = m_script.value(QStringLiteral("syncPack")).toString();
	const QString fileA = m_script.value(QStringLiteral("syncFileA")).toString();
	const QString tone = m_script.value(QStringLiteral("stressTone")).toString();
	if (pack.isEmpty() || !QFileInfo(pack).isDir() || !QFileInfo::exists(fileA))
		return skip(QStringLiteral("Sync calibration media was not generated for this QA run."));
	if (withTone && !QFileInfo::exists(tone))
		return skip(QStringLiteral("The steady test tone was not generated for this QA run."));
	if (eng->outputsActive()) {
		waitFor([eng]() { return !eng->outputsActive(); }, 20000, [this, withTone](bool stopped) {
			if (!stopped)
				return fail(QStringLiteral("an output is still active; the QA collection cannot be opened"));
			runAlertStress(withTone);
		});
		return;
	}

	auto d = std::make_shared<QJsonObject>();
	auto problems = std::make_shared<QStringList>();
	auto expect = [problems](bool ok, const QString &what) {
		if (!ok)
			problems->append(what);
		return ok;
	};
	const QString name = withTone ? QStringLiteral("QA Alert Stress Tone") : QStringLiteral("QA Alert Stress");
	QString err, err2;
	if (!m_studio->createCollection(name, false, &err) && !m_studio->openCollection(name, &err2))
		return fail(QStringLiteral("QA collection not opened: %1 / %2").arg(err, err2));

	const VideoConfig &v = m_studio->settings().profile().video;
	const QString backdrop = eng->createScene(QStringLiteral("QA stress backdrop"), &err);
	if (backdrop.isEmpty())
		return fail(QStringLiteral("QA scene not created: %1").arg(err));
	eng->addSource(backdrop, QStringLiteral("color_source"), QStringLiteral("QA backdrop"),
		       compactJson({{QStringLiteral("color"), double(0xFF3A2A22u)},
				    {QStringLiteral("width"), int(v.baseWidth)},
				    {QStringLiteral("height"), int(v.baseHeight)}}),
		       &err);
	auto mediaSettings = [](const QString &file) {
		return compactJson({{QStringLiteral("is_local_file"), true},
				    {QStringLiteral("local_file"), QDir::fromNativeSeparators(file)},
				    {QStringLiteral("looping"), false},
				    {QStringLiteral("restart_on_activate"), true},
				    {QStringLiteral("close_when_inactive"), false}});
	};
	// The baseline clip is a layer of the same scene, shown and hidden, so the
	// steady tone (another layer) never stops.
	const int64_t clipItem =
		eng->addSource(backdrop, QStringLiteral("ffmpeg_source"), QStringLiteral("QA stress clip"), mediaSettings(fileA), &err);
	if (clipItem <= 0)
		return fail(QStringLiteral("QA baseline clip not added: %1").arg(err));
	eng->setItemVisible(backdrop, clipItem, false);
	if (withTone &&
	    eng->addSource(backdrop, QStringLiteral("ffmpeg_source"), QStringLiteral("QA steady tone"), mediaSettings(tone), &err) <= 0)
		return fail(QStringLiteral("QA steady tone not added: %1").arg(err));

	QString why;
	expect(ae->qaUsePackNow(pack, &why), QStringLiteral("sync pack not used: %1").arg(why));
	alerts::AlertLayout layout = ae->layout();
	layout.caption = false;
	ae->setLayout(layout);
	expect(ae->createAlertScene(&why), QStringLiteral("alerts scene not created: %1").arg(why));
	expect(ae->addAlertsToScene(backdrop, &why), QStringLiteral("alerts not added to the backdrop: %1").arg(why));
	expect(ae->setEnabled(true, &why), QStringLiteral("alerts not turned on: %1").arg(why));
	eng->setCurrentScene(backdrop);
	{
		ProfileConfig p = m_studio->settings().profile();
		p.recording.directory = QDir(m_out).filePath(QStringLiteral("recordings"));
		p.recording.format = QStringLiteral("mkv");
		QDir().mkpath(p.recording.directory);
		m_studio->updateProfile(p);
	}

	// Faders: every audio channel of the program, alert layers included.
	auto faders = [eng]() {
		QHash<QString, float> out;
		for (const AudioChannelInfo &c : eng->audioChannels())
			out.insert(c.sourceUuid, c.volumeDb);
		return out;
	};
	auto fadersBefore = std::make_shared<QHash<QString, float>>(faders());
	auto faderMoves = std::make_shared<QStringList>();

	auto steps = std::make_shared<Steps>();
	auto recClock = std::make_shared<QElapsedTimer>();
	auto segments = std::make_shared<QJsonArray>();
	auto readyMs = std::make_shared<QJsonArray>();
	auto lastId = std::make_shared<quint64>(0);
	auto alertCount = std::make_shared<int>(0);
	auto phase = std::make_shared<QString>(QStringLiteral("spaced"));
	auto tick = std::make_shared<int>(0);
	auto mark = [=](const QString &label, const QString &how) {
		segments->append(QJsonObject{{QStringLiteral("label"), label},
					     {QStringLiteral("how"), how},
					     {QStringLiteral("atMs"), double(recClock->elapsed())}});
	};
	// Each alert is marked when it becomes the current one; its readiness time
	// is read once it plays.
	auto watcher = new QTimer(this);
	watcher->setInterval(10);
	connect(watcher, &QTimer::timeout, this, [=]() {
		const alerts::AlertItem cur = ae->current();
		if (cur.id != 0 && quint64(cur.id) != *lastId) {
			*lastId = quint64(cur.id);
			++*alertCount;
			mark(QStringLiteral("alert %1").arg(*alertCount), QStringLiteral("alert-") + *phase);
			after(1200, [=]() { readyMs->append(double(ae->lastReadyMs())); });
		}
		if (++*tick % 10 == 0) {
			const QHash<QString, float> now = faders();
			for (auto it = fadersBefore->constBegin(); it != fadersBefore->constEnd(); ++it)
				if (now.contains(it.key()) && std::fabs(now.value(it.key()) - it.value()) > 0.01f &&
				    faderMoves->size() < 20)
					faderMoves->append(QStringLiteral("%1: %2 dB -> %3 dB")
								   .arg(it.key().left(8))
								   .arg(double(it.value()), 0, 'f', 2)
								   .arg(double(now.value(it.key())), 0, 'f', 2));
		}
	});

	steps->then([=](auto next) {
		m_window->showMaximized();
		m_window->showPage(QStringLiteral("broadcast"));
		QString why;
		if (!m_studio->startRecording(&why)) {
			expect(false, QStringLiteral("recording did not start: %1").arg(why));
			return next();
		}
		waitFor([eng]() { return eng->recordingStatus().phase == OutputPhase::Active; }, 15000, [=](bool ok) {
			recClock->start();
			(*d)[QStringLiteral("recordingActiveAt")] =
				QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz"));
			watcher->start();
			expect(ok, QStringLiteral("recording did not become active"));
			after(3500, next);
		});
	});
	auto showFile = [=](const QString &label) {
		return [=](auto next) {
			mark(label, QStringLiteral("file"));
			eng->setItemVisible(backdrop, clipItem, true);
			after(4300, [=]() {
				eng->setItemVisible(backdrop, clipItem, false);
				after(1500, next);
			});
		};
	};
	auto waitQuiet = [=](const QString &label, int count, std::function<void()> next) {
		waitFor([ae]() { return ae->hasCurrent(); }, 6000, [=](bool started) {
			expect(started, QStringLiteral("%1 did not start").arg(label));
			waitFor([ae]() { return !ae->hasCurrent() && ae->pending().isEmpty(); }, 20000 * count, [=](bool ended) {
				const QVector<alerts::AlertItem> h = ae->history();
				int played = 0;
				for (int i = 0; i < std::min(count, int(h.size())); ++i)
					played += h.at(i).status == alerts::AlertStatus::Played ? 1 : 0;
				expect(ended && played == count,
				       QStringLiteral("%1: %2 of %3 played to the end").arg(label).arg(played).arg(count));
				after(3000, next);
			});
		});
	};
	steps->then(showFile(QStringLiteral("file 1")));
	steps->then(showFile(QStringLiteral("file 2")));
	for (int i = 1; i <= 8; ++i)
		steps->then([=](auto next) {
			*phase = QStringLiteral("spaced");
			QString why;
			expect(ae->playTestOnProgram(QStringLiteral("follow"), &why), QStringLiteral("test alert not queued: %1").arg(why));
			waitQuiet(QStringLiteral("spaced alert %1").arg(i), 1, next);
		});
	for (int b = 1; b <= 3; ++b)
		steps->then([=](auto next) {
			*phase = QStringLiteral("queued");
			for (int k = 0; k < 4; ++k) {
				QString why;
				expect(ae->playTestOnProgram(QStringLiteral("follow"), &why),
				       QStringLiteral("test alert not queued: %1").arg(why));
			}
			waitQuiet(QStringLiteral("burst %1").arg(b), 4, next);
		});
	steps->then(showFile(QStringLiteral("file 3")));
	steps->then([=](auto next) {
		watcher->stop();
		m_studio->stopRecording();
		waitFor([eng]() { return eng->recordingStatus().phase == OutputPhase::Inactive ||
					 eng->recordingStatus().phase == OutputPhase::Failed; },
			30000, [=](bool) {
				const OutputStatus st = eng->recordingStatus();
				const QHash<QString, float> faderAfter = faders();
				for (auto it = fadersBefore->constBegin(); it != fadersBefore->constEnd(); ++it)
					if (faderAfter.contains(it.key()) && std::fabs(faderAfter.value(it.key()) - it.value()) > 0.01f)
						faderMoves->append(QStringLiteral("%1 after the run").arg(it.key().left(8)));
				const QJsonObject rec{{QStringLiteral("recording"), QDir::toNativeSeparators(st.path)},
						      {QStringLiteral("tone"), withTone},
						      {QStringLiteral("recordingActiveAt"), d->value(QStringLiteral("recordingActiveAt"))},
						      {QStringLiteral("readyMs"), *readyMs},
						      {QStringLiteral("faderMoves"), QJsonArray::fromStringList(*faderMoves)},
						      {QStringLiteral("segments"), *segments}};
				QFile f(QDir(m_out).filePath(withTone ? QStringLiteral("alert-stress-tone.json")
								      : QStringLiteral("alert-stress.json")));
				if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
					f.write(QJsonDocument(rec).toJson());
				(*d)[QStringLiteral("recording")] = QFileInfo(st.path).fileName();
				(*d)[QStringLiteral("alerts")] = *alertCount;
				(*d)[QStringLiteral("readyMs")] = *readyMs;
				(*d)[QStringLiteral("faderMoves")] = QJsonArray::fromStringList(*faderMoves);
				expect(QFileInfo::exists(st.path), QStringLiteral("no recording file"));
				expect(*alertCount == 20, QStringLiteral("%1 alerts seen, 20 expected").arg(*alertCount));
				expect(faderMoves->isEmpty(), QStringLiteral("a mixer fader moved: %1").arg(faderMoves->join(QStringLiteral("; "))));
				next();
			});
	});
	steps->done = [=]() {
		watcher->deleteLater();
		QString why;
		ae->setEnabled(false, &why);
		m_studio->saveCollectionNow();
		if (problems->isEmpty())
			pass(QStringLiteral("Alert stress recorded: 20 alerts (8 spaced, 12 queued back to back) with a one-file "
					    "baseline%1; faders unchanged")
				     .arg(withTone ? QStringLiteral(" and a steady tone") : QString()),
			     *d);
		else
			fail(problems->join(QStringLiteral("; ")), *d);
	};
	steps->run();
}

} // namespace spindle::qa

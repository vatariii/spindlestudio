// SPDX-License-Identifier: GPL-2.0-or-later
//
// Stage 3 QA steps. Every step works on files inside the QA config folder
// (--config-dir) or on copies the runner script made; nothing here opens the
// owner's own collections, OBS Studio's files or any network service.
#include "qa/QaRunner.hpp"
#include "qa/QaTransitionProbe.hpp"

#include "app/Studio.hpp"
#include "engine/BroadcastEngine.hpp"
#include "migration/TransitionReconcile.hpp"
#include "ui/BroadcastPage.hpp"
#include "ui/MainWindow.hpp"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUrl>
#include <QSet>
#include <QTimer>

#include <algorithm>
#include <memory>

namespace spindle::qa {

using namespace engine;

namespace {

const QString kStarName = QStringLiteral("Steven U Star");
const QString kStarCopy = QStringLiteral("QA Star Copy");
const QString kQaStinger = QStringLiteral("QA Stinger");

QString compactJson(const QJsonObject &o)
{
	return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

QJsonObject transitionJson(const TransitionInfo &t)
{
	return QJsonObject{{QStringLiteral("name"), t.name},
			   {QStringLiteral("type"), t.typeId},
			   {QStringLiteral("available"), t.available},
			   {QStringLiteral("fixed"), t.fixedDuration},
			   {QStringLiteral("mediaFile"), t.mediaPath.isEmpty() ? QString() : QFileInfo(t.mediaPath).fileName()},
			   {QStringLiteral("mediaMissing"), t.mediaMissing}};
}

// Share of red, blue and near-white pixels in the centre of a preview grab.
struct FrameClass {
	double red = 0, blue = 0, white = 0;
};

FrameClass classify(const QImage &img)
{
	FrameClass c;
	if (img.isNull())
		return c;
	const QImage im = img.convertToFormat(QImage::Format_RGB32);
	const QRect area(im.width() / 8, im.height() / 8, im.width() * 3 / 4, im.height() * 3 / 4);
	int n = 0, r = 0, b = 0, w = 0;
	for (int y = area.top(); y < area.bottom(); y += 4) {
		const QRgb *line = reinterpret_cast<const QRgb *>(im.constScanLine(y));
		for (int x = area.left(); x < area.right(); x += 4) {
			const int R = qRed(line[x]), G = qGreen(line[x]), B = qBlue(line[x]);
			++n;
			if (R > 150 && G < 100 && B < 100)
				++r;
			else if (B > 150 && R < 100 && G < 100)
				++b;
			else if (R > 200 && G > 200 && B > 200)
				++w;
		}
	}
	if (n) {
		c.red = double(r) / n;
		c.blue = double(b) / n;
		c.white = double(w) / n;
	}
	return c;
}

QJsonObject colorSource(uint32_t abgr, uint32_t w, uint32_t h)
{
	return QJsonObject{{QStringLiteral("color"), double(abgr)},
			   {QStringLiteral("width"), int(w)},
			   {QStringLiteral("height"), int(h)}};
}

// The QA copy of an owner collection must not capture this computer (screen,
// windows, games, cameras, microphones, desktop audio) or open web pages:
// those sources are taken out of the copy and browser pages are blanked.
// Transitions and scenes, which this QA is about, stay exactly as they are.
QJsonObject sanitizedCopy(const QJsonObject &in, QJsonObject *report, bool keepAlertsMarker = false)
{
	static const QSet<QString> capture = {
		QStringLiteral("monitor_capture"),       QStringLiteral("window_capture"),
		QStringLiteral("game_capture"),          QStringLiteral("dshow_input"),
		QStringLiteral("wasapi_input_capture"),  QStringLiteral("wasapi_output_capture"),
		QStringLiteral("wasapi_process_output_capture"), QStringLiteral("screen_capture"),
	};
	QJsonObject out = in;
	int removed = 0, blanked = 0, markers = 0;
	QJsonArray kept;
	for (const QJsonValue &v : in.value(QStringLiteral("sources")).toArray()) {
		QJsonObject src = v.toObject();
		const QString id = src.value(QStringLiteral("id")).toString();
		if (capture.contains(id)) {
			++removed;
			continue;
		}
		if (id == QLatin1String("browser_source") || id == QLatin1String("ffmpeg_source")) {
			QJsonObject st = src.value(QStringLiteral("settings")).toObject();
			if (id == QLatin1String("browser_source")) {
				// A held Twitch Alerts page keeps only its host and path (never its
				// address's secret part), so Studio still recognises it.
				const QUrl review(st.value(QStringLiteral("spindle_review_url")).toString());
				const bool alertsPage = keepAlertsMarker &&
							review.host().compare(QLatin1String("dashboard.twitch.tv"), Qt::CaseInsensitive) == 0 &&
							review.path().startsWith(QLatin1String("/widgets/alert"));
				st[QStringLiteral("url")] = QStringLiteral("about:blank");
				st[QStringLiteral("is_local_file")] = false;
				st.remove(QStringLiteral("local_file"));
				st.remove(QStringLiteral("spindle_review_url"));
				if (alertsPage) {
					st[QStringLiteral("spindle_review_url")] =
						QStringLiteral("https://dashboard.twitch.tv") + review.path();
					++markers;
				}
				++blanked;
			} else if (!st.value(QStringLiteral("is_local_file")).toBool(true)) {
				st[QStringLiteral("input")] = QString();
				++blanked;
			}
			src[QStringLiteral("settings")] = st;
		}
		kept.append(src);
	}
	out[QStringLiteral("sources")] = kept;
	for (const char *k : {"DesktopAudioDevice1", "DesktopAudioDevice2", "AuxAudioDevice1", "AuxAudioDevice2",
			      "AuxAudioDevice3", "AuxAudioDevice4"})
		out.remove(QLatin1String(k));
	if (report)
		*report = QJsonObject{{QStringLiteral("captureSourcesRemoved"), removed},
				      {QStringLiteral("pagesBlanked"), blanked},
				      {QStringLiteral("alertPagesKeptAsMarker"), markers}};
	return out;
}

} // namespace

QJsonObject sanitizedCollectionCopy(const QJsonObject &in, QJsonObject *report, bool keepAlertsMarker)
{
	return sanitizedCopy(in, report, keepAlertsMarker);
}

// The owner's imported collection, copied by the runner, loads its OBS
// transitions; "Bring over from OBS" (planned against a copy of the import's
// original OBS file) makes the star the switching transition; the star then
// switches two test scenes while the preview is sampled (alpha, cut timing)
// and a short recording is made (audio, file evidence); a second stinger
// coexists through a scene override.
void QaRunner::stepStarMigration()
{
	BroadcastEngine *e = m_studio->engine();
	const QString src = m_script.value(QStringLiteral("starCollection")).toString();
	const QString obsFile = m_script.value(QStringLiteral("starObsFile")).toString();
	const QString sine = m_script.value(QStringLiteral("sineWav")).toString();
	const QString stinger = m_script.value(QStringLiteral("stingerFile")).toString();
	if (src.isEmpty() || !QFileInfo::exists(src) || obsFile.isEmpty() || !QFileInfo::exists(obsFile)) {
		skip(QStringLiteral("No collection copy given (starCollection / starObsFile)"));
		return;
	}
	// Only ever write inside the QA config folder.
	const QString dest = m_studio->collectionPath(kStarCopy);
	QJsonObject sanitizeReport;
	{
		QFile in(src);
		if (!in.open(QIODevice::ReadOnly)) {
			fail(QStringLiteral("Could not read the collection copy"));
			return;
		}
		const QJsonObject copy = sanitizedCopy(QJsonDocument::fromJson(in.readAll()).object(), &sanitizeReport);
		QFile out(dest);
		if (copy.isEmpty() || !out.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
		    out.write(QJsonDocument(copy).toJson()) <= 0) {
			fail(QStringLiteral("Could not write the collection into the QA folder"));
			return;
		}
	}
	QString err;
	if (!m_studio->openCollection(kStarCopy, &err)) {
		fail(QStringLiteral("Collection copy did not open: ") + err);
		return;
	}
	QJsonObject d;
	d[QStringLiteral("sanitized")] = sanitizeReport;
	QJsonArray loaded;
	TransitionInfo star;
	for (const TransitionInfo &t : e->transitions()) {
		loaded.append(transitionJson(t));
		if (t.name == kStarName)
			star = t;
	}
	d[QStringLiteral("loaded")] = loaded;
	d[QStringLiteral("currentBefore")] = e->currentTransition();
	const bool starLoaded = star.name == kStarName && star.available && !star.mediaMissing &&
				star.typeId == QLatin1String("obs_stinger_transition");

	const migration::TransitionPlan plan = migration::planTransitionReconcileFromFile(obsFile, e, &err);
	QJsonArray planJson;
	bool planSetsStar = false;
	for (const migration::TransitionChange &c : plan.changes) {
		planJson.append(c.summary);
		if (c.kind == migration::TransitionChange::Kind::SetCurrent && c.name == kStarName)
			planSetsStar = true;
	}
	d[QStringLiteral("plan")] = planJson;
	d[QStringLiteral("planNotes")] = QJsonArray::fromStringList(plan.notes);
	QStringList applied;
	QString backup;
	const bool appliedOk = m_studio->applyTransitionReconcile(plan, &applied, &backup, &err);
	d[QStringLiteral("applied")] = QJsonArray::fromStringList(applied);
	d[QStringLiteral("applyError")] = err;
	d[QStringLiteral("backupMade")] = !backup.isEmpty() && QFileInfo::exists(backup);
	d[QStringLiteral("currentAfter")] = e->currentTransition();
	// A second plan against the same file must now be empty (idempotent).
	const migration::TransitionPlan again = migration::planTransitionReconcileFromFile(obsFile, e, &err);
	d[QStringLiteral("secondPlanChanges")] = int(again.changes.size());

	// A second stinger next to the star.
	bool secondStinger = false;
	if (!stinger.isEmpty() && QFileInfo::exists(stinger)) {
		const QJsonObject s{{QStringLiteral("path"), QDir::toNativeSeparators(stinger)},
				    {QStringLiteral("tp_type"), 0},
				    {QStringLiteral("transition_point"), 400}};
		e->removeTransition(kQaStinger, nullptr);
		secondStinger = e->addTransition(QStringLiteral("obs_stinger_transition"), kQaStinger, compactJson(s), &err);
	}
	d[QStringLiteral("secondStingerAdded")] = secondStinger;

	// Two plain test scenes: red with a tone, blue with a tone.
	const VideoConfig &v = m_studio->settings().profile().video;
	const QString a = e->createScene(QStringLiteral("QA Star A"), &err);
	const QString b = e->createScene(QStringLiteral("QA Star B"), &err);
	if (a.isEmpty() || b.isEmpty()) {
		fail(QStringLiteral("Test scenes not created: ") + err, d);
		return;
	}
	e->addSource(a, QStringLiteral("color_source"), QStringLiteral("QA red"),
		     compactJson(colorSource(0xFF2020E0, v.baseWidth, v.baseHeight)), &err);
	e->addSource(b, QStringLiteral("color_source"), QStringLiteral("QA blue"),
		     compactJson(colorSource(0xFFE02020, v.baseWidth, v.baseHeight)), &err);
	if (!sine.isEmpty() && QFileInfo::exists(sine)) {
		const QJsonObject m{{QStringLiteral("local_file"), QDir::toNativeSeparators(sine)},
				    {QStringLiteral("is_local_file"), true},
				    {QStringLiteral("looping"), true}};
		e->addSource(a, QStringLiteral("ffmpeg_source"), QStringLiteral("QA tone A"), compactJson(m), &err);
		e->addSource(b, QStringLiteral("ffmpeg_source"), QStringLiteral("QA tone B"), compactJson(m), &err);
	}
	ProfileConfig p = m_studio->settings().profile();
	p.recording.directory = QDir(m_out).filePath(QStringLiteral("recordings"));
	p.recording.format = QStringLiteral("mkv");
	QDir().mkpath(p.recording.directory);
	m_studio->updateProfile(p);

	m_window->showPage(QStringLiteral("broadcast"));
	e->setCurrentScene(a);
	const bool ok0 = starLoaded && planSetsStar && appliedOk && e->currentTransition() == kStarName;
	auto data = std::make_shared<QJsonObject>(d);
	after(3000, [this, e, a, b, data, ok0, secondStinger]() {
		QString err;
		if (!m_studio->startRecording(&err)) {
			(*data)[QStringLiteral("recordError")] = err;
		}
		after(2000, [this, e, a, b, data, ok0, secondStinger]() {
			auto samples = std::make_shared<QJsonArray>();
			auto timer = std::make_shared<QElapsedTimer>();
			auto firstRed = std::make_shared<qint64>(-1), lastRed = std::make_shared<qint64>(-1);
			auto firstBlue = std::make_shared<qint64>(-1), firstWhite = std::make_shared<qint64>(-1);
			auto lastWhite = std::make_shared<qint64>(-1);
			auto mixed = std::make_shared<int>(0); // star over a visible scene (alpha)
			e->setCurrentScene(b);
			timer->start();
			const QString used = e->lastSwitchTransition();
			// libobs, not the engine's note: the star itself is animating to b
			// (the engine names it even when it cut instead).
			const TransitionProbe starProbe = probeTransitionTo(b);
			(*data)[QStringLiteral("starAnimated")] = starProbe.animating && starProbe.name == kStarName;
			auto sampler = new QTimer(this);
			connect(sampler, &QTimer::timeout, this,
				[this, timer, samples, firstRed, lastRed, firstBlue, firstWhite, lastWhite, mixed]() {
					const qint64 t = timer->elapsed();
					const FrameClass c = classify(previewGrab());
					samples->append(QJsonArray{double(t), qRound(c.red * 100), qRound(c.blue * 100),
								   qRound(c.white * 100)});
					if (c.red > 0.02) {
						if (*firstRed < 0)
							*firstRed = t;
						*lastRed = t;
					}
					if (c.blue > 0.02 && *firstBlue < 0)
						*firstBlue = t;
					if (c.white > 0.02) {
						if (*firstWhite < 0)
							*firstWhite = t;
						*lastWhite = t;
					}
					if (c.white > 0.02 && c.white < 0.9 && (c.red > 0.05 || c.blue > 0.05))
						++*mixed;
				});
			sampler->start(15);
			after(3400, [this, e, a, b, data, ok0, secondStinger, used, sampler, samples, firstRed, lastRed,
				     firstBlue, firstWhite, lastWhite, mixed]() {
				sampler->stop();
				sampler->deleteLater();
				QJsonObject tl{{QStringLiteral("switchUsed"), used},
					       {QStringLiteral("samples"), samples->size()},
					       {QStringLiteral("lastRedMs"), double(*lastRed)},
					       {QStringLiteral("firstBlueMs"), double(*firstBlue)},
					       {QStringLiteral("firstWhiteMs"), double(*firstWhite)},
					       {QStringLiteral("lastWhiteMs"), double(*lastWhite)},
					       {QStringLiteral("alphaFrames"), *mixed},
					       {QStringLiteral("series"), *samples}};
				(*data)[QStringLiteral("starSwitch")] = tl;
				// Red is gone before blue shows: the cut happens behind the star.
				const bool order = *lastRed >= 0 && *firstBlue > *lastRed;
				const bool cutNearPoint = *firstBlue >= 700 && *firstBlue <= 1700;
				const bool alpha = *mixed >= 3;
				const bool span = *lastWhite > 1800 && *lastWhite < 3000;
				const bool timingOk = used == kStarName && (*data)[QStringLiteral("starAnimated")].toBool() && order &&
						      cutNearPoint && alpha && span;
				(*data)[QStringLiteral("timingOk")] = timingOk;
				shot(m_window, QStringLiteral("star-after"));
				// The scene override picks the second stinger for the way back.
				if (secondStinger)
					e->setSceneTransitionOverride(a, kQaStinger, 0);
				e->setCurrentScene(a);
				const QString back = e->lastSwitchTransition();
				const TransitionProbe backProbe = probeTransitionTo(a);
				const bool backAnimated = backProbe.animating && backProbe.name == kQaStinger;
				(*data)[QStringLiteral("overrideSwitchUsed")] = back;
				(*data)[QStringLiteral("overrideSwitchAnimated")] = backAnimated;
				const bool overrideOk = !secondStinger || (back == kQaStinger && backAnimated);
				after(2200, [this, e, data, ok0, timingOk, overrideOk]() {
					m_studio->stopRecording();
					waitFor([e]() { return e->recordingStatus().phase == OutputPhase::Inactive ||
							       e->recordingStatus().phase == OutputPhase::Failed; },
						30000, [this, e, data, ok0, timingOk, overrideOk](bool) {
							const OutputStatus st = e->recordingStatus();
							(*data)[QStringLiteral("recording")] = QFileInfo(st.path).fileName();
							QFile f(QDir(m_out).filePath(QStringLiteral("last-star-recording.txt")));
							if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
								f.write(QDir::toNativeSeparators(st.path).toUtf8());
							m_studio->saveCollectionNow();
							const bool ok = ok0 && timingOk && overrideOk &&
									(*data)[QStringLiteral("secondPlanChanges")].toInt() == 0 &&
									(*data)[QStringLiteral("backupMade")].toBool();
							ok ? pass(QStringLiteral("Star stinger restored from OBS, switched with alpha "
										 "and a hidden cut; second stinger coexists"),
								  *data)
							   : fail(QStringLiteral("Star migration check failed"), *data);
						});
				});
			});
		});
	});
}

// After a restart: the copy still switches with the star, keeps the second
// stinger and the override, and its file says so in OBS-compatible keys.
void QaRunner::stepStarPersist()
{
	BroadcastEngine *e = m_studio->engine();
	if (m_studio->activeCollection() != kStarCopy) {
		QString err;
		if (!m_studio->collections().contains(kStarCopy) || !m_studio->openCollection(kStarCopy, &err)) {
			skip(QStringLiteral("No star collection copy from an earlier run"));
			return;
		}
	}
	QJsonObject d;
	d[QStringLiteral("current")] = e->currentTransition();
	bool hasQaStinger = false, starOk = false;
	for (const TransitionInfo &t : e->transitions()) {
		if (t.name == kQaStinger)
			hasQaStinger = true;
		if (t.name == kStarName)
			starOk = t.available && !t.mediaMissing;
	}
	QString a, b;
	for (const SceneInfo &s : e->scenes()) {
		if (s.name == QLatin1String("QA Star A"))
			a = s.uuid;
		if (s.name == QLatin1String("QA Star B"))
			b = s.uuid;
	}
	int ms = 0;
	const QString over = a.isEmpty() ? QString() : e->sceneTransitionOverride(a, &ms);
	QFile f(m_studio->collectionPath(kStarCopy));
	const QJsonObject file = f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
	const QString contract = file.value(QStringLiteral("spindle")).toObject().value(QStringLiteral("contract")).toString();
	d[QStringLiteral("fileCurrent")] = file.value(QStringLiteral("current_transition")).toString();
	d[QStringLiteral("fileContract")] = contract;
	d[QStringLiteral("fileTransitions")] = file.value(QStringLiteral("transitions")).toArray().size();
	d[QStringLiteral("override")] = over;
	d[QStringLiteral("hasQaStinger")] = hasQaStinger;
	d[QStringLiteral("starAvailable")] = starOk;
	const bool persisted = e->currentTransition() == kStarName && starOk && hasQaStinger && over == kQaStinger &&
			       d[QStringLiteral("fileCurrent")].toString() == kStarName;
	if (b.isEmpty() || a.isEmpty()) {
		fail(QStringLiteral("Test scenes missing after restart"), d);
		return;
	}
	m_window->showPage(QStringLiteral("broadcast"));
	e->setCurrentScene(a);
	after(1500, [this, e, b, d, persisted]() mutable {
		e->setCurrentScene(b);
		d[QStringLiteral("switchUsed")] = e->lastSwitchTransition();
		const TransitionProbe probe = probeTransitionTo(b);
		d[QStringLiteral("switchAnimated")] = probe.animating && probe.name == kStarName;
		after(2800, [this, e, d, persisted]() {
			const bool ok = persisted && d[QStringLiteral("switchUsed")].toString() == kStarName &&
					d[QStringLiteral("switchAnimated")].toBool();
			ok ? pass(QStringLiteral("Star stinger, second stinger and override survived the restart"), d)
			   : fail(QStringLiteral("Transitions did not persist"), d);
		});
	});
}

} // namespace spindle::qa

// SPDX-License-Identifier: GPL-2.0-or-later
//
// Stage 4 comparison with stock OBS Studio 33.0.3 (qualification protocol,
// section 4): Spindle Studio's half of workloads W1-W3. The other half is
// tests/tools/bench/obs_bench.py, which gives a portable, self-built stock OBS
// the same canvas, sources, encoders and outputs; both are watched from outside
// by tests/tools/bench/procmon.py.
//
//   W1  a 1440p60 test card and a 1 kHz tone; NVENC H.264 1080p60 6000 kbps CBR to
//       a local RTMP listener and NVENC AV1 1440p60 CQP 18 in Hybrid MP4, tracks 1-3.
//   W2  W1, three looping 1080p60 clips, the Liquid Glass overlay at 10 messages a
//       second, a Tonearm source and an alert every 30 s.
//   W3  W2 while the QA GPU load (run by the driver) keeps the GPU about 85 % busy.
//
// The same generated media files and the same layout are used by both apps. What
// differs by design, and is disclosed with the results: in Spindle the overlay's
// messages are chat lines through the broker (chat, Activity and the bus see them
// too), in OBS they go straight to the page; the alert here is Spindle's alert
// engine, in OBS a media source restarted by a Lua script (obs_bench.lua, which
// also sends the overlay messages; obs-websocket stays off, so OBS opens no
// listening socket).
//
// Every 10 s it appends libobs's own counters (the ones obs-websocket's GetStats
// reports) to s4-bench-w<n>-samples.jsonl and ends with s4-bench-w<n>.json.
#include "qa/QaRunner.hpp"

#include "alerts/AlertEngine.hpp"
#include "app/Studio.hpp"
#include "chat/ChatAssets.hpp"
#include "chat/ChatService.hpp"
#include "chat/ImageCache.hpp"
#include "core/AppSettings.hpp"
#include "core/Log.hpp"
#include "engine/BroadcastEngine.hpp"
#include "engine/ObsPreview.hpp"
#include "events/EventBus.hpp"
#include "events/TestEvents.hpp"
#include "overlay/LiquidGlassOverlay.hpp"
#include "qa/QaGraphicsSampler.hpp"
#include "twitch/TwitchBroker.hpp"
#include "ui/BroadcastPage.hpp"
#include "ui/MainWindow.hpp"
#include "ui/SettingsPage.hpp"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTimer>
#include <QUuid>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>

#include <windows.h>

namespace spindle::qa {

using namespace engine;

namespace {

QString compactJson(const QJsonObject &o)
{
	return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

QJsonObject mediaSettings(const QString &file)
{
	return {{QStringLiteral("local_file"), QDir::toNativeSeparators(file)},
		{QStringLiteral("is_local_file"), true},
		{QStringLiteral("looping"), true},
		{QStringLiteral("restart_on_activate"), false}};
}

// Diagnostics, only with SPINDLE_QA_PAINT_CENSUS set: how often each widget
// class paints and how often each window is flushed to the screen while the
// bench runs. Not used for the comparison (the filter itself costs a little).
class PaintCensus final : public QObject {
public:
	explicit PaintCensus(QObject *parent) : QObject(parent) { qApp->installEventFilter(this); }
	~PaintCensus() override { qApp->removeEventFilter(this); }

	QJsonObject report(double seconds) const
	{
		auto top = [seconds](const QHash<QString, quint64> &h) {
			QVector<QPair<quint64, QString>> v;
			for (auto it = h.cbegin(); it != h.cend(); ++it)
				v.append({it.value(), it.key()});
			std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
			QJsonArray out;
			for (qsizetype i = 0; i < v.size() && i < 30; ++i)
				out.append(QJsonObject{{QStringLiteral("what"), v.at(i).second},
						       {QStringLiteral("count"), double(v.at(i).first)},
						       {QStringLiteral("perSecond"),
							std::round(double(v.at(i).first) / std::max(1.0, seconds) * 10.0) / 10.0}});
			return out;
		};
		quint64 paintTotal = 0, flushTotal = 0;
		for (quint64 n : m_paints)
			paintTotal += n;
		for (quint64 n : m_flushes)
			flushTotal += n;
		return {{QStringLiteral("seconds"), seconds},
			{QStringLiteral("paintsPerSecond"), std::round(double(paintTotal) / std::max(1.0, seconds) * 10.0) / 10.0},
			{QStringLiteral("windowFlushesPerSecond"),
			 std::round(double(flushTotal) / std::max(1.0, seconds) * 10.0) / 10.0},
			{QStringLiteral("paints"), top(m_paints)},
			{QStringLiteral("flushes"), top(m_flushes)}};
	}

protected:
	bool eventFilter(QObject *watched, QEvent *event) override
	{
		if (event->type() == QEvent::Paint || event->type() == QEvent::UpdateRequest) {
			if (auto *w = qobject_cast<QWidget *>(watched)) {
				QString key = QString::fromLatin1(w->metaObject()->className());
				if (!w->objectName().isEmpty())
					key += QLatin1Char('#') + w->objectName();
				else if (QWidget *p = w->parentWidget())
					key += QStringLiteral(" in ") + QString::fromLatin1(p->metaObject()->className());
				if (event->type() == QEvent::Paint)
					++m_paints[key];
				else if (w->isWindow())
					++m_flushes[key];
			}
		}
		return false;
	}

private:
	QHash<QString, quint64> m_paints;
	QHash<QString, quint64> m_flushes;
};

} // namespace

void QaRunner::stepStage4Bench()
{
	const int workload = std::clamp(m_script.value(QStringLiteral("benchWorkload")).toInt(1), 1, 3);
	const double minutes = std::clamp(m_script.value(QStringLiteral("benchMinutes")).toDouble(10), 1.0, 60.0);
	const QString card = m_script.value(QStringLiteral("benchCard")).toString();
	const QString tone = m_script.value(QStringLiteral("benchTone")).toString();
	const QJsonArray clips = m_script.value(QStringLiteral("benchClips")).toArray();
	const QString pack = m_script.value(QStringLiteral("syncPack")).toString();
	const QString lgm = m_script.value(QStringLiteral("lgmSource")).toString();
	const int alertEvery = std::clamp(m_script.value(QStringLiteral("alertEverySec")).toInt(30), 8, 120);
	const int port = m_script.value(QStringLiteral("rtmpPort")).toInt(19390);
	const QString ffmpeg = m_script.value(QStringLiteral("ffmpeg")).toString();

	BroadcastEngine *e = m_studio->engine();
	chat::ChatService *chatSvc = chat::ChatService::instance();
	twitch::TwitchBroker *broker = twitch::TwitchBroker::instance();
	alerts::AlertEngine *alertsEng = alerts::AlertEngine::instance();
	overlay::LiquidGlassOverlay *ov = overlay::LiquidGlassOverlay::instance();
	if (!e || !chatSvc || !broker || !alertsEng || !ov)
		return fail(QStringLiteral("a service is missing"));
	if (e->outputsActive() || ffmpeg.isEmpty() || !e->streamingAvailable())
		return fail(QStringLiteral("outputs busy, no local RTMP listener or streaming unavailable"));
	if (!QFileInfo(card).isFile() || !QFileInfo(tone).isFile())
		return fail(QStringLiteral("the test card or tone is missing"));
	if (workload >= 2 && (clips.size() < 3 || pack.isEmpty() || lgm.isEmpty()))
		return fail(QStringLiteral("W2/W3 need three clips, the sync pack and the Liquid Glass folder"));
	m_watchdog.start(int(minutes * 60 + 600) * 1000);
	holdFixtureMedia();
	// No chat image is fetched (as in the soak): the run makes no external calls.
	chatSvc->assets()->images()->setLoadingEnabled(false);

	auto problems = std::make_shared<QStringList>();
	auto expect = [problems](bool ok, const QString &what) {
		if (!ok && !problems->contains(what))
			problems->append(what);
	};
	auto d = std::make_shared<QJsonObject>();
	(*d)[QStringLiteral("workload")] = workload;
	// Diagnostics only (run-qa-bench4.ps1 -NoSpindlePreview): pause the preview, as its
	// toggle does, to measure what drawing it costs. The comparison never uses it.
	const bool previewOn = m_script.value(QStringLiteral("benchPreview")).toBool(true);
	(*d)[QStringLiteral("preview")] = previewOn;
	if (!previewOn && m_window && m_window->broadcastPage())
		m_window->broadcastPage()->setPreviewEnabled(false);
	(*d)[QStringLiteral("minutes")] = minutes;

	QString err, err2;
	if (!m_window->settingsPage()->applyStudioPreset(&err, false))
		return fail(QStringLiteral("studio preset not applied: %1").arg(err));
	const QString coll = QStringLiteral("QA Bench W%1").arg(workload);
	if (!m_studio->createCollection(coll, false, &err) && !m_studio->openCollection(coll, &err2))
		return fail(QStringLiteral("bench collection not opened: %1 / %2").arg(err, err2));
	auto muted = std::make_shared<QStringList>();
	for (const AudioChannelInfo &c : e->audioChannels())
		if (c.global && !c.muted && e->setMuted(c.sourceUuid, true))
			muted->append(c.sourceUuid);

	// --- the scene (the same layout obs_bench.py writes) ------------------------------------
	const QString scene = e->createScene(QStringLiteral("Bench"), &err);
	if (scene.isEmpty())
		return fail(QStringLiteral("bench scene not created: %1").arg(err));
	e->addSource(scene, QStringLiteral("image_source"), QStringLiteral("Bench card"),
		     compactJson({{QStringLiteral("file"), QDir::toNativeSeparators(card)}}), &err);
	auto addMedia = [&](const QString &name, const QString &file, double x, double y, double scale) {
		const qint64 id = e->addSource(scene, QStringLiteral("ffmpeg_source"), name, compactJson(mediaSettings(file)), &err);
		if (id > 0) {
			ItemTransform t;
			e->itemTransform(scene, id, &t);
			t.posX = x;
			t.posY = y;
			t.scaleX = t.scaleY = scale;
			e->setItemTransform(scene, id, t);
		}
		for (const SceneItemInfo &it : e->sceneItems(scene))
			if (it.id == id) {
				e->setMixers(it.sourceUuid, 0x7);
				e->setMonitoring(it.sourceUuid, false, nullptr);
			}
		return id;
	};
	expect(addMedia(QStringLiteral("Bench tone"), tone, 0, 0, 1.0) > 0, QStringLiteral("tone not added"));
	if (workload >= 2) {
		// Three clips at a third of the canvas width along the bottom.
		for (int i = 0; i < 3; ++i)
			expect(addMedia(QStringLiteral("Bench clip %1").arg(i + 1), clips.at(i).toString(), 40 + i * 840, 900,
					0.4) > 0,
			       QStringLiteral("clip %1 not added").arg(i + 1));
		const qint64 ta = e->addSource(scene, QStringLiteral("tonearm_now_playing"), QStringLiteral("Bench Tonearm"),
					       QString(), &err);
		(*d)[QStringLiteral("tonearm")] = ta > 0;
		if (ta > 0) {
			ItemTransform t;
			e->itemTransform(scene, ta, &t);
			t.posX = 1640;
			t.posY = 60;
			e->setItemTransform(scene, ta, t);
		}
		QString why;
		expect(alertsEng->qaUsePackNow(pack, &why), QStringLiteral("sync pack not used: %1").arg(why));
		expect(alertsEng->createAlertScene(&why), QStringLiteral("alerts scene not created: %1").arg(why));
		expect(alertsEng->addAlertsToScene(scene, &why), QStringLiteral("alerts not added: %1").arg(why));
		expect(alertsEng->setEnabled(true, &why), QStringLiteral("alerts not turned on: %1").arg(why));
	}
	e->setCurrentScene(scene);

	auto overlayOn = std::make_shared<bool>(false);
	if (workload >= 2) {
		ov->setUp(lgm, this, [=](bool ok, const QString &why) {
			if (!ok)
				return expect(false, QStringLiteral("overlay not set up: %1").arg(why));
			QString e2;
			const QString uuid = ov->addToScene(scene, &e2);
			*overlayOn = !uuid.isEmpty();
			ov->setTestOnProgram(true);
			expect(*overlayOn, QStringLiteral("overlay not added: %1").arg(e2));
			// The page the OBS half shows, so both use the same generated copy.
			(*d)[QStringLiteral("overlayPage")] = QDir::toNativeSeparators(overlay::LiquidGlassOverlay::pagePath());
		});
	}

	// --- outputs ---------------------------------------------------------------------------------
	const QString recDir = QDir(m_out).filePath(QStringLiteral("bench-recording-w%1").arg(workload));
	QDir().mkpath(recDir);
	{
		ProfileConfig p = m_studio->settings().profile();
		p.recording.directory = QDir::toNativeSeparators(recDir);
		p.stream.service = QStringLiteral("custom");
		p.stream.server = QStringLiteral("rtmp://127.0.0.1:%1/live").arg(port);
		p.stream.vodTrack = false;
		p.stream.reconnectRetries = 3;
		m_studio->updateProfile(p);
		(*d)[QStringLiteral("recordEncoder")] = p.recording.videoEncoderId;
		(*d)[QStringLiteral("recordEncoderSettings")] = p.recording.videoEncoderSettingsJson;
		(*d)[QStringLiteral("streamEncoder")] = p.stream.videoEncoderId;
		(*d)[QStringLiteral("streamEncoderSettings")] = p.stream.videoEncoderSettingsJson;
	}
	const QString key = QStringLiteral("spindle-qa-bench-") + QUuid::createUuid().toString(QUuid::Id128);
	if (!m_studio->setStreamKey(QStringLiteral("custom"), key, &err))
		return fail(QStringLiteral("throwaway key not stored: %1").arg(err));
	auto *listener = new QProcess(this);
	listener->setProgram(ffmpeg);
	listener->setArguments({QStringLiteral("-hide_banner"), QStringLiteral("-loglevel"), QStringLiteral("info"),
				QStringLiteral("-stats_period"), QStringLiteral("30"), QStringLiteral("-timeout"),
				QStringLiteral("120"), QStringLiteral("-listen"), QStringLiteral("1"), QStringLiteral("-i"),
				QStringLiteral("rtmp://127.0.0.1:%1/live/qa").arg(port), QStringLiteral("-map"), QStringLiteral("0"),
				QStringLiteral("-c"), QStringLiteral("copy"), QStringLiteral("-f"), QStringLiteral("null"),
				QStringLiteral("-")});
	listener->setStandardOutputFile(QProcess::nullDevice());
	listener->setStandardErrorFile(QDir(m_out).filePath(QStringLiteral("bench-rtmp-w%1.log").arg(workload)));
	listener->start();
	if (!listener->waitForStarted(5000)) {
		m_studio->removeStreamKey(QStringLiteral("custom"), nullptr);
		return fail(QStringLiteral("the local RTMP listener did not start"));
	}
	m_window->showMaximized();
	m_window->showPage(QStringLiteral("broadcast"));

	struct State {
		QTimer tick;
		QElapsedTimer clock;
		QFile samples;
		quint64 n = 0;
		int messages = 0;
		int alerts = 0;
		EngineStats start;
		bool done = false;
		PaintCensus *census = nullptr;
		GraphicsSampler *sampler = nullptr;
	};
	auto st = std::make_shared<State>();
	st->samples.setFileName(QDir(m_out).filePath(QStringLiteral("s4-bench-w%1-samples.jsonl").arg(workload)));
	if (!st->samples.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
		expect(false, QStringLiteral("the sample file could not be written"));

	auto sample = [=]() {
		const EngineStats es = e->stats(recDir);
		const StreamStatus ss = e->streamingStatus();
		const OutputStatus rs = e->recordingStatus();
		const engine::ObsPreview::Churn churn = engine::ObsPreview::churn();
		QJsonObject s{{QStringLiteral("t"), std::round(st->clock.elapsed() / 100.0) / 10.0},
				    {QStringLiteral("fps"), es.activeFps},
				    {QStringLiteral("renderMs"), es.avgRenderMs},
				    {QStringLiteral("renderLagged"), double(es.renderLagged - st->start.renderLagged)},
				    {QStringLiteral("renderTotal"), double(es.renderTotal - st->start.renderTotal)},
				    {QStringLiteral("encodeSkipped"), double(es.encodeSkipped - st->start.encodeSkipped)},
				    {QStringLiteral("encodeTotal"), double(es.encodeTotal - st->start.encodeTotal)},
				    {QStringLiteral("streamDropped"), double(ss.droppedFrames)},
				    {QStringLiteral("streamTotal"), double(ss.totalFrames)},
				    {QStringLiteral("streamKbps"), ss.kbps},
				    {QStringLiteral("recordTotal"), double(rs.totalFrames)},
				    {QStringLiteral("messages"), st->messages},
				    {QStringLiteral("alerts"), st->alerts}};
		// Since the app started: display resizes and moves, preview draws.
		s.insert(QStringLiteral("previewResizes"), double(churn.resizes));
		s.insert(QStringLiteral("previewMoves"), double(churn.moves));
		s.insert(QStringLiteral("previewDraws"), double(churn.draws));
		s.insert(QStringLiteral("previewSlowDraws"), double(churn.slowDraws));
		s.insert(QStringLiteral("previewDrawMs"), std::round(churn.drawMsTotal * 10.0) / 10.0);
		// How long Sleep(1) takes in this process: about 1-2 ms while Windows
		// honours libobs's 1 ms timer request, about 15.6 ms while it ignores it
		// (Windows 11 does for a process it considers not visible).
		{
			QElapsedTimer slept;
			slept.start();
			Sleep(1);
			s.insert(QStringLiteral("sleep1Ms"), std::round(double(slept.nsecsElapsed()) / 1e5) / 10.0);
		}
		if (st->samples.isOpen()) {
			st->samples.write(QJsonDocument(s).toJson(QJsonDocument::Compact));
			st->samples.write("\n");
			st->samples.flush();
		}
		return s;
	};

	auto finish = [=]() {
		if (st->done)
			return;
		st->done = true;
		st->tick.stop();
		const QJsonObject last = sample();
		(*d)[QStringLiteral("last")] = last;
		if (st->census) {
			(*d)[QStringLiteral("paintCensus")] = st->census->report(st->clock.elapsed() / 1000.0);
			delete st->census;
			st->census = nullptr;
		}
		if (st->sampler) {
			(*d)[QStringLiteral("gfxSampler")] = st->sampler->report(
				QDir(m_out).filePath(QStringLiteral("s4-bench-w%1-gfx-sampler.txt").arg(workload)));
			delete st->sampler;
			st->sampler = nullptr;
		}
		const StreamStatus ss = e->streamingStatus();
		const OutputStatus rs = e->recordingStatus();
		expect(ss.phase == StreamPhase::Live, QStringLiteral("the stream was not live to the end"));
		expect(rs.phase == OutputPhase::Active, QStringLiteral("the recording was not active to the end"));
		(*d)[QStringLiteral("streamEncoderName")] = ss.encoderName;
		(*d)[QStringLiteral("recordEncoderName")] = rs.encoderName;
		(*d)[QStringLiteral("overlay")] = *overlayOn;
		shot(m_window, QStringLiteral("bench-w%1").arg(workload));
		m_studio->stopStreaming();
		m_studio->stopRecording();
		waitFor([e]() { return !e->outputsActive(); }, 90000, [=](bool stopped) {
			expect(stopped, QStringLiteral("the outputs did not stop"));
			(*d)[QStringLiteral("recordingPath")] = QDir::toNativeSeparators(e->recordingStatus().path);
			waitFor([listener]() { return listener->state() == QProcess::NotRunning; }, 30000, [=](bool ended) {
				if (!ended)
					listener->kill();
				listener->deleteLater();
				QString why;
				if (workload >= 2) {
					alertsEng->setEnabled(false, &why);
					ov->setTestOnProgram(false);
				}
				for (const QString &u : *muted)
					e->setMuted(u, false);
				m_studio->removeStreamKey(QStringLiteral("custom"), nullptr);
				if (st->samples.isOpen())
					st->samples.close();
				QObject::disconnect(&st->tick, nullptr, nullptr, nullptr);
				(*d)[QStringLiteral("problems")] = QJsonArray::fromStringList(*problems);
				QFile f(QDir(m_out).filePath(QStringLiteral("s4-bench-w%1.json").arg(workload)));
				if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
					f.write(QJsonDocument(*d).toJson());
				problems->isEmpty()
					? pass(QStringLiteral("Bench W%1, %2 min: outputs live to the end").arg(workload).arg(minutes), *d)
					: fail(problems->join(QStringLiteral("; ")), *d);
			});
		});
	};

	connect(&st->tick, &QTimer::timeout, this, [=]() {
		if (st->done)
			return;
		const quint64 i = st->n++;
		if (workload >= 2) {
			// Ten overlay messages a second, as chat lines. No badges: the overlay page
			// would load their pictures from Twitch's CDN (the OBS half sends none).
			twitch::ActivityEvent c = events::makeTestEvent(QStringLiteral("chat"));
			c.badges.clear();
			broker->injectFakeEvent(c);
			++st->messages;
			if (i % quint64(alertEvery * 10) == quint64(alertEvery * 5)) {
				twitch::ActivityEvent f = events::makeTestEvent(QStringLiteral("follow"));
				events::BusEvent ev;
				ev.origin = events::Origin::Test;
				ev.at = QDateTime::currentDateTimeUtc();
				ev.twitch = f;
				ev.kind = events::kindOf(f);
				alertsEng->qaIntake(ev);
				++st->alerts;
			}
		}
		if (i % 100 == 0)
			sample();
		if (st->clock.elapsed() >= qint64(minutes * 60000))
			finish();
	});

	after(1500, [=]() {
		QString why;
		if (!m_studio->startRecording(&why) || !m_studio->startStreaming(&why)) {
			m_studio->stopRecording();
			listener->kill();
			m_studio->removeStreamKey(QStringLiteral("custom"), nullptr);
			return fail(QStringLiteral("outputs did not start: %1").arg(why), *d);
		}
		waitFor(
			[e]() {
				return e->streamingStatus().phase == StreamPhase::Live &&
				       e->recordingStatus().phase == OutputPhase::Active;
			},
			30000, [=](bool ok) {
				if (!ok) {
					expect(false, QStringLiteral("outputs not running"));
					return finish();
				}
				log::info("[qa] bench W%d started for %.1f min", workload, minutes);
				st->start = e->stats(recDir);
				if (qEnvironmentVariableIsSet("SPINDLE_QA_PAINT_CENSUS"))
					st->census = new PaintCensus(this);
				if (qEnvironmentVariableIsSet("SPINDLE_QA_GFX_SAMPLER")) {
					st->sampler = new GraphicsSampler;
					QString why;
					if (!st->sampler->start(&why)) {
						log::warn("[qa] graphics sampler not started: %s", qUtf8Printable(why));
						delete st->sampler;
						st->sampler = nullptr;
					}
				}
				st->clock.start();
				// The wall clock at which the measured window began, so that
				// obs_bench.py can place the process samples in the same
				// window for both apps (the OBS Studio driver writes the same,
				// in seconds, as "liveAtUnix").
				(*d)[QStringLiteral("liveAtUnixMs")] = double(QDateTime::currentMSecsSinceEpoch());
				st->tick.setTimerType(Qt::PreciseTimer);
				st->tick.start(100);
			});
	});
}

} // namespace spindle::qa

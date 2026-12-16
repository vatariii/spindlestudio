// SPDX-License-Identifier: GPL-2.0-or-later
//
// Stage 2 QA steps. Streaming steps only ever connect to an RTMP listener on
// this computer (an ffmpeg process the step starts itself); a step refuses to
// run when its target is not a loopback address. Stream keys used here are
// random throwaway values stored in the isolated QA credential namespace and
// removed afterwards.
#include "qa/QaRunner.hpp"
#include "qa/QaTransitionProbe.hpp"

#include "app/Diagnostics.hpp"
#include "app/Studio.hpp"
#include "assets/AssetLibrary.hpp"
#include "assets/AssetsSelfTest.hpp"
#include "core/Log.hpp"
#include "core/Paths.hpp"
#include "core/ProcessStats.hpp"
#include "core/SecretStore.hpp"
#include "core/TestMedia.hpp"
#include "ui/BroadcastPage.hpp"
#include "ui/GoLiveDialog.hpp"
#include "ui/MainWindow.hpp"
#include "ui/OutputBar.hpp"
#include "ui/PerformanceStrip.hpp"
#include "ui/SettingsPage.hpp"
#include "music/MusicSelfTest.hpp"
#include "music/NowPlayingService.hpp"
#include "music/SpindleQueue.hpp"
#include "twitch/EventSubClient.hpp"
#include "twitch/TwitchBroker.hpp"
#include "twitch/TwitchSelfTest.hpp"
#include "ui/twitch/ActivityPage.hpp"

#include <QAbstractButton>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QFileInfo>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QProcess>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QUrl>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <memory>

namespace spindle::qa {

using namespace engine;

namespace {

QString streamPhaseName(StreamPhase p)
{
	switch (p) {
	case StreamPhase::Idle:
		return QStringLiteral("idle");
	case StreamPhase::Validating:
		return QStringLiteral("validating");
	case StreamPhase::Connecting:
		return QStringLiteral("connecting");
	case StreamPhase::Live:
		return QStringLiteral("live");
	case StreamPhase::Reconnecting:
		return QStringLiteral("reconnecting");
	case StreamPhase::Stopping:
		return QStringLiteral("stopping");
	case StreamPhase::Failed:
		return QStringLiteral("failed");
	}
	return QString();
}

bool isLoopback(const QString &url)
{
	const QString host = QUrl(url).host().toLower();
	return host == QLatin1String("127.0.0.1") || host == QLatin1String("localhost") || host == QLatin1String("::1");
}

QString throwawayKey(const QString &prefix)
{
	return prefix + QUuid::createUuid().toString(QUuid::Id128);
}

bool fileContains(const QString &path, const QString &needle)
{
	log::flush(); // the log is written by a background thread
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly))
		return false;
	return f.readAll().contains(needle.toUtf8());
}

QString randomAlnum(int n)
{
	static const char chars[] = "abcdefghijklmnopqrstuvwxyz0123456789";
	QString s;
	for (int i = 0; i < n; ++i)
		s += QLatin1Char(chars[QRandomGenerator::global()->bounded(36)]);
	return s;
}

QString uuidOfItem(BroadcastEngine *e, const QString &sceneUuid, const QString &name)
{
	for (const SceneItemInfo &it : e->sceneItems(sceneUuid))
		if (it.name == name)
			return it.sourceUuid;
	return QString();
}

int countProcesses(const QString &exeName)
{
	procstats::Sampler s;
	int n = 0;
	for (const procstats::ProcessInfo &p : s.sample().processes)
		if (p.name.compare(exeName, Qt::CaseInsensitive) == 0)
			++n;
	return n;
}

} // namespace

// Leaves the program on the Main scene (as the Stage 1 steps expect) before
// removing a scene a Stage 2 step created.
void QaRunner::removeQaScene(const QString &scene)
{
	BroadcastEngine *e = m_studio->engine();
	const QString main = mainSceneUuid();
	if (!main.isEmpty() && main != scene)
		e->setCurrentScene(main);
	QString err;
	e->removeScene(scene, &err);
}

QProcess *QaRunner::startRtmpListener(const QString &url, const QString &outFile)
{
	const QString ffmpeg = m_script.value(QStringLiteral("ffmpeg")).toString();
	if (!isLoopback(url) || ffmpeg.isEmpty())
		return nullptr;
	auto *p = new QProcess(this);
	p->setProgram(ffmpeg);
	p->setArguments({QStringLiteral("-hide_banner"), QStringLiteral("-loglevel"), QStringLiteral("info"),
			 QStringLiteral("-y"), QStringLiteral("-timeout"), QStringLiteral("60"), QStringLiteral("-listen"),
			 QStringLiteral("1"), QStringLiteral("-i"), url, QStringLiteral("-map"), QStringLiteral("0"),
			 QStringLiteral("-c"), QStringLiteral("copy"), outFile});
	p->setStandardOutputFile(outFile + QStringLiteral(".ffmpeg.log"));
	p->setStandardErrorFile(outFile + QStringLiteral(".ffmpeg.log"), QIODevice::Append);
	p->start();
	if (!p->waitForStarted(5000)) {
		p->deleteLater();
		return nullptr;
	}
	log::info("[qa] RTMP listener started on %s (pid %lld)", url.toUtf8().constData(), qint64(p->processId()));
	return p;
}

// --- streaming --------------------------------------------------------------

void QaRunner::stepStreamLocal()
{
	BroadcastEngine *e = m_studio->engine();
	if (m_script.value(QStringLiteral("ffmpeg")).toString().isEmpty()) {
		skip(QStringLiteral("No ffmpeg path in the script; local RTMP listener unavailable"));
		return;
	}
	if (!e->streamingAvailable()) {
		fail(QStringLiteral("Streaming unavailable: ") + e->streamingUnavailableReason());
		return;
	}
	m_watchdog.start(150000);
	const int port = m_script.value(QStringLiteral("rtmpPort")).toInt(19350);
	const QString server = QStringLiteral("rtmp://127.0.0.1:%1/live").arg(port);
	const QString listenUrl = server + QStringLiteral("/qa");
	const QString dir = QDir(m_out).filePath(QStringLiteral("stream"));
	QDir().mkpath(dir);
	const StreamConfig orig = m_studio->settings().profile().stream;
	StreamConfig s = orig;
	s.service = QStringLiteral("custom");
	s.server = server;
	s.videoBitrateKbps = 2500;
	s.keyframeSec = 2;
	s.scaledWidth = 1280;
	s.scaledHeight = 720;
	s.reconnectRetries = 10;
	s.reconnectDelaySec = 1;
	s.vodTrack = false;
	m_studio->updateStreamConfig(s);
	const QString key = throwawayKey(QStringLiteral("spindle-qa-local-"));
	QString err;
	if (!m_studio->setStreamKey(QStringLiteral("custom"), key, &err)) {
		m_studio->updateStreamConfig(orig);
		fail(QStringLiteral("Could not store the throwaway key: ") + err);
		return;
	}

	auto phases = std::make_shared<QStringList>();
	auto conn = std::make_shared<QMetaObject::Connection>(
		connect(e, &BroadcastEngine::streamingStatusChanged, this, [phases](const StreamStatus &st) {
			const QString n = streamPhaseName(st.phase);
			if (phases->isEmpty() || phases->last() != n)
				phases->append(n);
		}));
	auto d = std::make_shared<QJsonObject>();
	const QString file1 = QDir(dir).filePath(QStringLiteral("local-1.flv"));
	const QString file2 = QDir(dir).filePath(QStringLiteral("local-2.flv"));
	QFile::remove(file1);
	QFile::remove(file2);
	QProcess *listener1 = startRtmpListener(listenUrl, file1);
	if (!listener1) {
		disconnect(*conn);
		m_studio->removeStreamKey(QStringLiteral("custom"), nullptr);
		m_studio->updateStreamConfig(orig);
		fail(QStringLiteral("The local RTMP listener did not start"));
		return;
	}

	auto finish = [this, e, phases, conn, d, orig, key, file1, file2](bool ok, const QString &detail) {
		disconnect(*conn);
		if (e->streamingStatus().phase != StreamPhase::Idle)
			e->cancelStreaming();
		m_studio->removeStreamKey(QStringLiteral("custom"), nullptr);
		m_studio->updateStreamConfig(orig);
		(*d)[QStringLiteral("phases")] = QJsonArray::fromStringList(*phases);
		for (const auto &[name, path] : {std::pair{QStringLiteral("file1"), file1}, std::pair{QStringLiteral("file2"), file2}}) {
			const QFileInfo fi(path);
			(*d)[name] = QJsonObject{{QStringLiteral("path"), QDir::toNativeSeparators(path)},
						 {QStringLiteral("bytes"), fi.exists() ? fi.size() : -1}};
		}
		const bool keyInLog = fileContains(log::currentLogFile(), key);
		const bool keyInSettings = fileContains(paths::settingsFile(), key);
		(*d)[QStringLiteral("keyInLog")] = keyInLog;
		(*d)[QStringLiteral("keyInSettings")] = keyInSettings;
		const bool filesOk = QFileInfo(file1).size() > 0 && QFileInfo(file2).size() > 0;
		const bool all = ok && filesOk && !keyInLog && !keyInSettings;
		QFile out(QDir(m_out).filePath(QStringLiteral("last-stream-files.txt")));
		if (out.open(QIODevice::WriteOnly | QIODevice::Truncate))
			out.write((QDir::toNativeSeparators(file1) + QLatin1Char('\n') + QDir::toNativeSeparators(file2)).toUtf8());
		all ? pass(detail, *d)
		    : fail(detail + (filesOk ? QString() : QStringLiteral("; listener files missing or empty")) +
				   (keyInLog || keyInSettings ? QStringLiteral("; key leaked") : QString()),
			   *d);
	};

	after(1500, [this, e, d, finish, listener1, listenUrl, file2]() {
		QString err;
		if (!m_studio->startStreaming(&err)) {
			listener1->kill();
			finish(false, QStringLiteral("startStreaming refused: ") + err);
			return;
		}
		waitFor([e]() { const auto p = e->streamingStatus().phase; return p == StreamPhase::Live || p == StreamPhase::Failed; },
			20000, [this, e, d, finish, listener1, listenUrl, file2](bool) {
				const StreamStatus st = e->streamingStatus();
				if (st.phase != StreamPhase::Live) {
					listener1->kill();
					finish(false, QStringLiteral("Stream did not go live: ") + st.lastError);
					return;
				}
				after(4000, [this, e, d]() {
					const StreamStatus st = e->streamingStatus();
					(*d)[QStringLiteral("encoder")] = st.encoderName;
					(*d)[QStringLiteral("codec")] = st.videoCodec;
					(*d)[QStringLiteral("size")] = QStringLiteral("%1x%2").arg(st.width).arg(st.height);
					(*d)[QStringLiteral("kbps")] = std::round(st.kbps);
					(*d)[QStringLiteral("connectMs")] = st.connectTimeMs;
					(*d)[QStringLiteral("loopbackTest")] = st.loopbackTest;
					(*d)[QStringLiteral("server")] = st.serverDisplay;
					(*d)[QStringLiteral("dropped")] = int(st.droppedFrames);
					(*d)[QStringLiteral("totalFrames")] = int(st.totalFrames);
					// Live to a listener on this computer: at most 1 % of the frames dropped.
					(*d)[QStringLiteral("liveFramesOk")] =
						st.totalFrames > 0 && qint64(st.droppedFrames) * 100 <= qint64(st.totalFrames);
					(*d)[QStringLiteral("adjustments")] = QJsonArray::fromStringList(st.adjustments);
					m_window->showPage(QStringLiteral("broadcast"));
					(*d)[QStringLiteral("screenshotLive")] = shot(m_window, QStringLiteral("stream-local-live"));
				});
				// Drop the connection: the listener disappears mid-stream.
				after(7000, [this, e, d, finish, listener1, listenUrl, file2]() {
					listener1->kill();
					log::info("[qa] RTMP listener killed to force a disconnect");
					waitFor([e]() { const auto p = e->streamingStatus().phase; return p == StreamPhase::Reconnecting || p == StreamPhase::Failed || p == StreamPhase::Idle; },
						20000, [this, e, d, finish, listenUrl, file2](bool) {
							const StreamStatus st = e->streamingStatus();
							if (st.phase != StreamPhase::Reconnecting) {
								finish(false, QStringLiteral("Disconnect did not lead to reconnecting (phase %1, %2)")
										      .arg(streamPhaseName(st.phase), st.lastError));
								return;
							}
							(*d)[QStringLiteral("screenshotReconnecting")] =
								shot(m_window, QStringLiteral("stream-local-reconnecting"));
							QProcess *listener2 = startRtmpListener(listenUrl, file2);
							if (!listener2) {
								finish(false, QStringLiteral("Second listener did not start"));
								return;
							}
							waitFor([e]() { const auto p = e->streamingStatus().phase; return p == StreamPhase::Live || p == StreamPhase::Failed || p == StreamPhase::Idle; },
								40000, [this, e, d, finish, listener2](bool) {
									const StreamStatus st = e->streamingStatus();
									if (st.phase != StreamPhase::Live) {
										listener2->kill();
										finish(false, QStringLiteral("Stream did not reconnect: ") + st.lastError);
										return;
									}
									(*d)[QStringLiteral("reconnectAttempts")] = st.reconnectAttempts;
									after(4000, [this, e, d, finish, listener2]() {
										m_studio->stopStreaming();
										waitFor([e]() { return e->streamingStatus().phase == StreamPhase::Idle || e->streamingStatus().phase == StreamPhase::Failed; },
											20000, [this, e, d, finish, listener2](bool) {
												const StreamStatus st = e->streamingStatus();
												(*d)[QStringLiteral("endPhase")] = streamPhaseName(st.phase);
												(*d)[QStringLiteral("screenshotEnded")] = shot(m_window, QStringLiteral("stream-local-ended"));
												const bool idle = st.phase == StreamPhase::Idle;
												const bool framesOk = (*d)[QStringLiteral("liveFramesOk")].toBool();
												if (!listener2->waitForFinished(10000))
													listener2->kill();
												finish(idle && framesOk,
												       !idle ? QStringLiteral("Stream did not end cleanly: ") + st.lastError
												       : !framesOk
													       ? QStringLiteral("Stream dropped %1 of %2 frames while live (more than 1 %)")
															 .arg((*d)[QStringLiteral("dropped")].toInt())
															 .arg((*d)[QStringLiteral("totalFrames")].toInt())
													       : QStringLiteral("Connecting → live → (listener killed) reconnecting → live → ended; both listener files written"));
											});
									});
								});
						});
				});
			});
	});
}

void QaRunner::stepStreamFail()
{
	BroadcastEngine *e = m_studio->engine();
	if (!e->streamingAvailable()) {
		fail(QStringLiteral("Streaming unavailable: ") + e->streamingUnavailableReason());
		return;
	}
	const StreamConfig orig = m_studio->settings().profile().stream;
	QJsonObject d;
	QString err;

	// 1. Address that is not RTMP.
	StreamConfig s = orig;
	s.service = QStringLiteral("custom");
	s.server = QStringLiteral("http://127.0.0.1:1/not-rtmp");
	s.reconnectRetries = 2;
	s.reconnectDelaySec = 1;
	m_studio->updateStreamConfig(s);
	const QString key = throwawayKey(QStringLiteral("spindle-qa-fail-"));
	m_studio->setStreamKey(QStringLiteral("custom"), key, nullptr);
	const bool badUrlRefused = !m_studio->startStreaming(&err) && !err.isEmpty() &&
				   e->streamingStatus().phase != StreamPhase::Live;
	d[QStringLiteral("badUrlRefused")] = badUrlRefused;
	d[QStringLiteral("badUrlMessage")] = err;

	// 2. No key saved.
	m_studio->removeStreamKey(QStringLiteral("custom"), nullptr);
	s.server = QStringLiteral("rtmp://127.0.0.1:%1/live").arg(m_script.value(QStringLiteral("rtmpPort")).toInt(19350) + 7);
	m_studio->updateStreamConfig(s);
	err.clear();
	const bool noKeyRefused = !m_studio->startStreaming(&err) && !err.isEmpty();
	d[QStringLiteral("noKeyRefused")] = noKeyRefused;
	d[QStringLiteral("noKeyMessage")] = err;

	// 3. Nothing listening: the output must fail, never show Live.
	m_studio->setStreamKey(QStringLiteral("custom"), key, nullptr);
	auto phases = std::make_shared<QStringList>();
	auto conn = std::make_shared<QMetaObject::Connection>(
		connect(e, &BroadcastEngine::streamingStatusChanged, this, [phases](const StreamStatus &st) {
			const QString n = streamPhaseName(st.phase);
			if (phases->isEmpty() || phases->last() != n)
				phases->append(n);
		}));
	err.clear();
	const bool started = m_studio->startStreaming(&err);
	d[QStringLiteral("closedPortStartAccepted")] = started;
	waitFor([e]() { const auto p = e->streamingStatus().phase; return p == StreamPhase::Failed || p == StreamPhase::Idle || p == StreamPhase::Live; },
		30000, [this, e, d, phases, conn, orig, badUrlRefused, noKeyRefused, started](bool) mutable {
			disconnect(*conn);
			const StreamStatus st = e->streamingStatus();
			d[QStringLiteral("closedPortPhases")] = QJsonArray::fromStringList(*phases);
			d[QStringLiteral("closedPortError")] = st.lastError;
			d[QStringLiteral("notice")] = m_window->lastNotice();
			m_window->showPage(QStringLiteral("broadcast"));
			d[QStringLiteral("screenshot")] = shot(m_window, QStringLiteral("stream-fail"));
			if (st.phase != StreamPhase::Idle)
				e->cancelStreaming();
			m_studio->removeStreamKey(QStringLiteral("custom"), nullptr);
			m_studio->updateStreamConfig(orig);
			const bool neverLive = !phases->contains(QStringLiteral("live"));
			const bool failedVisibly = st.phase == StreamPhase::Failed && !st.lastError.isEmpty();
			const bool ok = badUrlRefused && noKeyRefused && (!started || (neverLive && failedVisibly));
			ok ? pass(QStringLiteral("Bad address and missing key refused; closed port failed visibly without "
						 "showing Live"),
				  d)
			   : fail(QStringLiteral("Failure paths did not behave as expected"), d);
		});
}

void QaRunner::stepStreamVod()
{
	BroadcastEngine *e = m_studio->engine();
	if (m_script.value(QStringLiteral("ffmpeg")).toString().isEmpty()) {
		skip(QStringLiteral("No ffmpeg path in the script"));
		return;
	}
	const int port = m_script.value(QStringLiteral("rtmpPort")).toInt(19350) + 1;
	// The Twitch service pointed at a listener on this computer: exercises
	// the Twitch-only VOD track path without contacting Twitch.
	const QString server = QStringLiteral("rtmp://127.0.0.1:%1/app").arg(port);
	if (!isLoopback(server)) {
		fail(QStringLiteral("Refusing a non-loopback target"));
		return;
	}
	const StreamConfig orig = m_studio->settings().profile().stream;
	StreamConfig s = orig;
	s.service = QStringLiteral("twitch");
	s.server = server;
	s.videoBitrateKbps = 2500;
	s.scaledWidth = 1280;
	s.scaledHeight = 720;
	s.vodTrack = true;
	s.liveTrack = 0;
	s.vodTrackIndex = 1;
	s.reconnectRetries = 0;
	m_studio->updateStreamConfig(s);
	const QString key = throwawayKey(QStringLiteral("spindle-qa-vod-"));
	m_studio->setStreamKey(QStringLiteral("twitch"), key, nullptr);
	const QString file = QDir(QDir(m_out).filePath(QStringLiteral("stream"))).filePath(QStringLiteral("vod.flv"));
	QDir().mkpath(QFileInfo(file).absolutePath());
	QFile::remove(file);
	QProcess *listener = startRtmpListener(server + QStringLiteral("/qa"), file);
	auto cleanup = [this, e, orig, key]() {
		if (e->streamingStatus().phase != StreamPhase::Idle)
			e->cancelStreaming();
		m_studio->removeStreamKey(QStringLiteral("twitch"), nullptr);
		m_studio->updateStreamConfig(orig);
	};
	if (!listener) {
		cleanup();
		fail(QStringLiteral("Listener did not start"));
		return;
	}
	after(1500, [this, e, listener, cleanup, file, key]() {
		QString err;
		if (!m_studio->startStreaming(&err)) {
			listener->kill();
			cleanup();
			fail(QStringLiteral("startStreaming refused: ") + err);
			return;
		}
		waitFor([e]() { const auto p = e->streamingStatus().phase; return p == StreamPhase::Live || p == StreamPhase::Failed; },
			20000, [this, e, listener, cleanup, file, key](bool) {
				if (e->streamingStatus().phase != StreamPhase::Live) {
					const QString why = e->streamingStatus().lastError;
					listener->kill();
					cleanup();
					fail(QStringLiteral("VOD stream did not go live: ") + why);
					return;
				}
				after(6000, [this, e, listener, cleanup, file, key]() {
					const StreamStatus st = e->streamingStatus();
					QJsonObject d{{QStringLiteral("vodTrackActive"), st.vodTrackActive},
						      {QStringLiteral("service"), st.serviceName},
						      {QStringLiteral("encoder"), st.encoderName},
						      {QStringLiteral("adjustments"), QJsonArray::fromStringList(st.adjustments)}};
					m_studio->stopStreaming();
					waitFor([e]() { return e->streamingStatus().phase == StreamPhase::Idle || e->streamingStatus().phase == StreamPhase::Failed; },
						20000, [this, e, listener, cleanup, file, key, d, st](bool) mutable {
							if (!listener->waitForFinished(10000))
								listener->kill();
							d[QStringLiteral("file")] = QDir::toNativeSeparators(file);
							d[QStringLiteral("bytes")] = QFileInfo(file).size();
							d[QStringLiteral("keyInLog")] = fileContains(log::currentLogFile(), key);
							const bool idle = e->streamingStatus().phase == StreamPhase::Idle;
							cleanup();
							QFile out(QDir(m_out).filePath(QStringLiteral("last-vod-file.txt")));
							if (out.open(QIODevice::WriteOnly | QIODevice::Truncate))
								out.write(QDir::toNativeSeparators(file).toUtf8());
							const bool ok = st.vodTrackActive && idle && QFileInfo(file).size() > 0 &&
									!d.value(QStringLiteral("keyInLog")).toBool();
							ok ? pass(QStringLiteral("Twitch service with VOD track (track 2) streamed to a local listener"), d)
							   : fail(QStringLiteral("VOD track stream mismatch"), d);
						});
				});
			});
	});
}

// --- recording --------------------------------------------------------------

void QaRunner::stepRecordAv1()
{
	BroadcastEngine *e = m_studio->engine();
	ui::SettingsPage *sp = m_window->settingsPage();
	m_watchdog.start(150000);
	const ProfileConfig orig = m_studio->settings().profile();
	QString err;
	if (!sp->applyStudioPreset(&err, false)) {
		fail(QStringLiteral("Studio preset not applied: ") + err);
		return;
	}
	const QString mediaDir = QDir(m_out).filePath(QStringLiteral("media"));
	const QString scene = e->createScene(QStringLiteral("QA Tracks"), &err);
	if (scene.isEmpty()) {
		fail(QStringLiteral("Scene not created: ") + err);
		return;
	}
	e->addSource(scene, QStringLiteral("spindle_test_pattern"), QStringLiteral("QA test pattern"), QString(), &err);
	struct Tone {
		int hz;
		uint32_t mixers;
	};
	const Tone tones[] = {{440, 0x1}, {1000, 0x2}, {2500, 0x4}};
	QJsonArray toneData;
	for (const Tone &t : tones) {
		const QString path = testmedia::ensureSteadyTone(mediaDir, t.hz, &err);
		const QString name = QStringLiteral("QA tone %1 Hz").arg(t.hz);
		QJsonObject o{{QStringLiteral("local_file"), QDir::toNativeSeparators(path)},
			      {QStringLiteral("is_local_file"), true},
			      {QStringLiteral("looping"), true},
			      {QStringLiteral("restart_on_activate"), true}};
		e->addSource(scene, QStringLiteral("ffmpeg_source"), name,
			     QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)), &err);
		const QString uuid = uuidOfItem(e, scene, name);
		e->setMixers(uuid, t.mixers);
		e->setMonitoring(uuid, false, nullptr);
		toneData.append(QJsonObject{{QStringLiteral("hz"), t.hz}, {QStringLiteral("track"), int(std::log2(t.mixers)) + 1}});
	}
	// Silence global devices (desktop audio, microphone) so each track holds
	// exactly one tone.
	auto mutedGlobals = std::make_shared<QStringList>();
	for (const AudioChannelInfo &c : e->audioChannels())
		if (c.global && !c.muted && e->setMuted(c.sourceUuid, true))
			mutedGlobals->append(c.sourceUuid);
	e->setCurrentScene(scene);

	const QString dir = QDir(m_out).filePath(QStringLiteral("recordings-av1"));
	QDir().mkpath(dir);
	sp->loadFromProfile();
	sp->recordingFolder()->setText(QDir::toNativeSeparators(dir));
	if (!sp->saveOutputFromForm(&err)) {
		fail(QStringLiteral("Output not saved: ") + err);
		return;
	}
	const int seconds = std::clamp(m_script.value(QStringLiteral("av1Seconds")).toInt(10), 4, 60);
	ui::OutputBar *bar = m_window->broadcastPage()->outputBar();
	m_window->showPage(QStringLiteral("broadcast"));
	auto restore = [this, e, scene, orig, mutedGlobals]() {
		for (const QString &u : *mutedGlobals)
			e->setMuted(u, false);
		QString err;
		removeQaScene(scene);
		m_studio->applyVideo(orig.video, &err);
		m_studio->updateProfile(orig);
		m_window->settingsPage()->loadFromProfile();
	};
	after(1500, [this, e, bar, seconds, restore, toneData]() {
		bar->toggleRecording();
		waitFor([e]() { return e->recordingStatus().phase == OutputPhase::Active || e->recordingStatus().phase == OutputPhase::Failed; },
			15000, [this, e, bar, seconds, restore, toneData](bool) {
				if (e->recordingStatus().phase != OutputPhase::Active) {
					const QString why = e->recordingStatus().lastError;
					restore();
					fail(QStringLiteral("AV1 recording did not start: ") + why);
					return;
				}
				auto mid = std::make_shared<QJsonObject>();
				after(seconds * 500, [this, mid]() {
					QJsonObject stats;
					(*mid)[QStringLiteral("screenshot")] = shot(m_window, QStringLiteral("record-av1-active"), &stats);
					(*mid)[QStringLiteral("preview")] = stats;
				});
				after(seconds * 1000, [this, e, bar, restore, toneData, mid]() {
					const OutputStatus active = e->recordingStatus();
					bar->toggleRecording();
					waitFor([e]() { return e->recordingStatus().phase == OutputPhase::Inactive || e->recordingStatus().phase == OutputPhase::Failed; },
						30000, [this, e, active, restore, toneData, mid](bool) {
							const OutputStatus st = e->recordingStatus();
							const QFileInfo fi(st.path);
							QJsonObject d = *mid;
							d[QStringLiteral("path")] = QDir::toNativeSeparators(st.path);
							d[QStringLiteral("bytes")] = fi.exists() ? fi.size() : -1;
							d[QStringLiteral("encoder")] = active.encoderName;
							d[QStringLiteral("totalFrames")] = int(active.totalFrames);
							d[QStringLiteral("droppedFrames")] = int(active.droppedFrames);
							d[QStringLiteral("tones")] = toneData;
							QFile out(QDir(m_out).filePath(QStringLiteral("last-av1-recording.txt")));
							if (out.open(QIODevice::WriteOnly | QIODevice::Truncate))
								out.write(QDir::toNativeSeparators(st.path).toUtf8());
							restore();
							// At most 1 % of the frames dropped.
							const bool framesOk = active.totalFrames > 0 &&
									      qint64(active.droppedFrames) * 100 <= qint64(active.totalFrames);
							const bool ok = st.phase == OutputPhase::Inactive && fi.size() > 0 &&
									active.encoderName.contains(QLatin1String("AV1"), Qt::CaseInsensitive);
							if (ok && !framesOk)
								return fail(QStringLiteral("AV1 recording dropped %1 of %2 frames (more than 1 %)")
										    .arg(active.droppedFrames)
										    .arg(active.totalFrames),
									    d);
							ok ? pass(QStringLiteral("Recorded %1 with %2").arg(fi.fileName(), active.encoderName), d)
							   : fail(QStringLiteral("AV1 recording mismatch: ") + st.lastError, d);
						});
				});
			});
	});
}

// Stream and record at the same time with the studio preset (2560x1440 60 fps,
// NVENC AV1 CQP 18 Hybrid MP4 recording, NVENC H.264 stream), the stream going
// to a local RTMP listener with a throwaway key. Checks both outputs, their
// frame counters and what the overload diagnostics made of it.
void QaRunner::stepStreamRecord()
{
	BroadcastEngine *e = m_studio->engine();
	ui::SettingsPage *sp = m_window->settingsPage();
	if (m_script.value(QStringLiteral("ffmpeg")).toString().isEmpty()) {
		skip(QStringLiteral("No ffmpeg path in the script; local RTMP listener unavailable"));
		return;
	}
	if (!e->streamingAvailable()) {
		fail(QStringLiteral("Streaming unavailable: ") + e->streamingUnavailableReason());
		return;
	}
	m_watchdog.start(150000);
	const ProfileConfig orig = m_studio->settings().profile();
	QString err;
	if (!sp->applyStudioPreset(&err, false)) {
		fail(QStringLiteral("Studio preset not applied: ") + err);
		return;
	}
	const int port = m_script.value(QStringLiteral("rtmpPort")).toInt(19350);
	const QString server = QStringLiteral("rtmp://127.0.0.1:%1/live").arg(port);
	const QString dir = QDir(m_out).filePath(QStringLiteral("stream-record"));
	QDir().mkpath(dir);
	StreamConfig s = m_studio->settings().profile().stream;
	s.service = QStringLiteral("custom");
	s.server = server;
	s.vodTrack = false;
	s.reconnectRetries = 0;
	m_studio->updateStreamConfig(s);
	const QString key = throwawayKey(QStringLiteral("spindle-qa-both-"));
	auto restore = [this, e, orig]() {
		if (e->streamingStatus().phase != StreamPhase::Idle)
			e->cancelStreaming();
		m_studio->removeStreamKey(QStringLiteral("custom"), nullptr);
		QString err;
		m_studio->applyVideo(orig.video, &err);
		m_studio->updateProfile(orig);
		m_window->settingsPage()->loadFromProfile();
	};
	if (!m_studio->setStreamKey(QStringLiteral("custom"), key, &err)) {
		restore();
		fail(QStringLiteral("Could not store the throwaway key: ") + err);
		return;
	}
	sp->loadFromProfile();
	sp->recordingFolder()->setText(QDir::toNativeSeparators(dir));
	if (!sp->saveOutputFromForm(&err)) {
		restore();
		fail(QStringLiteral("Output not saved: ") + err);
		return;
	}
	const QString flv = QDir(dir).filePath(QStringLiteral("stream.flv"));
	QFile::remove(flv);
	QProcess *listener = startRtmpListener(server + QStringLiteral("/qa"), flv);
	if (!listener) {
		restore();
		fail(QStringLiteral("The local RTMP listener did not start"));
		return;
	}
	const int seconds = std::clamp(m_script.value(QStringLiteral("bothSeconds")).toInt(12), 6, 60);
	ui::OutputBar *bar = m_window->broadcastPage()->outputBar();
	m_window->showPage(QStringLiteral("broadcast"));
	auto d = std::make_shared<QJsonObject>();
	auto fin = [this, e, restore, listener, d, key, flv](bool ok, const QString &detail) {
		if (listener->state() != QProcess::NotRunning && !listener->waitForFinished(10000))
			listener->kill();
		(*d)[QStringLiteral("streamFileBytes")] = QFileInfo(flv).exists() ? QFileInfo(flv).size() : -1;
		const bool keyInLog = fileContains(log::currentLogFile(), key);
		const bool keyInSettings = fileContains(paths::settingsFile(), key);
		(*d)[QStringLiteral("keyInLog")] = keyInLog;
		(*d)[QStringLiteral("keyInSettings")] = keyInSettings;
		restore();
		const bool all = ok && QFileInfo(flv).size() > 0 && !keyInLog && !keyInSettings;
		all ? pass(detail, *d) : fail(detail + (keyInLog || keyInSettings ? QStringLiteral("; key leaked") : QString()), *d);
	};
	after(1500, [=]() {
		bar->toggleRecording();
		QString err;
		if (!m_studio->startStreaming(&err)) {
			if (e->recordingStatus().phase == OutputPhase::Active)
				bar->toggleRecording();
			fin(false, QStringLiteral("startStreaming refused: ") + err);
			return;
		}
		waitFor([e]() {
				const auto p = e->streamingStatus().phase;
				const auto r = e->recordingStatus().phase;
				return (p == StreamPhase::Live || p == StreamPhase::Failed) &&
				       (r == OutputPhase::Active || r == OutputPhase::Failed);
			},
			20000, [=](bool) {
				if (e->streamingStatus().phase != StreamPhase::Live ||
				    e->recordingStatus().phase != OutputPhase::Active) {
					const QString why = e->streamingStatus().lastError + QLatin1Char(' ') + e->recordingStatus().lastError;
					if (e->recordingStatus().phase == OutputPhase::Active)
						bar->toggleRecording();
					fin(false, QStringLiteral("Outputs did not both start: ") + why.trimmed());
					return;
				}
				after(seconds * 500, [this, d]() {
					(*d)[QStringLiteral("screenshot")] = shot(m_window, QStringLiteral("stream-record-active"));
				});
				// libobs's render and encoder counters run for the whole session:
				// what this step judges is what happened while both outputs ran.
				const EngineStats base = e->stats(QString());
				after(seconds * 1000, [=]() {
					const StreamStatus st = e->streamingStatus();
					const OutputStatus rec = e->recordingStatus();
					const EngineStats es = e->stats(QString());
					const qint64 lagged = qint64(es.renderLagged) - qint64(base.renderLagged);
					const qint64 rendered = qint64(es.renderTotal) - qint64(base.renderTotal);
					const qint64 skipped = qint64(es.encodeSkipped) - qint64(base.encodeSkipped);
					const qint64 encoded = qint64(es.encodeTotal) - qint64(base.encodeTotal);
					QJsonArray issues;
					for (const OverloadIssue &i : m_window->performanceStrip()->overload().active())
						issues.append(QJsonObject{{QStringLiteral("cause"), OverloadAnalyzer::causeId(i.cause)},
									  {QStringLiteral("evidence"), i.evidence}});
					(*d)[QStringLiteral("video")] = QStringLiteral("%1x%2").arg(es.outputWidth).arg(es.outputHeight);
					(*d)[QStringLiteral("fps")] = es.activeFps;
					(*d)[QStringLiteral("renderLagged")] = double(lagged); // while both ran
					(*d)[QStringLiteral("renderTotal")] = double(rendered);
					(*d)[QStringLiteral("encodeSkipped")] = double(skipped);
					(*d)[QStringLiteral("encodeTotal")] = double(encoded);
					// At most 1 % late, skipped or dropped, each against its own total.
					const bool framesOk = rendered > 0 && lagged * 100 <= rendered && encoded > 0 &&
							      skipped * 100 <= encoded && st.totalFrames > 0 &&
							      qint64(st.droppedFrames) * 100 <= qint64(st.totalFrames) &&
							      rec.totalFrames > 0 && qint64(rec.droppedFrames) * 100 <= qint64(rec.totalFrames);
					(*d)[QStringLiteral("framesOk")] = framesOk;
					(*d)[QStringLiteral("streamEncoder")] = st.encoderName;
					(*d)[QStringLiteral("streamSize")] = QStringLiteral("%1x%2").arg(st.width).arg(st.height);
					(*d)[QStringLiteral("streamKbps")] = std::round(st.kbps);
					(*d)[QStringLiteral("streamFrames")] = int(st.totalFrames);
					(*d)[QStringLiteral("streamDropped")] = int(st.droppedFrames);
					(*d)[QStringLiteral("recordEncoder")] = rec.encoderName;
					(*d)[QStringLiteral("recordFrames")] = int(rec.totalFrames);
					(*d)[QStringLiteral("recordDropped")] = int(rec.droppedFrames);
					(*d)[QStringLiteral("overloadFindings")] = issues;
					bar->toggleRecording();
					m_studio->stopStreaming();
					waitFor([e]() {
							const auto p = e->streamingStatus().phase;
							const auto r = e->recordingStatus().phase;
							return (p == StreamPhase::Idle || p == StreamPhase::Failed) &&
							       (r == OutputPhase::Inactive || r == OutputPhase::Failed);
						},
						30000, [=](bool) {
							const OutputStatus done = e->recordingStatus();
							const QFileInfo fi(done.path);
							(*d)[QStringLiteral("recordFile")] = fi.fileName();
							(*d)[QStringLiteral("recordBytes")] = fi.exists() ? fi.size() : -1;
							QFile out(QDir(m_out).filePath(QStringLiteral("last-stream-record.txt")));
							if (out.open(QIODevice::WriteOnly | QIODevice::Truncate))
								out.write((QDir::toNativeSeparators(done.path) + QLatin1Char('\n') +
									   QDir::toNativeSeparators(flv))
										  .toUtf8());
							const bool outputsOk = e->streamingStatus().phase == StreamPhase::Idle &&
									       done.phase == OutputPhase::Inactive && fi.size() > 0 &&
									       rec.encoderName.contains(QLatin1String("AV1"), Qt::CaseInsensitive) &&
									       st.encoderName.contains(QLatin1String("264"));
							const bool ok = outputsOk && framesOk;
							if (outputsOk && !framesOk)
								return fin(false, QStringLiteral("More than 1 % of frames late, skipped or dropped "
												 "(lagged %1 of %2, skipped %3 of %4, stream %5 of %6, "
												 "recording %7 of %8)")
											  .arg(lagged)
											  .arg(rendered)
											  .arg(skipped)
											  .arg(encoded)
											  .arg(st.droppedFrames)
											  .arg(st.totalFrames)
											  .arg(rec.droppedFrames)
											  .arg(rec.totalFrames));
							fin(ok, ok ? QStringLiteral("Streamed (%1, %2 dropped of %3) and recorded (%4, %5 dropped of %6) together; %7 overload finding(s)")
									     .arg(st.encoderName)
									     .arg(st.droppedFrames)
									     .arg(st.totalFrames)
									     .arg(rec.encoderName)
									     .arg(rec.droppedFrames)
									     .arg(rec.totalFrames)
									     .arg(issues.size())
								   : QStringLiteral("Simultaneous stream and recording mismatch"));
						});
				});
			});
	});
}

// --- sources ----------------------------------------------------------------

void QaRunner::stepBrowserSource()
{
	BroadcastEngine *e = m_studio->engine();
	const QString url = m_script.value(QStringLiteral("browserUrl")).toString();
	if (url.isEmpty()) {
		skip(QStringLiteral("No browserUrl in the script"));
		return;
	}
	if (!e->isSourceTypeAvailable(QStringLiteral("browser_source"))) {
		fail(QStringLiteral("browser_source is not registered"));
		return;
	}
	QString err;
	const QString scene = e->createScene(QStringLiteral("QA Browser"), &err);
	QJsonObject settings{{QStringLiteral("url"), url},
			     {QStringLiteral("is_local_file"), false},
			     {QStringLiteral("width"), 1920},
			     {QStringLiteral("height"), 1080},
			     {QStringLiteral("fps"), 60},
			     {QStringLiteral("reroute_audio"), true},
			     {QStringLiteral("webpage_control_level"), 3}};
	const int64_t item = e->addSource(scene, QStringLiteral("browser_source"), QStringLiteral("QA overlay"),
					  QString::fromUtf8(QJsonDocument(settings).toJson(QJsonDocument::Compact)), &err);
	const QString uuid = uuidOfItem(e, scene, QStringLiteral("QA overlay"));
	auto level = [e, uuid]() {
		const QJsonObject s = QJsonDocument::fromJson(e->sourceSettingsJson(uuid).toUtf8()).object();
		return QPair<int, int>(s.value(QStringLiteral("webpage_control_level")).toInt(-1),
				       s.value(QStringLiteral("spindle_original_webpage_control_level")).toInt(-1));
	};
	QJsonObject d;
	d[QStringLiteral("created")] = item != 0;
	const auto created = level();
	d[QStringLiteral("levelAfterCreate")] = created.first;
	d[QStringLiteral("originalKept")] = created.second;
	e->setCurrentScene(scene);
	m_window->showPage(QStringLiteral("broadcast"));
	after(7000, [this, e, scene, uuid, level, d]() mutable {
		QJsonObject stats;
		// The screenshot may show private overlay content: it stays in the QA folder only.
		d[QStringLiteral("screenshot")] = shot(m_window, QStringLiteral("browser-source"), &stats);
		d[QStringLiteral("preview")] = stats;
		QString err;
		e->updateSourceSettings(uuid, QStringLiteral(R"({"webpage_control_level":5})"), &err);
		after(500, [this, e, scene, uuid, level, d]() mutable {
			const auto updated = level();
			d[QStringLiteral("levelAfterUpdate")] = updated.first;
			const int helpers = countProcesses(QStringLiteral("obs-browser-page.exe"));
			d[QStringLiteral("browserHelperProcesses")] = helpers;
			procstats::Sampler sampler;
			const procstats::Totals t = sampler.sample();
			d[QStringLiteral("familyProcesses")] = t.processCount;
			d[QStringLiteral("familyPrivateBytes")] = qint64(t.privateBytes);
			QString err;
			removeQaScene(scene);
			const double stddev = d.value(QStringLiteral("preview")).toObject().value(QStringLiteral("stddevLuma")).toDouble();
			const bool ok = d.value(QStringLiteral("created")).toBool() &&
					d.value(QStringLiteral("levelAfterCreate")).toInt() == 1 &&
					d.value(QStringLiteral("originalKept")).toInt() == 3 && updated.first == 1 &&
					helpers > 0 && stddev > 2.0;
			ok ? pass(QStringLiteral("Browser source rendered (%1 helper process(es)); control level held at 1")
					  .arg(helpers),
				  d)
			   : fail(QStringLiteral("Browser source mismatch"), d);
		});
	});
}

void QaRunner::stepMedia()
{
	BroadcastEngine *e = m_studio->engine();
	const QString webm = m_script.value(QStringLiteral("alphaWebm")).toString();
	const QString mp4 = m_script.value(QStringLiteral("loopMp4")).toString();
	if (webm.isEmpty() || mp4.isEmpty()) {
		skip(QStringLiteral("No alphaWebm/loopMp4 in the script"));
		return;
	}
	QString err;
	const QString scene = e->createScene(QStringLiteral("QA Media"), &err);
	auto add = [&](const QString &name, const QString &file) {
		QJsonObject o{{QStringLiteral("local_file"), QDir::toNativeSeparators(file)},
			      {QStringLiteral("is_local_file"), true},
			      {QStringLiteral("looping"), true}};
		return e->addSource(scene, QStringLiteral("ffmpeg_source"), name,
				    QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)), &err);
	};
	const bool okMp4 = add(QStringLiteral("QA loop MP4"), mp4) != 0;
	const bool okWebm = add(QStringLiteral("QA alpha WebM"), webm) != 0;
	e->setCurrentScene(scene);
	m_window->showPage(QStringLiteral("broadcast"));
	after(3500, [this, e, scene, okMp4, okWebm]() {
		QJsonObject stats;
		QJsonObject d{{QStringLiteral("mp4Added"), okMp4}, {QStringLiteral("webmAdded"), okWebm}};
		d[QStringLiteral("screenshot")] = shot(m_window, QStringLiteral("media-alpha"), &stats);
		d[QStringLiteral("preview")] = stats;
		int missing = 0;
		for (const SceneItemInfo &it : e->sceneItems(scene))
			missing += it.missingFiles;
		d[QStringLiteral("missingFiles")] = missing;
		QString err;
		removeQaScene(scene);
		const bool ok = okMp4 && okWebm && missing == 0 &&
				stats.value(QStringLiteral("stddevLuma")).toDouble() > 2.0;
		ok ? pass(QStringLiteral("Looping MP4 and alpha WebM playing in one scene"), d)
		   : fail(QStringLiteral("Media sources mismatch"), d);
	});
}

void QaRunner::stepTestPattern()
{
	BroadcastEngine *e = m_studio->engine();
	QString err;
	const QString scene = e->createScene(QStringLiteral("QA Pattern"), &err);
	const bool added = e->addSource(scene, QStringLiteral("spindle_test_pattern"), QStringLiteral("QA pattern"),
					QString(), &err) != 0;
	e->setCurrentScene(scene);
	m_window->showPage(QStringLiteral("broadcast"));
	after(1500, [this, e, scene, added]() {
		const QImage a = previewGrab();
		after(700, [this, e, scene, added, a]() {
			const QImage b = previewGrab();
			QJsonObject d{{QStringLiteral("added"), added}};
			double changed = 0;
			if (!a.isNull() && a.size() == b.size()) {
				int diff = 0, n = 0;
				for (int y = 0; y < a.height(); y += 4)
					for (int x = 0; x < a.width(); x += 4, ++n)
						if (a.pixel(x, y) != b.pixel(x, y))
							++diff;
				changed = n ? 100.0 * diff / n : 0;
			}
			d[QStringLiteral("changedPercent")] = std::round(changed * 100) / 100;
			d[QStringLiteral("screenshot")] = shot(m_window, QStringLiteral("test-pattern"));
			QString err;
			removeQaScene(scene);
			const bool ok = added && changed > 0.2;
			ok ? pass(QStringLiteral("Test pattern moves (%1% of sampled preview pixels changed in 0.7 s)").arg(changed, 0, 'f', 2), d)
			   : fail(QStringLiteral("Test pattern did not change between frames"), d);
		});
	});
}

void QaRunner::stepFilters()
{
	BroadcastEngine *e = m_studio->engine();
	QString target;
	for (const AudioChannelInfo &c : e->audioChannels())
		if (c.typeId.startsWith(QLatin1String("ffmpeg_source"))) {
			target = c.sourceUuid;
			break;
		}
	if (target.isEmpty() && !e->audioChannels().isEmpty())
		target = e->audioChannels().first().sourceUuid;
	if (target.isEmpty()) {
		fail(QStringLiteral("No audio source to filter"));
		return;
	}
	QJsonObject d;
	QStringList types;
	for (const FilterTypeInfo &t : e->filterTypes(true))
		types << t.id;
	d[QStringLiteral("audioFilterTypes")] = QJsonArray::fromStringList(types);
	const QList<QPair<QString, QString>> chain = {
		{QStringLiteral("noise_suppress_filter"), QStringLiteral(R"({"method":"rnnoise"})")},
		{QStringLiteral("noise_gate_filter"), QString()},
		{QStringLiteral("basic_eq_filter"), QString()},
		{QStringLiteral("compressor_filter"), QString()},
		{QStringLiteral("limiter_filter"), QString()},
		{QStringLiteral("gain_filter"), QStringLiteral(R"({"db":-3.0})")},
	};
	const int before = int(e->filters(target).size());
	QStringList added;
	QStringList addErrors;
	for (const auto &f : chain) {
		QString typeId;
		for (const FilterTypeInfo &t : e->filterTypes(true))
			if (t.id.startsWith(f.first))
				typeId = t.id;
		if (typeId.isEmpty()) {
			addErrors << f.first + QStringLiteral(": type missing");
			continue;
		}
		QString err;
		if (e->addFilter(target, typeId, QStringLiteral("QA ") + f.first, f.second, &err))
			added << QStringLiteral("QA ") + f.first;
		else
			addErrors << f.first + QStringLiteral(": ") + err;
	}
	auto names = [e, target]() {
		QStringList n;
		for (const FilterInfo &f : e->filters(target))
			n << f.name;
		return n;
	};
	d[QStringLiteral("added")] = QJsonArray::fromStringList(added);
	d[QStringLiteral("addErrors")] = QJsonArray::fromStringList(addErrors);
	d[QStringLiteral("orderAfterAdd")] = QJsonArray::fromStringList(names());
	const bool moved = e->moveFilter(target, QStringLiteral("QA limiter_filter"), -1);
	const QStringList afterMove = names();
	d[QStringLiteral("orderAfterMove")] = QJsonArray::fromStringList(afterMove);
	const bool limiterBeforeCompressor = afterMove.indexOf(QStringLiteral("QA limiter_filter")) <
					     afterMove.indexOf(QStringLiteral("QA compressor_filter"));
	e->setFilterEnabled(target, QStringLiteral("QA noise_gate_filter"), false);
	bool gateDisabled = false;
	for (const FilterInfo &f : e->filters(target))
		if (f.name == QLatin1String("QA noise_gate_filter"))
			gateDisabled = !f.enabled;
	d[QStringLiteral("gateBypassed")] = gateDisabled;
	for (const QString &n : added)
		e->removeFilter(target, n);
	const int afterRemove = int(e->filters(target).size());
	d[QStringLiteral("filtersAfterRemove")] = afterRemove;
	const bool ok = added.size() == chain.size() && moved && limiterBeforeCompressor && gateDisabled &&
			afterRemove == before;
	ok ? pass(QStringLiteral("RNNoise, gate, EQ, compressor, limiter and gain added, reordered, bypassed and removed"), d)
	   : fail(QStringLiteral("Filter chain mismatch"), d);
}

void QaRunner::stepTransitions()
{
	BroadcastEngine *e = m_studio->engine();
	const TransitionConfig orig = m_studio->settings().profile().transition;
	const QString stinger = m_script.value(QStringLiteral("stingerFile")).toString();
	const QVector<SceneInfo> scenes = e->scenes();
	if (scenes.size() < 2) {
		fail(QStringLiteral("Needs two scenes"));
		return;
	}
	auto types = std::make_shared<QStringList>();
	for (const QString &t : e->transitionTypes())
		types->append(t);
	auto results = std::make_shared<QJsonArray>();
	auto index = std::make_shared<int>(-1);
	auto next = std::make_shared<std::function<void()>>();
	const QString a = scenes.at(0).uuid;
	const QString b = scenes.at(1).uuid;
	*next = [this, e, types, results, index, next, a, b, stinger, orig]() {
		if (++*index >= types->size()) {
			e->applyTransition(orig);
			e->setCurrentScene(mainSceneUuid().isEmpty() ? a : mainSceneUuid());
			bool ok = !results->isEmpty();
			int checked = 0;
			QStringList skipped;
			for (const QJsonValue &v : *results) {
				const QJsonObject o = v.toObject();
				if (o.value(QStringLiteral("skipped")).toBool()) {
					skipped << o.value(QStringLiteral("type")).toString();
					continue;
				}
				++checked;
				ok = ok && o.value(QStringLiteral("ok")).toBool();
			}
			const QJsonObject d{{QStringLiteral("transitions"), *results}};
			const QString note = skipped.isEmpty()
						     ? QString()
						     : QStringLiteral(" (not checked: %1, no stinger file in the script)")
							       .arg(skipped.join(QStringLiteral(", ")));
			ok && checked > 0
				? pass(QStringLiteral("%1 transition type(s) switched scenes as themselves%2").arg(checked).arg(note), d)
				: fail(QStringLiteral("A transition did not complete, or was replaced by a cut%1").arg(note), d);
			return;
		}
		const QString type = types->at(*index);
		TransitionConfig t;
		t.type = type;
		t.durationMs = 300;
		QJsonObject s;
		if (type == QLatin1String("swipe_transition") || type == QLatin1String("slide_transition"))
			s.insert(QStringLiteral("direction"), QStringLiteral("right"));
		if (type == QLatin1String("obs_stinger_transition")) {
			if (stinger.isEmpty() || !QFileInfo::exists(stinger)) {
				results->append(QJsonObject{{QStringLiteral("type"), type}, {QStringLiteral("skipped"), true}});
				(*next)();
				return;
			}
			s.insert(QStringLiteral("path"), QDir::toNativeSeparators(stinger));
			s.insert(QStringLiteral("tp_type"), 0);
			s.insert(QStringLiteral("transition_point"), 400);
		}
		t.settingsJson = s.isEmpty() ? QString() : QString::fromUtf8(QJsonDocument(s).toJson(QJsonDocument::Compact));
		e->applyTransition(t);
		e->setCurrentScene(a);
		after(500, [this, e, type, results, next, a, b]() {
			e->setCurrentScene(b);
			// What libobs is doing now: the requested type is the program output,
			// and it animates (a cut does not); the engine's own note of the
			// switch would name the transition even after a silent cut.
			const TransitionProbe probe = probeTransitionTo(b);
			const bool isCut = type == QLatin1String("cut_transition");
			const bool asRequested = probe.output && probe.id == type && (isCut ? !probe.animating : probe.animating);
			after(1600, [this, e, type, results, next, b, probe, asRequested]() {
				const bool ok = e->currentSceneUuid() == b && asRequested;
				QJsonObject r{{QStringLiteral("type"), type},
					      {QStringLiteral("ok"), ok},
					      {QStringLiteral("outputTransition"), probe.id},
					      {QStringLiteral("animated"), probe.animating}};
				if (type == QLatin1String("obs_stinger_transition"))
					r[QStringLiteral("screenshot")] = shot(m_window, QStringLiteral("transition-stinger"));
				results->append(r);
				(*next)();
			});
		});
	};
	m_window->showPage(QStringLiteral("broadcast"));
	(*next)();
}

// --- security ---------------------------------------------------------------

void QaRunner::stepRedaction()
{
	const QString registered = QStringLiteral("spindle_fake_registered_") + randomAlnum(24);
	const QString streamKeyShape = QStringLiteral("live_123456789_") + randomAlnum(30);
	const QString oauthShape = QStringLiteral("oauth:") + randomAlnum(30);
	const QString bearer = randomAlnum(30);
	log::registerSecret(registered);
	log::info("[qa] redaction probe: %s", registered.toUtf8().constData());
	log::info("[qa] redaction probe: key=%s", streamKeyShape.toUtf8().constData());
	log::info("[qa] redaction probe: %s", oauthShape.toUtf8().constData());
	log::info("[qa] redaction probe: Authorization: Bearer %s", bearer.toUtf8().constData());
	QJsonObject d;
	const QString logFile = log::currentLogFile();
	d[QStringLiteral("registeredInLog")] = fileContains(logFile, registered);
	d[QStringLiteral("streamKeyShapeInLog")] = fileContains(logFile, streamKeyShape);
	d[QStringLiteral("oauthShapeInLog")] = fileContains(logFile, oauthShape);
	d[QStringLiteral("bearerInLog")] = fileContains(logFile, bearer);

	const QString home = QDir::toNativeSeparators(QDir::homePath());
	const QString probe = QStringLiteral("rtmp://ingest.example/app/privatepath?token=abc %1\\Videos\\x.mp4 %2")
				      .arg(home, registered);
	const QString clean = diagnostics::sanitize(probe);
	d[QStringLiteral("sanitizeKeepsHost")] = clean.contains(QLatin1String("ingest.example"));
	d[QStringLiteral("sanitizeDropsPath")] = !clean.contains(QLatin1String("privatepath"));
	d[QStringLiteral("sanitizeDropsHome")] = !clean.contains(home, Qt::CaseInsensitive);
	d[QStringLiteral("sanitizeDropsSecret")] = !clean.contains(registered);

	const QString report = QDir(m_out).filePath(QStringLiteral("diagnostics-export.txt"));
	QString err;
	const bool exported = diagnostics::exportReport(m_studio, report, &err);
	d[QStringLiteral("exported")] = exported;
	d[QStringLiteral("exportHasSecret")] = fileContains(report, registered) || fileContains(report, streamKeyShape);
	d[QStringLiteral("exportHasHome")] = fileContains(report, QDir::homePath()) || fileContains(report, home);
	log::forgetSecret(registered);
	const bool ok = !d.value(QStringLiteral("registeredInLog")).toBool() &&
			!d.value(QStringLiteral("streamKeyShapeInLog")).toBool() &&
			!d.value(QStringLiteral("oauthShapeInLog")).toBool() && !d.value(QStringLiteral("bearerInLog")).toBool() &&
			d.value(QStringLiteral("sanitizeKeepsHost")).toBool() &&
			d.value(QStringLiteral("sanitizeDropsPath")).toBool() &&
			d.value(QStringLiteral("sanitizeDropsHome")).toBool() &&
			d.value(QStringLiteral("sanitizeDropsSecret")).toBool() && exported &&
			!d.value(QStringLiteral("exportHasSecret")).toBool() && !d.value(QStringLiteral("exportHasHome")).toBool();
	ok ? pass(QStringLiteral("Secrets and secret-shaped values scrubbed from the log and the diagnostics export"), d)
	   : fail(QStringLiteral("Redaction mismatch"), d);
}

void QaRunner::stepSecrets()
{
	const QString name = QStringLiteral("qa/probe");
	const QByteArray value = (QStringLiteral("spindle-qa-secret-") + randomAlnum(20)).toUtf8();
	QString err;
	QJsonObject d;
	d[QStringLiteral("target")] = secrets::targetName(name);
	d[QStringLiteral("isolatedNamespace")] = secrets::targetName(name).contains(QLatin1String("Isolated"));
	const bool wrote = secrets::write(name, value, &err);
	const auto back = secrets::read(name, &err);
	const bool roundTrip = back && *back == value;
	const bool existed = secrets::exists(name);
	const bool removed = secrets::remove(name, &err);
	const bool gone = !secrets::exists(name);
	m_studio->saveSettings();
	const bool inSettings = fileContains(paths::settingsFile(), QString::fromUtf8(value));
	const bool inLog = fileContains(log::currentLogFile(), QString::fromUtf8(value));
	d[QStringLiteral("wrote")] = wrote;
	d[QStringLiteral("roundTrip")] = roundTrip;
	d[QStringLiteral("existed")] = existed;
	d[QStringLiteral("removed")] = removed && gone;
	d[QStringLiteral("inSettings")] = inSettings;
	d[QStringLiteral("inLog")] = inLog;
	const bool ok = d.value(QStringLiteral("isolatedNamespace")).toBool() && wrote && roundTrip && existed && removed &&
			gone && !inSettings && !inLog;
	ok ? pass(QStringLiteral("Credential Manager write/read/delete in the isolated QA namespace; value never in "
				 "settings or log"),
		  d)
	   : fail(QStringLiteral("Credential store mismatch: ") + err, d);
}

// Twitch broker, offline only: unit self-tests, injected (fake) Activity
// events, EventSub de-duplication through the real dispatch path, and no
// sign-in state or token material in settings or the log. No request is
// made to Twitch from this step.
void QaRunner::stepTwitch()
{
	QJsonObject d;
	QStringList lines;
	const bool selfOk = twitch::runTwitchSelfTests(&lines);
	int passed = 0, failed = 0;
	QJsonArray failures;
	for (const QString &l : std::as_const(lines)) {
		if (l.startsWith(QLatin1String("PASS")))
			++passed;
		else if (l.startsWith(QLatin1String("FAIL"))) {
			++failed;
			failures.append(l);
		}
	}
	d[QStringLiteral("selfTestsPassed")] = passed;
	d[QStringLiteral("selfTestsFailed")] = failed;
	if (!failures.isEmpty())
		d[QStringLiteral("selfTestFailures")] = failures;
	log::info("[qa] twitch self-tests: %d passed, %d failed", passed, failed);

	twitch::TwitchBroker *broker = twitch::TwitchBroker::instance();
	auto *activity = qobject_cast<ui::ActivityPage *>(m_window->page(QStringLiteral("activity")));
	d[QStringLiteral("broker")] = broker != nullptr;
	d[QStringLiteral("activityPage")] = activity != nullptr;
	if (!broker || !activity) {
		fail(QStringLiteral("Twitch broker or Activity page missing"), d);
		return;
	}
	d[QStringLiteral("state")] = int(broker->state());
	d[QStringLiteral("signedIn")] = broker->state() == twitch::ConnectionState::Connected;

	m_window->showPage(QStringLiteral("activity"));
	const int before = activity->rowCount();
	// Channel events are listed; since Stage 3 chat messages belong to the
	// Chat page, so a test chat message must not add a row here.
	const QStringList kinds = {QStringLiteral("follow"), QStringLiteral("sub"),   QStringLiteral("resub"),
				   QStringLiteral("gift"),   QStringLiteral("cheer"), QStringLiteral("raid"),
				   QStringLiteral("redemption")};
	for (const QString &k : kinds)
		activity->sendTestEvent(k);
	activity->sendTestEvent(QStringLiteral("chat"));

	// Same EventSub notification twice: the second must be dropped.
	const QString id = QStringLiteral("qa-dup-") + randomAlnum(10);
	const QString ts = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
	QJsonObject meta{{QStringLiteral("message_id"), id},
			 {QStringLiteral("message_type"), QStringLiteral("notification")},
			 {QStringLiteral("message_timestamp"), ts},
			 {QStringLiteral("subscription_type"), QStringLiteral("channel.follow")},
			 {QStringLiteral("subscription_version"), QStringLiteral("2")}};
	QJsonObject sub{{QStringLiteral("id"), QStringLiteral("qa-sub")},
			{QStringLiteral("type"), QStringLiteral("channel.follow")},
			{QStringLiteral("version"), QStringLiteral("2")},
			{QStringLiteral("status"), QStringLiteral("enabled")}};
	QJsonObject ev{{QStringLiteral("user_id"), QStringLiteral("1")},
		       {QStringLiteral("user_login"), QStringLiteral("qa_viewer")},
		       {QStringLiteral("user_name"), QStringLiteral("QA_Viewer")},
		       {QStringLiteral("followed_at"), ts}};
	QJsonObject msg{{QStringLiteral("metadata"), meta},
			{QStringLiteral("payload"), QJsonObject{{QStringLiteral("subscription"), sub},
								 {QStringLiteral("event"), ev}}}};
	const QByteArray raw = QJsonDocument(msg).toJson(QJsonDocument::Compact);
	const bool first = broker->eventSub()->handleMessageForTesting(raw);
	const bool second = broker->eventSub()->handleMessageForTesting(raw);
	// A stale message (older than ten minutes) must be rejected too.
	meta[QStringLiteral("message_id")] = id + QStringLiteral("-old");
	meta[QStringLiteral("message_timestamp")] =
		QDateTime::currentDateTimeUtc().addSecs(-3600).toString(Qt::ISODateWithMs);
	msg[QStringLiteral("metadata")] = meta;
	const bool stale = broker->eventSub()->handleMessageForTesting(QJsonDocument(msg).toJson(QJsonDocument::Compact));
	d[QStringLiteral("dedupFirstAccepted")] = first;
	d[QStringLiteral("dedupSecondAccepted")] = second;
	d[QStringLiteral("staleAccepted")] = stale;

	after(800, [this, d, activity, broker, before, kinds, selfOk, first, second, stale]() mutable {
		broker->eventSub()->drainQueue();
		after(300, [this, d, activity, before, kinds, selfOk, first, second, stale]() mutable {
			const int added = activity->rowCount() - before;
			d[QStringLiteral("rowsAdded")] = added;
			const QString png = shot(m_window, QStringLiteral("activity-fake-events"));
			d[QStringLiteral("screenshot")] = QFileInfo(png).fileName();
			m_studio->saveSettings();
			const bool tokenish = fileContains(paths::settingsFile(), QStringLiteral("access_token")) ||
					      fileContains(paths::settingsFile(), QStringLiteral("refresh_token"));
			d[QStringLiteral("tokenFieldsInSettings")] = tokenish;
			// Exactly the listed kinds plus the one EventSub follow: no chat row.
			const bool ok = selfOk && first && !second && !stale && added == kinds.size() + 1 && !tokenish;
			m_window->showPage(QStringLiteral("broadcast"));
			ok ? pass(QStringLiteral("Twitch broker offline checks: self-tests, fake events in Activity, "
						 "EventSub de-duplication and age check, no tokens in settings"),
				  d)
			   : fail(QStringLiteral("Twitch broker offline check mismatch"), d);
		});
	});
}

// Music, read-only: unit self-tests on fixture databases, then the Music page
// opens with the real services. Nothing is sent to the media session and the
// Spindle database is only opened read-only; the screenshot stays in the QA
// output folder because it can show the current track and request queue.
void QaRunner::stepMusic()
{
	QJsonObject d;
	QStringList lines;
	const bool selfOk = music::runMusicSelfTests(m_out, &lines);
	int passed = 0, failed = 0;
	QJsonArray failures;
	for (const QString &l : std::as_const(lines)) {
		if (l.startsWith(QLatin1String("PASS")))
			++passed;
		else if (l.startsWith(QLatin1String("FAIL"))) {
			++failed;
			failures.append(l);
		}
	}
	d[QStringLiteral("selfTestsPassed")] = passed;
	d[QStringLiteral("selfTestsFailed")] = failed;
	if (!failures.isEmpty())
		d[QStringLiteral("selfTestFailures")] = failures;
	{
		QSaveFile f(QDir(m_out).filePath(QStringLiteral("music-selftest.txt")));
		if (f.open(QIODevice::WriteOnly)) {
			f.write(lines.join(QLatin1Char('\n')).toUtf8());
			f.commit();
		}
	}
	d[QStringLiteral("tonearmSourceAvailable")] =
		m_studio->engine()->isSourceTypeAvailable(QStringLiteral("tonearm_now_playing"));

	auto *np = m_window->nowPlaying();
	auto *queue = m_window->spindleQueue();
	if (!np || !queue || !m_window->page(QStringLiteral("music"))) {
		fail(QStringLiteral("Music services or page missing"), d);
		return;
	}
	m_window->showPage(QStringLiteral("music"));
	after(2500, [this, d, np, queue, selfOk]() mutable {
		d[QStringLiteral("nowPlayingRunning")] = np->isRunning();
		d[QStringLiteral("nowPlayingAvailable")] = np->current().available;
		d[QStringLiteral("nowPlayingHasTrack")] = np->current().hasTrack();
		d[QStringLiteral("spindleStatus")] = int(queue->status());
		d[QStringLiteral("spindleRequests")] = int(queue->requests().size());
		const QString png = shot(m_window, QStringLiteral("music-local-only"));
		d[QStringLiteral("screenshot")] = QFileInfo(png).fileName();
		m_window->showPage(QStringLiteral("broadcast"));
		after(500, [this, d, np, selfOk]() mutable {
			d[QStringLiteral("nowPlayingStoppedOnHide")] = !np->isRunning();
			const bool ok = selfOk && d.value(QStringLiteral("nowPlayingRunning")).toBool() &&
					d.value(QStringLiteral("nowPlayingStoppedOnHide")).toBool();
			ok ? pass(QStringLiteral("Music self-tests pass; Music page reads now playing and the Spindle queue "
						 "read-only and stops reading when hidden"),
				  d)
			   : fail(QStringLiteral("Music check mismatch"), d);
		});
	});
}

// Assets: unit self-tests on media generated inside the QA output folder,
// then the Assets page opens on the QA configuration's own (empty) library.
// Nothing outside the QA folders is indexed.
void QaRunner::stepAssets()
{
	QJsonObject d;
	QStringList lines;
	const bool selfOk = assets::runAssetsSelfTests(m_out, &lines);
	int passed = 0, failed = 0, skipped = 0;
	QJsonArray failures;
	for (const QString &l : std::as_const(lines)) {
		if (l.startsWith(QLatin1String("PASS")))
			++passed;
		else if (l.startsWith(QLatin1String("SKIP")))
			++skipped;
		else if (l.startsWith(QLatin1String("FAIL"))) {
			++failed;
			failures.append(l);
		}
	}
	d[QStringLiteral("selfTestsPassed")] = passed;
	d[QStringLiteral("selfTestsFailed")] = failed;
	d[QStringLiteral("selfTestsSkipped")] = skipped;
	if (!failures.isEmpty())
		d[QStringLiteral("selfTestFailures")] = failures;
	{
		QSaveFile f(QDir(m_out).filePath(QStringLiteral("assets-selftest.txt")));
		if (f.open(QIODevice::WriteOnly)) {
			f.write(lines.join(QLatin1Char('\n')).toUtf8());
			f.commit();
		}
	}
	assets::AssetLibrary *library = m_window->assetLibrary();
	if (!library || !m_window->page(QStringLiteral("assets"))) {
		fail(QStringLiteral("Asset library or Assets page missing"), d);
		return;
	}
	d[QStringLiteral("libraryInConfigDir")] =
		QDir::cleanPath(library->storageDir()).startsWith(QDir::cleanPath(paths::configDir()), Qt::CaseInsensitive);

	// A small folder of generated media, so the page shows a real grid.
	const QString demo = QDir(m_out).filePath(QStringLiteral("assets-demo"));
	QDir().mkpath(demo);
	testmedia::ensureTestCard(demo);
	testmedia::ensureTone(demo);
	testmedia::ensureSteadyTone(demo, 440);
	{
		QSaveFile f(QDir(demo).filePath(QStringLiteral("lower-third.html")));
		if (f.open(QIODevice::WriteOnly)) {
			f.write("<!doctype html><title>Lower third</title><p>Local test overlay</p>\n");
			f.commit();
		}
	}
	QString addError;
	library->setBlockingScans(true);
	const bool added = library->folder(demo) || library->addFolder(demo, false, &addError);
	library->setBlockingScans(false);
	d[QStringLiteral("demoFolderAdded")] = added;
	if (!added)
		d[QStringLiteral("demoFolderError")] = addError;
	d[QStringLiteral("demoAssets")] = library->assetCountIn(demo);
	m_window->showPage(QStringLiteral("assets"));
	after(2500, [this, d, library, selfOk]() mutable {
		d[QStringLiteral("libraryFolders")] = int(library->folders().size());
		const QString png = shot(m_window, QStringLiteral("assets-page"));
		d[QStringLiteral("screenshot")] = QFileInfo(png).fileName();
		m_window->showPage(QStringLiteral("broadcast"));
		const bool ok = selfOk && d.value(QStringLiteral("libraryInConfigDir")).toBool() &&
				d.value(QStringLiteral("demoAssets")).toInt() >= 4;
		ok ? pass(QStringLiteral("Assets self-tests pass; a generated folder is indexed; the library lives in the "
					 "app's own configuration"),
			  d)
		   : fail(QStringLiteral("Assets check mismatch"), d);
	});
}

// The Go Live sheet is the only way the UI starts a stream. This step opens
// it and always cancels it: it never presses a start button and never calls
// startStreaming. Checks: a stream key is required before the sheet is
// offered; the key is never shown; the public and Twitch wording; Enhanced
// Broadcasting is disclosed as not used; "Not now" is the default button and
// the start button is never default; the stream stays idle throughout.
// The custom server uses the reserved .invalid domain, and no Twitch key is
// stored.
void QaRunner::stepGoLiveSheet()
{
	BroadcastEngine *e = m_studio->engine();
	if (!e->streamingAvailable()) {
		fail(QStringLiteral("Streaming unavailable: ") + e->streamingUnavailableReason());
		return;
	}
	const StreamConfig orig = m_studio->settings().profile().stream;
	auto d = std::make_shared<QJsonObject>();
	auto idleThroughout = std::make_shared<bool>(e->streamingStatus().phase == StreamPhase::Idle);
	auto conn = std::make_shared<QMetaObject::Connection>(
		connect(e, &BroadcastEngine::streamingStatusChanged, this, [idleThroughout](const StreamStatus &st) {
			if (st.phase != StreamPhase::Idle)
				*idleThroughout = false;
		}));

	// 1. Without a key the sheet is not offered.
	StreamConfig s = orig;
	s.service = QStringLiteral("custom");
	s.server = QStringLiteral("rtmp://ingest.example.invalid/live");
	m_studio->updateStreamConfig(s);
	m_studio->removeStreamKey(QStringLiteral("custom"), nullptr);
	QString reason;
	(*d)[QStringLiteral("offeredWithoutKey")] = ui::GoLiveDialog::canOffer(m_studio, &reason);
	(*d)[QStringLiteral("reasonWithoutKey")] = reason;

	const QString key = throwawayKey(QStringLiteral("spindle-qa-sheet-"));
	QString err;
	if (!m_studio->setStreamKey(QStringLiteral("custom"), key, &err)) {
		disconnect(*conn);
		m_studio->updateStreamConfig(orig);
		fail(QStringLiteral("Could not store the throwaway key: ") + err);
		return;
	}
	(*d)[QStringLiteral("offeredWithKey")] = ui::GoLiveDialog::canOffer(m_studio, &reason);

	// Opens the sheet, inspects it, screenshots it and cancels it.
	auto inspect = [this, key](const QString &name) {
		QJsonObject r;
		auto *dlg = new ui::GoLiveDialog(m_studio, QString(), m_window);
		dlg->setAttribute(Qt::WA_DeleteOnClose);
		dlg->show();
		QApplication::processEvents();
		QStringList texts;
		for (QLabel *l : dlg->findChildren<QLabel *>())
			texts << l->text();
		for (QAbstractButton *b : dlg->findChildren<QAbstractButton *>())
			texts << b->text();
		const QString all = texts.join(QLatin1Char('\n'));
		r[QStringLiteral("keyShown")] = all.contains(key);
		r[QStringLiteral("heading")] = texts.value(0);
		r[QStringLiteral("public")] = all.contains(QLatin1String("public broadcast"));
		r[QStringLiteral("enhancedBroadcastingDisclosed")] = all.contains(QLatin1String("Enhanced Broadcasting"));
		r[QStringLiteral("keyRowSaysNotShown")] = all.contains(QLatin1String("(not shown)"));
		bool startDefault = true, cancelDefault = false;
		for (QPushButton *b : dlg->findChildren<QPushButton *>()) {
			if (b->text() == QLatin1String("Not now"))
				cancelDefault = b->isDefault();
			else if (b->text().startsWith(QLatin1String("Go live")) || b->text().startsWith(QLatin1String("Start")))
				startDefault = b->isDefault() || b->autoDefault();
		}
		r[QStringLiteral("startIsDefault")] = startDefault;
		r[QStringLiteral("cancelIsDefault")] = cancelDefault;
		r[QStringLiteral("screenshot")] = shot(dlg, name);
		dlg->reject();
		return r;
	};

	m_window->showPage(QStringLiteral("broadcast"));
	after(600, [this, e, d, orig, key, conn, idleThroughout, inspect]() {
		(*d)[QStringLiteral("custom")] = inspect(QStringLiteral("golive-sheet-custom"));
		// 2. Twitch wording, inspected without storing a Twitch key.
		StreamConfig t = orig;
		t.service = QStringLiteral("twitch");
		t.server = QStringLiteral("auto");
		m_studio->updateStreamConfig(t);
		QString twitchReason;
		const bool twitchOffered = ui::GoLiveDialog::canOffer(m_studio, &twitchReason);
		(*d)[QStringLiteral("twitchOfferedWithoutKey")] = twitchOffered;
		after(400, [this, e, d, orig, key, conn, idleThroughout, inspect]() {
			(*d)[QStringLiteral("twitch")] = inspect(QStringLiteral("golive-sheet-twitch"));
			m_studio->removeStreamKey(QStringLiteral("custom"), nullptr);
			m_studio->updateStreamConfig(orig);
			after(500, [this, e, d, key, conn, idleThroughout]() {
				disconnect(*conn);
				const bool idleNow = e->streamingStatus().phase == StreamPhase::Idle;
				(*d)[QStringLiteral("idleThroughout")] = *idleThroughout && idleNow;
				(*d)[QStringLiteral("keyInLog")] = fileContains(log::currentLogFile(), key);
				(*d)[QStringLiteral("keyInSettings")] = fileContains(paths::settingsFile(), key);
				const QJsonObject c = d->value(QStringLiteral("custom")).toObject();
				const QJsonObject tw = d->value(QStringLiteral("twitch")).toObject();
				const bool ok = !d->value(QStringLiteral("offeredWithoutKey")).toBool() &&
						d->value(QStringLiteral("offeredWithKey")).toBool() &&
						!d->value(QStringLiteral("twitchOfferedWithoutKey")).toBool() &&
						!c.value(QStringLiteral("keyShown")).toBool() &&
						c.value(QStringLiteral("public")).toBool() &&
						c.value(QStringLiteral("keyRowSaysNotShown")).toBool() &&
						!c.value(QStringLiteral("startIsDefault")).toBool() &&
						c.value(QStringLiteral("cancelIsDefault")).toBool() &&
						tw.value(QStringLiteral("enhancedBroadcastingDisclosed")).toBool() &&
						!tw.value(QStringLiteral("startIsDefault")).toBool() &&
						d->value(QStringLiteral("idleThroughout")).toBool() &&
						!d->value(QStringLiteral("keyInLog")).toBool() &&
						!d->value(QStringLiteral("keyInSettings")).toBool();
				ok ? pass(QStringLiteral("Go Live sheet: needs a key, never shows it, says it is public, "
							 "discloses Enhanced Broadcasting as not used, defaults to \"Not now\"; "
							 "cancelled, stream stayed idle"),
					  *d)
				   : fail(QStringLiteral("Go Live sheet check mismatch"), *d);
			});
		});
	});
}

// The workspace maximised on the screen it is on (2560x1440 on the QA
// machine): every main page is captured, then the window is restored. Music
// is left out because it shows the real now-playing track.
void QaRunner::stepMaximized()
{
	m_window->showMaximized();
	auto pages = std::make_shared<QStringList>(QStringList{QStringLiteral("broadcast"), QStringLiteral("scenes"),
							       QStringLiteral("audio"), QStringLiteral("assets"),
							       QStringLiteral("activity"), QStringLiteral("settings")});
	auto d = std::make_shared<QJsonObject>();
	auto files = std::make_shared<QJsonArray>();
	auto next = std::make_shared<std::function<void(int)>>();
	*next = [this, pages, d, files, next](int i) {
		if (i >= pages->size()) {
			(*d)[QStringLiteral("screenshots")] = *files;
			const QSize size = m_window->size();
			(*d)[QStringLiteral("windowSize")] = QStringLiteral("%1x%2").arg(size.width()).arg(size.height());
			(*d)[QStringLiteral("devicePixelRatio")] = m_window->devicePixelRatioF();
			const bool large = size.width() >= 1920;
			m_window->showNormal();
			m_window->showPage(QStringLiteral("broadcast"));
			large ? pass(QStringLiteral("%1 pages captured maximised at %2")
					     .arg(files->size())
					     .arg(d->value(QStringLiteral("windowSize")).toString()),
				     *d)
			      : fail(QStringLiteral("Window did not maximise to a large size"), *d);
			return;
		}
		m_window->showPage(pages->at(i));
		after(i == 0 ? 1500 : 700, [this, pages, files, next, i]() {
			files->append(shot(m_window, QStringLiteral("max-") + pages->at(i)));
			(*next)(i + 1);
		});
	};
	after(800, [next]() { (*next)(0); });
}

} // namespace spindle::qa

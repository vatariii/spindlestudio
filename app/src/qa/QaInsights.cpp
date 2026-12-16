// SPDX-License-Identifier: GPL-2.0-or-later
//
// QA for Insights (system health): real readings checked against Windows
// directly, unavailable readings shown as unavailable (never zero), the
// bounded history, a real local recording and a loopback-only test stream
// tracked as sessions, history kept only after the owner turns it on, and
// CSV export to an explicit path.
//
// The test stream goes to an ffmpeg listener on 127.0.0.1 with a throwaway
// key; nothing reaches Twitch or any other service.
#include "qa/QaRunner.hpp"

#include "app/HealthMonitor.hpp"
#include "app/Studio.hpp"
#include "core/JsonStore.hpp"
#include "core/Log.hpp"
#include "engine/BroadcastEngine.hpp"
#include "ui/MainWindow.hpp"
#include "ui/insights/InsightsPage.hpp"

#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QProcess>
#include <QScrollBar>
#include <QTreeWidget>
#include <QUuid>

#include <functional>
#include <memory>

#include <Windows.h>
#include <psapi.h>

namespace spindle::qa {

using namespace engine;

namespace {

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

bool contains(const QString &path, const QString &needle)
{
	log::flush(); // the log is written by a background thread
	QFile f(path);
	return f.open(QIODevice::ReadOnly) && f.readAll().contains(needle.toUtf8());
}

QStringList csvLines(const QString &path)
{
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly))
		return {};
	QStringList lines = QString::fromUtf8(f.readAll()).split(QStringLiteral("\r\n"));
	while (!lines.isEmpty() && lines.last().isEmpty())
		lines.removeLast();
	return lines;
}

} // namespace

void QaRunner::stepInsights()
{
	m_watchdog.start(240000);
	HealthMonitor *mon = m_window->healthMonitor();
	auto *page = qobject_cast<ui::InsightsPage *>(m_window->page(QStringLiteral("insights")));
	BroadcastEngine *eng = m_studio->engine();
	if (!mon || !page || !eng)
		return fail(QStringLiteral("health monitor, Insights page or engine missing (is Insights still a planned page?)"));

	auto d = std::make_shared<QJsonObject>();
	auto problems = std::make_shared<QStringList>();
	auto expect = [problems](bool ok, const QString &what) {
		if (!ok)
			problems->append(what);
		return ok;
	};
	auto steps = std::make_shared<Steps>();
	const QString historyFile = jsonstore::pathFor(QStringLiteral("insights"));
	(*d)[QStringLiteral("historyFileAtStart")] = QFile::exists(historyFile);
	expect(!mon->keepHistory(), QStringLiteral("session history was kept before the owner turned it on"));
	expect(!QFile::exists(historyFile), QStringLiteral("a session history file existed before it was turned on"));

	// --- pure checks ---------------------------------------------------------------------
	{
		Ring<int> r(5);
		for (int i = 0; i < 12; ++i)
			r.push(i);
		expect(r.size() == 5 && r.at(0) == 7 && r.last() == 11, QStringLiteral("ring buffer did not keep the newest 5"));
		expect(mon->history().capacity() == HealthMonitor::kHistoryCapacity,
		       QStringLiteral("history capacity is not bounded to %1").arg(HealthMonitor::kHistoryCapacity));
		hoststats::HostSampler::EngineInstance e;
		const bool parsed = hoststats::HostSampler::parseEngineInstance(
			QStringLiteral("pid_4242_luid_0x00000000_0x0000D1A5_phys_0_eng_3_engtype_VideoEncode"), &e);
		expect(parsed && e.pid == 4242 && e.engineType == QLatin1String("VideoEncode") &&
			       e.engineKey == QLatin1String("0x00000000_0x0000D1A5/0/3"),
		       QStringLiteral("GPU engine instance name not parsed"));
		expect(!hoststats::HostSampler::parseEngineInstance(QStringLiteral("_Total"), &e),
		       QStringLiteral("a non-engine instance was accepted"));
	}

	// --- real readings, checked against Windows directly ------------------------------------
	steps->then([=](auto next) {
		m_window->showPage(QStringLiteral("insights"));
		const qint64 start = mon->hostSamples();
		waitFor([mon, start]() { return mon->hostSamples() >= start + 3; }, 20000, [=](bool ok) {
			expect(ok, QStringLiteral("fewer than 3 host samples in 20 s"));
			const hoststats::HostSample &h = mon->latestHost();
			MEMORYSTATUSEX m{};
			m.dwLength = sizeof(m);
			GlobalMemoryStatusEx(&m);
			expect(h.memKnown && h.memTotalBytes == m.ullTotalPhys,
			       QStringLiteral("physical memory total differs from GlobalMemoryStatusEx"));
			const double usedNow = double(m.ullTotalPhys - m.ullAvailPhys);
			expect(std::abs(double(h.memUsedBytes) - usedNow) < 0.05 * double(m.ullTotalPhys),
			       QStringLiteral("memory in use differs from Windows by more than 5% of RAM"));
			expect(h.cpuPercent >= 0.0 && h.cpuPercent <= 100.0, QStringLiteral("PC processor reading out of range"));
			PROCESS_MEMORY_COUNTERS_EX pmc{};
			GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&pmc), sizeof(pmc));
			expect(!h.app.processes.isEmpty() && h.app.processes.first().pid == GetCurrentProcessId(),
			       QStringLiteral("Spindle Studio's own process is not listed first"));
			expect(double(h.app.privateBytes) >= 0.8 * double(pmc.PrivateUsage),
			       QStringLiteral("process-family private bytes below the main process's own"));
			expect(h.app.cpuPercent >= 0.0 && h.app.cpuPercent <= 100.0,
			       QStringLiteral("Spindle Studio processor reading out of range"));
			if (h.gpu.available) {
				expect(h.gpu.busiest3D >= 0.0 && h.gpu.busiest3D <= 100.0, QStringLiteral("GPU 3D reading out of range"));
				expect(h.gpu.app3D <= h.gpu.busiest3D + 0.5,
				       QStringLiteral("Spindle Studio's 3D share exceeds the busiest engine"));
			}
			(*d)[QStringLiteral("pcCpu")] = h.cpuPercent;
			(*d)[QStringLiteral("pcMemoryUsedGB")] = double(h.memUsedBytes) / 1073741824.0;
			(*d)[QStringLiteral("pcMemoryTotalGB")] = double(h.memTotalBytes) / 1073741824.0;
			(*d)[QStringLiteral("appCpu")] = h.app.cpuPercent;
			(*d)[QStringLiteral("appPrivateMB")] = double(h.app.privateBytes) / 1048576.0;
			(*d)[QStringLiteral("appWorkingSetMB")] = double(h.app.workingSetBytes) / 1048576.0;
			(*d)[QStringLiteral("appProcesses")] = h.app.processCount;
			(*d)[QStringLiteral("gpuAvailable")] = h.gpu.available;
			(*d)[QStringLiteral("gpuBusiest3D")] = h.gpu.busiest3D;
			(*d)[QStringLiteral("gpuApp3D")] = h.gpu.app3D;
			(*d)[QStringLiteral("gpuVideoEncode")] = h.gpu.videoEncode;
			(*d)[QStringLiteral("gpuInstances")] = h.gpu.instances;
			(*d)[QStringLiteral("gpuStatus")] = h.gpu.status;
			(*d)[QStringLiteral("netAdapters")] = h.netAdapters;
			(*d)[QStringLiteral("netDownKBps")] = h.netDownBps < 0 ? -1.0 : h.netDownBps / 1024.0;
			(*d)[QStringLiteral("netUpKBps")] = h.netUpBps < 0 ? -1.0 : h.netUpBps / 1024.0;
			(*d)[QStringLiteral("diskKBps")] = h.diskBytesPerSec < 0 ? -1.0 : h.diskBytesPerSec / 1024.0;
			(*d)[QStringLiteral("sampleWallMs")] = h.sampleWallMs;
			(*d)[QStringLiteral("gpuWallMs")] = h.gpuWallMs;
			(*d)[QStringLiteral("procWallMs")] = h.procWallMs;
			(*d)[QStringLiteral("netWallMs")] = h.netWallMs;
			(*d)[QStringLiteral("cpuMemWallMs")] = h.cpuMemWallMs;

			// What the page shows is what was measured.
			page->refreshNow();
			auto *cpuTile = page->tile(QStringLiteral("pcCpu"));
			auto *memTile = page->tile(QStringLiteral("pcMemory"));
			expect(cpuTile && !cpuTile->unavailable() && cpuTile->valueText().endsWith(QLatin1Char('%')),
			       QStringLiteral("PC processor tile does not show a percentage"));
			expect(memTile && memTile->detailText().contains(QStringLiteral(" of ")),
			       QStringLiteral("PC memory tile does not show used of total"));
			auto *gpuTile = page->tile(QStringLiteral("gpu3D"));
			expect(gpuTile && gpuTile->unavailable() == !h.gpu.available,
			       QStringLiteral("GPU tile availability does not match the reading"));
			expect(page->processTree()->topLevelItemCount() == h.app.processes.size(),
			       QStringLiteral("process list does not match the sample"));
			(*d)[QStringLiteral("shotLive")] = shot(m_window, QStringLiteral("insights"));
			next();
		});
	});

	// --- the process family follows real children; the full scan is not repeated -------------
	steps->then([=](auto next) {
		auto s = std::make_shared<procstats::Sampler>(1000);
		auto child = std::make_shared<QProcess>();
		auto has = [](const procstats::Totals &t, qint64 pid) {
			for (const procstats::ProcessInfo &p : t.processes)
				if (qint64(p.pid) == pid)
					return true;
			return false;
		};
		const procstats::Totals t0 = s->sample();
		expect(s->lastSampleScanned(), QStringLiteral("first family sample did not scan"));
		wchar_t sys[MAX_PATH] = {};
		GetSystemDirectoryW(sys, MAX_PATH);
		// A loopback ping: a harmless child that stays alive long enough to be seen.
		child->start(QDir(QString::fromWCharArray(sys)).filePath(QStringLiteral("PING.EXE")),
			     {QStringLiteral("-n"), QStringLiteral("30"), QStringLiteral("127.0.0.1")});
		if (!child->waitForStarted(5000)) {
			expect(false, QStringLiteral("could not start the loopback ping child"));
			return next();
		}
		const qint64 pid = child->processId();
		// Cached samples: cheap, and they do not see the new child yet.
		QElapsedTimer clock;
		clock.start();
		int cachedScans = 0;
		procstats::Totals t1;
		for (int i = 0; i < 20; ++i) {
			t1 = s->sample();
			cachedScans += s->lastSampleScanned() ? 1 : 0;
		}
		const double cachedMs = double(clock.nsecsElapsed()) / 1e6 / 20.0;
		expect(cachedScans == 0, QStringLiteral("cached samples rescanned %1 times").arg(cachedScans));
		expect(!has(t1, pid), QStringLiteral("a child appeared before the next scan (cache not used)"));
		after(1100, [=]() {
			QElapsedTimer c2;
			c2.start();
			const procstats::Totals t2 = s->sample();
			const double scanMs = double(c2.nsecsElapsed()) / 1e6;
			expect(s->lastSampleScanned() && has(t2, pid), QStringLiteral("the child was not found by the periodic scan"));
			expect(!t2.processes.isEmpty() && t2.processes.first().pid == GetCurrentProcessId(),
			       QStringLiteral("main process not first after a scan"));
			child->kill(); // only the ping this step started
			child->waitForFinished(5000);
			const procstats::Totals t3 = s->sample();
			expect(!s->lastSampleScanned() && !has(t3, pid), QStringLiteral("an exited child was still counted"));
			const procstats::Totals t4 = s->sample();
			expect(s->lastSampleScanned() && !has(t4, pid) && t4.processCount == t0.processCount,
			       QStringLiteral("losing a member did not trigger a rescan back to the original family"));
			(*d)[QStringLiteral("familyCachedSampleMs")] = cachedMs;
			(*d)[QStringLiteral("familyScanSampleMs")] = scanMs;
			(*d)[QStringLiteral("familyChildSeen")] = has(t2, pid);
			next();
		});
	});

	// --- absent readings say so; they are never zero ----------------------------------------
	steps->then([=](auto next) {
		hoststats::HostSample blank;
		blank.wallMs = QDateTime::currentMSecsSinceEpoch();
		blank.gpu.status = QStringLiteral("QA: these counters are switched off for this check.");
		mon->qaInjectHost(blank);
		page->refreshNow();
		QStringList zeros;
		for (const QString &key : {QStringLiteral("pcCpu"), QStringLiteral("pcMemory"), QStringLiteral("gpu3D"),
					   QStringLiteral("encode"), QStringLiteral("network"), QStringLiteral("appCpu"),
					   QStringLiteral("appMemory"), QStringLiteral("appGpu")}) {
			ui::TrendTile *t = page->tile(key);
			if (!t || !t->unavailable() || t->detailText().isEmpty() || t->valueText().startsWith(QLatin1Char('0')))
				zeros << key + QStringLiteral("=") + (t ? t->valueText() : QStringLiteral("missing"));
		}
		expect(zeros.isEmpty(), QStringLiteral("absent readings not shown as unavailable: %1").arg(zeros.join(QStringLiteral(", "))));
		(*d)[QStringLiteral("unavailableGpuText")] = page->tile(QStringLiteral("gpu3D"))->detailText();
		(*d)[QStringLiteral("shotUnavailable")] = shot(m_window, QStringLiteral("insights-unavailable"));
		// The next real sample replaces it.
		const qint64 n = mon->hostSamples();
		waitFor([mon, n]() { return mon->hostSamples() > n; }, 10000, [=](bool ok) {
			expect(ok && mon->latestHost().memKnown, QStringLiteral("real readings did not return after the check"));
			next();
		});
	});

	// --- a real local recording becomes a session --------------------------------------------
	// MKV goes through the separate recording writer (obs-ffmpeg-mux.exe), so this also shows
	// that a process an output starts is counted with Spindle Studio as soon as it begins.
	auto origRecording = std::make_shared<RecordingConfig>(m_studio->settings().profile().recording);
	steps->then([=](auto next) {
		{
			ProfileConfig p = m_studio->settings().profile();
			p.recording.format = QStringLiteral("mkv");
			m_studio->updateProfile(p);
		}
		auto restore = [=]() {
			ProfileConfig p = m_studio->settings().profile();
			p.recording = *origRecording;
			m_studio->updateProfile(p);
		};
		QString why;
		if (!m_studio->startRecording(&why)) {
			expect(false, QStringLiteral("recording did not start: %1").arg(why));
			restore();
			return next();
		}
		auto activeAt = std::make_shared<qint64>(0);
		waitFor([eng]() { return eng->recordingStatus().phase == OutputPhase::Active; }, 15000, [=](bool ok) {
			expect(ok, QStringLiteral("recording did not become active"));
			*activeAt = QDateTime::currentMSecsSinceEpoch();
			waitFor([mon]() {
				const QVector<SessionRecord> s = mon->sessions();
				return !s.isEmpty() && s.first().kind == QLatin1String("recording") && s.first().active();
			},
				5000, [=](bool listed) {
					expect(listed, QStringLiteral("running recording not listed as a running session"));
					// The session start asked for a family scan: at the latest the second
					// sample after it (one may already have been under way) includes the writer.
					const qint64 n = mon->hostSamples();
					waitFor([mon, n]() { return mon->hostSamples() >= n + 2; }, 10000, [=](bool) {
						QStringList family;
						for (const procstats::ProcessInfo &p : mon->latestHost().app.processes)
							family << p.name.toLower();
						(*d)[QStringLiteral("recordingFamily")] = family.join(QStringLiteral(", "));
						(*d)[QStringLiteral("writerSeenAfterMs")] =
							double(QDateTime::currentMSecsSinceEpoch() - *activeAt);
						expect(family.contains(QStringLiteral("obs-ffmpeg-mux.exe")),
						       QStringLiteral("the recording writer was not counted within two samples of the start"));
						page->refreshNow();
						(*d)[QStringLiteral("shotRecording")] = shot(m_window, QStringLiteral("insights-recording"));
						page->ensureWidgetVisible(page->processTree(), 0, 120);
						(*d)[QStringLiteral("shotProcesses")] = shot(m_window, QStringLiteral("insights-processes"));
						page->verticalScrollBar()->setValue(0);
						const qint64 ran = QDateTime::currentMSecsSinceEpoch() - *activeAt;
						after(int(std::max<qint64>(500, 6500 - ran)), [=]() {
							m_studio->stopRecording();
							waitFor([eng]() {
								const auto p = eng->recordingStatus().phase;
								return p == OutputPhase::Inactive || p == OutputPhase::Failed;
							},
								30000, [=](bool) {
									after(1500, [=]() {
										restore();
										const QVector<SessionRecord> s = mon->sessions();
										const bool okRec = !s.isEmpty() &&
												   s.first().kind == QLatin1String("recording") &&
												   !s.first().active();
										expect(okRec, QStringLiteral("finished recording not listed as a session"));
										if (okRec) {
											const SessionRecord &r = s.first();
											expect(r.durationMs >= 5000 && r.durationMs <= 20000,
											       QStringLiteral("recording session length %1 ms is implausible")
												       .arg(r.durationMs));
											expect(r.totalFrames > 0,
											       QStringLiteral("recording session has no frame count"));
											expect(r.avgAppCpu >= 0,
											       QStringLiteral("recording session has no processor use"));
											(*d)[QStringLiteral("recordingSession")] = QJsonObject{
												{QStringLiteral("durationMs"), double(r.durationMs)},
												{QStringLiteral("frames"), double(r.totalFrames)},
												{QStringLiteral("dropped"), double(r.droppedFrames)},
												{QStringLiteral("avgAppCpu"), r.avgAppCpu},
												{QStringLiteral("peakAppCpu"), r.peakAppCpu}};
										}
										expect(!QFile::exists(historyFile),
										       QStringLiteral("a session was written to disk while history keeping was off"));
										next();
									});
								});
						});
					});
				});
		});
	});

	// --- a loopback test stream: bitrate graph and session --------------------------------------
	const QString ffmpeg = m_script.value(QStringLiteral("ffmpeg")).toString();
	auto key = std::make_shared<QString>(QStringLiteral("spindle-qa-insights-") +
					     QUuid::createUuid().toString(QUuid::Id128));
	auto origStream = std::make_shared<StreamConfig>(m_studio->settings().profile().stream);
	auto listener = std::make_shared<QProcess *>(nullptr);
	auto streamFile = std::make_shared<QString>(QDir(m_out).filePath(QStringLiteral("insights-stream.flv")));
	steps->then([=](auto next) {
		if (ffmpeg.isEmpty() || !eng->streamingAvailable()) {
			(*d)[QStringLiteral("stream")] = QStringLiteral("skipped: no ffmpeg listener or streaming unavailable");
			return next();
		}
		const int port = m_script.value(QStringLiteral("rtmpPort")).toInt(19380);
		const QString server = QStringLiteral("rtmp://127.0.0.1:%1/live").arg(port);
		QFile::remove(*streamFile);
		*listener = startRtmpListener(server + QStringLiteral("/qa"), *streamFile);
		if (!expect(*listener != nullptr, QStringLiteral("local RTMP listener did not start")))
			return next();
		StreamConfig s = *origStream;
		s.service = QStringLiteral("custom");
		s.server = server;
		s.videoBitrateKbps = 2500;
		s.keyframeSec = 2;
		s.scaledWidth = 1280;
		s.scaledHeight = 720;
		s.reconnectRetries = 0;
		s.vodTrack = false;
		m_studio->updateStreamConfig(s);
		QString err;
		if (!expect(m_studio->setStreamKey(QStringLiteral("custom"), *key, &err),
			    QStringLiteral("throwaway key not stored: %1").arg(err)))
			return next();
		after(1500, [=]() {
			QString why;
			if (!m_studio->startStreaming(&why)) {
				expect(false, QStringLiteral("local test stream refused: %1").arg(why));
				return next();
			}
			waitFor([eng]() {
				const auto p = eng->streamingStatus().phase;
				return p == StreamPhase::Live || p == StreamPhase::Failed;
			},
				20000, [=](bool) {
					const StreamStatus st = eng->streamingStatus();
					if (!expect(st.phase == StreamPhase::Live && st.loopbackTest,
						    QStringLiteral("local test stream did not go live on loopback")))
						return next();
					after(9000, [=]() {
						page->refreshNow();
						ui::TrendTile *bt = page->tile(QStringLiteral("bitrate"));
						expect(bt && !bt->unavailable() && bt->valueText().endsWith(QStringLiteral("kbps")),
						       QStringLiteral("bitrate tile does not show the live bitrate"));
						int streamingPoints = 0;
						const Ring<HealthPoint> &h = mon->history();
						for (int i = 0; i < h.size(); ++i)
							if (h.at(i).streaming && h.at(i).streamKbps > 0)
								++streamingPoints;
						expect(streamingPoints >= 2, QStringLiteral("fewer than 2 streaming points in history"));
						(*d)[QStringLiteral("streamingPoints")] = streamingPoints;
						(*d)[QStringLiteral("liveKbps")] = std::round(eng->streamingStatus().kbps);
						(*d)[QStringLiteral("shotStreaming")] = shot(m_window, QStringLiteral("insights-streaming"));
						m_studio->stopStreaming();
						waitFor([eng]() { return eng->streamingStatus().phase == StreamPhase::Idle; }, 20000,
							[=](bool) {
								after(1500, [=]() {
									const QVector<SessionRecord> s = mon->sessions();
									const SessionRecord *test = nullptr;
									for (const SessionRecord &r : s)
										if (r.kind == QLatin1String("test-stream")) {
											test = &r;
											break;
										}
									expect(test && !test->active(),
									       QStringLiteral("local test stream not listed as a session"));
									if (test) {
										expect(test->avgKbps > 500 && test->avgKbps < 8000,
										       QStringLiteral("test stream average bitrate %1 kbps "
												      "implausible for a 2500 kbps target")
											       .arg(test->avgKbps));
										(*d)[QStringLiteral("streamSession")] = QJsonObject{
											{QStringLiteral("durationMs"), double(test->durationMs)},
											{QStringLiteral("avgKbps"), std::round(test->avgKbps)},
											{QStringLiteral("dropped"), double(test->droppedFrames)},
											{QStringLiteral("frames"), double(test->totalFrames)},
											{QStringLiteral("service"), test->service}};
									}
									next();
								});
							});
					});
				});
		});
	});

	// --- export only to an explicit path ------------------------------------------------------
	steps->then([=](auto next) {
		const QString readings = QDir(m_out).filePath(QStringLiteral("insights-readings.csv"));
		const QString sessions = QDir(m_out).filePath(QStringLiteral("insights-sessions.csv"));
		QFile::remove(readings);
		QFile::remove(sessions);
		QString error;
		expect(mon->exportReadings(readings, &error), QStringLiteral("readings export failed: %1").arg(error));
		expect(mon->exportSessions(sessions, &error), QStringLiteral("sessions export failed: %1").arg(error));
		const QStringList r = csvLines(readings);
		const int columns = r.isEmpty() ? 0 : int(r.first().split(QLatin1Char(',')).size());
		bool shape = r.size() == mon->history().size() + 1;
		bool blankRow = false;
		for (int i = 1; i < r.size(); ++i) {
			const QStringList c = r[i].split(QLatin1Char(','));
			shape = shape && c.size() == columns;
			if (c.size() > 7 && c[6].isEmpty() && c[7].isEmpty()) // QAX-7
				blankRow = true; // the unavailable sample: empty cells, not zeros
		}
		expect(columns == 25 && shape, QStringLiteral("readings CSV shape wrong (%1 columns, %2 rows for %3 readings)")
						       .arg(columns)
						       .arg(r.size() - 1)
						       .arg(mon->history().size()));
		expect(blankRow, QStringLiteral("the unavailable sample was not exported as empty cells"));
		const QStringList s = csvLines(sessions);
		const int wantSessions = (*d).contains(QStringLiteral("streamSession")) ? 2 : 1;
		expect(s.size() == mon->sessions().size() + 1 && s.size() - 1 >= wantSessions,
		       QStringLiteral("sessions CSV has %1 rows; %2 sessions listed, at least %3 expected")
			       .arg(s.size() - 1)
			       .arg(mon->sessions().size())
			       .arg(wantSessions));
		expect(!contains(sessions, *key) && !contains(readings, *key), QStringLiteral("an export holds the stream key"));
		(*d)[QStringLiteral("readingsRows")] = int(r.size()) - 1;
		(*d)[QStringLiteral("sessionsRows")] = int(s.size()) - 1;
		next();
	});

	// --- history is kept only after the owner turns it on ---------------------------------------
	steps->then([=](auto next) {
		auto *keep = page->findChild<QCheckBox *>(QStringLiteral("InsightsKeepHistory"));
		if (!expect(keep && !keep->isChecked(), QStringLiteral("keep-history box missing or already on")))
			return next();
		const int listed = mon->sessions().size();
		keep->click();
		expect(mon->keepHistory() && QFile::exists(historyFile),
		       QStringLiteral("turning on history keeping did not save the history"));
		expect(mon->savedSessionCount() == listed,
		       QStringLiteral("saved %1 sessions, %2 were listed").arg(mon->savedSessionCount()).arg(listed));
		expect(!contains(historyFile, *key) && !contains(historyFile, QStringLiteral("127.0.0.1")) &&
			       !contains(historyFile, QStringLiteral("rtmp://")),
		       QStringLiteral("the saved history holds a stream key or server address"));
		(*d)[QStringLiteral("savedSessions")] = mon->savedSessionCount();
		page->verticalScrollBar()->setValue(page->verticalScrollBar()->maximum());
		after(400, [=]() {
			(*d)[QStringLiteral("shotSessions")] = shot(m_window, QStringLiteral("insights-sessions"));
			page->verticalScrollBar()->setValue(0);
			QString error;
			expect(mon->clearSavedHistory(&error) && mon->savedSessionCount() == 0,
			       QStringLiteral("clearing the kept history failed: %1").arg(error));
			keep->click();
			expect(!mon->keepHistory(), QStringLiteral("turning history keeping off did not take"));
			expect(mon->clearSavedHistory(&error) && !QFile::exists(historyFile) &&
				       !QFile::exists(historyFile + QStringLiteral(".bak")),
			       QStringLiteral("with keeping off, clearing did not remove the history file"));
			next();
		});
	});

	// --- cost and cadence ------------------------------------------------------------------
	steps->then([=](auto next) {
		const double cpuMs = mon->samplerCpuMsPerSample();
		(*d)[QStringLiteral("samplerCpuMsPerSample")] = cpuMs;
		(*d)[QStringLiteral("hostSamples")] = double(mon->hostSamples());
		expect(cpuMs >= 0.0 && cpuMs < 50.0,
		       QStringLiteral("sampling thread used %1 ms of processor time per sample").arg(cpuMs));
		mon->setLowImpact(true);
		expect(mon->hostIntervalMs() == 4000 && mon->engineIntervalMs() == 2000,
		       QStringLiteral("low-impact mode did not slow sampling"));
		mon->setLowImpact(false);
		expect(mon->hostIntervalMs() == 2000 && mon->engineIntervalMs() == 1000,
		       QStringLiteral("normal sampling not restored"));
		next();
	});

	steps->done = [=]() {
		if (eng->streamingStatus().phase != StreamPhase::Idle)
			eng->cancelStreaming();
		m_studio->removeStreamKey(QStringLiteral("custom"), nullptr);
		m_studio->updateStreamConfig(*origStream);
		if (*listener) {
			(*listener)->kill();
			(*listener)->waitForFinished(3000);
		}
		QFile::remove(*streamFile);
		QFile::remove(*streamFile + QStringLiteral(".ffmpeg.log"));
		(*d)[QStringLiteral("streamKeyInLog")] = contains(log::currentLogFile(), *key);
		expect(!contains(log::currentLogFile(), *key), QStringLiteral("the throwaway stream key reached the log"));
		m_window->showPage(QStringLiteral("broadcast"));
		(*d)[QStringLiteral("problems")] = QJsonArray::fromStringList(*problems);
		if (problems->isEmpty())
			pass(QStringLiteral("Real readings matched Windows, absent ones showed as unavailable, the history stayed "
					    "bounded, a recording and a loopback test stream became sessions, history was "
					    "kept only after it was turned on, and exports went only to the chosen file"),
			     *d);
		else
			fail(problems->join(QStringLiteral("; ")), *d);
	};
	steps->run();
}

} // namespace spindle::qa

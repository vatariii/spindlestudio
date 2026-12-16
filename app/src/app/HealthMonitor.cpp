// SPDX-License-Identifier: GPL-2.0-or-later
#include "app/HealthMonitor.hpp"

#include "app/Studio.hpp"
#include "core/JsonStore.hpp"
#include "core/Log.hpp"
#include "engine/BroadcastEngine.hpp"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QSaveFile>
#include <QTimeZone>

#include <algorithm>

#include <Windows.h>

namespace spindle {

using namespace engine;

namespace {

HealthMonitor *g_instance = nullptr;
const QString kStoreName = QStringLiteral("insights");

QString cell(double v, int decimals)
{
	return v < 0 ? QString() : QString::number(v, 'f', decimals);
}

QString isoUtc(qint64 ms)
{
	return QDateTime::fromMSecsSinceEpoch(ms, QTimeZone(QTimeZone::UTC)).toString(Qt::ISODateWithMs);
}

quint32 grew(quint32 now, quint32 before)
{
	return now >= before ? now - before : 0;
}

bool streamOn(const StreamStatus &s)
{
	return s.phase == StreamPhase::Live || s.phase == StreamPhase::Reconnecting;
}

QJsonObject sessionToJson(const SessionRecord &r)
{
	return {{"kind", r.kind},
		{"start", r.start.toString(Qt::ISODate)},
		{"end", r.end.toString(Qt::ISODate)},
		{"duration_ms", double(r.durationMs)},
		{"service", r.service},
		{"encoder", r.encoder},
		{"avg_kbps", r.avgKbps},
		{"dropped", double(r.droppedFrames)},
		{"total", double(r.totalFrames)},
		{"lagged", double(r.laggedFrames)},
		{"skipped", double(r.skippedFrames)},
		{"reconnects", r.reconnects},
		{"peak_app_cpu", r.peakAppCpu},
		{"avg_app_cpu", r.avgAppCpu},
		{"peak_pc_cpu", r.peakPcCpu},
		{"failed", r.failed}};
}

bool sessionFromJson(const QJsonObject &o, SessionRecord *out)
{
	SessionRecord r;
	r.kind = o.value("kind").toString();
	if (r.kind != QLatin1String("stream") && r.kind != QLatin1String("test-stream") &&
	    r.kind != QLatin1String("recording"))
		return false;
	r.start = QDateTime::fromString(o.value("start").toString(), Qt::ISODate);
	r.end = QDateTime::fromString(o.value("end").toString(), Qt::ISODate);
	if (!r.start.isValid() || !r.end.isValid())
		return false;
	r.start.setTimeZone(QTimeZone(QTimeZone::UTC));
	r.end.setTimeZone(QTimeZone(QTimeZone::UTC));
	r.durationMs = std::max<qint64>(0, qint64(o.value("duration_ms").toDouble()));
	r.service = o.value("service").toString().left(48);
	r.encoder = o.value("encoder").toString().left(64);
	r.avgKbps = o.value("avg_kbps").toDouble(-1.0);
	r.droppedFrames = quint32(std::max(0.0, o.value("dropped").toDouble()));
	r.totalFrames = quint32(std::max(0.0, o.value("total").toDouble()));
	r.laggedFrames = quint32(std::max(0.0, o.value("lagged").toDouble()));
	r.skippedFrames = quint32(std::max(0.0, o.value("skipped").toDouble()));
	r.reconnects = std::max(0, o.value("reconnects").toInt());
	r.peakAppCpu = o.value("peak_app_cpu").toDouble(-1.0);
	r.avgAppCpu = o.value("avg_app_cpu").toDouble(-1.0);
	r.peakPcCpu = o.value("peak_pc_cpu").toDouble(-1.0);
	r.failed = o.value("failed").toBool(false);
	*out = r;
	return true;
}

bool writeText(const QString &path, const QString &text, QString *error)
{
	QSaveFile f(path);
	if (!f.open(QIODevice::WriteOnly)) {
		if (error)
			*error = f.errorString();
		return false;
	}
	f.write(text.toUtf8());
	if (!f.commit()) {
		if (error)
			*error = f.errorString();
		return false;
	}
	return true;
}

} // namespace

// --- sampling thread --------------------------------------------------------

namespace detail {

HostWorker::HostWorker(int intervalMs) : m_intervalMs(intervalMs) {}

HostWorker::~HostWorker() = default;

void HostWorker::begin()
{
	m_sampler = std::make_unique<hoststats::HostSampler>();
	m_sampler->setCancelFlag(&m_cancel);
	m_sampler->setGpuWanted(m_gpuWanted);
	m_timer = new QTimer(this);
	m_timer->setTimerType(Qt::CoarseTimer);
	connect(m_timer, &QTimer::timeout, this, &HostWorker::sampleNow);
	m_timer->start(m_intervalMs);
	sampleNow();
}

void HostWorker::setInterval(int ms)
{
	m_intervalMs = ms;
	if (m_timer)
		m_timer->setInterval(ms);
}

void HostWorker::rescanFamily()
{
	if (m_sampler)
		m_sampler->requestFamilyRescan();
}

void HostWorker::setGpuWanted(bool wanted)
{
	m_gpuWanted = wanted;
	if (!m_sampler)
		return;
	m_sampler->setGpuWanted(wanted);
	// The first collection only primes the counters; take it now so the
	// next scheduled sample already has a reading.
	if (wanted)
		m_sampler->primeGpu();
}

void HostWorker::sampleNow()
{
	if (const int stall = m_qaStallMs.exchange(0)) {
		// QA: a counter call that does not return in time.
		m_qaStalled.store(true);
		Sleep(DWORD(stall));
		m_qaStalled.store(false);
	}
	if (!m_sampler || m_cancel.load())
		return;
	hoststats::HostSample s = m_sampler->sample();
	FILETIME created{}, exited{}, kernel{}, user{};
	if (GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) {
		const auto ft = [](const FILETIME &t) { return (quint64(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
		s.samplerCpuMs = double(ft(kernel) + ft(user)) / 10000.0;
	}
	emit sampled(s);
}

} // namespace detail

// --- monitor ----------------------------------------------------------------

HealthMonitor::HealthMonitor(Studio *studio, QObject *parent) : QObject(parent), m_studio(studio)
{
	// The first one is the app's; a second (QA) does not take its place.
	if (!g_instance)
		g_instance = this;
	qRegisterMetaType<hoststats::HostSample>("spindle::hoststats::HostSample");
	m_clock.start();
	loadHistory();

	m_engineTimer.setInterval(1000);
	m_engineTimer.setTimerType(Qt::CoarseTimer);
	connect(&m_engineTimer, &QTimer::timeout, this, &HealthMonitor::tickEngine);
	m_engineTimer.start();

	m_thread = new QThread();
	m_worker = new detail::HostWorker(m_hostIntervalMs);
	m_worker->moveToThread(m_thread);
	connect(m_thread, &QThread::started, m_worker, &detail::HostWorker::begin);
	connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
	connect(m_worker, &detail::HostWorker::sampled, this, &HealthMonitor::onHost);
	m_thread->setObjectName(QStringLiteral("spindle-health"));
	m_thread->start(QThread::LowPriority);
	tickEngine();
}

HealthMonitor::~HealthMonitor()
{
	m_engineTimer.stop();
	// A session still running when the app closes is kept with the time it
	// had reached.
	if (m_streamTrack.active)
		endSession(m_streamTrack, false);
	if (m_recordTrack.active)
		endSession(m_recordTrack, false);
	// The sample in progress skips what it has not read yet, the thread's
	// loop ends, and the worker is deleted on that thread when it finishes.
	m_worker->cancel();
	disconnect(m_worker, nullptr, this, nullptr);
	m_thread->quit();
	if (m_thread->wait(5000)) {
		delete m_thread;
	} else {
		// Destroying a running QThread aborts the process. A Windows counter
		// call that has not returned is left to return on its own; the
		// thread holds no reference to this monitor any more.
		log::warn("[health] sampling thread did not stop within 5 s; left to finish on its own");
	}
	m_thread = nullptr;
	if (g_instance == this)
		g_instance = nullptr;
}

HealthMonitor *HealthMonitor::instance()
{
	return g_instance;
}

void HealthMonitor::setDetailWanted(const void *viewer, bool wanted)
{
	if (wanted)
		m_detailViewers.insert(viewer);
	else
		m_detailViewers.remove(viewer);
	updateDetail();
}

void HealthMonitor::updateDetail()
{
	const bool on = !m_detailViewers.isEmpty() || streamOn(m_stream) || m_stream.phase == StreamPhase::Connecting ||
			m_record.phase == OutputPhase::Active;
	if (on == m_detailOn)
		return;
	m_detailOn = on;
	QMetaObject::invokeMethod(m_worker, [w = m_worker, on]() { w->setGpuWanted(on); }, Qt::QueuedConnection);
}

void HealthMonitor::setLowImpact(bool on)
{
	m_engineTimer.setInterval(on ? 2000 : 1000);
	m_hostIntervalMs = on ? 4000 : 2000;
	const int ms = m_hostIntervalMs;
	QMetaObject::invokeMethod(m_worker, [w = m_worker, ms]() { w->setInterval(ms); }, Qt::QueuedConnection);
}

double HealthMonitor::samplerCpuMsPerSample() const
{
	if (m_firstSamplerCpuMs < 0 || m_host.samplerCpuMs < 0)
		return -1.0;
	const qint64 n = m_hostCount - m_firstSamplerIndex;
	if (n <= 0)
		return -1.0;
	return std::max(0.0, m_host.samplerCpuMs - m_firstSamplerCpuMs) / double(n);
}

void HealthMonitor::tickEngine()
{
	BroadcastEngine *engine = m_studio->engine();
	m_stats = engine->stats(m_studio->settings().profile().recording.directory);
	m_engineRunning = m_stats.targetFps > 0;
	m_stream = engine->streamingStatus();
	m_record = engine->recordingStatus();
	updateDetail();
	if (m_engineRunning)
		diagnose();
	trackSessions();
	emit engineTicked();
}

void HealthMonitor::diagnose()
{
	HealthSample h;
	h.tMs = m_clock.elapsed();
	h.targetFps = m_stats.targetFps;
	h.activeFps = m_stats.activeFps;
	h.avgRenderMs = m_stats.avgRenderMs;
	h.renderLagged = m_stats.renderLagged;
	h.renderTotal = m_stats.renderTotal;
	h.encodeSkipped = m_stats.encodeSkipped;
	h.encodeTotal = m_stats.encodeTotal;
	h.streaming = m_stream.phase == StreamPhase::Connecting || streamOn(m_stream);
	h.streamLive = m_stream.phase == StreamPhase::Live;
	h.reconnecting = m_stream.phase == StreamPhase::Reconnecting;
	h.reconnectAttempts = m_stream.reconnectAttempts;
	h.streamDropped = m_stream.droppedFrames;
	h.streamTotal = m_stream.totalFrames;
	h.congestion = m_stream.congestion;
	h.recording = m_record.phase == OutputPhase::Active;
	h.recordDropped = m_record.droppedFrames;
	h.recordTotal = m_record.totalFrames;
	h.diskKnown = m_stats.diskKnown;
	h.diskFreeBytes = m_stats.diskFreeBytes;
	h.captureSources = m_stats.captureSources;
	h.captureStalled = m_stats.captureStalled;
	m_overload.add(h);

	for (const OverloadEvent &ev : m_overload.takeEvents()) {
		if (!ev.announce)
			continue;
		if (ev.kind == OverloadEvent::Kind::Recovered)
			emit m_studio->notify(QStringLiteral("info"), QStringLiteral("Recovered: %1.").arg(ev.issue.title));
		else
			emit m_studio->notify(ev.issue.severity == OverloadSeverity::Critical ? QStringLiteral("error")
												 : QStringLiteral("warn"),
					      QStringLiteral("%1. %2").arg(ev.issue.title, ev.issue.evidence));
	}
}

void HealthMonitor::onHost(const hoststats::HostSample &sample)
{
	m_host = sample;
	++m_hostCount;
	if (sample.samplerCpuMs >= 0 && m_firstSamplerCpuMs < 0) {
		// The first sample also paid for opening the counters; measure from it.
		m_firstSamplerCpuMs = sample.samplerCpuMs;
		m_firstSamplerIndex = m_hostCount;
	}

	HealthPoint p;
	p.wallMs = sample.wallMs;
	p.appCpu = sample.app.cpuPercent;
	p.appPrivateBytes = sample.app.privateBytes;
	p.appWorkingSetBytes = sample.app.workingSetBytes;
	p.appProcesses = sample.app.processCount;
	p.appGpu3D = sample.gpu.available ? sample.gpu.app3D : -1.0;
	p.pcCpu = sample.cpuPercent;
	p.memKnown = sample.memKnown;
	p.memUsedBytes = sample.memUsedBytes;
	p.memTotalBytes = sample.memTotalBytes;
	p.gpu3D = sample.gpu.available ? sample.gpu.busiest3D : -1.0;
	p.videoEncode = sample.gpu.available ? sample.gpu.videoEncode : -1.0;
	p.netDownBps = sample.netDownBps;
	p.netUpBps = sample.netUpBps;
	p.diskBytesPerSec = sample.diskBytesPerSec;
	p.diskFreeKnown = m_stats.diskKnown;
	p.diskFreeBytes = m_stats.diskFreeBytes;
	p.engineRunning = m_engineRunning;
	if (m_engineRunning) {
		p.fps = m_stats.activeFps;
		p.targetFps = m_stats.targetFps;
		p.renderMs = m_stats.avgRenderMs;
		if (m_havePrev) {
			p.laggedFrames = grew(m_stats.renderLagged, m_prevLagged);
			p.skippedFrames = grew(m_stats.encodeSkipped, m_prevSkipped);
		}
		m_prevLagged = m_stats.renderLagged;
		m_prevSkipped = m_stats.encodeSkipped;
	}
	p.streaming = streamOn(m_stream);
	if (p.streaming) {
		p.streamKbps = m_stream.kbps;
		p.streamDropped = m_havePrev ? grew(m_stream.droppedFrames, m_prevStreamDropped) : 0;
	}
	m_prevStreamDropped = p.streaming ? m_stream.droppedFrames : 0;
	p.recording = m_record.phase == OutputPhase::Active;
	if (p.recording)
		p.recordDropped = m_havePrev ? grew(m_record.droppedFrames, m_prevRecordDropped) : 0;
	m_prevRecordDropped = p.recording ? m_record.droppedFrames : 0;
	m_havePrev = m_engineRunning;
	m_history.push(p);

	for (Tracker *t : {&m_streamTrack, &m_recordTrack}) {
		if (!t->active)
			continue;
		if (p.appCpu >= 0) {
			t->rec.peakAppCpu = std::max(t->rec.peakAppCpu, p.appCpu);
			t->cpuSum += p.appCpu;
			++t->cpuCount;
			t->rec.avgAppCpu = t->cpuSum / t->cpuCount;
		}
		if (p.pcCpu >= 0)
			t->rec.peakPcCpu = std::max(t->rec.peakPcCpu, p.pcCpu);
	}
	updateAdvisories();
	emit hostSampled();
}

void HealthMonitor::updateAdvisories()
{
	if (m_host.memKnown && m_host.memTotalBytes > 0) {
		const double pct = 100.0 * double(m_host.memUsedBytes) / double(m_host.memTotalBytes);
		if (pct >= 90.0)
			++m_memHigh;
		else if (pct < 85.0)
			m_memHigh = 0;
	} else {
		m_memHigh = 0;
	}
	if (m_host.cpuPercent >= 90.0)
		++m_cpuHigh;
	else if (m_host.cpuPercent < 80.0)
		m_cpuHigh = 0;

	m_advisories.clear();
	if (m_memHigh >= 3) {
		const double pct = 100.0 * double(m_host.memUsedBytes) / double(m_host.memTotalBytes);
		m_advisories.append({QStringLiteral("memory"), QStringLiteral("This PC is short of memory"),
				     QStringLiteral("%1 of %2 in use (%3%) for the last %4 samples.")
					     .arg(QString::number(double(m_host.memUsedBytes) / 1073741824.0, 'f', 1) +
						  QStringLiteral(" GB"))
					     .arg(QString::number(double(m_host.memTotalBytes) / 1073741824.0, 'f', 1) +
						  QStringLiteral(" GB"))
					     .arg(pct, 0, 'f', 0)
					     .arg(m_memHigh),
				     QStringLiteral("Close apps you do not need while you are live. Spindle Studio never "
						    "closes anything for you.")});
	}
	if (m_cpuHigh >= 3) {
		m_advisories.append({QStringLiteral("cpu"), QStringLiteral("This PC's processors are fully busy"),
				     QStringLiteral("%1% busy, at or above 90% for the last %2 samples.")
					     .arg(m_host.cpuPercent, 0, 'f', 0)
					     .arg(m_cpuHigh),
				     QStringLiteral("Encoding and capture can fall behind. See which apps are busy in Task "
						    "Manager or Kerlo; Spindle Studio changes nothing by itself.")});
	}
}

// --- sessions ---------------------------------------------------------------

// Starting or stopping an output starts or ends its writer process (the
// recording muxer, for example): look for the family again on the next
// sample instead of waiting for the periodic scan.
void HealthMonitor::rescanFamily()
{
	if (m_worker)
		QMetaObject::invokeMethod(m_worker, &detail::HostWorker::rescanFamily, Qt::QueuedConnection);
}

void HealthMonitor::beginSession(Tracker &t, const QString &kind)
{
	rescanFamily();
	t = Tracker{};
	t.active = true;
	t.rec.kind = kind;
	t.rec.start = QDateTime::currentDateTimeUtc();
	t.startLagged = m_stats.renderLagged;
	t.startSkipped = m_stats.encodeSkipped;
	if (&t == &m_streamTrack)
		t.startBytes = t.lastBytes = m_stream.bytesSent;
	emit sessionsChanged();
}

void HealthMonitor::trackSessions()
{
	// Stream: live (or reconnecting) until the output stops.
	const bool streaming = streamOn(m_stream);
	if (streaming && !m_streamTrack.active)
		beginSession(m_streamTrack, m_stream.loopbackTest ? QStringLiteral("test-stream") : QStringLiteral("stream"));
	if (m_streamTrack.active) {
		if (streaming) {
			SessionRecord &r = m_streamTrack.rec;
			if (m_stream.bytesSent >= m_streamTrack.startBytes)
				m_streamTrack.lastBytes = m_stream.bytesSent;
			r.droppedFrames = m_stream.droppedFrames;
			r.totalFrames = m_stream.totalFrames;
			r.reconnects = std::max(r.reconnects, m_stream.reconnectAttempts);
			if (!m_stream.serviceName.isEmpty())
				r.service = m_stream.serviceName.left(48);
			if (!m_stream.encoderName.isEmpty())
				r.encoder = m_stream.encoderName.left(64);
			r.laggedFrames = grew(m_stats.renderLagged, m_streamTrack.startLagged);
			r.skippedFrames = grew(m_stats.encodeSkipped, m_streamTrack.startSkipped);
			r.durationMs = std::max(m_stream.elapsedMs, r.start.msecsTo(QDateTime::currentDateTimeUtc()));
		} else {
			endSession(m_streamTrack, m_stream.phase == StreamPhase::Failed);
		}
	}

	const bool recording = m_record.phase == OutputPhase::Active;
	if (recording && !m_recordTrack.active)
		beginSession(m_recordTrack, QStringLiteral("recording"));
	if (m_recordTrack.active) {
		if (recording) {
			SessionRecord &r = m_recordTrack.rec;
			r.droppedFrames = m_record.droppedFrames;
			r.totalFrames = m_record.totalFrames;
			if (!m_record.encoderName.isEmpty())
				r.encoder = m_record.encoderName.left(64);
			r.laggedFrames = grew(m_stats.renderLagged, m_recordTrack.startLagged);
			r.skippedFrames = grew(m_stats.encodeSkipped, m_recordTrack.startSkipped);
			r.durationMs = std::max(m_record.elapsedMs, r.start.msecsTo(QDateTime::currentDateTimeUtc()));
		} else {
			endSession(m_recordTrack, m_record.phase == OutputPhase::Failed);
		}
	}
}

void HealthMonitor::endSession(Tracker &t, bool failed)
{
	rescanFamily();
	SessionRecord r = t.rec;
	r.end = QDateTime::currentDateTimeUtc();
	r.durationMs = std::max(r.durationMs, r.start.msecsTo(r.end));
	r.failed = failed;
	if (&t == &m_streamTrack && r.durationMs > 0 && t.lastBytes >= t.startBytes)
		r.avgKbps = double(t.lastBytes - t.startBytes) * 8.0 / double(r.durationMs);
	t = Tracker{};
	if (m_keepHistory && !m_historyReadOnly) {
		m_saved.append(r);
		while (m_saved.size() > kSessionsKept)
			m_saved.removeFirst();
		QString error;
		if (!saveHistory(&error))
			log::warn("[health] session history not saved: %s", qUtf8Printable(error));
	} else {
		m_done.append(r);
		while (m_done.size() > kSessionsInMemory)
			m_done.removeFirst();
	}
	emit sessionsChanged();
}

QVector<SessionRecord> HealthMonitor::sessions() const
{
	QVector<SessionRecord> all;
	for (const Tracker *t : {&m_streamTrack, &m_recordTrack})
		if (t->active)
			all.append(t->rec);
	QVector<SessionRecord> finished = m_saved + m_done;
	std::stable_sort(finished.begin(), finished.end(),
			 [](const SessionRecord &a, const SessionRecord &b) { return a.start > b.start; });
	all += finished;
	return all;
}

void HealthMonitor::loadHistory()
{
	const jsonstore::LoadResult res = jsonstore::load(kStoreName, kSchemaVersion);
	if (res.tooNew) {
		m_historyReadOnly = true;
		m_historyProblem = QStringLiteral("The saved session history was written by a newer Spindle Studio, so "
						  "it is left unchanged and not shown.");
		return;
	}
	if (!res.error.isEmpty())
		m_historyProblem = res.fromBackup ? QStringLiteral("The session history file could not be read, so its "
								   "last good copy was used.")
						  : QStringLiteral("The session history file could not be read (%1).")
							    .arg(res.error);
	m_keepHistory = res.data.value("keep_history").toBool(false);
	for (const QJsonValue &v : res.data.value("sessions").toArray()) {
		SessionRecord r;
		if (sessionFromJson(v.toObject(), &r))
			m_saved.append(r);
	}
	std::stable_sort(m_saved.begin(), m_saved.end(),
			 [](const SessionRecord &a, const SessionRecord &b) { return a.start < b.start; });
	while (m_saved.size() > kSessionsKept)
		m_saved.removeFirst();
}

bool HealthMonitor::saveHistory(QString *error)
{
	if (m_historyReadOnly) {
		if (error)
			*error = m_historyProblem;
		return false;
	}
	QJsonArray arr;
	for (const SessionRecord &r : m_saved)
		arr.append(sessionToJson(r));
	return jsonstore::save(kStoreName, kSchemaVersion, {{"keep_history", m_keepHistory}, {"sessions", arr}}, error);
}

bool HealthMonitor::setKeepHistory(bool keep, QString *error)
{
	if (m_historyReadOnly) {
		if (error)
			*error = m_historyProblem;
		return false;
	}
	if (keep == m_keepHistory)
		return true;
	const bool fileExists = QFile::exists(jsonstore::pathFor(kStoreName));
	m_keepHistory = keep;
	if (keep) {
		// Keeping starts with the sessions already listed on the page.
		m_saved += m_done;
		m_done.clear();
		std::stable_sort(m_saved.begin(), m_saved.end(),
				 [](const SessionRecord &a, const SessionRecord &b) { return a.start < b.start; });
		while (m_saved.size() > kSessionsKept)
			m_saved.removeFirst();
	} else if (!fileExists) {
		emit sessionsChanged();
		return true;
	}
	const bool ok = saveHistory(error);
	if (!ok)
		m_keepHistory = !keep;
	emit sessionsChanged();
	return ok;
}

bool HealthMonitor::clearSavedHistory(QString *error)
{
	if (m_historyReadOnly) {
		if (error)
			*error = m_historyProblem;
		return false;
	}
	m_saved.clear();
	bool ok = true;
	if (m_keepHistory) {
		ok = saveHistory(error);
	} else {
		// Not keeping: leave no file behind.
		const QString path = jsonstore::pathFor(kStoreName);
		for (const QString &p : {path, path + QStringLiteral(".bak")})
			if (QFile::exists(p) && !QFile::remove(p)) {
				ok = false;
				if (error)
					*error = QStringLiteral("%1 could not be removed.").arg(QFileInfo(p).fileName());
			}
	}
	emit sessionsChanged();
	return ok;
}

// --- export -----------------------------------------------------------------

QString HealthMonitor::readingsCsv(const Ring<HealthPoint> &history)
{
	QString out = QStringLiteral(
		"time_utc,app_cpu_percent,app_private_bytes,app_working_set_bytes,app_processes,app_gpu_3d_percent,"
		"pc_cpu_percent,pc_memory_used_bytes,pc_memory_total_bytes,gpu_3d_busiest_percent,video_encode_percent,"
		"net_down_bytes_per_s,net_up_bytes_per_s,disk_bytes_per_s,disk_free_bytes,fps,target_fps,render_ms,"
		"lagged_frames,skipped_frames,streaming,stream_kbps,stream_dropped_frames,recording,record_dropped_frames\r\n");
	for (int i = 0; i < history.size(); ++i) {
		const HealthPoint &p = history.at(i);
		QStringList c;
		c << isoUtc(p.wallMs) << cell(p.appCpu, 2) << (p.appPrivateBytes ? QString::number(p.appPrivateBytes) : QString())
		  << (p.appWorkingSetBytes ? QString::number(p.appWorkingSetBytes) : QString())
		  << QString::number(p.appProcesses) << cell(p.appGpu3D, 2) << cell(p.pcCpu, 2)
		  << (p.memKnown ? QString::number(p.memUsedBytes) : QString())
		  << (p.memKnown ? QString::number(p.memTotalBytes) : QString()) << cell(p.gpu3D, 2)
		  << cell(p.videoEncode, 2) << cell(p.netDownBps, 0) << cell(p.netUpBps, 0) << cell(p.diskBytesPerSec, 0)
		  << (p.diskFreeKnown ? QString::number(p.diskFreeBytes) : QString())
		  << (p.engineRunning ? QString::number(p.fps, 'f', 2) : QString())
		  << (p.engineRunning ? QString::number(p.targetFps, 'f', 2) : QString())
		  << (p.engineRunning ? QString::number(p.renderMs, 'f', 3) : QString())
		  << (p.engineRunning ? QString::number(p.laggedFrames) : QString())
		  << (p.engineRunning ? QString::number(p.skippedFrames) : QString())
		  << (p.streaming ? QStringLiteral("1") : QStringLiteral("0")) << cell(p.streamKbps, 0)
		  << (p.streaming ? QString::number(p.streamDropped) : QString())
		  << (p.recording ? QStringLiteral("1") : QStringLiteral("0"))
		  << (p.recording ? QString::number(p.recordDropped) : QString());
		out += c.join(QLatin1Char(',')) + QStringLiteral("\r\n");
	}
	return out;
}

QString HealthMonitor::sessionsCsv(const QVector<SessionRecord> &sessions)
{
	auto quoted = [](QString s) {
		s.replace(QLatin1Char('"'), QStringLiteral("\"\""));
		return QLatin1Char('"') + s + QLatin1Char('"');
	};
	QString out = QStringLiteral("kind,start_utc,end_utc,duration_s,service,encoder,avg_kbps,dropped_frames,"
				     "total_frames,lagged_frames,skipped_frames,reconnects,peak_app_cpu_percent,"
				     "avg_app_cpu_percent,peak_pc_cpu_percent,ended_with_error\r\n");
	for (const SessionRecord &r : sessions) {
		QStringList c;
		c << r.kind << r.start.toString(Qt::ISODate) << (r.end.isValid() ? r.end.toString(Qt::ISODate) : QString())
		  << QString::number(double(r.durationMs) / 1000.0, 'f', 1) << quoted(r.service) << quoted(r.encoder)
		  << cell(r.avgKbps, 0) << QString::number(r.droppedFrames) << QString::number(r.totalFrames)
		  << QString::number(r.laggedFrames) << QString::number(r.skippedFrames) << QString::number(r.reconnects)
		  << cell(r.peakAppCpu, 1) << cell(r.avgAppCpu, 1) << cell(r.peakPcCpu, 1)
		  << (r.failed ? QStringLiteral("1") : QStringLiteral("0"));
		out += c.join(QLatin1Char(',')) + QStringLiteral("\r\n");
	}
	return out;
}

bool HealthMonitor::exportReadings(const QString &path, QString *error) const
{
	return writeText(path, readingsCsv(m_history), error);
}

bool HealthMonitor::exportSessions(const QString &path, QString *error) const
{
	return writeText(path, sessionsCsv(sessions()), error);
}

} // namespace spindle

// SPDX-License-Identifier: GPL-2.0-or-later
//
// System health for the status strip and the Insights page: one collector.
//
//  - Engine tick (UI thread, 1 s; 2 s in low-impact mode): libobs frame and
//    output counters, stream and recording state, overload diagnostics and
//    the stream/recording session history. Cheap: it only reads counters
//    libobs already keeps.
//  - Host sample (one sampling thread, 2 s; 4 s in low-impact mode): whole-PC
//    processor time and memory, network, disk activity, GPU engine counters,
//    and Spindle Studio's own process family. The thread sleeps between
//    samples, and its own CPU time is measured and shown.
//
// History is a fixed-size ring (10 minutes at the normal rate) kept in
// memory. Nothing is written to disk and nothing is uploaded unless the owner
// turns on "keep session history" (session summaries only) or exports a CSV
// to a file they choose. The monitor reads; it never changes a process,
// priority, quality setting or output.
#pragma once

#include "app/OverloadAnalyzer.hpp"
#include "core/HostStats.hpp"
#include "engine/EngineTypes.hpp"

#include <QDateTime>
#include <QElapsedTimer>
#include <QObject>
#include <QSet>
#include <QThread>
#include <QTimer>
#include <QVector>

#include <atomic>
#include <memory>

namespace spindle {

class Studio;

// Fixed-capacity ring, oldest first. Pushing past capacity drops the oldest.
template<typename T> class Ring {
public:
	explicit Ring(int capacity) : m_buf(capacity > 0 ? capacity : 1) {}
	void push(const T &v)
	{
		m_buf[m_head] = v;
		m_head = (m_head + 1) % m_buf.size();
		if (m_size < m_buf.size())
			++m_size;
	}
	int size() const { return m_size; }
	int capacity() const { return int(m_buf.size()); }
	bool isEmpty() const { return m_size == 0; }
	const T &at(int i) const { return m_buf[(m_head - m_size + i + m_buf.size()) % m_buf.size()]; }
	const T &last() const { return at(m_size - 1); }
	void clear()
	{
		m_head = 0;
		m_size = 0;
	}

private:
	QVector<T> m_buf;
	int m_head = 0;
	int m_size = 0;
};

// One history entry, taken when a host sample arrives: the host readings
// plus the engine counters of that moment. The per-process list is kept
// only for the latest sample, not in history.
struct HealthPoint {
	qint64 wallMs = 0;
	// Spindle Studio (process family)
	double appCpu = -1.0;
	quint64 appPrivateBytes = 0;
	quint64 appWorkingSetBytes = 0;
	int appProcesses = 0;
	double appGpu3D = -1.0;
	// This PC
	double pcCpu = -1.0;
	bool memKnown = false;
	quint64 memUsedBytes = 0;
	quint64 memTotalBytes = 0;
	double gpu3D = -1.0;
	double videoEncode = -1.0;
	double netDownBps = -1.0;
	double netUpBps = -1.0;
	double diskBytesPerSec = -1.0;
	bool diskFreeKnown = false;
	quint64 diskFreeBytes = 0;
	// Engine
	bool engineRunning = false;
	double fps = 0.0;
	double targetFps = 0.0;
	double renderMs = 0.0;
	quint32 laggedFrames = 0;  // new since the previous entry
	quint32 skippedFrames = 0; // new since the previous entry
	bool streaming = false;    // the stream output is live or reconnecting
	double streamKbps = -1.0;
	quint32 streamDropped = 0; // new since the previous entry
	bool recording = false;
	quint32 recordDropped = 0; // new since the previous entry
};

struct SessionRecord {
	QString kind;           // "stream", "test-stream" (local endpoint) or "recording"
	QDateTime start;        // UTC
	QDateTime end;          // UTC; invalid while still running
	qint64 durationMs = 0;
	QString service;        // "Twitch", "Custom RTMP"; never a server address or key
	QString encoder;
	double avgKbps = -1.0;  // streams only
	quint32 droppedFrames = 0;
	quint32 totalFrames = 0;
	quint32 laggedFrames = 0;
	quint32 skippedFrames = 0;
	int reconnects = 0;
	double peakAppCpu = -1.0;
	double avgAppCpu = -1.0;
	double peakPcCpu = -1.0;
	bool failed = false;    // the output stopped with an error
	bool active() const { return !end.isValid(); }
};

// A whole-PC condition worth knowing about while live. Advice only.
struct HostAdvisory {
	QString id;
	QString title;
	QString evidence;
	QString advice;
};

namespace detail {
// Lives on the sampling thread.
class HostWorker final : public QObject {
	Q_OBJECT
public:
	explicit HostWorker(int intervalMs);
	~HostWorker() override;
	// Any thread: the sample in progress skips its remaining readings.
	void cancel() { m_cancel.store(true); }
	// QA, any thread: the next sample first blocks for ms, as a Windows counter
	// call that does not return would, whatever cancel() says.
	void qaStall(int ms) { m_qaStallMs.store(ms); }
	bool qaStalled() const { return m_qaStalled.load(); }
public slots:
	void begin();
	void setInterval(int ms);
	void sampleNow();
	void rescanFamily();
	void setGpuWanted(bool wanted);
signals:
	void sampled(const spindle::hoststats::HostSample &sample);

private:
	std::unique_ptr<hoststats::HostSampler> m_sampler;
	QTimer *m_timer = nullptr;
	int m_intervalMs;
	bool m_gpuWanted = false;
	std::atomic<bool> m_cancel{false};
	std::atomic<int> m_qaStallMs{0};
	std::atomic<bool> m_qaStalled{false};
};
} // namespace detail

class HealthMonitor final : public QObject {
	Q_OBJECT

public:
	static constexpr int kHistoryCapacity = 300; // 10 minutes at 2 s
	static constexpr int kSessionsInMemory = 50;
	static constexpr int kSessionsKept = 100;
	static constexpr int kSchemaVersion = 1;

	explicit HealthMonitor(Studio *studio, QObject *parent = nullptr);
	~HealthMonitor() override;
	static HealthMonitor *instance();

	void setLowImpact(bool on);
	// The expensive host readings (GPU Engine counters) are taken while a
	// view wants them or a stream or recording runs. Demand-counted per view.
	void setDetailWanted(const void *viewer, bool wanted);
	bool detailSampling() const { return m_detailOn; }
	int engineIntervalMs() const { return m_engineTimer.interval(); }
	int hostIntervalMs() const { return m_hostIntervalMs; }

	// Latest engine tick.
	bool engineRunning() const { return m_engineRunning; }
	const engine::EngineStats &engineStats() const { return m_stats; }
	const engine::StreamStatus &streamStatus() const { return m_stream; }
	const engine::OutputStatus &recordingStatus() const { return m_record; }
	const OverloadAnalyzer &overload() const { return m_overload; }

	// Latest host sample (with the per-process list).
	bool hasHost() const { return m_hostCount > 0; }
	const hoststats::HostSample &latestHost() const { return m_host; }
	qint64 hostSamples() const { return m_hostCount; }
	// Average CPU time of the sampling thread per sample, in ms (< 0 until known).
	double samplerCpuMsPerSample() const;

	const Ring<HealthPoint> &history() const { return m_history; }
	QVector<HostAdvisory> advisories() const { return m_advisories; }

	// Newest first; running sessions included.
	QVector<SessionRecord> sessions() const;
	bool keepHistory() const { return m_keepHistory; }
	bool setKeepHistory(bool keep, QString *error);
	bool clearSavedHistory(QString *error);
	int savedSessionCount() const { return int(m_saved.size()); }
	QString historyProblem() const { return m_historyProblem; }

	// CSV to a file the owner chose. Unavailable readings are empty cells.
	bool exportReadings(const QString &path, QString *error) const;
	bool exportSessions(const QString &path, QString *error) const;
	static QString readingsCsv(const Ring<HealthPoint> &history);
	static QString sessionsCsv(const QVector<SessionRecord> &sessions);

	// QA only: feed a host sample as if the sampling thread had taken it.
	void qaInjectHost(const hoststats::HostSample &sample) { onHost(sample); }
	void qaClearHistory() { m_history.clear(); }
	// QA only: the next sample blocks the sampling thread for ms, as a Windows
	// counter call that does not return would, and ignores cancel().
	void qaStallNextSample(int ms) { m_worker->qaStall(ms); }
	bool qaSamplerStalled() const { return m_worker && m_worker->qaStalled(); }
	QThread *qaSamplingThread() const { return m_thread; }

signals:
	void engineTicked();
	void hostSampled();
	void sessionsChanged();

private:
	struct Tracker {
		bool active = false;
		SessionRecord rec;
		uint64_t startBytes = 0;
		uint64_t lastBytes = 0;
		quint32 startLagged = 0;
		quint32 startSkipped = 0;
		double cpuSum = 0.0;
		int cpuCount = 0;
	};

	void tickEngine();
	void onHost(const hoststats::HostSample &sample);
	void diagnose();
	void trackSessions();
	void beginSession(Tracker &t, const QString &kind);
	void rescanFamily();
	void endSession(Tracker &t, bool failed);
	void updateAdvisories();
	void loadHistory();
	bool saveHistory(QString *error);

	Studio *m_studio;
	QTimer m_engineTimer;
	QElapsedTimer m_clock;
	// Heap-allocated: if the sampling thread does not stop in time at exit,
	// it is left to finish rather than destroyed while it runs.
	QThread *m_thread = nullptr;
	detail::HostWorker *m_worker = nullptr;
	QSet<const void *> m_detailViewers;
	bool m_detailOn = false;
	void updateDetail();
	int m_hostIntervalMs = 2000;

	bool m_engineRunning = false;
	engine::EngineStats m_stats;
	engine::StreamStatus m_stream;
	engine::OutputStatus m_record;
	OverloadAnalyzer m_overload;

	hoststats::HostSample m_host;
	qint64 m_hostCount = 0;
	double m_firstSamplerCpuMs = -1.0;
	qint64 m_firstSamplerIndex = 0;

	Ring<HealthPoint> m_history{kHistoryCapacity};
	quint32 m_prevLagged = 0, m_prevSkipped = 0, m_prevStreamDropped = 0, m_prevRecordDropped = 0;
	bool m_havePrev = false;

	QVector<HostAdvisory> m_advisories;
	int m_memHigh = 0, m_cpuHigh = 0;

	Tracker m_streamTrack;
	Tracker m_recordTrack;
	QVector<SessionRecord> m_done;  // this run, newest last
	QVector<SessionRecord> m_saved; // from disk, newest last
	bool m_keepHistory = false;
	QString m_historyProblem;
	bool m_historyReadOnly = false;
};

} // namespace spindle

// SPDX-License-Identifier: GPL-2.0-or-later
//
// Whole-PC readings for the Insights page, sampled the way Kerlo samples
// them (vatariii/Kerlo, WindowsSampler): GetSystemTimes for processor time,
// GlobalMemoryStatusEx for physical memory, per-adapter byte counters for
// network traffic and the Windows "GPU Engine" and "PhysicalDisk"
// performance counters. Kerlo stays a standalone app; this is a native port
// of its sampling patterns, not a second copy of Kerlo running.
//
// Three readings differ from Kerlo on purpose (Stage 4 comparison); do not
// "re-align" them:
// - GPU: Kerlo adds every 3D engine instance of every adapter and clamps the
//   sum at 100 %, so two half-busy adapters read as one full one. Here the
//   processes on one physical engine are added (as Task Manager does) and the
//   busiest engine is reported.
// - GPU discovery: one wildcard query per sample, so a new process counts at
//   once (Kerlo rediscovers instances every 30 s).
// - Network: loopback, tunnel, software and filter interfaces are left out, so
//   traffic through a VPN, Hyper-V or WSL adapter is not counted twice.
//
// Every reading is either measured or unavailable (negative / known=false).
// Nothing is estimated, and nothing is filled with zero when Windows does not
// answer. No temperature, VRAM, power or "total GPU" figure is produced,
// because none of them is measured here.
//
// A HostSampler is used from one thread at a time (the health monitor's
// sampling thread). It changes nothing on the system: it only reads.
#pragma once

#include "core/ProcessStats.hpp"

#include <QElapsedTimer>
#include <QHash>
#include <QMetaType>
#include <QString>

#include <atomic>
#include <memory>

namespace spindle::hoststats {

// Windows "GPU Engine" counters, grouped by physical engine. Task Manager
// shows the busiest engine of an adapter; so does this. It is not a total
// GPU figure and says nothing about memory, clocks or temperature.
struct GpuReading {
	bool available = false;      // the counters answered this sample
	double busiest3D = -1.0;     // busiest 3D engine on any adapter, % (whole PC)
	double app3D = -1.0;         // Spindle Studio's processes on their busiest 3D engine, %
	double videoEncode = -1.0;   // busiest dedicated video-encode engine, %; < 0 when none exists
	double appVideoEncode = -1.0;
	int instances = 0;           // engine instances Windows reported
	QString status;              // plain-language diagnostic for tooltips and the page
};

struct HostSample {
	qint64 wallMs = 0;            // QDateTime::currentMSecsSinceEpoch()
	double cpuPercent = -1.0;     // whole PC, time the processors were busy
	bool memKnown = false;
	quint64 memUsedBytes = 0;
	quint64 memTotalBytes = 0;
	double netDownBps = -1.0;     // physical adapters only (no loopback, tunnels or filters)
	double netUpBps = -1.0;
	int netAdapters = 0;
	double diskBytesPerSec = -1.0; // all physical disks, read + write
	GpuReading gpu;
	procstats::Totals app;        // Spindle Studio and every process it started
	double sampleWallMs = 0.0;    // how long this sample took to take
	double gpuWallMs = -1.0;      // of which reading the GPU Engine counters
	double procWallMs = -1.0;     // of which the process family
	double netWallMs = -1.0;      // of which the network adapters
	double cpuMemWallMs = -1.0;   // of which processor times and memory
	double samplerCpuMs = -1.0;   // CPU time the sampling thread has used so far (filled by its owner)
	quint64 gpuQueries = 0;       // GPU Engine collections by this sampler so far, this one included
};

class HostSampler {
public:
	HostSampler();
	~HostSampler();
	HostSampler(const HostSampler &) = delete;
	HostSampler &operator=(const HostSampler &) = delete;

	HostSample sample();
	void requestFamilyRescan() { m_proc.requestRescan(); }
	// The GPU Engine counters are a wildcard query over every engine of
	// every process: the most expensive reading here. They are read only
	// while someone looks at them (Insights) or a stream or recording runs.
	void setGpuWanted(bool wanted);
	// Takes the first of the two collections a utilisation reading needs.
	void primeGpu();
	bool gpuWanted() const { return m_gpuWanted; }
	// Set from another thread to skip the rest of a sample (shutdown).
	void setCancelFlag(const std::atomic<bool> *cancel) { m_cancel = cancel; }
	// GPU Engine collections since this sampler was made (QA).
	quint64 gpuQueries() const { return m_gpuQueries; }

	// Parses a "GPU Engine" instance name
	// (pid_1234_luid_0x0_0x1_phys_0_eng_3_engtype_3D). Public for tests.
	struct EngineInstance {
		quint32 pid = 0;
		QString engineKey; // luid + phys + eng: one physical engine
		QString engineType;
	};
	static bool parseEngineInstance(const QString &name, EngineInstance *out);

private:
	struct Pdh;
	std::unique_ptr<Pdh> m_pdh;
	procstats::Sampler m_proc;

	bool m_haveTimes = false;
	quint64 m_idle = 0, m_kernel = 0, m_user = 0;

	bool m_gpuWanted = true;
	quint64 m_gpuQueries = 0;
	const std::atomic<bool> *m_cancel = nullptr;

	bool cancelled() const { return m_cancel && m_cancel->load(std::memory_order_relaxed); }

	QHash<quint64, QPair<quint64, quint64>> m_net; // adapter LUID -> (in, out) octets
	QElapsedTimer m_netClock;
	qint64 m_netLastMs = -1;

	double readCpu();
	void readMemory(HostSample &s);
	void readNetwork(HostSample &s);
	void readCounters(HostSample &s);
};

} // namespace spindle::hoststats

Q_DECLARE_METATYPE(spindle::hoststats::HostSample)

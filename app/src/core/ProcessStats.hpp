// SPDX-License-Identifier: GPL-2.0-or-later
//
// CPU and memory of Spindle Studio together with every process it started
// (the Chromium helpers of browser sources, obs-nvenc-test, ...), so the
// performance strip shows the real cost of the application, not only of
// the main process.
#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QString>
#include <QVector>

namespace spindle::procstats {

struct ProcessInfo {
	quint32 pid = 0;
	quint32 parentPid = 0;
	QString name;               // executable file name only
	quint64 workingSetBytes = 0;
	quint64 privateBytes = 0;
	double cpuPercent = -1.0;   // share of all logical CPUs; < 0 until two samples exist
	double gpu3DPercent = -1.0; // busiest 3D engine this process uses; < 0 unknown (hoststats fills it)
};

struct Totals {
	int processCount = 0;       // including the main process
	int childCount = 0;
	quint64 workingSetBytes = 0;
	quint64 privateBytes = 0;
	double cpuPercent = -1.0;
	QVector<ProcessInfo> processes; // main process first
};

// Samples the current process and all of its descendants. Call sample()
// periodically (e.g. every 2 s); CPU is the delta between samples.
//
// Finding the descendants needs a snapshot of every process on the PC, the
// expensive part. It is taken on the first sample, every `rescanMs` after
// that, and as soon as a known member has exited. In between, only the known
// members are read; each is matched by its creation time, so a process that
// reuses a PID is never counted as one of ours. A helper started between two
// scans is counted from the next scan on (at most `rescanMs` later).
class Sampler {
public:
	explicit Sampler(int rescanMs = 10000) : m_rescanMs(rescanMs) {}
	Totals sample();
	bool lastSampleScanned() const { return m_lastScanned; }
	// The next sample scans again, e.g. because an output just started its
	// own writer process.
	void requestRescan() { m_lost = true; }

private:
	struct Member {
		quint32 pid = 0;
		quint32 parent = 0;
		QString name;
		quint64 created = 0; // creation time, learned on first open
	};
	struct Prev {
		quint64 cpu100ns = 0;
		quint64 created = 0;
	};
	void scan();

	QVector<Member> m_family; // main process first
	QHash<quint32, Prev> m_prev;
	QElapsedTimer m_clock;
	qint64 m_lastMs = -1;
	qint64 m_lastScanMs = -1;
	int m_rescanMs;
	bool m_lost = false;
	bool m_lastScanned = false;
};

} // namespace spindle::procstats

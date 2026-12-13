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
// periodically (e.g. once per second); CPU is the delta between samples.
class Sampler {
public:
	Totals sample();

private:
	struct Prev {
		quint64 cpu100ns = 0;
	};
	QHash<quint32, Prev> m_prev;
	QElapsedTimer m_clock;
	qint64 m_lastMs = -1;
};

} // namespace spindle::procstats

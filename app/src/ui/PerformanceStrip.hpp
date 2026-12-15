// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QElapsedTimer>
#include <QFrame>
#include <QTimer>

#include "app/OverloadAnalyzer.hpp"

#include "core/ProcessStats.hpp"

class QLabel;

namespace spindle {
class Studio;
}
namespace spindle::engine {
struct EngineStats;
}

namespace spindle::ui {

// Bottom status strip. Every value comes from the engine's own counters
// (libobs video/output statistics, process CPU and memory, free disk space
// on the recording drive); unavailable values are shown as "—".
class PerformanceStrip final : public QFrame {
	Q_OBJECT

public:
	explicit PerformanceStrip(Studio *studio, QWidget *parent = nullptr);
	void setLowImpact(bool on);
	void refresh();
	const OverloadAnalyzer &overload() const { return m_overload; }

private:
	Studio *m_studio;
	QTimer m_timer;
	procstats::Sampler m_proc;
	QLabel *m_health;
	QLabel *m_fps;
	QLabel *m_render;
	QLabel *m_lagged;
	QLabel *m_skipped;
	QLabel *m_cpu;
	QLabel *m_memory;
	QLabel *m_disk;
	QLabel *m_canvas;
	quint32 m_lastLagged = 0;
	quint32 m_lastSkipped = 0;
	// Overload diagnostics: reads the same counters; advice only.
	OverloadAnalyzer m_overload;
	QElapsedTimer m_clock;
	void diagnose(const engine::EngineStats &s);
	void fitCanvasLabel();

protected:
	void resizeEvent(QResizeEvent *event) override;
};

} // namespace spindle::ui

// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QFrame>
#include <QHash>
#include <QStringList>

#include "app/OverloadAnalyzer.hpp"

class QLabel;

namespace spindle {
class HealthMonitor;
class Studio;
}
namespace spindle::engine {
struct EngineStats;
}

namespace spindle::ui {

// Bottom status strip. Every value comes from the shared health monitor
// (libobs video/output statistics, Spindle Studio's process family, free
// disk space on the recording drive); unavailable values are shown as "—".
// The strip samples nothing itself.
class PerformanceStrip final : public QFrame {
	Q_OBJECT

public:
	PerformanceStrip(Studio *studio, HealthMonitor *monitor, QWidget *parent = nullptr);
	void refresh();
	const OverloadAnalyzer &overload() const;
	// QA: the render readout as shown ("Render 1.23 ms").
	QString renderText() const;
	// QA: the readouts a narrow window leaves out (their text).
	QStringList hiddenMetrics() const { return m_hidden; }

private:
	Studio *m_studio;
	HealthMonitor *m_monitor;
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
	QHash<const QLabel *, int> m_widest; // each readout keeps its widest text's width
	QStringList m_hidden;
	void refreshProcess();
	void showOverload();
	void fitMetrics();

protected:
	void resizeEvent(QResizeEvent *event) override;
};

} // namespace spindle::ui

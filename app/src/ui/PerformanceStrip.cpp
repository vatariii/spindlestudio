// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/PerformanceStrip.hpp"

#include "app/Studio.hpp"
#include "ui/Widgets.hpp"

#include <QHBoxLayout>
#include <QLabel>

namespace spindle::ui {

using namespace engine;

PerformanceStrip::PerformanceStrip(Studio *studio, QWidget *parent) : QFrame(parent), m_studio(studio)
{
	setObjectName(QStringLiteral("StatusStrip"));
	auto *lay = new QHBoxLayout(this);
	lay->setContentsMargins(14, 5, 14, 5);
	lay->setSpacing(18);

	m_health = chip(QStringLiteral("Engine"), QStringLiteral("live"), this);
	lay->addWidget(m_health);
	auto metric = [this, lay](const QString &tip) {
		auto *l = label(QStringLiteral("—"), "Metric", this);
		l->setToolTip(tip);
		lay->addWidget(l);
		return l;
	};
	m_fps = metric(QStringLiteral("Frames per second rendered by the engine, and the target rate"));
	m_render = metric(QStringLiteral("Average time to render a frame"));
	m_lagged = metric(QStringLiteral("Frames missed because rendering took too long (since start)"));
	m_skipped = metric(QStringLiteral("Frames skipped by encoding because of encoder lag (since start)"));
	m_cpu = metric(QStringLiteral("CPU used by Spindle Studio and the processes it started (browser sources)"));
	m_memory = metric(QStringLiteral("Memory used by Spindle Studio and the processes it started"));
	m_disk = metric(QStringLiteral("Free space on the recording drive"));
	lay->addStretch(1);
	m_canvas = metric(QStringLiteral("Base canvas → scaled output resolution"));

	m_timer.setInterval(1000);
	m_timer.setTimerType(Qt::CoarseTimer);
	connect(&m_timer, &QTimer::timeout, this, &PerformanceStrip::refresh);
	m_timer.start();
	refresh();
}

void PerformanceStrip::setLowImpact(bool on)
{
	m_timer.setInterval(on ? 2000 : 1000);
}

void PerformanceStrip::refresh()
{
	BroadcastEngine *engine = m_studio->engine();
	const EngineHealth health = engine->health();
	switch (health) {
	case EngineHealth::Ready:
		m_health->setText(QStringLiteral("Engine ready"));
		m_health->setProperty("tone", QStringLiteral("live"));
		break;
	case EngineHealth::Degraded:
		m_health->setText(QStringLiteral("Engine degraded"));
		m_health->setProperty("tone", QStringLiteral("warn"));
		break;
	case EngineHealth::Failed:
		m_health->setText(QStringLiteral("Engine failed"));
		m_health->setProperty("tone", QStringLiteral("error"));
		break;
	default:
		m_health->setText(QStringLiteral("Engine stopped"));
		m_health->setProperty("tone", QStringLiteral("warn"));
		break;
	}
	repolish(m_health);
	m_health->setToolTip(engine->description());

	const EngineStats s = engine->stats(m_studio->settings().profile().recording.directory);
	if (s.targetFps <= 0) {
		for (QLabel *l : {m_fps, m_render, m_lagged, m_skipped, m_cpu, m_memory, m_disk, m_canvas})
			l->setText(QStringLiteral("—"));
		return;
	}
	m_fps->setText(QStringLiteral("%1 / %2 fps").arg(s.activeFps, 0, 'f', 2).arg(s.targetFps, 0, 'f', 2));
	setTone(m_fps, s.activeFps < s.targetFps * 0.95 ? QStringLiteral("warn") : QString());
	m_render->setText(QStringLiteral("Render %1 ms").arg(s.avgRenderMs, 0, 'f', 2));
	const double frameBudget = 1000.0 / s.targetFps;
	setTone(m_render, s.avgRenderMs > frameBudget * 0.8 ? QStringLiteral("warn") : QString());

	const double laggedPct = s.renderTotal ? 100.0 * s.renderLagged / s.renderTotal : 0.0;
	m_lagged->setText(QStringLiteral("Lagged %1 (%2%)").arg(s.renderLagged).arg(laggedPct, 0, 'f', 1));
	setTone(m_lagged, s.renderLagged > m_lastLagged ? QStringLiteral("warn") : QString());
	m_lastLagged = s.renderLagged;

	const double skippedPct = s.encodeTotal ? 100.0 * s.encodeSkipped / s.encodeTotal : 0.0;
	m_skipped->setText(QStringLiteral("Skipped %1 (%2%)").arg(s.encodeSkipped).arg(skippedPct, 0, 'f', 1));
	setTone(m_skipped, s.encodeSkipped > m_lastSkipped ? QStringLiteral("warn") : QString());
	m_lastSkipped = s.encodeSkipped;

	// Whole application: the main process plus its children (CEF helpers of
	// browser sources run out of process and would otherwise be invisible).
	const procstats::Totals pt = m_proc.sample();
	const double cpu = pt.cpuPercent >= 0 ? pt.cpuPercent : s.cpuPercent;
	const QString procs = pt.childCount > 0 ? QStringLiteral(" · %1 processes").arg(pt.processCount) : QString();
	m_cpu->setText(cpu >= 0 ? QStringLiteral("CPU %1%%2").arg(cpu, 0, 'f', 1).arg(procs) : QStringLiteral("CPU —"));
	const quint64 mem = pt.privateBytes ? pt.privateBytes : s.residentBytes;
	m_memory->setText(mem ? QStringLiteral("Memory %1").arg(formatBytes(mem)) : QStringLiteral("Memory —"));
	QStringList detail;
	for (const procstats::ProcessInfo &p : pt.processes)
		detail << QStringLiteral("%1 (%2): CPU %3 · %4 private")
				  .arg(p.name)
				  .arg(p.pid)
				  .arg(p.cpuPercent >= 0 ? QStringLiteral("%1%").arg(p.cpuPercent, 0, 'f', 1) : QStringLiteral("—"))
				  .arg(formatBytes(p.privateBytes));
	const QString tip = detail.isEmpty() ? QString() : detail.join(QLatin1Char('\n'));
	m_cpu->setToolTip(QStringLiteral("CPU used by Spindle Studio and the processes it started (share of all "
					 "logical processors). GPU use is not measured.\n") + tip);
	m_memory->setToolTip(QStringLiteral("Private memory of Spindle Studio and the processes it started.\n") + tip);
	m_disk->setText(s.diskKnown ? QStringLiteral("Disk %1 free").arg(formatBytes(s.diskFreeBytes))
				    : QStringLiteral("Disk —"));
	setTone(m_disk, s.diskKnown && s.diskFreeBytes < 10ull * 1024 * 1024 * 1024 ? QStringLiteral("warn") : QString());
	m_canvas->setText(QStringLiteral("%1×%2 → %3×%4")
				  .arg(s.baseWidth)
				  .arg(s.baseHeight)
				  .arg(s.outputWidth)
				  .arg(s.outputHeight));
}

} // namespace spindle::ui

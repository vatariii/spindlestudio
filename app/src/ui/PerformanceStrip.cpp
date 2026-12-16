// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/PerformanceStrip.hpp"

#include "app/HealthMonitor.hpp"
#include "app/Studio.hpp"
#include "ui/Widgets.hpp"

#include <QHBoxLayout>
#include <QLabel>

#include <algorithm>

namespace spindle::ui {

using namespace engine;

PerformanceStrip::PerformanceStrip(Studio *studio, HealthMonitor *monitor, QWidget *parent)
	: QFrame(parent), m_studio(studio), m_monitor(monitor)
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

	connect(m_monitor, &HealthMonitor::engineTicked, this, &PerformanceStrip::refresh);
	connect(m_monitor, &HealthMonitor::hostSampled, this, &PerformanceStrip::refreshProcess);
	refresh();
}

const OverloadAnalyzer &PerformanceStrip::overload() const
{
	return m_monitor->overload();
}

QString PerformanceStrip::renderText() const
{
	return m_render->text();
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

	const EngineStats &s = m_monitor->engineStats();
	if (!m_monitor->engineRunning()) {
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

	refreshProcess();
	m_disk->setText(s.diskKnown ? QStringLiteral("Disk %1 free").arg(formatBytes(s.diskFreeBytes))
				    : QStringLiteral("Disk —"));
	setTone(m_disk, s.diskKnown && s.diskFreeBytes < 10ull * 1024 * 1024 * 1024 ? QStringLiteral("warn") : QString());
	m_canvas->setText(QStringLiteral("%1×%2 → %3×%4")
				  .arg(s.baseWidth)
				  .arg(s.baseHeight)
				  .arg(s.outputWidth)
				  .arg(s.outputHeight));
	showOverload();
	fitMetrics();
}

// Whole application: the main process plus its children (CEF helpers of
// browser sources run out of process and would otherwise be invisible),
// from the monitor's latest host sample. Until the first one arrives the
// strip says it is measuring: the main process figures libobs keeps would be
// a different reading (one process, resident memory) under the same label.
void PerformanceStrip::refreshProcess()
{
	if (!m_monitor->engineRunning())
		return;
	const procstats::Totals &pt = m_monitor->latestHost().app;
	const bool have = m_monitor->hasHost();
	const double cpu = have ? pt.cpuPercent : -1.0;
	const QString procs = have && pt.childCount > 0 ? QStringLiteral(" · %1 processes").arg(pt.processCount) : QString();
	m_cpu->setText(cpu >= 0 ? QStringLiteral("CPU %1%%2").arg(cpu, 0, 'f', 1).arg(procs)
				: QStringLiteral("CPU measuring…"));
	const quint64 mem = have ? pt.privateBytes : 0;
	m_memory->setText(mem ? QStringLiteral("Memory %1").arg(formatBytes(mem)) : QStringLiteral("Memory measuring…"));
	QStringList detail;
	if (have)
		for (const procstats::ProcessInfo &p : pt.processes)
			detail << QStringLiteral("%1 (%2): CPU %3 · %4 private")
					  .arg(p.name)
					  .arg(p.pid)
					  .arg(p.cpuPercent >= 0 ? QStringLiteral("%1%").arg(p.cpuPercent, 0, 'f', 1)
								 : QStringLiteral("—"))
					  .arg(formatBytes(p.privateBytes));
	const QString tip = detail.isEmpty() ? QString() : detail.join(QLatin1Char('\n'));
	m_cpu->setToolTip(QStringLiteral("CPU used by Spindle Studio and the processes it started (share of all "
					 "logical processors). Insights has the history and the GPU engines.\n") + tip);
	m_memory->setToolTip(QStringLiteral("Private memory of Spindle Studio and the processes it started.\n") + tip);
}

// A window too narrow for every readout leaves out the least important ones
// instead of clipping them all: the canvas size first, then memory, disk,
// CPU and render time. Frame rate, lagged and skipped frames stay, and so
// does any readout showing a warning. The strip's tooltip names what is left
// out; Insights has every value. Each readout keeps the width of its widest
// text so far, so values changing every second neither shift their
// neighbours nor make a readout come and go.
void PerformanceStrip::fitMetrics()
{
	auto *lay = qobject_cast<QHBoxLayout *>(layout());
	if (!lay)
		return;
	const QList<QLabel *> byImportance = {m_fps, m_lagged, m_skipped, m_render, m_cpu, m_disk, m_memory, m_canvas};
	for (QLabel *l : byImportance) {
		const int w = std::max(m_widest.value(l), l->sizeHint().width());
		m_widest.insert(l, w);
		if (l != m_canvas)
			l->setMinimumWidth(w);
	}
	QList<QLabel *> ranked;
	for (QLabel *l : byImportance)
		if (!l->property("tone").toString().isEmpty())
			ranked << l;
	for (QLabel *l : byImportance)
		if (!ranked.contains(l))
			ranked << l;
	const QMargins m = lay->contentsMargins();
	int room = width() - m.left() - m.right() - m_health->sizeHint().width();
	bool full = false;
	m_hidden.clear();
	for (QLabel *l : ranked) {
		const int need = lay->spacing() + m_widest.value(l);
		const bool fits = !full && need <= room;
		if (fits)
			room -= need;
		else
			full = true; // what follows is less important: it stays out too
		if (l->isVisibleTo(this) != fits)
			l->setVisible(fits);
		if (!fits)
			m_hidden << l->text();
	}
	setToolTip(m_hidden.isEmpty() ? QString()
				      : QStringLiteral("Left out at this window width: %1. Insights shows every value.")
						.arg(m_hidden.join(QStringLiteral(" · "))));
}

void PerformanceStrip::resizeEvent(QResizeEvent *event)
{
	QFrame::resizeEvent(event);
	fitMetrics();
}

void PerformanceStrip::showOverload()
{
	BroadcastEngine *engine = m_studio->engine();
	const QVector<OverloadIssue> issues = m_monitor->overload().active();
	if (issues.isEmpty() || engine->health() != EngineHealth::Ready)
		return;
	const OverloadIssue &top = issues.first();
	m_health->setText(issues.size() > 1 ? QStringLiteral("%1 (+%2)").arg(top.title).arg(issues.size() - 1)
					    : top.title);
	m_health->setProperty("tone", top.severity == OverloadSeverity::Critical ? QStringLiteral("error")
										 : QStringLiteral("warn"));
	repolish(m_health);
	QStringList tip;
	for (const OverloadIssue &i : issues)
		tip << QStringLiteral("%1\n%2\n%3").arg(i.title, i.evidence, i.mitigation);
	m_health->setToolTip(tip.join(QStringLiteral("\n\n")));
}

} // namespace spindle::ui

// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/insights/InsightsPage.hpp"

#include "app/HealthMonitor.hpp"
#include "app/Studio.hpp"
#include "engine/BroadcastEngine.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QCheckBox>
#include <QDateTime>
#include <QDir>
#include <QHash>
#include <QSet>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLinearGradient>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QShowEvent>
#include <QStandardPaths>
#include <QThread>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace spindle::ui {

using namespace engine;

namespace {

QString pct(double v)
{
	return QStringLiteral("%1%").arg(v, 0, 'f', v < 10.0 ? 1 : 0);
}

// Bytes with a unit that keeps small values readable (formatBytes starts at MB).
QString bytesText(double b)
{
	b = std::max(0.0, b);
	if (b < 1024.0)
		return QStringLiteral("%1 B").arg(b, 0, 'f', 0);
	const char *units[] = {"KB", "MB", "GB", "TB"};
	int u = -1;
	while (b >= 1024.0 && u < 3) {
		b /= 1024.0;
		++u;
	}
	return QStringLiteral("%1 %2").arg(b, 0, 'f', b >= 100.0 ? 0 : 1).arg(QLatin1String(units[u]));
}

QString rate(double bytesPerSec)
{
	return bytesText(bytesPerSec) + QStringLiteral("/s");
}

// Network traffic in bits per second, the unit stream bitrates use.
QString bits(double kbit)
{
	kbit = std::max(0.0, kbit);
	if (kbit < 1000.0)
		return QStringLiteral("%1 kbps").arg(kbit, 0, 'f', kbit < 10.0 ? 1 : 0);
	return QStringLiteral("%1 Mbps").arg(kbit / 1000.0, 0, 'f', kbit < 100000.0 ? 1 : 0);
}

QString kbps(double v)
{
	return QStringLiteral("%1 kbps").arg(QLocale().toString(qRound64(v)));
}

// 1, 2, 5 × 10^n at or above v.
double niceCeil(double v)
{
	if (v <= 0.0)
		return 1.0;
	const double mag = std::pow(10.0, std::floor(std::log10(v)));
	for (double step : {1.0, 2.0, 5.0, 10.0})
		if (step * mag >= v)
			return step * mag;
	return 10.0 * mag;
}

double percentScale(double maxSeen)
{
	for (double s : {10.0, 25.0, 50.0})
		if (maxSeen <= s)
			return s;
	return 100.0;
}

QString processRole(const QString &exe)
{
	const QString n = exe.toLower();
	if (n == QLatin1String("spindle-studio.exe"))
		return QStringLiteral("Spindle Studio");
	if (n == QLatin1String("obs-browser-page.exe"))
		return QStringLiteral("Browser source renderer (Chromium)");
	if (n == QLatin1String("obs-ffmpeg-mux.exe"))
		return QStringLiteral("Recording writer");
	if (n.startsWith(QLatin1String("obs-nvenc-test")))
		return QStringLiteral("NVENC capability check");
	if (n.startsWith(QLatin1String("obs-amf-test")))
		return QStringLiteral("AMF capability check");
	if (n.startsWith(QLatin1String("obs-qsv-test")))
		return QStringLiteral("Quick Sync capability check");
	if (n.startsWith(QLatin1String("get-graphics-offsets")))
		return QStringLiteral("Game capture setup");
	if (n == QLatin1String("conhost.exe"))
		return QStringLiteral("Windows console host of a helper");
	return QStringLiteral("Started by Spindle Studio");
}

QString kindLabel(const QString &kind)
{
	if (kind == QLatin1String("test-stream"))
		return QStringLiteral("Local test stream");
	if (kind == QLatin1String("recording"))
		return QStringLiteral("Recording");
	return QStringLiteral("Stream");
}

QTreeWidget *makeTree(const QStringList &headers, const QString &name, QWidget *parent)
{
	auto *t = new QTreeWidget(parent);
	t->setObjectName(name);
	t->setHeaderLabels(headers);
	t->setRootIsDecorated(false);
	t->setUniformRowHeights(true);
	t->setSelectionMode(QAbstractItemView::SingleSelection);
	t->setAllColumnsShowFocus(true);
	t->setTextElideMode(Qt::ElideRight);
	t->header()->setStretchLastSection(true);
	t->header()->setSectionsMovable(false);
	t->header()->setHighlightSections(false);
	t->setFocusPolicy(Qt::StrongFocus);
	t->setAccessibleName(name);
	t->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
	return t;
}

// Fits a tree to its rows (up to maxRows), so the page scrolls instead of
// the list.
void fitRows(QTreeWidget *tree, int minRows, int maxRows)
{
	const int rows = std::clamp(tree->topLevelItemCount(), minRows, maxRows);
	const int rowH = std::max(tree->fontMetrics().height() + 14, 28);
	tree->setFixedHeight(tree->header()->sizeHint().height() + rows * rowH + 6);
}

} // namespace

// --- Sparkline --------------------------------------------------------------

Sparkline::Sparkline(QWidget *parent) : QWidget(parent)
{
	setMinimumHeight(64);
	setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
	setAttribute(Qt::WA_OpaquePaintEvent, false);
}

void Sparkline::setData(const QVector<Series> &series, qint64 windowStartMs, qint64 windowEndMs, double yMax,
			const QString &yMaxLabel, const QString &spanLabel, double reference)
{
	m_spanLabel = spanLabel;
	m_series = series;
	m_x0 = windowStartMs;
	m_x1 = std::max(windowEndMs, windowStartMs + 1);
	m_yMax = yMax > 0 ? yMax : 1.0;
	m_yMaxLabel = yMaxLabel;
	m_reference = reference;
	update();
}

void Sparkline::paintEvent(QPaintEvent *)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);
	// A band at the top holds the scale labels, so the plot never runs
	// under them.
	QFont small = font();
	small.setPointSizeF(small.pointSizeF() * 0.82);
	const int band = QFontMetrics(small).height() + 4;
	const QRectF all = QRectF(rect()).adjusted(1.0, 0.0, -1.0, -1.5);
	const QRectF r = all.adjusted(0.0, band, 0.0, 0.0);
	p.setFont(small);
	p.setPen(theme::text2);
	const QRectF labels(all.left() + 1.0, all.top(), all.width() - 2.0, band - 2.0);
	if (!m_spanLabel.isEmpty())
		p.drawText(labels, Qt::AlignLeft | Qt::AlignVCenter, m_spanLabel);
	if (!m_yMaxLabel.isEmpty())
		p.drawText(labels, Qt::AlignRight | Qt::AlignVCenter, m_yMaxLabel);

	p.setPen(QPen(theme::line, 1.0));
	p.drawLine(QPointF(r.left(), r.bottom()), QPointF(r.right(), r.bottom()));
	p.setPen(QPen(theme::line, 1.0, Qt::DotLine));
	p.drawLine(QPointF(r.left(), r.top() + 0.5), QPointF(r.right(), r.top() + 0.5));

	auto mapX = [&](double x) { return r.left() + (x - double(m_x0)) / double(m_x1 - m_x0) * r.width(); };
	auto mapY = [&](double y) { return r.bottom() - std::min(y, m_yMax) / m_yMax * (r.height() - 2.0); };

	if (m_reference > 0.0 && m_reference <= m_yMax) {
		QColor c = theme::warn;
		c.setAlpha(150);
		p.setPen(QPen(c, 1.0, Qt::DashLine));
		const double y = mapY(m_reference);
		p.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
	}

	for (const Series &s : m_series) {
		// Runs of measured points; an unavailable reading or a long gap
		// (the app was busy or the sampler paused) breaks the line.
		QVector<QVector<QPointF>> runs;
		QVector<QPointF> run;
		qint64 prevX = 0;
		for (const QPointF &pt : s.points) {
			const bool gap = !run.isEmpty() && pt.x() - double(prevX) > 15000.0;
			if (pt.y() < 0.0 || pt.x() < double(m_x0) || gap) {
				if (!run.isEmpty())
					runs.append(run);
				run.clear();
				if (pt.y() < 0.0 || pt.x() < double(m_x0))
					continue;
			}
			run.append(QPointF(mapX(pt.x()), mapY(pt.y())));
			prevX = qint64(pt.x());
		}
		if (!run.isEmpty())
			runs.append(run);
		for (const QVector<QPointF> &pts : runs) {
			if (pts.size() == 1) {
				p.setPen(Qt::NoPen);
				p.setBrush(s.color);
				p.drawEllipse(pts.first(), 2.0, 2.0);
				continue;
			}
			QPainterPath line(pts.first());
			for (int i = 1; i < pts.size(); ++i)
				line.lineTo(pts[i]);
			if (s.fill) {
				QPainterPath area = line;
				area.lineTo(pts.last().x(), r.bottom());
				area.lineTo(pts.first().x(), r.bottom());
				area.closeSubpath();
				QLinearGradient g(0, r.top(), 0, r.bottom());
				QColor top = s.color, bottom = s.color;
				top.setAlpha(70);
				bottom.setAlpha(0);
				g.setColorAt(0.0, top);
				g.setColorAt(1.0, bottom);
				p.setPen(Qt::NoPen);
				p.setBrush(g);
				p.drawPath(area);
			}
			p.setBrush(Qt::NoBrush);
			p.setPen(QPen(s.color, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
			p.drawPath(line);
		}
	}
}

// --- TrendTile --------------------------------------------------------------

TrendTile::TrendTile(const QString &key, const QString &title, const QString &tooltip, QWidget *parent)
	: QFrame(parent)
{
	setObjectName(QStringLiteral("Card"));
	setProperty("tileKey", key);
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(16, 13, 16, 12);
	lay->setSpacing(3);
	lay->addWidget(label(title, "PanelTitle", this));
	m_value = label(QStringLiteral("—"), "TileValue", this);
	m_value->setTextFormat(Qt::PlainText);
	lay->addWidget(m_value);
	m_detail = label(QString(), "Muted", this);
	m_detail->setTextFormat(Qt::PlainText);
	m_detail->setWordWrap(true);
	m_detail->setAlignment(Qt::AlignLeft | Qt::AlignTop);
	m_detail->setMinimumHeight(m_detail->fontMetrics().lineSpacing() * 2);
	lay->addWidget(m_detail);
	lay->addSpacing(6);
	m_graph = new Sparkline(this);
	lay->addWidget(m_graph, 1);
	setToolTip(tooltip);
	setAccessibleName(title);
	setMinimumWidth(220);
	setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
}

void TrendTile::setReading(const QString &value, const QString &detail, const QString &tone)
{
	m_unavailable = false;
	m_value->setText(value);
	if (m_value->property("tone").toString() != tone) {
		m_value->setProperty("tone", tone);
		repolish(m_value);
	}
	m_detail->setText(detail);
	setAccessibleDescription(value + QStringLiteral(". ") + detail);
}

void TrendTile::setUnavailable(const QString &value, const QString &why)
{
	m_unavailable = true;
	m_value->setText(value);
	if (m_value->property("tone").toString() != QLatin1String("muted")) {
		m_value->setProperty("tone", QStringLiteral("muted"));
		repolish(m_value);
	}
	m_detail->setText(why);
	setAccessibleDescription(value + QStringLiteral(". ") + why);
}

QString TrendTile::valueText() const
{
	return m_value->text();
}

QString TrendTile::detailText() const
{
	return m_detail->text();
}

// --- InsightsPage -----------------------------------------------------------

InsightsPage::InsightsPage(Studio *studio, HealthMonitor *monitor, QWidget *parent)
	: QScrollArea(parent), m_studio(studio), m_monitor(monitor)
{
	setObjectName(QStringLiteral("InsightsPage"));
	setWidgetResizable(true);
	setFrameShape(QFrame::NoFrame);
	m_content = new QWidget(this);
	auto *lay = new QVBoxLayout(m_content);
	lay->setContentsMargins(28, 24, 28, 24);
	lay->setSpacing(12);

	// --- header ------------------------------------------------------------------------
	auto *titleRow = new QHBoxLayout;
	titleRow->setSpacing(10);
	titleRow->addWidget(label(QStringLiteral("Insights"), "PageTitle", m_content));
	auto *local = chip(QStringLiteral("On this PC"), QStringLiteral("accent"), m_content);
	local->setToolTip(QStringLiteral("Readings come from Windows and the broadcast engine on this PC. Nothing is "
					 "uploaded."));
	titleRow->addWidget(local);
	titleRow->addStretch(1);
	auto *exportButton = new QToolButton(m_content);
	exportButton->setObjectName(QStringLiteral("InsightsExport"));
	exportButton->setText(QStringLiteral("Export"));
	exportButton->setProperty("menuButton", true);
	exportButton->setPopupMode(QToolButton::InstantPopup);
	exportButton->setToolTip(QStringLiteral("Save a CSV file where you choose. Nothing is exported by itself."));
	auto *menu = new QMenu(exportButton);
	connect(menu->addAction(QStringLiteral("Readings of the last 10 minutes (CSV)…")), &QAction::triggered, this,
		&InsightsPage::exportReadings);
	connect(menu->addAction(QStringLiteral("Stream and recording sessions (CSV)…")), &QAction::triggered, this,
		&InsightsPage::exportSessions);
	exportButton->setMenu(menu);
	titleRow->addWidget(exportButton);
	lay->addLayout(titleRow);

	m_cadence = label(QString(), "Muted", m_content);
	m_cadence->setWordWrap(true);
	lay->addWidget(m_cadence);
	m_note = label(QString(), "Muted", m_content);
	m_note->setWordWrap(true);
	m_note->hide();
	lay->addWidget(m_note);

	// --- health ------------------------------------------------------------------------
	auto *health = panel(m_content, "Card");
	auto *hv = new QVBoxLayout(health);
	hv->setContentsMargins(18, 15, 18, 15);
	hv->setSpacing(10);
	auto *hTop = new QHBoxLayout;
	hTop->setSpacing(10);
	hTop->addWidget(label(QStringLiteral("Health"), "SectionTitle", health));
	m_healthChip = chip(QStringLiteral("Steady"), QStringLiteral("live"), health);
	hTop->addWidget(m_healthChip);
	hTop->addStretch(1);
	hv->addLayout(hTop);
	m_issuesBox = new QWidget(health);
	m_issues = new QVBoxLayout(m_issuesBox);
	m_issues->setContentsMargins(0, 0, 0, 0);
	m_issues->setSpacing(10);
	hv->addWidget(m_issuesBox);
	m_noIssues = label(QStringLiteral("No problems detected. Watching rendering, encoding, the stream and recording "
					  "outputs, capture sources, and this PC's memory and processors. Advice only: "
					  "Spindle Studio never changes quality, stops an output or closes an app by "
					  "itself."),
			   "Muted", health);
	m_noIssues->setWordWrap(true);
	hv->addWidget(m_noIssues);
	hv->addWidget(divider(health));
	auto *facts = new QGridLayout;
	facts->setHorizontalSpacing(24);
	facts->setVerticalSpacing(2);
	auto fact = [&](int col, const QString &caption) {
		facts->addWidget(label(caption, "PanelTitle", health), 0, col);
		auto *v = label(QStringLiteral("—"), "Value", health);
		v->setTextFormat(Qt::PlainText);
		v->setWordWrap(true);
		facts->addWidget(v, 1, col, Qt::AlignTop);
		facts->setColumnStretch(col, 1);
		return v;
	};
	m_factStream = fact(0, QStringLiteral("Stream"));
	m_factRecord = fact(1, QStringLiteral("Recording"));
	m_factRender = fact(2, QStringLiteral("Rendering"));
	m_factEncode = fact(3, QStringLiteral("Encoding"));
	hv->addLayout(facts);
	lay->addWidget(health);

	auto addTile = [this](QVector<QWidget *> &list, const QString &key, const QString &title, const QString &tip) {
		auto *t = new TrendTile(key, title, tip, m_content);
		list.append(t);
		m_tiles.append(t);
	};

	// --- broadcast ---------------------------------------------------------------------
	{
		QGridLayout *grid = nullptr;
		section(QStringLiteral("Broadcast"),
			QStringLiteral("The engine's own counters, the same ones the status bar shows."), &grid, lay);
		QVector<QWidget *> tiles;
		addTile(tiles, QStringLiteral("render"), QStringLiteral("Frame render time"),
			QStringLiteral("Average time the compositor needs per frame. The dashed line is the frame budget at "
				       "the current frame rate."));
		addTile(tiles, QStringLiteral("bitrate"), QStringLiteral("Stream bitrate"),
			QStringLiteral("Bitrate the stream output is actually sending, as libobs measures it."));
		addTile(tiles, QStringLiteral("lost"), QStringLiteral("Frames lost"),
			QStringLiteral("Frames lost per sample: lagged (rendering late), skipped (encoder behind) and dropped "
				       "(network or disk)."));
		m_grids.append({grid, tiles});
	}

	// --- Spindle Studio ----------------------------------------------------------------
	{
		QGridLayout *grid = nullptr;
		section(QStringLiteral("Spindle Studio"),
			QStringLiteral("This app and every process it started, such as browser sources and the recording "
				       "writer."),
			&grid, lay);
		QVector<QWidget *> tiles;
		addTile(tiles, QStringLiteral("appCpu"), QStringLiteral("Processor"),
			QStringLiteral("Share of all logical processors used by Spindle Studio and the processes it started. "
				       "100% would mean every core fully busy."));
		addTile(tiles, QStringLiteral("appMemory"), QStringLiteral("Memory"),
			QStringLiteral("Private bytes: memory only these processes use. The working set (physical memory they "
				       "occupy right now, shared pages included) is shown below it."));
		addTile(tiles, QStringLiteral("appGpu"), QStringLiteral("GPU 3D engine"),
			QStringLiteral("How busy these processes keep the busiest 3D engine, from Windows GPU Engine "
				       "counters. Video memory and temperature are not measured."));
		m_grids.append({grid, tiles});

		auto *card = panel(m_content, "Card");
		auto *cv = new QVBoxLayout(card);
		cv->setContentsMargins(16, 13, 16, 12);
		cv->setSpacing(8);
		cv->addWidget(label(QStringLiteral("Processes"), "PanelTitle", card));
		m_processes = makeTree({QStringLiteral("Process"), QStringLiteral("What it is"), QStringLiteral("PID"),
					QStringLiteral("Processor"), QStringLiteral("Private memory"),
					QStringLiteral("Working set"), QStringLiteral("GPU 3D")},
				       QStringLiteral("InsightsProcesses"), card);
		// Names on the left take the spare width; the numbers sit right-aligned under
		// right-aligned headings, sized from the font so they hold at any scale.
		{
			QHeaderView *h = m_processes->header();
			const QFontMetrics fm(m_processes->font());
			h->setStretchLastSection(false);
			h->setSectionResizeMode(QHeaderView::Interactive);
			h->resizeSection(0, fm.horizontalAdvance(QStringLiteral("obs-browser-page.exe")) + 48);
			h->setSectionResizeMode(1, QHeaderView::Stretch);
			const QStringList widest{QString(), QString(), QStringLiteral("000000"), QStringLiteral("Unavailable"),
						 QStringLiteral("Unavailable"), QStringLiteral("Unavailable"), QStringLiteral("Unavailable")};
			for (int c = 2; c <= 6; ++c) {
				m_processes->headerItem()->setTextAlignment(c, Qt::AlignRight | Qt::AlignVCenter);
				h->resizeSection(c, std::max(fm.horizontalAdvance(m_processes->headerItem()->text(c)),
							     fm.horizontalAdvance(widest.at(c))) + 40);
			}
		}
		fitRows(m_processes, 2, 8);
		cv->addWidget(m_processes);
		lay->addWidget(card);
	}

	// --- This PC -----------------------------------------------------------------------
	{
		QGridLayout *grid = nullptr;
		section(QStringLiteral("This PC"),
			QStringLiteral("Everything running on this computer, not only Spindle Studio."), &grid, lay);
		QVector<QWidget *> tiles;
		addTile(tiles, QStringLiteral("pcCpu"), QStringLiteral("Processor"),
			QStringLiteral("Time the processors were busy, from Windows (GetSystemTimes). Task Manager's figure "
				       "can differ a little because it also accounts for clock speed."));
		addTile(tiles, QStringLiteral("pcMemory"), QStringLiteral("Memory"),
			QStringLiteral("Physical memory in use by everything on this PC."));
		addTile(tiles, QStringLiteral("gpu3D"), QStringLiteral("GPU 3D engine"),
			QStringLiteral("Busiest 3D engine on any graphics adapter, from Windows GPU Engine counters. Not "
				       "Task Manager's overall GPU figure; video memory, clocks and temperature are not "
				       "measured."));
		addTile(tiles, QStringLiteral("encode"), QStringLiteral("GPU video encode"),
			QStringLiteral("Busiest dedicated video-encode engine (NVENC, Quick Sync or AMF), when the graphics "
				       "driver reports one separately."));
		addTile(tiles, QStringLiteral("network"), QStringLiteral("Network"),
			QStringLiteral("Received and sent by the physical network adapters. Loopback, VPN tunnels and "
				       "virtual switches are left out so traffic is not counted twice. Every app's traffic, "
				       "not only the stream."));
		addTile(tiles, QStringLiteral("disk"), QStringLiteral("Disk"),
			QStringLiteral("Read and write rate of all physical disks (Windows PhysicalDisk counter), and free "
				       "space on the drive recordings go to."));
		m_grids.append({grid, tiles});
	}

	// --- sessions ----------------------------------------------------------------------
	{
		auto *card = panel(m_content, "Card");
		auto *cv = new QVBoxLayout(card);
		cv->setContentsMargins(18, 15, 18, 15);
		cv->setSpacing(10);
		auto *top = new QHBoxLayout;
		top->setSpacing(10);
		top->addWidget(label(QStringLiteral("Sessions"), "SectionTitle", card));
		top->addStretch(1);
		m_clear = button(QStringLiteral("Clear saved history…"), QStringLiteral("ghost"), card);
		m_clear->setObjectName(QStringLiteral("InsightsClearHistory"));
		top->addWidget(m_clear);
		cv->addLayout(top);
		m_keep = new QCheckBox(QStringLiteral("Keep a history of streams and recordings on this PC"), card);
		m_keep->setObjectName(QStringLiteral("InsightsKeepHistory"));
		m_keep->setToolTip(QStringLiteral("Saves the sessions listed here and future ones to your Spindle Studio "
						  "settings folder: times, length, bitrate, dropped frames and processor "
						  "use. No chat, titles, server addresses or stream keys."));
		cv->addWidget(m_keep);
		m_sessionsHint = label(QString(), "Muted", card);
		m_sessionsHint->setWordWrap(true);
		cv->addWidget(m_sessionsHint);
		m_sessions = makeTree({QStringLiteral("Started"), QStringLiteral("Kind"), QStringLiteral("Length"),
				       QStringLiteral("Average bitrate"), QStringLiteral("Dropped"),
				       QStringLiteral("Lagged / skipped"), QStringLiteral("Studio processor (average / peak)"),
				       QStringLiteral("Result")},
				      QStringLiteral("InsightsSessions"), card);
		m_sessions->header()->resizeSection(0, 150);
		m_sessions->header()->resizeSection(1, 170);
		m_sessions->header()->resizeSection(2, 100);
		m_sessions->header()->resizeSection(3, 150);
		m_sessions->header()->resizeSection(4, 130);
		m_sessions->header()->resizeSection(5, 150);
		m_sessions->header()->resizeSection(6, 250);
		cv->addWidget(m_sessions);
		lay->addWidget(card);

		connect(m_keep, &QCheckBox::toggled, this, [this](bool on) {
			if (on == m_monitor->keepHistory())
				return;
			QString error;
			if (!m_monitor->setKeepHistory(on, &error)) {
				const QSignalBlocker block(m_keep);
				m_keep->setChecked(m_monitor->keepHistory());
				showError(this, QStringLiteral("Session history"), error);
			}
			refreshSessions();
		});
		connect(m_clear, &QPushButton::clicked, this, [this]() {
			const int n = m_monitor->savedSessionCount();
			if (!confirm(this, QStringLiteral("Clear saved history"),
				     QStringLiteral("Delete the %1 saved session%2 from this PC? This cannot be undone.")
					     .arg(n)
					     .arg(n == 1 ? QString() : QStringLiteral("s")),
				     QStringLiteral("Delete"), true))
				return;
			QString error;
			if (!m_monitor->clearSavedHistory(&error))
				showError(this, QStringLiteral("Session history"), error);
			refreshSessions();
		});
	}

	m_sampler = label(QString(), "Muted", m_content);
	m_sampler->setWordWrap(true);
	lay->addWidget(m_sampler);
	lay->addStretch(1);
	setWidget(m_content);

	// Demand-driven: while the page is hidden nothing is redrawn; it catches
	// up from the monitor's history when shown.
	connect(m_monitor, &HealthMonitor::engineTicked, this, [this]() {
		if (isVisible())
			refreshEngine();
		else
			m_dirty = true;
	});
	connect(m_monitor, &HealthMonitor::hostSampled, this, [this]() {
		if (isVisible())
			refreshHost();
		else
			m_dirty = true;
	});
	connect(m_monitor, &HealthMonitor::sessionsChanged, this, [this]() {
		if (isVisible())
			refreshSessions();
		else
			m_dirty = true;
	});
}

QWidget *InsightsPage::section(const QString &title, const QString &subtitle, QGridLayout **grid, QVBoxLayout *into)
{
	auto *head = new QHBoxLayout;
	head->setSpacing(12);
	head->setContentsMargins(2, 10, 0, 0);
	head->addWidget(label(title, "SectionTitle", m_content));
	auto *sub = label(subtitle, "Muted", m_content);
	sub->setWordWrap(true);
	head->addWidget(sub, 1, Qt::AlignVCenter);
	into->addLayout(head);
	auto *g = new QGridLayout;
	g->setHorizontalSpacing(12);
	g->setVerticalSpacing(12);
	into->addLayout(g);
	*grid = g;
	return nullptr;
}

TrendTile *InsightsPage::tile(const QString &key) const
{
	for (TrendTile *t : m_tiles)
		if (t->property("tileKey").toString() == key)
			return t;
	return nullptr;
}

QString InsightsPage::healthText() const
{
	QStringList parts{m_healthChip->text()};
	for (QLabel *l : m_issuesBox->findChildren<QLabel *>())
		parts << l->text();
	return parts.join(QLatin1Char('\n'));
}

void InsightsPage::showEvent(QShowEvent *event)
{
	QScrollArea::showEvent(event);
	// The GPU Engine counters are read while this page is open.
	m_monitor->setDetailWanted(this, true);
	reflow();
	refreshNow();
}

void InsightsPage::hideEvent(QHideEvent *event)
{
	QScrollArea::hideEvent(event);
	if (HealthMonitor::instance() == m_monitor) // not when the window is torn down
		m_monitor->setDetailWanted(this, false);
}

void InsightsPage::resizeEvent(QResizeEvent *event)
{
	QScrollArea::resizeEvent(event);
	reflow();
}

void InsightsPage::reflow()
{
	const int width = viewport()->width() - 56;
	const int columns = width >= 960 ? 3 : 2;
	if (columns == m_columns)
		return;
	m_columns = columns;
	for (auto &g : m_grids) {
		for (QWidget *w : g.second)
			g.first->removeWidget(w);
		for (int i = 0; i < g.second.size(); ++i)
			g.first->addWidget(g.second[i], i / columns, i % columns);
		for (int c = 0; c < 3; ++c)
			g.first->setColumnStretch(c, c < columns ? 1 : 0);
	}
}

void InsightsPage::refreshNow()
{
	refreshEngine();
	refreshHost();
	refreshSessions();
	m_dirty = false;
}

void InsightsPage::setNote(const QString &text, const QString &tone)
{
	m_note->setText(text);
	setTone(m_note, tone);
	m_note->setVisible(!text.isEmpty());
}

void InsightsPage::refreshEngine()
{
	const int hostS = m_monitor->hostIntervalMs() / 1000;
	m_cadence->setText(QStringLiteral("Measured every %1 s from Windows counters and the broadcast engine. The last %2 "
					  "minutes stay in memory; nothing is uploaded, and nothing is saved unless "
					  "you export it or keep session history.")
				   .arg(hostS)
				   .arg(HealthMonitor::kHistoryCapacity * m_monitor->hostIntervalMs() / 60000));

	// Issues: overload causes first, then whole-PC advisories.
	struct Issue {
		QString title, evidence, advice;
		bool critical;
	};
	QVector<Issue> issues;
	for (const OverloadIssue &i : m_monitor->overload().active())
		issues.append({i.title, i.evidence, i.mitigation, i.severity == OverloadSeverity::Critical});
	for (const HostAdvisory &a : m_monitor->advisories())
		issues.append({a.title, a.evidence, a.advice, false});
	QString signature;
	for (const Issue &i : issues)
		signature += i.title + i.evidence + QLatin1Char('|');
	if (m_issuesBox->property("signature").toString() != signature || signature.isEmpty() != m_issuesBox->isHidden()) {
		m_issuesBox->setProperty("signature", signature);
		while (QLayoutItem *item = m_issues->takeAt(0)) {
			delete item->widget();
			delete item;
		}
		for (const Issue &i : issues) {
			auto *row = new QWidget(m_issuesBox);
			auto *rv = new QVBoxLayout(row);
			rv->setContentsMargins(0, 0, 0, 0);
			rv->setSpacing(2);
			auto *t = label(i.title, "Value", row);
			t->setTextFormat(Qt::PlainText);
			setTone(t, i.critical ? QStringLiteral("error") : QStringLiteral("warn"));
			rv->addWidget(t);
			for (const QString &line : {i.evidence, i.advice}) {
				if (line.isEmpty())
					continue;
				auto *l = label(line, "Muted", row);
				l->setTextFormat(Qt::PlainText);
				l->setWordWrap(true);
				rv->addWidget(l);
			}
			m_issues->addWidget(row);
		}
		m_issuesBox->setVisible(!issues.isEmpty());
		m_noIssues->setVisible(issues.isEmpty());
	}
	bool critical = false;
	for (const Issue &i : issues)
		critical = critical || i.critical;
	const QString chipText = issues.isEmpty() ? QStringLiteral("Steady")
				 : issues.size() == 1 ? QStringLiteral("1 problem")
						      : QStringLiteral("%1 problems").arg(issues.size());
	const QString chipTone = issues.isEmpty() ? QStringLiteral("live") : critical ? QStringLiteral("error")
										      : QStringLiteral("warn");
	if (m_healthChip->text() != chipText || m_healthChip->property("tone").toString() != chipTone) {
		m_healthChip->setText(chipText);
		m_healthChip->setProperty("tone", chipTone);
		repolish(m_healthChip);
	}

	const StreamStatus &st = m_monitor->streamStatus();
	QString stream;
	switch (st.phase) {
	case StreamPhase::Live: {
		const double dropPct = st.totalFrames ? 100.0 * st.droppedFrames / st.totalFrames : 0.0;
		// One multi-argument arg(): a "%3" in the service name stays text.
		stream = QStringLiteral("%1%2 · %3 · %4 dropped (%5%)")
				 .arg(st.loopbackTest ? QStringLiteral("Local test") : QStringLiteral("Live"),
				      st.serviceName.isEmpty() || st.loopbackTest ? QString()
										  : QStringLiteral(" on ") + st.serviceName,
				      kbps(st.kbps), QString::number(st.droppedFrames), QString::number(dropPct, 'f', 1));
		break;
	}
	case StreamPhase::Reconnecting:
		stream = QStringLiteral("Reconnecting (attempt %1)").arg(st.reconnectAttempts);
		break;
	case StreamPhase::Validating:
	case StreamPhase::Connecting:
		stream = QStringLiteral("Connecting…");
		break;
	case StreamPhase::Stopping:
		stream = QStringLiteral("Stopping…");
		break;
	case StreamPhase::Failed:
		stream = QStringLiteral("Stopped with an error");
		break;
	default:
		stream = QStringLiteral("Not streaming");
		break;
	}
	m_factStream->setText(stream);
	const OutputStatus &rec = m_monitor->recordingStatus();
	m_factRecord->setText(rec.phase == OutputPhase::Active
				      ? QStringLiteral("Recording %1 · %2 dropped")
						.arg(formatDuration(rec.elapsedMs))
						.arg(rec.droppedFrames)
				      : rec.phase == OutputPhase::Failed ? QStringLiteral("Stopped with an error")
									 : QStringLiteral("Not recording"));
	const EngineStats &s = m_monitor->engineStats();
	if (m_monitor->engineRunning()) {
		m_factRender->setText(QStringLiteral("%1 of %2 fps · %3 ms per frame")
					      .arg(s.activeFps, 0, 'f', 2)
					      .arg(s.targetFps, 0, 'f', 2)
					      .arg(s.avgRenderMs, 0, 'f', 2));
		const double skippedPct = s.encodeTotal ? 100.0 * s.encodeSkipped / s.encodeTotal : 0.0;
		m_factEncode->setText(QStringLiteral("%1 frames skipped since start (%2%)")
					      .arg(s.encodeSkipped)
					      .arg(skippedPct, 0, 'f', 1));
	} else {
		m_factRender->setText(QStringLiteral("Engine stopped"));
		m_factEncode->setText(QStringLiteral("Engine stopped"));
	}
	refreshEngineReadings();
}

// The primary readouts that come from the engine follow its 1 s tick, in
// step with Health and the performance strip; the graphs follow the host
// samples (every 2 s) and only show the history.
void InsightsPage::refreshEngineReadings()
{
	const EngineStats &es = m_monitor->engineStats();
	if (TrendTile *t = tile(QStringLiteral("render"))) {
		const double budget = es.targetFps > 0 ? 1000.0 / es.targetFps : -1.0;
		if (!m_monitor->engineRunning())
			t->setUnavailable(QStringLiteral("Engine stopped"), QStringLiteral("Rendering has not started."));
		else
			t->setReading(QStringLiteral("%1 ms").arg(es.avgRenderMs, 0, 'f', 2),
				      QStringLiteral("Budget %1 ms at %2 fps · %3 fps now")
					      .arg(budget, 0, 'f', 1)
					      .arg(es.targetFps, 0, 'f', es.targetFps == std::floor(es.targetFps) ? 0 : 2)
					      .arg(es.activeFps, 0, 'f', 2),
				      es.avgRenderMs > budget * 0.8 ? QStringLiteral("warn") : QString());
	}
	if (TrendTile *t = tile(QStringLiteral("bitrate"))) {
		const StreamStatus &st = m_monitor->streamStatus();
		if (st.phase == StreamPhase::Live || st.phase == StreamPhase::Reconnecting)
			t->setReading(kbps(st.kbps),
				      QStringLiteral("%1%2 dropped of %3 frames")
					      .arg(st.videoBitrateKbps > 0
							   ? QStringLiteral("Video target %1 · ").arg(kbps(st.videoBitrateKbps))
							   : QString())
					      .arg(st.droppedFrames)
					      .arg(st.totalFrames),
				      st.phase == StreamPhase::Reconnecting ? QStringLiteral("warn") : QString());
		else
			t->setUnavailable(QStringLiteral("Not streaming"),
					  QStringLiteral("Shows what the stream output sends while you are live or running "
							 "a local test."));
	}
}

void InsightsPage::refreshHost()
{
	const Ring<HealthPoint> &h = m_monitor->history();
	const hoststats::HostSample &host = m_monitor->latestHost();
	const bool have = m_monitor->hasHost();
	const bool warm = m_monitor->hostSamples() >= 2;
	// The graphs span the history held so far, in whole minutes (at least
	// one, at most the ring's 10), so early readings are not squeezed into
	// the right edge and the scale changes once a minute, not every sample.
	const qint64 maxWindow = qint64(HealthMonitor::kHistoryCapacity) * m_monitor->hostIntervalMs();
	const qint64 span = h.size() > 1 ? h.last().wallMs - h.at(0).wallMs : 0;
	const qint64 windowMs = std::clamp<qint64>((span + 59999) / 60000 * 60000, 60000, maxWindow);
	const qint64 x1 = h.isEmpty() ? QDateTime::currentMSecsSinceEpoch() : h.last().wallMs;
	const qint64 x0 = x1 - windowMs;
	const int minutes = int(windowMs / 60000);
	const QString spanLabel = QStringLiteral("Last %1 min").arg(minutes);
	const EngineStats &es = m_monitor->engineStats();

	auto series = [&](auto value) {
		QVector<QPointF> pts;
		pts.reserve(h.size());
		for (int i = 0; i < h.size(); ++i)
			pts.append(QPointF(double(h.at(i).wallMs), value(h.at(i))));
		return pts;
	};
	auto maxOf = [](const QVector<QPointF> &pts) {
		double m = 0.0;
		for (const QPointF &p : pts)
			m = std::max(m, p.y());
		return m;
	};
	const QColor lilac = theme::lilac, peach = theme::peach;

	// Broadcast -----------------------------------------------------------------------
	if (TrendTile *t = tile(QStringLiteral("render"))) {
		const auto pts = series([](const HealthPoint &p) { return p.engineRunning ? p.renderMs : -1.0; });
		const double budget = es.targetFps > 0 ? 1000.0 / es.targetFps : -1.0;
		const double yMax = niceCeil(std::max(budget > 0 ? budget * 1.2 : 1.0, maxOf(pts) * 1.1));
		t->graph()->setData({{pts, lilac, true}}, x0, x1, yMax, QStringLiteral("%1 ms").arg(yMax), spanLabel, budget);
	}
	if (TrendTile *t = tile(QStringLiteral("bitrate"))) {
		const auto pts = series([](const HealthPoint &p) { return p.streaming ? p.streamKbps : -1.0; });
		const StreamStatus &st = m_monitor->streamStatus();
		const double yMax = niceCeil(std::max({1000.0, double(st.videoBitrateKbps) * 1.2, maxOf(pts) * 1.1}));
		t->graph()->setData({{pts, lilac, true}}, x0, x1, yMax, kbps(yMax), spanLabel);
	}
	if (TrendTile *t = tile(QStringLiteral("lost"))) {
		const auto pts = series([](const HealthPoint &p) {
			return p.engineRunning ? double(p.laggedFrames + p.skippedFrames + p.streamDropped + p.recordDropped)
					       : -1.0;
		});
		quint64 lagged = 0, skipped = 0, dropped = 0;
		for (int i = 0; i < h.size(); ++i) {
			lagged += h.at(i).laggedFrames;
			skipped += h.at(i).skippedFrames;
			dropped += h.at(i).streamDropped + h.at(i).recordDropped;
		}
		const double yMax = niceCeil(std::max(5.0, maxOf(pts) * 1.1));
		t->graph()->setData({{pts, theme::warn, true}}, x0, x1, yMax, QStringLiteral("%1 per sample").arg(yMax), spanLabel);
		if (!m_monitor->engineRunning())
			t->setUnavailable(QStringLiteral("Engine stopped"), QStringLiteral("Rendering has not started."));
		else
			t->setReading(QLocale().toString(lagged + skipped + dropped),
				      QStringLiteral("In the last %1 min: %2 lagged, %3 skipped, %4 dropped")
					      .arg(minutes)
					      .arg(lagged)
					      .arg(skipped)
					      .arg(dropped),
				      lagged + skipped + dropped > 0 ? QStringLiteral("warn") : QString());
	}

	// Spindle Studio --------------------------------------------------------------------
	const int cpus = std::max(1, QThread::idealThreadCount());
	if (TrendTile *t = tile(QStringLiteral("appCpu"))) {
		const auto pts = series([](const HealthPoint &p) { return p.appCpu; });
		const double yMax = percentScale(maxOf(pts));
		t->graph()->setData({{pts, lilac, true}}, x0, x1, yMax, QStringLiteral("%1%").arg(yMax), spanLabel);
		if (!have || host.app.cpuPercent < 0)
			t->setUnavailable(warm ? QStringLiteral("Unavailable") : QStringLiteral("Measuring…"),
					  warm ? QStringLiteral("Windows did not report processor time for these processes.")
					       : QStringLiteral("The first reading needs two samples."));
		else
			t->setReading(pct(host.app.cpuPercent),
				      QStringLiteral("%1 process%2 · of all %3 logical processors")
					      .arg(host.app.processCount)
					      .arg(host.app.processCount == 1 ? QString() : QStringLiteral("es"))
					      .arg(cpus));
	}
	if (TrendTile *t = tile(QStringLiteral("appMemory"))) {
		const auto pts = series([](const HealthPoint &p) {
			return p.appPrivateBytes ? double(p.appPrivateBytes) : -1.0;
		});
		const double yMax = niceCeil(std::max(64.0 * 1048576.0, maxOf(pts) * 1.15) / 1048576.0) * 1048576.0;
		t->graph()->setData({{pts, lilac, true}}, x0, x1, yMax, formatBytes(quint64(yMax)), spanLabel);
		if (!have || host.app.privateBytes == 0)
			t->setUnavailable(warm ? QStringLiteral("Unavailable") : QStringLiteral("Measuring…"),
					  QStringLiteral("Windows did not report memory for these processes."));
		else
			t->setReading(formatBytes(host.app.privateBytes),
				      QStringLiteral("Private bytes · working set %1").arg(formatBytes(host.app.workingSetBytes)));
	}
	if (TrendTile *t = tile(QStringLiteral("appGpu"))) {
		const auto pts = series([](const HealthPoint &p) { return p.appGpu3D; });
		const double yMax = percentScale(maxOf(pts));
		t->graph()->setData({{pts, lilac, true}}, x0, x1, yMax, QStringLiteral("%1%").arg(yMax), spanLabel);
		if (!have || !host.gpu.available)
			t->setUnavailable(have && host.gpu.status.startsWith(QLatin1String("Starting"))
						  ? QStringLiteral("Measuring…")
						  : QStringLiteral("Unavailable"),
					  have ? host.gpu.status : QStringLiteral("Waiting for the first sample."));
		else
			t->setReading(pct(host.gpu.app3D),
				      host.gpu.videoEncode >= 0
					      ? QStringLiteral("Video encode engine: %1").arg(pct(std::max(0.0, host.gpu.appVideoEncode)))
					      : QStringLiteral("The driver reports no separate video-encode engine"));
	}
	{
		// Updated in place, matched by PID, so the current row and a screen
		// reader's position survive each sample (UIB-5).
		m_processes->setUpdatesEnabled(false);
		QHash<qulonglong, QTreeWidgetItem *> byPid;
		for (int i = 0; i < m_processes->topLevelItemCount(); ++i) {
			QTreeWidgetItem *it = m_processes->topLevelItem(i);
			byPid.insert(it->data(0, Qt::UserRole).toULongLong(), it);
		}
		QSet<qulonglong> seen;
		if (have) {
			for (const procstats::ProcessInfo &p : host.app.processes) {
				const qulonglong pid = qulonglong(p.pid);
				seen.insert(pid);
				QTreeWidgetItem *item = byPid.value(pid);
				if (!item) {
					item = new QTreeWidgetItem(m_processes);
					item->setData(0, Qt::UserRole, pid);
				}
				item->setText(0, p.name);
				item->setText(1, processRole(p.name));
				item->setText(2, QString::number(p.pid));
				item->setText(3, p.cpuPercent >= 0 ? pct(p.cpuPercent) : QStringLiteral("Unavailable"));
				item->setText(4, p.privateBytes ? formatBytes(p.privateBytes) : QStringLiteral("Unavailable"));
				item->setText(5, p.workingSetBytes ? formatBytes(p.workingSetBytes) : QStringLiteral("Unavailable"));
				item->setText(6, p.gpu3DPercent >= 0 ? pct(p.gpu3DPercent) : QStringLiteral("Unavailable"));
				for (int c = 2; c <= 6; ++c)
					item->setTextAlignment(c, Qt::AlignRight | Qt::AlignVCenter);
			}
		}
		for (auto it = byPid.cbegin(); it != byPid.cend(); ++it)
			if (!seen.contains(it.key()))
				delete it.value();
		fitRows(m_processes, 2, 8);
		m_processes->setUpdatesEnabled(true);
	}

	// This PC ---------------------------------------------------------------------------
	if (TrendTile *t = tile(QStringLiteral("pcCpu"))) {
		const auto pts = series([](const HealthPoint &p) { return p.pcCpu; });
		t->graph()->setData({{pts, peach, true}}, x0, x1, 100.0, QStringLiteral("100%"), spanLabel);
		if (!have || host.cpuPercent < 0)
			t->setUnavailable(warm ? QStringLiteral("Unavailable") : QStringLiteral("Measuring…"),
					  warm ? QStringLiteral("Windows did not report processor times.")
					       : QStringLiteral("The first reading needs two samples."));
		else
			t->setReading(pct(host.cpuPercent), QStringLiteral("Busy time across %1 logical processors").arg(cpus),
				      host.cpuPercent >= 90.0 ? QStringLiteral("warn") : QString());
	}
	if (TrendTile *t = tile(QStringLiteral("pcMemory"))) {
		const auto pts = series([](const HealthPoint &p) {
			return p.memKnown && p.memTotalBytes ? 100.0 * double(p.memUsedBytes) / double(p.memTotalBytes) : -1.0;
		});
		t->graph()->setData({{pts, peach, true}}, x0, x1, 100.0, QStringLiteral("100%"), spanLabel);
		if (!have || !host.memKnown)
			t->setUnavailable(QStringLiteral("Unavailable"), QStringLiteral("Windows did not report memory use."));
		else {
			const double used = 100.0 * double(host.memUsedBytes) / double(host.memTotalBytes);
			t->setReading(pct(used),
				      QStringLiteral("%1 of %2 in use")
					      .arg(formatBytes(host.memUsedBytes), formatBytes(host.memTotalBytes)),
				      used >= 90.0 ? QStringLiteral("warn") : QString());
		}
	}
	if (TrendTile *t = tile(QStringLiteral("gpu3D"))) {
		const auto pts = series([](const HealthPoint &p) { return p.gpu3D; });
		t->graph()->setData({{pts, peach, true}}, x0, x1, 100.0, QStringLiteral("100%"), spanLabel);
		if (!have || !host.gpu.available)
			t->setUnavailable(have && host.gpu.status.startsWith(QLatin1String("Starting"))
						  ? QStringLiteral("Measuring…")
						  : QStringLiteral("Unavailable"),
					  have ? host.gpu.status : QStringLiteral("Waiting for the first sample."));
		else
			t->setReading(pct(host.gpu.busiest3D), QStringLiteral("Busiest 3D engine of any graphics adapter"),
				      host.gpu.busiest3D >= 95.0 ? QStringLiteral("warn") : QString());
	}
	if (TrendTile *t = tile(QStringLiteral("encode"))) {
		const auto pts = series([](const HealthPoint &p) { return p.videoEncode; });
		t->graph()->setData({{pts, peach, true}}, x0, x1, 100.0, QStringLiteral("100%"), spanLabel);
		if (!have || !host.gpu.available)
			t->setUnavailable(have && host.gpu.status.startsWith(QLatin1String("Starting"))
						  ? QStringLiteral("Measuring…")
						  : QStringLiteral("Unavailable"),
					  have ? host.gpu.status : QStringLiteral("Waiting for the first sample."));
		else if (host.gpu.videoEncode < 0)
			t->setUnavailable(QStringLiteral("Unavailable"),
					  QStringLiteral("This graphics driver reports no separate video-encode engine."));
		else
			t->setReading(pct(host.gpu.videoEncode),
				      QStringLiteral("Spindle Studio: %1").arg(pct(std::max(0.0, host.gpu.appVideoEncode))));
	}
	if (TrendTile *t = tile(QStringLiteral("network"))) {
		// In kbit/s, the unit stream bitrates use.
		const auto down = series([](const HealthPoint &p) { return p.netDownBps < 0 ? -1.0 : p.netDownBps * 0.008; });
		const auto up = series([](const HealthPoint &p) { return p.netUpBps < 0 ? -1.0 : p.netUpBps * 0.008; });
		const double yMax = niceCeil(std::max({1000.0, maxOf(down) * 1.1, maxOf(up) * 1.1}));
		t->graph()->setData({{down, peach, true}, {up, lilac, false}}, x0, x1, yMax, bits(yMax), spanLabel);
		if (!have)
			t->setUnavailable(QStringLiteral("Measuring…"), QStringLiteral("Waiting for the first sample."));
		else if (host.netAdapters == 0)
			t->setUnavailable(QStringLiteral("Unavailable"), QStringLiteral("No connected physical network adapter."));
		else if (host.netDownBps < 0)
			t->setUnavailable(QStringLiteral("Measuring…"), QStringLiteral("The first reading needs two samples."));
		else
			t->setReading(QStringLiteral("↓ %1").arg(bits(host.netDownBps * 0.008)),
				      QStringLiteral("↑ %1 sent · %2 adapter%3, every app")
					      .arg(bits(host.netUpBps * 0.008))
					      .arg(host.netAdapters)
					      .arg(host.netAdapters == 1 ? QString() : QStringLiteral("s")));
	}
	if (TrendTile *t = tile(QStringLiteral("disk"))) {
		const auto pts = series([](const HealthPoint &p) { return p.diskBytesPerSec; });
		const double yMax = niceCeil(std::max(1048576.0, maxOf(pts) * 1.1));
		t->graph()->setData({{pts, peach, true}}, x0, x1, yMax, rate(yMax), spanLabel);
		const QString freeText = es.diskKnown ? QStringLiteral("%1 free on the recording drive")
								.arg(formatBytes(es.diskFreeBytes))
						      : QStringLiteral("Free space on the recording drive is unknown");
		const QString freeTone = es.diskKnown && es.diskFreeBytes < 10ull * 1024 * 1024 * 1024
						 ? QStringLiteral("warn")
						 : QString();
		if (have && host.diskBytesPerSec >= 0)
			t->setReading(rate(host.diskBytesPerSec), freeText, freeTone);
		else if (es.diskKnown)
			t->setReading(QStringLiteral("%1 free").arg(formatBytes(es.diskFreeBytes)),
				      have ? QStringLiteral("Disk activity is unavailable (Windows PhysicalDisk counter).")
					   : QStringLiteral("Disk activity follows with the first sample."),
				      freeTone);
		else
			t->setUnavailable(QStringLiteral("Unavailable"),
					  QStringLiteral("Windows reported neither disk activity nor free space."));
	}

	const double cost = m_monitor->samplerCpuMsPerSample();
	m_sampler->setText(
		QStringLiteral("Sampling: every %1 s on one background thread that sleeps in between%2%3. GPU: %4")
			.arg(m_monitor->hostIntervalMs() / 1000)
			.arg(cost >= 0 ? QStringLiteral(", about %1 ms of processor time per sample").arg(cost, 0, 'f', 1)
				       : QString())
			.arg(have ? QStringLiteral(" (the last one took %1 ms%2)")
					    .arg(host.sampleWallMs, 0, 'f', 1)
					    .arg(host.gpuWallMs >= 0 ? QStringLiteral(", %1 ms of it reading the GPU counters")
									   .arg(host.gpuWallMs, 0, 'f', 1)
								 : QString())
				  : QString())
			.arg(have ? host.gpu.status : QStringLiteral("waiting for the first sample.")));
}

void InsightsPage::refreshSessions()
{
	const QVector<SessionRecord> list = m_monitor->sessions();
	{
		const QSignalBlocker block(m_keep);
		m_keep->setChecked(m_monitor->keepHistory());
	}
	m_clear->setEnabled(m_monitor->savedSessionCount() > 0);
	m_sessions->setUpdatesEnabled(false);
	m_sessions->clear();
	const QDate today = QDate::currentDate();
	for (const SessionRecord &r : list) {
		auto *item = new QTreeWidgetItem(m_sessions);
		const QDateTime local = r.start.toLocalTime();
		item->setText(0, local.date() == today ? QLocale().toString(local.time(), QLocale::ShortFormat)
						       : QLocale().toString(local, QLocale::ShortFormat));
		item->setText(1, kindLabel(r.kind) + (r.service.isEmpty() || r.kind != QLatin1String("stream")
							      ? QString()
							      : QStringLiteral(" · ") + r.service));
		item->setText(2, formatDuration(r.durationMs));
		item->setText(3, r.avgKbps >= 0 ? kbps(r.avgKbps) : QStringLiteral("—"));
		const double dropPct = r.totalFrames ? 100.0 * r.droppedFrames / r.totalFrames : 0.0;
		item->setText(4, QStringLiteral("%1 (%2%)").arg(r.droppedFrames).arg(dropPct, 0, 'f', 1));
		item->setText(5, QStringLiteral("%1 / %2").arg(r.laggedFrames).arg(r.skippedFrames));
		item->setText(6, r.avgAppCpu >= 0 ? QStringLiteral("%1 / %2").arg(pct(r.avgAppCpu), pct(r.peakAppCpu))
						  : QStringLiteral("—"));
		item->setText(7, r.active() ? QStringLiteral("Running") : r.failed ? QStringLiteral("Ended with an error")
										   : QStringLiteral("Ended"));
		item->setForeground(7, r.active() ? theme::ok : r.failed ? theme::rec : theme::text1);
		if (!r.encoder.isEmpty())
			item->setToolTip(1, QStringLiteral("Encoder: %1").arg(r.encoder));
	}
	fitRows(m_sessions, 1, 10);
	m_sessions->setUpdatesEnabled(true);
	m_sessions->setVisible(!list.isEmpty());

	QString hint;
	if (!m_monitor->historyProblem().isEmpty())
		hint = m_monitor->historyProblem() + QLatin1Char(' ');
	if (list.isEmpty())
		hint += QStringLiteral("No streams or recordings yet. Each one is listed here with its length, bitrate, "
				       "dropped frames and processor use.");
	else if (m_monitor->keepHistory())
		hint += QStringLiteral("Kept on this PC: %1 saved session%2, up to %3.")
				.arg(m_monitor->savedSessionCount())
				.arg(m_monitor->savedSessionCount() == 1 ? QString() : QStringLiteral("s"))
				.arg(HealthMonitor::kSessionsKept);
	else
		hint += QStringLiteral("These stay until Spindle Studio closes.");
	m_sessionsHint->setText(hint.trimmed());
}

void InsightsPage::exportReadings()
{
	if (m_monitor->history().isEmpty()) {
		setNote(QStringLiteral("There are no readings to export yet."));
		return;
	}
	const QString suggested =
		QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation))
			.filePath(QStringLiteral("spindle-readings-%1.csv")
					  .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmm"))));
	const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export readings"), suggested,
							  QStringLiteral("CSV files (*.csv)"));
	if (path.isEmpty())
		return;
	QString error;
	if (m_monitor->exportReadings(path, &error))
		setNote(QStringLiteral("Saved %1 readings to %2.")
				.arg(m_monitor->history().size())
				.arg(QFileInfo(path).fileName()),
			QStringLiteral("ok"));
	else
		setNote(QStringLiteral("The readings were not saved: %1").arg(error), QStringLiteral("error"));
}

void InsightsPage::exportSessions()
{
	const QVector<SessionRecord> list = m_monitor->sessions();
	if (list.isEmpty()) {
		setNote(QStringLiteral("There are no sessions to export yet."));
		return;
	}
	const QString suggested =
		QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation))
			.filePath(QStringLiteral("spindle-sessions-%1.csv")
					  .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmm"))));
	const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export sessions"), suggested,
							  QStringLiteral("CSV files (*.csv)"));
	if (path.isEmpty())
		return;
	QString error;
	if (m_monitor->exportSessions(path, &error))
		setNote(QStringLiteral("Saved %1 session%2 to %3.")
				.arg(list.size())
				.arg(list.size() == 1 ? QString() : QStringLiteral("s"))
				.arg(QFileInfo(path).fileName()),
			QStringLiteral("ok"));
	else
		setNote(QStringLiteral("The sessions were not saved: %1").arg(error), QStringLiteral("error"));
}

} // namespace spindle::ui

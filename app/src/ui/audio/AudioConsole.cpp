// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/audio/AudioConsole.hpp"

#include "app/Studio.hpp"
#include "ui/FilterChain.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QDateTime>
#include <QEvent>
#include <QFontMetricsF>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSlider>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace spindle::ui {

using namespace engine;

namespace {

constexpr int kFaderMin = -600; // tenths of a dB; the minimum means silence
constexpr int kFaderMax = 60;
constexpr int kScaleWidth = 22;
const float kTicks[] = {0.0f, -6.0f, -12.0f, -20.0f, -30.0f, -40.0f, -60.0f};

float clampDb(float db)
{
	if (!std::isfinite(db))
		return VerticalMeter::kMinDb;
	return std::clamp(db, VerticalMeter::kMinDb, 0.0f);
}

QString dbText(float db, const char *unit)
{
	if (!std::isfinite(db) || db <= VerticalMeter::kMinDb)
		return QStringLiteral("−∞ %1").arg(QLatin1String(unit));
	return QStringLiteral("%1 %2").arg(double(db), 0, 'f', 1).arg(QLatin1String(unit)).replace(QLatin1Char('-'), QChar(0x2212));
}

} // namespace

// --- VerticalMeter -----------------------------------------------------------------

VerticalMeter::VerticalMeter(QWidget *parent) : QWidget(parent)
{
	setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
	setFixedWidth(46);
	setAttribute(Qt::WA_OpaquePaintEvent);
	setCursor(Qt::PointingHandCursor);
	setToolTip(QStringLiteral("Level after the fader, in dBFS (0 dBFS is digital full scale). The bright bar is the "
				  "average level, the dim bar the peak, the white line the held peak. The red block "
				  "stays lit after a clip (a peak at 0 dBFS) until you click the meter."));
}

void VerticalMeter::setLevels(const AudioLevels &levels)
{
	m_levels = levels;
	const qint64 now = QDateTime::currentMSecsSinceEpoch();
	bool clipNow = false;
	for (int c = 0; c < 2; ++c) {
		const float p = levels.peakDb[c];
		if (std::isfinite(p) && p >= -0.5f)
			clipNow = true;
		if (p >= m_hold[c] || now - m_holdAt[c] > 1500) {
			m_hold[c] = p;
			m_holdAt[c] = now;
		}
	}
	if (clipNow) {
		m_clipAt = now;
		if (!m_clip) {
			m_clip = true;
			emit clipChanged(true);
		}
	} else if (m_clip && now - m_clipAt > 10000) {
		m_clip = false;
		emit clipChanged(false);
	}
	update();
}

void VerticalMeter::reset()
{
	m_hold[0] = m_hold[1] = -INFINITY;
	if (m_clip) {
		m_clip = false;
		emit clipChanged(false);
	}
	update();
}

float VerticalMeter::heldPeakDb() const
{
	return std::max(m_hold[0], m_hold[1]);
}

void VerticalMeter::mousePressEvent(QMouseEvent *event)
{
	reset();
	QWidget::mousePressEvent(event);
}

void VerticalMeter::paintEvent(QPaintEvent *)
{
	QPainter p(this);
	p.fillRect(rect(), theme::bg1);
	const int clipH = 6;
	QFont f = font();
	f.setPointSizeF(7.5);
	// Room below the bars for the lower half of the last label (-60), so it
	// is not cut off at any display scale.
	const double labelH = std::ceil(QFontMetricsF(f).height());
	const QRectF bars(kScaleWidth, clipH + 3, width() - kScaleWidth,
			  height() - clipH - 3 - 1 - std::ceil(labelH / 2.0));
	const int channels = std::max(1, std::min(2, m_levels.channels > 0 ? m_levels.channels : 2));
	const double gap = 2;
	const double barW = (bars.width() - gap * (channels - 1)) / channels;
	auto y = [&bars](float db) { return bars.bottom() - (double(clampDb(db)) - VerticalMeter::kMinDb) / -VerticalMeter::kMinDb * bars.height(); };
	const double yWarn = y(-20.0f);
	const double yHot = y(-9.0f);

	// Scale: ticks and labels in dBFS.
	p.setFont(f);
	for (float t : kTicks) {
		const double ty = y(t);
		p.setPen(theme::text2);
		const QString text = t == 0.0f ? QStringLiteral("0") : QString::number(int(t)).replace(QLatin1Char('-'), QChar(0x2212));
		p.drawText(QRectF(0, ty - labelH / 2.0, kScaleWidth - 4, labelH), Qt::AlignRight | Qt::AlignVCenter, text);
		p.setPen(QColor(255, 255, 255, 28));
		p.drawLine(QPointF(bars.left(), ty), QPointF(bars.right(), ty));
	}

	for (int c = 0; c < channels; ++c) {
		const double x = bars.left() + c * (barW + gap);
		p.fillRect(QRectF(x, bars.top(), barW, bars.height()), QColor(theme::bg3.red(), theme::bg3.green(), theme::bg3.blue(), 200));
		auto segments = [&](float db, int alpha) {
			const double top = y(db);
			QColor a = theme::lavender, b = theme::gold, d = theme::rec;
			a.setAlpha(alpha);
			b.setAlpha(alpha);
			d.setAlpha(alpha);
			const double bottom = bars.bottom();
			p.fillRect(QRectF(x, std::max(top, yWarn), barW, bottom - std::max(top, yWarn)), a);
			if (top < yWarn)
				p.fillRect(QRectF(x, std::max(top, yHot), barW, yWarn - std::max(top, yHot)), b);
			if (top < yHot)
				p.fillRect(QRectF(x, top, barW, yHot - top), d);
		};
		if (std::isfinite(m_levels.peakDb[c]) && m_levels.peakDb[c] > kMinDb)
			segments(m_levels.peakDb[c], 100);
		if (std::isfinite(m_levels.magnitudeDb[c]) && m_levels.magnitudeDb[c] > kMinDb)
			segments(m_levels.magnitudeDb[c], 255);
		if (std::isfinite(m_hold[c]) && m_hold[c] > kMinDb)
			p.fillRect(QRectF(x, y(m_hold[c]) - 1, barW, 2), theme::text0);
	}
	// Clip latch above the bars: outlined when clear, filled red when latched.
	const QRectF clip(bars.left(), 1, bars.width(), clipH);
	if (m_clip)
		p.fillRect(clip, theme::rec);
	else {
		p.setPen(theme::bg4);
		p.drawRect(clip.adjusted(0.5, 0.5, -0.5, -0.5));
	}
}

// --- ConsoleStrip ------------------------------------------------------------------

ConsoleStrip::ConsoleStrip(Studio *studio, const AudioChannelInfo &info, QWidget *parent)
	: QFrame(parent),
	  m_studio(studio),
	  m_info(info)
{
	setObjectName(QStringLiteral("Strip"));
	setFixedWidth(148);
	setFocusPolicy(Qt::ClickFocus);
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(10, 10, 10, 10);
	lay->setSpacing(6);

	auto *top = new QHBoxLayout;
	top->setSpacing(6);
	auto *typeIcon = new QLabel(this);
	typeIcon->setPixmap(icon(info.role == QLatin1String("mic")       ? QStringLiteral("type-mic")
				 : info.role == QLatin1String("desktop") ? QStringLiteral("speaker")
									 : iconForSourceType(info.typeId))
				    .pixmap(QSize(16, 16)));
	top->addWidget(typeIcon);
	m_name = elidedLabel(info.name, this);
	m_name->setObjectName(QStringLiteral("StripName"));
	top->addWidget(m_name, 1);
	lay->addLayout(top);
	auto *meta = new QHBoxLayout;
	meta->setSpacing(4);
	m_role = label(QString(), "Hint", this);
	m_state = label(QString(), "Hint", this);
	meta->addWidget(m_role);
	meta->addStretch(1);
	meta->addWidget(m_state);
	lay->addLayout(meta);

	auto *body = new QHBoxLayout;
	body->setSpacing(6);
	m_meter = new VerticalMeter(this);
	m_meter->setAccessibleName(QStringLiteral("Level meter for %1").arg(info.name));
	body->addWidget(m_meter);
	m_fader = new QSlider(Qt::Vertical, this);
	m_fader->setRange(kFaderMin, kFaderMax);
	m_fader->setSingleStep(5);
	m_fader->setPageStep(30);
	m_fader->setAccessibleName(QStringLiteral("Gain of %1").arg(info.name));
	m_fader->setToolTip(QStringLiteral("Gain in dB applied to the source (0 dB = unchanged, up to +6 dB). Arrow keys "
					   "move 0.5 dB, Page Up/Down 3 dB."));
	body->addWidget(m_fader);
	lay->addLayout(body, 1);

	auto *readouts = new QGridLayout;
	readouts->setHorizontalSpacing(4);
	readouts->setVerticalSpacing(0);
	readouts->addWidget(label(QStringLiteral("Gain"), "Hint", this), 0, 0);
	m_gain = label(QString(), "Readout", this);
	m_gain->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	readouts->addWidget(m_gain, 0, 1);
	readouts->addWidget(label(QStringLiteral("Peak"), "Hint", this), 1, 0);
	m_peak = label(QStringLiteral("−∞ dBFS"), "Readout", this);
	m_peak->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	m_peak->setToolTip(QStringLiteral("Held peak after the fader, in dBFS"));
	readouts->addWidget(m_peak, 1, 1);
	readouts->setColumnStretch(1, 1);
	lay->addLayout(readouts);

	auto *buttons = new QHBoxLayout;
	buttons->setSpacing(2);
	m_mute = new QToolButton(this);
	m_mute->setCheckable(true);
	m_monitor = new QToolButton(this);
	m_monitor->setCheckable(true);
	m_monitor->setIcon(icon(QStringLiteral("headphones")));
	m_filters = new QToolButton(this);
	m_filters->setIcon(icon(QStringLiteral("filter")));
	m_filters->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
	for (QToolButton *b : {m_mute, m_monitor, m_filters}) {
		b->setIconSize(QSize(16, 16));
		b->setFocusPolicy(Qt::StrongFocus);
		b->setMinimumSize(30, 30);
	}
	buttons->addWidget(m_mute);
	buttons->addWidget(m_monitor);
	buttons->addWidget(m_filters, 1);
	lay->addLayout(buttons);

	auto *routes = new QGridLayout;
	routes->setSpacing(3);
	for (int t = 0; t < 6; ++t) {
		auto *b = new QPushButton(QString::number(t + 1), this);
		b->setProperty("toggle", true);
		b->setCheckable(true);
		b->setFocusPolicy(Qt::StrongFocus);
		m_routes.append(b);
		routes->addWidget(b, t / 3, t % 3);
		connect(b, &QPushButton::toggled, this, [this, t](bool on) {
			if (m_updating)
				return;
			for (const AudioChannelInfo &cur : m_studio->engine()->audioChannels()) {
				if (cur.sourceUuid != m_info.sourceUuid)
					continue;
				const uint32_t mixers = on ? (cur.mixers | (1u << t)) : (cur.mixers & ~(1u << t));
				m_studio->engine()->setMixers(m_info.sourceUuid, mixers);
			}
		});
	}
	lay->addLayout(routes);

	connect(m_fader, &QSlider::valueChanged, this, [this](int v) {
		const float db = v <= kFaderMin ? -INFINITY : float(v) / 10.0f;
		setGainLabel(db);
		if (!m_updating)
			m_studio->engine()->setVolumeDb(m_info.sourceUuid, v <= kFaderMin ? -200.0f : db);
	});
	connect(m_mute, &QToolButton::toggled, this, [this](bool on) {
		if (!m_updating)
			m_studio->engine()->setMuted(m_info.sourceUuid, on);
	});
	connect(m_filters, &QToolButton::clicked, this, [this]() { emit selected(m_info.sourceUuid); });
	connect(m_studio->engine(), &BroadcastEngine::filtersChanged, this, [this](const QString &uuid) {
		if (uuid == m_info.sourceUuid)
			updateFilterButton();
	});
	connect(m_monitor, &QToolButton::toggled, this, [this](bool on) {
		if (m_updating)
			return;
		QString reason;
		if (!m_studio->engine()->setMonitoring(m_info.sourceUuid, on, &reason)) {
			m_updating = true;
			m_monitor->setChecked(false);
			m_updating = false;
			if (!reason.isEmpty())
				emit m_studio->notify(QStringLiteral("warn"), reason);
		}
	});
	connect(m_meter, &VerticalMeter::clipChanged, this, [this](bool on) { setTone(m_peak, on ? QStringLiteral("error") : QString()); });
	for (QWidget *w : std::initializer_list<QWidget *>{m_fader, m_mute, m_monitor, m_meter})
		w->installEventFilter(this);
	for (QPushButton *b : m_routes)
		b->installEventFilter(this);
	updateState(info);
}

void ConsoleStrip::mousePressEvent(QMouseEvent *event)
{
	emit selected(m_info.sourceUuid);
	QFrame::mousePressEvent(event);
}

bool ConsoleStrip::eventFilter(QObject *obj, QEvent *event)
{
	// Using a strip's own controls selects it too.
	if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::FocusIn)
		emit selected(m_info.sourceUuid);
	return QFrame::eventFilter(obj, event);
}

void ConsoleStrip::setSelected(bool selected)
{
	setProperty("selected", selected);
	repolish(this);
}

void ConsoleStrip::setTrackNames(const QStringList &names)
{
	m_trackNames = names;
	for (int t = 0; t < m_routes.size(); ++t) {
		const QString n = names.value(t);
		m_routes[t]->setToolTip(QStringLiteral("Track %1 · %2").arg(t + 1).arg(n));
		m_routes[t]->setAccessibleName(QStringLiteral("%1 on track %2, %3").arg(m_info.name, QString::number(t + 1), n));
	}
}

void ConsoleStrip::updateFilterButton()
{
	int total = 0, active = 0, unavailable = 0;
	for (const FilterInfo &f : m_studio->engine()->filters(m_info.sourceUuid)) {
		++total;
		active += f.enabled ? 1 : 0;
		unavailable += f.typeName.isEmpty() ? 1 : 0;
	}
	m_filters->setText(total ? QString::number(active) : QString());
	QString tip = total ? QStringLiteral("%1 of %2 filter(s) active. Select to edit the chain.").arg(active).arg(total)
			    : QStringLiteral("No filters. Select to add noise suppression, gate, EQ, compressor, limiter or "
					     "gain.");
	if (unavailable)
		tip += QStringLiteral(" %1 imported filter(s) are unavailable in this build and kept unchanged.").arg(unavailable);
	m_filters->setToolTip(tip);
	m_filters->setAccessibleName(QStringLiteral("Filters of %1, %2 active").arg(m_info.name, QString::number(active)));
	if (unavailable)
		m_filters->setIcon(icon(QStringLiteral("warning"), theme::warn));
	else
		m_filters->setIcon(icon(QStringLiteral("filter")));
}

void ConsoleStrip::setGainLabel(float db)
{
	m_gain->setText(dbText(db, "dB"));
}

void ConsoleStrip::updateState(const AudioChannelInfo &info)
{
	m_info = info;
	m_updating = true;
	setElidedText(m_name, info.name);
	m_name->setToolTip(info.name);
	m_role->setText(info.global ? (info.role == QLatin1String("mic") ? QStringLiteral("Mic device")
									 : QStringLiteral("Desktop device"))
				    : QStringLiteral("Scene"));
	QString state;
	QString tone;
	if (info.muted) {
		state = QStringLiteral("Muted");
		tone = QStringLiteral("error");
	} else if (info.monitoring) {
		state = QStringLiteral("Monitor");
		tone = QStringLiteral("accent");
	}
	m_state->setText(state);
	setTone(m_state, tone);
	m_mute->setChecked(info.muted);
	m_mute->setIcon(icon(info.muted ? QStringLiteral("muted") : QStringLiteral("speaker"),
			     info.muted ? theme::rec : theme::text1));
	m_mute->setToolTip(info.muted ? QStringLiteral("Muted. Click to unmute.") : QStringLiteral("Mute"));
	m_mute->setAccessibleName(QStringLiteral("Mute %1").arg(info.name));
	m_monitor->setChecked(info.monitoring);
	m_monitor->setToolTip(info.monitoring ? QStringLiteral("Monitoring on: you hear this source on the monitoring device")
					      : QStringLiteral("Monitor this source on the monitoring device"));
	m_monitor->setAccessibleName(QStringLiteral("Monitor %1").arg(info.name));
	const float db = info.volumeDb;
	const int fader = std::isfinite(db) ? std::clamp(int(std::lround(db * 10.0f)), kFaderMin, kFaderMax) : kFaderMin;
	m_fader->setValue(fader);
	setGainLabel(std::isfinite(db) && fader > kFaderMin ? db : -INFINITY);
	for (int t = 0; t < m_routes.size(); ++t)
		m_routes[t]->setChecked(info.mixers & (1u << t));
	m_updating = false;
	updateFilterButton();
	setTrackNames(m_trackNames);
}

void ConsoleStrip::poll()
{
	m_levels = m_studio->engine()->audioLevels(m_info.sourceUuid);
	m_meter->setLevels(m_levels);
	if (++m_pollCount % 4 == 0)
		m_peak->setText(dbText(m_meter->heldPeakDb(), "dBFS"));
}

float ConsoleStrip::heldPeakDb() const
{
	return m_meter->heldPeakDb();
}

bool ConsoleStrip::clipLatched() const
{
	return m_meter->clipLatched();
}

} // namespace spindle::ui

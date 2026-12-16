// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/MixerPanel.hpp"

#include "app/Studio.hpp"
#include "ui/FilterChain.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QSlider>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace spindle::ui {

using namespace engine;

namespace {
constexpr float kMinDb = -60.0f;
constexpr int kSliderMin = -600; // tenths of a dB; the minimum means silence
constexpr int kSliderMax = 60;

float clampDb(float db)
{
	if (!std::isfinite(db))
		return kMinDb;
	return std::clamp(db, kMinDb, 0.0f);
}
} // namespace

MeterWidget::MeterWidget(QWidget *parent) : QWidget(parent)
{
	setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	setFixedHeight(12);
	setAttribute(Qt::WA_OpaquePaintEvent);
}

void MeterWidget::setLevels(const AudioLevels &levels)
{
	m_levels = levels;
	const qint64 now = QDateTime::currentMSecsSinceEpoch();
	for (int c = 0; c < 2; ++c) {
		const float p = levels.peakDb[c];
		if (std::isfinite(p) && p >= -0.5f)
			m_clipUntil = now + 3000;
		if (p >= m_hold[c] || now - m_holdAt[c] > 1500) {
			m_hold[c] = p;
			m_holdAt[c] = now;
		}
	}
	update();
}

float MeterWidget::heldPeakDb() const
{
	return std::max(m_hold[0], m_hold[1]);
}

bool MeterWidget::clipping() const
{
	return QDateTime::currentMSecsSinceEpoch() < m_clipUntil;
}

void MeterWidget::mousePressEvent(QMouseEvent *event)
{
	m_clipUntil = 0;
	m_hold[0] = m_hold[1] = -INFINITY;
	update();
	QWidget::mousePressEvent(event);
}

void MeterWidget::paintEvent(QPaintEvent *)
{
	QPainter p(this);
	p.fillRect(rect(), theme::bg1);
	const int channels = std::max(1, std::min(2, m_levels.channels > 0 ? m_levels.channels : 2));
	const int gap = 2;
	const int barH = (height() - gap * (channels - 1)) / channels;
	const double w = width();
	auto x = [w](float db) { return (double(clampDb(db)) - kMinDb) / -kMinDb * w; };
	const double xWarn = x(-20.0f);
	const double xHot = x(-9.0f);

	for (int c = 0; c < channels; ++c) {
		const int y = c * (barH + gap);
		p.fillRect(QRectF(0, y, w, barH), theme::bg3);
		const double xm = x(m_levels.magnitudeDb[c]);
		const double xp = x(m_levels.peakDb[c]);
		// Peak region drawn dimmer behind the magnitude (RMS) region.
		auto segments = [&](double end, int alpha) {
			QColor a = theme::lavender, b = theme::gold, d = theme::rec;
			a.setAlpha(alpha);
			b.setAlpha(alpha);
			d.setAlpha(alpha);
			p.fillRect(QRectF(0, y, std::min(end, xWarn), barH), a);
			if (end > xWarn)
				p.fillRect(QRectF(xWarn, y, std::min(end, xHot) - xWarn, barH), b);
			if (end > xHot)
				p.fillRect(QRectF(xHot, y, end - xHot, barH), d);
		};
		segments(xp, 110);
		segments(xm, 255);
		if (std::isfinite(m_hold[c]) && m_hold[c] > kMinDb) {
			const double xh = x(m_hold[c]);
			p.fillRect(QRectF(std::max(0.0, xh - 2), y, 2, barH), theme::text0);
		}
	}
	// -20 and -9 dBFS ticks for orientation.
	p.setPen(QColor(0, 0, 0, 120));
	p.drawLine(QPointF(xWarn, 0), QPointF(xWarn, height()));
	p.drawLine(QPointF(xHot, 0), QPointF(xHot, height()));
	// Clip indicator at the right end.
	if (clipping())
		p.fillRect(QRectF(w - 5, 0, 5, height()), theme::rec);
}

ChannelStrip::ChannelStrip(Studio *studio, const AudioChannelInfo &info, QWidget *parent)
	: QFrame(parent),
	  m_studio(studio),
	  m_info(info)
{
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(6, 4, 6, 4);
	lay->setSpacing(4);

	auto *top = new QHBoxLayout;
	top->setSpacing(6);
	auto *typeIcon = new QLabel(this);
	typeIcon->setPixmap(icon(info.role == QLatin1String("mic")       ? QStringLiteral("type-mic")
				 : info.role == QLatin1String("desktop") ? QStringLiteral("speaker")
									 : iconForSourceType(info.typeId))
				    .pixmap(QSize(16, 16)));
	top->addWidget(typeIcon);
	m_name = label(info.name, nullptr, this);
	m_name->setTextFormat(Qt::PlainText);
	m_name->setMinimumWidth(60);
	top->addWidget(m_name, 1);
	m_db = label(QString(), "Value", this);
	m_db->setMinimumWidth(64);
	m_db->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	top->addWidget(m_db);

	m_monitor = new QToolButton(this);
	m_monitor->setCheckable(true);
	m_monitor->setIcon(icon(QStringLiteral("headphones")));
	m_monitor->setIconSize(QSize(16, 16));
	m_monitor->setFocusPolicy(Qt::StrongFocus);
	top->addWidget(m_monitor);

	m_filters = new QToolButton(this);
	m_filters->setIcon(icon(QStringLiteral("filter")));
	m_filters->setIconSize(QSize(16, 16));
	m_filters->setFocusPolicy(Qt::StrongFocus);
	m_filters->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
	top->addWidget(m_filters);

	m_mute = new QToolButton(this);
	m_mute->setCheckable(true);
	m_mute->setIconSize(QSize(16, 16));
	m_mute->setFocusPolicy(Qt::StrongFocus);
	top->addWidget(m_mute);
	lay->addLayout(top);

	auto *bottom = new QHBoxLayout;
	bottom->setSpacing(10);
	m_meter = new MeterWidget(this);
	m_meter->setAccessibleName(QStringLiteral("Level meter for %1").arg(info.name));
	m_meter->setToolTip(QStringLiteral("Peak and level in dBFS. The white mark holds the last peak; red at the "
					   "end means the signal reached 0 dBFS (clipping). Click to reset."));
	bottom->addWidget(m_meter, 3);
	m_peak = label(QStringLiteral("—"), "Hint", this);
	m_peak->setMinimumWidth(54);
	m_peak->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	m_peak->setToolTip(QStringLiteral("Held peak (dBFS)"));
	bottom->addWidget(m_peak);
	m_slider = new QSlider(Qt::Horizontal, this);
	m_slider->setRange(kSliderMin, kSliderMax);
	m_slider->setSingleStep(5);
	m_slider->setPageStep(30);
	m_slider->setAccessibleName(QStringLiteral("Volume of %1").arg(info.name));
	m_slider->setMinimumWidth(90);
	bottom->addWidget(m_slider, 2);
	lay->addLayout(bottom);

	connect(m_slider, &QSlider::valueChanged, this, [this](int v) {
		const float db = v <= kSliderMin ? -INFINITY : float(v) / 10.0f;
		setVolumeLabel(db);
		if (!m_updating)
			m_studio->engine()->setVolumeDb(m_info.sourceUuid, v <= kSliderMin ? -200.0f : db);
	});
	connect(m_mute, &QToolButton::toggled, this, [this](bool on) {
		if (!m_updating)
			m_studio->engine()->setMuted(m_info.sourceUuid, on);
	});
	connect(m_filters, &QToolButton::clicked, this, [this]() {
		FilterChainDialog dlg(m_studio, m_info.sourceUuid, m_info.name, true, window());
		dlg.exec();
	});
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
	updateState(info);
}

void ChannelStrip::updateFilterButton()
{
	int total = 0, active = 0;
	for (const FilterInfo &f : m_studio->engine()->filters(m_info.sourceUuid)) {
		++total;
		active += f.enabled ? 1 : 0;
	}
	m_filters->setText(total ? QString::number(active) : QString());
	m_filters->setToolTip(total ? QStringLiteral("%1 of %2 filter(s) active — edit the chain").arg(active).arg(total)
				    : QStringLiteral("Add filters (noise suppression, gate, EQ, compressor, limiter, gain)"));
	m_filters->setAccessibleName(QStringLiteral("Filters of %1, %2 active").arg(m_info.name, QString::number(active)));
}

void ChannelStrip::setVolumeLabel(float db)
{
	m_db->setText(std::isfinite(db) ? QStringLiteral("%1 dB").arg(double(db), 0, 'f', 1) : QStringLiteral("−∞ dB"));
}

void ChannelStrip::updateState(const AudioChannelInfo &info)
{
	m_info = info;
	m_updating = true;
	m_name->setText(info.name);
	m_name->setToolTip(info.global ? QStringLiteral("%1 · global device").arg(info.name) : info.name);
	m_mute->setChecked(info.muted);
	m_mute->setIcon(icon(info.muted ? QStringLiteral("muted") : QStringLiteral("speaker"),
			     info.muted ? theme::rec : theme::text1));
	m_mute->setToolTip(info.muted ? QStringLiteral("Muted — click to unmute") : QStringLiteral("Click to mute"));
	m_mute->setAccessibleName(QStringLiteral("Mute %1").arg(info.name));
	m_monitor->setChecked(info.monitoring);
	m_monitor->setToolTip(info.monitoring ? QStringLiteral("Monitoring on (you hear this source)")
					      : QStringLiteral("Monitor this source"));
	m_monitor->setAccessibleName(QStringLiteral("Monitor %1").arg(info.name));
	const float db = info.volumeDb;
	const int slider = std::isfinite(db) ? std::clamp(int(std::lround(db * 10.0f)), kSliderMin, kSliderMax)
					     : kSliderMin;
	m_slider->setValue(slider);
	setVolumeLabel(std::isfinite(db) && slider > kSliderMin ? db : -INFINITY);
	m_updating = false;
	updateFilterButton();
}

void ChannelStrip::poll()
{
	m_meter->setLevels(m_studio->engine()->audioLevels(m_info.sourceUuid));
	// The numeric readout changes at most a few times a second.
	if (++m_pollCount % 6 == 0) {
		const float hold = m_meter->heldPeakDb();
		m_peak->setText(std::isfinite(hold) && hold > kMinDb ? QStringLiteral("%1").arg(double(hold), 0, 'f', 1)
								     : QStringLiteral("—"));
		setTone(m_peak, m_meter->clipping() ? QStringLiteral("error") : QString());
	}
}

MixerPanel::MixerPanel(Studio *studio, QWidget *parent) : QFrame(parent), m_studio(studio)
{
	setObjectName(QStringLiteral("Panel"));
	auto *outer = new QVBoxLayout(this);
	outer->setContentsMargins(10, 10, 10, 8);
	outer->setSpacing(6);
	auto *header = new QHBoxLayout;
	header->setContentsMargins(4, 0, 0, 0);
	header->addWidget(label(QStringLiteral("Audio mixer"), "PanelTitle"));
	header->addStretch(1);
	header->addWidget(label(QStringLiteral("dBFS · −20 and −9 marks"), "Hint"));
	outer->addLayout(header);

	auto *scroll = new QScrollArea(this);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	auto *content = new QWidget(scroll);
	m_rows = new QVBoxLayout(content);
	m_rows->setContentsMargins(0, 0, 4, 0);
	m_rows->setSpacing(2);
	m_empty = label(QStringLiteral("No audio sources in this scene. Desktop audio and microphone capture are off "
				       "until you enable them on the Audio page."),
			"Muted", content);
	m_empty->setWordWrap(true);
	m_rows->addWidget(m_empty);
	m_rows->addStretch(1);
	scroll->setWidget(content);
	outer->addWidget(scroll, 1);

	m_poll.setInterval(33);
	m_poll.setTimerType(Qt::CoarseTimer);
	connect(&m_poll, &QTimer::timeout, this, [this]() {
		if (!isVisible())
			return;
		for (ChannelStrip *s : std::as_const(m_strips))
			s->poll();
	});
	m_poll.start();

	BroadcastEngine *engine = m_studio->engine();
	connect(engine, &BroadcastEngine::audioChannelsChanged, this, &MixerPanel::rebuild);
	connect(engine, &BroadcastEngine::currentSceneChanged, this, &MixerPanel::rebuild);
	connect(engine, &BroadcastEngine::audioStateChanged, this, &MixerPanel::refreshState);
	rebuild();
}

void MixerPanel::setLowImpact(bool on)
{
	m_poll.setInterval(on ? 100 : 33);
}

void MixerPanel::rebuild()
{
	const QVector<AudioChannelInfo> channels = m_studio->engine()->audioChannels();
	QSet<QString> wanted;
	for (const AudioChannelInfo &c : channels)
		wanted.insert(c.sourceUuid);
	for (auto it = m_strips.begin(); it != m_strips.end();) {
		if (!wanted.contains(it.key())) {
			it.value()->deleteLater();
			it = m_strips.erase(it);
		} else {
			++it;
		}
	}
	int index = 0;
	for (const AudioChannelInfo &c : channels) {
		ChannelStrip *strip = m_strips.value(c.sourceUuid);
		if (!strip) {
			strip = new ChannelStrip(m_studio, c, this);
			m_strips.insert(c.sourceUuid, strip);
		} else {
			strip->updateState(c);
			m_rows->removeWidget(strip);
		}
		m_rows->insertWidget(index++, strip);
	}
	m_empty->setVisible(channels.isEmpty());
}

void MixerPanel::refreshState(const QString &uuid)
{
	ChannelStrip *strip = m_strips.value(uuid);
	if (!strip)
		return;
	for (const AudioChannelInfo &c : m_studio->engine()->audioChannels())
		if (c.sourceUuid == uuid)
			strip->updateState(c);
}

} // namespace spindle::ui

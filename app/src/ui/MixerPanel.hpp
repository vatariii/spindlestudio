// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "engine/EngineTypes.hpp"

#include <QFrame>
#include <QHash>
#include <QTimer>
#include <QWidget>

class QLabel;
class QSlider;
class QToolButton;
class QVBoxLayout;

namespace spindle {
class Studio;
}

namespace spindle::ui {

// Stereo level meter fed with real volmeter data (dBFS). Draws magnitude
// bars with a held-peak marker (1.5 s) and a clip indicator that stays lit
// for 3 s after a peak at or above -0.5 dBFS (click the meter to clear it).
// No gradients or animation beyond the data.
class MeterWidget final : public QWidget {
	Q_OBJECT

public:
	explicit MeterWidget(QWidget *parent = nullptr);
	void setLevels(const engine::AudioLevels &levels);
	// Highest held peak of the channels, -inf when silent.
	float heldPeakDb() const;
	bool clipping() const;
	QSize sizeHint() const override { return QSize(220, 12); }
	QSize minimumSizeHint() const override { return QSize(80, 10); }

protected:
	void paintEvent(QPaintEvent *event) override;
	void mousePressEvent(QMouseEvent *event) override;

private:
	engine::AudioLevels m_levels;
	qint64 m_clipUntil = 0;
	float m_hold[2] = {-INFINITY, -INFINITY};
	qint64 m_holdAt[2] = {0, 0};
};

class ChannelStrip final : public QFrame {
	Q_OBJECT

public:
	ChannelStrip(Studio *studio, const engine::AudioChannelInfo &info, QWidget *parent = nullptr);
	QString uuid() const { return m_info.sourceUuid; }
	void updateState(const engine::AudioChannelInfo &info);
	void poll();

private:
	void setVolumeLabel(float db);
	void updateFilterButton();

	Studio *m_studio;
	engine::AudioChannelInfo m_info;
	QLabel *m_name;
	QLabel *m_db;
	QToolButton *m_mute;
	QToolButton *m_monitor;
	QToolButton *m_filters;
	QSlider *m_slider;
	MeterWidget *m_meter;
	QLabel *m_peak;
	int m_pollCount = 0;
	bool m_updating = false;
};

// Audio mixer for the global devices and the audio sources of the current
// scene. Meters are polled from the engine at a bounded rate.
class MixerPanel final : public QFrame {
	Q_OBJECT

public:
	explicit MixerPanel(Studio *studio, QWidget *parent = nullptr);
	void setLowImpact(bool on);

private:
	void rebuild();
	void refreshState(const QString &uuid);

	Studio *m_studio;
	QVBoxLayout *m_rows;
	QLabel *m_empty;
	QHash<QString, ChannelStrip *> m_strips;
	QTimer m_poll;
};

} // namespace spindle::ui

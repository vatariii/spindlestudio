// SPDX-License-Identifier: GPL-2.0-or-later
//
// The Audio page's mixing console: one vertical strip per real audio source
// (the global devices and the audio sources of the current scene), each with
// a calibrated stereo dBFS meter, a gain fader in dB, mute, monitoring,
// filters and track routing. Meters repaint only themselves, at a bounded
// rate, and only while the page is visible.
#pragma once

#include "engine/EngineTypes.hpp"

#include <QFrame>
#include <QVector>

#include <cmath>

class QLabel;
class QPushButton;
class QSlider;
class QToolButton;

namespace spindle {
class Studio;
}

namespace spindle::ui {

// Vertical stereo meter with a dBFS scale drawn beside it (0, −6, −12, −20,
// −30, −40, −60). Peak hold 1.5 s; clip latch until clicked (or 10 s) after a
// peak at or above −0.5 dBFS. The magnitude (RMS) bar is drawn over a dimmer
// peak bar.
class VerticalMeter final : public QWidget {
	Q_OBJECT

public:
	static constexpr float kMinDb = -60.0f;
	explicit VerticalMeter(QWidget *parent = nullptr);
	void setLevels(const engine::AudioLevels &levels);
	void reset();
	float heldPeakDb() const;
	bool clipLatched() const { return m_clip; }
	QSize sizeHint() const override { return QSize(46, 180); }
	QSize minimumSizeHint() const override { return QSize(40, 90); }

signals:
	void clipChanged(bool latched);

protected:
	void paintEvent(QPaintEvent *event) override;
	void mousePressEvent(QMouseEvent *event) override;

private:
	engine::AudioLevels m_levels;
	float m_hold[2] = {-INFINITY, -INFINITY};
	qint64 m_holdAt[2] = {0, 0};
	bool m_clip = false;
	qint64 m_clipAt = 0;
};

class ConsoleStrip final : public QFrame {
	Q_OBJECT

public:
	ConsoleStrip(Studio *studio, const engine::AudioChannelInfo &info, QWidget *parent = nullptr);
	QString uuid() const { return m_info.sourceUuid; }
	const engine::AudioChannelInfo &info() const { return m_info; }
	void updateState(const engine::AudioChannelInfo &info);
	void setSelected(bool selected);
	void setTrackNames(const QStringList &names);
	// Reads the levels from the engine and repaints the meter (and, a few
	// times a second, the readouts).
	void poll();
	const engine::AudioLevels &levels() const { return m_levels; }
	float heldPeakDb() const;
	bool clipLatched() const;

signals:
	void selected(const QString &uuid);

protected:
	void mousePressEvent(QMouseEvent *event) override;
	bool eventFilter(QObject *obj, QEvent *event) override;

private:
	void setGainLabel(float db);
	void updateFilterButton();

	Studio *m_studio;
	engine::AudioChannelInfo m_info;
	engine::AudioLevels m_levels;
	QStringList m_trackNames;
	QLabel *m_name;
	QLabel *m_role;
	QLabel *m_state;
	VerticalMeter *m_meter;
	QSlider *m_fader;
	QLabel *m_gain;
	QLabel *m_peak;
	QToolButton *m_mute;
	QToolButton *m_monitor;
	QToolButton *m_filters;
	QVector<QPushButton *> m_routes;
	int m_pollCount = 0;
	bool m_updating = false;
};

} // namespace spindle::ui

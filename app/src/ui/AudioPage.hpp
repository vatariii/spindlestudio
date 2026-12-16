// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QHash>
#include <QTimer>
#include <QVector>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QGridLayout;
class QHBoxLayout;
class QLabel;
class QPushButton;
class QScrollArea;
class QSlider;
class QSpinBox;
class QSplitter;
class QStackedWidget;

namespace spindle {
class Studio;
}

namespace spindle::ui {

class ConsoleStrip;
class FilterChainWidget;

// The Audio workspace, laid out as a mixing console:
//  - device bar: the global desktop and mic captures (off until the user
//    picks a device; picking one never enables anything else) and the
//    monitoring device with its feedback safeguard;
//  - console: one strip per real audio source (meter in dBFS after the
//    fader, gain fader in dB, mute, monitoring, filters, routes 1-6);
//  - channel inspector: the selected strip's levels (input peak before the
//    fader, peak and average after it), routing with what each track feeds,
//    and its ordered filter chain;
//  - track matrix: every source against tracks 1-6, with the live, VOD and
//    recording use of each track.
// There is no master meter: libobs exposes no measurement of the final mix.
class AudioPage final : public QWidget {
	Q_OBJECT

public:
	explicit AudioPage(Studio *studio, QWidget *parent = nullptr);
	void setLowImpact(bool on);
	QString selectedSource() const { return m_selected; }
	void selectSource(const QString &uuid);
	int stripCount() const { return m_strips.size(); }

protected:
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;

private:
	void refreshDevices();
	void rebuildConsole();
	void refreshTracks();
	void syncTrackStates();
	void refreshRisk();
	void refreshInspector();
	// Reads the selected source's state from the engine now (its change
	// signals arrive queued), then refreshes the inspector.
	void reloadSelected();
	void pollLevels();
	// Until the divider is dragged, gives the console the height a strip needs
	// (routes included) while the track matrix keeps its minimum. On a window
	// too short for both the strips scroll instead of being cut off.
	void balanceSplit();
	QStringList trackNames() const;
	QString trackName(int t) const;
	QString trackUse(int t) const;
	void renameTrack(int t);

	Studio *m_studio;
	QComboBox *m_desktop;
	QComboBox *m_mic;
	QComboBox *m_monitor;
	QLabel *m_desktopState;
	QLabel *m_micState;
	QLabel *m_risk;
	QSplitter *m_vsplit;
	QScrollArea *m_stripScroll;
	QWidget *m_trackCard;
	bool m_splitByUser = false;
	QWidget *m_stripHost;
	QHBoxLayout *m_stripLay;
	QLabel *m_consoleEmpty;
	QHash<QString, ConsoleStrip *> m_strips;
	QString m_selected;

	// Channel inspector.
	QStackedWidget *m_inspectorStack;
	QLabel *m_selName;
	QLabel *m_selMeta;
	QLabel *m_inputPeak;
	QLabel *m_outPeak;
	QLabel *m_outAvg;
	QLabel *m_gain;
	QLabel *m_clip;
	QVector<QCheckBox *> m_selRoutes;
	QSpinBox *m_syncOffset;
	QCheckBox *m_mono;
	QSlider *m_balance;
	QLabel *m_balanceValue;
	QPushButton *m_balanceCentre;
	QLabel *m_balanceHint;
	QLabel *m_preserved;
	FilterChainWidget *m_filterChain;

	// Track matrix.
	QWidget *m_trackHost;
	QGridLayout *m_trackGrid;
	QLabel *m_recordTracks;
	QHash<QString, QVector<QPushButton *>> m_trackBoxes;

	QTimer m_poll;
	int m_pollCount = 0;
	// The selected source's meter channel count when the inspector last checked its layout.
	int m_selChannels = -1;
	bool m_updating = false;
};

} // namespace spindle::ui

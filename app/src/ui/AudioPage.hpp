// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QHash>
#include <QScrollArea>
#include <QVector>

class QCheckBox;
class QComboBox;
class QGridLayout;
class QLabel;
class QWidget;

namespace spindle {
class Studio;
}

namespace spindle::ui {

class FilterChainWidget;

// Global audio devices (off by default), the monitoring device with its
// feedback safeguard, the six-track routing matrix (real mixer flags) with
// what each track feeds (stream, Twitch VOD, recording), and the filter
// chain of a chosen source.
class AudioPage final : public QScrollArea {
	Q_OBJECT

public:
	explicit AudioPage(Studio *studio, QWidget *parent = nullptr);

private:
	void refreshDevices();
	void refreshTracks();
	void syncTrackStates();
	void refreshRisk();
	void refreshFilterSources();
	QString trackName(int t) const;
	void renameTrack(int t);

	Studio *m_studio;
	QComboBox *m_desktop;
	QComboBox *m_mic;
	QComboBox *m_monitor;
	QLabel *m_risk;
	QWidget *m_trackHost;
	QGridLayout *m_trackGrid;
	QLabel *m_recordTracks;
	QHash<QString, QVector<QCheckBox *>> m_trackBoxes;
	QComboBox *m_filterSource;
	FilterChainWidget *m_filterChain;
	bool m_updating = false;
};

} // namespace spindle::ui

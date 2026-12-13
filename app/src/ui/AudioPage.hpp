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

// Global audio devices (off by default), the monitoring device with its
// feedback safeguard, and the per-source track assignment matrix (real
// mixer flags) next to the planned track layout.
class AudioPage final : public QScrollArea {
	Q_OBJECT

public:
	explicit AudioPage(Studio *studio, QWidget *parent = nullptr);

private:
	void refreshDevices();
	void refreshTracks();
	void syncTrackStates();
	void refreshRisk();

	Studio *m_studio;
	QComboBox *m_desktop;
	QComboBox *m_mic;
	QComboBox *m_monitor;
	QLabel *m_risk;
	QWidget *m_trackHost;
	QGridLayout *m_trackGrid;
	QLabel *m_recordTracks;
	QHash<QString, QVector<QCheckBox *>> m_trackBoxes;
	bool m_updating = false;
};

} // namespace spindle::ui

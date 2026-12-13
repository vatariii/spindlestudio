// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "engine/EngineTypes.hpp"

#include <QScrollArea>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

namespace spindle {
class Studio;
}

namespace spindle::ui {

class MainWindow;

// Video, output, audio engine, transition, workspace and about. Values are
// applied only when the user presses the section's apply button: codec,
// bitrate, colour format and colour range never change implicitly.
class SettingsPage final : public QScrollArea {
	Q_OBJECT

public:
	SettingsPage(Studio *studio, MainWindow *window, QWidget *parent = nullptr);

	// Used by QA to drive the same code paths as the buttons.
	bool applyVideoFromForm(QString *error);
	bool saveOutputFromForm(QString *error);
	void loadFromProfile();

	QComboBox *baseResolution() const { return m_base; }
	QComboBox *outputResolution() const { return m_output; }
	QComboBox *fps() const { return m_fps; }
	QLineEdit *recordingFolder() const { return m_folder; }
	QComboBox *recordingFormat() const { return m_format; }

private:
	void updateOutputLock();
	void editEncoderOptions();
	void updateEncoderSummary();
	void refreshAbout();
	void refreshStatus();
	// Saves through Studio without reloading the form (keeps unsaved edits
	// in the other sections).
	void commitProfile(const engine::ProfileConfig &profile);

	Studio *m_studio;
	MainWindow *m_window;

	QComboBox *m_base;
	QComboBox *m_output;
	QComboBox *m_fps;
	QComboBox *m_colorFormat;
	QComboBox *m_colorSpace;
	QComboBox *m_colorRange;
	QComboBox *m_scaleFilter;
	QPushButton *m_applyVideo;
	QLabel *m_videoState;

	QLineEdit *m_folder;
	QComboBox *m_format;
	QLineEdit *m_filename;
	QComboBox *m_encoder;
	QLabel *m_encoderSummary;
	QPushButton *m_encoderOptions;
	QPushButton *m_encoderReset;
	QComboBox *m_audioBitrate;
	QCheckBox *m_tracks[6];
	QPushButton *m_saveOutput;
	QLabel *m_outputState;
	QString m_encoderJson;

	QComboBox *m_sampleRate;
	QComboBox *m_channels;
	QComboBox *m_transition;
	QSpinBox *m_transitionMs;
	QCheckBox *m_lowImpact;
	QLabel *m_about;
	QLabel *m_profileChip;
	bool m_selfUpdate = false;
};

} // namespace spindle::ui

// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "engine/EngineTypes.hpp"

#include <QHash>
#include <QSet>
#include <QWidget>

class QCheckBox;
class QKeySequenceEdit;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QScrollArea;
class QSpinBox;
class QStackedWidget;
class QVBoxLayout;

namespace spindle {
class Studio;
}

namespace spindle::ui {

class MainWindow;

// Settings, split into sections with a navigation list. Values are applied
// only when the user presses the section's save/apply button: codec,
// bitrate, colour format, stream settings and colour range never change
// implicitly. Nothing here alters a running stream or recording: sections
// that would are locked while outputs are active.
class SettingsPage final : public QWidget {
	Q_OBJECT

public:
	SettingsPage(Studio *studio, MainWindow *window, QWidget *parent = nullptr);

	// Used by QA to drive the same code paths as the buttons.
	bool applyVideoFromForm(QString *error);
	bool saveOutputFromForm(QString *error);
	bool saveStreamFromForm(QString *error);
	// 2560×1440 60 fps canvas, NVENC AV1 CQP 18 Hybrid MP4 recording of
	// tracks 1–3, NVENC H.264 stream scaled to 1080p. Explicit action only.
	// askFirst=false is for QA only (the same code path without the modal).
	bool applyStudioPreset(QString *error, bool askFirst = true);
	// keepPending: sections with unsaved edits keep them (a profile write
	// from another page, UIC-7); otherwise every field is reloaded.
	void loadFromProfile(bool keepPending = false);
	void showSection(const QString &id);
	QStringList sectionIds() const { return m_sectionIds; }
	// The Twitch account panel (owned by the page once added).
	void setConnectionsWidget(QWidget *widget);

	QComboBox *baseResolution() const { return m_base; }
	QComboBox *outputResolution() const { return m_output; }
	QComboBox *fps() const { return m_fps; }
	QLineEdit *recordingFolder() const { return m_folder; }
	QComboBox *recordingFormat() const { return m_format; }
	QComboBox *streamService() const { return m_service; }
	QLineEdit *customServer() const { return m_customServer; }

protected:
	void resizeEvent(QResizeEvent *event) override;

private:
	// The explanation panel beside each section: when its changes take
	// effect, and its state (applied, unsaved, locked while live, restart
	// needed).
	// "When changes apply": a card beside the section when the page is wide
	// enough for both, otherwise a full-width card under the section title.
	struct Side {
		QWidget *column = nullptr;
		QLabel *state = nullptr;
		QWidget *card = nullptr;
		QVBoxLayout *columnLayout = nullptr;
		QVBoxLayout *contentLayout = nullptr;
		int bannerIndex = 0;
		QWidget *content = nullptr;
		QScrollArea *scroll = nullptr;
		bool beside = true;
	};
	void placeSides();
	void trackPending(const QString &id);
	void setPending(const QString &id, bool pending);
	void updateSide();
	void capFieldWidths();
	QWidget *addSection(const QString &id, const QString &title, const QString &subtitle, QVBoxLayout **body);
	void buildGeneral();
	void buildStream();
	void buildOutput();
	void buildAudio();
	void buildVideo();
	void buildTransitions();
	void buildHotkeys();
	void buildConnections();
	void buildAdvanced();
	void buildAbout();

	void updateOutputLock();
	void editEncoderOptions(QComboBox *combo, QString *json, const QString &title);
	void updateEncoderSummary();
	void updateStreamForm();
	void updateStreamKeyState();
	void refreshAbout();
	void refreshStatus();
	void commitProfile(const engine::ProfileConfig &profile);

	Studio *m_studio;
	MainWindow *m_window;
	QListWidget *m_nav;
	QStackedWidget *m_stack;
	QStringList m_sectionIds;
	QLabel *m_profileChip;

	// Video
	QComboBox *m_base;
	QComboBox *m_output;
	QComboBox *m_fps;
	QComboBox *m_colorFormat;
	QComboBox *m_colorSpace;
	QComboBox *m_colorRange;
	QComboBox *m_scaleFilter;
	QPushButton *m_applyVideo;
	QLabel *m_videoState;

	// Output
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
	QPushButton *m_presetButton;
	QLabel *m_presetState;
	QLabel *m_outputState;
	QString m_encoderJson;

	// Stream
	QComboBox *m_service;
	QComboBox *m_twitchServer;
	QLineEdit *m_customServer;
	QLabel *m_keyState;
	QPushButton *m_setKey;
	QPushButton *m_removeKey;
	QComboBox *m_streamEncoder;
	QLabel *m_streamEncoderSummary;
	QPushButton *m_streamEncoderOptions;
	QString m_streamEncoderJson;
	QSpinBox *m_videoBitrate;
	QSpinBox *m_keyframe;
	QComboBox *m_streamAudioBitrate;
	QComboBox *m_streamSize;
	QComboBox *m_liveTrack;
	QCheckBox *m_vodTrack;
	QComboBox *m_vodTrackIndex;
	QSpinBox *m_retries;
	QSpinBox *m_retryDelay;
	QCheckBox *m_serviceLimits;
	QPushButton *m_saveStream;
	QLabel *m_streamState;
	QWidget *m_twitchRows[2] = {nullptr, nullptr};
	QWidget *m_customRows[2] = {nullptr, nullptr};

	// Audio / transitions / workspace
	QComboBox *m_sampleRate;
	QComboBox *m_channels;
	QComboBox *m_bufferFloor;
	class TransitionsManager *m_transitions = nullptr;
	QCheckBox *m_lowImpact;
	QCheckBox *m_browserHw;
	// Global hotkeys.
	QCheckBox *m_hotkeysOn = nullptr;
	QHash<QString, QKeySequenceEdit *> m_hotkeyEdits;
	QHash<QString, QLabel *> m_hotkeyStates;
	void refreshHotkeys();
	void saveHotkeys();
	QVBoxLayout *m_connectionsLay = nullptr;
	QLabel *m_about;
	bool m_selfUpdate = false;
	bool m_loading = false;
	QHash<QString, Side> m_side;
	QHash<QString, QWidget *> m_sectionContent;
	QSet<QString> m_pending;
	// What the engine started with (audio format and browser acceleration
	// take effect only at start).
	uint32_t m_startSampleRate = 0;
	QString m_startChannels;
	int m_startBufferFloor = 0;
	bool m_startBrowserHw = false;
};

} // namespace spindle::ui

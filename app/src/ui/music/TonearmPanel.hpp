// SPDX-License-Identifier: GPL-2.0-or-later
//
// Native controls for Tonearm's Now Playing source (tonearm_now_playing,
// Tonearm 0.4.2). Every change goes to an isolated audition first: a private
// copy of the overlay drawn only in this panel, never in the program output.
// The live overlay changes only when the user clicks "Apply to overlay", and
// a new overlay is added to the scene only by "Add to scene".
//
// The audition always draws static artwork and shows Tonearm's invented
// sample tracks when nothing is playing, so it never starts an animated
// artwork lookup on its own and always has something to show. Those two
// settings are kept aside and written to the live overlay as the user set
// them.
//
// The copy exists only while the Music page is visible (setActive).
#pragma once

#include "engine/EngineTypes.hpp"

#include <QJsonObject>
#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <memory>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QVBoxLayout;

namespace spindle {
class Studio;
}
namespace spindle::engine {
class SourceAudition;
}
namespace spindle::music {
class NowPlayingService;
}

namespace spindle::ui {

class TonearmPanel final : public QWidget {
	Q_OBJECT

public:
	TonearmPanel(Studio *studio, music::NowPlayingService *nowPlaying, QWidget *parent = nullptr);
	~TonearmPanel() override;

	static const char *typeId();
	// Tonearm's own preset and layout lists (value, label), read from the
	// loaded plugin when the panel is made; Tonearm 0.4.2's when it is not
	// loaded or answers with nothing.
	const QVector<engine::PropertyChoice> &presets() const { return m_presetChoices; }
	const QVector<engine::PropertyChoice> &layouts() const { return m_layoutChoices; }
	QStringList presetIds() const;
	QStringList layoutIds() const;
	bool inventoryFromPlugin() const { return m_inventoryLive; }
	// Tonearm 0.4.2's default canvas size for a preset and layout (style.cpp);
	// invalid for one it did not have (Tonearm then sets the size itself).
	static QSize defaultSize(const QString &preset, const QString &layout);
	// The presets and layouts Tonearm 0.4.2 had.
	static QStringList knownPresetIds();
	static QStringList knownLayoutIds();

	// Creates the audition copy (true) or destroys it (false).
	void setActive(bool active);
	bool available() const;

	// For QA: also pins the audition to a player name that matches nothing,
	// so it always shows Tonearm's sample track 0, on any machine.
	void setDeterministicAudition(bool on);

	// The live overlay being edited (empty: a new overlay).
	QString targetUuid() const { return m_target; }
	engine::SourceAudition *audition() const { return m_audition.get(); }
	QWidget *auditionWidget() const;
	bool pending() const { return m_dirty; }

	// A user change: goes to the audition only (or is held aside, see above).
	void change(const QJsonObject &patch);
	// The settings the live overlay will get from "Apply".
	QJsonObject settingsToApply() const;
	bool applyToLive(QString *error);
	// Adds a new overlay with the audition's settings to the current scene;
	// returns its source UUID.
	QString addToScene(QString *error);
	void discard();

signals:
	void pendingChanged(bool pending);

public:
	// Side by side needs both columns' minimum width; narrower than that the
	// panel only needs the wider of the two (the controls go underneath).
	QSize minimumSizeHint() const override;

protected:
	void showEvent(QShowEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;

private:
	QWidget *buildControls(QWidget *parent);
	void fitColumns();
	void refreshTargets();
	void selectTarget(const QString &uuid);
	void recreateAudition();
	QJsonObject auditionSettings() const;
	QJsonObject auditionOverrides() const;
	QString value(const QString &key, const QString &fallback) const;
	bool flag(const QString &key, bool fallback) const;
	void syncControls();
	void updateVisibility();
	void updateStatus();
	void setDirty(bool dirty);
	void chooseArtworkMode(int index);
	void refreshFrequencySources();

	Studio *m_studio;
	music::NowPlayingService *m_nowPlaying;
	bool m_active = false;
	bool m_deterministic = false;
	bool m_dirty = false;
	bool m_syncing = false;
	QString m_target;
	QJsonObject m_live;  // settings of the live overlay when it was selected
	QJsonObject m_held;  // user values of keys the audition overrides
	std::unique_ptr<engine::SourceAudition> m_audition;
	QTimer m_resync;

	QComboBox *m_targetCombo = nullptr;
	QLabel *m_targetLabel = nullptr;
	QVBoxLayout *m_auditionHost = nullptr;
	QVBoxLayout *m_leftColumn = nullptr;
	QWidget *m_controls = nullptr;
	QLabel *m_auditionEmpty = nullptr;
	QLabel *m_statusChip = nullptr;
	QLabel *m_status = nullptr;
	QLabel *m_metadata = nullptr;
	QPushButton *m_apply = nullptr;
	QPushButton *m_add = nullptr;
	QPushButton *m_discard = nullptr;
	QPushButton *m_more = nullptr;
	QLabel *m_error = nullptr;

	QButtonGroup *m_presets = nullptr;
	QButtonGroup *m_layouts = nullptr;
	QVector<engine::PropertyChoice> m_presetChoices;
	QVector<engine::PropertyChoice> m_layoutChoices;
	bool m_inventoryLive = false;
	void loadInventory();
	QLabel *m_sizeNote = nullptr;
	QCheckBox *m_showArtwork = nullptr;
	QCheckBox *m_showAlbum = nullptr;
	QCheckBox *m_showProgress = nullptr;
	QCheckBox *m_showApp = nullptr;
	QComboBox *m_time = nullptr;
	QComboBox *m_paused = nullptr;
	QComboBox *m_idle = nullptr;
	QLineEdit *m_idleText = nullptr;
	QCheckBox *m_sample = nullptr;
	QLabel *m_sampleWarning = nullptr;
	QCheckBox *m_reducedMotion = nullptr;
	QComboBox *m_artworkMode = nullptr;
	QLabel *m_artworkNote = nullptr;
	QWidget *m_frequencyBox = nullptr;
	QComboBox *m_freqSource = nullptr;
	QWidget *m_arcadeBox = nullptr;
	QComboBox *m_arcadeTheme = nullptr;
	QComboBox *m_arcadeArt = nullptr;
	QComboBox *m_arcadeDetail = nullptr;
	QComboBox *m_arcadeCadence = nullptr;
	QCheckBox *m_arcadeDither = nullptr;
};

} // namespace spindle::ui

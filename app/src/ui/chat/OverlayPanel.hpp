// SPDX-License-Identifier: GPL-2.0-or-later
//
// "On-stream chat": the owner's Liquid Glass overlay, fed by Studio. Shows a
// private preview (never part of the program), sends marked test messages
// to that preview only, adds the overlay to a scene, edits its look, and
// offers to hide an imported copy of the same overlay that would read chat
// on its own (so viewers never see messages twice).
#pragma once

#include <QDialog>
#include <QFrame>
#include <QJsonObject>
#include <QPointer>
#include <QSize>

#include <memory>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QToolButton;
class QVBoxLayout;

namespace spindle::engine {
class SourceAudition;
}
namespace spindle::overlay {
class LiquidGlassOverlay;
}

namespace spindle::ui {

class OverlayPanel final : public QFrame {
	Q_OBJECT

public:
	OverlayPanel(overlay::LiquidGlassOverlay *overlay, QWidget *parent = nullptr);
	~OverlayPanel() override;

	// QA: true while the private preview copy exists.
	bool previewRunning() const { return bool(m_preview); }
	QWidget *previewWidget() const;

protected:
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;

private:
	void refresh();
	void startPreview();
	void fitPreviewHost();
	void stopPreview();
	void chooseFolder();
	void setUpFrom(const QString &folder);
	void addToScene(const QString &sceneUuid);
	void openLook();

	overlay::LiquidGlassOverlay *m_overlay;
	QLabel *m_chip;
	QLabel *m_subtitle;
	QWidget *m_setup;
	QLabel *m_setupText;
	QPushButton *m_setupSuggested;
	QPushButton *m_setupChoose;
	QWidget *m_ready;
	QFrame *m_previewHost;
	QVBoxLayout *m_previewLayout;
	QVBoxLayout *m_layout;
	QLabel *m_previewNote;
	bool m_previewFits = true; // false: no room for a useful preview (fitPreviewHost)
	QToolButton *m_test;
	QToolButton *m_add;
	QPushButton *m_look;
	QLabel *m_scenes;
	QFrame *m_legacy;
	QLabel *m_legacyText;
	QPushButton *m_legacyAction;
	QFrame *m_update;
	QLabel *m_updateText;
	QPushButton *m_updateAction;
	std::unique_ptr<engine::SourceAudition> m_preview;
	QSize m_previewSize;
	QString m_suggested;
};

// Look and behaviour of the overlay copy. Changes apply live to the preview
// and to the overlay in scenes; nothing is written to the owner's folder.
class OverlayLookDialog final : public QDialog {
	Q_OBJECT

public:
	OverlayLookDialog(overlay::LiquidGlassOverlay *overlay, QWidget *parent = nullptr);

private:
	void load();
	void apply(const QString &key, const QJsonValue &value);

	overlay::LiquidGlassOverlay *m_overlay;
	bool m_loading = false;
	QComboBox *m_variant;
	QComboBox *m_alignment;
	QComboBox *m_anchor;
	QComboBox *m_names;
	QComboBox *m_avatars;
	QCheckBox *m_roleTints;
	QCheckBox *m_timestamps;
	QSpinBox *m_maxVisible;
	QSpinBox *m_fadeAfter;
	QSpinBox *m_scale;
	QSpinBox *m_width;
	QSpinBox *m_height;
	QCheckBox *m_notices;
	QCheckBox *m_testOnStream;
	QLabel *m_source;
};

} // namespace spindle::ui

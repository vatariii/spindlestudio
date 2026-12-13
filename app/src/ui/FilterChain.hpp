// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QDialog>
#include <QWidget>

class QLabel;
class QListWidget;
class QPushButton;
class QToolButton;

namespace spindle {
class Studio;
}

namespace spindle::ui {

// The ordered filter chain of one source: add, remove, reorder, bypass
// (enable/disable) and edit each filter with its own property view. Audio
// filters are offered in the recommended voice order: noise suppression
// (RNNoise), gate / expander, EQ, compressor, limiter, gain.
class FilterChainWidget final : public QWidget {
	Q_OBJECT

public:
	FilterChainWidget(Studio *studio, bool audio, QWidget *parent = nullptr);
	void setSource(const QString &sourceUuid, const QString &displayName);
	QString source() const { return m_uuid; }

private:
	void refresh();
	QString selectedName() const;
	void addFilter(const QString &typeId, const QString &displayName, const QString &settingsJson = QString());
	void addVoiceChain();

	Studio *m_studio;
	bool m_audio;
	QString m_uuid;
	QString m_sourceName;
	QLabel *m_title;
	QLabel *m_hint;
	QListWidget *m_list;
	QToolButton *m_add;
	QPushButton *m_voice;
	QToolButton *m_remove;
	QToolButton *m_up;
	QToolButton *m_down;
	QToolButton *m_edit;
	bool m_updating = false;
};

class FilterChainDialog final : public QDialog {
	Q_OBJECT

public:
	FilterChainDialog(Studio *studio, const QString &sourceUuid, const QString &sourceName, bool audio,
			  QWidget *parent = nullptr);
};

} // namespace spindle::ui

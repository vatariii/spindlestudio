// SPDX-License-Identifier: GPL-2.0-or-later
//
// Settings → Transitions: the named transitions of the open scene collection
// (add, rename, remove, properties, relink stinger media, which one switches
// scenes, its duration), per-scene overrides, and bringing transitions over
// from the OBS collection the open one was imported from.
#pragma once

#include <QWidget>

class QComboBox;
class QLabel;
class QListWidget;
class QPushButton;
class QSpinBox;
class QToolButton;
class QVBoxLayout;
class QFormLayout;

namespace spindle {
class Studio;
}

namespace spindle::ui {

class TransitionsManager final : public QWidget {
	Q_OBJECT
public:
	explicit TransitionsManager(Studio *studio, QWidget *parent = nullptr);

	QString selectedName() const;

private:
	void reload();
	void reloadOverrides();
	QString overrideSignature() const;
	void updateDetail();
	void addTransition(const QString &typeId);
	void renameSelected();
	void removeSelected();
	void relinkSelected();
	void compareWithObs(const QString &file);

	Studio *m_studio;
	QListWidget *m_list;
	QPushButton *m_use;
	QPushButton *m_props;
	QPushButton *m_rename;
	QPushButton *m_remove;
	QToolButton *m_add;
	QLabel *m_detailType;
	QLabel *m_detailMedia;
	QLabel *m_detailState;
	QPushButton *m_relink;
	QWidget *m_mediaRow;
	QSpinBox *m_duration;
	QWidget *m_overridesBox;
	QFormLayout *m_overridesForm = nullptr;
	QLabel *m_obsHint;
	QPushButton *m_compareImport;
	QString m_overrideSignature; // scenes, transitions and overrides the rows were built from
	bool m_reloading = false;
};

} // namespace spindle::ui

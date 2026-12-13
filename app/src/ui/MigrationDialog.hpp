// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "migration/ObsImport.hpp"

#include <QDialog>

class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;

namespace spindle {
class Studio;
}

namespace spindle::ui {

// Review-first OBS Studio migration. Nothing is read until "Scan" is
// pressed, and nothing is copied until collections are selected and the
// import is confirmed.
class MigrationDialog final : public QDialog {
	Q_OBJECT

public:
	explicit MigrationDialog(Studio *studio, QWidget *parent = nullptr);

private:
	void scan();
	void saveReport();
	void importSelected();
	void refreshHistory();
	void rollbackSelected();

	Studio *m_studio;
	migration::DiscoveryReport m_report;
	QLineEdit *m_folder;
	QPlainTextEdit *m_reportView;
	QListWidget *m_collections;
	QListWidget *m_history;
	QPushButton *m_import;
	QPushButton *m_save;
	QPushButton *m_rollback;
	QLabel *m_status;
};

} // namespace spindle::ui

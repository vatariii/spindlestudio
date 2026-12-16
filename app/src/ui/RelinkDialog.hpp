// SPDX-License-Identifier: GPL-2.0-or-later
//
// Relink missing media: the user picks the folder the files are in now; files
// with the same names are looked for in it and its subfolders (off the UI
// thread, bounded), proposed in a review table and relinked only after the
// user applies them. Each relink goes through the owning source's own
// replace-file callback; the dialog reports what it did. The log gets counts
// only, never paths.
#pragma once

#include "engine/EngineTypes.hpp"

#include <QDialog>
#include <QPointer>
#include <QVector>

#include <atomic>
#include <memory>

class QLabel;
class QLineEdit;
class QPushButton;
class QThread;
class QTimer;
class QTreeWidget;
class QTreeWidgetItem;

namespace spindle {
class Studio;
}

namespace spindle::ui {

class RelinkDialog final : public QDialog {
	Q_OBJECT

public:
	explicit RelinkDialog(Studio *studio, QWidget *parent = nullptr);
	~RelinkDialog() override;

	// Searches a folder (the "Choose folder…" button asks for one first).
	void searchFolder(const QString &folder);
	bool searching() const { return m_thread != nullptr; }
	// Rows with a new location, and those of them that will be relinked.
	int proposedCount() const;
	int checkedCount() const;
	QString statusText() const;
	QTreeWidget *table() const { return m_table; }
	// Relinks the checked rows.
	void apply();

	// Search bounds: folders deep, entries looked at.
	static constexpr int kMaxDepth = 12;
	static constexpr int kMaxEntries = 250000;
	struct ScanResult; // what a search found (defined in the .cpp)

signals:
	void searchFinished();
	void applied(int relinked, int failed);

private:
	struct Row {
		engine::MissingAsset asset;
		QString newPath;
		int matches = 0;        // files with the same name found
		bool ambiguous = false; // several equally close matches: the user decides
		bool done = false;      // relinked
	};
	void reload();
	void chooseFolder();
	void chooseFileFor(QTreeWidgetItem *item);
	void finishSearch(const std::shared_ptr<ScanResult> &result);
	void refreshRow(int index);
	void updateButtons();
	void setStatus(const QString &text, const QString &tone = QString());
	void stopSearch();

	Studio *m_studio;
	QVector<Row> m_rows;
	QString m_folder;
	QLineEdit *m_folderField;
	QPushButton *m_chooseFolder;
	QPushButton *m_chooseFile;
	QTreeWidget *m_table;
	QLabel *m_status;
	QPushButton *m_apply;
	QPushButton *m_close;
	QThread *m_thread = nullptr;
	QTimer *m_progress;
	std::shared_ptr<std::atomic_bool> m_cancel;
	std::shared_ptr<std::atomic_int> m_visited;
	bool m_updating = false;
	int m_generation = 0;
};

} // namespace spindle::ui

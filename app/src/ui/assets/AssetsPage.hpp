// SPDX-License-Identifier: GPL-2.0-or-later
//
// Assets workspace: the user's own overlays, videos, images and sounds,
// referenced where they live (see assets::AssetLibrary).
//
//  * Left: library folders (add, remove from library, rescan, locate a
//    moved folder) and smart filters with counts.
//  * Centre: search (#tag filters by tag), thumbnail grid or list. Only the
//    rows on screen (plus a little ahead) get thumbnails and metadata; the
//    queue is dropped when the filter changes or the page is hidden. Items
//    drag out as file URLs.
//  * Right: inspector with a still preview (nothing plays), details, tags,
//    favourite and note, and actions: add to the current scene, show in
//    Explorer, relink a missing file or folder.
//
// The page owns a MetadataWorker (cache in <library storage>/thumbs). The
// library is owned by the caller, already load()ed; the page rescans it the
// first time it is shown.
#pragma once

#include <QTimer>
#include <QWidget>

class QFormLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QSplitter;
class QStackedWidget;
class QToolButton;

namespace spindle {
class Studio;
}

namespace spindle::assets {
class AssetLibrary;
class MetadataWorker;
struct Asset;
} // namespace spindle::assets

namespace spindle::ui {

class AssetDelegate;
class AssetGridView;
class AssetListModel;

class AssetsPage final : public QWidget {
	Q_OBJECT

public:
	AssetsPage(Studio *studio, assets::AssetLibrary *library, QWidget *parent = nullptr);
	~AssetsPage() override;

protected:
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;

private:
	enum class Filter { All, Images, Video, Audio, Overlays, Favorites, Missing };

	QWidget *buildSidebar();
	QWidget *buildBrowser();
	QWidget *buildInspector();

	// Library -> view.
	void scheduleRequery();
	void requery(bool userChange);
	void refreshCounts();
	void rebuildFolders();
	void updateCountLabel();
	void updateEmptyState();
	void updateStatus();
	void requestVisible();
	void onAssetsChanged(const QStringList &ids);

	// Inspector.
	const assets::Asset *currentAsset() const;
	void onCurrentChanged();
	void updateInspector();
	void updatePreview();
	void commitTags();
	void commitNote();

	// Actions.
	void addFolder();
	void removeSelectedFolder();
	void locateFolder(const QString &path);
	void rescan();
	void addToScene();
	void showInExplorer(const QString &nativePath, bool select);
	void relinkCurrent();
	void relinkCurrentFolder();
	void offerFolderRelink(const QString &oldPath, const QString &newPath);
	void showAssetMenu(const QPoint &pos);
	void showFolderMenu(const QPoint &pos);
	void clearFilters();
	void notify(const QString &level, const QString &text);

	QString selectedFolder() const;
	Filter currentFilter() const;
	QStringList selectedIds() const;
	bool wantsThumbnail(const assets::Asset &asset) const;

	Studio *m_studio;
	assets::AssetLibrary *m_library;
	assets::MetadataWorker *m_worker;
	AssetListModel *m_model = nullptr;
	AssetDelegate *m_delegate = nullptr;

	QSplitter *m_splitter = nullptr;
	QLabel *m_status = nullptr;

	QListWidget *m_folderList = nullptr;
	QToolButton *m_rescanButton = nullptr;
	QToolButton *m_removeFolderButton = nullptr;
	QListWidget *m_filterList = nullptr;

	QLineEdit *m_search = nullptr;
	QLabel *m_countLabel = nullptr;
	QToolButton *m_gridButton = nullptr;
	QToolButton *m_listButton = nullptr;
	QStackedWidget *m_centerStack = nullptr;
	AssetGridView *m_view = nullptr;
	QLabel *m_emptyIcon = nullptr;
	QLabel *m_emptyTitle = nullptr;
	QLabel *m_emptyBody = nullptr;
	QPushButton *m_emptyAction = nullptr;

	QStackedWidget *m_inspectorStack = nullptr;
	QLabel *m_preview = nullptr;
	QLabel *m_previewHint = nullptr;
	QLabel *m_name = nullptr;
	QLabel *m_kindChip = nullptr;
	QLabel *m_stateChip = nullptr;
	QLabel *m_stateText = nullptr;
	QPushButton *m_addToScene = nullptr;
	QPushButton *m_showButton = nullptr;
	QPushButton *m_relinkButton = nullptr;
	QPushButton *m_relinkFolderButton = nullptr;
	QFormLayout *m_form = nullptr;
	QLabel *m_pathValue = nullptr;
	QLabel *m_typeValue = nullptr;
	QLabel *m_sizeValue = nullptr;
	QLabel *m_dimensionsValue = nullptr;
	QLabel *m_durationValue = nullptr;
	QLabel *m_videoValue = nullptr;
	QLabel *m_audioValue = nullptr;
	QLabel *m_alphaValue = nullptr;
	QLabel *m_modifiedValue = nullptr;
	QLabel *m_addedValue = nullptr;
	QLabel *m_folderValue = nullptr;
	QToolButton *m_favoriteButton = nullptr;
	QLineEdit *m_tagsEdit = nullptr;
	QPlainTextEdit *m_noteEdit = nullptr;

	QTimer m_requeryTimer;
	QTimer m_countsTimer;
	QTimer m_visibleTimer;
	QTimer m_noteTimer;
	QString m_currentId;
	QString m_noteId; // the asset the note editor holds
	QString m_tagsId; // the asset the tags editor holds
	QString m_pendingFolderSelection;
	bool m_firstShow = true;
	bool m_populating = false;
};

} // namespace spindle::ui

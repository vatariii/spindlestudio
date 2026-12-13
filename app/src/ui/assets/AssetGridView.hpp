// SPDX-License-Identifier: GPL-2.0-or-later
//
// The Assets page's centre view: a list model over AssetLibrary search
// results, a delegate that draws thumbnail cards (grid) or compact rows
// (list), and the view itself, which reports which rows are on screen so
// thumbnails and metadata are only requested for what the user can see.
#pragma once

#include "assets/AssetLibrary.hpp"

#include <QAbstractListModel>
#include <QCache>
#include <QHash>
#include <QListView>
#include <QPair>
#include <QPixmap>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QVector>

namespace spindle::assets {
class MetadataWorker;
}

namespace spindle::ui {

// Shared formatting for the Assets page.
QString formatFileSize(qint64 bytes);             // "512 B", "48 KB", "3.4 MB", "1.2 GB"
QString formatClock(qint64 ms);                   // "0:07", "12:30", "1:02:03"
QString channelsText(int channels);               // "Mono", "Stereo", "5.1", "4 channels"
QString kindIconName(assets::AssetKind kind);     // icon() name for a kind
QString assetSummary(const assets::Asset &asset); // one line: dimensions / duration / size

class AssetListModel final : public QAbstractListModel {
	Q_OBJECT

public:
	enum Role { AssetIdRole = Qt::UserRole + 1 };
	static constexpr const char *kIdsMimeType = "application/x-spindle-asset-ids";

	explicit AssetListModel(QObject *parent = nullptr);

	int rowCount(const QModelIndex &parent = QModelIndex()) const override;
	QVariant data(const QModelIndex &index, int role) const override;
	Qt::ItemFlags flags(const QModelIndex &index) const override;
	QStringList mimeTypes() const override;
	// File URLs (for any drop target that accepts files) plus the asset ids.
	// Missing files are left out.
	QMimeData *mimeData(const QModelIndexList &indexes) const override;
	Qt::DropActions supportedDragActions() const override;

	enum class Update { Unchanged, Incremental, Reset };
	// Replaces the rows. The same ids in the same order: the rows are
	// refreshed in place. `incremental`: rows that left are removed and new
	// rows inserted in place (scroll position and selection stay), as long
	// as the change is small; otherwise, and when not incremental, the model
	// is reset.
	Update setAssets(const QVector<assets::Asset> &assets, bool incremental);
	// Re-reads these assets from the library: one dataChanged for the batch.
	void refresh(const assets::AssetLibrary &library, const QStringList &ids);
	// A thumbnail for this asset arrived or failed: repaint its row.
	void touch(const QString &id);

	const assets::Asset *assetAt(int row) const;
	int rowOf(const QString &id) const { return m_rowById.value(id, -1); }

private:
	QVector<assets::Asset> m_rows;
	QHash<QString, int> m_rowById;
};

// Paints asset cards. Not a QObject subclass with signals; it only reads the
// worker's memory cache (never blocks, never starts work).
class AssetDelegate final : public QStyledItemDelegate {
public:
	enum class Mode { Grid, List };
	static constexpr int kCardWidth = 176;
	static constexpr int kCardHeight = 154;
	static constexpr int kCardSpacing = 8;
	static constexpr int kRowHeight = 60;

	AssetDelegate(const AssetListModel *model, const assets::MetadataWorker *worker, QObject *parent = nullptr);

	void setMode(Mode mode) { m_mode = mode; }
	Mode mode() const { return m_mode; }

	QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;
	void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
	// Small picture shown under the cursor while dragging `count` assets.
	QPixmap dragPixmap(const assets::Asset &asset, int count, qreal dpr) const;

private:
	void paintThumb(QPainter *painter, const QRect &rect, const assets::Asset &asset, bool compact) const;
	QPixmap scaledThumb(const assets::Asset &asset, const QSize &box, qreal dpr) const;

	const AssetListModel *m_model;
	const assets::MetadataWorker *m_worker;
	Mode m_mode = Mode::Grid;
	mutable QCache<QString, QPixmap> m_pixmaps{32 * 1024}; // scaled thumbnails; cost in KiB
};

class AssetGridView final : public QListView {
	Q_OBJECT

public:
	explicit AssetGridView(QWidget *parent = nullptr);

	void setModel(QAbstractItemModel *model) override;
	void setAssetDelegate(AssetDelegate *delegate);
	void setGridMode(bool grid);
	bool isGridMode() const { return m_grid; }

	// First and last row at least partly on screen; {-1, -1} when none.
	QPair<int, int> visibleRange() const;

signals:
	// Debounced: the rows on screen may have changed (scroll, resize, new rows).
	void visibleRangeChanged();

protected:
	void scrollContentsBy(int dx, int dy) override;
	void resizeEvent(QResizeEvent *event) override;
	void startDrag(Qt::DropActions supportedActions) override;

private:
	void scheduleVisible();

	AssetDelegate *m_delegate = nullptr;
	bool m_grid = true;
	QTimer m_visibleTimer;
	QVector<QMetaObject::Connection> m_modelConnections;
};

} // namespace spindle::ui

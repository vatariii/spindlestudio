// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/assets/AssetGridView.hpp"

#include "assets/MetadataWorker.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"

#include <QDrag>
#include <QFontMetrics>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QScrollBar>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <climits>

namespace spindle::ui {

using assets::Asset;
using assets::AssetKind;
using assets::AssetLibrary;
using assets::ProbeState;

// Formatting ------------------------------------------------------------------------------

QString formatFileSize(qint64 bytes)
{
	if (bytes < 1024)
		return QStringLiteral("%1 B").arg(std::max<qint64>(0, bytes));
	const double kb = double(bytes) / 1024.0;
	if (kb < 1024.0)
		return QStringLiteral("%1 KB").arg(kb < 10.0 ? kb : std::round(kb), 0, 'f', kb < 10.0 ? 1 : 0);
	const double mb = kb / 1024.0;
	if (mb < 1024.0)
		return QStringLiteral("%1 MB").arg(mb, 0, 'f', mb < 100.0 ? 1 : 0);
	return QStringLiteral("%1 GB").arg(mb / 1024.0, 0, 'f', 2);
}

QString formatClock(qint64 ms)
{
	if (ms <= 0)
		return QStringLiteral("0:00");
	const qint64 totalSeconds = (ms + 500) / 1000;
	const qint64 h = totalSeconds / 3600;
	const qint64 m = (totalSeconds / 60) % 60;
	const qint64 s = totalSeconds % 60;
	if (h > 0)
		return QStringLiteral("%1:%2:%3").arg(h).arg(m, 2, 10, QLatin1Char('0')).arg(s, 2, 10, QLatin1Char('0'));
	return QStringLiteral("%1:%2").arg(m).arg(s, 2, 10, QLatin1Char('0'));
}

QString channelsText(int channels)
{
	switch (channels) {
	case 0:
		return QString();
	case 1:
		return QStringLiteral("Mono");
	case 2:
		return QStringLiteral("Stereo");
	case 6:
		return QStringLiteral("5.1");
	case 8:
		return QStringLiteral("7.1");
	default:
		return QStringLiteral("%1 channels").arg(channels);
	}
}

QString kindIconName(AssetKind kind)
{
	switch (kind) {
	case AssetKind::Image:
		return QStringLiteral("type-image");
	case AssetKind::Video:
		return QStringLiteral("film");
	case AssetKind::Audio:
		return QStringLiteral("music");
	case AssetKind::Overlay:
		return QStringLiteral("globe");
	case AssetKind::Other:
		break;
	}
	return QStringLiteral("type-unknown");
}

QString assetSummary(const Asset &a)
{
	QStringList parts;
	const bool hasSize = a.width > 0 && a.height > 0;
	switch (a.kind) {
	case AssetKind::Image:
		if (hasSize)
			parts << QStringLiteral("%1 × %2").arg(a.width).arg(a.height);
		break;
	case AssetKind::Video:
		if (hasSize)
			parts << QStringLiteral("%1 × %2").arg(a.width).arg(a.height);
		if (a.durationMs > 0)
			parts << formatClock(a.durationMs);
		break;
	case AssetKind::Audio:
		if (a.durationMs > 0)
			parts << formatClock(a.durationMs);
		if (a.audioChannels > 0)
			parts << channelsText(a.audioChannels);
		break;
	case AssetKind::Overlay:
		parts << QStringLiteral("HTML overlay");
		break;
	case AssetKind::Other:
		break;
	}
	if (parts.size() < 2)
		parts << formatFileSize(a.size);
	return parts.join(QStringLiteral(" · "));
}

// Model ---------------------------------------------------------------------------------------

AssetListModel::AssetListModel(QObject *parent) : QAbstractListModel(parent) {}

int AssetListModel::rowCount(const QModelIndex &parent) const
{
	return parent.isValid() ? 0 : int(m_rows.size());
}

const Asset *AssetListModel::assetAt(int row) const
{
	return row >= 0 && row < m_rows.size() ? &m_rows.at(row) : nullptr;
}

QVariant AssetListModel::data(const QModelIndex &index, int role) const
{
	const Asset *a = index.isValid() ? assetAt(index.row()) : nullptr;
	if (!a)
		return QVariant();
	switch (role) {
	case Qt::DisplayRole:
	case Qt::AccessibleTextRole:
		return a->fileName();
	case Qt::AccessibleDescriptionRole: {
		QString text = AssetLibrary::kindLabel(a->kind) + QStringLiteral(", ") + assetSummary(*a);
		if (a->missing)
			text += QStringLiteral(", missing");
		if (a->favorite)
			text += QStringLiteral(", favourite");
		return text;
	}
	case Qt::ToolTipRole: {
		QString tip = a->nativePath() + QLatin1Char('\n') + assetSummary(*a);
		if (a->missing)
			tip += QStringLiteral("\nNot found at this path. Relink it from the inspector.");
		else if (a->cloudOnly)
			tip += QStringLiteral("\nOnline-only file: details and preview need it to be available offline.");
		else if (a->probe == ProbeState::Unreadable && !a->probeError.isEmpty())
			tip += QStringLiteral("\nUnreadable: ") + a->probeError;
		return tip;
	}
	case AssetIdRole:
		return a->id;
	default:
		return QVariant();
	}
}

Qt::ItemFlags AssetListModel::flags(const QModelIndex &index) const
{
	const Asset *a = index.isValid() ? assetAt(index.row()) : nullptr;
	if (!a)
		return Qt::NoItemFlags;
	Qt::ItemFlags f = Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemNeverHasChildren;
	if (!a->missing)
		f |= Qt::ItemIsDragEnabled;
	return f;
}

QStringList AssetListModel::mimeTypes() const
{
	return {QStringLiteral("text/uri-list"), QString::fromLatin1(kIdsMimeType)};
}

QMimeData *AssetListModel::mimeData(const QModelIndexList &indexes) const
{
	QList<QUrl> urls;
	QStringList ids;
	QSet<int> rows;
	for (const QModelIndex &index : indexes) {
		const Asset *a = index.isValid() ? assetAt(index.row()) : nullptr;
		if (!a || rows.contains(index.row()) || a->missing)
			continue;
		rows.insert(index.row());
		urls.append(QUrl::fromLocalFile(a->path));
		ids.append(a->id);
	}
	if (urls.isEmpty())
		return nullptr;
	auto *mime = new QMimeData;
	mime->setUrls(urls);
	mime->setData(QString::fromLatin1(kIdsMimeType), ids.join(QLatin1Char('\n')).toUtf8());
	return mime;
}

Qt::DropActions AssetListModel::supportedDragActions() const
{
	return Qt::CopyAction;
}

AssetListModel::Update AssetListModel::setAssets(const QVector<Asset> &assets, bool incremental)
{
	auto rebuildIndex = [this]() {
		m_rowById.clear();
		m_rowById.reserve(m_rows.size());
		for (int row = 0; row < m_rows.size(); ++row)
			m_rowById.insert(m_rows.at(row).id, row);
	};
	auto reset = [&]() {
		beginResetModel();
		m_rows = assets;
		rebuildIndex();
		endResetModel();
		return Update::Reset;
	};

	bool sameRows = assets.size() == m_rows.size();
	for (qsizetype i = 0; sameRows && i < assets.size(); ++i)
		sameRows = assets.at(i).id == m_rows.at(i).id;
	if (sameRows) {
		m_rows = assets;
		if (!m_rows.isEmpty())
			emit dataChanged(index(0), index(rowCount() - 1));
		return Update::Unchanged;
	}
	if (!incremental || m_rows.isEmpty() || assets.isEmpty())
		return reset();

	// Incremental only when the rows both lists share keep their order (they
	// do unless a name changed) and the change is a few blocks of rows.
	QSet<QString> newIds;
	newIds.reserve(assets.size());
	for (const Asset &a : assets)
		newIds.insert(a.id);
	QStringList keptOld;
	for (const Asset &a : std::as_const(m_rows))
		if (newIds.contains(a.id))
			keptOld.append(a.id);
	QStringList keptNew;
	for (const Asset &a : assets)
		if (m_rowById.contains(a.id))
			keptNew.append(a.id);
	if (keptOld != keptNew)
		return reset();
	constexpr int kMaxBlocks = 64;
	int blocks = 0;
	for (qsizetype i = 0; i < m_rows.size(); ++i)
		if (!newIds.contains(m_rows.at(i).id) && (i == 0 || newIds.contains(m_rows.at(i - 1).id)))
			++blocks;
	for (qsizetype i = 0; i < assets.size(); ++i)
		if (!m_rowById.contains(assets.at(i).id) && (i == 0 || m_rowById.contains(assets.at(i - 1).id)))
			++blocks;
	if (blocks > kMaxBlocks)
		return reset();

	// Removals, bottom up.
	int row = int(m_rows.size()) - 1;
	while (row >= 0) {
		if (newIds.contains(m_rows.at(row).id)) {
			--row;
			continue;
		}
		const int last = row;
		while (row >= 0 && !newIds.contains(m_rows.at(row).id))
			--row;
		const int first = row + 1;
		beginRemoveRows(QModelIndex(), first, last);
		m_rows.remove(first, last - first + 1);
		endRemoveRows();
	}
	// Insertions, top down: rows [0, i) already match the new list.
	QSet<QString> kept(keptNew.cbegin(), keptNew.cend());
	int i = 0;
	const int total = int(assets.size());
	while (i < total) {
		if (kept.contains(assets.at(i).id)) {
			++i;
			continue;
		}
		int j = i;
		while (j < total && !kept.contains(assets.at(j).id))
			++j;
		beginInsertRows(QModelIndex(), i, j - 1);
		m_rows.insert(i, j - i, Asset());
		for (int k = i; k < j; ++k)
			m_rows[k] = assets.at(k);
		endInsertRows();
		i = j;
	}
	// Same ids, same order now: take the fresh records.
	m_rows = assets;
	rebuildIndex();
	if (!m_rows.isEmpty())
		emit dataChanged(index(0), index(rowCount() - 1));
	return Update::Incremental;
}

void AssetListModel::refresh(const AssetLibrary &library, const QStringList &ids)
{
	int first = INT_MAX;
	int last = -1;
	for (const QString &id : ids) {
		const int row = m_rowById.value(id, -1);
		if (row < 0)
			continue;
		if (const Asset *a = library.find(id)) {
			m_rows[row] = *a;
			first = std::min(first, row);
			last = std::max(last, row);
		}
	}
	if (last >= 0)
		emit dataChanged(index(first), index(last));
}

void AssetListModel::touch(const QString &id)
{
	const int row = m_rowById.value(id, -1);
	if (row >= 0)
		emit dataChanged(index(row), index(row), {Qt::DecorationRole});
}

// Delegate --------------------------------------------------------------------------------------

namespace {

QFont smallFont(const QFont &base)
{
	QFont f = base;
	if (f.pointSizeF() > 0)
		f.setPointSizeF(f.pointSizeF() * 0.86);
	else if (f.pixelSize() > 0)
		f.setPixelSize(std::max(9, int(f.pixelSize() * 0.86)));
	return f;
}

// A rounded label. Returns its rectangle; `alignRight` anchors it at `anchor`'s right edge.
QRect drawPill(QPainter *p, const QFont &font, const QString &text, const QPoint &anchor, const QColor &fg,
	       const QColor &bg, bool alignRight = false)
{
	const QFontMetrics fm(font);
	const int w = fm.horizontalAdvance(text) + 12;
	const int h = fm.height() + 2;
	QRect r(anchor, QSize(w, h));
	if (alignRight)
		r.moveRight(anchor.x());
	p->save();
	p->setPen(Qt::NoPen);
	p->setBrush(bg);
	p->drawRoundedRect(QRectF(r), h / 2.0, h / 2.0);
	p->setFont(font);
	p->setPen(fg);
	p->drawText(r, Qt::AlignCenter, text);
	p->restore();
	return r;
}

QColor withAlpha(QColor c, int alpha)
{
	c.setAlpha(alpha);
	return c;
}

const QColor kScrim(0x10, 0x11, 0x17, 215);   // dark pill behind text on thumbnails
const QColor kMissingBg(0x3A, 0x1D, 0x25);    // rec-tinted pill
const QColor kWarnBg(0x33, 0x2A, 0x1A);       // warn-tinted pill
const QColor kAccentBg(0x24, 0x21, 0x33);     // lilac-tinted pill

} // namespace

AssetDelegate::AssetDelegate(const AssetListModel *model, const assets::MetadataWorker *worker, QObject *parent)
	: QStyledItemDelegate(parent),
	  m_model(model),
	  m_worker(worker)
{
}

QSize AssetDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const
{
	Q_UNUSED(option);
	Q_UNUSED(index);
	if (m_mode == Mode::Grid)
		return QSize(kCardWidth, kCardHeight);
	return QSize(240, kRowHeight);
}

QPixmap AssetDelegate::scaledThumb(const Asset &asset, const QSize &box, qreal dpr) const
{
	if (!m_worker || box.isEmpty())
		return QPixmap();
	const QString key = assets::MetadataWorker::thumbKey(asset.id, asset.modifiedMs) +
			    QStringLiteral("@%1x%2x%3").arg(box.width()).arg(box.height()).arg(dpr);
	if (const QPixmap *cached = m_pixmaps.object(key))
		return *cached;
	const QImage image = m_worker->cachedThumbnail(asset);
	if (image.isNull())
		return QPixmap();
	const QSize device(std::max(1, int(box.width() * dpr)), std::max(1, int(box.height() * dpr)));
	QPixmap pm = QPixmap::fromImage(image.scaled(device, Qt::KeepAspectRatio, Qt::SmoothTransformation));
	pm.setDevicePixelRatio(dpr);
	const qint64 bytes = qint64(pm.width()) * pm.height() * 4;
	m_pixmaps.insert(key, new QPixmap(pm), std::max<int>(1, int(bytes / 1024)));
	return pm;
}

void AssetDelegate::paintThumb(QPainter *p, const QRect &rect, const Asset &a, bool compact) const
{
	p->save();
	QPainterPath clip;
	clip.addRoundedRect(QRectF(rect), 6, 6);
	p->setClipPath(clip);
	p->fillRect(rect, theme::bg0);

	const qreal dpr = p->device() ? p->device()->devicePixelRatio() : 1.0;
	const QPixmap pm = scaledThumb(a, rect.size(), dpr);
	if (!pm.isNull()) {
		const QSizeF logical = QSizeF(pm.size()) / pm.devicePixelRatio();
		QRectF target(QPointF(0, 0), logical);
		target.moveCenter(QRectF(rect).center());
		p->drawPixmap(target, pm, QRectF(pm.rect()));
	} else {
		const int side = compact ? 20 : 30;
		QRect iconRect(0, 0, side, side);
		iconRect.moveCenter(rect.center());
		icon(kindIconName(a.kind), theme::text2).paint(p, iconRect);
	}
	if (a.missing) {
		p->fillRect(rect, withAlpha(theme::bg0, 200));
		const int side = compact ? 18 : 26;
		QRect iconRect(0, 0, side, side);
		iconRect.moveCenter(rect.center());
		icon(QStringLiteral("warning"), theme::rec).paint(p, iconRect);
	}
	p->restore();
}

void AssetDelegate::paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
	const Asset *a = m_model ? m_model->assetAt(index.row()) : nullptr;
	if (!a)
		return;
	p->save();
	p->setRenderHint(QPainter::Antialiasing, true);
	p->setRenderHint(QPainter::SmoothPixmapTransform, true);

	const bool selected = option.state.testFlag(QStyle::State_Selected);
	const bool hover = option.state.testFlag(QStyle::State_MouseOver);
	const bool focus = option.state.testFlag(QStyle::State_HasFocus);
	const QRect card = m_mode == Mode::Grid ? option.rect.adjusted(2, 2, -2, -2) : option.rect.adjusted(2, 1, -2, -1);
	if (selected || hover) {
		p->setPen(selected ? QPen(withAlpha(theme::lilac, 150), 1.0) : QPen(Qt::NoPen));
		p->setBrush(selected ? theme::bg4 : theme::bg3);
		p->drawRoundedRect(QRectF(card).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
	} else if (focus) {
		p->setPen(QPen(withAlpha(theme::lilac, 110), 1.0));
		p->setBrush(Qt::NoBrush);
		p->drawRoundedRect(QRectF(card).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
	}

	const QFont nameFont = option.font;
	const QFont metaFont = smallFont(option.font);
	const QFontMetrics nameFm(nameFont);
	const QFontMetrics metaFm(metaFont);
	const bool needsProbe = AssetLibrary::needsProbe(a->kind) && !a->missing && !a->cloudOnly;
	const bool reading = needsProbe && a->probe == ProbeState::Pending;
	const QString meta = reading ? QStringLiteral("Reading details…") : assetSummary(*a);
	const QColor nameColor = a->missing ? theme::text2 : theme::text0;

	if (m_mode == Mode::Grid) {
		const int thumbWidth = card.width() - 12;
		const QRect thumb(card.left() + 6, card.top() + 6, thumbWidth, thumbWidth * 9 / 16);
		paintThumb(p, thumb, *a, false);

		// Badges on the picture: kind (top left), favourite (top right),
		// state or alpha (bottom left), duration (bottom right).
		drawPill(p, metaFont, AssetLibrary::kindLabel(a->kind), thumb.topLeft() + QPoint(5, 5), theme::text1,
			 kScrim);
		if (a->favorite) {
			const QRect star(thumb.right() - 22, thumb.top() + 4, 18, 18);
			p->setPen(Qt::NoPen);
			p->setBrush(kScrim);
			p->drawEllipse(star.adjusted(-2, -2, 2, 2));
			icon(QStringLiteral("star"), theme::lilac).paint(p, star.adjusted(2, 2, -2, -2));
		}
		const int pillH = metaFm.height() + 2;
		const QPoint bottomLeft(thumb.left() + 5, thumb.bottom() - 4 - pillH);
		if (a->missing)
			drawPill(p, metaFont, QStringLiteral("Missing"), bottomLeft, theme::rec, kMissingBg);
		else if (a->cloudOnly)
			drawPill(p, metaFont, QStringLiteral("Online only"), bottomLeft, theme::warn, kWarnBg);
		else if (a->probe == ProbeState::Unreadable)
			drawPill(p, metaFont, QStringLiteral("Unreadable"), bottomLeft, theme::warn, kWarnBg);
		else if (a->hasAlpha)
			drawPill(p, metaFont, QStringLiteral("Alpha"), bottomLeft, theme::lilac, kScrim);
		if ((a->kind == AssetKind::Video || a->kind == AssetKind::Audio) && a->durationMs > 0)
			drawPill(p, metaFont, formatClock(a->durationMs), QPoint(thumb.right() - 4, bottomLeft.y()),
				 theme::text0, kScrim, true);

		const int textLeft = card.left() + 8;
		const int textWidth = card.width() - 16;
		const QRect nameRect(textLeft, thumb.bottom() + 7, textWidth, nameFm.height());
		p->setFont(nameFont);
		p->setPen(nameColor);
		p->drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter,
			    nameFm.elidedText(a->fileName(), Qt::ElideMiddle, textWidth));
		const QRect metaRect(textLeft, nameRect.bottom() + 2, textWidth, metaFm.height());
		p->setFont(metaFont);
		p->setPen(theme::text2);
		p->drawText(metaRect, Qt::AlignLeft | Qt::AlignVCenter, metaFm.elidedText(meta, Qt::ElideRight, textWidth));
	} else {
		const int thumbHeight = card.height() - 12;
		const QRect thumb(card.left() + 6, card.top() + 6, thumbHeight * 16 / 9, thumbHeight);
		paintThumb(p, thumb, *a, true);

		// Badges, right to left.
		int right = card.right() - 10;
		const int pillH = metaFm.height() + 2;
		const int pillY = card.center().y() - pillH / 2;
		auto rightPill = [&](const QString &text, const QColor &fg, const QColor &bg) {
			const QRect r = drawPill(p, metaFont, text, QPoint(right, pillY), fg, bg, true);
			right = r.left() - 6;
		};
		if (a->missing)
			rightPill(QStringLiteral("Missing"), theme::rec, kMissingBg);
		else if (a->cloudOnly)
			rightPill(QStringLiteral("Online only"), theme::warn, kWarnBg);
		else if (a->probe == ProbeState::Unreadable)
			rightPill(QStringLiteral("Unreadable"), theme::warn, kWarnBg);
		if (a->hasAlpha && !a->missing)
			rightPill(QStringLiteral("Alpha"), theme::lilac, kAccentBg);
		rightPill(AssetLibrary::kindLabel(a->kind), theme::text1, theme::bg2);
		if (a->favorite) {
			const QRect star(right - 16, card.center().y() - 8, 16, 16);
			icon(QStringLiteral("star"), theme::lilac).paint(p, star);
			right = star.left() - 8;
		}

		const int textLeft = thumb.right() + 12;
		const int textWidth = std::max(20, right - textLeft);
		const int blockHeight = nameFm.height() + 2 + metaFm.height();
		const int top = card.center().y() - blockHeight / 2;
		const QRect nameRect(textLeft, top, textWidth, nameFm.height());
		p->setFont(nameFont);
		p->setPen(nameColor);
		p->drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter,
			    nameFm.elidedText(a->fileName(), Qt::ElideMiddle, textWidth));
		const QRect metaRect(textLeft, nameRect.bottom() + 2, textWidth, metaFm.height());
		p->setFont(metaFont);
		p->setPen(theme::text2);
		p->drawText(metaRect, Qt::AlignLeft | Qt::AlignVCenter, metaFm.elidedText(meta, Qt::ElideRight, textWidth));
	}
	p->restore();
}

QPixmap AssetDelegate::dragPixmap(const Asset &asset, int count, qreal dpr) const
{
	const QSize logical(112, 63);
	QPixmap pm(QSize(int(logical.width() * dpr), int(logical.height() * dpr)));
	pm.setDevicePixelRatio(dpr);
	pm.fill(Qt::transparent);
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setRenderHint(QPainter::SmoothPixmapTransform, true);
	paintThumb(&p, QRect(QPoint(0, 0), logical), asset, true);
	if (count > 1) {
		QFont f = p.font();
		f.setBold(true);
		drawPill(&p, f, QString::number(count), QPoint(logical.width() - 4, 4), theme::bg0, theme::lilac, true);
	}
	p.end();
	return pm;
}

// View ------------------------------------------------------------------------------------------

AssetGridView::AssetGridView(QWidget *parent) : QListView(parent)
{
	setSelectionMode(QAbstractItemView::ExtendedSelection);
	setSelectionBehavior(QAbstractItemView::SelectRows);
	setDragEnabled(true);
	setDragDropMode(QAbstractItemView::DragOnly);
	setDefaultDropAction(Qt::CopyAction);
	setUniformItemSizes(true);
	setLayoutMode(QListView::Batched); // large libraries are laid out in steps, never in one long block
	setBatchSize(240);
	setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
	setMouseTracking(true);
	viewport()->setAttribute(Qt::WA_Hover, true);
	setFrameShape(QFrame::NoFrame);
	setContextMenuPolicy(Qt::CustomContextMenu);
	m_visibleTimer.setSingleShot(true);
	m_visibleTimer.setInterval(60);
	connect(&m_visibleTimer, &QTimer::timeout, this, &AssetGridView::visibleRangeChanged);
	connect(verticalScrollBar(), &QScrollBar::rangeChanged, this, &AssetGridView::scheduleVisible);
	setGridMode(true);
}

void AssetGridView::setModel(QAbstractItemModel *model)
{
	for (const QMetaObject::Connection &c : std::as_const(m_modelConnections))
		disconnect(c);
	m_modelConnections.clear();
	QListView::setModel(model);
	if (!model)
		return;
	m_modelConnections.append(connect(model, &QAbstractItemModel::modelReset, this, &AssetGridView::scheduleVisible));
	m_modelConnections.append(connect(model, &QAbstractItemModel::rowsInserted, this, &AssetGridView::scheduleVisible));
	m_modelConnections.append(connect(model, &QAbstractItemModel::rowsRemoved, this, &AssetGridView::scheduleVisible));
	m_modelConnections.append(
		connect(model, &QAbstractItemModel::layoutChanged, this, &AssetGridView::scheduleVisible));
}

void AssetGridView::setAssetDelegate(AssetDelegate *delegate)
{
	m_delegate = delegate;
	setItemDelegate(delegate);
	setGridMode(m_grid);
}

void AssetGridView::setGridMode(bool grid)
{
	m_grid = grid;
	if (m_delegate)
		m_delegate->setMode(grid ? AssetDelegate::Mode::Grid : AssetDelegate::Mode::List);
	if (grid) {
		setViewMode(QListView::IconMode);
		setFlow(QListView::LeftToRight);
		setWrapping(true);
		setResizeMode(QListView::Adjust);
		setMovement(QListView::Static);
		setGridSize(QSize(AssetDelegate::kCardWidth + AssetDelegate::kCardSpacing,
				  AssetDelegate::kCardHeight + AssetDelegate::kCardSpacing));
		setSpacing(0);
		setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	} else {
		setViewMode(QListView::ListMode);
		setFlow(QListView::TopToBottom);
		setWrapping(false);
		setResizeMode(QListView::Adjust);
		setMovement(QListView::Static);
		setGridSize(QSize());
		setSpacing(1);
		setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	}
	// setViewMode() resets these.
	setDragEnabled(true);
	setDragDropMode(QAbstractItemView::DragOnly);
	setDefaultDropAction(Qt::CopyAction);
	setSelectionMode(QAbstractItemView::ExtendedSelection);
	doItemsLayout();
	scheduleVisible();
}

QPair<int, int> AssetGridView::visibleRange() const
{
	if (!model() || model()->rowCount() == 0)
		return {-1, -1};
	const QRect area = viewport()->rect();
	QSize step = gridSize().isValid() ? gridSize() : QSize(area.width(), AssetDelegate::kRowHeight);
	step = QSize(std::max(8, step.width() / 2), std::max(8, step.height() / 2));
	int first = INT_MAX;
	int last = -1;
	auto sample = [&](int x, int y) {
		const QModelIndex index = indexAt(QPoint(x, y));
		if (index.isValid()) {
			first = std::min(first, index.row());
			last = std::max(last, index.row());
		}
	};
	for (int y = area.top() + 2; y < area.bottom(); y += step.height())
		for (int x = area.left() + 2; x < area.right(); x += step.width())
			sample(x, y);
	for (int x = area.left() + 2; x < area.right(); x += step.width())
		sample(x, area.bottom() - 2);
	if (last < 0)
		return {-1, -1};
	return {first, last};
}

void AssetGridView::scrollContentsBy(int dx, int dy)
{
	QListView::scrollContentsBy(dx, dy);
	scheduleVisible();
}

void AssetGridView::resizeEvent(QResizeEvent *event)
{
	QListView::resizeEvent(event);
	scheduleVisible();
}

void AssetGridView::scheduleVisible()
{
	if (!m_visibleTimer.isActive())
		m_visibleTimer.start();
}

void AssetGridView::startDrag(Qt::DropActions supportedActions)
{
	Q_UNUSED(supportedActions);
	QModelIndexList indexes;
	for (const QModelIndex &index : selectedIndexes())
		if (model()->flags(index).testFlag(Qt::ItemIsDragEnabled))
			indexes.append(index);
	if (indexes.isEmpty())
		return;
	QMimeData *mime = model()->mimeData(indexes);
	if (!mime)
		return;
	auto *drag = new QDrag(this);
	drag->setMimeData(mime);
	const auto *list = qobject_cast<const AssetListModel *>(model());
	const QModelIndex lead = indexes.contains(currentIndex()) ? currentIndex() : indexes.first();
	if (m_delegate && list) {
		if (const Asset *a = list->assetAt(lead.row())) {
			const qreal dpr = devicePixelRatio();
			const QPixmap pm = m_delegate->dragPixmap(*a, int(indexes.size()), dpr);
			drag->setPixmap(pm);
			drag->setHotSpot(QPoint(int(pm.width() / dpr / 2), int(pm.height() / dpr / 2)));
		}
	}
	drag->exec(Qt::CopyAction, Qt::CopyAction); // files are referenced, never moved
}

} // namespace spindle::ui

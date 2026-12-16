// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/SceneStage.hpp"

#include "app/Studio.hpp"
#include "engine/BroadcastEngine.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"

#include <QEvent>
#include <QFontMetrics>
#include <QHash>
#include <QPainter>
#include <QResizeEvent>
#include <QSet>
#include <QStyledItemDelegate>

#include <algorithm>

namespace spindle::ui {

using namespace engine;

namespace {

constexpr int kUuidRole = Qt::UserRole;
constexpr int kCardIndexRole = Qt::UserRole + 1;
constexpr int kCardSpacing = 10;

QString plural(int n, const char *one, const char *many)
{
	return QStringLiteral("%1 %2").arg(n).arg(QLatin1String(n == 1 ? one : many));
}

bool isDeviceType(const QString &id)
{
	return id == QLatin1String("dshow_input") || id.startsWith(QLatin1String("wasapi_")) ||
	       id == QLatin1String("decklink-input") || id == QLatin1String("av_capture_input");
}

bool isCaptureType(const QString &id)
{
	return id == QLatin1String("monitor_capture") || id == QLatin1String("window_capture") ||
	       id == QLatin1String("game_capture");
}

QColor withAlpha(QColor c, int alpha)
{
	c.setAlpha(alpha);
	return c;
}

const QColor kWarnBg(0x33, 0x2A, 0x1A); // warn-tinted pill, as on asset cards

QFont smallFont(const QFont &base)
{
	QFont f = base;
	if (f.pointSizeF() > 0)
		f.setPointSizeF(f.pointSizeF() * 0.88);
	else if (f.pixelSize() > 0)
		f.setPixelSize(std::max(9, int(f.pixelSize() * 0.88)));
	return f;
}

QFont nameFont(const QFont &base)
{
	QFont f = base;
	f.setWeight(QFont::DemiBold);
	return f;
}

int pillWidth(const QFontMetrics &fm, const QString &text)
{
	return fm.horizontalAdvance(text) + 14;
}

QRect drawPill(QPainter *p, const QFont &font, const QString &text, const QRect &box, const QColor &fg,
	       const QColor &bg, const QColor &border = QColor())
{
	p->save();
	p->setPen(border.isValid() ? QPen(border, 1.0) : QPen(Qt::NoPen));
	p->setBrush(bg);
	p->drawRoundedRect(QRectF(box).adjusted(0.5, 0.5, -0.5, -0.5), box.height() / 2.0, box.height() / 2.0);
	p->setFont(font);
	p->setPen(fg);
	p->drawText(box, Qt::AlignCenter, text);
	p->restore();
	return box;
}

class SceneCardDelegate final : public QStyledItemDelegate {
public:
	explicit SceneCardDelegate(SceneStageList *list) : QStyledItemDelegate(list), m_list(list) {}

	QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
	{
		Q_UNUSED(option);
		Q_UNUSED(index);
		return m_list->cardView() ? QSize(m_list->cardWidth(), m_list->cardHeight())
					  : QSize(std::max(200, m_list->viewport()->width()), m_list->rowHeight());
	}

	void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
	{
		const SceneCard *c = m_list->cardAt(index);
		if (!c)
			return;
		p->save();
		p->setRenderHint(QPainter::Antialiasing, true);
		const bool selected = option.state.testFlag(QStyle::State_Selected);
		const bool hover = option.state.testFlag(QStyle::State_MouseOver);
		const bool focus = option.state.testFlag(QStyle::State_HasFocus) && m_list->hasFocus();
		if (m_list->cardView())
			paintCard(p, option, *c, selected, hover, focus);
		else
			paintRow(p, option, *c, selected, hover, focus);
		p->restore();
	}

private:
	static QColor tallyColour(const SceneCard &c)
	{
		if (c.program)
			return theme::rec;
		if (c.preview)
			return theme::ok;
		return QColor();
	}

	static void paintFrame(QPainter *p, const QRect &r, const SceneCard &c, bool selected, bool hover, bool focus,
			       qreal radius)
	{
		const QColor tally = tallyColour(c);
		const QColor fill = selected ? theme::bg4 : hover ? theme::bg3 : theme::bg2;
		const qreal width = tally.isValid() ? 2.0 : 1.0;
		const QColor border = tally.isValid() ? tally : selected ? withAlpha(theme::lilac, 150) : theme::line;
		const qreal inset = width / 2.0;
		p->setPen(QPen(border, width));
		p->setBrush(fill);
		p->drawRoundedRect(QRectF(r).adjusted(inset, inset, -inset, -inset), radius, radius);
		if (focus) {
			// Keyboard focus: an inner lilac ring, also on tally-coloured cards.
			p->setPen(QPen(withAlpha(theme::lilac, selected ? 200 : 130), 1.0));
			p->setBrush(Qt::NoBrush);
			p->drawRoundedRect(QRectF(r).adjusted(3.5, 3.5, -3.5, -3.5), radius - 2, radius - 2);
		}
	}

	void paintCard(QPainter *p, const QStyleOptionViewItem &option, const SceneCard &c, bool selected, bool hover,
		       bool focus) const
	{
		const QRect card = option.rect;
		paintFrame(p, card, c, selected, hover, focus, 9);

		const QFont title = nameFont(option.font);
		const QFont meta = smallFont(option.font);
		const QFontMetrics titleFm(title);
		const QFontMetrics metaFm(meta);
		const int pad = 12;
		const int left = card.left() + pad;
		int right = card.right() - pad;
		int y = card.top() + pad;

		// Tally pill on the title line.
		const QString tally = c.tally();
		const int pillH = metaFm.height() + 4;
		if (!tally.isEmpty()) {
			const int w = pillWidth(metaFm, tally);
			const QRect pill(right - w + 1, y + (titleFm.height() - pillH) / 2, w, pillH);
			drawPill(p, meta, tally, pill, c.program ? theme::onRec : theme::onAccent, tallyColour(c));
			right = pill.left() - 8;
		}
		p->setFont(title);
		p->setPen(theme::text0);
		const QRect nameRect(left, y, std::max(10, right - left), titleFm.height());
		p->drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter,
			    titleFm.elidedText(c.name, Qt::ElideMiddle, nameRect.width()));
		y = nameRect.bottom() + 5;

		const int textWidth = card.width() - 2 * pad;
		p->setFont(meta);
		p->setPen(theme::text1);
		p->drawText(QRect(left, y, textWidth, metaFm.height()), Qt::AlignLeft | Qt::AlignVCenter,
			    metaFm.elidedText(c.summary(), Qt::ElideRight, textWidth));
		y += metaFm.height() + 3;

		const int iconSide = metaFm.height() - 2;
		const QRect iconRect(left, y + 1, iconSide, iconSide);
		icon(QStringLiteral("transition"), c.ownTransition ? theme::lilac : theme::text2).paint(p, iconRect);
		p->setPen(c.ownTransition ? theme::text1 : theme::text2);
		const int tLeft = iconRect.right() + 6;
		p->drawText(QRect(tLeft, y, card.right() - pad - tLeft, metaFm.height()), Qt::AlignLeft | Qt::AlignVCenter,
			    metaFm.elidedText(c.transitionText(), Qt::ElideRight, card.right() - pad - tLeft));
		y += metaFm.height() + 9;

		// Badges, left to right; what does not fit collapses into "+N more".
		const QVector<SceneCard::Badge> badges = c.badges();
		if (badges.isEmpty()) {
			p->setPen(theme::text2);
			p->drawText(QRect(left, y, textWidth, pillH), Qt::AlignLeft | Qt::AlignVCenter,
				    QStringLiteral("Nothing needs attention"));
			return;
		}
		// As many as fit, plus "+N" for the rest.
		const int gap = 6;
		const int avail = card.width() - 2 * pad;
		const int n = int(badges.size());
		int fit = 0;
		for (int k = n; k >= 0; --k) {
			int total = 0;
			for (int i = 0; i < k; ++i)
				total += pillWidth(metaFm, badges.at(i).text) + (i > 0 ? gap : 0);
			if (k < n)
				total += (k > 0 ? gap : 0) + pillWidth(metaFm, QStringLiteral("+%1").arg(n - k));
			if (total <= avail) {
				fit = k;
				break;
			}
		}
		int x = left;
		for (int i = 0; i < fit; ++i) {
			const SceneCard::Badge &b = badges.at(i);
			const QRect box(x, y, pillWidth(metaFm, b.text), pillH);
			if (b.warn)
				drawPill(p, meta, b.text, box, theme::warn, kWarnBg);
			else
				drawPill(p, meta, b.text, box, theme::text1, theme::bg1, theme::line);
			x = box.right() + 1 + gap;
		}
		if (fit < n) {
			const QString rest = QStringLiteral("+%1").arg(n - fit);
			drawPill(p, meta, rest, QRect(x, y, pillWidth(metaFm, rest), pillH), theme::text1, theme::bg1,
				 theme::line);
		}
	}

	void paintRow(QPainter *p, const QStyleOptionViewItem &option, const SceneCard &c, bool selected, bool hover,
		      bool focus) const
	{
		const QRect row = option.rect.adjusted(0, 2, 0, -2);
		paintFrame(p, row, c, selected, hover, focus, 7);
		const QFont title = nameFont(option.font);
		const QFont meta = smallFont(option.font);
		const QFontMetrics titleFm(title);
		const QFontMetrics metaFm(meta);
		const int pad = 12;
		int right = row.right() - pad;
		const int pillH = metaFm.height() + 4;
		const int pillY = row.center().y() - pillH / 2 + 1;

		// Right side: the tally, then the attention summary.
		const QString tally = c.tally();
		if (!tally.isEmpty()) {
			const int w = pillWidth(metaFm, tally);
			const QRect pill(right - w + 1, pillY, w, pillH);
			drawPill(p, meta, tally, pill, c.program ? theme::onRec : theme::onAccent, tallyColour(c));
			right = pill.left() - 10;
		}
		// Attention notes, right-aligned in the warning colour.
		QStringList warnTexts, infoTexts;
		for (const SceneCard::Badge &b : c.badges())
			(b.warn ? warnTexts : infoTexts) << b.text;
		p->setFont(meta);
		if (!warnTexts.isEmpty()) {
			const QString text = warnTexts.join(QStringLiteral(" · "));
			const int w = std::min(metaFm.horizontalAdvance(text) + 2, std::max(60, (right - row.left()) / 3));
			const QRect warnRect(right - w, row.top(), w, row.height());
			p->setPen(theme::warn);
			p->drawText(warnRect, Qt::AlignRight | Qt::AlignVCenter, metaFm.elidedText(text, Qt::ElideRight, w));
			right = warnRect.left() - 14;
		}

		// The name in a column shared by every row, then the details.
		const int nameWidth = std::min(m_list->nameColumnWidth(), std::max(60, (right - row.left() - pad) / 2));
		const QRect nameRect(row.left() + pad, row.top(), nameWidth, row.height());
		p->setFont(title);
		p->setPen(theme::text0);
		p->drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter,
			    titleFm.elidedText(c.name, Qt::ElideMiddle, nameRect.width()));
		QString line = c.summary() + QStringLiteral(" · ") + c.transitionText();
		if (!infoTexts.isEmpty())
			line += QStringLiteral(" · ") + infoTexts.join(QStringLiteral(" · "));
		const int metaLeft = nameRect.right() + 16;
		const QRect metaRect(metaLeft, row.top(), std::max(10, right - metaLeft), row.height());
		p->setFont(meta);
		p->setPen(theme::text2);
		p->drawText(metaRect, Qt::AlignLeft | Qt::AlignVCenter,
			    metaFm.elidedText(line, Qt::ElideRight, metaRect.width()));
	}

	SceneStageList *m_list;
};

} // namespace

// --- SceneCard -----------------------------------------------------------------------------

QString SceneCard::summary() const
{
	QStringList parts;
	parts << (sources == 0 ? QStringLiteral("Empty") : plural(sources, "source", "sources"));
	if (hidden > 0)
		parts << QStringLiteral("%1 hidden").arg(hidden);
	if (nested > 0)
		parts << plural(nested, "nested scene", "nested scenes");
	return parts.join(QStringLiteral(" · "));
}

QVector<SceneCard::Badge> SceneCard::badges() const
{
	QVector<Badge> out;
	if (missingFiles > 0)
		out.append({plural(missingFiles, "missing file", "missing files"), true});
	if (notLoaded > 0)
		out.append({QStringLiteral("%1 not loaded").arg(notLoaded), true});
	if (heldPages > 0)
		out.append({plural(heldPages, "web page held", "web pages held"), true});
	if (devices > 0)
		out.append({plural(devices, "device", "devices"), false});
	if (captures > 0)
		out.append({plural(captures, "capture", "captures"), false});
	return out;
}

QString SceneCard::tally() const
{
	if (program)
		return QStringLiteral("Program");
	if (preview)
		return QStringLiteral("Preview");
	return QString();
}

QString SceneCard::transitionText() const
{
	return ownTransition ? QStringLiteral("Own transition: %1").arg(transition)
			     : QStringLiteral("Current transition (%1)").arg(transition);
}

QString SceneCard::accessibleDescription() const
{
	QStringList parts;
	if (!tally().isEmpty())
		parts << QStringLiteral("On %1").arg(tally());
	parts << summary() << transitionText();
	for (const Badge &b : badges())
		parts << b.text;
	return parts.join(QStringLiteral(", "));
}

QVector<SceneCard> buildSceneCards(Studio *studio)
{
	QVector<SceneCard> out;
	BroadcastEngine *engine = studio->engine();
	const bool studioMode = engine->studioMode();
	const QString program = engine->currentSceneUuid();
	const QString preview = studioMode ? engine->previewSceneUuid() : QString();

	// Missing files by owning source (filters count for the source they are on).
	QHash<QString, int> missingBySource;
	for (const MissingAsset &m : engine->missingAssets())
		if (m.owner != MissingAsset::Owner::Transition)
			missingBySource[m.sourceUuid]++;
	QHash<QString, int> keptByScene;
	for (const PreservedData &k : engine->preservedData())
		if (k.kind == PreservedData::Kind::SceneItem && !k.ownerUuid.isEmpty())
			keptByScene[k.ownerUuid]++;

	const QString current = engine->currentTransition();
	const int currentMs = engine->transitionDurationMs();
	bool currentFixed = false;
	for (const TransitionInfo &t : engine->transitions())
		if (t.name == current)
			currentFixed = t.fixedDuration;
	auto labelFor = [](const QString &name, int ms, bool fixed) {
		return fixed || ms <= 0 ? name : QStringLiteral("%1 · %2 ms").arg(name, QString::number(ms));
	};
	QHash<QString, bool> fixedByName;
	for (const TransitionInfo &t : engine->transitions())
		fixedByName.insert(t.name, t.fixedDuration);

	QHash<QString, bool> heldBySource; // one settings read per web page source
	for (const SceneInfo &s : engine->scenes()) {
		SceneCard c;
		c.uuid = s.uuid;
		c.name = s.name;
		c.program = s.uuid == program;
		c.preview = studioMode && s.uuid == preview && !c.program;
		c.missingFiles = missingBySource.value(s.uuid);
		c.notLoaded = keptByScene.value(s.uuid);
		QSet<QString> counted;
		for (const SceneItemInfo &item : engine->sceneItems(s.uuid)) {
			c.sources++;
			if (!item.visible)
				c.hidden++;
			if (item.isScene)
				c.nested++;
			if (item.unavailableType)
				c.notLoaded++;
			if (isDeviceType(item.typeId))
				c.devices++;
			if (isCaptureType(item.typeId))
				c.captures++;
			if (counted.contains(item.sourceUuid))
				continue; // the same source twice: its files and page count once
			counted.insert(item.sourceUuid);
			c.missingFiles += missingBySource.value(item.sourceUuid);
			if (item.typeId.startsWith(QLatin1String("browser_source"))) {
				auto it = heldBySource.find(item.sourceUuid);
				if (it == heldBySource.end())
					it = heldBySource.insert(item.sourceUuid, studio->isHeldWebPage(item.sourceUuid));
				if (it.value())
					c.heldPages++;
			}
		}
		int ms = 0;
		const QString own = engine->sceneTransitionOverride(s.uuid, &ms);
		c.ownTransition = !own.isEmpty();
		c.transition = c.ownTransition ? labelFor(own, ms, fixedByName.value(own))
					       : labelFor(current, currentMs, currentFixed);
		out.append(c);
	}
	return out;
}

// --- SceneStageList ------------------------------------------------------------------------

SceneStageList::SceneStageList(QWidget *parent) : QListWidget(parent)
{
	setObjectName(QStringLiteral("SceneStage"));
	setAccessibleName(QStringLiteral("Scenes"));
	setItemDelegate(new SceneCardDelegate(this));
	setSelectionMode(QAbstractItemView::SingleSelection);
	setUniformItemSizes(true);
	setMouseTracking(true);
	setFrameShape(QFrame::NoFrame);
	setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	// The list is as tall as its content: the page scrolls, not the list, so
	// the mouse wheel never gets stuck in a nested scroll area.
	setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	setSizeAdjustPolicy(QAbstractScrollArea::AdjustIgnored);
	setMovement(QListView::Static);
	setResizeMode(QListView::Adjust);
	setWordWrap(false);
	viewport()->setAutoFillBackground(false);
	setStyleSheet(QStringLiteral("QListWidget#SceneStage { background: transparent; border: none; }"));
	setCardView(true);
}

const SceneCard *SceneStageList::cardAt(const QModelIndex &index) const
{
	if (!index.isValid())
		return nullptr;
	const int i = index.data(kCardIndexRole).toInt();
	return i >= 0 && i < m_cards.size() ? &m_cards.at(i) : nullptr;
}

QString SceneStageList::uuidAt(int row) const
{
	const QListWidgetItem *it = item(row);
	return it ? it->data(kUuidRole).toString() : QString();
}

int SceneStageList::rowOf(const QString &uuid) const
{
	for (int i = 0; i < count(); ++i)
		if (item(i)->data(kUuidRole).toString() == uuid)
			return i;
	return -1;
}

void SceneStageList::setCards(const QVector<SceneCard> &cards)
{
	const QString current = currentItem() ? currentItem()->data(kUuidRole).toString() : QString();
	const bool hadFocus = hasFocus();
	m_cards = cards;
	// Reuse rows so the selection and keyboard position survive a refresh.
	while (count() > m_cards.size())
		delete takeItem(count() - 1);
	for (int i = 0; i < m_cards.size(); ++i) {
		const SceneCard &c = m_cards.at(i);
		QListWidgetItem *it = item(i);
		if (!it)
			it = new QListWidgetItem(this);
		it->setData(kUuidRole, c.uuid);
		it->setData(kCardIndexRole, i);
		it->setData(Qt::DisplayRole, c.name);
		it->setData(Qt::AccessibleTextRole, c.name);
		it->setData(Qt::AccessibleDescriptionRole, c.accessibleDescription());
		it->setToolTip(QStringLiteral("%1\n%2").arg(c.name, c.accessibleDescription()));
	}
	const int row = rowOf(current);
	if (row >= 0)
		setCurrentRow(row, QItemSelectionModel::ClearAndSelect);
	setFilter(m_filter);
	if (hadFocus)
		setFocus();
	viewport()->update();
}

void SceneStageList::setCardView(bool cards)
{
	m_cardView = cards;
	setViewMode(cards ? QListView::IconMode : QListView::ListMode);
	setFlow(cards ? QListView::LeftToRight : QListView::TopToBottom);
	setWrapping(cards);
	setSpacing(cards ? kCardSpacing : 0);
	setMovement(QListView::Static);
	setDragEnabled(false);
	setAccessibleDescription(cards ? QStringLiteral("Scene cards. Enter or double-click chooses a scene.")
				       : QStringLiteral("Scene list. Enter or double-click chooses a scene."));
	relayout();
}

void SceneStageList::setFilter(const QString &text)
{
	m_filter = text.trimmed();
	for (int i = 0; i < count(); ++i) {
		QListWidgetItem *it = item(i);
		it->setHidden(!m_filter.isEmpty() && !it->text().contains(m_filter, Qt::CaseInsensitive));
	}
	relayout();
}

int SceneStageList::visibleCount() const
{
	int n = 0;
	for (int i = 0; i < count(); ++i)
		if (!item(i)->isHidden())
			++n;
	return n;
}

int SceneStageList::cardHeight() const
{
	const QFontMetrics title(nameFont(font()));
	const QFontMetrics meta(smallFont(font()));
	// padding, title, summary, transition, badges, padding
	return 12 + title.height() + 5 + meta.height() + 3 + meta.height() + 9 + meta.height() + 4 + 13;
}

int SceneStageList::rowHeight() const
{
	const QFontMetrics title(nameFont(font()));
	return title.height() + 20;
}

void SceneStageList::relayout()
{
	const int visible = visibleCount();
	const int viewportWidth = std::max(1, width() - 2 * frameWidth());
	int height = 0;
	// List rows share one name column, as wide as the longest visible name.
	const QFontMetrics titleFm(nameFont(font()));
	m_nameColumn = 60;
	for (int i = 0; i < count(); ++i)
		if (!item(i)->isHidden())
			m_nameColumn = std::max(m_nameColumn, titleFm.horizontalAdvance(item(i)->text()) + 6);
	if (m_cardView) {
		const QFontMetrics fm(font());
		const int minWidth = std::max(232, fm.averageCharWidth() * 30);
		const int cols = std::max(1, (viewportWidth - kCardSpacing) / (minWidth + kCardSpacing));
		m_cardWidth = std::max(160, (viewportWidth - kCardSpacing) / cols - kCardSpacing);
		const int rows = (visible + cols - 1) / cols;
		height = rows > 0 ? kCardSpacing + rows * (cardHeight() + kCardSpacing) : 0;
	} else {
		height = visible * rowHeight();
	}
	setFixedHeight(height + 2 * frameWidth() + (visible > 0 ? 1 : 0));
	scheduleDelayedItemsLayout();
	viewport()->update();
}

void SceneStageList::resizeEvent(QResizeEvent *event)
{
	QListWidget::resizeEvent(event);
	if (event->size().width() != event->oldSize().width())
		relayout();
}

void SceneStageList::changeEvent(QEvent *event)
{
	QListWidget::changeEvent(event);
	if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)
		relayout();
}

} // namespace spindle::ui

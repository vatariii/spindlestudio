// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/chat/ChatView.hpp"

#include "chat/ChatAssets.hpp"
#include "chat/ImageCache.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QContextMenuEvent>
#include <QElapsedTimer>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollBar>
#include <QShowEvent>
#include <QToolButton>

#include <algorithm>
#include <iterator>

namespace spindle::ui {

using chat::ChatLine;
using Piece = ChatDelegate::Piece;

namespace {
constexpr int kPadX = 14;
constexpr int kPadY = 4;
constexpr int kGap = 4;
constexpr int kEmoteH = 24;
constexpr int kBadgeH = 18;
constexpr int kLineGap = 2;
constexpr int kMaxCached = 12000;
// Widths remembered per font; a font's table starts again beyond this.
constexpr int kMaxWidths = 8192;
// One pass of laying changed lines out again (a chat clear changes every line).
constexpr qint64 kRefreshBudgetNs = 6'000'000;
// A pointer that rests this long without moving stops holding new lines.
constexpr int kPointerIdleMs = 8000;

QColor withAlpha(QColor c, int a)
{
	c.setAlpha(a);
	return c;
}
} // namespace

// --- delegate ------------------------------------------------------------------

ChatDelegate::ChatDelegate(QListView *view, chat::ChatAssets *assets, QObject *parent)
	: QStyledItemDelegate(parent),
	  m_view(view),
	  m_assets(assets)
{
	setPrefs(m_prefs);
}

void ChatDelegate::setPrefs(const ChatViewPrefs &prefs)
{
	m_prefs = prefs;
	m_font = QFont(theme::fontFamily());
	m_font.setPixelSize(std::clamp(prefs.fontPx, 11, 22));
	m_bold = m_font;
	m_bold.setWeight(QFont::DemiBold);
	m_small = m_font;
	m_small.setPixelSize(std::max(10, m_font.pixelSize() - 2));
	clearCache();
}

ChatDelegate::FontMetricsCache &ChatDelegate::metricsFor(const QFont &font) const
{
	for (FontMetricsCache &m : m_widths)
		if (m.font == font)
			return m;
	if (m_widths.size() >= 12)
		m_widths.clear();
	FontMetricsCache m;
	m.font = font;
	m.height = QFontMetrics(font).height();
	m_widths.push_back(std::move(m));
	return m_widths.back();
}

int ChatDelegate::advance(const QFont &font, const QString &text) const
{
	FontMetricsCache &m = metricsFor(font);
	const auto it = m.widths.constFind(text);
	if (it != m.widths.constEnd())
		return *it;
	if (m.widths.size() >= kMaxWidths)
		m.widths.clear();
	const int w = QFontMetrics(font).horizontalAdvance(text);
	m.widths.insert(text, w);
	return w;
}

void ChatDelegate::addWords(Layout &out, const QString &text, const QFont &font, const QColor &color,
			    bool strike) const
{
	const int height = fontHeight(font);
	// Words keep their trailing space so wrapping happens between words.
	int start = 0;
	const int n = text.size();
	while (start < n) {
		int end = start;
		while (end < n && text.at(end) != QLatin1Char(' '))
			++end;
		while (end < n && text.at(end) == QLatin1Char(' '))
			++end;
		Piece p;
		p.kind = Piece::Kind::Text;
		p.text = text.mid(start, end - start);
		p.font = font;
		p.color = color;
		p.strike = strike;
		p.w = advance(font, p.text);
		p.h = height;
		out.pieces.push_back(p);
		start = end;
	}
}

void ChatDelegate::buildPieces(const ChatLine &line, Layout &out) const
{
	auto chipPiece = [&](const QString &text, const QColor &fg, const QColor &bg) {
		Piece p;
		p.kind = Piece::Kind::Chip;
		p.text = text;
		p.font = m_small;
		p.font.setWeight(QFont::DemiBold);
		p.color = fg;
		p.fill = bg;
		p.w = advance(p.font, text) + 10;
		p.h = fontHeight(p.font) + 2;
		out.pieces.push_back(p);
		Piece gap;
		gap.kind = Piece::Kind::Text;
		gap.text = QStringLiteral(" ");
		gap.font = m_font;
		gap.w = kGap;
		gap.h = 1;
		out.pieces.push_back(gap);
	};

	if (line.test)
		chipPiece(QStringLiteral("TEST"), theme::onAccent, theme::peach);
	if (m_prefs.timestamps)
		addWords(out, line.at.toString(QStringLiteral("HH:mm ")), m_small, theme::text2, false);

	if (line.type != ChatLine::Type::Message) {
		const QColor c = line.type == ChatLine::Type::Notice ? theme::lilac : theme::text1;
		QFont f = m_font;
		if (line.type == ChatLine::Type::System)
			f.setItalic(true);
		addWords(out, line.text, f, c, false);
		return;
	}

	// Badges
	if (m_assets) {
		for (const twitch::ChatBadge &b : line.badges) {
			const chat::BadgeInfo info = m_assets->badge(b.setId, b.id);
			if (info.url.isEmpty())
				continue;
			Piece p;
			p.kind = Piece::Kind::Image;
			p.url = info.url;
			p.text = info.title;
			p.w = kBadgeH;
			p.h = kBadgeH;
			out.pieces.push_back(p);
			Piece gap;
			gap.font = m_font;
			gap.text = QStringLiteral(" ");
			gap.w = 3;
			gap.h = 1;
			out.pieces.push_back(gap);
		}
	}

	// Name
	const QColor nameColor(chat::readableNameColor(line.color, line.login));
	addWords(out, line.name + (line.action ? QStringLiteral(" ") : QStringLiteral(": ")), m_bold, nameColor, false);

	if (line.deleted && !m_prefs.showDeleted) {
		QFont f = m_font;
		f.setItalic(true);
		addWords(out, QStringLiteral("Message deleted"), f, theme::text2, false);
		return;
	}

	const QColor textColor = line.deleted ? theme::text2 : (line.action ? nameColor : theme::text0);
	const bool strike = line.deleted;
	auto addEmote = [&](const QString &url, const QString &code) {
		chat::ImageCache *images = m_assets ? m_assets->images() : nullptr;
		if (!images || url.isEmpty() || !images->loadingEnabled() || images->isFailed(url)) {
			addWords(out, code, m_font, textColor, strike);
			return;
		}
		Piece p;
		p.kind = Piece::Kind::Image;
		p.url = url;
		p.text = code;
		const QPixmap pm = images->image(url, kEmoteH);
		if (!pm.isNull()) {
			const qreal dpr = pm.devicePixelRatio() > 0 ? pm.devicePixelRatio() : 1.0;
			p.h = std::min(kEmoteH, int(pm.height() / dpr));
			p.w = std::max(1, int(pm.width() / dpr * p.h / std::max(1.0, pm.height() / dpr)));
		} else {
			p.w = kEmoteH;
			p.h = kEmoteH;
			if (!out.awaiting.contains(url))
				out.awaiting.append(url);
		}
		out.pieces.push_back(p);
	};

	if (line.fragments.isEmpty()) {
		addWords(out, line.text, m_font, textColor, strike);
		return;
	}
	for (const twitch::ChatFragment &f : line.fragments) {
		switch (f.kind) {
		case twitch::ChatFragment::Kind::Emote:
			addEmote(chat::twitchEmoteUrl(f.emoteId, false), f.text);
			break;
		case twitch::ChatFragment::Kind::Mention: {
			addWords(out, f.text, m_bold, line.deleted ? theme::text2 : theme::lilac, strike);
			break;
		}
		case twitch::ChatFragment::Kind::Cheermote:
			addWords(out, f.text, m_bold, line.deleted ? theme::text2 : theme::gold, strike);
			break;
		case twitch::ChatFragment::Kind::Text: {
			// 7TV emotes are whole words inside text fragments.
			int start = 0;
			const QString &t = f.text;
			QString buffer;
			while (start < t.size()) {
				int end = start;
				while (end < t.size() && t.at(end) != QLatin1Char(' '))
					++end;
				const QString word = t.mid(start, end - start);
				const chat::ThirdPartyEmote *em = m_assets ? m_assets->sevenTvEmote(word) : nullptr;
				if (em) {
					if (!buffer.isEmpty()) {
						addWords(out, buffer, m_font, textColor, strike);
						buffer.clear();
					}
					addEmote(em->url, word);
				} else {
					buffer += word;
				}
				while (end < t.size() && t.at(end) == QLatin1Char(' ')) {
					buffer += QLatin1Char(' ');
					++end;
				}
				start = end;
			}
			if (!buffer.isEmpty())
				addWords(out, buffer, m_font, textColor, strike);
			break;
		}
		}
	}
}

void ChatDelegate::forgetBefore(quint64 seq) const
{
	for (auto it = m_cache.begin(); it != m_cache.end();)
		it = it.key() < seq ? m_cache.erase(it) : std::next(it);
}

void ChatDelegate::refresh(const ChatLine &line, int width) const
{
	m_cache.remove(line.seq);
	layoutFor(line, width);
}

bool ChatDelegate::staleFor(const Layout &l, const QSet<QString> &urls) const
{
	chat::ImageCache *images = m_assets ? m_assets->images() : nullptr;
	for (const QString &u : l.awaiting)
		if (urls.contains(u) || (images && images->isFailed(u)))
			return true;
	return false;
}

bool ChatDelegate::awaitsAny(const QSet<QString> &urls) const
{
	for (const Layout &l : m_cache)
		if (!l.awaiting.isEmpty() && staleFor(l, urls))
			return true;
	return false;
}

void ChatDelegate::forgetAwaiting(const QSet<QString> &urls) const
{
	for (auto it = m_cache.begin(); it != m_cache.end();)
		it = !it->awaiting.isEmpty() && staleFor(*it, urls) ? m_cache.erase(it) : std::next(it);
}

const ChatDelegate::Layout &ChatDelegate::layoutFor(const ChatLine &line, int width) const
{
	auto it = m_cache.find(line.seq);
	if (it != m_cache.end() && it->width == width)
		return *it;
	if (m_cache.size() > kMaxCached)
		m_cache.clear();

	Layout l;
	l.width = width;
	buildPieces(line, l);
	const int avail = std::max(60, width - 2 * kPadX);

	if (line.reply.isValid() && line.type == ChatLine::Type::Message) {
		const QFontMetrics fm(m_small);
		const QString text = QStringLiteral("↪ Replying to @%1: %2").arg(line.reply.parentUserName, line.reply.parentText);
		l.replyText = fm.elidedText(text, Qt::ElideRight, avail);
		l.replyHeight = fm.height() + 2;
	}

	// Greedy wrap. A word wider than the whole line is broken by characters.
	QVector<Piece> placed;
	placed.reserve(l.pieces.size());
	int x = 0;
	int y = kPadY + l.replyHeight;
	int lineStart = 0; // index into placed
	const int baseH = fontHeight(m_font);
	int lineH = baseH;
	auto finishLine = [&]() {
		for (int i = lineStart; i < placed.size(); ++i) {
			Piece &p = placed[i];
			p.rect.moveTop(y + (lineH - p.h) / 2);
		}
		y += lineH + kLineGap;
		x = 0;
		lineStart = placed.size();
		lineH = baseH;
	};
	for (Piece p : l.pieces) {
		if (p.kind == Piece::Kind::Text && p.w > avail) {
			// Break by characters.
			const QFontMetrics fm(p.font);
			QString rest = p.text;
			while (!rest.isEmpty()) {
				int take = 1;
				int w = fm.horizontalAdvance(rest.left(1));
				while (take < rest.size() && x + w + fm.horizontalAdvance(rest.at(take)) <= avail) {
					w += fm.horizontalAdvance(rest.at(take));
					++take;
				}
				if (x > 0 && x + w > avail) {
					finishLine();
					continue;
				}
				Piece part = p;
				part.text = rest.left(take);
				part.w = w;
				part.rect = QRect(kPadX + x, 0, w, part.h);
				placed.push_back(part);
				x += w;
				lineH = std::max(lineH, part.h);
				rest = rest.mid(take);
				if (!rest.isEmpty())
					finishLine();
			}
			continue;
		}
		// Trailing spaces may hang past the edge.
		int fitW = p.w;
		if (p.kind == Piece::Kind::Text && p.text.endsWith(QLatin1Char(' '))) {
			int end = p.text.size();
			while (end > 0 && p.text.at(end - 1) == QLatin1Char(' '))
				--end;
			fitW = advance(p.font, p.text.left(end));
		}
		if (x > 0 && x + fitW > avail)
			finishLine();
		p.rect = QRect(kPadX + x, 0, p.w, p.h);
		placed.push_back(p);
		x += p.w;
		lineH = std::max(lineH, p.h);
	}
	if (lineStart < placed.size() || placed.isEmpty())
		finishLine();
	l.pieces = placed;
	l.height = y - kLineGap + kPadY;
	return *m_cache.insert(line.seq, l);
}

QSize ChatDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const
{
	Q_UNUSED(option);
	const ChatLine *line = index.data(chat::ChatModel::LineRole).value<const ChatLine *>();
	const int width = m_view->viewport()->width();
	if (!line)
		return QSize(width, 20);
	return QSize(width, layoutFor(*line, width).height);
}

void ChatDelegate::paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
	const ChatLine *line = index.data(chat::ChatModel::LineRole).value<const ChatLine *>();
	if (!line)
		return;
	const Layout &l = layoutFor(*line, m_view->viewport()->width());
	const QRect r = option.rect;
	p->save();
	p->setRenderHint(QPainter::Antialiasing, true);
	p->setRenderHint(QPainter::SmoothPixmapTransform, true);

	// Background: selection, mention highlight, notice band.
	if (option.state & QStyle::State_Selected)
		p->fillRect(r, theme::bg3);
	else if (m_activeSeq != 0 && line->seq == m_activeSeq)
		p->fillRect(r, theme::bg2);
	else if (line->mentionsOwner)
		p->fillRect(r, withAlpha(theme::lilac, 28));
	else if (line->type == ChatLine::Type::Notice)
		p->fillRect(r, withAlpha(theme::lavender, 18));
	if (line->type == ChatLine::Type::Notice || line->mentionsOwner)
		p->fillRect(QRect(r.left(), r.top() + 2, 3, r.height() - 4), theme::lilac);
	if (line->test)
		p->fillRect(QRect(r.left(), r.top() + 2, 3, r.height() - 4), theme::peach);

	if (!l.replyText.isEmpty()) {
		p->setFont(m_small);
		p->setPen(theme::text2);
		p->drawText(QRect(r.left() + kPadX, r.top() + kPadY, r.width() - 2 * kPadX, l.replyHeight),
			    Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, l.replyText);
	}

	chat::ImageCache *images = m_assets ? m_assets->images() : nullptr;
	for (const Piece &piece : l.pieces) {
		const QRect pr = piece.rect.translated(r.left(), r.top());
		switch (piece.kind) {
		case Piece::Kind::Text: {
			QFont f = piece.font;
			f.setStrikeOut(piece.strike);
			p->setFont(f);
			p->setPen(piece.color);
			p->drawText(QRect(pr.left(), pr.top(), pr.width() + 8, pr.height()),
				    Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, piece.text);
			break;
		}
		case Piece::Kind::Chip: {
			QPainterPath path;
			path.addRoundedRect(QRectF(pr).adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
			p->fillPath(path, piece.fill);
			p->setFont(piece.font);
			p->setPen(piece.color);
			p->drawText(pr, Qt::AlignCenter, piece.text);
			break;
		}
		case Piece::Kind::Image: {
			const QPixmap pm = images ? images->image(piece.url, piece.h == kBadgeH ? kBadgeH : kEmoteH)
						  : QPixmap();
			if (!pm.isNull()) {
				p->drawPixmap(pr, pm);
			} else {
				QPainterPath path;
				path.addRoundedRect(QRectF(pr).adjusted(1, 1, -1, -1), 4, 4);
				p->fillPath(path, withAlpha(theme::bg4, 140));
			}
			break;
		}
		}
	}
	p->restore();
}

// --- view --------------------------------------------------------------------

ChatView::ChatView(chat::ChatModel *model, chat::ChatFilter *filter, chat::ChatAssets *assets, QWidget *parent)
	: QListView(parent),
	  m_model(model),
	  m_filter(filter),
	  m_delegate(new ChatDelegate(this, assets, this))
{
	setObjectName(QStringLiteral("ChatList"));
	setModel(filter);
	setItemDelegate(m_delegate);
	setUniformItemSizes(false);
	setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
	setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	setSelectionMode(QAbstractItemView::SingleSelection);
	setEditTriggers(QAbstractItemView::NoEditTriggers);
	// Single pass: line layouts are cached, and batched layout would let the
	// scroll range grow after "jump to latest" has already scrolled.
	setLayoutMode(QListView::SinglePass);
	setAccessibleName(QStringLiteral("Chat messages"));
	setAccessibleDescription(QStringLiteral("Arrow keys move between messages. R replies, T times the chatter out for "
						"10 minutes, Delete removes the message and the Menu key lists every "
						"action. Moderation always asks first."));
	verticalScrollBar()->setSingleStep(24);
	viewport()->setMouseTracking(true);
	buildQuickBar();
	m_pointerIdle.setSingleShot(true);
	m_pointerIdle.setInterval(kPointerIdleMs);
	connect(&m_pointerIdle, &QTimer::timeout, this, [this]() {
		if (!m_quickByPointer)
			return;
		if (m_quick->underMouse()) {
			m_pointerIdle.start();
			return;
		}
		hideQuickActions();
	});
	connect(verticalScrollBar(), &QAbstractSlider::valueChanged, this, [this]() { placeQuickBar(); });

	m_newButton = new QPushButton(this);
	m_newButton->setObjectName(QStringLiteral("ChatNewMessages"));
	m_newButton->setProperty("variant", QStringLiteral("primary"));
	m_newButton->setCursor(Qt::PointingHandCursor);
	m_newButton->hide();
	connect(m_newButton, &QPushButton::clicked, this, &ChatView::jumpToLatest);

	// Lines whose height may have changed (a delete, an emote picture that
	// arrived) are laid out again and the rows placed again, coalesced; until
	// then they keep their old layout, so painting matches the row geometry.
	// Every other line keeps its cached layout: laying out a full history
	// again held the UI for about 0.1 ms a line (S4-22).
	m_relayoutTimer.setSingleShot(true);
	m_relayoutTimer.setInterval(120);
	connect(&m_relayoutTimer, &QTimer::timeout, this, [this]() {
		m_delegate->forgetAwaiting(m_arrivedImages);
		m_arrivedImages.clear();
		refreshChanged();
	});
	m_refreshTimer.setSingleShot(true);
	m_refreshTimer.setInterval(0);
	connect(&m_refreshTimer, &QTimer::timeout, this, &ChatView::refreshChanged);
	if (assets) {
		connect(assets->images(), &chat::ImageCache::imageReady, this, [this](const QString &url) {
			if (m_delegate->awaitsAny({url})) {
				m_arrivedImages.insert(url);
				if (!m_relayoutTimer.isActive())
					m_relayoutTimer.start();
			} else {
				viewport()->update(); // a badge, or an emote laid out at its size already
			}
		});
		connect(assets, &chat::ChatAssets::assetsChanged, this, [this]() { relayout(); });
	}

	connect(verticalScrollBar(), &QAbstractSlider::actionTriggered, this,
		[this]() { QTimer::singleShot(0, this, &ChatView::userScrolled); });
	connect(m_filter, &QAbstractItemModel::rowsInserted, this, [this]() {
		if (m_follow)
			QTimer::singleShot(0, this, &ChatView::scrollToEnd);
	});
	connect(m_filter, &QAbstractItemModel::modelReset, this, [this]() {
		m_delegate->clearCache();
		QTimer::singleShot(0, this, &ChatView::scrollToEnd);
	});
	connect(m_filter, &QAbstractItemModel::layoutChanged, this, [this]() {
		if (m_follow)
			QTimer::singleShot(0, this, &ChatView::scrollToEnd);
	});
	connect(m_model, &chat::ChatModel::pendingChanged, this, [this](int n) {
		if (m_hoverHold && m_follow)
			m_newButton->setText(QStringLiteral("%1 new message%2 · held while you point ↓").arg(n).arg(n == 1 ? "" : "s"));
		else
			m_newButton->setText(n > 0 ? QStringLiteral("%1 new message%2 ↓").arg(n).arg(n == 1 ? "" : "s")
						   : QStringLiteral("Chat paused · Jump to latest ↓"));
		m_newButton->adjustSize();
		placeNewButton();
	});
	// The model drops its oldest lines in steps; their layouts go with them, so
	// the cache follows the history size rather than everything ever shown.
	connect(m_model, &QAbstractItemModel::rowsRemoved, this, [this]() {
		if (const chat::ChatLine *oldest = m_model->lineAt(0))
			m_delegate->forgetBefore(oldest->seq);
		else
			m_delegate->clearCache();
	});
	connect(m_model, &QAbstractItemModel::dataChanged, this, [this](const QModelIndex &first, const QModelIndex &last) {
		// A deleted line changes its text (and height): only those lines are
		// laid out again.
		for (int row = std::max(0, first.row()); row <= last.row(); ++row)
			if (const chat::ChatLine *line = m_model->lineAt(row))
				m_changedLines.insert(line->seq);
		if (!m_relayoutTimer.isActive())
			m_relayoutTimer.start();
	});
}

const chat::ChatLine *ChatView::lineAtIndex(const QModelIndex &proxyIndex) const
{
	if (!proxyIndex.isValid())
		return nullptr;
	return m_model->lineAt(m_filter->mapToSource(proxyIndex).row());
}

void ChatView::setPrefs(const ChatViewPrefs &prefs)
{
	m_delegate->setPrefs(prefs);
	relayout();
}

void ChatView::refreshChanged()
{
	// Newest first: what the list shows at the bottom is current soonest. Lines
	// not reached yet keep their old layout, so rows and painting agree.
	QElapsedTimer clock;
	clock.start();
	const int width = viewport()->width();
	for (int row = m_model->rowCount() - 1; row >= 0 && !m_changedLines.isEmpty(); --row) {
		const chat::ChatLine *line = m_model->lineAt(row);
		if (!line || !m_changedLines.remove(line->seq))
			continue;
		m_delegate->refresh(*line, width);
		if (clock.nsecsElapsed() > kRefreshBudgetNs && !m_changedLines.isEmpty()) {
			scheduleDelayedItemsLayout();
			m_refreshTimer.start();
			return;
		}
	}
	m_changedLines.clear(); // any left were trimmed from the history meanwhile
	const bool atEnd = m_follow;
	scheduleDelayedItemsLayout();
	if (atEnd)
		QTimer::singleShot(0, this, &ChatView::scrollToEnd);
}

void ChatView::relayout()
{
	m_delegate->clearCache();
	scheduleDelayedItemsLayout();
	if (m_follow)
		QTimer::singleShot(0, this, &ChatView::scrollToEnd);
}

void ChatView::scrollToEnd()
{
	if (!m_follow)
		return;
	scrollToBottom();
}

void ChatView::jumpToLatest()
{
	m_follow = true;
	m_hoverHold = false;
	m_model->setPaused(false);
	m_newButton->hide();
	QTimer::singleShot(0, this, [this]() { scrollToBottom(); });
}

void ChatView::userScrolled()
{
	QScrollBar *sb = verticalScrollBar();
	const bool atEnd = sb->value() >= sb->maximum() - 6;
	if (atEnd && !m_follow) {
		jumpToLatest();
	} else if (!atEnd && m_follow) {
		m_follow = false;
		// Scrolling away takes over a pointer hold: the list stays paused.
		m_hoverHold = false;
		m_model->setPaused(true);
		m_newButton->setText(QStringLiteral("Chat paused · Jump to latest ↓"));
		m_newButton->adjustSize();
		m_newButton->show();
		placeNewButton();
	}
}

void ChatView::placeNewButton()
{
	if (m_follow && !(m_hoverHold && m_model->pendingCount() > 0)) {
		m_newButton->hide();
		return;
	}
	m_newButton->adjustSize();
	const QRect vp = viewport()->geometry();
	m_newButton->move(vp.left() + (vp.width() - m_newButton->width()) / 2,
			  vp.bottom() - m_newButton->height() - 10);
	m_newButton->show();
	m_newButton->raise();
}

void ChatView::resizeEvent(QResizeEvent *event)
{
	QListView::resizeEvent(event);
	if (viewport()->width() != m_lastWidth) {
		m_lastWidth = viewport()->width();
		relayout();
	}
	placeNewButton();
}

void ChatView::contextMenuEvent(QContextMenuEvent *event)
{
	const QModelIndex idx = indexAt(event->pos());
	const chat::ChatLine *line = lineAtIndex(idx);
	if (!line)
		return;
	setCurrentIndex(idx);
	emit contextMenuForLine(*line, event->globalPos());
}

void ChatView::keyPressEvent(QKeyEvent *event)
{
	if (event->key() == Qt::Key_End) {
		jumpToLatest();
		return;
	}
	const Qt::KeyboardModifiers mods = event->modifiers() & ~Qt::KeypadModifier;
	const int key = event->key();
	if (mods == Qt::NoModifier && (key == Qt::Key_R || key == Qt::Key_T || key == Qt::Key_Delete)) {
		// Quick actions for the current message. An action the line does not
		// allow does nothing, but the bar shows why.
		const QModelIndex current = currentIndex();
		const chat::ChatLine *line = lineAtIndex(current);
		if (line && line->type == ChatLine::Type::Message) {
			showQuickActions(current, false);
			const ChatQuickActions a = actionsFor(*line);
			QString action;
			if (key == Qt::Key_R && a.reply && a.replyEnabled)
				action = QStringLiteral("reply");
			else if (key == Qt::Key_T && a.moderate && a.timeoutEnabled)
				action = QStringLiteral("timeout");
			else if (key == Qt::Key_Delete && a.moderate && a.deleteEnabled)
				action = QStringLiteral("delete");
			if (!action.isEmpty()) {
				const ChatLine copy = *line;
				emit quickAction(copy, action);
			}
		}
		event->accept();
		return;
	}
	if (event->key() == Qt::Key_Menu || (event->key() == Qt::Key_F10 && event->modifiers() & Qt::ShiftModifier)) {
		if (const chat::ChatLine *line = lineAtIndex(currentIndex()))
			emit contextMenuForLine(*line, viewport()->mapToGlobal(visualRect(currentIndex()).bottomLeft()));
		return;
	}
	QListView::keyPressEvent(event);
	if (event->key() == Qt::Key_Up || event->key() == Qt::Key_PageUp || event->key() == Qt::Key_Home)
		QTimer::singleShot(0, this, &ChatView::userScrolled);
}

// --- quick actions -------------------------------------------------------------

void ChatView::buildQuickBar()
{
	m_quick = new QFrame(viewport());
	m_quick->setObjectName(QStringLiteral("ChatQuickActions"));
	m_quick->setAccessibleName(QStringLiteral("Message actions"));
	m_quick->setStyleSheet(QStringLiteral("QFrame#ChatQuickActions { background: %1; border: 1px solid %2; "
					      "border-radius: 7px; }"
					      "QFrame#ChatQuickActions QToolButton { background: transparent; border: none; "
					      "border-radius: 5px; padding: 0; }"
					      "QFrame#ChatQuickActions QToolButton:hover { background: %3; }"
					      "QFrame#ChatQuickActions QToolButton:pressed { background: %2; }")
				       .arg(theme::bg3.name(), theme::bg4.name(), theme::line.name()));
	auto *lay = new QHBoxLayout(m_quick);
	lay->setContentsMargins(3, 3, 3, 3);
	lay->setSpacing(2);
	auto make = [&](const QString &iconName, const QString &objectName) {
		auto *b = new QToolButton(m_quick);
		b->setObjectName(objectName);
		b->setIcon(icon(iconName, theme::text0));
		b->setIconSize(QSize(16, 16));
		b->setFixedSize(30, 26);
		b->setFocusPolicy(Qt::NoFocus);
		b->setCursor(Qt::PointingHandCursor);
		lay->addWidget(b);
		return b;
	};
	m_qReply = make(QStringLiteral("reply"), QStringLiteral("ChatQuickReply"));
	m_qDelete = make(QStringLiteral("trash"), QStringLiteral("ChatQuickDelete"));
	m_qTimeout = make(QStringLiteral("timeout"), QStringLiteral("ChatQuickTimeout"));
	m_qMore = make(QStringLiteral("more"), QStringLiteral("ChatQuickMore"));
	m_qMore->setToolTip(QStringLiteral("More actions (Menu key)"));
	connect(m_qReply, &QToolButton::clicked, this, [this]() { triggerQuick(QStringLiteral("reply")); });
	connect(m_qDelete, &QToolButton::clicked, this, [this]() { triggerQuick(QStringLiteral("delete")); });
	connect(m_qTimeout, &QToolButton::clicked, this, [this]() { triggerQuick(QStringLiteral("timeout")); });
	connect(m_qMore, &QToolButton::clicked, this, [this]() {
		const chat::ChatLine *line = quickActionLine();
		if (!line)
			return;
		const ChatLine copy = *line;
		emit contextMenuForLine(copy, m_qMore->mapToGlobal(QPoint(0, m_qMore->height())));
	});
	m_quick->hide();
}

void ChatView::setQuickActionPolicy(ChatQuickPolicy policy)
{
	m_policy = std::move(policy);
	if (const chat::ChatLine *line = quickActionLine()) {
		refreshQuickButtons(*line);
		placeQuickBar();
	}
}

ChatQuickActions ChatView::actionsFor(const chat::ChatLine &line) const
{
	if (!m_policy || line.type != ChatLine::Type::Message)
		return {};
	return m_policy(line);
}

QToolButton *ChatView::quickButton(const QString &action) const
{
	if (action == QLatin1String("reply"))
		return m_qReply;
	if (action == QLatin1String("delete"))
		return m_qDelete;
	if (action == QLatin1String("timeout"))
		return m_qTimeout;
	if (action == QLatin1String("more"))
		return m_qMore;
	return nullptr;
}

const chat::ChatLine *ChatView::quickActionLine() const
{
	return m_quickIndex.isValid() ? lineAtIndex(m_quickIndex) : nullptr;
}

void ChatView::refreshQuickButtons(const chat::ChatLine &line)
{
	const ChatQuickActions a = actionsFor(line);
	auto set = [&](QToolButton *b, bool shown, bool enabled, const QString &tip, const QString &name) {
		b->setVisible(shown);
		b->setEnabled(enabled);
		b->setToolTip(enabled || a.why.isEmpty() ? tip : a.why);
		b->setAccessibleName(name);
		b->setAccessibleDescription(enabled ? QString() : a.why);
	};
	set(m_qReply, a.reply, a.replyEnabled, QStringLiteral("Reply (R)"), QStringLiteral("Reply to %1").arg(line.name));
	set(m_qDelete, a.moderate, a.deleteEnabled, QStringLiteral("Delete message… (Delete)"),
	    QStringLiteral("Delete the message from %1").arg(line.name));
	set(m_qTimeout, a.moderate, a.timeoutEnabled, QStringLiteral("Time out for 10 minutes… (T)"),
	    QStringLiteral("Time out %1 for 10 minutes").arg(line.name));
	m_qMore->setAccessibleName(QStringLiteral("More actions for the message from %1").arg(line.name));
	m_quick->adjustSize();
}

void ChatView::showQuickActions(const QModelIndex &proxyIndex, bool byPointer)
{
	const chat::ChatLine *line = lineAtIndex(proxyIndex);
	if (!line || line->type != ChatLine::Type::Message) {
		hideQuickActions();
		return;
	}
	m_quickIndex = proxyIndex;
	m_quickByPointer = byPointer;
	refreshQuickButtons(*line);
	if (m_delegate->activeSeqValue() != line->seq) {
		m_delegate->setActiveSeq(line->seq);
		viewport()->update();
	}
	placeQuickBar();
	if (byPointer) {
		m_pointerIdle.start();
		setHoverHold(m_quick->isVisible());
	} else {
		m_pointerIdle.stop();
		releaseHoverHold();
	}
}

void ChatView::hideQuickActions()
{
	m_quickIndex = QPersistentModelIndex();
	m_quickByPointer = false;
	m_pointerIdle.stop();
	if (m_quick)
		m_quick->hide();
	if (m_delegate->activeSeqValue() != 0) {
		m_delegate->setActiveSeq(0);
		viewport()->update();
	}
	releaseHoverHold();
}

void ChatView::placeQuickBar()
{
	if (!m_quick)
		return;
	if (!m_quickIndex.isValid()) {
		if (m_quick->isVisible() || m_hoverHold || m_delegate->activeSeqValue() != 0)
			hideQuickActions();
		return;
	}
	const QRect r = visualRect(m_quickIndex);
	const QRect vp = viewport()->rect();
	const QRect shown = r & vp;
	const QSize s = m_quick->sizeHint();
	// A row that has scrolled (nearly) out of sight keeps its actions, hidden,
	// until it is back.
	if (!r.isValid() || shown.height() < std::min(r.height(), 16) || vp.width() < s.width() + 24) {
		m_quick->hide();
		return;
	}
	const int x = std::max(0, r.right() - s.width() - 10);
	int y = r.top() + (r.height() >= s.height() + 4 ? 2 : (r.height() - s.height()) / 2);
	y = std::clamp(y, 0, std::max(0, vp.height() - s.height()));
	m_quick->setGeometry(x, y, s.width(), s.height());
	m_quick->show();
	m_quick->raise();
}

void ChatView::triggerQuick(const QString &action)
{
	const chat::ChatLine *line = quickActionLine();
	if (!line)
		return;
	const ChatQuickActions a = actionsFor(*line);
	const bool allowed = (action == QLatin1String("reply") && a.reply && a.replyEnabled) ||
			     (action == QLatin1String("delete") && a.moderate && a.deleteEnabled) ||
			     (action == QLatin1String("timeout") && a.moderate && a.timeoutEnabled);
	if (!allowed)
		return;
	const ChatLine copy = *line;
	emit quickAction(copy, action);
}

void ChatView::setHoverHold(bool hold)
{
	if (!hold) {
		releaseHoverHold();
		return;
	}
	// Only a following list holds; a list scrolled up is paused already.
	if (m_hoverHold || !m_follow || m_model->isPaused())
		return;
	m_hoverHold = true;
	m_model->setPaused(true);
}

void ChatView::releaseHoverHold()
{
	if (!m_hoverHold)
		return;
	m_hoverHold = false;
	if (m_follow) {
		m_model->setPaused(false);
		placeNewButton();
		QTimer::singleShot(0, this, &ChatView::scrollToEnd);
	}
}

void ChatView::mouseMoveEvent(QMouseEvent *event)
{
	QListView::mouseMoveEvent(event);
	if (event->buttons() != Qt::NoButton)
		return;
	const QModelIndex idx = indexAt(event->position().toPoint());
	if (!idx.isValid()) {
		if (m_quickByPointer)
			hideQuickActions();
		return;
	}
	if (!m_quickByPointer || idx != QModelIndex(m_quickIndex)) {
		showQuickActions(idx, true);
		return;
	}
	m_pointerIdle.start();
	setHoverHold(m_quick->isVisible());
}

bool ChatView::viewportEvent(QEvent *event)
{
	if (event->type() == QEvent::Leave && m_quickByPointer) {
		// The pointer left the list (moving onto the action bar is not leaving).
		if (hasFocus() && currentIndex().isValid())
			showQuickActions(currentIndex(), false);
		else
			hideQuickActions();
	}
	return QListView::viewportEvent(event);
}

void ChatView::focusInEvent(QFocusEvent *event)
{
	QListView::focusInEvent(event);
	if (!m_quickByPointer && currentIndex().isValid())
		showQuickActions(currentIndex(), false);
}

void ChatView::focusOutEvent(QFocusEvent *event)
{
	QListView::focusOutEvent(event);
	// The context menu takes focus for a moment; the actions stay for it.
	if (!m_quickByPointer && event->reason() != Qt::PopupFocusReason)
		hideQuickActions();
}

void ChatView::currentChanged(const QModelIndex &current, const QModelIndex &previous)
{
	QListView::currentChanged(current, previous);
	if (!hasFocus())
		return;
	const bool pointer = m_quickByPointer && current == QModelIndex(m_quickIndex);
	showQuickActions(current, pointer);
}

void ChatView::updateGeometries()
{
	QListView::updateGeometries();
	placeQuickBar();
}

void ChatView::showEvent(QShowEvent *event)
{
	QListView::showEvent(event);
	if (m_follow)
		QTimer::singleShot(0, this, &ChatView::scrollToEnd);
}

void ChatView::hideEvent(QHideEvent *event)
{
	QListView::hideEvent(event);
	hideQuickActions();
	// S4-08: the chat model is shared by the Chat page and the Broadcast dock.
	// A view that is put away while scrolled up must not keep the model
	// paused, or the other view stops receiving lines with no sign of it.
	// Coming back shows the latest lines. (A minimised window hides every
	// view at once, so that case keeps its place.)
	if (!event->spontaneous() && !m_follow) {
		m_follow = true;
		m_model->setPaused(false);
		m_newButton->hide();
	}
}

} // namespace spindle::ui

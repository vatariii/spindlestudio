// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/chat/ChatView.hpp"

#include "chat/ChatAssets.hpp"
#include "chat/ImageCache.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QContextMenuEvent>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollBar>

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
	m_cache.clear();
}

void ChatDelegate::addWords(Layout &out, const QString &text, const QFont &font, const QColor &color,
			    bool strike) const
{
	const QFontMetrics fm(font);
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
		p.w = fm.horizontalAdvance(p.text);
		p.h = fm.height();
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
		const QFontMetrics fm(p.font);
		p.w = fm.horizontalAdvance(text) + 10;
		p.h = fm.height() + 2;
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
	int lineH = QFontMetrics(m_font).height();
	auto finishLine = [&]() {
		for (int i = lineStart; i < placed.size(); ++i) {
			Piece &p = placed[i];
			p.rect.moveTop(y + (lineH - p.h) / 2);
		}
		y += lineH + kLineGap;
		x = 0;
		lineStart = placed.size();
		lineH = QFontMetrics(m_font).height();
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
			fitW = QFontMetrics(p.font).horizontalAdvance(p.text.left(end));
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
	verticalScrollBar()->setSingleStep(24);

	m_newButton = new QPushButton(this);
	m_newButton->setObjectName(QStringLiteral("ChatNewMessages"));
	m_newButton->setProperty("variant", QStringLiteral("primary"));
	m_newButton->setCursor(Qt::PointingHandCursor);
	m_newButton->hide();
	connect(m_newButton, &QPushButton::clicked, this, &ChatView::jumpToLatest);

	m_relayoutTimer.setSingleShot(true);
	m_relayoutTimer.setInterval(120);
	connect(&m_relayoutTimer, &QTimer::timeout, this, [this]() {
		m_delegate->clearCache();
		const bool atEnd = m_follow;
		scheduleDelayedItemsLayout();
		if (atEnd)
			QTimer::singleShot(0, this, &ChatView::scrollToEnd);
	});
	if (assets) {
		connect(assets->images(), &chat::ImageCache::imageReady, this, [this]() {
			if (!m_relayoutTimer.isActive())
				m_relayoutTimer.start();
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
	connect(m_model, &QAbstractItemModel::dataChanged, this, [this]() {
		// A deleted line changes its text (and height). Coalesced.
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
		m_model->setPaused(true);
		m_newButton->setText(QStringLiteral("Chat paused · Jump to latest ↓"));
		m_newButton->adjustSize();
		m_newButton->show();
		placeNewButton();
	}
}

void ChatView::placeNewButton()
{
	if (m_follow) {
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
	if (event->key() == Qt::Key_Menu || (event->key() == Qt::Key_F10 && event->modifiers() & Qt::ShiftModifier)) {
		if (const chat::ChatLine *line = lineAtIndex(currentIndex()))
			emit contextMenuForLine(*line, viewport()->mapToGlobal(visualRect(currentIndex()).bottomLeft()));
		return;
	}
	QListView::keyPressEvent(event);
	if (event->key() == Qt::Key_Up || event->key() == Qt::Key_PageUp || event->key() == Qt::Key_Home)
		QTimer::singleShot(0, this, &ChatView::userScrolled);
}

} // namespace spindle::ui

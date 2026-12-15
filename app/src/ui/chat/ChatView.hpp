// SPDX-License-Identifier: GPL-2.0-or-later
//
// Chat list: paints each line itself from plain text and images (badges,
// Twitch and 7TV emotes). No HTML or rich text is involved anywhere, so
// nothing a chatter types can change how it is shown.
//
// Follows new lines while the list is at the bottom; scrolling up pauses
// (new lines wait in the model) and a "new messages" button brings the view
// back and resumes.
#pragma once

#include "chat/ChatModel.hpp"

#include <QHash>
#include <QListView>
#include <QStyledItemDelegate>
#include <QTimer>

class QPushButton;

namespace spindle::chat {
class ChatAssets;
}

namespace spindle::ui {

struct ChatViewPrefs {
	bool timestamps = true;
	bool showDeleted = false; // show a deleted message's text (struck through)
	int fontPx = 13;
};

class ChatDelegate final : public QStyledItemDelegate {
	Q_OBJECT

public:
	ChatDelegate(QListView *view, chat::ChatAssets *assets, QObject *parent = nullptr);
	void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
	QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;
	void setPrefs(const ChatViewPrefs &prefs);
	const ChatViewPrefs &prefs() const { return m_prefs; }
	void clearCache() const { m_cache.clear(); }
	// Drops the layouts of lines older than seq (the model trimmed them).
	void forgetBefore(quint64 seq) const;
	int cachedLayouts() const { return int(m_cache.size()); }

	struct Piece {
		enum class Kind { Text, Image, Chip };
		Kind kind = Kind::Text;
		QString text;
		QString url;
		QFont font;
		QColor color;
		QColor fill;
		bool strike = false;
		int w = 0;
		int h = 0;
		QRect rect; // placed
	};
	struct Layout {
		int width = 0;
		int height = 0;
		QVector<Piece> pieces;
		QString replyText; // elided, drawn above
		int replyHeight = 0;
	};

private:
	const Layout &layoutFor(const chat::ChatLine &line, int width) const;
	void buildPieces(const chat::ChatLine &line, Layout &out) const;
	void addWords(Layout &out, const QString &text, const QFont &font, const QColor &color, bool strike) const;

	QListView *m_view;
	chat::ChatAssets *m_assets;
	ChatViewPrefs m_prefs;
	QFont m_font;
	QFont m_bold;
	QFont m_small;
	mutable QHash<quint64, Layout> m_cache;
};

class ChatView final : public QListView {
	Q_OBJECT

public:
	ChatView(chat::ChatModel *model, chat::ChatFilter *filter, chat::ChatAssets *assets, QWidget *parent = nullptr);

	ChatDelegate *chatDelegate() const { return m_delegate; }
	const chat::ChatLine *lineAtIndex(const QModelIndex &proxyIndex) const;
	void setPrefs(const ChatViewPrefs &prefs);
	void jumpToLatest();
	bool isFollowing() const { return m_follow; }
	void relayout();

signals:
	void contextMenuForLine(const spindle::chat::ChatLine &line, const QPoint &globalPos);

protected:
	void resizeEvent(QResizeEvent *event) override;
	void contextMenuEvent(QContextMenuEvent *event) override;
	void keyPressEvent(QKeyEvent *event) override;

private:
	void userScrolled();
	void placeNewButton();
	void scrollToEnd();

	chat::ChatModel *m_model;
	chat::ChatFilter *m_filter;
	ChatDelegate *m_delegate;
	QPushButton *m_newButton;
	QTimer m_relayoutTimer;
	bool m_follow = true;
	int m_lastWidth = 0;
};

} // namespace spindle::ui

// SPDX-License-Identifier: GPL-2.0-or-later
//
// Chat list: paints each line itself from plain text and images (badges,
// Twitch and 7TV emotes). No HTML or rich text is involved anywhere, so
// nothing a chatter types can change how it is shown.
//
// Follows new lines while the list is at the bottom; scrolling up pauses
// (new lines wait in the model) and a "new messages" button brings the view
// back and resumes.
//
// Quick actions: pointing at a message (or moving to it with the arrow keys)
// shows Reply, Delete and Time out beside it, with R, Delete and T as the
// keyboard equivalents and the Menu key for every action. The page decides
// which actions a line allows and asks before any moderation. While the
// pointer rests on a message the list holds new lines back, so the message
// cannot slide away from under the pointer; the hold ends when the pointer
// leaves or stops moving for a few seconds.
#pragma once

#include "chat/ChatModel.hpp"

#include <QHash>
#include <QListView>
#include <QPersistentModelIndex>
#include <QSet>
#include <QStringList>
#include <QStyledItemDelegate>
#include <QTimer>

#include <functional>
#include <vector>

class QFrame;
class QPushButton;
class QToolButton;

namespace spindle::chat {
class ChatAssets;
}

namespace spindle::ui {

struct ChatViewPrefs {
	bool timestamps = true;
	bool showDeleted = false; // show a deleted message's text (struck through)
	int fontPx = 13;
};

// What a line allows. "Shown" follows the account (a composer to reply with,
// moderator rights); "enabled" follows the line (test, deleted, own message,
// the broadcaster). why explains a disabled action.
struct ChatQuickActions {
	bool reply = false;
	bool replyEnabled = false;
	bool moderate = false;
	bool deleteEnabled = false;
	bool timeoutEnabled = false;
	QString why;
};
using ChatQuickPolicy = std::function<ChatQuickActions(const chat::ChatLine &)>;

class ChatDelegate final : public QStyledItemDelegate {
	Q_OBJECT

public:
	ChatDelegate(QListView *view, chat::ChatAssets *assets, QObject *parent = nullptr);
	void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
	QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;
	void setPrefs(const ChatViewPrefs &prefs);
	const ChatViewPrefs &prefs() const { return m_prefs; }
	void clearCache() const
	{
		m_cache.clear();
		m_widths.clear();
	}
	// The line the quick actions are shown for gets a hover band.
	void setActiveSeq(quint64 seq) { m_activeSeq = seq; }
	quint64 activeSeqValue() const { return m_activeSeq; }
	// Drops the layouts of lines older than seq (the model trimmed them).
	void forgetBefore(quint64 seq) const;
	// Lays this line out again now (its text changed), replacing its layout.
	void refresh(const chat::ChatLine &line, int width) const;
	// Whether a cached layout was made before one of these emote pictures
	// arrived, or waits for one that has failed since (drawn as its code now):
	// such lines may change width and height.
	bool awaitsAny(const QSet<QString> &urls) const;
	// Drops exactly those layouts.
	void forgetAwaiting(const QSet<QString> &urls) const;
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
		// Emote pictures not loaded yet when the line was laid out: drawn at a
		// placeholder size until they arrive. Badges are always kBadgeH square,
		// so their arrival only needs a repaint.
		QStringList awaiting;
	};

private:
	const Layout &layoutFor(const chat::ChatLine &line, int width) const;
	bool staleFor(const Layout &l, const QSet<QString> &urls) const;
	void buildPieces(const chat::ChatLine &line, Layout &out) const;
	void addWords(Layout &out, const QString &text, const QFont &font, const QColor &color, bool strike) const;
	// Word widths and line heights per font, measured once: names, common
	// words, "Message deleted" and the time recur on most lines.
	struct FontMetricsCache {
		QFont font;
		int height = 0;
		QHash<QString, int> widths;
	};
	FontMetricsCache &metricsFor(const QFont &font) const;
	int advance(const QFont &font, const QString &text) const;
	int fontHeight(const QFont &font) const { return metricsFor(font).height; }

	QListView *m_view;
	chat::ChatAssets *m_assets;
	ChatViewPrefs m_prefs;
	QFont m_font;
	QFont m_bold;
	QFont m_small;
	mutable QHash<quint64, Layout> m_cache;
	mutable std::vector<FontMetricsCache> m_widths;
	quint64 m_activeSeq = 0;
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

	// Quick timeout length, the one Twitch's own chat uses.
	static constexpr int kQuickTimeoutSeconds = 600;
	void setQuickActionPolicy(ChatQuickPolicy policy);
	ChatQuickPolicy quickActionPolicy() const { return m_policy; }
	// Shows the quick actions beside a row: byPointer for the row under the
	// pointer (holds new lines back), otherwise the keyboard's current row.
	void showQuickActions(const QModelIndex &proxyIndex, bool byPointer);
	void hideQuickActions();
	// QA and accessibility checks.
	QFrame *quickActionBar() const { return m_quick; }
	QToolButton *quickButton(const QString &action) const;
	const chat::ChatLine *quickActionLine() const;
	bool isHoldingForPointer() const { return m_hoverHold; }

signals:
	void contextMenuForLine(const spindle::chat::ChatLine &line, const QPoint &globalPos);
	// action: "reply", "delete" or "timeout". The line is a copy, so it stays
	// valid while the page asks for confirmation.
	void quickAction(const spindle::chat::ChatLine &line, const QString &action);

protected:
	void resizeEvent(QResizeEvent *event) override;
	void contextMenuEvent(QContextMenuEvent *event) override;
	void keyPressEvent(QKeyEvent *event) override;
	void mouseMoveEvent(QMouseEvent *event) override;
	bool viewportEvent(QEvent *event) override;
	void focusInEvent(QFocusEvent *event) override;
	void focusOutEvent(QFocusEvent *event) override;
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;
	void currentChanged(const QModelIndex &current, const QModelIndex &previous) override;
	void updateGeometries() override;

private:
	void userScrolled();
	void placeNewButton();
	void scrollToEnd();
	// Lays changed lines out again, newest first, a few milliseconds per pass.
	void refreshChanged();
	void buildQuickBar();
	void placeQuickBar();
	void refreshQuickButtons(const chat::ChatLine &line);
	void triggerQuick(const QString &action);
	void setHoverHold(bool hold);
	void releaseHoverHold();
	ChatQuickActions actionsFor(const chat::ChatLine &line) const;

	chat::ChatModel *m_model;
	chat::ChatFilter *m_filter;
	ChatDelegate *m_delegate;
	QPushButton *m_newButton;
	QTimer m_relayoutTimer;
	QSet<quint64> m_changedLines;  // laid out again from when m_relayoutTimer fires
	QTimer m_refreshTimer;         // the next pass of refreshChanged()
	QSet<QString> m_arrivedImages; // emote pictures that arrived meanwhile
	bool m_follow = true;
	int m_lastWidth = 0;

	ChatQuickPolicy m_policy;
	QFrame *m_quick = nullptr;
	QToolButton *m_qReply = nullptr;
	QToolButton *m_qDelete = nullptr;
	QToolButton *m_qTimeout = nullptr;
	QToolButton *m_qMore = nullptr;
	QPersistentModelIndex m_quickIndex;
	bool m_quickByPointer = false;
	bool m_hoverHold = false; // this view paused the model for the pointer
	QTimer m_pointerIdle;
};

} // namespace spindle::ui

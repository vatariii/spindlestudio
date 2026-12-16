// SPDX-License-Identifier: GPL-2.0-or-later
//
// Chat workspace: the channel's chat from the one EventSub connection,
// search and quick filters, pause / jump to latest, a deliberate composer
// (send as yourself or as the bot account; the first message of a session
// asks first) and confirmed moderation (delete, time out, ban). Test lines
// are marked TEST and cannot be moderated or replied to. Quick actions beside
// a message (and R, T, Delete on the keyboard) go through the same checks and
// the same confirmations as the message menu.
#pragma once

#include <QPointer>
#include <QString>
#include <QTimer>
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QToolButton;

namespace spindle::chat {
class ChatService;
class ChatFilter;
struct ChatLine;
}

namespace spindle::ui {

class ChatView;
struct ChatQuickActions;

class ChatPage final : public QWidget {
	Q_OBJECT

public:
	// compact: the Broadcast dock version (no search row, smaller composer).
	ChatPage(chat::ChatService *service, bool compact, QWidget *parent = nullptr);

	ChatView *view() const { return m_view; }
	// QA: the same path as the test menu.
	void addTestMessage(const QString &kind);
	// What the current account may do with a line (quick actions and menu).
	ChatQuickActions quickActionsFor(const chat::ChatLine &line) const;
	// Shows only this viewer's messages, with a chip that clears it ("" clears).
	void showViewer(const QString &login, const QString &displayName);
	QString viewerFilter() const;

	// A reply target is set (the reply bar shows). For QA.
	bool replying() const { return !m_replyTo.isEmpty(); }

signals:
	void openConnectionsRequested();
	void openChatRequested();

private:
	void refreshState();
	void refreshComposer();
	void send();
	void showLineMenu(const chat::ChatLine &line, const QPoint &globalPos);
	void moderate(const chat::ChatLine &line, const QString &action, int seconds);
	void setReply(const QString &messageId, const QString &userName);
	void setStatus(const QString &text, const QString &tone);
	void applyPrefsToView();
	QToolButton *makeSettingsButton();

	chat::ChatService *m_service;
	chat::ChatFilter *m_filter;
	bool m_compact;
	ChatView *m_view;
	QLabel *m_stateChip = nullptr;
	QLineEdit *m_search = nullptr;
	QPushButton *m_viewerChip = nullptr;
	QComboBox *m_mode = nullptr;
	QWidget *m_empty;
	QLabel *m_emptyText;
	QPushButton *m_emptyAction;
	QWidget *m_replyBar;
	QLabel *m_replyText;
	QString m_replyTo;
	QComboBox *m_sendAs;
	QLineEdit *m_input;
	QLabel *m_counter;
	QPushButton *m_send;
	QLabel *m_status;
	bool m_sending = false;
	// One countdown tick during a send cooldown, however often the composer
	// is refreshed (UIB-4).
	QTimer *m_cooldownTick = nullptr;
};

} // namespace spindle::ui

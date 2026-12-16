// SPDX-License-Identifier: GPL-2.0-or-later
//
// Activity workspace page: recent Twitch channel activity (newest first)
// from the broker's in-memory buffer (at most 200 events, this session only),
// the account and EventSub connection state, and a "Send test event" menu
// that adds fake events, always marked TEST.
//
// The list is a model and view: filters (All, Follows, Subs, Bits, Raids,
// Redemptions) and a search over names, rewards and messages only hide rows,
// so filtering 200 events never rebuilds widgets. The selected event's
// details sit beside the list, with two local actions: replay its alert in
// Studio's alert scene, and show the viewer's messages in Chat. Neither sends
// anything to Twitch. Event text is shown as plain text only.
#pragma once

#include "twitch/TwitchEvents.hpp"

#include <QString>
#include <QWidget>

#include <optional>

class QButtonGroup;
class QFormLayout;
class QLabel;
class QLineEdit;
class QListView;
class QPushButton;
class QScrollArea;
class QStackedWidget;

namespace spindle::twitch {
class TwitchBroker;
}

namespace spindle::ui {

class ActivityModel;
class ActivityFilter;

class ActivityPage final : public QWidget {
	Q_OBJECT

public:
	ActivityPage(twitch::TwitchBroker *broker, QWidget *parent = nullptr);

	// QA and accessibility checks.
	int rowCount() const;   // events listed, whatever the filter
	int shownCount() const; // after the filter and the search
	// kind: follow, sub, resub, gift, cheer, raid, redemption (chat is not listed).
	void sendTestEvent(const QString &kind);
	// all, follows, subs, bits, raids, redemptions.
	void setCategory(const QString &key);
	QString category() const;
	int categoryCount(const QString &key) const;
	void setSearchText(const QString &text); // applied at once (typing waits a moment)
	bool selectShown(int row);               // 0 = the newest event shown
	std::optional<twitch::ActivityEvent> selectedEvent() const;
	QString detailsText() const; // the details panel, as plain text
	QPushButton *replayButton() const { return m_replay; }
	QPushButton *chatButton() const { return m_showInChat; }
	QListView *list() const { return m_list; }

signals:
	// The empty state's button: the window should open Settings › Connections.
	void openConnectionsRequested();
	// "Show in Chat": the window opens Chat filtered to this viewer.
	void showInChatRequested(const QString &login, const QString &displayName);

private:
	void rebuild();
	void refreshHeader();
	void refreshEmptyState();
	void refreshCounts();
	void refreshDetails();
	void refreshActions();
	void replaySelected();
	void showSelectedInChat();
	void showRowMenu(const QPoint &pos);

	twitch::TwitchBroker *m_broker;
	ActivityModel *m_model;
	ActivityFilter *m_filter;
	QLabel *m_eventSubChip;
	QLabel *m_accountChip;
	QPushButton *m_testButton;
	QPushButton *m_clearButton;
	QButtonGroup *m_categories;
	QLineEdit *m_search;
	QStackedWidget *m_listStack;
	QListView *m_list;
	QWidget *m_noMatch;
	QLabel *m_noMatchText;
	QWidget *m_empty;
	QLabel *m_emptyText;
	QPushButton *m_openConnections;
	QWidget *m_body;
	// details
	QStackedWidget *m_detailsStack;
	QScrollArea *m_detailsScroll;
	QLabel *m_detailIcon;
	QLabel *m_detailType;
	QLabel *m_detailTest;
	QLabel *m_detailSummary;
	QFormLayout *m_detailForm;
	QLabel *m_detailViewer;
	QLabel *m_detailWhen;
	QLabel *m_detailAmount;
	QLabel *m_detailExtraLabel;
	QLabel *m_detailExtra;
	QLabel *m_detailMessageLabel;
	QLabel *m_detailMessage;
	QLabel *m_detailSource;
	QPushButton *m_replay;
	QLabel *m_replayWhy;
	QPushButton *m_showInChat;
	QLabel *m_chatWhy;
	QLabel *m_actionNote;
};

} // namespace spindle::ui

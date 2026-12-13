// SPDX-License-Identifier: GPL-2.0-or-later
//
// Activity workspace page: recent Twitch channel activity (newest first)
// from the broker's in-memory buffer, the EventSub connection state, and a
// "Send test event" menu that adds fake events, always labelled TEST.
// Event text is shown as plain text only.
#pragma once

#include "twitch/TwitchEvents.hpp"

#include <QString>
#include <QWidget>

class QLabel;
class QPushButton;
class QScrollArea;
class QVBoxLayout;

namespace spindle::twitch {
class TwitchBroker;
}

namespace spindle::ui {

class ActivityPage final : public QWidget {
	Q_OBJECT

public:
	ActivityPage(twitch::TwitchBroker *broker, QWidget *parent = nullptr);

	// QA: rows currently shown, and the same path as the test-event menu.
	int rowCount() const { return m_rowCount; }
	// kind: follow, sub, cheer, raid, chat, redemption.
	void sendTestEvent(const QString &kind);

signals:
	// The empty state's button: the window should open Settings › Connections.
	void openConnectionsRequested();

private:
	void rebuild();
	void addRow(const twitch::ActivityEvent &event);
	void clearRows();
	void refreshHeader();
	void refreshEmptyState();

	twitch::TwitchBroker *m_broker;
	QLabel *m_eventSubChip;
	QLabel *m_accountChip;
	QPushButton *m_testButton;
	QPushButton *m_clearButton;
	QScrollArea *m_scroll;
	QWidget *m_rows;
	QVBoxLayout *m_rowsLayout;
	QWidget *m_empty;
	QLabel *m_emptyText;
	QPushButton *m_openConnections;
	int m_rowCount = 0;
};

} // namespace spindle::ui

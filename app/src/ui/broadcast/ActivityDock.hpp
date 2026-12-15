// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QFrame>

class QLabel;
class QPushButton;
class QVBoxLayout;

namespace spindle::twitch {
class TwitchBroker;
struct ActivityEvent;
} // namespace spindle::twitch

namespace spindle::ui {

// Compact activity feed for the Broadcast workspace: the broker's own recent
// events (real ones, and test events labelled TEST), the event connection
// state and a bounded history. No moderation or automation (Stage 3).
class ActivityDock final : public QFrame {
	Q_OBJECT

public:
	static constexpr int kShown = 25;
	explicit ActivityDock(twitch::TwitchBroker *broker, QWidget *parent = nullptr);

signals:
	void openActivityRequested();
	void openConnectionsRequested();

protected:
	void showEvent(QShowEvent *event) override;

private:
	void rebuild();
	void updateState();

	twitch::TwitchBroker *m_broker;
	QLabel *m_account;
	QLabel *m_events;
	QWidget *m_listHost;
	QVBoxLayout *m_list;
	QLabel *m_empty;
	QPushButton *m_connect;
	bool m_dirty = true;
};

} // namespace spindle::ui

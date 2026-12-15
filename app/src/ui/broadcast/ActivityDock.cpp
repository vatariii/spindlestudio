// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/broadcast/ActivityDock.hpp"

#include "twitch/TwitchBroker.hpp"
#include "ui/Icons.hpp"
#include "ui/Widgets.hpp"
#include "ui/twitch/ActivityFormat.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QLayoutItem>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

namespace spindle::ui {

using twitch::ConnectionState;

ActivityDock::ActivityDock(twitch::TwitchBroker *broker, QWidget *parent) : QFrame(parent), m_broker(broker)
{
	setAccessibleName(QStringLiteral("Activity"));
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(12, 12, 12, 12);
	lay->setSpacing(10);

	auto *chips = new QHBoxLayout;
	chips->setSpacing(6);
	m_account = chip(QString(), QString(), this);
	m_events = chip(QString(), QString(), this);
	chips->addWidget(m_account);
	chips->addWidget(m_events);
	chips->addStretch(1);
	lay->addLayout(chips);

	m_empty = label(QString(), "Muted", this);
	m_empty->setWordWrap(true);
	lay->addWidget(m_empty);
	m_connect = button(QStringLiteral("Connect Twitch…"), QString(), this);
	lay->addWidget(m_connect, 0, Qt::AlignLeft);

	auto *scroll = new QScrollArea(this);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	m_listHost = new QWidget(scroll);
	m_list = new QVBoxLayout(m_listHost);
	m_list->setContentsMargins(0, 0, 4, 0);
	m_list->setSpacing(0);
	m_list->addStretch(1);
	scroll->setWidget(m_listHost);
	lay->addWidget(scroll, 1);

	auto *open = button(QStringLiteral("Open Activity"), QStringLiteral("ghost"), this);
	open->setIcon(icon(QStringLiteral("activity")));
	lay->addWidget(open, 0, Qt::AlignLeft);

	connect(open, &QPushButton::clicked, this, &ActivityDock::openActivityRequested);
	connect(m_connect, &QPushButton::clicked, this, &ActivityDock::openConnectionsRequested);
	if (m_broker) {
		connect(m_broker, &twitch::TwitchBroker::stateChanged, this, &ActivityDock::updateState);
		connect(m_broker, &twitch::TwitchBroker::eventSubStateChanged, this, &ActivityDock::updateState);
		connect(m_broker, &twitch::TwitchBroker::activity, this, [this](const twitch::ActivityEvent &e) {
			if (!twitch::listedInActivity(e))
				return; // chat has its own dock; rebuilding per chat line would be wasteful
			m_dirty = true;
			if (isVisible())
				rebuild();
		});
		connect(m_broker, &twitch::TwitchBroker::activityCleared, this, [this]() {
			m_dirty = true;
			if (isVisible())
				rebuild();
		});
	}
	updateState();
}

void ActivityDock::showEvent(QShowEvent *event)
{
	QFrame::showEvent(event);
	updateState();
	if (m_dirty)
		rebuild();
}

void ActivityDock::updateState()
{
	if (!m_broker) {
		m_account->setText(QStringLiteral("Twitch unavailable"));
		m_events->hide();
		m_connect->hide();
		return;
	}
	const ConnectionState s = m_broker->state();
	const bool connected = s == ConnectionState::Connected || s == ConnectionState::Refreshing;
	if (connected) {
		const auto id = m_broker->identity();
		m_account->setText(id.displayName.isEmpty() ? id.login : id.displayName);
		setTone(m_account, QStringLiteral("live"));
	} else {
		m_account->setText(twitch::connectionStateName(s));
		setTone(m_account, s == ConnectionState::Error || s == ConnectionState::Expired ? QStringLiteral("error")
												     : QString());
	}
	m_events->setText(activityfmt::eventSubChipText(m_broker->eventSubState()));
	setTone(m_events, activityfmt::eventSubChipTone(m_broker->eventSubState()));
	m_events->setVisible(connected);
	m_connect->setVisible(!connected);
	if (m_dirty || m_list->count() <= 1)
		rebuild();
}

void ActivityDock::rebuild()
{
	m_dirty = false;
	while (m_list->count() > 1) {
		QLayoutItem *item = m_list->takeAt(0);
		delete item->widget();
		delete item;
	}
	const QList<twitch::ActivityEvent> events = m_broker ? m_broker->recentActivity() : QList<twitch::ActivityEvent>();
	const int first = qMax(0, int(events.size()) - kShown);
	int row = 0;
	for (int i = int(events.size()) - 1; i >= first; --i)
		m_list->insertWidget(row++, activityfmt::makeRow(events.at(i), m_listHost));
	const bool connected = m_broker && (m_broker->state() == ConnectionState::Connected ||
					    m_broker->state() == ConnectionState::Refreshing);
	m_empty->setVisible(events.isEmpty());
	m_empty->setText(connected ? QStringLiteral("No activity yet. Follows, subs, cheers, raids and channel points "
						    "appear here as Twitch sends them.")
				   : QStringLiteral("Connect a Twitch account to see follows, subs, cheers, raids and "
						    "channel points here. Nothing is shown that Twitch did not send."));
}

} // namespace spindle::ui

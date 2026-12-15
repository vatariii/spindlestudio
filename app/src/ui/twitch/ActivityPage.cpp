// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/twitch/ActivityPage.hpp"
#include "ui/twitch/ActivityFormat.hpp"

#include "twitch/TwitchBroker.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QAction>
#include <QDateTime>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayoutItem>
#include <QMenu>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScrollArea>
#include <QSize>
#include <QVBoxLayout>

namespace spindle::ui {

using twitch::ActivityEvent;
using twitch::ConnectionState;
using twitch::EventSubState;

namespace activityfmt {

TypeInfo typeInfo(const QString &type)
{
	if (type == QLatin1String("channel.chat.message"))
		return {QStringLiteral("Chat"), QStringLiteral("chat")};
	if (type == QLatin1String("channel.follow"))
		return {QStringLiteral("Follow"), QStringLiteral("plus")};
	if (type == QLatin1String("channel.subscribe"))
		return {QStringLiteral("Subscription"), QStringLiteral("alerts")};
	if (type == QLatin1String("channel.subscription.message"))
		return {QStringLiteral("Resub"), QStringLiteral("alerts")};
	if (type == QLatin1String("channel.subscription.gift"))
		return {QStringLiteral("Gifted subs"), QStringLiteral("duplicate")};
	if (type == QLatin1String("channel.cheer"))
		return {QStringLiteral("Cheer"), QStringLiteral("insights")};
	if (type == QLatin1String("channel.raid"))
		return {QStringLiteral("Raid"), QStringLiteral("broadcast")};
	if (type == QLatin1String("channel.channel_points_custom_reward_redemption.add"))
		return {QStringLiteral("Channel points"), QStringLiteral("automation")};
	if (type == QLatin1String("stream.online"))
		return {QStringLiteral("Stream online"), QStringLiteral("live")};
	if (type == QLatin1String("stream.offline"))
		return {QStringLiteral("Stream offline"), QStringLiteral("stop")};
	return {QStringLiteral("Event"), QStringLiteral("info")};
}

static QString who(const ActivityEvent &e)
{
	if (!e.userName.isEmpty())
		return e.userName;
	return e.userLogin.isEmpty() ? QStringLiteral("Someone") : e.userLogin;
}

static QString withDetail(const QString &text, const QString &detail)
{
	return detail.isEmpty() ? text : QStringLiteral("%1 · %2").arg(text, detail);
}

static QString plural(int n)
{
	return n == 1 ? QString() : QStringLiteral("s");
}

// Every string below is built with one multi-argument arg() call, so text that
// came from Twitch (names, reward titles) is never scanned for %N markers.
QString summary(const ActivityEvent &e)
{
	const QString t = e.type;
	const QString n = QString::number(e.amount);
	if (t == QLatin1String("channel.chat.message"))
		return who(e);
	if (t == QLatin1String("channel.follow"))
		return QStringLiteral("%1 followed").arg(who(e));
	if (t == QLatin1String("channel.subscribe"))
		return withDetail(QStringLiteral("%1 subscribed").arg(who(e)), e.detail);
	if (t == QLatin1String("channel.subscription.message"))
		return withDetail(e.amount > 0 ? QStringLiteral("%1 resubscribed · %2 month%3").arg(who(e), n, plural(e.amount))
					       : QStringLiteral("%1 resubscribed").arg(who(e)),
				  e.detail);
	if (t == QLatin1String("channel.subscription.gift"))
		return withDetail(QStringLiteral("%1 gifted %2 sub%3").arg(who(e), n, plural(e.amount)), e.detail);
	if (t == QLatin1String("channel.cheer"))
		return QStringLiteral("%1 cheered %2 Bits").arg(who(e), n);
	if (t == QLatin1String("channel.raid"))
		return QStringLiteral("%1 raided with %2 viewer%3").arg(who(e), n, plural(e.amount));
	if (t == QLatin1String("channel.channel_points_custom_reward_redemption.add"))
		return e.amount > 0 ? QStringLiteral("%1 redeemed %2 · %3 points").arg(who(e), e.detail, n)
				    : QStringLiteral("%1 redeemed %2").arg(who(e), e.detail);
	if (t == QLatin1String("stream.online"))
		return QStringLiteral("The stream went live");
	if (t == QLatin1String("stream.offline"))
		return QStringLiteral("The stream went offline");
	return who(e);
}

QWidget *makeRow(const ActivityEvent &e, QWidget *parent)
{
	const TypeInfo info = typeInfo(e.type);
	const QString text = summary(e);

	auto *row = new QWidget(parent);
	auto *outer = new QVBoxLayout(row);
	outer->setContentsMargins(0, 0, 0, 0);
	outer->setSpacing(0);
	auto *body = new QHBoxLayout;
	body->setContentsMargins(4, 10, 4, 10);
	body->setSpacing(12);

	auto *ic = new QLabel(row);
	ic->setFixedSize(20, 20);
	ic->setPixmap(icon(info.icon, e.fake ? theme::peach : theme::lilac).pixmap(QSize(18, 18)));
	body->addWidget(ic, 0, Qt::AlignTop);

	auto *col = new QVBoxLayout;
	col->setSpacing(3);
	auto *top = new QHBoxLayout;
	top->setSpacing(8);
	top->addWidget(label(info.label, "PanelTitle", row), 0, Qt::AlignTop);
	if (e.fake) {
		auto *test = chip(QStringLiteral("TEST"), QStringLiteral("planned"), row);
		test->setToolTip(QStringLiteral("A test event added in Spindle Studio. It did not come from Twitch."));
		top->addWidget(test, 0, Qt::AlignTop);
	}
	auto *what = label(text, "Value", row);
	what->setTextFormat(Qt::PlainText);
	what->setWordWrap(true);
	top->addWidget(what, 1);
	const QDateTime when = e.timestamp.isValid() ? e.timestamp.toLocalTime() : QDateTime::currentDateTime();
	auto *stamp = label(when.toString(QStringLiteral("HH:mm:ss")), "Hint", row);
	stamp->setToolTip(when.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
	top->addWidget(stamp, 0, Qt::AlignTop);
	col->addLayout(top);
	if (!e.text.isEmpty()) {
		auto *message = label(e.text, "Muted", row);
		message->setTextFormat(Qt::PlainText); // chat is never rendered as rich text
		message->setWordWrap(true);
		message->setTextInteractionFlags(Qt::TextSelectableByMouse);
		col->addWidget(message);
	}
	body->addLayout(col, 1);
	outer->addLayout(body);
	outer->addWidget(divider(row));

	QString accessible = QStringLiteral("%1: %2").arg(info.label, text);
	if (!e.text.isEmpty())
		accessible += QStringLiteral(". ") + e.text;
	if (e.fake)
		accessible.prepend(QStringLiteral("Test event. "));
	row->setAccessibleName(accessible);
	return row;
}

QString eventSubChipText(EventSubState s)
{
	switch (s) {
	case EventSubState::Disconnected:
		return QStringLiteral("Events off");
	case EventSubState::Connecting:
		return QStringLiteral("Connecting…");
	case EventSubState::Subscribing:
		return QStringLiteral("Subscribing…");
	case EventSubState::Live:
		return QStringLiteral("Live events");
	case EventSubState::Reconnecting:
		return QStringLiteral("Reconnecting…");
	case EventSubState::Failed:
		return QStringLiteral("Events unavailable");
	}
	return QString();
}

QString eventSubChipTone(EventSubState s)
{
	switch (s) {
	case EventSubState::Live:
		return QStringLiteral("live");
	case EventSubState::Connecting:
	case EventSubState::Subscribing:
		return QStringLiteral("accent");
	case EventSubState::Reconnecting:
		return QStringLiteral("warn");
	case EventSubState::Failed:
		return QStringLiteral("error");
	case EventSubState::Disconnected:
		break;
	}
	return QString();
}

} // namespace activityfmt

using namespace activityfmt;

ActivityPage::ActivityPage(twitch::TwitchBroker *broker, QWidget *parent) : QWidget(parent), m_broker(broker)
{
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(28, 24, 28, 24);
	lay->setSpacing(14);

	auto *titleRow = new QHBoxLayout;
	titleRow->setSpacing(10);
	titleRow->addWidget(label(QStringLiteral("Activity"), "PageTitle", this));
	m_accountChip = chip(QString(), QString(), this);
	m_eventSubChip = chip(QString(), QString(), this);
	titleRow->addWidget(m_accountChip);
	titleRow->addWidget(m_eventSubChip);
	titleRow->addStretch(1);
	m_clearButton = button(QStringLiteral("Clear list"), QStringLiteral("ghost"), this);
	m_clearButton->setToolTip(QStringLiteral("Removes the events from this list. Nothing is deleted on Twitch."));
	m_testButton = button(QStringLiteral("Send test event"), QString(), this);
	m_testButton->setAccessibleName(QStringLiteral("Send test event"));
	m_testButton->setToolTip(QStringLiteral("Adds a fake event marked TEST to this list. Nothing is sent to or "
						"received from Twitch."));
	auto *menu = new QMenu(m_testButton);
	const struct {
		const char *key;
		const char *text;
	} kinds[] = {{"follow", "Test follow"},
		     {"sub", "Test subscription"},
		     {"cheer", "Test cheer"},
		     {"raid", "Test raid"},
		     {"chat", "Test chat message"},
		     {"redemption", "Test channel points redemption"}};
	for (const auto &k : kinds) {
		QAction *action = menu->addAction(QString::fromLatin1(k.text));
		const QString key = QString::fromLatin1(k.key);
		connect(action, &QAction::triggered, this, [this, key]() { sendTestEvent(key); });
	}
	m_testButton->setMenu(menu);
	titleRow->addWidget(m_clearButton);
	titleRow->addWidget(m_testButton);
	lay->addLayout(titleRow);

	auto *intro = label(QStringLiteral("Channel activity from Twitch, newest first. It is kept in memory for this "
					   "session only (the last 200 events); nothing is saved to disk."),
			    "Muted", this);
	intro->setWordWrap(true);
	lay->addWidget(intro);

	auto *card = panel(this, "Card");
	auto *cardLay = new QVBoxLayout(card);
	cardLay->setContentsMargins(14, 6, 14, 6);
	cardLay->setSpacing(0);

	m_scroll = new QScrollArea(card);
	m_scroll->setWidgetResizable(true);
	m_scroll->setFrameShape(QFrame::NoFrame);
	m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_rows = new QWidget(m_scroll);
	m_rowsLayout = new QVBoxLayout(m_rows);
	m_rowsLayout->setContentsMargins(0, 0, 4, 0);
	m_rowsLayout->setSpacing(0);
	m_rowsLayout->addStretch(1);
	m_scroll->setWidget(m_rows);
	cardLay->addWidget(m_scroll, 1);

	m_empty = new QWidget(card);
	{
		auto *v = new QVBoxLayout(m_empty);
		v->setContentsMargins(6, 18, 6, 18);
		v->setSpacing(10);
		v->addWidget(label(QStringLiteral("No activity yet"), "SectionTitle", m_empty));
		m_emptyText = label(QString(), "Muted", m_empty);
		m_emptyText->setTextFormat(Qt::PlainText);
		m_emptyText->setWordWrap(true);
		v->addWidget(m_emptyText);
		m_openConnections = button(QStringLiteral("Open Settings › Connections"), QStringLiteral("primary"), m_empty);
		v->addWidget(m_openConnections, 0, Qt::AlignLeft);
		auto *testHint = label(QStringLiteral("Send test event shows how events look. Test events are marked TEST "
						      "and never come from Twitch."),
				       "Hint", m_empty);
		testHint->setWordWrap(true);
		v->addWidget(testHint);
		v->addStretch(1);
	}
	cardLay->addWidget(m_empty, 1);
	lay->addWidget(card, 1);

	connect(m_clearButton, &QPushButton::clicked, this, [this]() { m_broker->clearRecentActivity(); });
	connect(m_openConnections, &QPushButton::clicked, this, &ActivityPage::openConnectionsRequested);
	connect(m_broker, &twitch::TwitchBroker::activity, this, [this](const ActivityEvent &e) {
		addRow(e);
		refreshEmptyState();
	});
	connect(m_broker, &twitch::TwitchBroker::activityCleared, this, [this]() {
		clearRows();
		refreshEmptyState();
	});
	auto refreshAll = [this]() {
		refreshHeader();
		refreshEmptyState();
	};
	connect(m_broker, &twitch::TwitchBroker::stateChanged, this, refreshAll);
	connect(m_broker, &twitch::TwitchBroker::eventSubStateChanged, this, refreshAll);
	connect(m_broker, &twitch::TwitchBroker::identityChanged, this, refreshAll);

	rebuild();
	refreshHeader();
}

void ActivityPage::rebuild()
{
	clearRows();
	// Oldest first from the broker; each row goes on top, so newest ends first.
	for (const ActivityEvent &e : m_broker->recentActivity())
		addRow(e);
	refreshEmptyState();
}

void ActivityPage::addRow(const ActivityEvent &event)
{
	m_rowsLayout->insertWidget(0, makeRow(event, m_rows));
	++m_rowCount;
	while (m_rowCount > twitch::TwitchBroker::kRecentCapacity && m_rowsLayout->count() > 1) {
		// The oldest row sits just before the trailing stretch.
		QLayoutItem *item = m_rowsLayout->itemAt(m_rowsLayout->count() - 2);
		QWidget *w = item ? item->widget() : nullptr;
		if (!w)
			break;
		m_rowsLayout->removeWidget(w);
		delete w;
		--m_rowCount;
	}
}

void ActivityPage::clearRows()
{
	while (m_rowsLayout->count() > 1) {
		QLayoutItem *item = m_rowsLayout->takeAt(0);
		if (!item)
			break;
		delete item->widget();
		delete item;
	}
	m_rowCount = 0;
}

void ActivityPage::refreshHeader()
{
	const ConnectionState s = m_broker->state();
	const twitch::TwitchIdentity id = m_broker->identity();
	if (s == ConnectionState::Connected || s == ConnectionState::Refreshing) {
		const QString name = id.displayName.isEmpty() ? id.login : id.displayName;
		m_accountChip->setText(QStringLiteral("Twitch · %1").arg(name));
		setTone(m_accountChip, QString());
	} else if (s == ConnectionState::Expired) {
		m_accountChip->setText(QStringLiteral("Twitch sign-in expired"));
		setTone(m_accountChip, QStringLiteral("warn"));
	} else {
		m_accountChip->setText(QStringLiteral("Twitch not connected"));
		setTone(m_accountChip, QString());
	}
	m_accountChip->setToolTip(m_broker->stateDetail());

	const EventSubState es = m_broker->eventSubState();
	m_eventSubChip->setText(eventSubChipText(es));
	setTone(m_eventSubChip, eventSubChipTone(es));
	m_eventSubChip->setToolTip(m_broker->eventSubDetail());
}

void ActivityPage::refreshEmptyState()
{
	const bool empty = m_rowCount == 0;
	m_empty->setVisible(empty);
	m_scroll->setVisible(!empty);
	m_clearButton->setEnabled(!empty);

	const ConnectionState s = m_broker->state();
	const bool connected = s == ConnectionState::Connected || s == ConnectionState::Refreshing;
	m_openConnections->setVisible(!connected);
	if (!connected) {
		m_emptyText->setText(QStringLiteral("Sign in with Twitch in Settings › Connections to see chat, follows, "
						    "subscriptions, cheers, raids and channel point redemptions here."));
		return;
	}
	if (m_broker->eventSubState() == EventSubState::Live) {
		m_emptyText->setText(QStringLiteral("Connected and listening. New events appear here as they happen."));
		return;
	}
	const QString detail = m_broker->eventSubDetail();
	m_emptyText->setText(detail.isEmpty()
				     ? QStringLiteral("Signed in. Waiting for the event connection to Twitch.")
				     : QStringLiteral("Signed in. Waiting for the event connection to Twitch: %1").arg(detail));
}

void ActivityPage::sendTestEvent(const QString &kind)
{
	ActivityEvent e;
	const int n = int(QRandomGenerator::global()->bounded(100, 1000));
	e.userLogin = QStringLiteral("test_viewer_%1").arg(n);
	e.userName = QStringLiteral("Test_Viewer_%1").arg(n);
	if (kind == QLatin1String("follow")) {
		e.type = QStringLiteral("channel.follow");
	} else if (kind == QLatin1String("sub")) {
		e.type = QStringLiteral("channel.subscription.message");
		e.detail = QStringLiteral("Tier 1");
		e.amount = 3;
		e.text = QStringLiteral("Three months already! (test message)");
	} else if (kind == QLatin1String("cheer")) {
		e.type = QStringLiteral("channel.cheer");
		e.amount = 100;
		e.text = QStringLiteral("Cheer100 This is a test cheer.");
	} else if (kind == QLatin1String("raid")) {
		e.type = QStringLiteral("channel.raid");
		e.userLogin = QStringLiteral("test_raider_%1").arg(n);
		e.userName = QStringLiteral("Test_Raider_%1").arg(n);
		e.amount = 25;
	} else if (kind == QLatin1String("chat")) {
		e.type = QStringLiteral("channel.chat.message");
		e.text = QStringLiteral("Hello from a test chat message.");
	} else if (kind == QLatin1String("redemption")) {
		e.type = QStringLiteral("channel.channel_points_custom_reward_redemption.add");
		e.detail = QStringLiteral("Hydrate (test reward)");
		e.amount = 500;
	} else {
		return;
	}
	m_broker->injectFakeEvent(e); // the broker marks it fake; rows show TEST
}

} // namespace spindle::ui

// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/chat/ChatPage.hpp"

#include "chat/ChatAssets.hpp"
#include "chat/ChatService.hpp"
#include "events/TestEvents.hpp"
#include "overlay/LiquidGlassOverlay.hpp"
#include "twitch/TwitchApi.hpp"
#include "twitch/TwitchBroker.hpp"
#include "twitch/TwitchScopes.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"
#include "ui/chat/ChatView.hpp"
#include "ui/chat/OverlayPanel.hpp"
#include "ui/twitch/ActivityFormat.hpp"

#include <QAction>
#include <QActionGroup>
#include <QClipboard>
#include <QComboBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QStackedLayout>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace spindle::ui {

using twitch::ConnectionState;
using twitch::EventSubState;

namespace {
// The first message of a session asks before it goes out; later ones do not.
bool g_sendConfirmed = false;

QString durationText(int seconds)
{
	if (seconds % 3600 == 0)
		return seconds == 3600 ? QStringLiteral("1 hour") : QStringLiteral("%1 hours").arg(seconds / 3600);
	if (seconds % 60 == 0)
		return seconds == 60 ? QStringLiteral("1 minute") : QStringLiteral("%1 minutes").arg(seconds / 60);
	return QStringLiteral("%1 seconds").arg(seconds);
}
} // namespace

ChatPage::ChatPage(chat::ChatService *service, bool compact, QWidget *parent)
	: QWidget(parent),
	  m_service(service),
	  m_filter(new chat::ChatFilter(this)),
	  m_compact(compact)
{
	setObjectName(compact ? QStringLiteral("ChatDock") : QStringLiteral("ChatPage"));
	m_filter->setSourceModel(service->model());

	auto *lay = new QVBoxLayout(this);
	if (compact)
		lay->setContentsMargins(0, 0, 0, 0);
	else
		lay->setContentsMargins(28, 24, 28, 20);
	lay->setSpacing(compact ? 8 : 14);

	// --- header ------------------------------------------------------------
	if (!compact) {
		auto *titleRow = new QHBoxLayout;
		titleRow->setSpacing(10);
		titleRow->addWidget(label(QStringLiteral("Chat"), "PageTitle", this));
		m_stateChip = chip(QString(), QString(), this);
		titleRow->addWidget(m_stateChip);
		titleRow->addStretch(1);

		// "Show in Chat" from Activity: one viewer's messages until cleared.
		m_viewerChip = button(QString(), QStringLiteral("ghost"), this);
		m_viewerChip->setObjectName(QStringLiteral("ChatViewerFilter"));
		// A removable filter: "Only <viewer>" with a close mark after the name.
		m_viewerChip->setIcon(icon(QStringLiteral("close"), theme::lilac));
		m_viewerChip->setLayoutDirection(Qt::RightToLeft);
		m_viewerChip->hide();
		connect(m_viewerChip, &QPushButton::clicked, this, [this]() { showViewer(QString(), QString()); });
		titleRow->addWidget(m_viewerChip);

		m_search = new QLineEdit(this);
		m_search->setPlaceholderText(QStringLiteral("Search chat"));
		m_search->setAccessibleName(QStringLiteral("Search chat"));
		m_search->setClearButtonEnabled(true);
		m_search->setMaxLength(100);
		m_search->setFixedWidth(220);
		titleRow->addWidget(m_search);

		m_mode = new QComboBox(this);
		m_mode->setAccessibleName(QStringLiteral("Show"));
		m_mode->addItem(QStringLiteral("All messages"), int(chat::ChatFilter::Mode::All));
		m_mode->addItem(QStringLiteral("Mentions of you"), int(chat::ChatFilter::Mode::Mentions));
		m_mode->addItem(QStringLiteral("Moderators and VIPs"), int(chat::ChatFilter::Mode::Moderators));
		m_mode->addItem(QStringLiteral("Subscribers and up"), int(chat::ChatFilter::Mode::Subscribers));
		m_mode->addItem(QStringLiteral("Notices"), int(chat::ChatFilter::Mode::Notices));
		m_mode->addItem(QStringLiteral("Test messages"), int(chat::ChatFilter::Mode::Test));
		titleRow->addWidget(m_mode);

		auto *test = new QToolButton(this);
		test->setText(QStringLiteral("Test message"));
		test->setToolButtonStyle(Qt::ToolButtonTextOnly);
		test->setPopupMode(QToolButton::InstantPopup);
		test->setProperty("menuButton", true);
		test->setAccessibleName(QStringLiteral("Add a test message"));
		test->setToolTip(QStringLiteral("Adds a message marked TEST to this view, the overlay preview and "
						"automation dry runs. Nothing is sent to Twitch."));
		auto *testMenu = new QMenu(test);
		const struct {
			const char *kind;
			const char *text;
		} kinds[] = {{"chat", "Viewer message"},          {"chat-mod", "Moderator message"},
			     {"chat-emote", "Message with an emote"}, {"chat-reply", "Reply"},
			     {"chat-long", "Long message with markup"}, {"notice", "Resubscription notice"}};
		for (const auto &k : kinds) {
			const QString kind = QString::fromLatin1(k.kind);
			connect(testMenu->addAction(QString::fromLatin1(k.text)), &QAction::triggered, this,
				[this, kind]() { addTestMessage(kind); });
		}
		test->setMenu(testMenu);
		titleRow->addWidget(test);
		titleRow->addWidget(makeSettingsButton());

		auto *clear = button(QStringLiteral("Clear view"), QStringLiteral("ghost"), this);
		clear->setToolTip(QStringLiteral("Empties the chat shown in Spindle Studio. Nothing changes on Twitch."));
		connect(clear, &QPushButton::clicked, this, [this]() { m_service->model()->clearView(); });
		titleRow->addWidget(clear);
		lay->addLayout(titleRow);

		auto *searchTimer = new QTimer(this);
		searchTimer->setSingleShot(true);
		searchTimer->setInterval(150);
		connect(m_search, &QLineEdit::textChanged, searchTimer, qOverload<>(&QTimer::start));
		connect(searchTimer, &QTimer::timeout, this, [this]() { m_filter->setSearch(m_search->text()); });
		connect(m_mode, &QComboBox::currentIndexChanged, this, [this]() {
			m_filter->setMode(chat::ChatFilter::Mode(m_mode->currentData().toInt()));
		});
	}

	// --- body: chat (and, on the page, the on-stream chat column) ---------------
	QVBoxLayout *col = lay;
	if (!compact) {
		auto *body = new QHBoxLayout;
		body->setSpacing(18);
		col = new QVBoxLayout;
		col->setSpacing(10);
		body->addLayout(col, 1);
		// Full height beside the chat list; the panel fits its preview into it.
		if (overlay::LiquidGlassOverlay *lg = overlay::LiquidGlassOverlay::instance())
			body->addWidget(new OverlayPanel(lg, this));
		lay->addLayout(body, 1);
	}

	// --- list ----------------------------------------------------------------
	auto *card = new QFrame(this);
	card->setObjectName(compact ? QStringLiteral("ChatListFrame") : QStringLiteral("Card"));
	auto *stack = new QStackedLayout(card);
	stack->setStackingMode(QStackedLayout::StackAll);
	m_view = new ChatView(service->model(), m_filter, service->assets(), card);
	m_empty = new QWidget(card);
	m_empty->setAttribute(Qt::WA_TransparentForMouseEvents, false);
	{
		auto *v = new QVBoxLayout(m_empty);
		v->setContentsMargins(24, 24, 24, 24);
		v->addStretch(1);
		auto *ic = new QLabel(m_empty);
		ic->setPixmap(icon(QStringLiteral("chat"), theme::text2).pixmap(QSize(28, 28)));
		ic->setAlignment(Qt::AlignCenter);
		v->addWidget(ic);
		m_emptyText = label(QString(), "Muted", m_empty);
		m_emptyText->setTextFormat(Qt::PlainText);
		m_emptyText->setWordWrap(true);
		m_emptyText->setAlignment(Qt::AlignCenter);
		v->addWidget(m_emptyText);
		m_emptyAction = button(QStringLiteral("Open Connections"), QString(), m_empty);
		v->addWidget(m_emptyAction, 0, Qt::AlignCenter);
		v->addStretch(1);
		connect(m_emptyAction, &QPushButton::clicked, this, &ChatPage::openConnectionsRequested);
	}
	stack->addWidget(m_empty);
	stack->addWidget(m_view);
	col->addWidget(card, 1);

	// --- composer ------------------------------------------------------------
	m_replyBar = new QWidget(this);
	{
		auto *h = new QHBoxLayout(m_replyBar);
		h->setContentsMargins(4, 0, 0, 0);
		m_replyText = label(QString(), "Hint", m_replyBar);
		m_replyText->setTextFormat(Qt::PlainText);
		h->addWidget(m_replyText, 1);
		auto *cancel = button(QStringLiteral("Cancel reply"), QStringLiteral("ghost"), m_replyBar);
		connect(cancel, &QPushButton::clicked, this, [this]() { setReply(QString(), QString()); });
		h->addWidget(cancel);
	}
	m_replyBar->hide();
	col->addWidget(m_replyBar);

	auto *composer = new QHBoxLayout;
	composer->setSpacing(8);
	m_sendAs = new QComboBox(this);
	m_sendAs->setAccessibleName(QStringLiteral("Send as"));
	m_sendAs->addItem(QStringLiteral("As you"), false);
	m_sendAs->addItem(QStringLiteral("As bot"), true);
	m_sendAs->setCurrentIndex(service->prefs().sendAsBot ? 1 : 0);
	composer->addWidget(m_sendAs);
	m_input = new QLineEdit(this);
	m_input->setMaxLength(twitch::TwitchBroker::kMaxChatChars);
	m_input->setAccessibleName(QStringLiteral("Chat message"));
	composer->addWidget(m_input, 1);
	m_counter = label(QString(), "Hint", this);
	m_counter->setMinimumWidth(52);
	m_counter->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	composer->addWidget(m_counter);
	m_send = button(QStringLiteral("Send"), QStringLiteral("primary"), this);
	m_send->setAccessibleName(QStringLiteral("Send chat message"));
	composer->addWidget(m_send);
	col->addLayout(composer);
	m_status = label(QString(), "Hint", this);
	m_status->setTextFormat(Qt::PlainText);
	m_status->setWordWrap(true);
	m_status->hide();
	col->addWidget(m_status);

	connect(m_send, &QPushButton::clicked, this, &ChatPage::send);
	connect(m_input, &QLineEdit::returnPressed, this, &ChatPage::send);
	connect(m_input, &QLineEdit::textChanged, this, &ChatPage::refreshComposer);
	connect(m_sendAs, &QComboBox::currentIndexChanged, this, [this]() {
		chat::ChatPrefs p = m_service->prefs();
		p.sendAsBot = m_sendAs->currentData().toBool();
		if (p.sendAsBot != m_service->prefs().sendAsBot)
			m_service->setPrefs(p);
		refreshComposer();
	});
	connect(m_view, &ChatView::contextMenuForLine, this, &ChatPage::showLineMenu);
	m_view->setQuickActionPolicy([this](const chat::ChatLine &line) { return quickActionsFor(line); });
	connect(m_view, &ChatView::quickAction, this, [this](const chat::ChatLine &line, const QString &action) {
		// Checked again here: the view only decides what to show. The copy
		// outlives the confirmation dialog even if the model drops the line.
		const chat::ChatLine l = line;
		const ChatQuickActions a = quickActionsFor(l);
		if (action == QLatin1String("reply") && a.reply && a.replyEnabled)
			setReply(l.messageId, l.name);
		else if (action == QLatin1String("delete") && a.moderate && a.deleteEnabled)
			moderate(l, QStringLiteral("delete"), 0);
		else if (action == QLatin1String("timeout") && a.moderate && a.timeoutEnabled)
			moderate(l, QStringLiteral("timeout"), ChatView::kQuickTimeoutSeconds);
	});

	twitch::TwitchBroker *broker = service->broker();
	if (broker) {
		connect(broker, &twitch::TwitchBroker::stateChanged, this, &ChatPage::refreshState);
		connect(broker, &twitch::TwitchBroker::eventSubStateChanged, this, &ChatPage::refreshState);
		connect(broker, &twitch::TwitchBroker::identityChanged, this, &ChatPage::refreshState);
		connect(broker, &twitch::TwitchBroker::botStateChanged, this, &ChatPage::refreshComposer);
		connect(broker, &twitch::TwitchBroker::botIdentityChanged, this, &ChatPage::refreshComposer);
	}
	connect(service->model(), &QAbstractItemModel::rowsInserted, this, &ChatPage::refreshState);
	connect(service->model(), &QAbstractItemModel::modelReset, this, &ChatPage::refreshState);
	connect(service, &chat::ChatService::prefsChanged, this, &ChatPage::applyPrefsToView);
	applyPrefsToView();
	refreshState();
}

QToolButton *ChatPage::makeSettingsButton()
{
	auto *b = new QToolButton(this);
	b->setIcon(icon(QStringLiteral("settings")));
	b->setPopupMode(QToolButton::InstantPopup);
	b->setAccessibleName(QStringLiteral("Chat display options"));
	b->setToolTip(QStringLiteral("Chat display options"));
	auto *menu = new QMenu(b);
	auto toggle = [this, menu](const QString &text, bool chat::ChatPrefs::*field, const QString &tip) {
		QAction *a = menu->addAction(text);
		a->setCheckable(true);
		a->setToolTip(tip);
		connect(menu, &QMenu::aboutToShow, a, [this, a, field]() { a->setChecked(m_service->prefs().*field); });
		connect(a, &QAction::toggled, this, [this, field](bool on) {
			chat::ChatPrefs p = m_service->prefs();
			if (p.*field == on)
				return;
			p.*field = on;
			m_service->setPrefs(p);
		});
	};
	toggle(QStringLiteral("Show times"), &chat::ChatPrefs::timestamps, QString());
	toggle(QStringLiteral("Show text of deleted messages"), &chat::ChatPrefs::showDeleted,
	       QStringLiteral("Deleted messages stay hidden unless this is on; they are struck through."));
	toggle(QStringLiteral("Load emote and badge images"), &chat::ChatPrefs::loadImages,
	       QStringLiteral("Images come only from Twitch and 7TV image servers."));
	toggle(QStringLiteral("7TV emotes"), &chat::ChatPrefs::sevenTv,
	       QStringLiteral("Loads your channel's 7TV emote list from 7tv.io."));
	menu->addSeparator();
	auto *history = menu->addMenu(QStringLiteral("Keep in Studio"));
	auto *historyGroup = new QActionGroup(history);
	for (int n : {200, 500, 1000, 2000, 5000}) {
		QAction *a = history->addAction(QStringLiteral("Last %1 messages").arg(n));
		a->setCheckable(true);
		historyGroup->addAction(a);
		connect(menu, &QMenu::aboutToShow, a, [this, a, n]() { a->setChecked(m_service->prefs().capacity == n); });
		connect(a, &QAction::triggered, this, [this, n]() {
			chat::ChatPrefs p = m_service->prefs();
			p.capacity = n;
			m_service->setPrefs(p);
		});
	}
	auto *size = menu->addMenu(QStringLiteral("Text size"));
	auto *sizeGroup = new QActionGroup(size);
	for (int px : {12, 13, 15, 17}) {
		QAction *a = size->addAction(QStringLiteral("%1 px").arg(px));
		a->setCheckable(true);
		sizeGroup->addAction(a);
		connect(menu, &QMenu::aboutToShow, a, [this, a, px]() { a->setChecked(m_service->prefs().fontPx == px); });
		connect(a, &QAction::triggered, this, [this, px]() {
			chat::ChatPrefs p = m_service->prefs();
			p.fontPx = px;
			m_service->setPrefs(p);
		});
	}
	menu->addSeparator();
	QAction *refresh = menu->addAction(QStringLiteral("Reload badges and emotes"));
	connect(refresh, &QAction::triggered, this, [this]() { m_service->assets()->refresh(); });
	b->setMenu(menu);
	return b;
}

void ChatPage::applyPrefsToView()
{
	const chat::ChatPrefs &p = m_service->prefs();
	ChatViewPrefs v;
	v.timestamps = m_compact ? false : p.timestamps;
	v.showDeleted = p.showDeleted;
	v.fontPx = m_compact ? std::min(p.fontPx, 13) : p.fontPx;
	m_view->setPrefs(v);
	const int idx = p.sendAsBot ? 1 : 0;
	if (m_sendAs->currentIndex() != idx)
		m_sendAs->setCurrentIndex(idx);
}

void ChatPage::addTestMessage(const QString &kind)
{
	twitch::ActivityEvent e = events::makeTestEvent(kind);
	if (e.type.isEmpty() || !m_service->broker())
		return;
	m_service->broker()->injectFakeEvent(e);
}

void ChatPage::refreshState()
{
	twitch::TwitchBroker *broker = m_service->broker();
	const ConnectionState s = broker ? broker->state() : ConnectionState::SignedOut;
	const bool connected = s == ConnectionState::Connected || s == ConnectionState::Refreshing;
	const bool canRead = connected && broker->auth() &&
			     broker->identity().scopes.contains(QStringLiteral("user:read:chat"));
	const EventSubState es = broker ? broker->eventSubState() : EventSubState::Disconnected;

	if (m_stateChip) {
		if (!connected) {
			m_stateChip->setText(QStringLiteral("Not connected"));
			setTone(m_stateChip, QString());
		} else if (!canRead) {
			m_stateChip->setText(QStringLiteral("Read chat not allowed"));
			setTone(m_stateChip, QStringLiteral("warn"));
		} else {
			m_stateChip->setText(activityfmt::eventSubChipText(es));
			setTone(m_stateChip, activityfmt::eventSubChipTone(es));
		}
	}

	const bool hasLines = m_service->model()->rowCount() > 0;
	m_empty->setVisible(!hasLines);
	m_view->setVisible(hasLines);
	if (!hasLines) {
		if (!connected) {
			m_emptyText->setText(QStringLiteral("Sign in with Twitch in Settings › Connections to see your chat "
							    "here. Test messages work without signing in."));
			m_emptyAction->setVisible(true);
		} else if (!canRead) {
			m_emptyText->setText(QStringLiteral("Allow \"Read chat\" in Settings › Connections to see your chat."));
			m_emptyAction->setVisible(true);
		} else {
			m_emptyText->setText(es == EventSubState::Live
						     ? QStringLiteral("No messages yet. New messages appear here as they arrive.")
						     : QStringLiteral("Connecting to chat…"));
			m_emptyAction->setVisible(false);
		}
	}
	refreshComposer();
}

void ChatPage::refreshComposer()
{
	twitch::TwitchBroker *broker = m_service->broker();
	const bool asBot = m_sendAs->currentData().toBool();
	QString why;
	const bool can = broker && broker->canSendAs(asBot, &why);
	m_input->setEnabled(can && !m_sending);
	m_input->setPlaceholderText(can ? (asBot ? QStringLiteral("Message as %1")
							   .arg(broker->botIdentity().displayName.isEmpty()
									? broker->botIdentity().login
									: broker->botIdentity().displayName)
						 : QStringLiteral("Send a message to your chat"))
					: why);
	m_input->setToolTip(can ? QString() : why);
	const int len = m_input->text().trimmed().size();
	m_counter->setText(len > 0 ? QStringLiteral("%1/500").arg(len) : QString());
	setTone(m_counter, len > 450 ? QStringLiteral("warn") : QString());
	const int wait = broker ? broker->sendCooldownSec(asBot) : 0;
	m_send->setEnabled(can && !m_sending && len > 0 && wait == 0);
	m_send->setText(m_sending ? QStringLiteral("Sending…") : wait > 0 ? QStringLiteral("Wait %1 s").arg(wait)
								       : QStringLiteral("Send"));
	if (wait > 0) {
		if (!m_cooldownTick) {
			m_cooldownTick = new QTimer(this);
			m_cooldownTick->setSingleShot(true);
			m_cooldownTick->setInterval(1000);
			connect(m_cooldownTick, &QTimer::timeout, this, &ChatPage::refreshComposer);
		}
		if (!m_cooldownTick->isActive())
			m_cooldownTick->start();
	}
}

void ChatPage::send()
{
	twitch::TwitchBroker *broker = m_service->broker();
	const QString text = m_input->text().trimmed();
	const bool asBot = m_sendAs->currentData().toBool();
	if (!broker || text.isEmpty() || m_sending || !m_send->isEnabled())
		return;
	if (!g_sendConfirmed) {
		const QString who = asBot ? QStringLiteral("the bot account") : QStringLiteral("you");
		if (!confirm(this, QStringLiteral("Send to your Twitch chat?"),
			     QStringLiteral("This message goes to your channel's chat as %1, where everyone can read it. "
					    "Spindle Studio won't ask again until it restarts.")
				     .arg(who),
			     QStringLiteral("Send"), false))
			return;
		g_sendConfirmed = true;
	}
	m_sending = true;
	refreshComposer();
	setStatus(QString(), QString());
	QPointer<ChatPage> self(this);
	broker->sendChat(text, asBot, m_replyTo, [self, text](const twitch::HelixResult &r) {
		if (!self)
			return;
		self->m_sending = false;
		if (r.ok) {
			if (self->m_input->text().trimmed() == text)
				self->m_input->clear();
			self->setReply(QString(), QString());
			self->setStatus(QString(), QString());
		} else if (r.uncertain) {
			self->setStatus(QStringLiteral("Twitch did not confirm this message. It may or may not have been sent; "
						       "check the chat before sending it again. Spindle Studio does not retry "
						       "by itself."),
					QStringLiteral("warn"));
		} else {
			self->setStatus(QStringLiteral("Not sent: %1").arg(r.error), QStringLiteral("error"));
		}
		self->refreshComposer();
		self->m_input->setFocus();
	});
}

void ChatPage::setStatus(const QString &text, const QString &tone)
{
	m_status->setText(text);
	setTone(m_status, tone);
	m_status->setVisible(!text.isEmpty());
}

void ChatPage::setReply(const QString &messageId, const QString &userName)
{
	m_replyTo = messageId;
	m_replyText->setText(messageId.isEmpty() ? QString() : QStringLiteral("Replying to %1").arg(userName));
	m_replyBar->setVisible(!messageId.isEmpty());
	if (!messageId.isEmpty())
		m_input->setFocus();
}

void ChatPage::showViewer(const QString &login, const QString &displayName)
{
	m_filter->setViewer(login);
	if (!m_viewerChip)
		return;
	const QString name = displayName.trimmed().isEmpty() ? login : displayName.trimmed();
	m_viewerChip->setVisible(!login.trimmed().isEmpty());
	m_viewerChip->setText(QStringLiteral("Only %1").arg(name));
	m_viewerChip->setToolTip(QStringLiteral("Showing only messages from %1 (@%2). Click to show everyone again.")
					 .arg(name, login.trimmed().toLower()));
	m_viewerChip->setAccessibleName(QStringLiteral("Showing only %1. Show everyone").arg(name));
}

QString ChatPage::viewerFilter() const
{
	return m_filter->viewer();
}

ChatQuickActions ChatPage::quickActionsFor(const chat::ChatLine &line) const
{
	ChatQuickActions a;
	if (line.type != chat::ChatLine::Type::Message)
		return a;
	twitch::TwitchBroker *broker = m_service->broker();
	QString why;
	const bool canMod = broker && broker->canModerate(&why);
	const bool self = broker && line.userId == broker->identity().id;
	a.reply = m_input && m_input->isEnabled();
	a.replyEnabled = a.reply && !line.test && !line.deleted && !line.messageId.isEmpty();
	a.moderate = canMod;
	const bool target = canMod && !line.test && !self && line.role != twitch::ChatRole::Broadcaster;
	a.timeoutEnabled = target;
	a.deleteEnabled = target && !line.deleted;
	if (line.test)
		a.why = QStringLiteral("Test message: reply and moderation are not available");
	else if (self)
		a.why = QStringLiteral("This is your own message");
	else if (line.role == twitch::ChatRole::Broadcaster)
		a.why = QStringLiteral("The broadcaster cannot be moderated");
	else if (line.deleted)
		a.why = QStringLiteral("This message has been deleted");
	else if (!canMod)
		a.why = why;
	return a;
}

void ChatPage::showLineMenu(const chat::ChatLine &line, const QPoint &globalPos)
{
	QMenu menu(this);
	const bool message = line.type == chat::ChatLine::Type::Message;
	twitch::TwitchBroker *broker = m_service->broker();
	const ChatQuickActions quick = quickActionsFor(line);

	if (line.test) {
		QAction *note = menu.addAction(QStringLiteral("Test message: reply and moderation are not available"));
		note->setEnabled(false);
		menu.addSeparator();
	}
	QAction *copyText = menu.addAction(QStringLiteral("Copy message"));
	connect(copyText, &QAction::triggered, this, [text = line.text]() {
		if (QClipboard *cb = QGuiApplication::clipboard())
			cb->setText(text);
	});
	if (message) {
		QAction *copyName = menu.addAction(QStringLiteral("Copy name"));
		connect(copyName, &QAction::triggered, this, [login = line.login]() {
			if (QClipboard *cb = QGuiApplication::clipboard())
				cb->setText(login);
		});
		QAction *reply = menu.addAction(QStringLiteral("Reply"));
		reply->setShortcut(QKeySequence(Qt::Key_R));
		reply->setEnabled(quick.replyEnabled);
		connect(reply, &QAction::triggered, this,
			[this, id = line.messageId, name = line.name]() { setReply(id, name); });

		QString why;
		const bool canMod = broker && broker->canModerate(&why);
		menu.addSeparator();
		auto modAction = [&](const QString &text, const QString &action, int seconds) {
			QAction *a = menu.addAction(text);
			a->setEnabled(action == QLatin1String("delete") ? quick.deleteEnabled : quick.timeoutEnabled);
			if (action == QLatin1String("delete"))
				a->setShortcut(QKeySequence(Qt::Key_Delete));
			else if (action == QLatin1String("timeout") && seconds == ChatView::kQuickTimeoutSeconds)
				a->setShortcut(QKeySequence(Qt::Key_T));
			if (!canMod)
				a->setToolTip(why);
			connect(a, &QAction::triggered, this,
				[this, l = line, action, seconds]() { moderate(l, action, seconds); });
		};
		modAction(QStringLiteral("Delete message…"), QStringLiteral("delete"), 0);
		modAction(QStringLiteral("Time out 1 minute…"), QStringLiteral("timeout"), 60);
		modAction(QStringLiteral("Time out 10 minutes…"), QStringLiteral("timeout"), 600);
		modAction(QStringLiteral("Time out 1 hour…"), QStringLiteral("timeout"), 3600);
		modAction(QStringLiteral("Ban…"), QStringLiteral("ban"), 0);
		if (!canMod) {
			QAction *hint = menu.addAction(why);
			hint->setEnabled(false);
		}
	}
	menu.setToolTipsVisible(true);
	menu.exec(globalPos);
}

void ChatPage::moderate(const chat::ChatLine &line, const QString &action, int seconds)
{
	twitch::TwitchBroker *broker = m_service->broker();
	if (!broker || line.test)
		return;
	QString title, text, accept;
	if (action == QLatin1String("delete")) {
		title = QStringLiteral("Delete this message?");
		text = QStringLiteral("The message from %1 is removed from your chat for everyone.").arg(line.name);
		accept = QStringLiteral("Delete message");
	} else if (action == QLatin1String("timeout")) {
		title = QStringLiteral("Time out %1?").arg(line.name);
		text = QStringLiteral("%1 cannot chat for %2. Their recent messages are removed from your chat.")
			       .arg(line.name, durationText(seconds));
		accept = QStringLiteral("Time out");
	} else {
		title = QStringLiteral("Ban %1?").arg(line.name);
		text = QStringLiteral("%1 can no longer chat in your channel until you unban them on Twitch.").arg(line.name);
		accept = QStringLiteral("Ban");
	}
	if (!confirm(this, title, text + QStringLiteral(" This is sent to Twitch now."), accept, true))
		return;
	QPointer<ChatPage> self(this);
	auto done = [self, name = line.name, action, seconds](const twitch::HelixResult &r) {
		if (!self)
			return;
		chat::ChatModel *model = self->m_service->model();
		if (r.ok) {
			if (action == QLatin1String("delete"))
				model->addSystemLine(QStringLiteral("You deleted a message from %1.").arg(name));
			else if (action == QLatin1String("timeout"))
				model->addSystemLine(QStringLiteral("You timed out %1 for %2.").arg(name, durationText(seconds)));
			else
				model->addSystemLine(QStringLiteral("You banned %1.").arg(name));
			self->setStatus(QString(), QString());
		} else if (r.uncertain) {
			self->setStatus(QStringLiteral("Twitch did not confirm the action on %1. Check the chat before trying "
						       "again; Spindle Studio does not retry by itself.")
						.arg(name),
					QStringLiteral("warn"));
		} else {
			self->setStatus(QStringLiteral("Not done: %1").arg(r.error), QStringLiteral("error"));
		}
	};
	if (action == QLatin1String("delete"))
		broker->deleteChatMessage(line.messageId, done);
	else
		broker->banOrTimeout(line.userId, action == QLatin1String("timeout") ? seconds : 0, QString(), done);
}

} // namespace spindle::ui

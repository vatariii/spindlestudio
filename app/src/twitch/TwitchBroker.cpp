// SPDX-License-Identifier: GPL-2.0-or-later
#include "twitch/TwitchBroker.hpp"

#include "core/Log.hpp"
#include "core/SecretStore.hpp"
#include "twitch/EventSubClient.hpp"
#include "twitch/TwitchApi.hpp"
#include "twitch/TwitchAuth.hpp"
#include "twitch/TwitchScopes.hpp"

#include <QDateTime>
#include <QPointer>
#include <QTimer>
#include <QUuid>

#include <optional>

namespace spindle::twitch {

namespace {
TwitchBroker *g_instance = nullptr;
const char *const kStreamKeyScope = "channel:read:stream_key";
} // namespace

TwitchBroker::TwitchBroker(QObject *parent)
	: QObject(parent),
	  m_auth(new TwitchAuth(this)),
	  m_api(new TwitchApi(m_auth, this)),
	  m_eventSub(new EventSubClient(m_api, this)),
	  m_botAuth(new TwitchAuth(this)),
	  m_botApi(new TwitchApi(m_botAuth, this))
{
	m_botAuth->setStorageNames(QStringLiteral("twitch/bot"), QStringLiteral("twitch/bot-qa-test"));
	if (g_instance) {
		// One broker per process: Twitch allows few EventSub connections, and
		// two brokers would race over the stored refresh token.
		log::error("[twitch] a second TwitchBroker was created; only one may exist per process");
		Q_ASSERT(!g_instance);
	} else {
		g_instance = this;
	}
	qRegisterMetaType<ActivityEvent>();
	qRegisterMetaType<TwitchIdentity>();
	qRegisterMetaType<ConnectionState>();
	qRegisterMetaType<EventSubState>();

	connect(m_auth, &TwitchAuth::stateChanged, this, [this](ConnectionState state, const QString &detail) {
		onAuthState(state);
		emit stateChanged(state, detail);
	});
	connect(m_auth, &TwitchAuth::identityChanged, this, [this](const TwitchIdentity &identity) {
		onIdentity(identity);
		emit identityChanged(identity);
	});
	connect(m_auth, &TwitchAuth::deviceCode, this, &TwitchBroker::deviceCode);
	connect(m_auth, &TwitchAuth::accountChanged, this, &TwitchBroker::accountChanged);
	connect(m_eventSub, &EventSubClient::stateChanged, this, &TwitchBroker::eventSubStateChanged);
	connect(m_eventSub, &EventSubClient::subscriptionStatus, this, &TwitchBroker::subscriptionStatus);
	connect(m_eventSub, &EventSubClient::activity, this, &TwitchBroker::record);
	connect(m_botAuth, &TwitchAuth::stateChanged, this, &TwitchBroker::botStateChanged);
	connect(m_botAuth, &TwitchAuth::deviceCode, this, &TwitchBroker::botDeviceCode);
	connect(m_botAuth, &TwitchAuth::identityChanged, this, [this](const TwitchIdentity &bot) {
		const TwitchIdentity me = m_auth->identity();
		if (bot.isValid() && me.isValid() && bot.id == me.id) {
			// One account for both roles would blur who said what.
			log::warn("[twitch] the bot sign-in is the broadcaster's own account; signed the bot out");
			m_botAuth->signOut(false);
			emit botStateChanged(ConnectionState::Error,
					     QStringLiteral("The bot must be a different Twitch account than yours. Sign in "
							    "with the bot account."));
			return;
		}
		emit botIdentityChanged(bot);
	});
	connect(m_eventSub, &EventSubClient::revoked, this, [this](const QString &, const QString &status) {
		// The user withdrew the app's access on Twitch: the token is likely
		// gone too, so check it now rather than at the next hourly validation.
		if (status == QLatin1String("authorization_revoked"))
			m_auth->validateNow();
	});
}

TwitchBroker::~TwitchBroker()
{
	// Reverse order of construction: EventSub uses the API, the API uses auth.
	delete m_botApi;
	m_botApi = nullptr;
	delete m_botAuth;
	m_botAuth = nullptr;
	delete m_eventSub;
	m_eventSub = nullptr;
	delete m_api;
	m_api = nullptr;
	delete m_auth;
	m_auth = nullptr;
	if (g_instance == this)
		g_instance = nullptr;
}

TwitchBroker *TwitchBroker::instance()
{
	return g_instance;
}

void TwitchBroker::setClientId(const QString &clientId)
{
	const QString id = clientId.trimmed();
	if (id == m_auth->clientId())
		return;
	m_auth->setClientId(id);
	m_botAuth->setClientId(id);
	emit clientIdChanged(id);
}

QString TwitchBroker::clientId() const
{
	return m_auth->clientId();
}

void TwitchBroker::start()
{
	if (m_started)
		return;
	m_started = true;
	m_auth->loadStored();
	m_botAuth->loadStored();
}

void TwitchBroker::shutdown()
{
	m_eventSub->stop();
}

ConnectionState TwitchBroker::state() const
{
	return m_auth->state();
}

QString TwitchBroker::stateDetail() const
{
	return m_auth->stateDetail();
}

EventSubState TwitchBroker::eventSubState() const
{
	return m_eventSub->state();
}

QString TwitchBroker::eventSubDetail() const
{
	return m_eventSub->stateDetail();
}

TwitchIdentity TwitchBroker::identity() const
{
	return m_auth->identity();
}

QStringList TwitchBroker::grantedScopes() const
{
	return m_auth->grantedScopes();
}

bool TwitchBroker::hasScope(const QString &scope) const
{
	return m_auth->hasScope(scope);
}

QStringList TwitchBroker::revokedEventTypes() const
{
	return m_eventSub->revokedTypes();
}

QList<ActivityEvent> TwitchBroker::recentActivity() const
{
	return QList<ActivityEvent>(m_recent.begin(), m_recent.end());
}

void TwitchBroker::clearRecentActivity()
{
	m_recent.clear();
	emit activityCleared();
}

void TwitchBroker::signIn(const QStringList &scopeGroups)
{
	m_auth->startDeviceFlow(scopesForGroups(scopeGroups));
}

void TwitchBroker::addPermissions(const QStringList &scopeGroups)
{
	QStringList groups = grantedGroups();
	for (const QString &g : scopeGroups)
		if (!groups.contains(g))
			groups << g;
	signIn(groups);
}

QStringList TwitchBroker::grantedGroups() const
{
	return twitch::grantedGroups(m_auth->grantedScopes());
}

void TwitchBroker::cancelSignIn()
{
	m_auth->cancel();
}

void TwitchBroker::signOut()
{
	m_eventSub->stop();
	m_eventSubUserId.clear();
	m_eventSubScopes.clear();
	m_auth->signOut(true);
}

void TwitchBroker::validateNow()
{
	m_auth->validateNow();
}

void TwitchBroker::fetchStreamKeyToStore()
{
	if (m_streamKeyRunning)
		return;
	if (m_auth->state() != ConnectionState::Connected || !m_auth->isValidated()) {
		emit streamKeyFailed(QStringLiteral("Sign in to Twitch first."));
		return;
	}
	if (!m_auth->hasScope(QString::fromLatin1(kStreamKeyScope))) {
		emit streamKeyFailed(QStringLiteral("This sign-in does not include the Stream key permission. Sign out, "
						    "enable Stream key, and sign in again."));
		return;
	}
	m_streamKeyRunning = true;
	QPointer<TwitchBroker> self(this);
	m_api->getStreamKey([self](std::optional<QString> key, const QString &error) {
		if (!self)
			return;
		self->m_streamKeyRunning = false;
		if (!key) {
			emit self->streamKeyFailed(error);
			return;
		}
		QString storeError;
		const bool stored = secrets::write(QString::fromLatin1(kStreamKeySecret), key->toUtf8(), &storeError);
		key.reset();
		if (!stored) {
			emit self->streamKeyFailed(QStringLiteral("Could not save the stream key: %1").arg(storeError));
			return;
		}
		log::info("[twitch] stream key saved to the Windows Credential Manager");
		emit self->streamKeyStored();
	});
}

void TwitchBroker::injectFakeEvent(ActivityEvent event)
{
	if (event.type.isEmpty()) {
		log::warn("[twitch] test event without a type ignored");
		return;
	}
	event.fake = true; // always: injected events can never pass for real ones
	if (event.id.isEmpty())
		event.id = QStringLiteral("fake-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
	if (!event.timestamp.isValid())
		event.timestamp = QDateTime::currentDateTimeUtc();
	log::info("[twitch] test event added (%s)", event.type.left(80).toUtf8().constData());
	record(event);
}

void TwitchBroker::onAuthState(ConnectionState state)
{
	switch (state) {
	case ConnectionState::Connected:
		startEventSubIfReady();
		break;
	case ConnectionState::SignedOut:
	case ConnectionState::NeedsClientId:
	case ConnectionState::Expired:
		if (m_eventSub->isRunning() || m_eventSub->state() != EventSubState::Disconnected)
			m_eventSub->stop();
		m_eventSubUserId.clear();
		m_eventSubScopes.clear();
		break;
	case ConnectionState::AwaitingUser:
	case ConnectionState::Authorizing:
	case ConnectionState::Refreshing:
	case ConnectionState::Error:
		// Transient: a running EventSub connection keeps going.
		break;
	}
}

void TwitchBroker::onIdentity(const TwitchIdentity &identity)
{
	Q_UNUSED(identity);
	startEventSubIfReady();
}

void TwitchBroker::startEventSubIfReady()
{
	if (m_auth->state() != ConnectionState::Connected || !m_auth->isValidated())
		return;
	const TwitchIdentity id = m_auth->identity();
	if (!id.isValid())
		return;
	if (m_eventSub->isRunning() && m_eventSubUserId == id.id && m_eventSubScopes == id.scopes)
		return;
	m_eventSubUserId = id.id;
	m_eventSubScopes = id.scopes;
	m_eventSub->connectToTwitch(id, id.scopes);
}

void TwitchBroker::record(const ActivityEvent &event)
{
	// Chat lines and chat housekeeping go to the chat model only; the
	// activity history keeps channel events.
	if (listedInActivity(event)) {
		m_recent.push_back(event);
		while (int(m_recent.size()) > kRecentCapacity)
			m_recent.pop_front();
	}
	emit activity(event);
}

// --- bot -------------------------------------------------------------------

ConnectionState TwitchBroker::botState() const
{
	return m_botAuth->state();
}

QString TwitchBroker::botStateDetail() const
{
	return m_botAuth->stateDetail();
}

TwitchIdentity TwitchBroker::botIdentity() const
{
	return m_botAuth->identity();
}

bool TwitchBroker::botReady() const
{
	return m_botAuth->state() == ConnectionState::Connected && m_botAuth->isValidated() &&
	       m_botAuth->identity().isValid() && m_botAuth->hasScope(QStringLiteral("user:write:chat")) &&
	       m_botAuth->identity().id != m_auth->identity().id;
}

void TwitchBroker::botSignIn()
{
	m_botAuth->startDeviceFlow(botScopes());
}

void TwitchBroker::botCancelSignIn()
{
	m_botAuth->cancel();
}

void TwitchBroker::botSignOut()
{
	m_botAuth->signOut(true);
}

// --- chat writes -------------------------------------------------------------

namespace {
// Twitch allows 20 messages per 30 s for a normal sender (100 for the
// broadcaster and moderators). Spindle Studio stays at the lower limit.
constexpr int kSendWindowMs = 30000;
constexpr int kSendLimit = 20;

void failLater(QObject *ctx, const TwitchBroker::Done &done, const QString &why)
{
	HelixResult r;
	r.error = why;
	QTimer::singleShot(0, ctx, [done, r]() { done(r); });
}
} // namespace

bool TwitchBroker::canSendAs(bool asBot, QString *why) const
{
	auto no = [why](const QString &w) {
		if (why)
			*why = w;
		return false;
	};
	if (!m_auth->identity().isValid() || m_auth->state() != ConnectionState::Connected)
		return no(QStringLiteral("Sign in to Twitch first."));
	if (asBot) {
		if (!botReady())
			return no(QStringLiteral("The bot account is not signed in."));
		return true;
	}
	if (!m_auth->hasScope(QStringLiteral("user:write:chat")))
		return no(QStringLiteral("Add the \"Send chat as you\" permission in Settings → Connections."));
	return true;
}

int TwitchBroker::sendCooldownSec(bool asBot) const
{
	const auto &times = m_sendTimes[asBot ? 1 : 0];
	const qint64 now = QDateTime::currentMSecsSinceEpoch();
	int inWindow = 0;
	for (qint64 t : times)
		if (now - t < kSendWindowMs)
			++inWindow;
	if (inWindow < kSendLimit || times.empty())
		return 0;
	// The oldest message in the window has to age out.
	for (qint64 t : times)
		if (now - t < kSendWindowMs)
			return int((kSendWindowMs - (now - t)) / 1000) + 1;
	return 0;
}

bool TwitchBroker::takeSendSlot(bool asBot)
{
	auto &times = m_sendTimes[asBot ? 1 : 0];
	const qint64 now = QDateTime::currentMSecsSinceEpoch();
	while (!times.empty() && now - times.front() >= kSendWindowMs)
		times.pop_front();
	if (int(times.size()) >= kSendLimit)
		return false;
	times.push_back(now);
	return true;
}

void TwitchBroker::sendChat(const QString &text, bool asBot, const QString &replyParentId, Done done)
{
	QString why;
	const QString msg = text.trimmed();
	if (!canSendAs(asBot, &why))
		return failLater(this, done, why);
	if (msg.isEmpty())
		return failLater(this, done, QStringLiteral("The message is empty."));
	if (msg.size() > kMaxChatChars)
		return failLater(this, done, QStringLiteral("Twitch allows at most 500 characters."));
	if (!takeSendSlot(asBot))
		return failLater(this, done,
				 QStringLiteral("Sending paused for %1 s to stay inside Twitch's chat limit.")
					 .arg(sendCooldownSec(asBot)));
	const QString broadcaster = m_auth->identity().id;
	const QString sender = asBot ? m_botAuth->identity().id : broadcaster;
	TwitchApi *api = asBot ? m_botApi : m_api;
	const QString who = asBot ? QStringLiteral("bot") : QStringLiteral("broadcaster");
	QPointer<TwitchBroker> self(this);
	api->sendChatMessage(broadcaster, sender, msg, replyParentId, [self, done, who, len = msg.size()](const HelixResult &r) {
		if (self)
			emit self->writeAttempted(QStringLiteral("chat.send"), r.ok, r.uncertain,
						  QStringLiteral("%1, %2 characters").arg(who, QString::number(len)));
		log::info("[twitch] chat message as %s: %s", who.toUtf8().constData(),
			  r.ok ? "sent" : (r.uncertain ? "outcome unknown" : "not sent"));
		done(r);
	});
}

bool TwitchBroker::canModerate(QString *why) const
{
	if (!m_auth->identity().isValid() || m_auth->state() != ConnectionState::Connected) {
		if (why)
			*why = QStringLiteral("Sign in to Twitch first.");
		return false;
	}
	if (!m_auth->hasScope(QStringLiteral("moderator:manage:chat_messages")) ||
	    !m_auth->hasScope(QStringLiteral("moderator:manage:banned_users"))) {
		if (why)
			*why = QStringLiteral("Add the \"Moderate chat\" permission in Settings → Connections.");
		return false;
	}
	return true;
}

void TwitchBroker::deleteChatMessage(const QString &messageId, Done done)
{
	QString why;
	if (!canModerate(&why))
		return failLater(this, done, why);
	const QString me = m_auth->identity().id;
	QPointer<TwitchBroker> self(this);
	m_api->deleteChatMessage(me, me, messageId, [self, done](const HelixResult &r) {
		if (self)
			emit self->writeAttempted(QStringLiteral("chat.delete"), r.ok, r.uncertain, QString());
		done(r);
	});
}

void TwitchBroker::banOrTimeout(const QString &userId, int seconds, const QString &reason, Done done)
{
	QString why;
	if (!canModerate(&why))
		return failLater(this, done, why);
	if (userId.isEmpty() || userId == m_auth->identity().id)
		return failLater(this, done, QStringLiteral("That account cannot be moderated."));
	const QString me = m_auth->identity().id;
	QPointer<TwitchBroker> self(this);
	m_api->banUser(me, me, userId, seconds, reason, [self, done, seconds](const HelixResult &r) {
		if (self)
			emit self->writeAttempted(seconds > 0 ? QStringLiteral("chat.timeout") : QStringLiteral("chat.ban"), r.ok,
						  r.uncertain, seconds > 0 ? QStringLiteral("%1 s").arg(seconds) : QString());
		done(r);
	});
}

void TwitchBroker::unban(const QString &userId, Done done)
{
	QString why;
	if (!canModerate(&why))
		return failLater(this, done, why);
	const QString me = m_auth->identity().id;
	QPointer<TwitchBroker> self(this);
	m_api->unbanUser(me, me, userId, [self, done](const HelixResult &r) {
		if (self)
			emit self->writeAttempted(QStringLiteral("chat.unban"), r.ok, r.uncertain, QString());
		done(r);
	});
}

} // namespace spindle::twitch

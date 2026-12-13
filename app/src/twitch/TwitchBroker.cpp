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
	  m_eventSub(new EventSubClient(m_api, this))
{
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
	m_recent.push_back(event);
	while (int(m_recent.size()) > kRecentCapacity)
		m_recent.pop_front();
	emit activity(event);
}

} // namespace spindle::twitch

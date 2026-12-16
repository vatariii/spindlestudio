// SPDX-License-Identifier: GPL-2.0-or-later
#include "twitch/TwitchAuth.hpp"

#include "core/Log.hpp"
#include "core/SecretStore.hpp"
#include "twitch/TwitchHttp.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>

#include <algorithm>
#include <iterator>
#include <optional>
#include <utility>

namespace spindle::twitch {

namespace {

// Network failure backoff: 5 s, 15 s, 60 s, then every 5 minutes.
const int kBackoffSec[] = {5, 15, 60, 300};
constexpr int kValidateIntervalMs = 60 * 60 * 1000;
constexpr qint64 kRefreshLeadSec = 5 * 60;
constexpr qint64 kMinRefreshDelaySec = 60;
constexpr qint64 kMaxTimerDelaySec = 24 * 3600;
constexpr int kMinPollSec = 1;
constexpr int kMaxPollSec = 60;
constexpr int kDefaultDeviceExpirySec = 1800;
const char *const kDeviceGrant = "urn:ietf:params:oauth:grant-type:device_code";

QStringList toStringList(const QJsonValue &v)
{
	QStringList out;
	if (v.isArray()) {
		for (const QJsonValue &item : v.toArray())
			if (!item.toString().isEmpty())
				out << item.toString();
	} else if (v.isString()) {
		out = v.toString().split(QLatin1Char(' '), Qt::SkipEmptyParts);
	}
	out.removeDuplicates();
	std::sort(out.begin(), out.end());
	return out;
}

QDateTime nowUtc()
{
	return QDateTime::currentDateTimeUtc();
}

} // namespace

TwitchAuth::TwitchAuth(QObject *parent)
	: QObject(parent),
	  m_nam(new QNetworkAccessManager(this)),
	  m_idBase(QStringLiteral("https://id.twitch.tv")),
	  m_helixBase(QStringLiteral("https://api.twitch.tv/helix"))
{
	m_nam->setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);

	m_pollTimer.setSingleShot(true);
	connect(&m_pollTimer, &QTimer::timeout, this, &TwitchAuth::pollToken);

	m_validateTimer.setInterval(kValidateIntervalMs);
	connect(&m_validateTimer, &QTimer::timeout, this, [this]() { validate(ValidateReason::Periodic); });

	m_refreshTimer.setSingleShot(true);
	connect(&m_refreshTimer, &QTimer::timeout, this, [this]() { refreshNow(); });

	m_retryTimer.setSingleShot(true);
	connect(&m_retryTimer, &QTimer::timeout, this, [this]() {
		const Retry what = m_retry;
		m_retry = Retry::None;
		switch (what) {
		case Retry::Validate:
			validate(m_validated ? ValidateReason::Periodic : ValidateReason::Startup);
			break;
		case Retry::Refresh:
			refreshNow();
			break;
		case Retry::Poll:
			pollToken();
			break;
		case Retry::None:
			break;
		}
	});
}

void TwitchAuth::setStorageNames(const QString &name, const QString &testName)
{
	const bool testing = m_secretName == m_testSecretName;
	m_secretName = testing ? testName : name;
	m_testSecretName = testName;
}

TwitchAuth::~TwitchAuth()
{
	// Replies still in flight belong to m_nam and are deleted with it; the
	// generation bump makes any late completion a no-op.
	m_flowActive = false;
	++m_flowGeneration;
	secrets::wipe(m_accessToken);
	secrets::wipe(m_refreshToken);
}

// --- configuration ---------------------------------------------------------

void TwitchAuth::setClientId(const QString &clientId)
{
	const QString id = clientId.trimmed();
	if (id == m_clientId)
		return;
	m_clientId = id;
	log::info("[twitch] client id %s", id.isEmpty() ? "cleared" : "set");
	if (m_state == ConnectionState::SignedOut || m_state == ConnectionState::NeedsClientId ||
	    m_state == ConnectionState::Expired || m_state == ConnectionState::Error)
		settleIdle(QString());
}

bool TwitchAuth::setEndpointsForTesting(const QUrl &idBase, const QUrl &helixBase)
{
	if (!http::isAllowedEndpoint(idBase) || !http::isAllowedEndpoint(helixBase)) {
		log::warn("[twitch] test endpoints refused: only https, or http on a loopback address, is allowed");
		return false;
	}
	m_idBase = idBase;
	m_helixBase = helixBase;
	// A test instance never reads or writes the real saved sign-in.
	m_secretName = m_testSecretName;
	log::info("[twitch] using test endpoints on %s and %s", idBase.host().toUtf8().constData(),
		  helixBase.host().toUtf8().constData());
	return true;
}

QString TwitchAuth::apiClientId() const
{
	// Helix needs the Client-Id the token was issued to.
	return m_tokenClientId.isEmpty() ? m_clientId : m_tokenClientId;
}

// --- state -----------------------------------------------------------------

void TwitchAuth::setState(ConnectionState state, const QString &detail)
{
	if (state == m_state && detail == m_detail)
		return;
	const bool changed = state != m_state;
	m_state = state;
	m_detail = detail;
	if (changed)
		log::info("[twitch] auth state: %s", connectionStateName(state).toUtf8().constData());
	emit stateChanged(state, detail);
}

QString TwitchAuth::connectedDetail() const
{
	const QString who = m_identity.displayName.isEmpty() ? m_identity.login : m_identity.displayName;
	return who.isEmpty() ? QStringLiteral("Signed in") : QStringLiteral("Signed in as %1").arg(who);
}

void TwitchAuth::settleIdle(const QString &detail)
{
	if (!m_accessToken.isEmpty() && m_validated) {
		setState(ConnectionState::Connected, connectedDetail());
		return;
	}
	if (m_clientId.isEmpty()) {
		setState(ConnectionState::NeedsClientId,
			 detail.isEmpty() ? QStringLiteral("Enter the Client ID of your Twitch application to sign in.")
					  : detail);
		return;
	}
	if (m_sessionExpired) {
		setState(ConnectionState::Expired,
			 detail.isEmpty() ? QStringLiteral("Your Twitch sign-in expired. Sign in again to reconnect.") : detail);
		return;
	}
	setState(ConnectionState::SignedOut, detail);
}

// --- device flow -----------------------------------------------------------

QNetworkReply *TwitchAuth::postForm(const QString &path, const QByteArray &body)
{
	QNetworkRequest req = http::makeRequest(http::join(m_idBase, path));
	req.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/x-www-form-urlencoded"));
	QNetworkReply *reply = m_nam->post(req, body);
	http::guard(reply);
	return reply;
}

void TwitchAuth::startDeviceFlow(const QStringList &scopes)
{
	if (m_clientId.isEmpty()) {
		setState(ConnectionState::NeedsClientId,
			 QStringLiteral("Enter the Client ID of your Twitch application first."));
		return;
	}
	stopDeviceFlow();
	QStringList sorted = scopes;
	sorted.removeDuplicates();
	std::sort(sorted.begin(), sorted.end());
	m_requestedScopes = sorted;
	m_flowActive = true;
	m_pollIntervalSec = 5;
	resetBackoff();
	log::info("[twitch] starting device sign-in for %d scope(s)", int(sorted.size()));
	setState(ConnectionState::Authorizing, QStringLiteral("Asking Twitch for a sign-in code…"));
	requestDeviceCode();
}

void TwitchAuth::requestDeviceCode()
{
	const int generation = m_flowGeneration;
	QNetworkReply *reply = postForm(
		QStringLiteral("/oauth2/device"),
		http::formBody({{QStringLiteral("client_id"), m_clientId},
				{QStringLiteral("scopes"), m_requestedScopes.join(QLatin1Char(' '))}}));
	m_flowReply = reply;
	connect(reply, &QNetworkReply::finished, this,
		[this, reply, generation]() { onDeviceCodeReply(reply, generation); });
}

void TwitchAuth::onDeviceCodeReply(QNetworkReply *reply, int generation)
{
	reply->deleteLater();
	if (generation != m_flowGeneration || !m_flowActive)
		return;
	m_flowReply = nullptr;
	const http::Response r = http::readReply(reply);
	if (r.networkError) {
		m_flowActive = false;
		log::warn("[twitch] could not request a sign-in code: %s", r.errorText.toUtf8().constData());
		setState(ConnectionState::Error, QStringLiteral("Could not reach Twitch: %1").arg(r.errorText));
		return;
	}
	if (r.status != 200) {
		m_flowActive = false;
		const QString msg = r.message();
		log::warn("[twitch] sign-in code refused: HTTP %d %s", r.status, msg.toUtf8().constData());
		QString text;
		if (msg.contains(QLatin1String("client"), Qt::CaseInsensitive))
			text = QStringLiteral("Twitch did not accept the Client ID (%1). Check that it belongs to a Public "
					      "application with the Device Code flow enabled.")
				       .arg(msg);
		else
			text = QStringLiteral("Twitch refused the sign-in request (%1).")
				       .arg(msg.isEmpty() ? QStringLiteral("HTTP %1").arg(r.status) : msg);
		setState(ConnectionState::Error, text);
		return;
	}
	const QJsonObject o = r.json();
	const QString code = o.value(QStringLiteral("device_code")).toString();
	const QString userCode = o.value(QStringLiteral("user_code")).toString();
	const QString uri = o.value(QStringLiteral("verification_uri")).toString();
	if (code.isEmpty() || userCode.isEmpty() || uri.isEmpty() || !http::isAllowedEndpoint(QUrl(uri))) {
		m_flowActive = false;
		log::warn("[twitch] incomplete sign-in code response");
		setState(ConnectionState::Error, QStringLiteral("Twitch sent an incomplete sign-in code. Try again."));
		return;
	}
	log::registerSecret(code);
	m_deviceCode = code;
	m_userCode = userCode;
	m_verificationUri = uri;
	const int interval = o.value(QStringLiteral("interval")).toInt(5);
	m_pollIntervalSec = std::clamp(interval > 0 ? interval : 5, kMinPollSec, kMaxPollSec);
	int expiresIn = o.value(QStringLiteral("expires_in")).toInt(kDefaultDeviceExpirySec);
	if (expiresIn <= 0)
		expiresIn = kDefaultDeviceExpirySec;
	m_deviceExpiresAt = nowUtc().addSecs(expiresIn);
	log::info("[twitch] sign-in code issued; valid for %d s, polling every %d s", expiresIn, m_pollIntervalSec);
	emit deviceCode(m_userCode, m_verificationUri, expiresIn);
	setState(ConnectionState::AwaitingUser,
		 QStringLiteral("Enter the code on Twitch to approve Spindle Studio. This page updates by itself."));
	m_pollTimer.start(m_pollIntervalSec * 1000);
}

void TwitchAuth::pollToken()
{
	if (!m_flowActive || m_deviceCode.isEmpty())
		return;
	if (nowUtc() >= m_deviceExpiresAt) {
		stopDeviceFlow();
		log::info("[twitch] sign-in code expired before it was approved");
		if (!m_accessToken.isEmpty() && m_validated) {
			settleIdle(QString()); // the existing sign-in stays in use
			return;
		}
		setState(ConnectionState::Expired,
			 QStringLiteral("The sign-in code expired before it was approved. Press Sign in with Twitch to get "
					"a new code."));
		return;
	}
	const int generation = m_flowGeneration;
	QNetworkReply *reply =
		postForm(QStringLiteral("/oauth2/token"),
			 http::formBody({{QStringLiteral("client_id"), m_clientId},
					 {QStringLiteral("scopes"), m_requestedScopes.join(QLatin1Char(' '))},
					 {QStringLiteral("device_code"), m_deviceCode},
					 {QStringLiteral("grant_type"), QString::fromLatin1(kDeviceGrant)}}));
	m_flowReply = reply;
	connect(reply, &QNetworkReply::finished, this, [this, reply, generation]() { onPollReply(reply, generation); });
}

void TwitchAuth::onPollReply(QNetworkReply *reply, int generation)
{
	reply->deleteLater();
	if (generation != m_flowGeneration || !m_flowActive)
		return;
	m_flowReply = nullptr;
	const http::Response r = http::readReply(reply);
	if (r.networkError || r.status == 429 || r.status >= 500) {
		scheduleRetry(Retry::Poll, r.networkError ? QStringLiteral("sign-in poll failed (network)")
							  : QStringLiteral("sign-in poll failed (HTTP %1)").arg(r.status));
		return;
	}
	if (r.status == 200) {
		resetBackoff();
		stopDeviceFlow();
		acceptTokenResponse(r);
		return;
	}
	const QString msg = r.message();
	if (r.status == 400 && msg.contains(QLatin1String("authorization_pending"), Qt::CaseInsensitive)) {
		resetBackoff();
		m_pollTimer.start(m_pollIntervalSec * 1000);
		return;
	}
	if (r.status == 400 && msg.contains(QLatin1String("slow_down"), Qt::CaseInsensitive)) {
		// Not documented by Twitch; RFC 8628 says to add 5 seconds.
		m_pollIntervalSec = std::min(kMaxPollSec, m_pollIntervalSec + 5);
		log::info("[twitch] asked to slow down; polling every %d s", m_pollIntervalSec);
		m_pollTimer.start(m_pollIntervalSec * 1000);
		return;
	}
	stopDeviceFlow();
	log::warn("[twitch] sign-in not completed: HTTP %d %s", r.status, msg.toUtf8().constData());
	if (msg.contains(QLatin1String("invalid device code"), Qt::CaseInsensitive))
		setState(ConnectionState::Error,
			 QStringLiteral("This sign-in code was already used or is no longer valid. Start the sign-in again."));
	else
		setState(ConnectionState::Error,
			 QStringLiteral("Twitch did not complete the sign-in (%1). Start the sign-in again.")
				 .arg(msg.isEmpty() ? QStringLiteral("HTTP %1").arg(r.status) : msg));
}

void TwitchAuth::stopDeviceFlow()
{
	m_flowActive = false;
	++m_flowGeneration;
	m_pollTimer.stop();
	if (m_retry == Retry::Poll) {
		m_retryTimer.stop();
		m_retry = Retry::None;
	}
	if (m_flowReply) {
		QNetworkReply *reply = m_flowReply;
		m_flowReply = nullptr;
		reply->abort(); // its finished handler sees the new generation and only deletes it
		reply->deleteLater();
	}
	m_deviceCode.clear();
	m_userCode.clear();
	m_verificationUri.clear();
	m_deviceExpiresAt = QDateTime();
}

void TwitchAuth::cancel()
{
	if (!m_flowActive)
		return;
	stopDeviceFlow();
	log::info("[twitch] sign-in cancelled");
	settleIdle(QString());
}

void TwitchAuth::acceptTokenResponse(const http::Response &r)
{
	const QJsonObject o = r.json();
	const QString access = o.value(QStringLiteral("access_token")).toString();
	const QString refresh = o.value(QStringLiteral("refresh_token")).toString();
	if (access.isEmpty()) {
		log::warn("[twitch] token response without an access token");
		setState(ConnectionState::Error, QStringLiteral("Twitch sent an incomplete sign-in. Try again."));
		return;
	}
	stopTimers();
	setTokens(access, refresh);
	const int expiresIn = o.value(QStringLiteral("expires_in")).toInt();
	m_expiresAt = expiresIn > 0 ? nowUtc().addSecs(expiresIn) : QDateTime();
	m_tokenClientId = m_clientId;
	m_validated = false;
	m_sessionExpired = false;
	// The account is unknown until /validate answers. m_previousUserId keeps
	// the account of the earlier sign-in for the accountChanged check.
	m_identity = TwitchIdentity();
	m_identity.scopes = toStringList(o.value(QStringLiteral("scope")));
	m_identity.expiresAt = m_expiresAt;
	persist();
	log::info("[twitch] sign-in approved; %d scope(s) granted", int(m_identity.scopes.size()));
	setState(ConnectionState::Authorizing, QStringLiteral("Checking the new sign-in…"));
	validate(ValidateReason::SignIn);
}

// --- validate / refresh ----------------------------------------------------

void TwitchAuth::validateNow()
{
	if (m_accessToken.isEmpty())
		return;
	validate(m_validated ? ValidateReason::Periodic : ValidateReason::Startup);
}

void TwitchAuth::validate(ValidateReason reason)
{
	if (m_accessToken.isEmpty())
		return;
	const QString token = m_accessToken;
	QNetworkRequest req = http::makeRequest(http::join(m_idBase, QStringLiteral("/oauth2/validate")));
	req.setRawHeader(QByteArrayLiteral("Authorization"), QByteArrayLiteral("OAuth ") + token.toUtf8());
	QNetworkReply *reply = m_nam->get(req);
	http::guard(reply);
	connect(reply, &QNetworkReply::finished, this,
		[this, reply, reason, token]() { onValidateReply(reply, reason, token); });
}

void TwitchAuth::onValidateReply(QNetworkReply *reply, ValidateReason reason, const QString &token)
{
	reply->deleteLater();
	if (token != m_accessToken)
		return; // replaced by a refresh or a sign-out meanwhile
	const http::Response r = http::readReply(reply);
	if (r.networkError || r.status == 429 || r.status >= 500) {
		const QString why = r.networkError ? r.errorText : QStringLiteral("HTTP %1").arg(r.status);
		log::warn("[twitch] could not validate the token: %s", why.toUtf8().constData());
		const int delay = scheduleRetry(Retry::Validate, QStringLiteral("token validation failed"));
		const bool stillValid = m_validated && m_expiresAt.isValid() && nowUtc() < m_expiresAt;
		if (!stillValid)
			setState(ConnectionState::Error,
				 QStringLiteral("Could not reach Twitch to check your sign-in (%1). Retrying in %2 s.")
					 .arg(why)
					 .arg(delay));
		return;
	}
	if (r.status == 401) {
		log::info("[twitch] token is no longer valid");
		const bool mayRefresh = reason == ValidateReason::Startup || reason == ValidateReason::Periodic;
		if (mayRefresh && !m_refreshToken.isEmpty()) {
			refreshNow(); // a successful refresh validates the new token
			return;
		}
		if (reason == ValidateReason::SignIn)
			requireSignIn(QStringLiteral("Twitch did not accept the new sign-in. Try signing in again."));
		else
			requireSignIn(QStringLiteral("Your Twitch sign-in is no longer valid. Sign in again to reconnect."));
		return;
	}
	if (r.status != 200) {
		const QString msg = r.message();
		log::warn("[twitch] token validation returned HTTP %d %s", r.status, msg.toUtf8().constData());
		setState(ConnectionState::Error, QStringLiteral("Twitch could not check the sign-in (%1).")
							 .arg(msg.isEmpty() ? QStringLiteral("HTTP %1").arg(r.status) : msg));
		return;
	}

	resetBackoff();
	const QJsonObject o = r.json();
	const QString userId = o.value(QStringLiteral("user_id")).toString();
	const QString login = o.value(QStringLiteral("login")).toString();
	const QString tokenClient = o.value(QStringLiteral("client_id")).toString();
	const int expiresIn = o.value(QStringLiteral("expires_in")).toInt();
	if (userId.isEmpty() || login.isEmpty()) {
		log::warn("[twitch] validation response without a user");
		setState(ConnectionState::Error,
			 QStringLiteral("This token does not belong to a Twitch user. Sign out and sign in again."));
		return;
	}
	if (!tokenClient.isEmpty() && !m_clientId.isEmpty() && tokenClient != m_clientId)
		log::warn("[twitch] the saved sign-in was issued to a different Client ID; it is renewed and revoked with "
			  "the Client ID it was issued to");
	if (!tokenClient.isEmpty())
		m_tokenClientId = tokenClient;
	m_expiresAt = expiresIn > 0 ? nowUtc().addSecs(expiresIn) : QDateTime();

	const bool accountSwitched = !m_previousUserId.isEmpty() && userId != m_previousUserId;
	const QString oldLogin = m_previousLogin;
	const bool userChanged = m_identity.id != userId;
	m_identity.id = userId;
	m_identity.login = login;
	if (userChanged || m_identity.displayName.isEmpty())
		m_identity.displayName = login;
	if (userChanged)
		m_identity.profileImageUrl.clear();
	m_identity.scopes = toStringList(o.value(QStringLiteral("scopes")));
	m_identity.expiresAt = m_expiresAt;
	m_previousUserId = userId;
	m_previousLogin = login;
	m_validated = true;
	m_sessionExpired = false;
	persist();
	scheduleRefreshTimer();
	if (!m_validateTimer.isActive())
		m_validateTimer.start();
	log::info("[twitch] token valid; %d scope(s); expires in %d s", int(m_identity.scopes.size()), expiresIn);

	if (accountSwitched && reason == ValidateReason::SignIn) {
		log::warn("[twitch] signed in with a different Twitch account than the one used before");
		emit accountChanged(oldLogin, login);
	}
	emit identityChanged(m_identity);
	// A handler may have refused this account and signed out (the broker
	// rejects a bot that is the broadcaster): do not report it as connected
	// afterwards (TWI-1).
	if (!m_validated || m_accessToken.isEmpty())
		return;
	setState(ConnectionState::Connected, connectedDetail());
	if (reason == ValidateReason::Startup || reason == ValidateReason::SignIn || userChanged)
		fetchUser();
}

void TwitchAuth::fetchUser()
{
	if (m_accessToken.isEmpty() || apiClientId().isEmpty())
		return;
	const QString token = m_accessToken;
	QNetworkRequest req = http::makeRequest(http::join(m_helixBase, QStringLiteral("/users")));
	req.setRawHeader(QByteArrayLiteral("Authorization"), QByteArrayLiteral("Bearer ") + token.toUtf8());
	req.setRawHeader(QByteArrayLiteral("Client-Id"), apiClientId().toUtf8());
	QNetworkReply *reply = m_nam->get(req);
	http::guard(reply);
	connect(reply, &QNetworkReply::finished, this, [this, reply, token]() {
		reply->deleteLater();
		if (token != m_accessToken)
			return;
		const http::Response r = http::readReply(reply);
		if (r.status != 200) {
			log::warn("[twitch] could not load the account profile (HTTP %d)", r.status);
			return;
		}
		const QJsonObject u = r.json().value(QStringLiteral("data")).toArray().at(0).toObject();
		if (u.value(QStringLiteral("id")).toString() != m_identity.id)
			return;
		const QString display = u.value(QStringLiteral("display_name")).toString();
		m_identity.displayName = display.isEmpty() ? m_identity.login : display;
		m_identity.profileImageUrl = u.value(QStringLiteral("profile_image_url")).toString();
		persist();
		emit identityChanged(m_identity);
		if (m_state == ConnectionState::Connected)
			setState(ConnectionState::Connected, connectedDetail());
	});
}

void TwitchAuth::refreshNow(std::function<void(bool ok)> done)
{
	if (done)
		m_refreshWaiters.append(std::move(done));
	if (m_refreshing)
		return;
	if (m_refreshToken.isEmpty()) {
		finishRefresh(false);
		if (!m_accessToken.isEmpty())
			requireSignIn(QStringLiteral("Your Twitch sign-in expired. Sign in again to reconnect."));
		return;
	}
	// A refresh token is bound to the Client ID it was issued to, which can
	// differ from the one now entered in Settings.
	const QString client = apiClientId();
	if (client.isEmpty()) {
		finishRefresh(false);
		setState(ConnectionState::NeedsClientId,
			 QStringLiteral("Enter the Client ID of your Twitch application to renew the sign-in."));
		return;
	}
	m_refreshing = true;
	const quint64 generation = ++m_refreshGeneration;
	if (m_state == ConnectionState::Connected || m_state == ConnectionState::Authorizing)
		setState(ConnectionState::Refreshing, QStringLiteral("Renewing the Twitch access token…"));
	QNetworkReply *reply = postForm(QStringLiteral("/oauth2/token"),
					http::formBody({{QStringLiteral("grant_type"), QStringLiteral("refresh_token")},
							{QStringLiteral("refresh_token"), m_refreshToken},
							{QStringLiteral("client_id"), client}}));
	const QString sentRefresh = m_refreshToken;
	connect(reply, &QNetworkReply::finished, this, [this, reply, sentRefresh, generation]() {
		reply->deleteLater();
		// A later refresh owns the flag now, or this one was settled by a sign-out.
		if (!m_refreshing || generation != m_refreshGeneration)
			return;
		if (sentRefresh != m_refreshToken) {
			// A new sign-in replaced the tokens while this request was out
			// (TWI-2): its answer is stale, but the refresh must still be
			// settled, or m_refreshing stays set and every later renewal and
			// every 401 retry waits for good.
			finishRefresh(!m_accessToken.isEmpty());
			return;
		}
		onRefreshReply(reply);
	});
}

void TwitchAuth::onRefreshReply(QNetworkReply *reply)
{
	const http::Response r = http::readReply(reply);
	if (r.networkError || r.status == 429 || r.status >= 500) {
		const QString why = r.networkError ? r.errorText : QStringLiteral("HTTP %1").arg(r.status);
		log::warn("[twitch] could not renew the token: %s", why.toUtf8().constData());
		finishRefresh(false);
		const int delay = scheduleRetry(Retry::Refresh, QStringLiteral("token renewal failed"));
		const bool stillValid = m_validated && m_expiresAt.isValid() && nowUtc() < m_expiresAt;
		if (stillValid)
			setState(ConnectionState::Connected, connectedDetail());
		else
			setState(ConnectionState::Error,
				 QStringLiteral("Could not reach Twitch to renew your sign-in (%1). Retrying in %2 s.")
					 .arg(why)
					 .arg(delay));
		return;
	}
	if (r.status == 400 || r.status == 401) {
		// "Invalid refresh token" or an expired public-client refresh token.
		log::warn("[twitch] token renewal refused: HTTP %d %s", r.status, r.message().toUtf8().constData());
		finishRefresh(false);
		requireSignIn(QStringLiteral("Your Twitch sign-in expired. Sign in again to reconnect."));
		return;
	}
	if (r.status != 200) {
		log::warn("[twitch] token renewal returned HTTP %d", r.status);
		finishRefresh(false);
		setState(ConnectionState::Error,
			 QStringLiteral("Twitch could not renew the sign-in (HTTP %1). Sign in again if this persists.")
				 .arg(r.status));
		return;
	}
	const QJsonObject o = r.json();
	const QString access = o.value(QStringLiteral("access_token")).toString();
	const QString refresh = o.value(QStringLiteral("refresh_token")).toString();
	if (access.isEmpty()) {
		log::warn("[twitch] token renewal response without an access token");
		finishRefresh(false);
		requireSignIn(QStringLiteral("Twitch sent an incomplete renewal. Sign in again to reconnect."));
		return;
	}
	// Refresh tokens are one-time use: keep and store the new one right away.
	setTokens(access, refresh.isEmpty() ? m_refreshToken : refresh);
	const int expiresIn = o.value(QStringLiteral("expires_in")).toInt();
	m_expiresAt = expiresIn > 0 ? nowUtc().addSecs(expiresIn) : QDateTime();
	m_identity.expiresAt = m_expiresAt;
	const QStringList scopes = toStringList(o.value(QStringLiteral("scope")));
	if (!scopes.isEmpty())
		m_identity.scopes = scopes;
	persist();
	resetBackoff();
	log::info("[twitch] access token renewed");
	finishRefresh(true);
	emit tokenRefreshed();
	validate(ValidateReason::AfterRefresh);
}

void TwitchAuth::finishRefresh(bool ok)
{
	m_refreshing = false;
	QList<std::function<void(bool)>> waiters;
	waiters.swap(m_refreshWaiters);
	for (const auto &w : waiters)
		if (w)
			w(ok);
}

void TwitchAuth::requireSignIn(const QString &detail)
{
	log::info("[twitch] sign-in required");
	stopTimers();
	clearTokens();
	m_validated = false;
	m_sessionExpired = true;
	persistIdentityOnly();
	if (m_refreshing)
		finishRefresh(false);
	emit identityChanged(m_identity);
	settleIdle(detail);
}

int TwitchAuth::scheduleRetry(Retry what, const QString &why)
{
	const int count = int(std::size(kBackoffSec));
	int delay = kBackoffSec[std::min(m_backoffIndex, count - 1)];
	m_backoffIndex = std::min(m_backoffIndex + 1, count - 1);
	if (what == Retry::Poll)
		delay = std::max(delay, m_pollIntervalSec);
	m_retry = what;
	m_retryTimer.start(delay * 1000);
	log::info("[twitch] %s; retrying in %d s", why.toUtf8().constData(), delay);
	return delay;
}

void TwitchAuth::resetBackoff()
{
	m_backoffIndex = 0;
}

void TwitchAuth::scheduleRefreshTimer()
{
	m_refreshTimer.stop();
	if (!m_expiresAt.isValid() || m_refreshToken.isEmpty())
		return;
	qint64 secs = nowUtc().secsTo(m_expiresAt) - kRefreshLeadSec;
	secs = std::clamp(secs, kMinRefreshDelaySec, kMaxTimerDelaySec);
	m_refreshTimer.start(int(secs * 1000));
}

void TwitchAuth::stopTimers()
{
	m_validateTimer.stop();
	m_refreshTimer.stop();
	if (m_retry != Retry::Poll) {
		m_retryTimer.stop();
		m_retry = Retry::None;
	}
}

void TwitchAuth::setTokens(const QString &access, const QString &refresh)
{
	log::registerSecret(access);
	log::registerSecret(refresh);
	if (m_accessToken != access)
		secrets::wipe(m_accessToken);
	if (m_refreshToken != refresh)
		secrets::wipe(m_refreshToken);
	m_accessToken = access;
	m_refreshToken = refresh;
}

void TwitchAuth::clearTokens()
{
	// Old tokens stay registered with the log scrubber for the whole process,
	// which shares their buffers: wipe() only drops this reference here, and
	// the text stays in memory until exit (TWI-3, accepted residual).
	secrets::wipe(m_accessToken);
	secrets::wipe(m_refreshToken);
	m_expiresAt = QDateTime();
	m_identity.scopes.clear();
	m_identity.expiresAt = QDateTime();
}

// --- startup / sign-out ----------------------------------------------------

void TwitchAuth::loadStored()
{
	stopTimers();
	QString error;
	std::optional<QByteArray> blob = secrets::read(m_secretName, &error);
	if (!blob) {
		if (!error.isEmpty()) {
			log::error("[twitch] could not read the saved sign-in");
			setState(ConnectionState::Error,
				 QStringLiteral("Could not read the saved Twitch sign-in: %1").arg(error));
			return;
		}
		settleIdle(QString());
		return;
	}
	const QJsonObject o = QJsonDocument::fromJson(*blob).object();
	secrets::wipe(*blob);
	if (o.isEmpty()) {
		log::warn("[twitch] the saved sign-in is unreadable and is ignored");
		settleIdle(QString());
		return;
	}
	m_identity = TwitchIdentity();
	m_identity.id = o.value(QStringLiteral("user_id")).toString();
	m_identity.login = o.value(QStringLiteral("login")).toString();
	m_identity.displayName = o.value(QStringLiteral("display_name")).toString();
	if (m_identity.displayName.isEmpty())
		m_identity.displayName = m_identity.login;
	m_previousUserId = m_identity.id;
	m_previousLogin = m_identity.login;
	m_tokenClientId = o.value(QStringLiteral("client_id")).toString();

	const QString access = o.value(QStringLiteral("access_token")).toString();
	const QString refresh = o.value(QStringLiteral("refresh_token")).toString();
	if (access.isEmpty()) {
		// Identity-only record left by an expired session.
		m_sessionExpired = !m_previousUserId.isEmpty();
		log::info("[twitch] saved sign-in has expired; sign-in required");
		emit identityChanged(m_identity);
		settleIdle(QString());
		return;
	}
	setTokens(access, refresh);
	m_expiresAt = QDateTime::fromString(o.value(QStringLiteral("expires_at")).toString(), Qt::ISODate);
	m_identity.scopes = toStringList(o.value(QStringLiteral("scopes")));
	m_identity.expiresAt = m_expiresAt;
	m_validated = false;
	m_sessionExpired = false;
	log::info("[twitch] checking the saved sign-in");
	setState(ConnectionState::Authorizing, QStringLiteral("Checking your saved Twitch sign-in…"));
	validate(ValidateReason::Startup);
}

void TwitchAuth::signOut(bool revoke)
{
	stopDeviceFlow();
	QString token = m_accessToken;
	// Revocation needs the Client ID the token was issued to.
	const QString client = apiClientId();
	if (revoke && !token.isEmpty() && !client.isEmpty()) {
		QNetworkReply *reply = postForm(QStringLiteral("/oauth2/revoke"),
						http::formBody({{QStringLiteral("client_id"), client},
								{QStringLiteral("token"), token}}));
		// Best effort: the local sign-out does not wait for it.
		connect(reply, &QNetworkReply::finished, reply, [reply]() {
			const http::Response r = http::readReply(reply);
			if (r.status == 200)
				log::info("[twitch] access token revoked");
			else
				log::warn("[twitch] token revocation did not complete (HTTP %d); signed out locally", r.status);
			reply->deleteLater();
		});
	}
	// Drop this copy. The tokens themselves are not zeroed in memory: the log
	// scrubber keeps its own reference to every token for the whole run, so
	// that a late log line can still be redacted (TWI-3).
	secrets::wipe(token);
	stopTimers();
	m_retryTimer.stop();
	m_retry = Retry::None;
	clearTokens();
	if (m_refreshing)
		finishRefresh(false);
	m_validated = false;
	m_sessionExpired = false;
	m_identity = TwitchIdentity();
	m_previousUserId.clear();
	m_previousLogin.clear();
	m_tokenClientId.clear();
	QString error;
	const bool removed = secrets::remove(m_secretName, &error);
	log::info("[twitch] signed out");
	emit identityChanged(m_identity);
	if (!removed) {
		log::error("[twitch] could not remove the saved sign-in");
		setState(ConnectionState::Error,
			 QStringLiteral("Signed out, but the saved sign-in could not be removed from the Windows Credential "
					"Manager: %1")
				 .arg(error));
		return;
	}
	settleIdle(QString());
}

// --- storage ---------------------------------------------------------------

bool TwitchAuth::persist()
{
	QJsonObject o;
	o.insert(QStringLiteral("v"), 1);
	o.insert(QStringLiteral("client_id"), m_tokenClientId.isEmpty() ? m_clientId : m_tokenClientId);
	if (!m_accessToken.isEmpty())
		o.insert(QStringLiteral("access_token"), m_accessToken);
	if (!m_refreshToken.isEmpty())
		o.insert(QStringLiteral("refresh_token"), m_refreshToken);
	if (m_expiresAt.isValid())
		o.insert(QStringLiteral("expires_at"), m_expiresAt.toUTC().toString(Qt::ISODate));
	o.insert(QStringLiteral("scopes"), QJsonArray::fromStringList(m_identity.scopes));
	o.insert(QStringLiteral("user_id"), m_identity.id.isEmpty() ? m_previousUserId : m_identity.id);
	o.insert(QStringLiteral("login"), m_identity.login.isEmpty() ? m_previousLogin : m_identity.login);
	o.insert(QStringLiteral("display_name"), m_identity.displayName);
	QString error;
	QByteArray json = QJsonDocument(o).toJson(QJsonDocument::Compact);
	const bool written = secrets::write(m_secretName, json, &error);
	secrets::wipe(json);
	if (!written) {
		log::error("[twitch] could not save the sign-in to the Windows Credential Manager");
		return false;
	}
	return true;
}

void TwitchAuth::persistIdentityOnly()
{
	QString error;
	if (m_previousUserId.isEmpty()) {
		secrets::remove(m_secretName, &error);
		return;
	}
	QJsonObject o;
	o.insert(QStringLiteral("v"), 1);
	o.insert(QStringLiteral("expired"), true);
	o.insert(QStringLiteral("user_id"), m_previousUserId);
	o.insert(QStringLiteral("login"), m_previousLogin);
	o.insert(QStringLiteral("display_name"), m_identity.displayName);
	if (!secrets::write(m_secretName, QJsonDocument(o).toJson(QJsonDocument::Compact), &error))
		log::error("[twitch] could not update the saved sign-in");
}

} // namespace spindle::twitch

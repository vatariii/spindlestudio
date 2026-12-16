// SPDX-License-Identifier: GPL-2.0-or-later
//
// Twitch sign-in for a public client (no client secret) using the OAuth
// Device Code Grant Flow, plus token validation, refresh and revocation.
//
//   startDeviceFlow() -> POST /oauth2/device -> deviceCode(userCode, uri)
//   poll POST /oauth2/token (device_code grant) every `interval` seconds
//   success -> store tokens -> GET /oauth2/validate -> GET helix /users
//
// Tokens live only in memory and in the Windows Credential Manager (one JSON
// blob under "twitch/oauth"); every token is registered with
// log::registerSecret() while held. The stored blob also keeps the user id,
// login and display name so a later sign-in with a different account can be
// flagged (accountChanged). Signing out removes the blob entirely.
//
// The token is validated at startup (loadStored) and every hour, and is
// refreshed about five minutes before it expires. Refresh tokens are one-time
// use: the new one is stored immediately. A refused refresh means the user has
// to sign in again (Expired). Network failures are retried with a bounded
// backoff (5 s, 15 s, 60 s, then every 5 min), never in a tight loop.
#pragma once

#include "twitch/TwitchEvents.hpp"

#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QUrl>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;

namespace spindle::twitch {

namespace http {
struct Response;
}

class TwitchAuth final : public QObject {
	Q_OBJECT

public:
	static constexpr const char *kSecretName = "twitch/oauth";
	// Used instead once test endpoints are set, so a mock run never touches
	// the real saved sign-in.
	static constexpr const char *kTestSecretName = "twitch/oauth-qa-test";

	explicit TwitchAuth(QObject *parent = nullptr);
	~TwitchAuth() override;

	// Where this sign-in is kept: the broadcaster uses the defaults; the bot
	// account uses its own names ("twitch/bot", "twitch/bot-qa-test"). Call
	// before loadStored() and before setEndpointsForTesting().
	void setStorageNames(const QString &name, const QString &testName);

	// The Client ID of the user's own public Twitch application. Not secret.
	void setClientId(const QString &clientId);
	QString clientId() const { return m_clientId; }

	// Points id.twitch.tv and api.twitch.tv/helix at a local mock server and
	// switches storage to kTestSecretName. Refuses (returns false) anything other than https, or http on loopback.
	bool setEndpointsForTesting(const QUrl &idBase, const QUrl &helixBase);
	QUrl idBase() const { return m_idBase; }
	QUrl helixBase() const { return m_helixBase; }

	// Starts a new device flow for the given scopes; cancels any running one.
	void startDeviceFlow(const QStringList &scopes);
	// Cancels a running device flow (no effect on an existing sign-in).
	void cancel();
	// Startup: reads the stored sign-in and validates it (refreshing on 401).
	// Never starts a device flow by itself.
	void loadStored();
	void validateNow();
	// Refreshes the access token; done(true) once a new token is held. Calls
	// made while a refresh is running share its result.
	void refreshNow(std::function<void(bool ok)> done = {});
	// Revokes the access token (best effort, when revoke is true), forgets the
	// tokens and removes the stored sign-in.
	void signOut(bool revoke = true);

	ConnectionState state() const { return m_state; }
	QString stateDetail() const { return m_detail; }
	TwitchIdentity identity() const { return m_identity; }
	QStringList grantedScopes() const { return m_identity.scopes; }
	bool hasScope(const QString &scope) const { return m_identity.scopes.contains(scope); }
	QDateTime expiresAt() const { return m_expiresAt; }
	bool hasToken() const { return !m_accessToken.isEmpty(); }
	// True once the current token validated against /oauth2/validate.
	bool isValidated() const { return m_validated; }
	// For TwitchApi only. Never log it.
	QString accessToken() const { return m_accessToken; }
	// The Client-Id header for Helix: the client the token was issued to.
	QString apiClientId() const;
	QNetworkAccessManager *network() const { return m_nam; }

	// Device flow details while AwaitingUser (empty otherwise).
	QString userCode() const { return m_userCode; }
	QString verificationUri() const { return m_verificationUri; }
	QDateTime deviceCodeExpiresAt() const { return m_deviceExpiresAt; }

signals:
	void stateChanged(spindle::twitch::ConnectionState state, const QString &detail);
	void deviceCode(const QString &userCode, const QString &verificationUri, int expiresIn);
	void identityChanged(const spindle::twitch::TwitchIdentity &identity);
	// A sign-in completed for a different Twitch account than the one stored
	// before. Informational: the new account is now the signed-in one.
	void accountChanged(const QString &oldLogin, const QString &newLogin);
	void tokenRefreshed();

private:
	enum class Retry { None, Validate, Refresh, Poll };
	// Why a token is validated: decides whether a 401 may trigger a refresh
	// and whether the profile is (re)loaded.
	enum class ValidateReason { Startup, SignIn, Periodic, AfterRefresh };

	void setState(ConnectionState state, const QString &detail);
	// Connected (validated token), NeedsClientId, Expired or SignedOut.
	void settleIdle(const QString &detail);
	QString connectedDetail() const;
	QNetworkReply *postForm(const QString &path, const QByteArray &body);

	void requestDeviceCode();
	void onDeviceCodeReply(QNetworkReply *reply, int generation);
	void pollToken();
	void onPollReply(QNetworkReply *reply, int generation);
	void stopDeviceFlow();

	void acceptTokenResponse(const http::Response &r);
	void validate(ValidateReason reason);
	void onValidateReply(QNetworkReply *reply, ValidateReason reason, const QString &token);
	void fetchUser();
	void onRefreshReply(QNetworkReply *reply);
	void finishRefresh(bool ok);
	void requireSignIn(const QString &detail);
	// Returns the delay in seconds.
	int scheduleRetry(Retry what, const QString &why);
	void resetBackoff();
	void scheduleRefreshTimer();
	void stopTimers();
	void clearTokens();
	void setTokens(const QString &access, const QString &refresh);

	bool persist();
	void persistIdentityOnly();

	QNetworkAccessManager *m_nam;
	QString m_clientId;
	QUrl m_idBase;
	QUrl m_helixBase;
	QString m_secretName = QString::fromLatin1(kSecretName);
	QString m_testSecretName = QString::fromLatin1(kTestSecretName);

	ConnectionState m_state = ConnectionState::SignedOut;
	QString m_detail;

	QString m_accessToken;
	QString m_refreshToken;
	QDateTime m_expiresAt;
	QString m_tokenClientId; // client id the stored token was issued to
	TwitchIdentity m_identity;
	// Account of the previous sign-in (kept through Expired) for accountChanged.
	QString m_previousUserId;
	QString m_previousLogin;

	// Device flow.
	int m_flowGeneration = 0;
	bool m_flowActive = false;
	QStringList m_requestedScopes;
	QString m_deviceCode;
	QString m_userCode;
	QString m_verificationUri;
	QDateTime m_deviceExpiresAt;
	int m_pollIntervalSec = 5;
	QTimer m_pollTimer;
	QPointer<QNetworkReply> m_flowReply;

	// Refresh / validate.
	bool m_refreshing = false;
	quint64 m_refreshGeneration = 0; // which refresh request owns m_refreshing
	QList<std::function<void(bool)>> m_refreshWaiters;
	QTimer m_validateTimer; // hourly
	QTimer m_refreshTimer;  // ~5 min before expiry
	QTimer m_retryTimer;    // network backoff
	Retry m_retry = Retry::None;
	int m_backoffIndex = 0;
	bool m_validated = false;      // the current token validated at least once
	bool m_sessionExpired = false; // a refused refresh/validation: sign in again
};

} // namespace spindle::twitch

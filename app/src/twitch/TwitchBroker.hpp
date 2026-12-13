// SPDX-License-Identifier: GPL-2.0-or-later
//
// TwitchBroker: the single app-wide owner of the Twitch connection.
//
// Lifecycle
//  - Exactly one broker per process, created by the application after the
//    settings are loaded and destroyed at shutdown. It owns TwitchAuth,
//    TwitchApi and EventSubClient.
//  - Everything runs in-process on the GUI thread. There are no listening
//    sockets, no local HTTP callback server, no IPC and no control port: the
//    device code flow needs none, and the broker only makes outgoing HTTPS
//    requests to id.twitch.tv / api.twitch.tv and one outgoing WebSocket to
//    eventsub.wss.twitch.tv.
//  - start() reads the saved sign-in from the Windows Credential Manager and
//    validates it; it never starts a sign-in by itself. A sign-in only starts
//    from signIn(), i.e. an explicit user action.
//  - EventSub (a single connection app-wide) starts only after the token
//    validated and the account is known, and stops on sign-out or expiry.
//
// Activity history: the broker keeps the last 200 events in memory for the
// workspace. Nothing is written to disk in this stage: no activity history,
// and chat in particular (other people's messages) is never persisted.
#pragma once

#include "twitch/TwitchEvents.hpp"

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <deque>

namespace spindle::twitch {

class EventSubClient;
class TwitchApi;
class TwitchAuth;

class TwitchBroker final : public QObject {
	Q_OBJECT

public:
	static constexpr int kRecentCapacity = 200;
	// SecretStore name the stream settings read the Twitch stream key from.
	static constexpr const char *kStreamKeySecret = "stream/twitch";

	explicit TwitchBroker(QObject *parent = nullptr);
	~TwitchBroker() override;

	// The broker of this process, or nullptr before it is created.
	static TwitchBroker *instance();

	// Client ID of the user's own public Twitch application (not secret; the
	// application stores it in its normal settings). clientIdChanged is
	// emitted when the account panel changes it, so it can be saved.
	void setClientId(const QString &clientId);
	QString clientId() const;
	// Loads and validates the saved sign-in. Call once, after setClientId().
	void start();
	// Stops EventSub; keeps the saved sign-in. For application shutdown.
	void shutdown();

	ConnectionState state() const;
	QString stateDetail() const;
	EventSubState eventSubState() const;
	QString eventSubDetail() const;
	TwitchIdentity identity() const;
	QStringList grantedScopes() const;
	bool hasScope(const QString &scope) const;
	QStringList revokedEventTypes() const;
	// Oldest first; at most kRecentCapacity entries.
	QList<ActivityEvent> recentActivity() const;
	void clearRecentActivity();

	// Starts the device code sign-in for the given feature group keys
	// (see TwitchScopes.hpp); deviceCode() follows.
	void signIn(const QStringList &scopeGroups);
	void cancelSignIn();
	// Revokes the token (best effort) and removes the saved sign-in.
	void signOut();
	void validateNow();
	// Fetches the stream key and stores it in the SecretStore under
	// kStreamKeySecret. The key is never logged, shown or kept by the broker.
	// Emits streamKeyStored() or streamKeyFailed().
	void fetchStreamKeyToStore();
	bool streamKeyRequestRunning() const { return m_streamKeyRunning; }
	// Demo / QA: adds an event marked fake (always; the UI labels it TEST).
	void injectFakeEvent(ActivityEvent event);

	TwitchAuth *auth() const { return m_auth; }
	TwitchApi *api() const { return m_api; }
	EventSubClient *eventSub() const { return m_eventSub; }

signals:
	void clientIdChanged(const QString &clientId);
	void stateChanged(spindle::twitch::ConnectionState state, const QString &detail);
	void deviceCode(const QString &userCode, const QString &verificationUri, int expiresIn);
	void identityChanged(const spindle::twitch::TwitchIdentity &identity);
	void accountChanged(const QString &oldLogin, const QString &newLogin);
	void eventSubStateChanged(spindle::twitch::EventSubState state, const QString &detail);
	void subscriptionStatus(const QString &type, bool ok, const QString &reason);
	void activity(const spindle::twitch::ActivityEvent &event);
	void activityCleared();
	void streamKeyStored();
	void streamKeyFailed(const QString &error);

private:
	void onAuthState(ConnectionState state);
	void onIdentity(const TwitchIdentity &identity);
	void startEventSubIfReady();
	void record(const ActivityEvent &event);

	TwitchAuth *m_auth;
	TwitchApi *m_api;
	EventSubClient *m_eventSub;
	std::deque<ActivityEvent> m_recent;
	QString m_eventSubUserId; // account the running EventSub connection belongs to
	QStringList m_eventSubScopes;
	bool m_streamKeyRunning = false;
	bool m_started = false;
};

} // namespace spindle::twitch

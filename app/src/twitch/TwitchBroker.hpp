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
// Activity history: the broker keeps the last 200 non-chat events in memory
// for the Activity page (chat has its own bounded model). Nothing is written
// to disk: chat in particular (other people's messages) is never persisted.
//
// Stage 3 adds, all behind explicit owner actions and the matching scopes:
//  - sending a chat message the owner typed (as the broadcaster or as the
//    separate bot account, which has its own sign-in and only ever sends);
//  - moderation (delete, time out, ban, unban), each confirmed in the UI;
//  - channel point rewards and redemptions (Helix allows changes only to
//    rewards this Client ID created; others stay read-only).
// Writes are rate limited locally and never retried when their outcome is
// unknown (HelixResult::uncertain).
#pragma once

#include "twitch/TwitchEvents.hpp"

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <deque>
#include <functional>

namespace spindle::twitch {

class EventSubClient;
class TwitchApi;
class TwitchAuth;
struct HelixResult;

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
	// Incremental: signs in again for what is granted now plus these groups.
	void addPermissions(const QStringList &scopeGroups);
	QStringList grantedGroups() const;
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

	// Bot account (Stage 3) -------------------------------------------------
	// A second, separate account that only sends chat. It must not be the
	// broadcaster's account. It reads nothing: chat arrives once, through the
	// broadcaster's EventSub connection.
	TwitchAuth *botAuth() const { return m_botAuth; }
	ConnectionState botState() const;
	QString botStateDetail() const;
	TwitchIdentity botIdentity() const;
	bool botReady() const;
	void botSignIn();
	void botCancelSignIn();
	void botSignOut();

	// Chat and moderation (Stage 3) -----------------------------------------
	using Done = std::function<void(const HelixResult &result)>;
	static constexpr int kMaxChatChars = 500;
	bool canSendAs(bool asBot, QString *why = nullptr) const;
	// The owner's (or an armed rule's) message. Never retried by itself.
	void sendChat(const QString &text, bool asBot, const QString &replyParentId, Done done);
	bool canModerate(QString *why = nullptr) const;
	void deleteChatMessage(const QString &messageId, Done done);
	// seconds 0 = ban.
	void banOrTimeout(const QString &userId, int seconds, const QString &reason, Done done);
	void unban(const QString &userId, Done done);
	// Seconds until the local send limit allows another message (0 = now).
	int sendCooldownSec(bool asBot) const;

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
	void botStateChanged(spindle::twitch::ConnectionState state, const QString &detail);
	void botDeviceCode(const QString &userCode, const QString &verificationUri, int expiresIn);
	void botIdentityChanged(const spindle::twitch::TwitchIdentity &identity);
	// Every chat write and moderation action, for the audit log (no tokens).
	void writeAttempted(const QString &action, bool ok, bool uncertain, const QString &detail);

private:
	void onAuthState(ConnectionState state);
	void onIdentity(const TwitchIdentity &identity);
	void startEventSubIfReady();
	void record(const ActivityEvent &event);

	bool takeSendSlot(bool asBot);

	TwitchAuth *m_auth;
	TwitchApi *m_api;
	EventSubClient *m_eventSub;
	TwitchAuth *m_botAuth;
	TwitchApi *m_botApi;
	std::deque<qint64> m_sendTimes[2]; // [broadcaster, bot] send times (ms since epoch), last 30 s
	std::deque<ActivityEvent> m_recent;
	QString m_eventSubUserId; // account the running EventSub connection belongs to
	QStringList m_eventSubScopes;
	bool m_streamKeyRunning = false;
	bool m_started = false;
};

} // namespace spindle::twitch

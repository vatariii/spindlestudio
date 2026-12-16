// SPDX-License-Identifier: GPL-2.0-or-later
//
// Twitch EventSub over one WebSocket (wss://eventsub.wss.twitch.tv/ws).
//
//  - welcome: creates the subscriptions the granted scopes permit (within the
//    10 s Twitch allows), each with the session id as transport.
//  - keepalive watchdog: no message within keepalive_timeout + 5 s means the
//    connection is dead -> fresh connection, subscriptions recreated.
//  - session_reconnect: opens a second socket to reconnect_url and switches
//    on its welcome (subscriptions carry over), then closes the old one.
//  - revocation: the type is marked revoked and not subscribed again.
//  - at-least-once delivery: message ids are de-duplicated (LRU of the last
//    1000) and messages older than 10 minutes are rejected.
//  - events go through a bounded queue (500, oldest dropped and counted) and
//    are emitted on the next event-loop turn.
//  - lost connections reconnect with exponential backoff (1, 2, 4 ... 60 s,
//    with jitter). The client only ever answers pings and sends close frames.
//
// Exactly one EventSubClient exists per process (owned by TwitchBroker):
// Twitch allows at most three WebSocket connections per client and user.
#pragma once

#include "twitch/TwitchEvents.hpp"

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QUrl>

#include <deque>
#include <list>

namespace spindle::twitch {

class TwitchApi;
class WebSocketClient;
struct SubscriptionResult;

// Parses EventSub RFC 3339 timestamps (nanosecond fractions allowed). Invalid
// QDateTime when the text is not a timestamp.
QDateTime parseEventSubTimestamp(const QString &text);
// Maps a notification's event object to an ActivityEvent (id, timestamp and
// fake are left to the caller). type is empty for unsupported types.
ActivityEvent activityFromNotification(const QString &type, const QJsonObject &event);
// Plain-language meaning of a WebSocket / EventSub close code.
QString describeEventSubClose(int code);

class EventSubClient final : public QObject {
	Q_OBJECT

public:
	static constexpr int kDedupeCapacity = 1000;
	static constexpr int kQueueCapacity = 500;
	// Subscription requests in flight at once on a new connection. The rest
	// wait, so a large set of event types never bursts Helix's rate limit.
	static constexpr int kMaxSubsInFlight = 4;
	static constexpr int kMaxRateLimitRetries = 3;
	static constexpr qint64 kMaxMessageAgeSec = 600;
	static constexpr int kMaxBackoffSec = 60;
	static constexpr int kWatchdogSlackSec = 5;

	// api may be null: the client then never connects (offline tests).
	explicit EventSubClient(TwitchApi *api, QObject *parent = nullptr);
	~EventSubClient() override;

	// wss:// (or ws:// on loopback) for a local mock server. False if refused.
	bool setUrlForTesting(const QUrl &url);
	QUrl url() const { return m_url; }

	// Opens the connection for this account. Only types whose scope is in
	// grantedScopes (plus the scope-free ones) are subscribed.
	void connectToTwitch(const TwitchIdentity &identity, const QStringList &grantedScopes);
	void stop();
	bool isRunning() const { return m_running; }

	EventSubState state() const { return m_state; }
	QString stateDetail() const { return m_detail; }
	QString sessionId() const { return m_sessionId; }
	int keepaliveSeconds() const { return m_keepaliveSec; }
	QStringList permittedTypes() const { return m_permitted; }
	QStringList activeTypes() const { return m_active; }
	QStringList revokedTypes() const { return m_revoked; }
	int droppedEvents() const { return m_dropped; }
	int queuedEvents() const { return int(m_queue.size()); }

	// Feeds one raw EventSub message through the same dispatch path as the
	// socket (age check, de-duplication, parsing, queue). Notifications become
	// events with fake = true. Session messages never open sockets or create
	// subscriptions from here, and are ignored while a real connection is
	// active. Returns false when the message was rejected or ignored.
	bool handleMessageForTesting(const QByteArray &json);
	// For offline tests: the permitted types a test welcome reports.
	void setPermittedScopesForTesting(const QStringList &grantedScopes);
	// Emits up to max queued events now (normally done on the next event-loop
	// turn). Returns how many were emitted.
	int drainQueue(int max = kQueueCapacity);

signals:
	void stateChanged(spindle::twitch::EventSubState state, const QString &detail);
	void activity(const spindle::twitch::ActivityEvent &event);
	void subscriptionStatus(const QString &type, bool ok, const QString &reason);
	void revoked(const QString &type, const QString &status);

private:
	enum class Source { Current, Next, Injected };

	void setState(EventSubState state, const QString &detail);
	WebSocketClient *createSocket();
	void openFresh(bool reconnecting);
	void teardown();
	void scheduleReconnect(const QString &why);
	void armWatchdog();
	void onSocketText(WebSocketClient *socket, const QString &text);
	void onSocketClosed(WebSocketClient *socket, int code, const QString &reason);

	bool handleMessage(const QByteArray &json, Source source);
	bool onWelcome(const QJsonObject &payload, Source source);
	bool onNotification(const QJsonObject &metadata, const QJsonObject &payload, const QDateTime &timestamp,
			    bool injected);
	bool onReconnect(const QJsonObject &payload, Source source);
	bool onRevocation(const QJsonObject &payload);
	void createSubscriptions();
	void sendNextSubscriptions();
	void onSubscriptionResult(int generation, const QString &type, const SubscriptionResult &result);
	QJsonObject conditionFor(const QString &type) const;
	bool acceptableReconnectUrl(const QUrl &url) const;

	// Returns false when the id was seen recently.
	bool rememberMessageId(const QString &id);
	void enqueue(const ActivityEvent &event);

	TwitchApi *m_api;
	QUrl m_url;
	TwitchIdentity m_identity;
	QStringList m_permitted;
	QStringList m_active;
	QStringList m_revoked;

	WebSocketClient *m_current = nullptr;
	WebSocketClient *m_next = nullptr; // reconnect target until its welcome
	QString m_sessionId;
	int m_keepaliveSec = 10;
	bool m_running = false;
	int m_attempt = 0;

	EventSubState m_state = EventSubState::Disconnected;
	QString m_detail;

	int m_subGeneration = 0;
	int m_pendingSubs = 0;
	int m_okSubs = 0;
	int m_transientSubFailures = 0;
	QStringList m_subQueue;  // types not yet requested on this connection
	int m_subsInFlight = 0;
	QHash<QString, int> m_subRateLimited; // rate-limit retries per type
	QTimer m_subPauseTimer;  // waits for the rate-limit bucket to refill

	QTimer m_watchdog;
	QTimer m_reconnectTimer;
	QTimer m_drainTimer;

	std::list<QString> m_recentOrder; // most recent at the back
	QHash<QString, std::list<QString>::iterator> m_recentIndex;

	std::deque<ActivityEvent> m_queue;
	int m_dropped = 0;
	bool m_clockWarned = false;
};

} // namespace spindle::twitch

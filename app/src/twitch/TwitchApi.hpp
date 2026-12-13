// SPDX-License-Identifier: GPL-2.0-or-later
//
// Small Helix client on top of TwitchAuth. Every call sends
// "Authorization: Bearer <token>" and "Client-Id"; a 401 asks TwitchAuth to
// refresh once and retries the call once. Callbacks run on the GUI thread and
// are dropped if the TwitchApi is destroyed first.
#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QUrlQuery>

#include <functional>
#include <optional>

namespace spindle::twitch {

class TwitchAuth;

namespace http {
struct Response;
}

struct TwitchUser {
	QString id;
	QString login;
	QString displayName;
	QString profileImageUrl;
	QString broadcasterType; // "", "affiliate" or "partner"
};

struct SubscriptionResult {
	int httpStatus = 0;     // 0 = no response (network error or not signed in)
	bool ok = false;        // created (202) or already existed (409)
	bool duplicate = false; // 409
	bool transient = false; // worth retrying later (network, 429, 5xx)
	QString id;
	QString status;
	QString error; // short, safe to show
};

class TwitchApi final : public QObject {
	Q_OBJECT

public:
	using UserCallback = std::function<void(std::optional<TwitchUser> user, const QString &error)>;
	using StreamKeyCallback = std::function<void(std::optional<QString> key, const QString &error)>;
	using SubscriptionCallback = std::function<void(const SubscriptionResult &result)>;

	explicit TwitchApi(TwitchAuth *auth, QObject *parent = nullptr);

	TwitchAuth *auth() const { return m_auth; }

	// GET /users for the token's user.
	void getUser(UserCallback done);
	// GET /streams/key for the signed-in broadcaster (scope channel:read:stream_key).
	// The key is registered with the log scrubber before the callback runs; the
	// caller stores it in the SecretStore and must never log or display it.
	void getStreamKey(StreamKeyCallback done);
	// POST /eventsub/subscriptions with a websocket transport.
	void createEventSubSubscription(const QString &type, const QString &version, const QJsonObject &condition,
					const QString &sessionId, SubscriptionCallback done);

private:
	using RawCallback = std::function<void(const http::Response &response)>;
	enum class Method { Get, PostJson };

	void call(Method method, const QString &path, const QUrlQuery &query, const QByteArray &body, RawCallback done,
		  bool retried = false);

	TwitchAuth *m_auth;
};

} // namespace spindle::twitch

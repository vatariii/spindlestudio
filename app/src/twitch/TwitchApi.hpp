// SPDX-License-Identifier: GPL-2.0-or-later
//
// Small Helix client on top of TwitchAuth. Every call sends
// "Authorization: Bearer <token>" and "Client-Id"; a 401 asks TwitchAuth to
// refresh once and retries the call once. Callbacks run on the GUI thread and
// are dropped if the TwitchApi is destroyed first.
#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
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
	bool transient = false; // worth retrying later (network, rate limit, 5xx)
	bool rateLimited = false; // 429 with an empty request bucket: not processed
	int retryAfterMs = 0;     // when rateLimited: until the bucket refills
	QString id;
	QString status;
	QString error; // short, safe to show
};

// Result of a Helix call. A write that got no answer (network failure,
// timeout, 5xx) is "uncertain": it may or may not have happened, so the UI
// says so and never repeats it by itself.
struct HelixResult {
	int httpStatus = 0;
	bool ok = false;
	bool uncertain = false;
	bool rateLimited = false; // 429 with an empty request bucket: not processed
	int retryAfterMs = 0;     // when rateLimited: until the bucket refills
	QString error; // short, safe to show
	QJsonArray data;
	QString cursor; // pagination.cursor: more results follow when not empty
	QJsonObject first() const { return data.at(0).toObject(); }
};

class TwitchApi final : public QObject {
	Q_OBJECT

public:
	using UserCallback = std::function<void(std::optional<TwitchUser> user, const QString &error)>;
	using StreamKeyCallback = std::function<void(std::optional<QString> key, const QString &error)>;
	using SubscriptionCallback = std::function<void(const SubscriptionResult &result)>;
	using ResultCallback = std::function<void(const HelixResult &result)>;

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

	// Chat (user:write:chat). text is at most 500 characters. drop_reason
	// from Twitch (e.g. AutoMod) is reported as an error with ok = false.
	void sendChatMessage(const QString &broadcasterId, const QString &senderId, const QString &text,
			     const QString &replyParentId, ResultCallback done);
	// Moderation (moderator:manage:chat_messages / moderator:manage:banned_users).
	void deleteChatMessage(const QString &broadcasterId, const QString &moderatorId, const QString &messageId,
			       ResultCallback done);
	// durationSec 0 = ban, 1..1209600 = timeout.
	void banUser(const QString &broadcasterId, const QString &moderatorId, const QString &userId, int durationSec,
		     const QString &reason, ResultCallback done);
	void unbanUser(const QString &broadcasterId, const QString &moderatorId, const QString &userId,
		       ResultCallback done);
	// Badges: global when broadcasterId is empty.
	void getChatBadges(const QString &broadcasterId, ResultCallback done);
	// Profile images and display names (at most 100 ids).
	void getUsers(const QStringList &ids, ResultCallback done);
	// Channel points (read: channel:read:redemptions; write: channel:manage:redemptions).
	void getCustomRewards(const QString &broadcasterId, bool onlyManageable, ResultCallback done);
	void createCustomReward(const QString &broadcasterId, const QJsonObject &reward, ResultCallback done);
	void updateCustomReward(const QString &broadcasterId, const QString &rewardId, const QJsonObject &changes,
				ResultCallback done);
	void deleteCustomReward(const QString &broadcasterId, const QString &rewardId, ResultCallback done);
	// One page (up to 50); after = the previous page's cursor (HelixResult::cursor).
	void getRedemptions(const QString &broadcasterId, const QString &rewardId, const QString &status,
			    const QString &after, ResultCallback done);
	// status FULFILLED or CANCELED (refunds the points); at most 50 ids.
	void updateRedemptions(const QString &broadcasterId, const QString &rewardId, const QStringList &redemptionIds,
			       const QString &status, ResultCallback done);

private:
	using RawCallback = std::function<void(const http::Response &response)>;
	enum class Method { Get, PostJson, PatchJson, Delete };
	void helix(Method method, const QString &path, const QUrlQuery &query, const QJsonObject &body,
		   ResultCallback done);

	void call(Method method, const QString &path, const QUrlQuery &query, const QByteArray &body, RawCallback done,
		  bool retried = false);

	TwitchAuth *m_auth;
};

} // namespace spindle::twitch

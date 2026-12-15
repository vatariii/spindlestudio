// SPDX-License-Identifier: GPL-2.0-or-later
//
// Typed Twitch event contract shared by the broker, the workspace and (later)
// alerts and automation. Versioned: bump kEventContractVersion whenever a
// field changes meaning or is removed; adding a field with a safe default does
// not need a bump.
//
// Personal data is kept minimal: login, display name and Twitch user id of the
// user who caused an event (the id is needed to moderate and to verify roles;
// it is never shown), nothing else (no email scope).
//
// Contract 2 (Stage 3): rich chat (fragments, badges, colour, replies, /me),
// chat notifications, message deletion and clearing, redemption updates and
// reward changes. Every text field is untrusted: it is cleaned of control
// characters and bounded, and must only ever be shown as plain text.
#pragma once

#include <QDateTime>
#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QVector>

namespace spindle::twitch {

constexpr int kEventContractVersion = 2;

// One piece of a chat message, in order. Text is plain text.
struct ChatFragment {
	enum class Kind { Text, Emote, Cheermote, Mention };
	Kind kind = Kind::Text;
	QString text;         // the fragment as typed (emote code, "@name", "Cheer100")
	QString emoteId;      // Emote: Twitch emote id (digits, letters, underscore only)
	bool animated = false; // Emote: an animated format exists
	int bits = 0;         // Cheermote
};

struct ChatBadge {
	QString setId; // broadcaster, moderator, vip, subscriber, founder, ...
	QString id;    // version
	QString info;  // e.g. subscribed months
};

struct ChatReply {
	QString parentMessageId;
	QString parentUserName;
	QString parentText;
	bool isValid() const { return !parentMessageId.isEmpty(); }
};

// One entry of channel activity. Built from an EventSub notification, or
// injected by QA / the "Send test event" menu (then fake is true and the UI
// must label it TEST).
struct ActivityEvent {
	QString id;          // EventSub metadata.message_id ("fake-..." for injected events)
	QString type;        // EventSub subscription type, e.g. "channel.follow"
	QDateTime timestamp; // UTC
	QString userLogin;
	QString userName;
	QString text;     // chat text, resub message, cheer message, redemption input
	int amount = 0;   // bits, cumulative months, gift count, raid viewers
	QString detail;   // tier, reward title, stream type, ...
	bool fake = false; // true for injected test events, never for real ones

	// Contract 2 -------------------------------------------------------------
	QString userId;                  // acting user (moderation, role checks); never shown
	QString messageId;               // chat message id (chat, delete)
	QVector<ChatFragment> fragments; // chat / notification message, in order
	QVector<ChatBadge> badges;
	QString color;                   // "#RRGGBB" when Twitch sent a valid one
	ChatReply reply;
	bool action = false;      // "/me" message
	bool sharedChat = false;  // sent in another channel of a shared chat session
	QString noticeType;       // channel.chat.notification notice_type
	QString targetUserId;     // message_delete, clear_user_messages
	QString targetLogin;
	QString targetName;
	QString groupId;          // community gift id; redemption id
	QString rewardId;         // redemption / reward events
	QString status;           // redemption status (unfulfilled, fulfilled, canceled)
	bool isGift = false;      // channel.subscribe for a gifted sub (alerts use the gift event)

	bool hasBadge(const QString &setId) const
	{
		for (const ChatBadge &b : badges)
			if (b.setId == setId)
				return true;
		return false;
	}
};

// Whether the Activity list shows an event. Chat (and chat housekeeping) has
// its own page; each recipient of a gift bomb is already counted in the gift
// event, so listing them would flood the list.
inline bool listedInActivity(const ActivityEvent &e)
{
	if (e.type.startsWith(QLatin1String("channel.chat.")))
		return false;
	if (e.type == QLatin1String("channel.subscribe") && e.isGift)
		return false;
	if (e.type == QLatin1String("channel.channel_points_custom_reward_redemption.update") ||
	    e.type.startsWith(QLatin1String("channel.channel_points_custom_reward.")))
		return false;
	return true;
}

// Roles the bot and automation can rely on: taken from Twitch's own badges or
// ids on a real event, never from anything the user typed.
enum class ChatRole { Viewer = 0, Subscriber = 1, Vip = 2, Moderator = 3, Broadcaster = 4 };
inline ChatRole roleOf(const ActivityEvent &e, const QString &broadcasterId)
{
	if (!broadcasterId.isEmpty() && e.userId == broadcasterId)
		return ChatRole::Broadcaster;
	if (e.hasBadge(QStringLiteral("broadcaster")))
		return ChatRole::Broadcaster;
	if (e.hasBadge(QStringLiteral("moderator")))
		return ChatRole::Moderator;
	if (e.hasBadge(QStringLiteral("vip")))
		return ChatRole::Vip;
	if (e.hasBadge(QStringLiteral("subscriber")) || e.hasBadge(QStringLiteral("founder")))
		return ChatRole::Subscriber;
	return ChatRole::Viewer;
}
inline QString chatRoleName(ChatRole r)
{
	switch (r) {
	case ChatRole::Broadcaster:
		return QStringLiteral("broadcaster");
	case ChatRole::Moderator:
		return QStringLiteral("moderator");
	case ChatRole::Vip:
		return QStringLiteral("vip");
	case ChatRole::Subscriber:
		return QStringLiteral("subscriber");
	case ChatRole::Viewer:
		return QStringLiteral("viewer");
	}
	return QStringLiteral("viewer");
}

// Account / token state as the UI sees it. Connected is only reported after
// the token validated against id.twitch.tv.
enum class ConnectionState {
	SignedOut,
	NeedsClientId,
	AwaitingUser, // device code shown, waiting for the user to approve on twitch.tv
	Authorizing,  // requesting a code, or checking a new or saved token
	Connected,    // token validated
	Refreshing,
	Expired, // sign-in (or the device code) expired: the user must sign in again
	Error,
};

enum class EventSubState {
	Disconnected,
	Connecting,
	Subscribing, // welcome received, creating subscriptions
	Live,
	Reconnecting,
	Failed,
};

// The signed-in account. scopes are the scopes Twitch reports for the token
// (from /oauth2/validate), not the ones that were requested.
struct TwitchIdentity {
	QString id;
	QString login;
	QString displayName;
	QString profileImageUrl;
	QStringList scopes;
	QDateTime expiresAt; // access token expiry (UTC); invalid when unknown
	bool isValid() const { return !id.isEmpty() && !login.isEmpty(); }
};

inline QString connectionStateName(ConnectionState s)
{
	switch (s) {
	case ConnectionState::SignedOut:
		return QStringLiteral("signed-out");
	case ConnectionState::NeedsClientId:
		return QStringLiteral("needs-client-id");
	case ConnectionState::AwaitingUser:
		return QStringLiteral("awaiting-user");
	case ConnectionState::Authorizing:
		return QStringLiteral("authorizing");
	case ConnectionState::Connected:
		return QStringLiteral("connected");
	case ConnectionState::Refreshing:
		return QStringLiteral("refreshing");
	case ConnectionState::Expired:
		return QStringLiteral("expired");
	case ConnectionState::Error:
		return QStringLiteral("error");
	}
	return QStringLiteral("unknown");
}

inline QString eventSubStateName(EventSubState s)
{
	switch (s) {
	case EventSubState::Disconnected:
		return QStringLiteral("disconnected");
	case EventSubState::Connecting:
		return QStringLiteral("connecting");
	case EventSubState::Subscribing:
		return QStringLiteral("subscribing");
	case EventSubState::Live:
		return QStringLiteral("live");
	case EventSubState::Reconnecting:
		return QStringLiteral("reconnecting");
	case EventSubState::Failed:
		return QStringLiteral("failed");
	}
	return QStringLiteral("unknown");
}

} // namespace spindle::twitch

Q_DECLARE_METATYPE(spindle::twitch::ActivityEvent)
Q_DECLARE_METATYPE(spindle::twitch::TwitchIdentity)
Q_DECLARE_METATYPE(spindle::twitch::ConnectionState)
Q_DECLARE_METATYPE(spindle::twitch::EventSubState)

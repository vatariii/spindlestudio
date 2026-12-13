// SPDX-License-Identifier: GPL-2.0-or-later
//
// Typed Twitch event contract shared by the broker, the workspace and (later)
// alerts and automation. Versioned: bump kEventContractVersion whenever a
// field changes meaning or is removed; adding a field with a safe default does
// not need a bump.
//
// Personal data is kept minimal: login and display name of the user who
// caused an event, nothing else (no email scope, no user ids in the UI model).
#pragma once

#include <QDateTime>
#include <QMetaType>
#include <QString>
#include <QStringList>

namespace spindle::twitch {

constexpr int kEventContractVersion = 1;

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
};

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

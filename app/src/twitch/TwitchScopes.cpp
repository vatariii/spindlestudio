// SPDX-License-Identifier: GPL-2.0-or-later
#include "twitch/TwitchScopes.hpp"

#include <QSet>

#include <algorithm>

namespace spindle::twitch {

namespace {

const QString kChatMessage = QStringLiteral("channel.chat.message");
const QString kFollow = QStringLiteral("channel.follow");
const QString kSubscribe = QStringLiteral("channel.subscribe");
const QString kSubMessage = QStringLiteral("channel.subscription.message");
const QString kSubGift = QStringLiteral("channel.subscription.gift");
const QString kCheer = QStringLiteral("channel.cheer");
const QString kRaid = QStringLiteral("channel.raid");
const QString kRedemption = QStringLiteral("channel.channel_points_custom_reward_redemption.add");
const QString kOnline = QStringLiteral("stream.online");
const QString kOffline = QStringLiteral("stream.offline");
const QString kChatNotification = QStringLiteral("channel.chat.notification");
const QString kChatDelete = QStringLiteral("channel.chat.message_delete");
const QString kChatClear = QStringLiteral("channel.chat.clear");
const QString kChatClearUser = QStringLiteral("channel.chat.clear_user_messages");
const QString kRedemptionUpdate = QStringLiteral("channel.channel_points_custom_reward_redemption.update");
const QString kRewardAdd = QStringLiteral("channel.channel_points_custom_reward.add");
const QString kRewardUpdate = QStringLiteral("channel.channel_points_custom_reward.update");
const QString kRewardRemove = QStringLiteral("channel.channel_points_custom_reward.remove");

// Either of these scopes allows the redemption and reward events.
const QStringList kRedemptionScopes = {QStringLiteral("channel:read:redemptions"),
				       QStringLiteral("channel:manage:redemptions")};

} // namespace

const QList<FeatureGroup> &featureGroups()
{
	static const QList<FeatureGroup> groups = {
		{QStringLiteral("chat"), QStringLiteral("Read chat"),
		 QStringLiteral("Show your channel's chat in the Chat page and the chat overlay, including deleted "
				"messages and cleared chat."),
		 {QStringLiteral("user:read:chat")},
		 {kChatMessage, kChatNotification, kChatDelete, kChatClear, kChatClearUser},
		 true,
		 false},
		{QStringLiteral("follows"), QStringLiteral("Follows"), QStringLiteral("See who follows your channel."),
		 {QStringLiteral("moderator:read:followers")},
		 {kFollow},
		 true,
		 false},
		{QStringLiteral("subs"), QStringLiteral("Subscriptions"),
		 QStringLiteral("See new subscriptions, resubscription messages and gifted subscriptions."),
		 {QStringLiteral("channel:read:subscriptions")},
		 {kSubscribe, kSubMessage, kSubGift},
		 true,
		 false},
		{QStringLiteral("bits"), QStringLiteral("Bits"), QStringLiteral("See cheers and how many Bits were used."),
		 {QStringLiteral("bits:read")},
		 {kCheer},
		 true,
		 false},
		{QStringLiteral("redemptions"), QStringLiteral("Channel points"),
		 QStringLiteral("See channel point redemptions and your rewards."),
		 {QStringLiteral("channel:read:redemptions")},
		 {kRedemption, kRedemptionUpdate, kRewardAdd, kRewardUpdate, kRewardRemove},
		 true,
		 false},
		{QStringLiteral("streamkey"), QStringLiteral("Stream key"),
		 QStringLiteral("Fetch your stream key when you press \"Get stream key from Twitch\", and keep it only in "
				"the Windows Credential Manager."),
		 {QStringLiteral("channel:read:stream_key")},
		 {},
		 true,
		 false},
		{QStringLiteral("chat-send"), QStringLiteral("Send chat as you"),
		 QStringLiteral("Send a message you type in the Chat page, as your own account. Nothing is ever sent "
				"automatically with this permission; the bot uses its own account."),
		 {QStringLiteral("user:write:chat")},
		 {},
		 false,
		 true},
		{QStringLiteral("moderation"), QStringLiteral("Moderate chat"),
		 QStringLiteral("Delete a message, time out or ban someone from the Chat page. Each action asks you to "
				"confirm first."),
		 {QStringLiteral("moderator:manage:chat_messages"), QStringLiteral("moderator:manage:banned_users")},
		 {},
		 false,
		 true},
		{QStringLiteral("rewards"), QStringLiteral("Manage rewards"),
		 QStringLiteral("Create and change channel point rewards that Spindle Studio made, and mark their "
				"redemptions fulfilled or refunded. Each change asks you to confirm first; rewards made by "
				"other apps stay read-only."),
		 {QStringLiteral("channel:manage:redemptions")},
		 {},
		 false,
		 true},
	};
	return groups;
}

QStringList defaultFeatureGroupKeys()
{
	QStringList keys;
	for (const FeatureGroup &g : featureGroups())
		if (g.defaultOn)
			keys << g.key;
	return keys;
}

QStringList scopesForGroups(const QStringList &groupKeys)
{
	QSet<QString> set;
	for (const FeatureGroup &g : featureGroups())
		if (groupKeys.contains(g.key))
			for (const QString &s : g.scopes)
				set.insert(s);
	QStringList out(set.begin(), set.end());
	std::sort(out.begin(), out.end());
	return out;
}

QStringList scopeFreeEventTypes()
{
	return {kRaid, kOnline, kOffline};
}

QString scopeForEventType(const QString &type)
{
	if (scopeFreeEventTypes().contains(type))
		return QString();
	for (const FeatureGroup &g : featureGroups())
		if (g.eventTypes.contains(type))
			return g.scopes.value(0);
	return QStringLiteral("?");
}

QStringList knownEventTypes()
{
	return {kChatMessage, kChatNotification, kChatDelete, kChatClear,     kChatClearUser, kFollow,
		kSubscribe,   kSubMessage,       kSubGift,    kCheer,         kRedemption,    kRedemptionUpdate,
		kRewardAdd,   kRewardUpdate,     kRewardRemove, kRaid,        kOnline,        kOffline};
}

QStringList permittedEventTypes(const QStringList &grantedScopes)
{
	QStringList out;
	for (const QString &type : knownEventTypes()) {
		const QString scope = scopeForEventType(type);
		bool ok = scope.isEmpty() || grantedScopes.contains(scope);
		if (!ok && scope == kRedemptionScopes.first())
			ok = grantedScopes.contains(kRedemptionScopes.last()); // manage implies read
		if (ok)
			out << type;
	}
	return out;
}

QStringList grantedGroups(const QStringList &grantedScopes)
{
	QStringList out;
	for (const FeatureGroup &g : featureGroups()) {
		bool all = !g.scopes.isEmpty();
		for (const QString &s : g.scopes)
			all = all && (grantedScopes.contains(s) ||
				      (s == kRedemptionScopes.first() && grantedScopes.contains(kRedemptionScopes.last())));
		if (all)
			out << g.key;
	}
	return out;
}

QStringList botScopes()
{
	return {QStringLiteral("user:write:chat")};
}

QString eventTypeVersion(const QString &type)
{
	return type == kFollow ? QStringLiteral("2") : QStringLiteral("1");
}

QString describeScope(const QString &scope)
{
	if (scope == QLatin1String("user:read:chat"))
		return QStringLiteral("Read chat");
	if (scope == QLatin1String("moderator:read:followers"))
		return QStringLiteral("See followers");
	if (scope == QLatin1String("channel:read:subscriptions"))
		return QStringLiteral("See subscriptions");
	if (scope == QLatin1String("bits:read"))
		return QStringLiteral("See Bits");
	if (scope == QLatin1String("channel:read:redemptions"))
		return QStringLiteral("See channel point redemptions");
	if (scope == QLatin1String("channel:read:stream_key"))
		return QStringLiteral("Read stream key");
	if (scope == QLatin1String("user:write:chat"))
		return QStringLiteral("Send chat messages");
	if (scope == QLatin1String("moderator:manage:chat_messages"))
		return QStringLiteral("Delete chat messages");
	if (scope == QLatin1String("moderator:manage:banned_users"))
		return QStringLiteral("Time out and ban");
	if (scope == QLatin1String("channel:manage:redemptions"))
		return QStringLiteral("Manage rewards and redemptions");
	return scope;
}

} // namespace spindle::twitch

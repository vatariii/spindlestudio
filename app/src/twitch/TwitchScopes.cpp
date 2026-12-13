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

} // namespace

const QList<FeatureGroup> &featureGroups()
{
	static const QList<FeatureGroup> groups = {
		{QStringLiteral("chat"), QStringLiteral("Chat"),
		 QStringLiteral("Read your channel's chat in the Activity page. Spindle Studio cannot send messages."),
		 {QStringLiteral("user:read:chat")},
		 {kChatMessage},
		 true},
		{QStringLiteral("follows"), QStringLiteral("Follows"), QStringLiteral("See who follows your channel."),
		 {QStringLiteral("moderator:read:followers")},
		 {kFollow},
		 true},
		{QStringLiteral("subs"), QStringLiteral("Subscriptions"),
		 QStringLiteral("See new subscriptions, resubscription messages and gifted subscriptions."),
		 {QStringLiteral("channel:read:subscriptions")},
		 {kSubscribe, kSubMessage, kSubGift},
		 true},
		{QStringLiteral("bits"), QStringLiteral("Bits"), QStringLiteral("See cheers and how many Bits were used."),
		 {QStringLiteral("bits:read")},
		 {kCheer},
		 true},
		{QStringLiteral("redemptions"), QStringLiteral("Channel points"),
		 QStringLiteral("See channel point reward redemptions. Spindle Studio cannot create, change or refund "
				"rewards."),
		 {QStringLiteral("channel:read:redemptions")},
		 {kRedemption},
		 true},
		{QStringLiteral("streamkey"), QStringLiteral("Stream key"),
		 QStringLiteral("Fetch your stream key when you press \"Get stream key from Twitch\", and keep it only in "
				"the Windows Credential Manager."),
		 {QStringLiteral("channel:read:stream_key")},
		 {},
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
	return {kChatMessage, kFollow, kSubscribe, kSubMessage, kSubGift, kCheer, kRedemption, kRaid, kOnline, kOffline};
}

QStringList permittedEventTypes(const QStringList &grantedScopes)
{
	QStringList out;
	for (const QString &type : knownEventTypes()) {
		const QString scope = scopeForEventType(type);
		if (scope.isEmpty() || grantedScopes.contains(scope))
			out << type;
	}
	return out;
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
	return scope;
}

} // namespace spindle::twitch

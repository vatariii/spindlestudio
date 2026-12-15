// SPDX-License-Identifier: GPL-2.0-or-later
#include "events/EventBus.hpp"

#include "core/Log.hpp"

namespace spindle::events {

namespace {
EventBus *g_instance = nullptr;
constexpr int kRecentIds = 1024;

struct KindInfo {
	Kind kind;
	const char *key;
	const char *label;
};

const KindInfo kKinds[] = {
	{Kind::Follow, "follow", "Follow"},
	{Kind::Subscription, "sub", "New subscription"},
	{Kind::Resub, "resub", "Resubscription"},
	{Kind::GiftBomb, "gift", "Gifted subs"},
	{Kind::Cheer, "bits", "Bits"},
	{Kind::Raid, "raid", "Raid"},
	{Kind::Redemption, "redemption", "Channel point redemption"},
	{Kind::GiftedSubReceived, "gift-recipient", "Gifted sub received"},
	{Kind::RedemptionUpdated, "redemption-update", "Redemption updated"},
	{Kind::RewardChanged, "reward-change", "Reward changed"},
	{Kind::ChatMessage, "chat", "Chat message"},
	{Kind::ChatNotice, "chat-notice", "Chat notice"},
	{Kind::ChatMessageDeleted, "chat-delete", "Chat message deleted"},
	{Kind::ChatCleared, "chat-clear", "Chat cleared"},
	{Kind::ChatUserCleared, "chat-user-clear", "Messages of a user removed"},
	{Kind::StreamStarted, "stream-start", "Stream started"},
	{Kind::StreamStopped, "stream-stop", "Stream stopped"},
	{Kind::RecordingStarted, "record-start", "Recording started"},
	{Kind::RecordingStopped, "record-stop", "Recording stopped"},
	{Kind::SceneChanged, "scene", "Scene changed"},
	{Kind::Other, "other", "Other"},
};
} // namespace

bool BusEvent::isChat() const
{
	switch (kind) {
	case Kind::ChatMessage:
	case Kind::ChatNotice:
	case Kind::ChatMessageDeleted:
	case Kind::ChatCleared:
	case Kind::ChatUserCleared:
		return true;
	default:
		return false;
	}
}

bool BusEvent::isAlertable() const
{
	switch (kind) {
	case Kind::Follow:
	case Kind::Subscription:
	case Kind::Resub:
	case Kind::GiftBomb:
	case Kind::Cheer:
	case Kind::Raid:
	case Kind::Redemption:
		return true;
	default:
		return false;
	}
}

QString kindKey(Kind kind)
{
	for (const KindInfo &k : kKinds)
		if (k.kind == kind)
			return QString::fromLatin1(k.key);
	return QStringLiteral("other");
}

Kind kindFromKey(const QString &key)
{
	for (const KindInfo &k : kKinds)
		if (key == QLatin1String(k.key))
			return k.kind;
	return Kind::Other;
}

QString kindLabel(Kind kind)
{
	for (const KindInfo &k : kKinds)
		if (k.kind == kind)
			return QString::fromLatin1(k.label);
	return QStringLiteral("Other");
}

QList<Kind> alertKinds()
{
	return {Kind::Follow, Kind::Subscription, Kind::Resub, Kind::GiftBomb, Kind::Cheer, Kind::Raid};
}

QList<Kind> triggerKinds()
{
	return {Kind::Follow,        Kind::Subscription,   Kind::Resub,           Kind::GiftBomb,
		Kind::Cheer,         Kind::Raid,           Kind::Redemption,      Kind::ChatMessage,
		Kind::StreamStarted, Kind::StreamStopped,  Kind::RecordingStarted, Kind::RecordingStopped,
		Kind::SceneChanged};
}

Kind kindOf(const twitch::ActivityEvent &e)
{
	const QString &t = e.type;
	if (t == QLatin1String("channel.follow"))
		return Kind::Follow;
	if (t == QLatin1String("channel.subscribe"))
		return e.isGift ? Kind::GiftedSubReceived : Kind::Subscription;
	if (t == QLatin1String("channel.subscription.message"))
		return Kind::Resub;
	if (t == QLatin1String("channel.subscription.gift"))
		return Kind::GiftBomb;
	if (t == QLatin1String("channel.cheer"))
		return Kind::Cheer;
	if (t == QLatin1String("channel.raid"))
		return Kind::Raid;
	if (t == QLatin1String("channel.channel_points_custom_reward_redemption.add"))
		return Kind::Redemption;
	if (t == QLatin1String("channel.channel_points_custom_reward_redemption.update"))
		return Kind::RedemptionUpdated;
	if (t.startsWith(QLatin1String("channel.channel_points_custom_reward.")))
		return Kind::RewardChanged;
	if (t == QLatin1String("channel.chat.message"))
		return Kind::ChatMessage;
	if (t == QLatin1String("channel.chat.notification"))
		return Kind::ChatNotice;
	if (t == QLatin1String("channel.chat.message_delete"))
		return Kind::ChatMessageDeleted;
	if (t == QLatin1String("channel.chat.clear"))
		return Kind::ChatCleared;
	if (t == QLatin1String("channel.chat.clear_user_messages"))
		return Kind::ChatUserCleared;
	return Kind::Other;
}

EventBus::EventBus(QObject *parent) : QObject(parent)
{
	qRegisterMetaType<spindle::events::BusEvent>();
	if (!g_instance)
		g_instance = this;
}

EventBus::~EventBus()
{
	if (g_instance == this)
		g_instance = nullptr;
}

EventBus *EventBus::instance()
{
	return g_instance;
}

quint64 EventBus::publishTwitch(const twitch::ActivityEvent &event)
{
	if (!event.id.isEmpty()) {
		if (m_recent.contains(event.id)) {
			++m_duplicates;
			log::info("[events] dropped a repeated event (%s)", event.type.toUtf8().constData());
			return 0;
		}
		m_recent.insert(event.id, 1);
		m_recentOrder.push_back(event.id);
		while (int(m_recentOrder.size()) > kRecentIds) {
			m_recent.remove(m_recentOrder.front());
			m_recentOrder.pop_front();
		}
	}
	BusEvent e;
	e.kind = kindOf(event);
	e.origin = event.fake ? Origin::Test : Origin::Live;
	e.twitch = event;
	return deliver(e);
}

quint64 EventBus::publishStudio(Kind kind, const QString &detail, Origin origin)
{
	BusEvent e;
	e.kind = kind;
	e.origin = origin;
	e.detail = detail.left(200);
	return deliver(e);
}

quint64 EventBus::deliver(BusEvent &e)
{
	e.seq = ++m_seq;
	e.at = QDateTime::currentDateTimeUtc();
	emit published(e);
	return e.seq;
}

} // namespace spindle::events

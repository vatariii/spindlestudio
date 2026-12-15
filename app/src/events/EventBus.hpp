// SPDX-License-Identifier: GPL-2.0-or-later
//
// The one path every channel and Studio event takes to the parts that react
// to it: chat, alerts, the overlay bridge and automation. Each event is
// published once, gets a sequence number in arrival order and is delivered
// synchronously on the UI thread, so every consumer sees the same order.
//
// The bus does not queue. Consumers that do slow work (alerts play for
// seconds, automation runs actions) keep their own bounded queues and drop
// the oldest entries with a counter when a storm overflows them.
//
// Duplicates: EventSub may deliver a notification twice (same message id);
// the client drops those, and the bus keeps its own short memory of ids as a
// second guard. Gifted subs arrive twice from Twitch by design, once as a
// gift event (with the count) and once per recipient as a subscribe event
// marked is_gift: the bus publishes the recipients as GiftedSubReceived,
// which alerts ignore, so a gift bomb plays one alert.
//
// Origin: Live events came from Twitch or the engine. Test events were made
// by the owner ("Send test event", alert audition) or by QA; every consumer
// shows them as TEST and none of them may cause a real outside action.
#pragma once

#include "twitch/TwitchEvents.hpp"

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QString>

#include <deque>

namespace spindle::events {

enum class Origin { Live, Test };

enum class Kind {
	// Channel events (alerts can play for these)
	Follow,
	Subscription,
	Resub,
	GiftBomb,
	Cheer,
	Raid,
	Redemption,
	// Channel events that never alert
	GiftedSubReceived,
	RedemptionUpdated,
	RewardChanged,
	// Chat
	ChatMessage,
	ChatNotice,
	ChatMessageDeleted,
	ChatCleared,
	ChatUserCleared,
	// Studio
	StreamStarted,
	StreamStopped,
	RecordingStarted,
	RecordingStopped,
	SceneChanged,
	Other,
};

struct BusEvent {
	quint64 seq = 0;
	Kind kind = Kind::Other;
	Origin origin = Origin::Live;
	QDateTime at;                 // UTC, when the bus received it
	twitch::ActivityEvent twitch; // Twitch kinds
	QString detail;               // Studio kinds: scene name, output name

	bool isTest() const { return origin == Origin::Test; }
	bool isChat() const;
	bool isAlertable() const;
};

// Stable keys used in saved alert and automation settings. Never rename.
QString kindKey(Kind kind);
Kind kindFromKey(const QString &key);
QString kindLabel(Kind kind);
// The kinds a user can pick as an alert or automation trigger, in menu order.
QList<Kind> alertKinds();
QList<Kind> triggerKinds();

// Maps a Twitch event to a bus kind (pure; tested by the self-test).
Kind kindOf(const twitch::ActivityEvent &event);

class EventBus final : public QObject {
	Q_OBJECT

public:
	explicit EventBus(QObject *parent = nullptr);
	~EventBus() override;

	// The process's bus (created in main.cpp); nullptr before and after.
	static EventBus *instance();

	// Returns the sequence number, or 0 when the event was a duplicate.
	quint64 publishTwitch(const twitch::ActivityEvent &event);
	quint64 publishStudio(Kind kind, const QString &detail, Origin origin = Origin::Live);

	quint64 publishedCount() const { return m_seq; }
	quint64 duplicateCount() const { return m_duplicates; }

signals:
	void published(const spindle::events::BusEvent &event);

private:
	quint64 deliver(BusEvent &event);

	quint64 m_seq = 0;
	quint64 m_duplicates = 0;
	std::deque<QString> m_recentOrder;
	QHash<QString, int> m_recent;
};

} // namespace spindle::events

Q_DECLARE_METATYPE(spindle::events::BusEvent)

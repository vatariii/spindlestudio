// SPDX-License-Identifier: GPL-2.0-or-later
//
// Channel points: the reward list and the redemption inbox.
//
// What Twitch allows (Helix, December 2026):
//  - Any app with channel:read:redemptions (or :manage:) can list every custom
//    reward of the channel, and receives every redemption through EventSub.
//  - Only the app (Client ID) that created a reward may change it or change the
//    status of its redemptions. only_manageable_rewards=true lists those.
// So rewards are "Studio's" (created with this app's Client ID: editable,
// redemptions can be fulfilled or refunded) or "other" (made on the Twitch
// dashboard or by another app: read-only here, resolved in Twitch's reward
// queue). Nothing is guessed: a reward counts as Studio's only when Twitch
// lists it as manageable.
//
// Every change is an explicit owner action (the UI confirms with before and
// after) or an armed automation rule; nothing changes on its own. A write
// without a clear answer is "uncertain": it is shown as such and never
// repeated automatically; Recheck reads the list again.
//
// Mapping is by the reward's immutable id, never its title.
//
// Redemptions made while Studio was not connected are read from Twitch
// (unfulfilled ones of Studio's own rewards, page by page) after each
// refresh and each EventSub reconnect. They only fill the inbox: nothing is
// run or resolved because of them. A failed read is retried with back-off.
#pragma once

#include "twitch/TwitchApi.hpp"

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QVector>

#include <deque>
#include <functional>
#include <memory>
#include <optional>

namespace spindle::events {
class EventBus;
struct BusEvent;
} // namespace spindle::events
namespace spindle::twitch {
class TwitchBroker;
}

namespace spindle::automation {

struct Reward {
	QString id;
	QString title;
	QString prompt;
	int cost = 0;
	bool enabled = true;
	bool paused = false;
	bool inStock = true;
	bool cooldownOn = false;
	int cooldownSec = 0;
	bool userInput = false;
	bool skipQueue = false; // redemptions arrive already fulfilled
	bool manageable = false; // created with this app's Client ID
};

struct Redemption {
	QString id; // Twitch redemption id
	QString rewardId;
	QString rewardTitle;
	QString user;  // display name (plain text)
	QString input; // what the viewer typed: untrusted, plain text only
	int cost = 0;
	QDateTime at;          // UTC
	QString status;        // unfulfilled, fulfilled, canceled (as Twitch reports it)
	QString work;          // "", "working", "failed", "uncertain"
	QString note;          // last outcome, plain text
	bool test = false;
	bool backlog = false;  // read from Twitch's list, not received live
};

// The Helix calls, behind an interface so QA can use a recorded fixture that
// never reaches Twitch.
class RewardsBackend {
public:
	using Done = std::function<void(const twitch::HelixResult &result)>;
	virtual ~RewardsBackend() = default;
	virtual bool fixture() const { return false; }
	// Empty when the call can be made; otherwise why not (plain text).
	virtual QString readBlocker() const = 0;
	virtual QString writeBlocker() const = 0;
	virtual void listRewards(bool onlyManageable, Done done) = 0;
	virtual void createReward(const QJsonObject &reward, Done done) = 0;
	virtual void updateReward(const QString &rewardId, const QJsonObject &changes, Done done) = 0;
	virtual void updateRedemption(const QString &rewardId, const QString &redemptionId, const QString &status,
				      Done done) = 0;
	// One page of a reward's unfulfilled redemptions. The default (a backend
	// without the call) reports none.
	virtual void listUnfulfilled(const QString &rewardId, const QString &after, Done done)
	{
		Q_UNUSED(rewardId);
		Q_UNUSED(after);
		twitch::HelixResult none;
		none.ok = true;
		done(none);
	}
};

std::unique_ptr<RewardsBackend> makeHelixBackend(twitch::TwitchBroker *broker);

class RewardsService final : public QObject {
	Q_OBJECT

public:
	static constexpr int kInboxCapacity = 200;
	static constexpr int kMaxBacklogPages = 10; // per reward, 50 each
	static constexpr int kMaxBackoffMs = 60000;
	using Done = std::function<void(bool ok, bool uncertain, const QString &message)>;

	RewardsService(twitch::TwitchBroker *broker, events::EventBus *bus, QObject *parent = nullptr);
	~RewardsService() override;
	static RewardsService *instance();

	// QA: replaces the Helix backend with a fixture (nothing reaches Twitch).
	void setBackend(std::unique_ptr<RewardsBackend> backend);
	bool usingFixture() const;
	// QA: takes an event as if it came from Twitch; refused unless the
	// backend is a fixture.
	void qaInject(events::BusEvent event);

	QVector<Reward> rewards() const { return m_rewards; }
	bool known() const { return m_known; }
	bool refreshing() const { return m_refreshing; }
	QString lastError() const { return m_error; }
	QDateTime refreshedAt() const { return m_refreshedAt; }
	std::optional<Reward> reward(const QString &id) const;
	QStringList rewardIds() const;
	QStringList manageableIds() const;

	QString readBlocker() const;
	QString writeBlocker() const;

	// Read-only: lists every reward, then the ones this app may manage.
	void refresh();

	// Owner actions (the UI confirms first). Each refuses at once, with the
	// reason in *why, when the reward is not Studio's or the permission is missing.
	bool setEnabled(const QString &rewardId, bool enabled, QString *why, Done done);
	bool setPaused(const QString &rewardId, bool paused, QString *why, Done done);
	bool setCostAndCooldown(const QString &rewardId, int cost, int cooldownSec, QString *why, Done done);
	bool createReward(const QString &title, int cost, const QString &prompt, QString *why, Done done);
	// fulfill = true marks it fulfilled; false refunds the viewer's points.
	bool resolve(const QString &redemptionId, bool fulfill, QString *why, Done done);

	QVector<Redemption> inbox() const;
	std::optional<Redemption> redemption(const QString &id) const;
	int unresolvedCount() const;
	void clearInbox();
	// Reads redemptions that are waiting on Twitch into the inbox (see above).
	void hydrateInbox();
	bool hydrating() const { return m_hydrating; }
	int backlogAdded() const { return m_backlogAdded; }

signals:
	void rewardsChanged();
	void inboxChanged();
	// A write attempted on Twitch (for the automation audit and the log).
	void writeFinished(const QString &what, bool ok, bool uncertain, const QString &message);

private:
	void onBus(const events::BusEvent &event);
	bool updateReward(const QString &rewardId, const QJsonObject &changes, const QString &what, QString *why,
			  Done done);
	Redemption *find(const QString &id);
	static Reward fromJson(const QJsonObject &o);
	void refreshFailed(const twitch::HelixResult &result);
	void fetchBacklog(int generation, QStringList rewards, QString after, int pages, QVector<Redemption> found);
	// complete: every page was read (a failure leaves the back-off growing).
	void finishBacklog(const QVector<Redemption> &found, bool complete);
	void scheduleRetry(const char *what);

	QPointer<twitch::TwitchBroker> m_broker;
	std::unique_ptr<RewardsBackend> m_backend;
	QVector<Reward> m_rewards;
	bool m_known = false;
	bool m_refreshing = false;
	QString m_error;
	QDateTime m_refreshedAt;
	std::deque<Redemption> m_inbox; // newest first
	bool m_refreshQueued = false;
	bool m_hydrating = false;
	bool m_hydrateQueued = false;
	int m_hydrateGeneration = 0;
	int m_backlogAdded = 0;
	QSet<QString> m_settled; // redemptions Twitch reported resolved (bounded)
	QTimer m_retryTimer;
	int m_backoffMs = 2000;
	bool m_eventSubLive = false;
};

} // namespace spindle::automation

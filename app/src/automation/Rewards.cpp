// SPDX-License-Identifier: GPL-2.0-or-later
#include "automation/Rewards.hpp"

#include "core/Log.hpp"
#include "events/EventBus.hpp"
#include "twitch/TwitchBroker.hpp"

#include <QJsonArray>
#include <QSet>
#include <QTimer>

#include <algorithm>

namespace spindle::automation {

namespace {

RewardsService *g_instance = nullptr;

class HelixBackend final : public RewardsBackend {
public:
	explicit HelixBackend(twitch::TwitchBroker *broker) : m_broker(broker) {}

	QString readBlocker() const override
	{
		if (!m_broker)
			return QStringLiteral("Twitch is not available in this session.");
		const auto s = m_broker->state();
		if (s != twitch::ConnectionState::Connected && s != twitch::ConnectionState::Refreshing)
			return QStringLiteral("Sign in to Twitch in Settings → Connections to see your rewards.");
		if (!m_broker->hasScope(QStringLiteral("channel:read:redemptions")) &&
		    !m_broker->hasScope(QStringLiteral("channel:manage:redemptions")))
			return QStringLiteral("Add the \"Channel points\" permission in Settings → Connections.");
		return QString();
	}

	QString writeBlocker() const override
	{
		const QString read = readBlocker();
		if (!read.isEmpty())
			return read;
		if (!m_broker->hasScope(QStringLiteral("channel:manage:redemptions")))
			return QStringLiteral("Add the \"Manage rewards\" permission in Settings → Connections.");
		return QString();
	}

	void listRewards(bool onlyManageable, Done done) override
	{
		m_broker->api()->getCustomRewards(m_broker->identity().id, onlyManageable, std::move(done));
	}
	void createReward(const QJsonObject &reward, Done done) override
	{
		m_broker->api()->createCustomReward(m_broker->identity().id, reward, std::move(done));
	}
	void updateReward(const QString &rewardId, const QJsonObject &changes, Done done) override
	{
		m_broker->api()->updateCustomReward(m_broker->identity().id, rewardId, changes, std::move(done));
	}
	void updateRedemption(const QString &rewardId, const QString &redemptionId, const QString &status,
			      Done done) override
	{
		m_broker->api()->updateRedemptions(m_broker->identity().id, rewardId, {redemptionId}, status,
						   std::move(done));
	}

private:
	QPointer<twitch::TwitchBroker> m_broker;
};

QString outcome(const twitch::HelixResult &r)
{
	if (r.ok)
		return QStringLiteral("Done.");
	if (r.uncertain)
		return QStringLiteral("No answer from Twitch; it may or may not have happened. Recheck before trying "
				      "again.");
	return r.error.isEmpty() ? QStringLiteral("Twitch refused (HTTP %1).").arg(r.httpStatus) : r.error;
}

} // namespace

std::unique_ptr<RewardsBackend> makeHelixBackend(twitch::TwitchBroker *broker)
{
	return std::make_unique<HelixBackend>(broker);
}

RewardsService::RewardsService(twitch::TwitchBroker *broker, events::EventBus *bus, QObject *parent)
	: QObject(parent), m_broker(broker), m_backend(makeHelixBackend(broker))
{
	g_instance = this;
	if (bus)
		connect(bus, &events::EventBus::published, this, &RewardsService::onBus);
	if (broker) {
		// A new sign-in or new permissions: the list may now be readable.
		connect(broker, &twitch::TwitchBroker::identityChanged, this, [this]() {
			if (readBlocker().isEmpty())
				refresh();
		});
	}
}

RewardsService::~RewardsService()
{
	if (g_instance == this)
		g_instance = nullptr;
}

RewardsService *RewardsService::instance()
{
	return g_instance;
}

void RewardsService::setBackend(std::unique_ptr<RewardsBackend> backend)
{
	m_backend = std::move(backend);
	m_rewards.clear();
	m_known = false;
	m_error.clear();
	emit rewardsChanged();
}

bool RewardsService::usingFixture() const
{
	return m_backend && m_backend->fixture();
}

void RewardsService::qaInject(events::BusEvent event)
{
	if (!usingFixture()) {
		log::warn("[rewards] QA event refused: no fixture backend");
		return;
	}
	event.origin = events::Origin::Live;
	onBus(event);
}

std::optional<Reward> RewardsService::reward(const QString &id) const
{
	for (const Reward &r : m_rewards)
		if (r.id == id)
			return r;
	return std::nullopt;
}

QStringList RewardsService::rewardIds() const
{
	QStringList out;
	for (const Reward &r : m_rewards)
		out << r.id;
	return out;
}

QStringList RewardsService::manageableIds() const
{
	QStringList out;
	for (const Reward &r : m_rewards)
		if (r.manageable)
			out << r.id;
	return out;
}

QString RewardsService::readBlocker() const
{
	return m_backend ? m_backend->readBlocker() : QStringLiteral("Twitch is not available in this session.");
}

QString RewardsService::writeBlocker() const
{
	return m_backend ? m_backend->writeBlocker() : QStringLiteral("Twitch is not available in this session.");
}

Reward RewardsService::fromJson(const QJsonObject &o)
{
	Reward r;
	r.id = o.value(QStringLiteral("id")).toString().left(80);
	r.title = o.value(QStringLiteral("title")).toString().simplified().left(45);
	r.prompt = o.value(QStringLiteral("prompt")).toString().simplified().left(200);
	r.cost = o.value(QStringLiteral("cost")).toInt();
	r.enabled = o.value(QStringLiteral("is_enabled")).toBool(true);
	r.paused = o.value(QStringLiteral("is_paused")).toBool(false);
	r.inStock = o.value(QStringLiteral("is_in_stock")).toBool(true);
	r.userInput = o.value(QStringLiteral("is_user_input_required")).toBool(false);
	r.skipQueue = o.value(QStringLiteral("should_redemptions_skip_request_queue")).toBool(false);
	const QJsonObject cd = o.value(QStringLiteral("global_cooldown_setting")).toObject();
	r.cooldownOn = cd.value(QStringLiteral("is_enabled")).toBool(false);
	r.cooldownSec = cd.value(QStringLiteral("global_cooldown_seconds")).toInt(0);
	return r;
}

void RewardsService::refresh()
{
	const QString why = readBlocker();
	if (!why.isEmpty()) {
		m_error = why;
		emit rewardsChanged();
		return;
	}
	if (m_refreshing) {
		m_refreshQueued = true;
		return;
	}
	m_refreshing = true;
	emit rewardsChanged();
	QPointer<RewardsService> self(this);
	m_backend->listRewards(false, [self](const twitch::HelixResult &all) {
		if (!self)
			return;
		if (!all.ok) {
			self->m_refreshing = false;
			self->m_error = outcome(all);
			emit self->rewardsChanged();
			return;
		}
		QVector<Reward> list;
		for (const QJsonValue &v : all.data)
			list.append(fromJson(v.toObject()));
		self->m_backend->listRewards(true, [self, list](const twitch::HelixResult &mine) mutable {
			if (!self)
				return;
			self->m_refreshing = false;
			if (!mine.ok) {
				// Without the second answer nothing is known to be manageable:
				// everything stays read-only.
				self->m_error = QStringLiteral("Rewards listed, but Twitch did not say which ones Spindle "
							       "Studio may change: %1")
							.arg(outcome(mine));
			} else {
				self->m_error.clear();
				QSet<QString> ids;
				for (const QJsonValue &v : mine.data)
					ids.insert(v.toObject().value(QStringLiteral("id")).toString());
				for (Reward &r : list)
					r.manageable = ids.contains(r.id);
			}
			std::sort(list.begin(), list.end(), [](const Reward &a, const Reward &b) {
				return a.cost != b.cost ? a.cost < b.cost : a.title < b.title;
			});
			self->m_rewards = list;
			self->m_known = true;
			self->m_refreshedAt = QDateTime::currentDateTimeUtc();
			// Titles in the inbox follow the current names.
			for (Redemption &d : self->m_inbox)
				for (const Reward &r : self->m_rewards)
					if (r.id == d.rewardId)
						d.rewardTitle = r.title;
			emit self->rewardsChanged();
			emit self->inboxChanged();
			if (self->m_refreshQueued) {
				self->m_refreshQueued = false;
				QTimer::singleShot(0, self, &RewardsService::refresh);
			}
		});
	});
}

bool RewardsService::updateReward(const QString &rewardId, const QJsonObject &changes, const QString &what,
				  QString *why, Done done)
{
	const auto r = reward(rewardId);
	QString block = writeBlocker();
	if (block.isEmpty() && !r)
		block = QStringLiteral("That reward is not in the current list; refresh first.");
	if (block.isEmpty() && !r->manageable)
		block = QStringLiteral("\"%1\" was not created by Spindle Studio, so Twitch lets only its own app (or the "
				       "Twitch dashboard) change it.")
				.arg(r->title);
	if (!block.isEmpty()) {
		if (why)
			*why = block;
		return false;
	}
	QPointer<RewardsService> self(this);
	m_backend->updateReward(rewardId, changes, [self, rewardId, what, done](const twitch::HelixResult &res) {
		const QString msg = outcome(res);
		if (self) {
			if (res.ok && !res.data.isEmpty()) {
				const Reward updated = fromJson(res.first());
				for (Reward &x : self->m_rewards)
					if (x.id == rewardId) {
						const bool manageable = x.manageable;
						x = updated;
						x.manageable = manageable;
					}
				emit self->rewardsChanged();
			}
			log::info("[rewards] %s: %s", what.toUtf8().constData(),
				  res.ok ? "done" : (res.uncertain ? "outcome unknown" : "refused"));
			emit self->writeFinished(what, res.ok, res.uncertain, msg);
		}
		if (done)
			done(res.ok, res.uncertain, msg);
	});
	return true;
}

bool RewardsService::setEnabled(const QString &rewardId, bool enabled, QString *why, Done done)
{
	return updateReward(rewardId, QJsonObject{{QStringLiteral("is_enabled"), enabled}},
			    enabled ? QStringLiteral("Turn the reward on") : QStringLiteral("Turn the reward off"), why,
			    std::move(done));
}

bool RewardsService::setPaused(const QString &rewardId, bool paused, QString *why, Done done)
{
	return updateReward(rewardId, QJsonObject{{QStringLiteral("is_paused"), paused}},
			    paused ? QStringLiteral("Pause the reward") : QStringLiteral("Resume the reward"), why,
			    std::move(done));
}

bool RewardsService::setCostAndCooldown(const QString &rewardId, int cost, int cooldownSec, QString *why, Done done)
{
	if (cost < 1) {
		if (why)
			*why = QStringLiteral("A reward costs at least 1 point.");
		return false;
	}
	cooldownSec = std::clamp(cooldownSec, 0, 604800);
	QJsonObject changes{{QStringLiteral("cost"), cost},
			    {QStringLiteral("is_global_cooldown_enabled"), cooldownSec > 0}};
	if (cooldownSec > 0)
		changes.insert(QStringLiteral("global_cooldown_seconds"), cooldownSec);
	return updateReward(rewardId, changes, QStringLiteral("Change cost and cooldown"), why, std::move(done));
}

bool RewardsService::createReward(const QString &title, int cost, const QString &prompt, QString *why, Done done)
{
	QString block = writeBlocker();
	const QString t = title.simplified().left(45);
	if (block.isEmpty() && t.isEmpty())
		block = QStringLiteral("Give the reward a title.");
	if (block.isEmpty() && cost < 1)
		block = QStringLiteral("A reward costs at least 1 point.");
	if (!block.isEmpty()) {
		if (why)
			*why = block;
		return false;
	}
	// Created switched off: viewers see it only after the owner turns it on.
	const QJsonObject body{{QStringLiteral("title"), t},
			       {QStringLiteral("cost"), cost},
			       {QStringLiteral("prompt"), prompt.simplified().left(200)},
			       {QStringLiteral("is_enabled"), false}};
	QPointer<RewardsService> self(this);
	m_backend->createReward(body, [self, done](const twitch::HelixResult &res) {
		const QString msg = outcome(res);
		if (self) {
			if (res.ok && !res.data.isEmpty()) {
				Reward r = fromJson(res.first());
				r.manageable = true; // created by this app's Client ID
				self->m_rewards.append(r);
				emit self->rewardsChanged();
			}
			log::info("[rewards] reward created: %s", res.ok ? "done" : (res.uncertain ? "outcome unknown" : "refused"));
			emit self->writeFinished(QStringLiteral("Create the reward"), res.ok, res.uncertain, msg);
		}
		if (done)
			done(res.ok, res.uncertain, msg);
	});
	return true;
}

Redemption *RewardsService::find(const QString &id)
{
	for (Redemption &d : m_inbox)
		if (d.id == id)
			return &d;
	return nullptr;
}

bool RewardsService::resolve(const QString &redemptionId, bool fulfill, QString *why, Done done)
{
	Redemption *d = find(redemptionId);
	QString block;
	if (!d)
		block = QStringLiteral("That redemption is no longer in the inbox.");
	else if (d->test)
		block = QStringLiteral("TEST redemptions are not on Twitch; nothing to send.");
	else if (d->status != QLatin1String("unfulfilled"))
		block = QStringLiteral("Twitch already reports this redemption as %1.").arg(d->status);
	else if (d->work == QLatin1String("working"))
		block = QStringLiteral("An answer from Twitch is still awaited.");
	else if (d->work == QLatin1String("uncertain"))
		block = QStringLiteral("The last attempt got no answer. Check Twitch's reward queue before trying again.");
	if (block.isEmpty())
		block = writeBlocker();
	if (block.isEmpty()) {
		const auto r = reward(d->rewardId);
		if (!r || !r->manageable)
			block = QStringLiteral("Only the app that created \"%1\" can complete its redemptions. Use Twitch's "
					       "reward queue.")
					.arg(d->rewardTitle);
	}
	if (!block.isEmpty()) {
		if (why)
			*why = block;
		return false;
	}
	d->work = QStringLiteral("working");
	d->note.clear();
	emit inboxChanged();
	const QString rewardId = d->rewardId;
	const QString status = fulfill ? QStringLiteral("FULFILLED") : QStringLiteral("CANCELED");
	QPointer<RewardsService> self(this);
	m_backend->updateRedemption(rewardId, redemptionId, status,
				    [self, redemptionId, fulfill, done](const twitch::HelixResult &res) {
					    const QString msg = outcome(res);
					    if (self) {
						    if (Redemption *x = self->find(redemptionId)) {
							    if (res.ok) {
								    x->work.clear();
								    x->status = fulfill ? QStringLiteral("fulfilled")
											: QStringLiteral("canceled");
								    x->note = fulfill ? QStringLiteral("Marked fulfilled.")
										      : QStringLiteral("Refunded.");
							    } else {
								    x->work = res.uncertain ? QStringLiteral("uncertain")
											    : QStringLiteral("failed");
								    x->note = msg;
							    }
						    }
						    log::info("[rewards] redemption %s: %s",
							      fulfill ? "fulfil" : "refund",
							      res.ok ? "done" : (res.uncertain ? "outcome unknown" : "refused"));
						    emit self->inboxChanged();
						    emit self->writeFinished(fulfill ? QStringLiteral("Mark the redemption fulfilled")
										     : QStringLiteral("Refund the redemption"),
									     res.ok, res.uncertain, msg);
					    }
					    if (done)
						    done(res.ok, res.uncertain, msg);
				    });
	return true;
}

QVector<Redemption> RewardsService::inbox() const
{
	return QVector<Redemption>(m_inbox.begin(), m_inbox.end());
}

std::optional<Redemption> RewardsService::redemption(const QString &id) const
{
	for (const Redemption &d : m_inbox)
		if (d.id == id)
			return d;
	return std::nullopt;
}

int RewardsService::unresolvedCount() const
{
	return int(std::count_if(m_inbox.begin(), m_inbox.end(),
				 [](const Redemption &d) { return d.status == QLatin1String("unfulfilled"); }));
}

void RewardsService::clearInbox()
{
	m_inbox.clear();
	emit inboxChanged();
}

void RewardsService::onBus(const events::BusEvent &event)
{
	const twitch::ActivityEvent &t = event.twitch;
	if (event.kind == events::Kind::Redemption) {
		const QString id = t.groupId.isEmpty() ? t.id : t.groupId;
		if (id.isEmpty() || find(id))
			return; // the same redemption again (reconnect): one entry
		Redemption d;
		d.id = id;
		d.rewardId = t.rewardId;
		d.rewardTitle = t.detail;
		d.user = t.userName.isEmpty() ? t.userLogin : t.userName;
		d.input = t.text;
		d.cost = t.amount;
		d.at = t.timestamp.isValid() ? t.timestamp : event.at;
		d.status = t.status.isEmpty() ? QStringLiteral("unfulfilled") : t.status;
		d.test = event.isTest();
		m_inbox.push_front(d);
		while (int(m_inbox.size()) > kInboxCapacity)
			m_inbox.pop_back();
		emit inboxChanged();
	} else if (event.kind == events::Kind::RedemptionUpdated) {
		if (Redemption *d = find(t.groupId)) {
			if (!t.status.isEmpty())
				d->status = t.status;
			// Twitch's word settles an uncertain attempt.
			if (d->work == QLatin1String("uncertain") || d->work == QLatin1String("working"))
				d->work.clear();
			emit inboxChanged();
		}
	} else if (event.kind == events::Kind::RewardChanged && !event.isTest()) {
		if (readBlocker().isEmpty())
			QTimer::singleShot(1500, this, &RewardsService::refresh);
	}
}

} // namespace spindle::automation

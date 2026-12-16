// SPDX-License-Identifier: GPL-2.0-or-later
#include "automation/AutomationEngine.hpp"

#include "alerts/AlertEngine.hpp"
#include "app/Studio.hpp"
#include "automation/Rewards.hpp"
#include "core/JsonStore.hpp"
#include "core/Log.hpp"
#include "twitch/TwitchBroker.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <limits>

namespace spindle::automation {

namespace {

AutomationEngine *g_instance = nullptr;
constexpr int kSeenCapacity = 2000;

class BrokerOutlet final : public TwitchOutlet {
public:
	explicit BrokerOutlet(twitch::TwitchBroker *broker) : m_broker(broker) {}
	QString chatBlocker() const override
	{
		if (!m_broker)
			return QStringLiteral("Twitch is not available in this session.");
		QString why;
		if (!m_broker->canSendAs(true, &why))
			return why + QStringLiteral(" Automation replies are sent only by the bot account.");
		return QString();
	}
	void sendBotChat(const QString &text, Done done) override
	{
		m_broker->sendChat(text, true, QString(), std::move(done));
	}
	QString botUserId() const override { return m_broker ? m_broker->botIdentity().id : QString(); }
	QString broadcasterId() const override { return m_broker ? m_broker->identity().id : QString(); }

private:
	QPointer<twitch::TwitchBroker> m_broker;
};

QString roleKey(twitch::ChatRole r)
{
	return twitch::chatRoleName(r);
}

int roleRank(const QString &key)
{
	static const QStringList order = {QStringLiteral("viewer"), QStringLiteral("subscriber"), QStringLiteral("vip"),
					  QStringLiteral("moderator"), QStringLiteral("broadcaster")};
	return std::max<int>(0, int(order.indexOf(key)));
}

QString busKeyFor(const QString &triggerKey)
{
	// Trigger keys are the bus kind keys for channel events.
	return triggerKey;
}

QJsonObject entryJson(const AuditEntry &e)
{
	QJsonArray steps;
	for (const AuditStep &s : e.steps)
		steps.append(QJsonObject{{QStringLiteral("a"), s.action}, {QStringLiteral("r"), s.result},
					 {QStringLiteral("d"), s.detail}});
	return QJsonObject{{QStringLiteral("id"), double(e.id)},
			   {QStringLiteral("at"), e.at.toString(Qt::ISODateWithMs)},
			   {QStringLiteral("ruleId"), e.ruleId},
			   {QStringLiteral("rule"), e.ruleName},
			   {QStringLiteral("trigger"), e.trigger},
			   {QStringLiteral("test"), e.test},
			   {QStringLiteral("fixture"), e.fixture},
			   {QStringLiteral("mode"), e.mode},
			   {QStringLiteral("outcome"), e.outcome},
			   {QStringLiteral("note"), e.note},
			   {QStringLiteral("steps"), steps}};
}

AuditEntry entryFromJson(const QJsonObject &o)
{
	AuditEntry e;
	e.id = quint64(o.value(QStringLiteral("id")).toDouble());
	e.at = QDateTime::fromString(o.value(QStringLiteral("at")).toString(), Qt::ISODateWithMs);
	e.ruleId = o.value(QStringLiteral("ruleId")).toString();
	e.ruleName = o.value(QStringLiteral("rule")).toString().left(80);
	e.trigger = o.value(QStringLiteral("trigger")).toString().left(160);
	e.test = o.value(QStringLiteral("test")).toBool();
	e.fixture = o.value(QStringLiteral("fixture")).toBool();
	e.mode = o.value(QStringLiteral("mode")).toString().left(20);
	e.outcome = o.value(QStringLiteral("outcome")).toString().left(20);
	e.note = o.value(QStringLiteral("note")).toString().left(300);
	for (const QJsonValue &v : o.value(QStringLiteral("steps")).toArray()) {
		const QJsonObject s = v.toObject();
		e.steps.append({s.value(QStringLiteral("a")).toString().left(160), s.value(QStringLiteral("r")).toString().left(20),
				s.value(QStringLiteral("d")).toString().left(300)});
	}
	return e;
}

} // namespace

QString modeKey(Mode mode)
{
	switch (mode) {
	case Mode::Off:
		return QStringLiteral("off");
	case Mode::DryRun:
		return QStringLiteral("dryrun");
	case Mode::Armed:
		return QStringLiteral("armed");
	}
	return QStringLiteral("off");
}

QString modeLabel(Mode mode)
{
	switch (mode) {
	case Mode::Off:
		return QStringLiteral("Off");
	case Mode::DryRun:
		return QStringLiteral("Dry run");
	case Mode::Armed:
		return QStringLiteral("Armed");
	}
	return QStringLiteral("Off");
}

AutomationEngine::AutomationEngine(Studio *studio, events::EventBus *bus, alerts::AlertEngine *alerts,
				   twitch::TwitchBroker *broker, RewardsService *rewards, QObject *parent)
	: QObject(parent),
	  m_studio(studio),
	  m_alerts(alerts),
	  m_broker(broker),
	  m_rewards(rewards),
	  m_outlet(std::make_unique<BrokerOutlet>(broker))
{
	g_instance = this;
	load();
	loadAuditTail();
	if (bus)
		connect(bus, &events::EventBus::published, this, &AutomationEngine::onBus);
	m_tempTimer.setSingleShot(true);
	connect(&m_tempTimer, &QTimer::timeout, this, &AutomationEngine::restoreDueVisibility);
	m_auditDirtyTimer.setSingleShot(true);
	m_auditDirtyTimer.setInterval(2000);
	connect(&m_auditDirtyTimer, &QTimer::timeout, this, &AutomationEngine::writeDirtyAudit);
	m_auditLossTimer.setSingleShot(true);
	m_auditLossTimer.setInterval(1000);
	connect(&m_auditLossTimer, &QTimer::timeout, this, &AutomationEngine::reportAuditLoss);
	if (studio) {
		connect(studio, &Studio::collectionAboutToChange, this,
			[this]() { revertTemporaryVisibility("the scene collection is switching"); });
		connect(studio, &Studio::aboutToFinalSave, this,
			[this]() { revertTemporaryVisibility("Spindle Studio is closing"); });
	}
}

AutomationEngine::~AutomationEngine()
{
	writeDirtyAudit(); // m_auditWriter drains its queue when destroyed
	reportAuditLoss();
	if (g_instance == this)
		g_instance = nullptr;
}

AutomationEngine *AutomationEngine::instance()
{
	return g_instance;
}

// --- persistence ---------------------------------------------------------------------------------

void AutomationEngine::load()
{
	m_rules.clear();
	m_readOnly = false;
	m_loadProblem.clear();
	const jsonstore::LoadResult res = jsonstore::load(QString::fromLatin1(kStoreName), kSchemaVersion);
	if (res.tooNew) {
		m_readOnly = true;
		m_loadProblem = QStringLiteral("The automation rules were saved by a newer Spindle Studio. They are kept "
					       "unchanged and nothing runs.");
		m_mode = Mode::Off;
		return;
	}
	if (!res.error.isEmpty())
		m_loadProblem = res.fromBackup
					 ? QStringLiteral("The rules file could not be read, so its last good copy was used. The "
							  "damaged file was kept next to it.")
					 : QStringLiteral("The rules file could not be read (%1). It was kept next to the new one, "
							  "and rules start empty.")
						   .arg(res.error);
	for (const QJsonValue &v : res.data.value(QStringLiteral("rules")).toArray()) {
		if (m_rules.size() >= kMaxRules)
			break;
		m_rules.append(ruleFromJson(v.toObject()));
	}
	// Never armed after a start: the saved mode is Off or Dry run.
	m_mode = res.data.value(QStringLiteral("mode")).toString() == QLatin1String("off") ? Mode::Off : Mode::DryRun;
	log::info("[automation] %d rule(s), %d enabled; mode %s", int(m_rules.size()),
		  int(std::count_if(m_rules.begin(), m_rules.end(), [](const Rule &r) { return r.enabled; })),
		  qUtf8Printable(modeLabel(m_mode)));
}

void AutomationEngine::save()
{
	if (m_readOnly)
		return;
	QJsonArray rules;
	for (const Rule &r : m_rules)
		rules.append(toJson(r));
	const QJsonObject data{{QStringLiteral("mode"), m_mode == Mode::Off ? QStringLiteral("off") : QStringLiteral("dryrun")},
			       {QStringLiteral("rules"), rules}};
	QString error;
	if (!jsonstore::save(QString::fromLatin1(kStoreName), kSchemaVersion, data, &error))
		log::warn("[automation] rules not saved: %s", qUtf8Printable(error));
}

void AutomationEngine::qaReload()
{
	cancelAll();
	load();
	emit rulesChanged();
	emit modeChanged();
}

// --- rules ---------------------------------------------------------------------------------------

std::optional<Rule> AutomationEngine::rule(const QString &id) const
{
	for (const Rule &r : m_rules)
		if (r.id == id)
			return r;
	return std::nullopt;
}

bool AutomationEngine::saveRule(Rule r, QString *why, QString *savedId)
{
	auto no = [why](const QString &w) {
		if (why)
			*why = w;
		return false;
	};
	if (m_readOnly)
		return no(m_loadProblem);
	r.name = r.name.simplified().left(80);
	if (r.isCommand())
		r.trigger.command = normaliseCommand(r.trigger.command);
	const QStringList problems = checkRuleShape(r);
	if (!problems.isEmpty())
		return no(problems.join(QLatin1Char('\n')));
	if (r.isCommand())
		for (const Rule &o : m_rules)
			if (o.id != r.id && o.isCommand() && o.trigger.command == r.trigger.command)
				return no(QStringLiteral("Another rule already answers !%1.").arg(r.trigger.command));
	const bool known = !r.id.isEmpty() && std::any_of(m_rules.cbegin(), m_rules.cend(),
							   [&r](const Rule &x) { return x.id == r.id; });
	// A new rule, with or without an id of its own (the flow editor gives its
	// drafts one), counts against the limit.
	if (!known && m_rules.size() >= kMaxRules)
		return no(QStringLiteral("There are already %1 rules.").arg(kMaxRules));
	if (r.id.isEmpty())
		r.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
	if (known) {
		for (Rule &x : m_rules)
			if (x.id == r.id)
				x = r;
	} else {
		m_rules.append(r);
	}
	if (savedId)
		*savedId = r.id;
	save();
	emit rulesChanged();
	return true;
}

bool AutomationEngine::removeRule(const QString &id)
{
	if (m_readOnly)
		return false;
	const auto before = m_rules.size();
	m_rules.erase(std::remove_if(m_rules.begin(), m_rules.end(), [&id](const Rule &r) { return r.id == id; }),
		      m_rules.end());
	if (m_rules.size() == before)
		return false;
	// Waiting runs of a removed rule do not run, and spend no cooldown
	// (AUT-6); refunded newest first, as in cancelAll().
	for (auto it = m_queue.rbegin(); it != m_queue.rend(); ++it)
		if ((*it)->rule.id == id)
			refundCooldown(**it);
	m_queue.erase(std::remove_if(m_queue.begin(), m_queue.end(),
				     [&id](const std::unique_ptr<Run> &run) { return run->rule.id == id; }),
		      m_queue.end());
	save();
	emit rulesChanged();
	emit queueChanged();
	return true;
}

bool AutomationEngine::setRuleEnabled(const QString &id, bool enabled, QString *why)
{
	for (Rule &r : m_rules) {
		if (r.id != id)
			continue;
		if (enabled) {
			const QStringList p = checkRuleShape(r);
			if (!p.isEmpty()) {
				if (why)
					*why = p.join(QLatin1Char('\n'));
				return false;
			}
		}
		if (m_readOnly) {
			if (why)
				*why = m_loadProblem;
			return false;
		}
		r.enabled = enabled;
		save();
		emit rulesChanged();
		return true;
	}
	if (why)
		*why = QStringLiteral("The rule no longer exists.");
	return false;
}

QString AutomationEngine::addStarter(const QString &key)
{
	for (const Starter &s : starters()) {
		if (s.key != key)
			continue;
		Rule r = s.rule;
		r.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
		r.enabled = false;
		// Two copies of a command starter would answer the same command.
		if (r.isCommand())
			for (const Rule &o : m_rules)
				if (o.isCommand() && o.trigger.command == r.trigger.command)
					return o.id;
		if (m_readOnly || m_rules.size() >= kMaxRules)
			return QString();
		m_rules.append(r);
		save();
		emit rulesChanged();
		return r.id;
	}
	return QString();
}

Environment AutomationEngine::environment() const
{
	Environment env;
	engine::BroadcastEngine *eng = m_studio ? m_studio->engine() : nullptr;
	if (eng) {
		for (const engine::SceneInfo &s : eng->scenes()) {
			env.sceneUuids << s.uuid;
			for (const engine::SceneItemInfo &it : eng->sceneItems(s.uuid))
				env.items << QStringLiteral("%1:%2").arg(s.uuid).arg(it.id);
		}
	}
	if (m_alerts) {
		for (const alerts::KindRule &k : m_alerts->rules())
			if (!k.video.isEmpty())
				env.alertKinds << k.key;
		if (!env.alertKinds.contains(QStringLiteral("resub")) && env.alertKinds.contains(QStringLiteral("sub")))
			env.alertKinds << QStringLiteral("resub");
	}
	if (m_rewards) {
		env.rewardsKnown = m_rewards->known();
		env.rewardIds = m_rewards->rewardIds();
		env.manageableRewardIds = m_rewards->manageableIds();
	}
	return env;
}

QStringList AutomationEngine::problems(const Rule &r) const
{
	return checkRule(r, environment());
}

QStringList AutomationEngine::runtimeProblems(const Rule &r, bool test) const
{
	const Environment env = environment();
	QStringList p = checkRule(r, env);
	if (test) {
		// TEST runs never write to Twitch, so what Twitch would allow does not matter.
		p.erase(std::remove_if(p.begin(), p.end(),
				       [](const QString &s) {
					       return s.startsWith(QLatin1String("Twitch lets only")) ||
						      s.startsWith(QLatin1String("The reward \""));
				       }),
			p.end());
	}
	for (const Action &a : r.actions) {
		if (a.type == kActAlert && m_alerts && !m_alerts->enabled())
			p << QStringLiteral("Studio alerts are turned off.");
		if (test)
			continue;
		if (a.type == kActReply) {
			const QString why = m_outlet ? m_outlet->chatBlocker() : QStringLiteral("Twitch is not available.");
			if (!why.isEmpty())
				p << why;
		}
		if (a.type == kActRedemption) {
			if (!m_rewards)
				p << QStringLiteral("Channel points are not available.");
			else if (!m_rewards->writeBlocker().isEmpty())
				p << m_rewards->writeBlocker();
			else if (!m_rewards->known())
				p << QStringLiteral("The reward list has not been read from Twitch yet, so it is not known whether "
						    "Spindle Studio may complete this reward's redemptions.");
		}
	}
	p.removeDuplicates();
	return p;
}

// --- mode ----------------------------------------------------------------------------------------

void AutomationEngine::setMode(Mode mode)
{
	if (mode == Mode::Armed)
		return; // only through arm()
	if (m_mode == mode)
		return;
	if (m_mode == Mode::Armed)
		cancelAll();
	m_mode = mode;
	if (mode == Mode::Off)
		cancelAll();
	save();
	log::info("[automation] mode: %s", qUtf8Printable(modeLabel(m_mode)));
	emit modeChanged();
}

bool AutomationEngine::arm(QString *why)
{
	if (m_readOnly) {
		if (why)
			*why = m_loadProblem;
		return false;
	}
	if (m_mode == Mode::Armed)
		return true;
	// Cooldowns traced in dry run do not hold back the first live runs.
	m_lastRun.clear();
	m_lastUser.clear();
	cancelAll();
	m_mode = Mode::Armed;
	log::info("[automation] armed by the owner");
	emit modeChanged();
	return true;
}

void AutomationEngine::disarm()
{
	if (m_mode != Mode::Armed)
		return;
	cancelAll();
	m_mode = Mode::DryRun;
	save();
	log::info("[automation] disarmed");
	emit modeChanged();
}

// --- events --------------------------------------------------------------------------------------

void AutomationEngine::onBus(const events::BusEvent &event)
{
	if (m_mode == Mode::Off)
		return;
	consider(event, !event.isTest());
}

void AutomationEngine::qaProcessLive(events::BusEvent event)
{
	if (!usingFixture()) {
		log::warn("[automation] QA live event refused: no fixture outlet");
		return;
	}
	event.origin = events::Origin::Live;
	if (m_mode == Mode::Off)
		return;
	consider(event, true);
}

QString AutomationEngine::eventKey(const Rule &rule, const events::BusEvent &event) const
{
	const twitch::ActivityEvent &t = event.twitch;
	QString id;
	if (event.kind == events::Kind::Redemption && !t.groupId.isEmpty())
		id = QStringLiteral("redemption:") + t.groupId; // logical identity
	else if (!t.id.isEmpty())
		id = t.id;
	else
		id = QStringLiteral("seq:%1").arg(event.seq);
	return (event.isTest() ? QStringLiteral("t|") : QStringLiteral("l|")) + rule.id + QLatin1Char('|') + id;
}

bool AutomationEngine::matches(const Rule &r, const events::BusEvent &event, QString *skip) const
{
	const twitch::ActivityEvent &t = event.twitch;
	const QString kind = r.trigger.kind;
	if (kind == QLatin1String("manual"))
		return false;
	if (kind == QLatin1String("command")) {
		if (event.kind != events::Kind::ChatMessage)
			return false;
		if (commandIn(t.text) != r.trigger.command)
			return false;
		// The bot's own messages and Studio's own replies never trigger anything.
		const QString bot = m_outlet ? m_outlet->botUserId() : QString();
		if (!bot.isEmpty() && t.userId == bot)
			return false;
		if (m_recentReplies.contains(t.text.trimmed()))
			return false;
	} else {
		if (events::kindKey(event.kind) != busKeyFor(kind))
			return false;
		if (kind == QLatin1String("redemption") && !r.trigger.rewardId.isEmpty() && t.rewardId != r.trigger.rewardId)
			return false;
	}
	// From here the rule is the target: say why it does not run.
	if (m_inAction) {
		*skip = QStringLiteral("Raised while another rule's action ran; rules do not trigger rules.");
		return false;
	}
	if (triggerHasAmount(kind) && r.when.minAmount > 0 && t.amount < r.when.minAmount) {
		*skip = QStringLiteral("%1 %2, below %3.").arg(t.amount).arg(amountLabel(kind)).arg(r.when.minAmount);
		return false;
	}
	if (kind == QLatin1String("command") && r.when.minRole != QLatin1String("viewer")) {
		const QString b = m_outlet ? m_outlet->broadcasterId() : QString();
		const QString role = roleKey(twitch::roleOf(t, b));
		if (roleRank(role) < roleRank(r.when.minRole)) {
			*skip = QStringLiteral("Needs %1 or above; Twitch reports %2.").arg(r.when.minRole, role);
			return false;
		}
	}
	if (!r.when.sceneUuid.isEmpty()) {
		engine::BroadcastEngine *eng = m_studio ? m_studio->engine() : nullptr;
		if (!eng || eng->currentSceneUuid() != r.when.sceneUuid) {
			*skip = QStringLiteral("Only while \"%1\" is on program.").arg(r.when.sceneName);
			return false;
		}
	}
	return true;
}

void AutomationEngine::consider(const events::BusEvent &event, bool live)
{
	Q_UNUSED(live);
	const qint64 now = QDateTime::currentMSecsSinceEpoch();
	for (const Rule &r : m_rules) {
		if (!r.enabled)
			continue;
		QString skip;
		if (!matches(r, event, &skip)) {
			if (!skip.isEmpty()) {
				AuditEntry e = startEntry(r, event, m_mode == Mode::DryRun);
				e.outcome = QStringLiteral("not run");
				e.note = skip;
				record(e);
			}
			continue;
		}
		const QString key = eventKey(r, event);
		if (m_seen.contains(key)) {
			AuditEntry e = startEntry(r, event, m_mode == Mode::DryRun);
			e.outcome = QStringLiteral("not run");
			e.note = QStringLiteral("Already ran for this event (Twitch sent it again).");
			record(e);
			continue;
		}
		// Cooldowns: TEST and live keep separate clocks.
		const QString scope = event.isTest() ? QStringLiteral("t:") : QStringLiteral("l:");
		const QString who = event.twitch.userId.isEmpty() ? event.twitch.userLogin.toLower() : event.twitch.userId;
		if (r.when.cooldownSec > 0) {
			const qint64 last = m_lastRun.value(scope + r.id, 0);
			if (last && now - last < qint64(r.when.cooldownSec) * 1000) {
				AuditEntry e = startEntry(r, event, m_mode == Mode::DryRun);
				e.outcome = QStringLiteral("not run");
				e.note = QStringLiteral("Cooling down: %1 s left.")
						 .arg((qint64(r.when.cooldownSec) * 1000 - (now - last) + 999) / 1000);
				record(e);
				continue;
			}
		}
		if (r.when.userCooldownSec > 0 && !who.isEmpty()) {
			const qint64 last = m_lastUser.value(scope + r.id + QLatin1Char(':') + who, 0);
			if (last && now - last < qint64(r.when.userCooldownSec) * 1000) {
				AuditEntry e = startEntry(r, event, m_mode == Mode::DryRun);
				e.outcome = QStringLiteral("not run");
				e.note = QStringLiteral("Cooling down for this viewer: %1 s left.")
						 .arg((qint64(r.when.userCooldownSec) * 1000 - (now - last) + 999) / 1000);
				record(e);
				continue;
			}
		}
		// Nothing is committed until the queue takes the run: a dropped run
		// leaves the cooldowns and the duplicate check as they were.
		Run *run = enqueue(r, event, m_mode != Mode::Armed);
		if (!run)
			continue;
		m_seen.insert(key, 1);
		m_seenOrder.push_back(key);
		while (int(m_seenOrder.size()) > kSeenCapacity) {
			m_seen.remove(m_seenOrder.front());
			m_seenOrder.pop_front();
		}
		run->startedAt = now;
		run->runKey = scope + r.id;
		run->previousRun = m_lastRun.value(run->runKey, 0);
		m_lastRun.insert(run->runKey, now);
		if (!who.isEmpty()) {
			run->userKey = scope + r.id + QLatin1Char(':') + who;
			run->previousUser = m_lastUser.value(run->userKey, 0);
			m_lastUser.insert(run->userKey, now);
			if (m_lastUser.size() > kUserCooldownCapacity)
				pruneUserCooldowns(now);
		}
	}
}

void AutomationEngine::qaSeedUserCooldowns(const QString &ruleId, const QString &tag, int count, qint64 newestMs,
					   qint64 stepMs)
{
	for (int i = 0; i < count; ++i)
		m_lastUser.insert(QStringLiteral("l:%1:%2-%3").arg(ruleId, tag).arg(i), newestMs - qint64(count - 1 - i) * stepMs);
}

void AutomationEngine::refundCooldown(const Run &run)
{
	// Only if no later run has restarted the clock since.
	auto restore = [&run](QHash<QString, qint64> &clocks, const QString &key, qint64 previous) {
		if (key.isEmpty() || clocks.value(key, -1) != run.startedAt)
			return;
		if (previous)
			clocks.insert(key, previous);
		else
			clocks.remove(key);
	};
	restore(m_lastRun, run.runKey, run.previousRun);
	restore(m_lastUser, run.userKey, run.previousUser);
}

void AutomationEngine::pruneUserCooldowns(qint64 now)
{
	// A clock older than the longest per-viewer cooldown can hold nothing back.
	int longestSec = 0;
	for (const Rule &r : m_rules)
		longestSec = std::max(longestSec, r.when.userCooldownSec);
	const qint64 horizon = now - qint64(longestSec) * 1000;
	for (auto it = m_lastUser.begin(); it != m_lastUser.end();)
		it = it.value() < horizon ? m_lastUser.erase(it) : std::next(it);
	// Still too many live clocks: let the oldest tenth go.
	const int target = kUserCooldownCapacity - kUserCooldownCapacity / 10;
	if (m_lastUser.size() <= target)
		return;
	QVector<qint64> stamps;
	stamps.reserve(m_lastUser.size());
	for (auto it = m_lastUser.cbegin(); it != m_lastUser.cend(); ++it)
		stamps.append(it.value());
	const qsizetype drop = m_lastUser.size() - target;
	std::nth_element(stamps.begin(), stamps.begin() + (drop - 1), stamps.end());
	const qint64 cutoff = stamps.at(drop - 1);
	qsizetype removed = 0;
	for (auto it = m_lastUser.begin(); it != m_lastUser.end() && removed < drop;) {
		if (it.value() <= cutoff) {
			it = m_lastUser.erase(it);
			++removed;
		} else {
			++it;
		}
	}
	log::info("[automation] per-viewer cooldowns trimmed to %lld", static_cast<long long>(m_lastUser.size()));
}

bool AutomationEngine::runTest(const QString &ruleId, QString *why)
{
	const auto found = rule(ruleId);
	if (!found) {
		if (why)
			*why = QStringLiteral("The rule no longer exists.");
		return false;
	}
	return testRun(*found, false, QString(), why);
}

bool AutomationEngine::traceRule(const Rule &rule, QString *why)
{
	if (rule.id.isEmpty()) {
		if (why)
			*why = QStringLiteral("The rule has no id to trace under.");
		return false;
	}
	const auto saved = this->rule(rule.id);
	const bool unsaved = !saved || toJson(*saved) != toJson(rule);
	return testRun(rule, true, unsaved ? QStringLiteral("Trace of unsaved changes.") : QStringLiteral("Trace."), why);
}

bool AutomationEngine::testRun(const Rule &r, bool traceOnly, const QString &preface, QString *why)
{
	const bool dry = traceOnly || m_mode != Mode::Armed;
	const QStringList shape = checkRuleShape(r);
	if (!shape.isEmpty()) {
		if (why)
			*why = shape.join(QLatin1Char('\n'));
		return false;
	}
	twitch::ActivityEvent t;
	t.fake = true;
	t.id = QStringLiteral("fake-automation-%1").arg(++m_testSerial);
	t.timestamp = QDateTime::currentDateTimeUtc();
	t.userLogin = QStringLiteral("test_viewer");
	t.userName = QStringLiteral("Test_Viewer");
	t.userId = QStringLiteral("test-user");
	const QString k = r.trigger.kind;
	int typical = 0;
	if (k == QLatin1String("bits"))
		typical = 100;
	else if (k == QLatin1String("raid"))
		typical = 12;
	else if (k == QLatin1String("gift"))
		typical = 5;
	else if (k == QLatin1String("resub"))
		typical = 6;
	t.amount = std::max(r.when.minAmount, typical);
	events::BusEvent e;
	e.origin = events::Origin::Test;
	e.at = t.timestamp;
	if (k == QLatin1String("command")) {
		e.kind = events::Kind::ChatMessage;
		t.type = QStringLiteral("channel.chat.message");
		t.text = QLatin1Char('!') + r.trigger.command;
		if (r.when.minRole != QLatin1String("viewer"))
			t.badges.append({r.when.minRole, QStringLiteral("1"), QString()});
	} else if (k == QLatin1String("redemption")) {
		e.kind = events::Kind::Redemption;
		t.type = QStringLiteral("channel.channel_points_custom_reward_redemption.add");
		t.rewardId = r.trigger.rewardId;
		t.detail = r.trigger.rewardTitle.isEmpty() ? QStringLiteral("Test reward") : r.trigger.rewardTitle;
		t.groupId = QStringLiteral("test-redemption-%1").arg(m_testSerial);
		t.status = QStringLiteral("unfulfilled");
	} else if (k == QLatin1String("manual")) {
		e.kind = events::Kind::Other;
	} else {
		e.kind = events::kindFromKey(k);
	}
	e.twitch = t;
	// Only this rule, enabled or not, and without its cooldowns: the owner asked for it.
	QString skip;
	if (k == QLatin1String("manual")) {
		engine::BroadcastEngine *eng = m_studio ? m_studio->engine() : nullptr;
		if (!r.when.sceneUuid.isEmpty() && (!eng || eng->currentSceneUuid() != r.when.sceneUuid))
			skip = QStringLiteral("Only while \"%1\" is on program.").arg(r.when.sceneName);
	} else {
		matches(r, e, &skip);
	}
	if (!skip.isEmpty()) {
		if (why)
			*why = skip;
		AuditEntry entry = startEntry(r, e, dry);
		entry.outcome = QStringLiteral("not run");
		entry.note = preface.isEmpty() ? skip : preface + QLatin1Char(' ') + skip;
		record(entry);
		return false;
	}
	Run *run = enqueue(r, e, dry);
	if (!run) {
		if (why)
			*why = QStringLiteral("The automation queue is full; the test run was not queued.");
		return false;
	}
	run->preface = preface;
	return true;
}

// --- queue and runs ------------------------------------------------------------------------------

// --- temporary visibility ------------------------------------------------------------------------

QString AutomationEngine::tempKey(const QString &scene, qint64 item)
{
	return scene + QLatin1Char(':') + QString::number(item);
}

void AutomationEngine::armTempTimer()
{
	if (m_tempVisibility.isEmpty()) {
		m_tempTimer.stop();
		return;
	}
	qint64 next = std::numeric_limits<qint64>::max();
	for (const TempVisibility &t : std::as_const(m_tempVisibility))
		next = std::min(next, t.deadline);
	const qint64 wait = std::max<qint64>(0, next - QDateTime::currentMSecsSinceEpoch());
	m_tempTimer.start(int(std::min<qint64>(wait, 24LL * 3600 * 1000)));
}

void AutomationEngine::restoreOne(const TempVisibility &t, const char *why)
{
	engine::BroadcastEngine *eng = m_studio ? m_studio->engine() : nullptr;
	if (!eng)
		return;
	for (const engine::SceneItemInfo &it : eng->sceneItems(t.scene)) {
		if (it.id != t.item)
			continue;
		if (it.visible != t.applied) {
			// Changed by hand meanwhile: the streamer's choice stands.
			log::info("[automation] a temporary change was left as the streamer set it (%s)", why);
			return;
		}
		if (it.visible != t.restoreTo)
			eng->setItemVisible(t.scene, t.item, t.restoreTo);
		return;
	}
	// The source left the scene meanwhile: nothing to put back.
}

void AutomationEngine::restoreDueVisibility()
{
	const qint64 now = QDateTime::currentMSecsSinceEpoch();
	QVector<TempVisibility> due;
	engine::BroadcastEngine *eng = m_studio ? m_studio->engine() : nullptr;
	for (auto it = m_tempVisibility.begin(); it != m_tempVisibility.end();) {
		if (it->deadline <= now) {
			due.append(*it);
			if (eng)
				eng->holdSavedVisibility(it->scene, it->item, std::nullopt);
			it = m_tempVisibility.erase(it);
		} else {
			++it;
		}
	}
	for (const TempVisibility &t : due)
		restoreOne(t, "time is up");
	armTempTimer();
}

void AutomationEngine::revertTemporaryVisibility(const char *why)
{
	if (m_tempVisibility.isEmpty())
		return;
	const auto all = m_tempVisibility;
	m_tempVisibility.clear();
	if (engine::BroadcastEngine *eng = m_studio ? m_studio->engine() : nullptr)
		for (const TempVisibility &t : all)
			eng->holdSavedVisibility(t.scene, t.item, std::nullopt);
	m_tempTimer.stop();
	for (const TempVisibility &t : all)
		restoreOne(t, why);
	log::info("[automation] %lld temporary source change(s) put back: %s", static_cast<long long>(all.size()), why);
}

AuditEntry AutomationEngine::startEntry(const Rule &r, const events::BusEvent &event, bool dry) const
{
	AuditEntry e;
	e.at = QDateTime::currentDateTimeUtc();
	e.ruleId = r.id;
	e.ruleName = r.name;
	e.test = event.isTest();
	e.fixture = usingFixture();
	e.mode = dry ? QStringLiteral("dry run") : QStringLiteral("armed");
	const twitch::ActivityEvent &t = event.twitch;
	QString who = t.userName.isEmpty() ? t.userLogin : t.userName;
	who = alerts::cleanName(who);
	QStringList parts{triggerLabel(r.trigger.kind)};
	if (r.isCommand())
		parts[0] = QStringLiteral("!%1").arg(r.trigger.command);
	if (r.trigger.kind == QLatin1String("redemption") && !t.detail.isEmpty())
		parts[0] = QStringLiteral("Reward \"%1\"").arg(t.detail.left(45));
	if (!who.isEmpty())
		parts << who;
	if (triggerHasAmount(r.trigger.kind) && t.amount > 0)
		parts << QString::number(t.amount);
	e.trigger = parts.join(QStringLiteral(" · "));
	return e;
}

AutomationEngine::Run *AutomationEngine::enqueue(const Rule &rule, const events::BusEvent &event, bool dry)
{
	int forRule = 0;
	for (const auto &run : m_queue)
		forRule += run->rule.id == rule.id ? 1 : 0;
	if (forRule >= kMaxPerRule || int(m_queue.size()) >= kMaxQueue) {
		++m_dropped;
		AuditEntry e = startEntry(rule, event, dry);
		e.outcome = QStringLiteral("dropped");
		e.note = forRule >= kMaxPerRule
				 ? QStringLiteral("%1 runs of this rule were already waiting.").arg(kMaxPerRule)
				 : QStringLiteral("The automation queue was full (%1 waiting).").arg(kMaxQueue);
		record(e);
		return nullptr;
	}
	auto run = std::make_unique<Run>();
	run->token = m_nextToken++;
	run->rule = rule;
	run->event = event;
	run->test = event.isTest();
	run->dry = dry;
	run->entry = startEntry(rule, event, dry);
	Run *queued = run.get();
	m_queue.push_back(std::move(run));
	emit queueChanged();
	QTimer::singleShot(0, this, &AutomationEngine::pump);
	return queued;
}

void AutomationEngine::pump()
{
	if (m_current || m_queue.empty())
		return;
	m_current = std::move(m_queue.front());
	m_queue.pop_front();
	m_current->clock.start();
	emit queueChanged();
	Run &run = *m_current;
	const QStringList problems = runtimeProblems(run.rule, run.test || run.dry);
	if (!problems.isEmpty()) {
		// Blocked before anything ran: the cooldown is not spent.
		refundCooldown(run);
		if (run.dry) {
			for (const Action &a : run.rule.actions)
				run.entry.steps.append({describeAction(a), QStringLiteral("would"), QString()});
			run.next = int(run.rule.actions.size()); // already listed: not "skipped" again (AUT-5)
			finish(QStringLiteral("not run"), QStringLiteral("Armed, this would not run: ") + problems.join(QLatin1Char(' ')));
		} else {
			// Fail closed: nothing of the run happens.
			finish(QStringLiteral("not run"), problems.join(QLatin1Char(' ')));
		}
		return;
	}
	const quint64 token = run.token;
	QTimer::singleShot(kRunTimeoutMs, this, [this, token]() {
		if (m_current && m_current->token == token)
			finish(QStringLiteral("failed"), QStringLiteral("Stopped after %1 s.").arg(kRunTimeoutMs / 1000));
	});
	step();
}

TemplateValues AutomationEngine::valuesFor(const Run &run) const
{
	const twitch::ActivityEvent &t = run.event.twitch;
	TemplateValues v;
	v.user = alerts::cleanName(t.userName.isEmpty() ? t.userLogin : t.userName);
	v.amount = t.amount;
	v.reward = t.detail;
	v.command = run.rule.trigger.command;
	return v;
}

void AutomationEngine::step()
{
	while (m_current) {
		Run &run = *m_current;
		if (run.next >= run.rule.actions.size()) {
			finish(run.dry ? QStringLiteral("dry run") : QStringLiteral("done"), QString());
			return;
		}
		const Action a = run.rule.actions.at(run.next++);
		if (run.dry) {
			QString detail;
			if (a.type == kActReply)
				detail = QStringLiteral("Would send as the bot: %1").arg(renderTemplate(a.text, valuesFor(run)));
			else if (a.type == kActRedemption)
				detail = run.test ? QStringLiteral("TEST redemption: nothing on Twitch.")
						  : QStringLiteral("Would tell Twitch: %1.")
							    .arg(a.status == QLatin1String("cancel") ? QStringLiteral("refund")
												      : QStringLiteral("fulfilled"));
			run.entry.steps.append({describeAction(a), QStringLiteral("would"), detail});
			continue;
		}
		const quint64 token = run.token;
		execute(a);
		// execute() either finished the run, started something asynchronous
		// (it then calls step() again), or completed the action.
		if (!m_current || m_current->token != token)
			return;
		if (!m_current->entry.steps.isEmpty() && m_current->entry.steps.back().result == QLatin1String("working"))
			return;
	}
}

void AutomationEngine::afterAsync(quint64 token, int delayMs)
{
	QTimer::singleShot(delayMs, this, [this, token]() {
		if (!m_current || m_current->token != token)
			return;
		if (!m_current->entry.steps.isEmpty())
			m_current->entry.steps.back().result = QStringLiteral("done");
		step();
	});
}

void AutomationEngine::execute(const Action &a)
{
	Run &run = *m_current;
	AuditStep s{describeAction(a), QStringLiteral("done"), QString()};
	engine::BroadcastEngine *eng = m_studio ? m_studio->engine() : nullptr;
	const quint64 token = run.token;
	m_inAction = true;
	struct Guard {
		bool &flag;
		~Guard() { flag = false; }
	} guard{m_inAction};

	if (a.type == kActAlert) {
		const TemplateValues v = valuesFor(run);
		QString why;
		if (!m_alerts || !m_alerts->playFromRule(a.alertKind, v.user, v.amount, run.test, &why)) {
			s.result = QStringLiteral("failed");
			s.detail = why.isEmpty() ? QStringLiteral("Alerts are not available.") : why;
		} else {
			s.detail = run.test ? QStringLiteral("Queued as a TEST alert.") : QStringLiteral("Queued.");
		}
	} else if (a.type == kActScene) {
		if (!eng || !eng->setCurrentScene(a.sceneUuid)) {
			s.result = QStringLiteral("failed");
			s.detail = QStringLiteral("The scene could not be shown.");
		}
	} else if (a.type == kActSource) {
		bool before = !a.visible;
		bool found = false;
		if (eng)
			for (const engine::SceneItemInfo &it : eng->sceneItems(a.sceneUuid))
				if (it.id == a.itemId) {
					before = it.visible;
					found = true;
				}
		if (!found) {
			s.result = QStringLiteral("failed");
			s.detail = QStringLiteral("The source is no longer in that scene.");
		} else {
			const QString key = tempKey(a.sceneUuid, a.itemId);
			const qint64 until = QDateTime::currentMSecsSinceEpoch() + a.durationMs;
			auto pending = m_tempVisibility.find(key);
			if (before == a.visible) {
				// Already as asked (libobs reports "no change" as false). An
				// earlier "for N seconds" on it lasts until the later end.
				if (a.durationMs > 0 && pending != m_tempVisibility.end() && pending->applied == a.visible) {
					pending->deadline = std::max(pending->deadline, until);
					armTempTimer();
					s.detail = QStringLiteral("Already %1; kept for %2 s.")
							   .arg(a.visible ? QStringLiteral("shown") : QStringLiteral("hidden"))
							   .arg(a.durationMs / 1000.0, 0, 'g', 3);
				} else {
					s.detail = a.visible ? QStringLiteral("Already shown.") : QStringLiteral("Already hidden.");
					if (a.durationMs == 0 && pending != m_tempVisibility.end()) {
						// A lasting change also replaces an earlier temporary
						// one when nothing had to move: the timer must not put
						// the source back against it (AUT-1).
						m_tempVisibility.erase(pending);
						eng->holdSavedVisibility(a.sceneUuid, a.itemId, std::nullopt);
						armTempTimer();
						s.detail += QStringLiteral(" Stays that way.");
					}
				}
			} else if (!eng->setItemVisible(a.sceneUuid, a.itemId, a.visible)) {
				s.result = QStringLiteral("failed");
				s.detail = QStringLiteral("The source could not be changed.");
			} else if (a.durationMs > 0) {
				// Put back as it was, even if the run is cancelled meanwhile.
				// Overlapping changes keep the state from before the first.
				if (pending == m_tempVisibility.end()) {
					m_tempVisibility.insert(key, TempVisibility{a.sceneUuid, a.itemId, before, a.visible, until});
					// Saved meanwhile, it is saved as it will be put back.
					eng->holdSavedVisibility(a.sceneUuid, a.itemId, before);
				} else {
					pending->applied = a.visible;
					pending->deadline = std::max(pending->deadline, until);
				}
				armTempTimer();
				s.detail = QStringLiteral("Put back after %1 s.").arg(a.durationMs / 1000.0, 0, 'g', 3);
			} else if (pending != m_tempVisibility.end()) {
				// A lasting change replaces an earlier temporary one.
				m_tempVisibility.erase(pending);
				eng->holdSavedVisibility(a.sceneUuid, a.itemId, std::nullopt);
				armTempTimer();
			}
		}
	} else if (a.type == kActWait) {
		s.result = QStringLiteral("working");
		run.entry.steps.append(s);
		afterAsync(token, a.durationMs);
		return;
	} else if (a.type == kActReply) {
		const QString text = renderTemplate(a.text, valuesFor(run));
		if (run.test) {
			s.result = QStringLiteral("test");
			s.detail = QStringLiteral("Not sent (TEST): %1").arg(text);
		} else {
			s.result = QStringLiteral("working");
			s.detail = text;
			run.entry.steps.append(s);
			m_recentReplies.insert(text);
			if (m_recentReplies.size() > 50)
				m_recentReplies.clear();
			auto answered = std::make_shared<bool>(false);
			QPointer<AutomationEngine> self(this);
			QTimer::singleShot(kTwitchTimeoutMs, this, [self, token, answered]() {
				if (!self || *answered || !self->m_current || self->m_current->token != token)
					return;
				*answered = true;
				self->m_current->entry.steps.back().result = QStringLiteral("uncertain");
				self->finish(QStringLiteral("uncertain"),
					     QStringLiteral("No answer from Twitch in %1 s. Not sent again.").arg(kTwitchTimeoutMs / 1000));
			});
			m_outlet->sendBotChat(text, [self, token, answered](const twitch::HelixResult &r) {
				if (!self || *answered || !self->m_current || self->m_current->token != token)
					return;
				*answered = true;
				AuditStep &st = self->m_current->entry.steps.back();
				if (r.ok) {
					st.result = QStringLiteral("done");
					self->step();
				} else if (r.uncertain) {
					st.result = QStringLiteral("uncertain");
					self->finish(QStringLiteral("uncertain"),
						     QStringLiteral("Twitch did not answer; the reply may or may not be in chat. Not sent "
								    "again."));
				} else {
					st.result = QStringLiteral("failed");
					self->finish(QStringLiteral("failed"), r.error.isEmpty() ? QStringLiteral("Not sent.") : r.error);
				}
			});
			return;
		}
	} else if (a.type == kActRedemption) {
		const bool fulfill = a.status != QLatin1String("cancel");
		const QString redemptionId = run.event.twitch.groupId;
		if (run.test) {
			s.result = QStringLiteral("test");
			s.detail = QStringLiteral("TEST redemption: nothing sent to Twitch.");
		} else {
			s.result = QStringLiteral("working");
			run.entry.steps.append(s);
			auto answered = std::make_shared<bool>(false);
			QPointer<AutomationEngine> self(this);
			QString why;
			const bool started = m_rewards && m_rewards->resolve(
				redemptionId, fulfill, &why, [self, token, answered](bool ok, bool uncertain, const QString &msg) {
					if (!self || *answered || !self->m_current || self->m_current->token != token)
						return;
					*answered = true;
					AuditStep &st = self->m_current->entry.steps.back();
					st.detail = msg;
					if (ok) {
						st.result = QStringLiteral("done");
						self->step();
					} else {
						st.result = uncertain ? QStringLiteral("uncertain") : QStringLiteral("failed");
						self->finish(st.result, uncertain ? QStringLiteral("No clear answer from Twitch; "
												   "check the reward queue. Not "
												   "sent again.")
										  : msg);
					}
				});
			if (!started) {
				*answered = true;
				m_current->entry.steps.back().result = QStringLiteral("failed");
				m_current->entry.steps.back().detail = why;
				finish(QStringLiteral("failed"), why);
				return;
			}
			QTimer::singleShot(kTwitchTimeoutMs, this, [self, token, answered]() {
				if (!self || *answered || !self->m_current || self->m_current->token != token)
					return;
				*answered = true;
				self->m_current->entry.steps.back().result = QStringLiteral("uncertain");
				self->finish(QStringLiteral("uncertain"), QStringLiteral("No answer from Twitch in %1 s; check the "
											 "reward queue. Not sent again.")
										  .arg(kTwitchTimeoutMs / 1000));
			});
			return;
		}
	}
	run.entry.steps.append(s);
	if (s.result == QLatin1String("failed"))
		finish(QStringLiteral("failed"), s.detail);
}

void AutomationEngine::finish(const QString &outcome, const QString &note)
{
	if (!m_current)
		return;
	std::unique_ptr<Run> run = std::move(m_current);
	run->entry.outcome = outcome;
	run->entry.note = note;
	// A live run that stopped before its redemption status says so: the
	// redemption stays in Twitch's queue for the owner (never completed on a
	// failure or an unknown outcome).
	const bool redemptionLeft = std::any_of(run->rule.actions.begin() + run->next, run->rule.actions.end(),
						[](const Action &x) { return x.type == kActRedemption; });
	if (redemptionLeft && !run->dry && !run->test && outcome != QLatin1String("done"))
		run->entry.note += (run->entry.note.isEmpty() ? QString() : QStringLiteral(" ")) +
				   QStringLiteral("The redemption was left unfulfilled for you to resolve.");
	// A step still in progress ends with the run. A request already sent to
	// Twitch may still have happened: it is marked uncertain, never retried.
	for (int i = 0; i < run->entry.steps.size(); ++i) {
		AuditStep &st = run->entry.steps[i];
		if (st.result != QLatin1String("working"))
			continue;
		if (i < run->rule.actions.size() && actionWritesTwitch(run->rule.actions.at(i).type)) {
			st.result = QStringLiteral("uncertain");
			run->entry.note += QStringLiteral(" A request to Twitch was already on its way; check whether it "
							  "happened.");
		} else {
			st.result = outcome == QLatin1String("cancelled") ? QStringLiteral("cancelled") : QStringLiteral("failed");
		}
	}
	if (!run->preface.isEmpty())
		run->entry.note = run->preface + QLatin1Char(' ') + run->entry.note;
	run->entry.note = run->entry.note.trimmed();
	// Actions that were not reached are listed, so the log shows the whole rule.
	for (int i = run->next; i < run->rule.actions.size(); ++i)
		run->entry.steps.append({describeAction(run->rule.actions.at(i)), QStringLiteral("skipped"), QString()});
	if (!run->dry && !run->test && outcome != QLatin1String("done"))
		log::info("[automation] rule %s: %s", qUtf8Printable(run->rule.name), qUtf8Printable(outcome));
	record(run->entry);
	emit queueChanged();
	QTimer::singleShot(0, this, &AutomationEngine::pump);
}

void AutomationEngine::cancelAll()
{
	const bool any = m_current || !m_queue.empty();
	// Nothing of these ran: their cooldowns are not spent (AUT-6). Newest
	// first, so each refund finds the clock its own run set.
	for (auto it = m_queue.rbegin(); it != m_queue.rend(); ++it)
		refundCooldown(**it);
	while (!m_queue.empty()) {
		AuditEntry e = m_queue.front()->entry;
		m_queue.pop_front();
		e.outcome = QStringLiteral("cancelled");
		e.note = QStringLiteral("Cancelled before it started.");
		record(e);
	}
	if (m_current)
		finish(QStringLiteral("cancelled"), QStringLiteral("Cancelled; actions already done stay done (a shown "
								   "source is still put back on time)."));
	if (any)
		emit queueChanged();
}

QString AutomationEngine::currentRuleName() const
{
	return m_current ? m_current->rule.name : QString();
}

// --- audit ---------------------------------------------------------------------------------------

void AutomationEngine::record(AuditEntry entry)
{
	// Repeated "not run" of the same rule for the same reason (a busy command
	// cooling down) is counted on one line instead of flooding the log.
	if (entry.outcome == QLatin1String("not run") && !m_audit.empty()) {
		AuditEntry &last = m_audit.front();
		const QString base = entry.note.section(QLatin1Char(':'), 0, 0);
		if (last.ruleId == entry.ruleId && last.outcome == entry.outcome &&
		    last.note.section(QLatin1Char(':'), 0, 0) == base && last.test == entry.test &&
		    last.at.msecsTo(entry.at) < 30000) {
			static const QRegularExpression times(QStringLiteral(" \\(×(\\d+)\\)$"));
			const auto m = times.match(last.note);
			const int n = m.hasMatch() ? m.captured(1).toInt() + 1 : 2;
			last.note = entry.note + QStringLiteral(" (×%1)").arg(n);
			last.trigger = entry.trigger;
			last.at = entry.at;
			m_auditDirtyId = last.id;
			if (!m_auditDirtyTimer.isActive())
				m_auditDirtyTimer.start();
			emit auditChanged();
			return;
		}
	}
	writeDirtyAudit();
	entry.id = m_nextAudit++;
	appendAuditFile(entry);
	m_audit.push_front(entry);
	while (int(m_audit.size()) > kAuditCapacity)
		m_audit.pop_back();
	emit auditChanged();
}

QVector<AuditEntry> AutomationEngine::audit() const
{
	return QVector<AuditEntry>(m_audit.begin(), m_audit.end());
}

QString AutomationEngine::auditFile() const
{
	return QFileInfo(jsonstore::pathFor(QString::fromLatin1(kStoreName))).dir().filePath(
		QStringLiteral("automation-log.jsonl"));
}

void AutomationEngine::appendAuditFile(const AuditEntry &entry)
{
	// A loss is reported before the next entry, so the file reads in order.
	// While the timer runs the writer is known to be behind, and a report
	// would only be dropped as well: the timer tries again once a second.
	if (!m_auditLossTimer.isActive())
		reportAuditLoss();
	// Written on a background thread: a slow disk never holds up a rule.
	if (!m_auditWriter.append(auditFile(), QJsonDocument(entryJson(entry)).toJson(QJsonDocument::Compact),
				  kMaxAuditFileBytes) &&
	    !m_auditLossTimer.isActive())
		m_auditLossTimer.start();
}

void AutomationEngine::reportAuditLoss()
{
	const quint64 lost = m_auditWriter.dropped() - m_auditNoticeDrops - m_auditLossReported;
	if (lost == 0)
		return;
	AuditEntry n;
	n.id = m_nextAudit++;
	n.at = QDateTime::currentDateTimeUtc();
	n.ruleName = QStringLiteral("Automation log");
	n.outcome = QStringLiteral("dropped");
	n.note = lost == 1 ? QStringLiteral("1 earlier log entry was not written: the disk fell behind.")
			   : QStringLiteral("%1 earlier log entries were not written: the disk fell behind.").arg(lost);
	// Only in the file: the entries themselves are still listed until a restart.
	if (m_auditWriter.append(auditFile(), QJsonDocument(entryJson(n)).toJson(QJsonDocument::Compact),
				 kMaxAuditFileBytes)) {
		m_auditLossReported += lost;
		m_auditLossTimer.stop();
	} else {
		++m_auditNoticeDrops;
		m_auditLossTimer.start();
	}
}

void AutomationEngine::writeDirtyAudit()
{
	m_auditDirtyTimer.stop();
	if (!m_auditDirtyId)
		return;
	const quint64 id = m_auditDirtyId;
	m_auditDirtyId = 0;
	for (const AuditEntry &e : m_audit)
		if (e.id == id) {
			appendAuditFile(e); // the same id again: the reader keeps the later line
			return;
		}
}

void AutomationEngine::qaReloadAudit()
{
	writeDirtyAudit();
	m_auditWriter.flush();
	m_audit.clear();
	loadAuditTail();
	emit auditChanged();
}

void AutomationEngine::loadAuditTail()
{
	QFile f(auditFile());
	if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
		return;
	const QList<QByteArray> lines = f.readAll().split('\n');
	for (const QByteArray &line : lines) {
		if (line.trimmed().isEmpty())
			continue;
		const QJsonDocument doc = QJsonDocument::fromJson(line);
		if (!doc.isObject())
			continue;
		AuditEntry e = entryFromJson(doc.object());
		m_nextAudit = std::max(m_nextAudit, e.id + 1);
		// A later line with an id already read updates that entry (a repeat
		// count that grew after it was first written).
		auto same = std::find_if(m_audit.begin(), m_audit.end(), [&e](const AuditEntry &a) { return a.id == e.id; });
		if (same != m_audit.end()) {
			*same = e;
			continue;
		}
		m_audit.push_front(e);
		while (int(m_audit.size()) > kAuditCapacity)
			m_audit.pop_back();
	}
}

void AutomationEngine::clearAudit()
{
	m_audit.clear();
	m_auditDirtyId = 0;
	m_auditDirtyTimer.stop();
	// Lines lost before the clear no longer matter.
	m_auditLossReported = m_auditWriter.dropped() - m_auditNoticeDrops;
	m_auditLossTimer.stop();
	m_auditWriter.remove({auditFile(), auditFile() + QStringLiteral(".old")});
	emit auditChanged();
}

// --- QA ------------------------------------------------------------------------------------------

void AutomationEngine::qaUseOutlet(std::unique_ptr<TwitchOutlet> outlet)
{
	cancelAll();
	m_outlet = outlet ? std::move(outlet) : std::make_unique<BrokerOutlet>(m_broker);
}

bool AutomationEngine::usingFixture() const
{
	return m_outlet && m_outlet->fixture();
}

} // namespace spindle::automation

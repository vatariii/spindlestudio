// SPDX-License-Identifier: GPL-2.0-or-later
//
// Stage 3 QA for automation, chat commands and channel points, in the isolated
// QA config. Before anything else the Twitch side is replaced by recorded QA
// fixtures (a bot-chat outlet and a channel-points backend that answer like
// Twitch would, including refusals, silence and uncertain answers), so no
// request can reach Twitch. Local actions run for real on QA scenes: scene
// switches and source visibility.
//
// What it shows: starters arrive disabled; dry run only traces; rules are
// validated (reserved Spindle commands, safe templates, allowlisted actions);
// roles, thresholds, cooldowns, replay de-dup and the bounded queue; armed
// TEST runs act locally and never write to Twitch; fixture-live runs send once,
// never retry on failure or silence, and leave a redemption unfulfilled when
// an earlier action failed; foreign rewards are read-only; restart never
// keeps automation armed; damaged and newer rule files are handled safely.
#include "qa/QaRunner.hpp"

#include "app/Studio.hpp"
#include "automation/Automation.hpp"
#include "automation/AutomationEngine.hpp"
#include "automation/Rewards.hpp"
#include "core/JsonStore.hpp"
#include "engine/BroadcastEngine.hpp"
#include "events/EventBus.hpp"
#include "twitch/TwitchBroker.hpp"
#include "ui/MainWindow.hpp"
#include "ui/automation/AutomationPage.hpp"
#include "ui/automation/RuleDialog.hpp"

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QPushButton>
#include <QSet>
#include <QTreeWidget>

#include <functional>
#include <memory>

namespace spindle::qa {

using namespace engine;
using namespace automation;

namespace {

struct Steps : std::enable_shared_from_this<Steps> {
	QVector<std::function<void(std::function<void()>)>> list;
	std::function<void()> done;
	int index = 0;
	void then(std::function<void(std::function<void()>)> s) { list.append(std::move(s)); }
	void run()
	{
		if (index >= list.size()) {
			if (done)
				done();
			return;
		}
		auto s = list.at(index++);
		auto self = shared_from_this();
		s([self]() { QTimer::singleShot(0, [self]() { self->run(); }); });
	}
};

twitch::HelixResult answer(const QString &how, const QJsonArray &data = {})
{
	twitch::HelixResult r;
	r.ok = how == QLatin1String("ok");
	r.uncertain = how == QLatin1String("uncertain");
	r.httpStatus = r.ok ? 200 : r.uncertain ? 0 : 403;
	if (how == QLatin1String("refuse"))
		r.error = QStringLiteral("Refused by the QA fixture, as Twitch would refuse it.");
	r.data = data;
	return r;
}

// Bot chat that records instead of sending. "silent" never answers.
class FixtureOutlet final : public TwitchOutlet {
public:
	QString how = QStringLiteral("ok"); // ok, refuse, uncertain, silent
	QStringList sent;
	bool fixture() const override { return true; }
	QString chatBlocker() const override { return QString(); }
	void sendBotChat(const QString &text, Done done) override
	{
		sent << text;
		const QString h = how;
		if (h == QLatin1String("silent"))
			return;
		QTimer::singleShot(40, qApp, [done, h]() { done(answer(h)); });
	}
	QString botUserId() const override { return QStringLiteral("fixture-bot"); }
	QString broadcasterId() const override { return QStringLiteral("fixture-broadcaster"); }
};

// Channel points as Twitch answers them: everyone may list, only the app that
// created a reward may change it or complete its redemptions.
class FixtureRewards final : public RewardsBackend {
public:
	QVector<QJsonObject> all;
	QSet<QString> mine;
	QString redemptionHow = QStringLiteral("ok");
	QStringList calls;
	int created = 0;

	bool fixture() const override { return true; }
	QString readBlocker() const override { return QString(); }
	QString writeBlocker() const override { return QString(); }
	void listRewards(bool onlyManageable, Done done) override
	{
		calls << (onlyManageable ? QStringLiteral("list:mine") : QStringLiteral("list:all"));
		QJsonArray out;
		for (const QJsonObject &r : all)
			if (!onlyManageable || mine.contains(r.value(QStringLiteral("id")).toString()))
				out.append(r);
		QTimer::singleShot(30, qApp, [done, out]() { done(answer(QStringLiteral("ok"), out)); });
	}
	void createReward(const QJsonObject &reward, Done done) override
	{
		calls << QStringLiteral("create");
		QJsonObject r = reward;
		const QString id = QStringLiteral("fixture-created-%1").arg(++created);
		r.insert(QStringLiteral("id"), id);
		r.insert(QStringLiteral("is_paused"), false);
		r.insert(QStringLiteral("is_in_stock"), true);
		all.append(r);
		mine.insert(id);
		QTimer::singleShot(30, qApp, [done, r]() { done(answer(QStringLiteral("ok"), QJsonArray{r})); });
	}
	void updateReward(const QString &rewardId, const QJsonObject &changes, Done done) override
	{
		calls << QStringLiteral("update:") + rewardId;
		if (!mine.contains(rewardId)) {
			QTimer::singleShot(30, qApp, [done]() { done(answer(QStringLiteral("refuse"))); });
			return;
		}
		QJsonObject updated;
		for (QJsonObject &r : all) {
			if (r.value(QStringLiteral("id")).toString() != rewardId)
				continue;
			for (auto it = changes.begin(); it != changes.end(); ++it) {
				if (it.key() == QLatin1String("is_global_cooldown_enabled") ||
				    it.key() == QLatin1String("global_cooldown_seconds")) {
					QJsonObject cd = r.value(QStringLiteral("global_cooldown_setting")).toObject();
					cd.insert(it.key() == QLatin1String("is_global_cooldown_enabled") ? QStringLiteral("is_enabled")
													   : it.key(),
						  it.value());
					r.insert(QStringLiteral("global_cooldown_setting"), cd);
				} else {
					r.insert(it.key(), it.value());
				}
			}
			updated = r;
		}
		QTimer::singleShot(30, qApp, [done, updated]() { done(answer(QStringLiteral("ok"), QJsonArray{updated})); });
	}
	void updateRedemption(const QString &rewardId, const QString &redemptionId, const QString &status,
			      Done done) override
	{
		calls << QStringLiteral("redemption:%1:%2").arg(redemptionId, status);
		const QString h = mine.contains(rewardId) ? redemptionHow : QStringLiteral("refuse");
		if (h == QLatin1String("silent"))
			return;
		QTimer::singleShot(30, qApp, [done, h]() { done(answer(h)); });
	}
	int callsMatching(const QString &prefix) const
	{
		int n = 0;
		for (const QString &c : calls)
			n += c.startsWith(prefix) ? 1 : 0;
		return n;
	}
};

QJsonObject fixtureReward(const QString &id, const QString &title, int cost, bool paused = false)
{
	return QJsonObject{{QStringLiteral("id"), id},
			   {QStringLiteral("title"), title},
			   {QStringLiteral("prompt"), QString()},
			   {QStringLiteral("cost"), cost},
			   {QStringLiteral("is_enabled"), true},
			   {QStringLiteral("is_paused"), paused},
			   {QStringLiteral("is_in_stock"), true},
			   {QStringLiteral("global_cooldown_setting"),
			    QJsonObject{{QStringLiteral("is_enabled"), false}, {QStringLiteral("global_cooldown_seconds"), 0}}}};
}

twitch::ActivityEvent activity(const QString &type, const QString &id, const QString &user, int amount = 0)
{
	twitch::ActivityEvent t;
	t.type = type;
	t.id = id;
	t.timestamp = QDateTime::currentDateTimeUtc();
	t.userLogin = user.toLower();
	t.userName = user;
	t.userId = QStringLiteral("uid-") + user.toLower();
	t.amount = amount;
	return t;
}

twitch::ActivityEvent chatMessage(const QString &id, const QString &user, const QString &text, const QString &role)
{
	twitch::ActivityEvent t = activity(QStringLiteral("channel.chat.message"), id, user);
	t.text = text;
	t.messageId = id;
	if (!role.isEmpty())
		t.badges.append({role, QStringLiteral("1"), QString()});
	return t;
}

twitch::ActivityEvent redemption(const QString &messageId, const QString &redemptionId, const QString &rewardId,
				 const QString &title, int cost, const QString &user, const QString &input)
{
	twitch::ActivityEvent t =
		activity(QStringLiteral("channel.channel_points_custom_reward_redemption.add"), messageId, user, cost);
	t.groupId = redemptionId;
	t.rewardId = rewardId;
	t.detail = title;
	t.text = input;
	t.status = QStringLiteral("unfulfilled");
	return t;
}

events::BusEvent liveEvent(const twitch::ActivityEvent &t)
{
	events::BusEvent e;
	e.origin = events::Origin::Live;
	e.at = QDateTime::currentDateTimeUtc();
	e.twitch = t;
	e.kind = events::kindOf(t);
	return e;
}

QJsonObject entryJson(const AuditEntry &e)
{
	QJsonArray steps;
	for (const AuditStep &s : e.steps)
		steps.append(QJsonObject{{QStringLiteral("action"), s.action},
					 {QStringLiteral("result"), s.result},
					 {QStringLiteral("detail"), s.detail}});
	return QJsonObject{{QStringLiteral("rule"), e.ruleName},
			   {QStringLiteral("trigger"), e.trigger},
			   {QStringLiteral("mode"), e.mode},
			   {QStringLiteral("test"), e.test},
			   {QStringLiteral("fixture"), e.fixture},
			   {QStringLiteral("outcome"), e.outcome},
			   {QStringLiteral("note"), e.note},
			   {QStringLiteral("steps"), steps}};
}

} // namespace

void QaRunner::stepAutomation()
{
	m_watchdog.start(240000);
	AutomationEngine *ae = AutomationEngine::instance();
	RewardsService *rs = RewardsService::instance();
	events::EventBus *bus = events::EventBus::instance();
	BroadcastEngine *eng = m_studio->engine();
	auto *page = qobject_cast<ui::AutomationPage *>(m_window->page(QStringLiteral("automation")));
	if (!ae || !rs || !bus || !eng || !page)
		return fail(QStringLiteral("automation engine, rewards, event bus, broadcast engine or page missing"));

	auto d = std::make_shared<QJsonObject>();
	auto problems = std::make_shared<QStringList>();
	auto expect = [problems](bool ok, const QString &what) {
		if (!ok)
			problems->append(what);
		return ok;
	};
	(*d)[QStringLiteral("modeAtStart")] = modeKey(ae->mode());
	expect(ae->mode() != Mode::Armed, QStringLiteral("automation was armed at start-up"));

	// --- fixtures first: from here on nothing can reach Twitch -------------------------------
	auto outletOwned = std::make_unique<FixtureOutlet>();
	FixtureOutlet *outlet = outletOwned.get();
	ae->qaUseOutlet(std::move(outletOwned));
	auto rewardsOwned = std::make_unique<FixtureRewards>();
	FixtureRewards *fx = rewardsOwned.get();
	fx->all = {fixtureReward(QStringLiteral("fx-hydrate"), QStringLiteral("Hydrate"), 100),
		   fixtureReward(QStringLiteral("fx-spotlight"), QStringLiteral("Studio Spotlight"), 500),
		   fixtureReward(QStringLiteral("fx-song"), QStringLiteral("Song request"), 300, true)};
	fx->mine = {QStringLiteral("fx-spotlight")};
	rs->setBackend(std::move(rewardsOwned));
	rs->clearInbox();
	if (!ae->usingFixture() || !rs->usingFixture())
		return fail(QStringLiteral("QA fixtures not in place; stopped before any Twitch action could happen"));
	(*d)[QStringLiteral("fixtures")] = QStringLiteral("bot chat and channel points answered by QA fixtures; "
							 "nothing sent to Twitch");

	// A clean slate in the QA config.
	for (const Rule &r : ae->rules())
		ae->removeRule(r.id);
	ae->clearAudit();
	ae->setMode(Mode::DryRun);

	// QA scenes: A with a hidden badge, B to switch to.
	QString err;
	const QString sceneA = eng->createScene(QStringLiteral("QA automation"), &err);
	const QString sceneB = eng->createScene(QStringLiteral("QA automation B"), &err);
	if (sceneA.isEmpty() || sceneB.isEmpty())
		return fail(QStringLiteral("QA scenes not created: %1").arg(err), *d);
	const VideoConfig &v = m_studio->settings().profile().video;
	auto color = [&](const QString &scene, const QString &name, quint32 argb, int w, int h) {
		return eng->addSource(scene, QStringLiteral("color_source"), name,
				      QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("color"), double(argb)},
										  {QStringLiteral("width"), w},
										  {QStringLiteral("height"), h}})
							       .toJson(QJsonDocument::Compact)),
				      &err);
	};
	color(sceneA, QStringLiteral("QA backdrop A"), 0xFF2A2236u, int(v.baseWidth), int(v.baseHeight));
	color(sceneB, QStringLiteral("QA backdrop B"), 0xFF22362Au, int(v.baseWidth), int(v.baseHeight));
	const qint64 badge = color(sceneA, QStringLiteral("QA badge"), 0xFFC9B5EEu, int(v.baseWidth) / 4,
				   int(v.baseHeight) / 4);
	eng->setItemVisible(sceneA, badge, false);
	eng->setCurrentScene(sceneA);
	auto badgeVisible = [eng, sceneA, badge]() {
		for (const SceneItemInfo &it : eng->sceneItems(sceneA))
			if (it.id == badge)
				return it.visible;
		return false;
	};

	auto ids = std::make_shared<QHash<QString, QString>>(); // rule name -> id
	auto latest = [ae](const QString &ruleId) -> std::optional<AuditEntry> {
		for (const AuditEntry &e : ae->audit())
			if (e.ruleId == ruleId)
				return e;
		return std::nullopt;
	};
	auto entries = [ae](const QString &ruleId, const QString &outcome) {
		int n = 0;
		for (const AuditEntry &e : ae->audit())
			n += e.ruleId == ruleId && (outcome.isEmpty() || e.outcome == outcome) ? 1 : 0;
		return n;
	};
	auto saveNamed = [ae, ids, expect](Rule r) {
		QString why;
		const bool ok = ae->saveRule(r, &why);
		expect(ok, QStringLiteral("rule \"%1\" not saved: %2").arg(r.name, why));
		for (const Rule &x : ae->rules())
			if (x.name == r.name)
				(*ids)[r.name] = x.id;
		return ok;
	};

	auto steps = std::make_shared<Steps>();
	steps->then([=](auto next) {
		m_window->showMaximized();
		m_window->showPage(QStringLiteral("automation"));
		page->showTab(QStringLiteral("rules"));
		after(500, next);
	});

	// --- starters arrive disabled; enabling an unfinished one is refused ----------------------
	steps->then([=](auto next) {
		QJsonArray st;
		QString sourceStarter;
		for (const Starter &s : starters()) {
			const QString id = ae->addStarter(s.key);
			const auto r = ae->rule(id);
			st.append(QJsonObject{{QStringLiteral("key"), s.key},
					      {QStringLiteral("added"), !id.isEmpty()},
					      {QStringLiteral("enabled"), r && r->enabled}});
			expect(!id.isEmpty() && r && !r->enabled, QStringLiteral("starter %1 not added turned off").arg(s.key));
			if (r && r->trigger.kind == QLatin1String("redemption"))
				sourceStarter = id;
		}
		(*d)[QStringLiteral("starters")] = st;
		const int before = int(ae->rules().size());
		ae->addStarter(QStringLiteral("cmd-lurk"));
		expect(int(ae->rules().size()) == before, QStringLiteral("a second !lurk starter was added"));
		QString why;
		const bool enabledUnfinished = !sourceStarter.isEmpty() && ae->setRuleEnabled(sourceStarter, true, &why);
		(*d)[QStringLiteral("unfinishedStarterRefused")] = why;
		expect(!enabledUnfinished, QStringLiteral("a starter without its source was turned on"));
		rs->refresh();
		waitFor([rs]() { return rs->known(); }, 4000, [=](bool) { next(); });
	});

	// --- channel points: foreign rewards read-only, managed ones with before/after -----------
	steps->then([=](auto next) {
		QJsonArray list;
		for (const Reward &r : rs->rewards())
			list.append(QJsonObject{{QStringLiteral("id"), r.id},
						{QStringLiteral("title"), r.title},
						{QStringLiteral("manageable"), r.manageable},
						{QStringLiteral("paused"), r.paused}});
		(*d)[QStringLiteral("rewardsListed")] = list;
		expect(rs->rewards().size() == 3 && rs->manageableIds() == QStringList{QStringLiteral("fx-spotlight")},
		       QStringLiteral("reward list or manageable set wrong"));
		const int callsBefore = int(fx->calls.size());
		QString whyEnable, whyPause, whyCost;
		const bool e1 = rs->setEnabled(QStringLiteral("fx-hydrate"), false, &whyEnable, {});
		const bool e2 = rs->setPaused(QStringLiteral("fx-song"), false, &whyPause, {});
		const bool e3 = rs->setCostAndCooldown(QStringLiteral("fx-hydrate"), 1, 0, &whyCost, {});
		(*d)[QStringLiteral("foreignEditRefused")] = whyEnable;
		expect(!e1 && !e2 && !e3 && whyEnable.contains(QStringLiteral("not created by Spindle Studio")),
		       QStringLiteral("a reward made by another app was changed"));
		expect(int(fx->calls.size()) == callsBefore, QStringLiteral("a request was made for a foreign reward"));

		auto results = std::make_shared<QJsonObject>();
		const Reward before = *rs->reward(QStringLiteral("fx-spotlight"));
		QString why;
		const bool started = rs->setPaused(QStringLiteral("fx-spotlight"), true, &why,
						   [results](bool ok, bool, const QString &) { (*results)[QStringLiteral("pause")] = ok; });
		expect(started, QStringLiteral("pausing the managed reward was refused: %1").arg(why));
		waitFor([results]() { return results->contains(QStringLiteral("pause")); }, 3000, [=](bool) {
			QString why2;
			rs->setCostAndCooldown(QStringLiteral("fx-spotlight"), 750, 60, &why2,
					       [results](bool ok, bool, const QString &) { (*results)[QStringLiteral("cost")] = ok; });
			waitFor([results]() { return results->contains(QStringLiteral("cost")); }, 3000, [=](bool) {
				QString why3;
				rs->createReward(QStringLiteral("QA reward"), 100, QString(), &why3,
						 [results](bool ok, bool, const QString &) { (*results)[QStringLiteral("create")] = ok; });
				waitFor([results]() { return results->contains(QStringLiteral("create")); }, 3000, [=](bool) {
					const Reward after = *rs->reward(QStringLiteral("fx-spotlight"));
					(*d)[QStringLiteral("managedReward")] = QJsonObject{
						{QStringLiteral("before"),
						 QJsonObject{{QStringLiteral("paused"), before.paused},
							     {QStringLiteral("cost"), before.cost},
							     {QStringLiteral("cooldownSec"), before.cooldownOn ? before.cooldownSec : 0}}},
						{QStringLiteral("after"),
						 QJsonObject{{QStringLiteral("paused"), after.paused},
							     {QStringLiteral("cost"), after.cost},
							     {QStringLiteral("cooldownSec"), after.cooldownOn ? after.cooldownSec : 0}}},
						{QStringLiteral("results"), *results}};
					expect(after.paused && after.cost == 750 && after.cooldownOn && after.cooldownSec == 60,
					       QStringLiteral("managed reward not changed as asked"));
					std::optional<Reward> made;
					for (const Reward &r : rs->rewards())
						if (r.title == QLatin1String("QA reward"))
							made = r;
					expect(made && made->manageable && !made->enabled,
					       QStringLiteral("created reward not manageable and turned off"));
					(*d)[QStringLiteral("fixtureCalls")] = QJsonArray::fromStringList(fx->calls);
					next();
				});
			});
		});
	});

	// --- validation: reserved commands, templates, allowlist ----------------------------------
	steps->then([=](auto next) {
		QJsonObject val;
		int reservedRefused = 0;
		for (const QString &c : reservedCommands()) {
			Rule r;
			r.name = QLatin1Char('!') + c;
			r.trigger.kind = QStringLiteral("command");
			r.trigger.command = c;
			Action a;
			a.type = kActReply;
			a.text = QStringLiteral("Hello {user}");
			r.actions << a;
			QString why;
			reservedRefused += ae->saveRule(r, &why) ? 0 : 1;
		}
		val[QStringLiteral("reservedRefused")] = reservedRefused;
		expect(reservedRefused == int(reservedCommands().size()), QStringLiteral("a Spindle command was accepted"));
		{
			Rule r;
			r.name = QStringLiteral("Second lurk");
			r.trigger.kind = QStringLiteral("command");
			r.trigger.command = QStringLiteral("lurk");
			Action a;
			a.type = kActReply;
			a.text = QStringLiteral("Hi {user}");
			r.actions << a;
			QString why;
			const bool ok = ae->saveRule(r, &why);
			val[QStringLiteral("duplicateCommand")] = why;
			expect(!ok, QStringLiteral("a second rule for !lurk was saved"));
		}
		const QList<QPair<QString, bool>> templates{
			{QStringLiteral("Thanks {user} for {amount} bits!"), true},
			{QStringLiteral("!ban {user}"), false},
			{QStringLiteral("/me waves"), false},
			{QStringLiteral(".timeout {user} 600"), false},
			{QStringLiteral("{user} says hi"), false},
			{QStringLiteral("Hi {message}"), false},
			{QStringLiteral("Hi\x01there"), false},
			{QString(301, QLatin1Char('a')), false},
		};
		QJsonArray tj;
		for (const auto &[t, good] : templates) {
			const QStringList p = checkTemplate(t);
			tj.append(QJsonObject{{QStringLiteral("template"), t.left(40)},
					      {QStringLiteral("accepted"), p.isEmpty()}});
			expect(p.isEmpty() == good, QStringLiteral("template check wrong for \"%1\"").arg(t.left(30)));
		}
		val[QStringLiteral("templates")] = tj;
		TemplateValues hostile;
		hostile.user = QStringLiteral("!ban\nall {amount}");
		hostile.reward = QStringLiteral("<b>x</b>");
		const QString out = renderTemplate(QStringLiteral("{user} {reward}"), hostile);
		val[QStringLiteral("hostileRender")] = out;
		expect(!out.startsWith(QLatin1Char('!')) && !out.contains(QLatin1Char('\n')) &&
			       !out.contains(QStringLiteral("{amount}")),
		       QStringLiteral("a value could start a command, break a line or add a placeholder: %1").arg(out));
		const QJsonObject evil{
			{QStringLiteral("name"), QStringLiteral("Imported")},
			{QStringLiteral("enabled"), true},
			{QStringLiteral("trigger"), QJsonObject{{QStringLiteral("kind"), QStringLiteral("exec")}}},
			{QStringLiteral("actions"),
			 QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("shell")},
						{QStringLiteral("text"), QStringLiteral("calc.exe")}},
				    QJsonObject{{QStringLiteral("type"), QStringLiteral("webhook")},
						{QStringLiteral("text"), QStringLiteral("http://127.0.0.1/")}},
				    QJsonObject{{QStringLiteral("type"), QStringLiteral("script")}},
				    QJsonObject{{QStringLiteral("type"), QStringLiteral("wait")},
						{QStringLiteral("durationMs"), 99999999}},
				    QJsonObject{{QStringLiteral("type"), QStringLiteral("reply")},
						{QStringLiteral("text"), QStringLiteral("ok {user}")}}}}};
		const Rule imported = ruleFromJson(evil);
		QStringList kept;
		for (const Action &a : imported.actions)
			kept << a.type;
		val[QStringLiteral("importedActionsKept")] = QJsonArray::fromStringList(kept);
		val[QStringLiteral("importedTrigger")] = imported.trigger.kind;
		expect(kept == QStringList{kActWait, kActReply} && imported.actions.first().durationMs == kMaxWaitMs &&
			       imported.trigger.kind == QLatin1String("manual"),
		       QStringLiteral("an imported rule kept a non-allowlisted action or an unbounded value"));
		{
			Rule r;
			r.name = QStringLiteral("Bad order");
			r.trigger.kind = QStringLiteral("redemption");
			r.trigger.rewardId = QStringLiteral("fx-spotlight");
			Action status;
			status.type = kActRedemption;
			Action reply;
			reply.type = kActReply;
			reply.text = QStringLiteral("Thanks {user}");
			r.actions << status << reply;
			expect(!checkRuleShape(r).isEmpty(), QStringLiteral("a redemption status before other actions was accepted"));
			r.trigger.kind = QStringLiteral("raid");
			r.actions = {status};
			expect(!checkRuleShape(r).isEmpty(), QStringLiteral("a redemption status without a redemption was accepted"));
		}
		(*d)[QStringLiteral("validation")] = val;
		next();
	});

	// --- the rules this QA uses ---------------------------------------------------------------
	steps->then([=](auto next) {
		auto reply = [](const QString &text) {
			Action a;
			a.type = kActReply;
			a.text = text;
			return a;
		};
		auto showBadge = [sceneA, badge](int ms) {
			Action a;
			a.type = kActSource;
			a.sceneUuid = sceneA;
			a.sceneName = QStringLiteral("QA automation");
			a.itemId = badge;
			a.itemName = QStringLiteral("QA badge");
			a.visible = true;
			a.durationMs = ms;
			return a;
		};
		auto fulfil = []() {
			Action a;
			a.type = kActRedemption;
			a.status = QStringLiteral("fulfill");
			return a;
		};
		auto rule = [](const QString &name, const QString &kind) {
			Rule r;
			r.name = name;
			r.enabled = true;
			r.trigger.kind = kind;
			return r;
		};
		Rule raid = rule(QStringLiteral("QA thank raiders"), QStringLiteral("raid"));
		raid.when.minAmount = 2;
		raid.actions << reply(QStringLiteral("Thanks for the raid, {user}!"));
		saveNamed(raid);
		Rule cheer = rule(QStringLiteral("QA cheer badge"), QStringLiteral("bits"));
		cheer.when.minAmount = 100;
		cheer.actions << showBadge(1500);
		saveNamed(cheer);
		Rule spot = rule(QStringLiteral("QA spotlight"), QStringLiteral("redemption"));
		spot.trigger.rewardId = QStringLiteral("fx-spotlight");
		spot.trigger.rewardTitle = QStringLiteral("Studio Spotlight");
		spot.actions << showBadge(1000) << fulfil();
		saveNamed(spot);
		Rule spotReply = rule(QStringLiteral("QA spotlight reply"), QStringLiteral("redemption"));
		spotReply.enabled = false;
		spotReply.trigger = spot.trigger;
		spotReply.actions << reply(QStringLiteral("Spotlight on {user}!")) << fulfil();
		saveNamed(spotReply);
		Rule hydrate = rule(QStringLiteral("QA hydrate reply"), QStringLiteral("redemption"));
		hydrate.trigger.rewardId = QStringLiteral("fx-hydrate");
		hydrate.trigger.rewardTitle = QStringLiteral("Hydrate");
		hydrate.actions << reply(QStringLiteral("Cheers {user}, stay hydrated!"));
		saveNamed(hydrate);
		Rule hydrateFulfil = rule(QStringLiteral("QA hydrate fulfil"), QStringLiteral("redemption"));
		hydrateFulfil.trigger = hydrate.trigger;
		hydrateFulfil.actions << fulfil();
		saveNamed(hydrateFulfil);
		Rule cmd = rule(QStringLiteral("!qa"), QStringLiteral("command"));
		cmd.trigger.command = QStringLiteral("qa");
		cmd.when.minRole = QStringLiteral("moderator");
		cmd.when.cooldownSec = 30;
		cmd.when.userCooldownSec = 60;
		cmd.actions << reply(QStringLiteral("Hello {user}!"));
		saveNamed(cmd);
		Rule scene = rule(QStringLiteral("QA scene hop"), QStringLiteral("manual"));
		Action toB;
		toB.type = kActScene;
		toB.sceneUuid = sceneB;
		toB.sceneName = QStringLiteral("QA automation B");
		Action wait;
		wait.type = kActWait;
		wait.durationMs = 500;
		Action toA = toB;
		toA.sceneUuid = sceneA;
		toA.sceneName = QStringLiteral("QA automation");
		scene.actions << toB << wait << toA;
		saveNamed(scene);
		Rule flood = rule(QStringLiteral("QA follow queue"), QStringLiteral("follow"));
		Action w2;
		w2.type = kActWait;
		w2.durationMs = 800;
		flood.actions << w2;
		saveNamed(flood);
		QJsonObject probs;
		for (const Rule &r : ae->rules())
			if (r.name.startsWith(QLatin1String("QA")) || r.name == QLatin1String("!qa"))
				probs[r.name] = QJsonArray::fromStringList(ae->problems(r));
		(*d)[QStringLiteral("ruleProblems")] = probs;
		const auto foreignFulfil = ae->rule(ids->value(QStringLiteral("QA hydrate fulfil")));
		expect(foreignFulfil &&
			       ae->problems(*foreignFulfil).join(QString()).contains(QStringLiteral("Twitch lets only")),
		       QStringLiteral("a redemption status for a foreign reward was not flagged"));
		next();
	});

	// --- dry run: traced, nothing happens -----------------------------------------------------
	steps->then([=](auto next) {
		auto raid = activity(QStringLiteral("channel.raid"), QStringLiteral("fake-qa-raid-1"), QStringLiteral("QA_Raider"), 7);
		raid.fake = true;
		const quint64 seq = bus->publishTwitch(raid);
		const quint64 again = bus->publishTwitch(raid);
		auto bits = activity(QStringLiteral("channel.cheer"), QStringLiteral("fake-qa-bits-1"), QStringLiteral("QA_Cheerer"), 50);
		bits.fake = true;
		bus->publishTwitch(bits);
		auto bits2 = activity(QStringLiteral("channel.cheer"), QStringLiteral("fake-qa-bits-2"), QStringLiteral("QA_Cheerer"), 150);
		bits2.fake = true;
		bus->publishTwitch(bits2);
		auto viewer = chatMessage(QStringLiteral("fake-qa-chat-1"), QStringLiteral("QA_Viewer"), QStringLiteral("!qa hi"), QString());
		viewer.fake = true;
		bus->publishTwitch(viewer);
		auto mod = chatMessage(QStringLiteral("fake-qa-chat-2"), QStringLiteral("QA_Mod"), QStringLiteral("!QA"), QStringLiteral("moderator"));
		mod.fake = true;
		bus->publishTwitch(mod);
		auto mod2 = chatMessage(QStringLiteral("fake-qa-chat-3"), QStringLiteral("QA_Mod_Two"), QStringLiteral("!qa"), QStringLiteral("moderator"));
		mod2.fake = true;
		bus->publishTwitch(mod2);
		after(700, [=]() {
			QJsonObject dry;
			dry[QStringLiteral("busRepeatDropped")] = seq != 0 && again == 0;
			expect(seq != 0 && again == 0, QStringLiteral("the bus passed a repeated event"));
			const auto raidEntry = latest(ids->value(QStringLiteral("QA thank raiders")));
			if (raidEntry)
				dry[QStringLiteral("raid")] = entryJson(*raidEntry);
			expect(raidEntry && raidEntry->outcome == QLatin1String("dry run") && raidEntry->test &&
				       !raidEntry->steps.isEmpty() &&
				       raidEntry->steps.first().detail.contains(QStringLiteral("Thanks for the raid, QA_Raider!")),
			       QStringLiteral("dry run of the raid rule not traced as expected"));
			const QString cheerId = ids->value(QStringLiteral("QA cheer badge"));
			dry[QStringLiteral("cheerBelow")] = entries(cheerId, QStringLiteral("not run"));
			dry[QStringLiteral("cheerDry")] = entries(cheerId, QStringLiteral("dry run"));
			expect(entries(cheerId, QStringLiteral("not run")) == 1 && entries(cheerId, QStringLiteral("dry run")) == 1,
			       QStringLiteral("bits threshold not applied"));
			const QString cmdId = ids->value(QStringLiteral("!qa"));
			QStringList cmdNotes;
			for (const AuditEntry &e : ae->audit())
				if (e.ruleId == cmdId)
					cmdNotes << e.outcome + QStringLiteral(": ") + e.note;
			dry[QStringLiteral("command")] = QJsonArray::fromStringList(cmdNotes);
			expect(cmdNotes.size() == 3 && cmdNotes.filter(QStringLiteral("Needs moderator")).size() == 1 &&
				       cmdNotes.filter(QStringLiteral("Cooling down")).size() == 1 &&
				       cmdNotes.filter(QStringLiteral("dry run")).size() == 1,
			       QStringLiteral("command role or cooldown not applied in dry run: %1").arg(cmdNotes.join(QStringLiteral(" | "))));
			dry[QStringLiteral("botSent")] = int(outlet->sent.size());
			dry[QStringLiteral("badgeShown")] = badgeVisible();
			expect(outlet->sent.isEmpty() && !badgeVisible(), QStringLiteral("dry run acted"));
			// Off: nothing is looked at.
			const int before = int(ae->audit().size());
			ae->setMode(Mode::Off);
			auto raid2 = activity(QStringLiteral("channel.raid"), QStringLiteral("fake-qa-raid-2"), QStringLiteral("QA_Raider"), 9);
			raid2.fake = true;
			bus->publishTwitch(raid2);
			after(300, [=]() {
				dry[QStringLiteral("offIgnored")] = int(ae->audit().size()) == before;
				expect(int(ae->audit().size()) == before, QStringLiteral("automation looked at an event while off"));
				(*d)[QStringLiteral("dryRun")] = dry;
				ae->setMode(Mode::DryRun);
				page->showTab(QStringLiteral("log"));
				after(300, [=]() {
					(*d)[QStringLiteral("shotLogDry")] = shot(m_window, QStringLiteral("automation-log-dryrun"));
					next();
				});
			});
		});
	});

	// --- armed, TEST events: local actions run, Twitch is never written ----------------------
	steps->then([=](auto next) {
		QString why;
		expect(ae->arm(&why), QStringLiteral("not armed: %1").arg(why));
		auto armed = std::make_shared<QJsonObject>();
		ae->runTest(ids->value(QStringLiteral("QA cheer badge")), &why);
		after(250, [=]() {
			(*armed)[QStringLiteral("badgeShownDuring")] = badgeVisible();
			expect(badgeVisible(), QStringLiteral("armed TEST did not show the source"));
			QString why2;
			ae->runTest(ids->value(QStringLiteral("QA scene hop")), &why2);
			after(250, [=]() {
				(*armed)[QStringLiteral("sceneDuringHop")] =
					eng->currentSceneUuid() == sceneB ? QStringLiteral("B") : QStringLiteral("other");
				expect(eng->currentSceneUuid() == sceneB, QStringLiteral("armed TEST did not switch the scene"));
				QString why3;
				ae->runTest(ids->value(QStringLiteral("QA thank raiders")), &why3);
				ae->runTest(ids->value(QStringLiteral("QA spotlight")), &why3);
				after(1800, [=]() {
					(*armed)[QStringLiteral("badgePutBack")] = !badgeVisible();
					(*armed)[QStringLiteral("sceneAfterHop")] =
						eng->currentSceneUuid() == sceneA ? QStringLiteral("A") : QStringLiteral("other");
					expect(!badgeVisible(), QStringLiteral("the source was not put back"));
					expect(eng->currentSceneUuid() == sceneA, QStringLiteral("the scene hop did not return"));
					const auto raidEntry = latest(ids->value(QStringLiteral("QA thank raiders")));
					const auto spotEntry = latest(ids->value(QStringLiteral("QA spotlight")));
					const auto hopEntry = latest(ids->value(QStringLiteral("QA scene hop")));
					if (raidEntry)
						(*armed)[QStringLiteral("raid")] = entryJson(*raidEntry);
					if (spotEntry)
						(*armed)[QStringLiteral("spotlight")] = entryJson(*spotEntry);
					if (hopEntry)
						(*armed)[QStringLiteral("hop")] = entryJson(*hopEntry);
					expect(raidEntry && raidEntry->outcome == QLatin1String("done") &&
						       raidEntry->steps.first().result == QLatin1String("test"),
					       QStringLiteral("armed TEST reply not held back"));
					expect(spotEntry && spotEntry->outcome == QLatin1String("done") &&
						       spotEntry->steps.size() == 2 && spotEntry->steps.at(1).result == QLatin1String("test"),
					       QStringLiteral("armed TEST redemption not held back"));
					expect(hopEntry && hopEntry->outcome == QLatin1String("done"),
					       QStringLiteral("scene hop did not finish"));
					(*armed)[QStringLiteral("botSent")] = int(outlet->sent.size());
					(*armed)[QStringLiteral("redemptionCalls")] = fx->callsMatching(QStringLiteral("redemption:"));
					expect(outlet->sent.isEmpty() && fx->callsMatching(QStringLiteral("redemption:")) == 0,
					       QStringLiteral("a TEST event wrote to the Twitch fixture"));
					(*d)[QStringLiteral("armedTest")] = *armed;
					next();
				});
			});
		});
	});

	// --- armed, live events through the fixtures: once, never retried -------------------------
	steps->then([=](auto next) {
		auto live = std::make_shared<QJsonObject>();
		const QString raidId = ids->value(QStringLiteral("QA thank raiders"));
		const QString cmdId = ids->value(QStringLiteral("!qa"));
		outlet->how = QStringLiteral("ok");
		const events::BusEvent raid = liveEvent(
			activity(QStringLiteral("channel.raid"), QStringLiteral("qa-live-raid-1"), QStringLiteral("QA_Raider"), 5));
		ae->qaProcessLive(raid);
		after(400, [=]() {
			const auto first = latest(raidId);
			if (first)
				(*live)[QStringLiteral("raid")] = entryJson(*first);
			expect(first && first->outcome == QLatin1String("done") && !first->test && first->fixture &&
				       outlet->sent == QStringList{QStringLiteral("Thanks for the raid, QA_Raider!")},
			       QStringLiteral("fixture-live reply not sent once"));
			// The same notification again (reconnect): nothing twice.
			ae->qaProcessLive(raid);
			// The bot's own message never triggers a command.
			events::BusEvent own = liveEvent(chatMessage(QStringLiteral("qa-live-chat-bot"), QStringLiteral("SpindleBot"),
								     QStringLiteral("!qa"), QStringLiteral("moderator")));
			own.twitch.userId = QStringLiteral("fixture-bot");
			const int cmdBefore = entries(cmdId, QString());
			ae->qaProcessLive(own);
			ae->qaProcessLive(liveEvent(chatMessage(QStringLiteral("qa-live-chat-1"), QStringLiteral("QA_Mod"),
								QStringLiteral("!qa"), QStringLiteral("moderator"))));
			ae->qaProcessLive(liveEvent(chatMessage(QStringLiteral("qa-live-chat-2"), QStringLiteral("QA_Mod_Two"),
								QStringLiteral("!qa"), QStringLiteral("moderator"))));
			after(500, [=]() {
				const auto replay = latest(raidId);
				(*live)[QStringLiteral("replay")] = replay ? replay->note : QString();
				expect(replay && replay->outcome == QLatin1String("not run") &&
					       replay->note.contains(QStringLiteral("Already ran")) && outlet->sent.size() == 2,
				       QStringLiteral("a replayed raid ran again"));
				QStringList cmdNotes;
				int n = 0;
				for (const AuditEntry &e : ae->audit())
					if (e.ruleId == cmdId && n++ < entries(cmdId, QString()) - cmdBefore)
						cmdNotes << e.outcome + QStringLiteral(": ") + e.note;
				(*live)[QStringLiteral("command")] = QJsonArray::fromStringList(cmdNotes);
				expect(entries(cmdId, QString()) - cmdBefore == 2 && cmdNotes.filter(QStringLiteral("Cooling")).size() == 1 &&
					       outlet->sent.contains(QStringLiteral("Hello QA_Mod!")),
				       QStringLiteral("live command: bot message, reply or cooldown wrong: %1")
					       .arg(cmdNotes.join(QStringLiteral(" | "))));
				// Twitch refuses: one attempt, no retry.
				outlet->how = QStringLiteral("refuse");
				ae->qaProcessLive(liveEvent(activity(QStringLiteral("channel.raid"), QStringLiteral("qa-live-raid-2"),
								     QStringLiteral("QA_Raider_Two"), 5)));
				after(1200, [=]() {
					const auto refused = latest(raidId);
					(*live)[QStringLiteral("refused")] = refused ? entryJson(*refused) : QJsonObject();
					expect(refused && refused->outcome == QLatin1String("failed") && outlet->sent.size() == 3,
					       QStringLiteral("a refused reply was not reported once"));
					// No answer at all: uncertain after the timeout, never sent again.
					outlet->how = QStringLiteral("silent");
					ae->qaProcessLive(liveEvent(activity(QStringLiteral("channel.raid"), QStringLiteral("qa-live-raid-3"),
									     QStringLiteral("QA_Raider_Three"), 5)));
					waitFor(
						[=]() {
							const auto e = latest(raidId);
							return e && e->trigger.contains(QStringLiteral("QA_Raider_Three"));
						},
						AutomationEngine::kTwitchTimeoutMs + 4000, [=](bool) {
							const auto silent = latest(raidId);
							(*live)[QStringLiteral("silent")] = silent ? entryJson(*silent) : QJsonObject();
							expect(silent && silent->outcome == QLatin1String("uncertain") &&
								       silent->note.contains(QStringLiteral("Not sent again")) &&
								       outlet->sent.size() == 4,
							       QStringLiteral("a reply without an answer was not left uncertain"));
							outlet->how = QStringLiteral("ok");
							(*live)[QStringLiteral("botSent")] = QJsonArray::fromStringList(outlet->sent);
							(*d)[QStringLiteral("armedLive")] = *live;
							next();
						});
				});
			});
		});
	});

	// --- redemptions: fulfilled only after every action worked --------------------------------
	steps->then([=](auto next) {
		auto red = std::make_shared<QJsonObject>();
		const QString spotId = ids->value(QStringLiteral("QA spotlight"));
		const QString input = QStringLiteral("<b>hi</b> <img src=x onerror=alert(1)> !sr evil");
		const events::BusEvent r1 = liveEvent(redemption(QStringLiteral("qa-msg-r1"), QStringLiteral("qa-redemption-1"),
								 QStringLiteral("fx-spotlight"), QStringLiteral("Studio Spotlight"),
								 750, QStringLiteral("QA_Fan"), input));
		fx->redemptionHow = QStringLiteral("ok");
		rs->qaInject(r1);
		ae->qaProcessLive(r1);
		after(600, [=]() {
			const auto e1 = latest(spotId);
			const auto d1 = rs->redemption(QStringLiteral("qa-redemption-1"));
			(*red)[QStringLiteral("fulfilled")] = e1 ? entryJson(*e1) : QJsonObject();
			expect(e1 && e1->outcome == QLatin1String("done") && d1 && d1->status == QLatin1String("fulfilled") &&
				       fx->callsMatching(QStringLiteral("redemption:qa-redemption-1:FULFILLED")) == 1,
			       QStringLiteral("redemption not fulfilled after its actions worked"));
			expect(d1 && d1->input == input, QStringLiteral("viewer input altered instead of kept as plain text"));
			// The same redemption again under a new message id (reconnect): once.
			events::BusEvent again = r1;
			again.twitch.id = QStringLiteral("qa-msg-r1-again");
			rs->qaInject(again);
			ae->qaProcessLive(again);
			// An earlier action fails: the redemption is left for the owner.
			QString why;
			ae->setRuleEnabled(spotId, false, &why);
			ae->setRuleEnabled(ids->value(QStringLiteral("QA spotlight reply")), true, &why);
			outlet->how = QStringLiteral("refuse");
			const events::BusEvent r2 = liveEvent(redemption(QStringLiteral("qa-msg-r2"), QStringLiteral("qa-redemption-2"),
									 QStringLiteral("fx-spotlight"), QStringLiteral("Studio Spotlight"),
									 750, QStringLiteral("QA_Fan_Two"), QString()));
			rs->qaInject(r2);
			ae->qaProcessLive(r2);
			after(700, [=]() {
				const auto again1 = latest(spotId);
				(*red)[QStringLiteral("replay")] = again1 ? again1->note : QString();
				expect(again1 && again1->note.contains(QStringLiteral("Already ran")) &&
					       fx->callsMatching(QStringLiteral("redemption:qa-redemption-1")) == 1 &&
					       rs->inbox().size() == 2,
				       QStringLiteral("a repeated redemption ran or was listed twice"));
				const auto e2 = latest(ids->value(QStringLiteral("QA spotlight reply")));
				const auto d2 = rs->redemption(QStringLiteral("qa-redemption-2"));
				(*red)[QStringLiteral("earlierFailed")] = e2 ? entryJson(*e2) : QJsonObject();
				expect(e2 && e2->outcome == QLatin1String("failed") && e2->note.contains(QStringLiteral("left unfulfilled")) &&
					       d2 && d2->status == QLatin1String("unfulfilled") &&
					       fx->callsMatching(QStringLiteral("redemption:qa-redemption-2")) == 0,
				       QStringLiteral("a redemption was completed although an earlier action failed"));
				outlet->how = QStringLiteral("ok");
				// Twitch gives no clear answer: uncertain, never sent again.
				QString why2;
				ae->setRuleEnabled(ids->value(QStringLiteral("QA spotlight reply")), false, &why2);
				ae->setRuleEnabled(spotId, true, &why2);
				fx->redemptionHow = QStringLiteral("uncertain");
				const events::BusEvent r3 = liveEvent(redemption(QStringLiteral("qa-msg-r3"), QStringLiteral("qa-redemption-3"),
										 QStringLiteral("fx-spotlight"), QStringLiteral("Studio Spotlight"),
										 750, QStringLiteral("QA_Fan_Three"), QString()));
				rs->qaInject(r3);
				ae->qaProcessLive(r3);
				// A foreign reward: its redemption can trigger a reply, never a status.
				const events::BusEvent r4 = liveEvent(redemption(QStringLiteral("qa-msg-r4"), QStringLiteral("qa-redemption-4"),
										 QStringLiteral("fx-hydrate"), QStringLiteral("Hydrate"), 100,
										 QStringLiteral("QA_Drinker"), QString()));
				rs->qaInject(r4);
				ae->qaProcessLive(r4);
				after(900, [=]() {
					const auto e3 = latest(spotId);
					const auto d3 = rs->redemption(QStringLiteral("qa-redemption-3"));
					(*red)[QStringLiteral("uncertain")] = e3 ? entryJson(*e3) : QJsonObject();
					expect(e3 && e3->outcome == QLatin1String("uncertain") && d3 &&
						       d3->work == QLatin1String("uncertain"),
					       QStringLiteral("an unanswered redemption was not left uncertain"));
					QString retry;
					const bool retried = rs->resolve(QStringLiteral("qa-redemption-3"), true, &retry, {});
					(*red)[QStringLiteral("retryRefused")] = retry;
					expect(!retried && fx->callsMatching(QStringLiteral("redemption:qa-redemption-3")) == 1,
					       QStringLiteral("an uncertain redemption was sent again"));
					// Twitch's own update settles it.
					twitch::ActivityEvent upd = activity(
						QStringLiteral("channel.channel_points_custom_reward_redemption.update"),
						QStringLiteral("qa-msg-r3-update"), QStringLiteral("QA_Fan_Three"));
					upd.groupId = QStringLiteral("qa-redemption-3");
					upd.rewardId = QStringLiteral("fx-spotlight");
					upd.status = QStringLiteral("fulfilled");
					rs->qaInject(liveEvent(upd));
					const auto settled = rs->redemption(QStringLiteral("qa-redemption-3"));
					expect(settled && settled->status == QLatin1String("fulfilled") && settled->work.isEmpty(),
					       QStringLiteral("Twitch's update did not settle the uncertain redemption"));
					const auto hydrateReply = latest(ids->value(QStringLiteral("QA hydrate reply")));
					const auto hydrateFulfil = latest(ids->value(QStringLiteral("QA hydrate fulfil")));
					(*red)[QStringLiteral("foreignReply")] = hydrateReply ? entryJson(*hydrateReply) : QJsonObject();
					(*red)[QStringLiteral("foreignFulfil")] = hydrateFulfil ? entryJson(*hydrateFulfil) : QJsonObject();
					expect(hydrateReply && hydrateReply->outcome == QLatin1String("done") &&
						       outlet->sent.contains(QStringLiteral("Cheers QA_Drinker, stay hydrated!")),
					       QStringLiteral("a foreign reward's redemption did not trigger its reply"));
					expect(hydrateFulfil && hydrateFulfil->outcome == QLatin1String("not run") &&
						       hydrateFulfil->note.contains(QStringLiteral("Twitch lets only")) &&
						       fx->callsMatching(QStringLiteral("redemption:qa-redemption-4")) == 0,
					       QStringLiteral("a foreign reward's redemption status was attempted"));
					QString manual;
					const bool manualOk = rs->resolve(QStringLiteral("qa-redemption-4"), true, &manual, {});
					(*red)[QStringLiteral("foreignManualRefused")] = manual;
					expect(!manualOk, QStringLiteral("a foreign reward's redemption could be resolved by hand"));
					fx->redemptionHow = QStringLiteral("ok");
					(*d)[QStringLiteral("redemptions")] = *red;
					next();
				});
			});
		});
	});

	// --- bounded queue, cancel ----------------------------------------------------------------
	steps->then([=](auto next) {
		const QString floodId = ids->value(QStringLiteral("QA follow queue"));
		for (int i = 1; i <= 7; ++i)
			ae->qaProcessLive(liveEvent(activity(QStringLiteral("channel.follow"), QStringLiteral("qa-follow-%1").arg(i),
							     QStringLiteral("QA_Follower_%1").arg(i))));
		after(200, [=]() {
			const int queued = ae->queuedCount();
			const bool running = ae->running();
			ae->cancelAll();
			after(200, [=]() {
				QJsonObject q{{QStringLiteral("queuedAfterBurst"), queued},
					      {QStringLiteral("runningAfterBurst"), running},
					      {QStringLiteral("dropped"), entries(floodId, QStringLiteral("dropped"))},
					      {QStringLiteral("cancelled"), entries(floodId, QStringLiteral("cancelled"))}};
				(*d)[QStringLiteral("queue")] = q;
				// Up to kMaxPerRule runs of one rule wait; the first of them is
				// running by now, the rest of the burst was dropped.
				expect(running && queued == AutomationEngine::kMaxPerRule - 1 &&
					       entries(floodId, QStringLiteral("dropped")) == 7 - AutomationEngine::kMaxPerRule &&
					       entries(floodId, QStringLiteral("cancelled")) == AutomationEngine::kMaxPerRule &&
					       ae->queuedCount() == 0 && !ae->running(),
				       QStringLiteral("queue bound or cancel wrong"));
				next();
			});
		});
	});

	// --- screenshots ----------------------------------------------------------------------------
	steps->then([=](auto next) {
		page->showTab(QStringLiteral("rules"));
		after(300, [=]() {
			(*d)[QStringLiteral("shotRules")] = shot(m_window, QStringLiteral("automation-rules"));
			page->showTab(QStringLiteral("commands"));
			after(300, [=]() {
				(*d)[QStringLiteral("shotCommands")] = shot(m_window, QStringLiteral("automation-commands"));
				page->showTab(QStringLiteral("points"));
				after(300, [=]() {
					auto *inbox = page->findChild<QTreeWidget *>(QStringLiteral("AutomationInbox"));
					QString shown;
					if (inbox)
						for (int i = 0; i < inbox->topLevelItemCount(); ++i)
							if (inbox->topLevelItem(i)->text(2) == QLatin1String("QA_Fan"))
								shown = inbox->topLevelItem(i)->text(3);
					(*d)[QStringLiteral("inboxShowsInputAsText")] = shown;
					expect(shown == QStringLiteral("<b>hi</b> <img src=x onerror=alert(1)> !sr evil"),
					       QStringLiteral("the inbox did not show the viewer's text literally"));
					(*d)[QStringLiteral("shotPoints")] = shot(m_window, QStringLiteral("automation-points"));
					page->showTab(QStringLiteral("log"));
					after(300, [=]() {
						(*d)[QStringLiteral("shotLog")] = shot(m_window, QStringLiteral("automation-log"));
						next();
					});
				});
			});
		});
	});
	steps->then([=](auto next) {
		// The rule editor, as the owner opens it.
		auto *dlg = new ui::RuleDialog(ae, rs, *ae->rule(ids->value(QStringLiteral("QA spotlight"))), false, m_window);
		dlg->setAttribute(Qt::WA_DeleteOnClose);
		dlg->show();
		after(400, [=]() {
			(*d)[QStringLiteral("shotRuleDialog")] = shot(dlg, QStringLiteral("automation-rule-dialog"));
			dlg->close();
			auto *cmd = new ui::RuleDialog(ae, rs, *ae->rule(ids->value(QStringLiteral("!qa"))), true, m_window);
			cmd->setAttribute(Qt::WA_DeleteOnClose);
			cmd->show();
			after(400, [=]() {
				(*d)[QStringLiteral("shotCommandDialog")] = shot(cmd, QStringLiteral("automation-command-dialog"));
				cmd->close();
				next();
			});
		});
	});
	steps->then([=](auto next) {
		// Arming from the page asks first and lists what would act; QA declines.
		ae->disarm();
		page->showTab(QStringLiteral("rules"));
		auto *armButton = page->findChild<QPushButton *>(QStringLiteral("AutomationModearmed"));
		if (!expect(armButton, QStringLiteral("Armed button not found")))
			return next();
		auto confirmText = std::make_shared<QString>();
		QTimer::singleShot(600, this, [=]() {
			auto *dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget());
			if (dlg) {
				(*d)[QStringLiteral("shotArmConfirm")] = shot(dlg, QStringLiteral("automation-arm-confirm"));
				for (QLabel *l : dlg->findChildren<QLabel *>())
					*confirmText += l->text() + QLatin1Char('\n');
				dlg->reject();
			}
		});
		armButton->click();
		after(200, [=]() {
			(*d)[QStringLiteral("armConfirmListed")] = confirmText->contains(QStringLiteral("QA cheer badge")) &&
								    confirmText->contains(QStringLiteral("QA thank raiders"));
			expect(!confirmText->isEmpty(), QStringLiteral("arming did not ask first"));
			expect(confirmText->contains(QStringLiteral("QA cheer badge")) &&
				       confirmText->contains(QStringLiteral("QA thank raiders")),
			       QStringLiteral("the arming question did not list what acts"));
			expect(ae->mode() == Mode::DryRun, QStringLiteral("declining the question still armed automation"));
			next();
		});
	});

	// --- persistence: never armed after a restart; damaged and newer files ---------------------
	steps->then([=](auto next) {
		QJsonObject per;
		QString why;
		ae->arm(&why);
		const int rulesBefore = int(ae->rules().size());
		int enabledBefore = 0;
		for (const Rule &r : ae->rules())
			enabledBefore += r.enabled ? 1 : 0;
		ae->qaReload();
		int enabledAfter = 0;
		for (const Rule &r : ae->rules())
			enabledAfter += r.enabled ? 1 : 0;
		per[QStringLiteral("modeAfterRestart")] = modeKey(ae->mode());
		per[QStringLiteral("rulesKept")] = int(ae->rules().size()) == rulesBefore && enabledAfter == enabledBefore;
		expect(ae->mode() == Mode::DryRun, QStringLiteral("automation stayed armed after a restart"));
		expect(int(ae->rules().size()) == rulesBefore && enabledAfter == enabledBefore,
		       QStringLiteral("rules changed across a restart"));
		const QString file = jsonstore::pathFor(QString::fromLatin1(kStoreName));
		per[QStringLiteral("backupKept")] = QFile::exists(file + QStringLiteral(".bak"));
		expect(QFile::exists(file + QStringLiteral(".bak")), QStringLiteral("no backup of the rules file"));
		QByteArray good;
		{
			QFile f(file);
			if (f.open(QIODevice::ReadOnly))
				good = f.readAll();
		}
		// Damaged file: the last good copy is used, the damaged one kept.
		{
			QFile f(file);
			if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
				f.write("{ \"schema\": 1, \"data\": { \"rules\": [ broken");
		}
		ae->qaReload();
		const QDir dir = QFileInfo(file).dir();
		const QStringList damaged = dir.entryList({QFileInfo(file).fileName() + QStringLiteral(".damaged-*")}, QDir::Files);
		per[QStringLiteral("damagedRecovered")] = !ae->rules().isEmpty() && !damaged.isEmpty() &&
							   ae->loadProblem().contains(QStringLiteral("last good copy"));
		per[QStringLiteral("damagedProblem")] = ae->loadProblem();
		expect(!ae->rules().isEmpty() && !damaged.isEmpty(), QStringLiteral("a damaged rules file was not recovered"));
		for (const QString &f : damaged)
			QFile::remove(dir.filePath(f));
		// A file from a newer version: kept unchanged, nothing runs.
		{
			QFile f(file);
			if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
				f.write(QJsonDocument(QJsonObject{{QStringLiteral("schema"), 99},
							   {QStringLiteral("data"), QJsonObject{{QStringLiteral("rules"), QJsonArray()}}}})
						.toJson());
		}
		QByteArray newer;
		{
			QFile f(file);
			if (f.open(QIODevice::ReadOnly))
				newer = f.readAll();
		}
		ae->qaReload();
		QString whyArm, whySave;
		const bool armedNewer = ae->arm(&whyArm);
		Rule r;
		r.name = QStringLiteral("QA should not save");
		r.trigger.kind = QStringLiteral("manual");
		Action w;
		w.type = kActWait;
		w.durationMs = 100;
		r.actions << w;
		const bool savedNewer = ae->saveRule(r, &whySave);
		QByteArray afterNewer;
		{
			QFile f(file);
			if (f.open(QIODevice::ReadOnly))
				afterNewer = f.readAll();
		}
		per[QStringLiteral("newerReadOnly")] = ae->readOnly() && ae->mode() == Mode::Off && !armedNewer && !savedNewer &&
						       afterNewer == newer;
		expect(ae->readOnly() && ae->mode() == Mode::Off && !armedNewer && !savedNewer && afterNewer == newer,
		       QStringLiteral("a rules file from a newer version was not left alone"));
		// Put the good file back.
		{
			QFile f(file);
			if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
				f.write(good);
		}
		ae->qaReload();
		per[QStringLiteral("restored")] = !ae->readOnly() && ae->loadProblem().isEmpty() && int(ae->rules().size()) == rulesBefore;
		expect(!ae->readOnly() && int(ae->rules().size()) == rulesBefore, QStringLiteral("rules file not restored"));
		(*d)[QStringLiteral("persistence")] = per;
		next();
	});

	steps->done = [=]() {
		// Leave the QA config as found: no fixtures, no QA rules or scenes.
		ae->cancelAll();
		ae->disarm();
		ae->setMode(Mode::DryRun);
		for (const Rule &r : ae->rules())
			ae->removeRule(r.id);
		ae->qaUseOutlet(nullptr);
		rs->setBackend(makeHelixBackend(twitch::TwitchBroker::instance()));
		rs->clearInbox();
		removeQaScene(sceneB);
		removeQaScene(sceneA);
		(*d)[QStringLiteral("fixturesRemoved")] = !ae->usingFixture() && !rs->usingFixture();
		m_window->showPage(QStringLiteral("broadcast"));
		m_studio->saveCollectionNow();
		if (problems->isEmpty())
			pass(QStringLiteral("Starters off, dry run traced only, validation and allowlist held, roles, thresholds, "
					    "cooldowns, replay and queue limits applied, TEST never wrote to Twitch, fixture-live "
					    "sends were single and never retried, redemptions completed only after success, "
					    "foreign rewards read-only, restart never armed"),
			     *d);
		else
			fail(problems->join(QStringLiteral("; ")), *d);
	};
	steps->run();
}

} // namespace spindle::qa

// SPDX-License-Identifier: GPL-2.0-or-later
#include "automation/Automation.hpp"

#include <QJsonArray>
#include <QLocale>
#include <QRegularExpression>
#include <QUuid>

#include <algorithm>

namespace spindle::automation {

namespace {

QString str(const QJsonObject &o, const char *key)
{
	return o.value(QLatin1String(key)).toString();
}

bool validRole(const QString &r)
{
	static const QStringList roles = {QStringLiteral("viewer"), QStringLiteral("subscriber"), QStringLiteral("vip"),
					  QStringLiteral("moderator"), QStringLiteral("broadcaster")};
	return roles.contains(r);
}

// Characters that never belong in a chat reply: controls, bidi overrides and
// zero-width characters (they hide or reorder text).
bool unsafeChar(QChar c)
{
	const ushort u = c.unicode();
	if (c.category() == QChar::Other_Control || c.category() == QChar::Other_Format)
		return true;
	return (u >= 0x202A && u <= 0x202E) || (u >= 0x2066 && u <= 0x2069) || u == 0x200B || u == 0xFEFF;
}

QString cleanLine(const QString &in, int maxChars)
{
	QString out;
	out.reserve(std::min<int>(in.size(), maxChars));
	bool space = false;
	for (const QChar c : in) {
		if (unsafeChar(c))
			continue;
		if (c.isSpace()) {
			space = !out.isEmpty();
			continue;
		}
		if (space) {
			out += QLatin1Char(' ');
			space = false;
		}
		out += c;
		if (out.size() >= maxChars)
			break;
	}
	return out;
}

bool startsCommand(const QString &text)
{
	const QString t = text.trimmed();
	return t.startsWith(QLatin1Char('!')) || t.startsWith(QLatin1Char('/')) || t.startsWith(QLatin1Char('.')) ||
	       t.startsWith(QLatin1Char('\\'));
}

} // namespace

QStringList triggerKeys()
{
	return {QStringLiteral("follow"), QStringLiteral("sub"),        QStringLiteral("resub"),
		QStringLiteral("gift"),   QStringLiteral("bits"),       QStringLiteral("raid"),
		QStringLiteral("redemption"), QStringLiteral("command"), QStringLiteral("manual")};
}

QString triggerLabel(const QString &key)
{
	if (key == QLatin1String("follow"))
		return QStringLiteral("Follow");
	if (key == QLatin1String("sub"))
		return QStringLiteral("New subscription");
	if (key == QLatin1String("resub"))
		return QStringLiteral("Resubscription");
	if (key == QLatin1String("gift"))
		return QStringLiteral("Gifted subs");
	if (key == QLatin1String("bits"))
		return QStringLiteral("Bits");
	if (key == QLatin1String("raid"))
		return QStringLiteral("Raid");
	if (key == QLatin1String("redemption"))
		return QStringLiteral("Channel point reward");
	if (key == QLatin1String("command"))
		return QStringLiteral("Chat command");
	if (key == QLatin1String("manual"))
		return QStringLiteral("Only when I press Run");
	return key;
}

bool triggerHasAmount(const QString &key)
{
	return key == QLatin1String("bits") || key == QLatin1String("raid") || key == QLatin1String("gift") ||
	       key == QLatin1String("resub");
}

QString amountLabel(const QString &key)
{
	if (key == QLatin1String("bits"))
		return QStringLiteral("Bits");
	if (key == QLatin1String("raid"))
		return QStringLiteral("viewers");
	if (key == QLatin1String("gift"))
		return QStringLiteral("subs");
	if (key == QLatin1String("resub"))
		return QStringLiteral("months");
	return QString();
}

QStringList actionKeys()
{
	return {kActAlert, kActScene, kActSource, kActWait, kActReply, kActRedemption};
}

QString actionLabel(const QString &key)
{
	if (key == kActAlert)
		return QStringLiteral("Play an alert");
	if (key == kActScene)
		return QStringLiteral("Switch scene");
	if (key == kActSource)
		return QStringLiteral("Show or hide a source");
	if (key == kActWait)
		return QStringLiteral("Wait");
	if (key == kActReply)
		return QStringLiteral("Bot reply in chat");
	if (key == kActRedemption)
		return QStringLiteral("Complete the redemption");
	return key;
}

bool actionAffectsBroadcast(const QString &key)
{
	return key == kActAlert || key == kActScene || key == kActSource;
}

bool actionWritesTwitch(const QString &key)
{
	return key == kActReply || key == kActRedemption;
}

bool Rule::affectsBroadcast() const
{
	return std::any_of(actions.begin(), actions.end(), [](const Action &a) { return actionAffectsBroadcast(a.type); });
}

bool Rule::writesTwitch() const
{
	return std::any_of(actions.begin(), actions.end(), [](const Action &a) { return actionWritesTwitch(a.type); });
}

// --- JSON ------------------------------------------------------------------------------------

QJsonObject toJson(const Rule &r)
{
	QJsonArray actions;
	for (const Action &a : r.actions) {
		QJsonObject o{{QStringLiteral("type"), a.type}};
		if (a.type == kActAlert)
			o.insert(QStringLiteral("alertKind"), a.alertKind);
		if (a.type == kActScene || a.type == kActSource) {
			o.insert(QStringLiteral("sceneUuid"), a.sceneUuid);
			o.insert(QStringLiteral("sceneName"), a.sceneName);
		}
		if (a.type == kActSource) {
			o.insert(QStringLiteral("itemId"), double(a.itemId));
			o.insert(QStringLiteral("itemName"), a.itemName);
			o.insert(QStringLiteral("visible"), a.visible);
		}
		if (a.type == kActSource || a.type == kActWait)
			o.insert(QStringLiteral("durationMs"), a.durationMs);
		if (a.type == kActReply)
			o.insert(QStringLiteral("text"), a.text);
		if (a.type == kActRedemption)
			o.insert(QStringLiteral("status"), a.status);
		actions.append(o);
	}
	return QJsonObject{
		{QStringLiteral("id"), r.id},
		{QStringLiteral("name"), r.name},
		{QStringLiteral("enabled"), r.enabled},
		{QStringLiteral("starter"), r.starter},
		{QStringLiteral("trigger"),
		 QJsonObject{{QStringLiteral("kind"), r.trigger.kind},
			     {QStringLiteral("rewardId"), r.trigger.rewardId},
			     {QStringLiteral("rewardTitle"), r.trigger.rewardTitle},
			     {QStringLiteral("command"), r.trigger.command}}},
		{QStringLiteral("when"),
		 QJsonObject{{QStringLiteral("minAmount"), r.when.minAmount},
			     {QStringLiteral("minRole"), r.when.minRole},
			     {QStringLiteral("sceneUuid"), r.when.sceneUuid},
			     {QStringLiteral("sceneName"), r.when.sceneName},
			     {QStringLiteral("cooldownSec"), r.when.cooldownSec},
			     {QStringLiteral("userCooldownSec"), r.when.userCooldownSec}}},
		{QStringLiteral("actions"), actions},
	};
}

Rule ruleFromJson(const QJsonObject &o)
{
	Rule r;
	r.id = str(o, "id");
	if (r.id.isEmpty())
		r.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
	r.name = cleanLine(str(o, "name"), 80);
	r.enabled = o.value(QStringLiteral("enabled")).toBool(false);
	r.starter = str(o, "starter");
	const QJsonObject t = o.value(QStringLiteral("trigger")).toObject();
	r.trigger.kind = str(t, "kind");
	if (!triggerKeys().contains(r.trigger.kind))
		r.trigger.kind = QStringLiteral("manual");
	r.trigger.rewardId = cleanLine(str(t, "rewardId"), 64);
	r.trigger.rewardTitle = cleanLine(str(t, "rewardTitle"), 60);
	r.trigger.command = normaliseCommand(str(t, "command"));
	const QJsonObject w = o.value(QStringLiteral("when")).toObject();
	r.when.minAmount = std::clamp(w.value(QStringLiteral("minAmount")).toInt(0), 0, 1000000);
	r.when.minRole = str(w, "minRole");
	if (!validRole(r.when.minRole))
		r.when.minRole = QStringLiteral("viewer");
	r.when.sceneUuid = str(w, "sceneUuid");
	r.when.sceneName = cleanLine(str(w, "sceneName"), 120);
	r.when.cooldownSec = std::clamp(w.value(QStringLiteral("cooldownSec")).toInt(0), 0, 86400);
	r.when.userCooldownSec = std::clamp(w.value(QStringLiteral("userCooldownSec")).toInt(0), 0, 86400);
	const QJsonArray actions = o.value(QStringLiteral("actions")).toArray();
	for (const QJsonValue &v : actions) {
		if (r.actions.size() >= kMaxActions)
			break;
		const QJsonObject a = v.toObject();
		Action x;
		x.type = str(a, "type");
		if (!actionKeys().contains(x.type))
			continue; // unknown actions are dropped, never guessed
		x.alertKind = str(a, "alertKind");
		x.sceneUuid = str(a, "sceneUuid");
		x.sceneName = cleanLine(str(a, "sceneName"), 120);
		x.itemId = qint64(a.value(QStringLiteral("itemId")).toDouble(0));
		x.itemName = cleanLine(str(a, "itemName"), 120);
		x.visible = a.value(QStringLiteral("visible")).toBool(true);
		x.durationMs = std::clamp(a.value(QStringLiteral("durationMs")).toInt(0), 0,
					  x.type == kActWait ? kMaxWaitMs : kMaxShowMs);
		x.text = str(a, "text").left(kMaxTemplateChars);
		x.status = str(a, "status") == QLatin1String("cancel") ? QStringLiteral("cancel") : QStringLiteral("fulfill");
		r.actions.append(x);
	}
	return r;
}

// --- commands ----------------------------------------------------------------------------------

QStringList reservedCommands()
{
	// Spindle answers these (spindle/commands.py); Studio never does.
	return {QStringLiteral("sr"),    QStringLiteral("request"),   QStringLiteral("song"),
		QStringLiteral("np"),    QStringLiteral("queue"),     QStringLiteral("unrequest"),
		QStringLiteral("remove")};
}

QString normaliseCommand(const QString &text)
{
	QString t = text.trimmed().toLower();
	if (t.startsWith(QLatin1Char('!')))
		t.remove(0, 1);
	static const QRegularExpression re(QStringLiteral("^[a-z0-9_]{1,25}$"));
	return re.match(t).hasMatch() ? t : QString();
}

QString commandIn(const QString &message)
{
	const QString t = message.trimmed();
	if (!t.startsWith(QLatin1Char('!')))
		return QString();
	const qsizetype end = t.indexOf(QRegularExpression(QStringLiteral("\\s")));
	return normaliseCommand(end < 0 ? t : t.left(end));
}

// --- templates -------------------------------------------------------------------------------

QStringList templatePlaceholders()
{
	return {QStringLiteral("{user}"), QStringLiteral("{amount}"), QStringLiteral("{reward}"),
		QStringLiteral("{command}")};
}

QStringList checkTemplate(const QString &tmpl)
{
	QStringList problems;
	const QString t = tmpl.trimmed();
	if (t.isEmpty()) {
		problems << QStringLiteral("The reply is empty.");
		return problems;
	}
	if (t.size() > kMaxTemplateChars)
		problems << QStringLiteral("The reply is longer than %1 characters.").arg(kMaxTemplateChars);
	if (startsCommand(t))
		problems << QStringLiteral("A reply cannot start with ! / . or \\, so it can never run a command.");
	if (t.startsWith(QLatin1Char('{')))
		problems << QStringLiteral("Start the reply with your own words, not a {placeholder}.");
	static const QRegularExpression ph(QStringLiteral("\\{[^}]*\\}"));
	auto it = ph.globalMatch(t);
	QStringList unknown;
	while (it.hasNext()) {
		const QString p = it.next().captured(0);
		if (!templatePlaceholders().contains(p) && !unknown.contains(p))
			unknown << p;
	}
	if (!unknown.isEmpty())
		problems << QStringLiteral("Unknown placeholder %1. Use %2.")
				    .arg(unknown.join(QStringLiteral(", ")), templatePlaceholders().join(QStringLiteral(" ")));
	for (const QChar c : t)
		if (unsafeChar(c)) {
			problems << QStringLiteral("The reply contains invisible control characters.");
			break;
		}
	return problems;
}

QString renderTemplate(const QString &tmpl, const TemplateValues &v)
{
	// Values are cleaned first, so a value can never add a placeholder, a
	// line break or a command prefix of its own.
	const QString user = cleanLine(v.user, 25).remove(QLatin1Char('{')).remove(QLatin1Char('}'));
	const QString reward = cleanLine(v.reward, 45).remove(QLatin1Char('{')).remove(QLatin1Char('}'));
	QString out = tmpl;
	out.replace(QLatin1String("{user}"), user);
	out.replace(QLatin1String("{amount}"), QLocale().toString(std::max(0, v.amount)));
	out.replace(QLatin1String("{reward}"), reward);
	out.replace(QLatin1String("{command}"), QLatin1Char('!') + normaliseCommand(v.command));
	out = cleanLine(out, 500);
	if (startsCommand(out))
		out.prepend(QStringLiteral("» "));
	return out;
}

// --- validation --------------------------------------------------------------------------------

QStringList checkRuleShape(const Rule &r)
{
	QStringList p;
	if (r.name.trimmed().isEmpty())
		p << QStringLiteral("Give the rule a name.");
	if (r.actions.isEmpty())
		p << QStringLiteral("Add at least one action.");
	if (r.actions.size() > kMaxActions)
		p << QStringLiteral("A rule has at most %1 actions.").arg(kMaxActions);
	if (r.isCommand()) {
		if (r.trigger.command.isEmpty())
			p << QStringLiteral("Name the command (letters, digits and _ only).");
		else if (reservedCommands().contains(r.trigger.command))
			p << QStringLiteral("!%1 belongs to Spindle, which answers it already.").arg(r.trigger.command);
	}
	if (!validRole(r.when.minRole))
		p << QStringLiteral("Unknown role.");
	int waitTotal = 0;
	for (const Action &a : r.actions) {
		if (a.type == kActReply) {
			for (const QString &t : checkTemplate(a.text))
				p << t;
		} else if (a.type == kActRedemption) {
			if (r.trigger.kind != QLatin1String("redemption"))
				p << QStringLiteral("\"Complete the redemption\" only works for a channel point reward trigger.");
			else if (r.trigger.rewardId.isEmpty())
				p << QStringLiteral("Choose the reward to complete redemptions for.");
		} else if (a.type == kActScene) {
			if (a.sceneUuid.isEmpty())
				p << QStringLiteral("Choose the scene to switch to.");
		} else if (a.type == kActSource) {
			if (a.sceneUuid.isEmpty() || a.itemId == 0)
				p << QStringLiteral("Choose the source to show or hide.");
		} else if (a.type == kActAlert) {
			if (a.alertKind.isEmpty())
				p << QStringLiteral("Choose which alert to play.");
		} else if (a.type == kActWait) {
			waitTotal += a.durationMs;
			if (a.durationMs <= 0)
				p << QStringLiteral("A wait needs a length.");
		}
	}
	if (waitTotal > kMaxWaitMs)
		p << QStringLiteral("Waits add up to more than %1 s.").arg(kMaxWaitMs / 1000);
	// The redemption status is the outcome of the run: it goes last.
	for (int i = 0; i + 1 < r.actions.size(); ++i)
		if (r.actions[i].type == kActRedemption) {
			p << QStringLiteral("\"Complete the redemption\" must be the last action.");
			break;
		}
	p.removeDuplicates();
	return p;
}

QStringList checkRule(const Rule &r, const Environment &env)
{
	QStringList p = checkRuleShape(r);
	if (!r.when.sceneUuid.isEmpty() && !env.sceneUuids.contains(r.when.sceneUuid))
		p << QStringLiteral("The scene \"%1\" in the conditions no longer exists.").arg(r.when.sceneName);
	if (r.trigger.kind == QLatin1String("redemption") && !r.trigger.rewardId.isEmpty() && env.rewardsKnown &&
	    !env.rewardIds.contains(r.trigger.rewardId))
		p << QStringLiteral("The reward \"%1\" is no longer on Twitch.").arg(r.trigger.rewardTitle);
	for (const Action &a : r.actions) {
		if ((a.type == kActScene || a.type == kActSource) && !a.sceneUuid.isEmpty() &&
		    !env.sceneUuids.contains(a.sceneUuid))
			p << QStringLiteral("The scene \"%1\" no longer exists.").arg(a.sceneName);
		else if (a.type == kActSource && a.itemId != 0 &&
			 !env.items.contains(QStringLiteral("%1:%2").arg(a.sceneUuid).arg(a.itemId)))
			p << QStringLiteral("The source \"%1\" is no longer in \"%2\".").arg(a.itemName, a.sceneName);
		if (a.type == kActAlert && !a.alertKind.isEmpty() && !env.alertKinds.contains(a.alertKind))
			p << QStringLiteral("There is no %1 alert to play.").arg(a.alertKind);
		if (a.type == kActRedemption && env.rewardsKnown && !r.trigger.rewardId.isEmpty() &&
		    !env.manageableRewardIds.contains(r.trigger.rewardId))
			p << QStringLiteral("Twitch lets only the app that created \"%1\" complete its redemptions; resolve "
					    "them in Twitch's reward queue.")
				     .arg(r.trigger.rewardTitle);
	}
	p.removeDuplicates();
	return p;
}

// --- starters -----------------------------------------------------------------------------------

QVector<Starter> starters()
{
	QVector<Starter> out;
	{
		Rule r;
		r.name = QStringLiteral("Thank raiders");
		r.trigger.kind = QStringLiteral("raid");
		r.when.minAmount = 2;
		r.when.cooldownSec = 60;
		Action a;
		a.type = kActReply;
		a.text = QStringLiteral("Welcome, raiders! Thank you {user} for bringing {amount} friends along.");
		r.actions << a;
		out.append({QStringLiteral("thank-raid"), r.name,
			    QStringLiteral("A bot reply when a raid of 2 or more viewers arrives."), r});
	}
	{
		Rule r;
		r.name = QStringLiteral("!lurk");
		r.trigger.kind = QStringLiteral("command");
		r.trigger.command = QStringLiteral("lurk");
		r.when.cooldownSec = 10;
		r.when.userCooldownSec = 300;
		Action a;
		a.type = kActReply;
		a.text = QStringLiteral("Enjoy the lurk, {user}!");
		r.actions << a;
		out.append({QStringLiteral("cmd-lurk"), r.name, QStringLiteral("A friendly reply to !lurk."), r});
	}
	{
		Rule r;
		r.name = QStringLiteral("Show a source for a reward");
		r.trigger.kind = QStringLiteral("redemption");
		r.when.cooldownSec = 30;
		Action a;
		a.type = kActSource;
		a.visible = true;
		a.durationMs = 10000;
		r.actions << a;
		out.append({QStringLiteral("reward-source"), r.name,
			    QStringLiteral("Shows a source of your choice for 10 s when a reward is redeemed. Pick the "
					   "reward and the source before you enable it."),
			    r});
	}
	{
		Rule r;
		r.name = QStringLiteral("Big cheer alert");
		r.trigger.kind = QStringLiteral("bits");
		r.when.minAmount = 500;
		Action a;
		a.type = kActAlert;
		a.alertKind = QStringLiteral("raid");
		r.actions << a;
		out.append({QStringLiteral("big-cheer"), r.name,
			    QStringLiteral("Plays your raid alert for cheers of 500 Bits or more, on top of the Bits alert."),
			    r});
	}
	for (Starter &s : out) {
		s.rule.starter = s.key;
		s.rule.enabled = false;
	}
	return out;
}

QString describeTrigger(const Rule &r)
{
	const QString k = r.trigger.kind;
	QString s;
	if (k == QLatin1String("command"))
		s = QStringLiteral("!%1 in chat").arg(r.trigger.command);
	else if (k == QLatin1String("redemption"))
		s = r.trigger.rewardId.isEmpty() ? QStringLiteral("Any channel point reward")
						 : QStringLiteral("Reward \"%1\"").arg(r.trigger.rewardTitle);
	else
		s = triggerLabel(k);
	if (triggerHasAmount(k) && r.when.minAmount > 0)
		s += QStringLiteral(" · %1+ %2").arg(r.when.minAmount).arg(amountLabel(k));
	if (r.when.minRole != QLatin1String("viewer"))
		s += QStringLiteral(" · %1 and up").arg(r.when.minRole);
	if (!r.when.sceneUuid.isEmpty())
		s += QStringLiteral(" · on \"%1\"").arg(r.when.sceneName);
	if (r.when.cooldownSec > 0)
		s += QStringLiteral(" · every %1 s at most").arg(r.when.cooldownSec);
	return s;
}

QString describeAction(const Action &a)
{
	if (a.type == kActAlert)
		return QStringLiteral("Play the %1 alert").arg(a.alertKind);
	if (a.type == kActScene)
		return QStringLiteral("Switch to \"%1\"").arg(a.sceneName);
	if (a.type == kActSource) {
		QString s = QStringLiteral("%1 \"%2\"").arg(a.visible ? QStringLiteral("Show") : QStringLiteral("Hide"),
							    a.itemName.isEmpty() ? QStringLiteral("(choose)") : a.itemName);
		if (a.durationMs > 0)
			s += QStringLiteral(" for %1 s").arg(a.durationMs / 1000.0, 0, 'g', 3);
		return s;
	}
	if (a.type == kActWait)
		return QStringLiteral("Wait %1 s").arg(a.durationMs / 1000.0, 0, 'g', 3);
	if (a.type == kActReply)
		return QStringLiteral("Bot says \"%1\"").arg(a.text.left(60));
	if (a.type == kActRedemption)
		return a.status == QLatin1String("cancel") ? QStringLiteral("Refund the redemption")
							   : QStringLiteral("Mark the redemption fulfilled");
	return a.type;
}

} // namespace spindle::automation

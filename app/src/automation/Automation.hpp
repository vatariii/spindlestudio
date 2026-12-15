// SPDX-License-Identifier: GPL-2.0-or-later
//
// Automation rules: trigger -> conditions -> ordered actions, and chat
// commands (a command is a rule whose trigger is "!name" in chat and whose one
// action is a bot reply).
//
// Safety model (Stage 3 directive, section 6):
//  - Actions come from a fixed allowlist with typed, validated parameters: play
//    an alert, switch scene, show or hide a source (optionally for a while),
//    wait, a bot reply from a safe template, and the status of a redemption
//    for a reward Spindle Studio manages. Nothing runs code, a shell, a script
//    or a web request.
//  - Rules are saved disabled unless the owner enabled them; nothing is armed
//    on load: the engine starts in dry run (see AutomationEngine).
//  - Commands Spindle answers (!sr, !song, ...) are reserved: Studio never
//    answers them a second time.
//  - Templates insert Twitch-supplied names and numbers only, never what a
//    viewer typed, and a reply can never start a command itself.
#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace spindle::automation {

constexpr int kSchemaVersion = 1;
constexpr const char *kStoreName = "automation";
constexpr int kMaxRules = 100;
constexpr int kMaxActions = 8;
constexpr int kMaxTemplateChars = 300;
constexpr int kMaxWaitMs = 60000;
constexpr int kMaxShowMs = 600000;

// Trigger keys: "follow", "sub", "resub", "gift", "bits", "raid",
// "redemption" (channel events), "command" (chat) and "manual" (only the Run
// test button).
QStringList triggerKeys();
QString triggerLabel(const QString &key);
bool triggerHasAmount(const QString &key);
QString amountLabel(const QString &key); // "Bits", "viewers", "subs", "months"

// Action keys.
inline const QString kActAlert = QStringLiteral("alert");
inline const QString kActScene = QStringLiteral("scene");
inline const QString kActSource = QStringLiteral("source");
inline const QString kActWait = QStringLiteral("wait");
inline const QString kActReply = QStringLiteral("reply");
inline const QString kActRedemption = QStringLiteral("redemption");
QStringList actionKeys();
QString actionLabel(const QString &key);
// Changes what viewers see or hear (needs confirmation to arm).
bool actionAffectsBroadcast(const QString &key);
// Writes to Twitch (never for TEST events; needs a permission).
bool actionWritesTwitch(const QString &key);

struct Trigger {
	QString kind;        // trigger key
	QString rewardId;    // redemption: the reward's immutable id ("" = any reward)
	QString rewardTitle; // shown only; refreshed from Twitch
	QString command;     // command: lower-case name without "!"
};

struct Conditions {
	int minAmount = 0;              // bits, viewers, subs in a gift, months
	QString minRole = QStringLiteral("viewer"); // command: viewer, subscriber, vip, moderator, broadcaster
	QString sceneUuid;              // only while this scene is on program ("" = any)
	QString sceneName;              // shown only
	int cooldownSec = 0;            // rule-wide
	int userCooldownSec = 0;        // per viewer (Twitch user id)
};

struct Action {
	QString type;
	QString alertKind;   // alert: alert kind key
	QString sceneUuid;   // scene, source
	QString sceneName;   // shown only
	qint64 itemId = 0;   // source: scene item id
	QString itemName;    // shown only
	bool visible = true; // source
	int durationMs = 0;  // source: put back after (0 = leave); wait: how long
	QString text;        // reply template
	QString status;      // redemption: "fulfill" or "cancel"
};

struct Rule {
	QString id; // stable uuid
	QString name;
	bool enabled = false;
	Trigger trigger;
	Conditions when;
	QVector<Action> actions;
	QString starter; // starter template key it came from, if any

	bool isCommand() const { return trigger.kind == QLatin1String("command"); }
	bool affectsBroadcast() const;
	bool writesTwitch() const;
};

QJsonObject toJson(const Rule &rule);
Rule ruleFromJson(const QJsonObject &o);

// Commands Spindle (the request bot) owns. Studio never handles them.
QStringList reservedCommands();
// Normalises "!Hello" -> "hello"; empty when not a valid command name
// (letters, digits, underscore; 1..25 characters).
QString normaliseCommand(const QString &text);
// The command at the start of a chat message ("!lurk now" -> "lurk"), or "".
QString commandIn(const QString &message);

// Safe reply templates. Placeholders: {user} {amount} {reward} {command}.
QStringList templatePlaceholders();
// Problems with a template, plain text; empty when it can be used.
QStringList checkTemplate(const QString &tmpl);
struct TemplateValues {
	QString user;   // a display name from Twitch, already cleaned
	int amount = 0;
	QString reward;
	QString command;
};
// Plain text, single line, at most 500 characters.
QString renderTemplate(const QString &tmpl, const TemplateValues &values);

// What a rule needs that may be missing now (a deleted scene, a removed
// source, a reward Studio cannot manage). Plain text; empty when runnable.
struct Environment {
	QStringList sceneUuids;
	// "sceneUuid:itemId" pairs of the scene items that exist
	QStringList items;
	QStringList alertKinds;
	QStringList rewardIds;           // rewards known on Twitch (empty list = unknown)
	QStringList manageableRewardIds; // created by this app's Client ID
	bool rewardsKnown = false;
};
QStringList checkRule(const Rule &rule, const Environment &env);
// Problems that make a rule impossible to save (independent of the scene list).
QStringList checkRuleShape(const Rule &rule);

// Starter templates (always added disabled).
struct Starter {
	QString key;
	QString title;
	QString description;
	Rule rule;
};
QVector<Starter> starters();

// One line describing a rule's trigger and conditions ("Raid of 5+ viewers").
QString describeTrigger(const Rule &rule);
QString describeAction(const Action &action);

} // namespace spindle::automation

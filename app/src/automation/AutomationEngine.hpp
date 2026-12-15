// SPDX-License-Identifier: GPL-2.0-or-later
//
// Runs automation rules (see Automation.hpp) for events from the bus.
//
// Modes: Off (nothing is looked at), Dry run (matching enabled rules are
// traced in the log as "would ...", nothing happens), Armed (rules act). The
// engine starts in Dry run or Off as saved; it never starts Armed, and
// arming is an explicit owner action (the page confirms and lists what can
// affect the stream).
//
// TEST events (Send test event, Run test, QA) never write to Twitch: in Armed
// mode their local actions (scenes, sources, alerts) run and their Twitch
// actions are traced as "not sent (TEST)".
//
// Runs are queued (bounded, at most kMaxPerRule waiting per rule) and executed
// one at a time in arrival order; each has a timeout and can be cancelled.
// One event runs a rule once (de-duplicated by event id, and by redemption id
// for redemptions). Rules do not trigger other rules: chat from the bot account
// is ignored, replies cannot start a command, and an event raised while an
// action runs does not trigger anything. Before a run starts, every scene,
// source, alert and permission it needs is checked; a run that cannot
// complete does not start (fail closed). A Twitch write without an answer is
// "uncertain": the run stops there and nothing is retried.
#pragma once

#include "automation/Automation.hpp"
#include "events/EventBus.hpp"
#include "twitch/TwitchApi.hpp"

#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QVector>

#include <deque>
#include <functional>
#include <memory>
#include <optional>

namespace spindle {
class Studio;
}
namespace spindle::alerts {
class AlertEngine;
}
namespace spindle::twitch {
class TwitchBroker;
}

namespace spindle::automation {

class RewardsService;

enum class Mode { Off, DryRun, Armed };
QString modeKey(Mode mode);
QString modeLabel(Mode mode);

struct AuditStep {
	QString action; // what the step is ("Switch to \"BRB\"")
	QString result; // done, would, test, skipped, failed, uncertain
	QString detail; // plain text
};

struct AuditEntry {
	quint64 id = 0;
	QDateTime at; // UTC
	QString ruleId;
	QString ruleName;
	QString trigger; // "Raid · Test_Viewer · 25"
	bool test = false;
	bool fixture = false; // QA fixture outlet: nothing reached Twitch
	QString mode;    // "dry run" or "armed"
	QString outcome; // done, dry run, not run, failed, uncertain, dropped, cancelled
	QString note;
	QVector<AuditStep> steps;
};

// Bot chat, behind an interface so QA can record instead of sending.
class TwitchOutlet {
public:
	using Done = std::function<void(const twitch::HelixResult &result)>;
	virtual ~TwitchOutlet() = default;
	virtual bool fixture() const { return false; }
	virtual QString chatBlocker() const = 0; // empty when the bot can send
	virtual void sendBotChat(const QString &text, Done done) = 0;
	virtual QString botUserId() const = 0;
	virtual QString broadcasterId() const = 0;
};

class AutomationEngine final : public QObject {
	Q_OBJECT

public:
	static constexpr int kMaxQueue = 32;
	static constexpr int kMaxPerRule = 3;
	static constexpr int kAuditCapacity = 300;
	static constexpr int kRunTimeoutMs = 120000;
	static constexpr int kTwitchTimeoutMs = 15000;
	static constexpr int kMaxAuditFileBytes = 512 * 1024;

	AutomationEngine(Studio *studio, events::EventBus *bus, alerts::AlertEngine *alerts,
			 twitch::TwitchBroker *broker, RewardsService *rewards, QObject *parent = nullptr);
	~AutomationEngine() override;
	static AutomationEngine *instance();

	// --- rules ---
	QVector<Rule> rules() const { return m_rules; }
	std::optional<Rule> rule(const QString &id) const;
	// Validates the shape (and that no other rule uses the same command);
	// saves the rules file. A new rule gets an id.
	bool saveRule(Rule rule, QString *why);
	bool removeRule(const QString &id);
	bool setRuleEnabled(const QString &id, bool enabled, QString *why);
	// Adds a starter template, disabled. Returns its id.
	QString addStarter(const QString &key);
	QString loadProblem() const { return m_loadProblem; }
	bool readOnly() const { return m_readOnly; } // file from a newer version

	// What exists now (scenes, sources, alerts, rewards) and what a rule lacks.
	Environment environment() const;
	QStringList problems(const Rule &rule) const;

	// --- mode ---
	Mode mode() const { return m_mode; }
	void setMode(Mode mode); // Off or DryRun; Armed only through arm()
	// The owner confirmed in the page. Refuses when the rules file is read-only.
	bool arm(QString *why);
	void disarm(); // back to dry run; cancels what is queued and running

	// --- running ---
	// Run test: a TEST event for the rule's trigger. Off or Dry run: traced
	// only. Armed: local actions run, Twitch actions are not sent.
	bool runTest(const QString &ruleId, QString *why);
	void cancelAll();
	int queuedCount() const { return int(m_queue.size()); }
	bool running() const { return m_current != nullptr; }
	QString currentRuleName() const;
	quint64 droppedCount() const { return m_dropped; }

	QVector<AuditEntry> audit() const;
	void clearAudit();
	QString auditFile() const;

	// --- QA ---
	// Records bot messages instead of sending them (marked fixture in the log).
	void qaUseOutlet(std::unique_ptr<TwitchOutlet> outlet);
	bool usingFixture() const;
	// Processes an event as if it came live from Twitch; only with a fixture outlet.
	void qaProcessLive(events::BusEvent event);
	void qaReload(); // reads the rules file again, as at start-up

signals:
	void rulesChanged();
	void modeChanged();
	void auditChanged();
	void queueChanged();

private:
	struct Run {
		quint64 token = 0;
		Rule rule;
		events::BusEvent event;
		bool test = false;
		bool dry = false;
		int next = 0;
		bool failed = false;
		AuditEntry entry;
		QElapsedTimer clock;
	};

	void load();
	void save();
	void onBus(const events::BusEvent &event);
	void consider(const events::BusEvent &event, bool live);
	bool matches(const Rule &rule, const events::BusEvent &event, QString *skip) const;
	QString eventKey(const Rule &rule, const events::BusEvent &event) const;
	void enqueue(const Rule &rule, const events::BusEvent &event, bool dry);
	void pump();
	void step();
	void finish(const QString &outcome, const QString &note);
	void execute(const Action &action);
	void afterAsync(quint64 token, int delayMs);
	QStringList runtimeProblems(const Rule &rule, bool test) const;
	AuditEntry startEntry(const Rule &rule, const events::BusEvent &event, bool dry) const;
	void record(AuditEntry entry);
	void appendAuditFile(const AuditEntry &entry);
	void loadAuditTail();
	TemplateValues valuesFor(const Run &run) const;

	Studio *m_studio;
	QPointer<alerts::AlertEngine> m_alerts;
	QPointer<twitch::TwitchBroker> m_broker;
	QPointer<RewardsService> m_rewards;
	std::unique_ptr<TwitchOutlet> m_outlet;

	QVector<Rule> m_rules;
	Mode m_mode = Mode::DryRun;
	bool m_readOnly = false;
	QString m_loadProblem;

	std::deque<std::unique_ptr<Run>> m_queue;
	std::unique_ptr<Run> m_current;
	quint64 m_nextToken = 1;
	bool m_inAction = false;
	quint64 m_dropped = 0;
	quint64 m_testSerial = 0;

	QHash<QString, qint64> m_lastRun;   // "l:"/"t:" + rule id -> ms since epoch
	QHash<QString, qint64> m_lastUser;  // "l:"/"t:" + rule id + ":" + user id
	QHash<QString, int> m_seen;         // de-duplication keys
	std::deque<QString> m_seenOrder;
	QSet<QString> m_recentReplies;      // our own replies, ignored as commands

	std::deque<AuditEntry> m_audit; // newest first
	quint64 m_nextAudit = 1;
};

} // namespace spindle::automation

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
#include "core/AsyncFileAppender.hpp"
#include "events/EventBus.hpp"
#include "twitch/TwitchApi.hpp"

#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QTimer>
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
	// Per-viewer cooldown clocks kept at most; past it, expired clocks go
	// first, then the oldest ones.
	static constexpr int kUserCooldownCapacity = 5000;

	AutomationEngine(Studio *studio, events::EventBus *bus, alerts::AlertEngine *alerts,
			 twitch::TwitchBroker *broker, RewardsService *rewards, QObject *parent = nullptr);
	~AutomationEngine() override;
	static AutomationEngine *instance();

	// --- rules ---
	QVector<Rule> rules() const { return m_rules; }
	std::optional<Rule> rule(const QString &id) const;
	// Validates the shape (and that no other rule uses the same command);
	// saves the rules file. A new rule gets an id (savedId returns it).
	bool saveRule(Rule rule, QString *why, QString *savedId = nullptr);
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
	// Trace: a TEST event for a rule as given (saved or not, for example the
	// flow editor's unsaved draft), always as a dry run: nothing happens on
	// stream or on Twitch, even when automation is armed. The steps it would
	// take are recorded in the Log under the rule's id.
	bool traceRule(const Rule &rule, QString *why);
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
	int qaUserCooldownCount() const { return int(m_lastUser.size()); }
	// Writes pending log lines and reads the log file back, as at start-up.
	void qaReloadAudit();
	int qaTemporaryCount() const { return int(m_tempVisibility.size()); }
	// Per-viewer cooldown clocks "l:<rule>:<tag>-<i>", the newest at newestMs
	// and each earlier one stepMs before it.
	void qaSeedUserCooldowns(const QString &ruleId, const QString &tag, int count, qint64 newestMs, qint64 stepMs);
	bool qaHasUserCooldown(const QString &key) const { return m_lastUser.contains(key); }
	void qaClearUserCooldowns() { m_lastUser.clear(); }
	// An entry for the automation log, as a run would record it.
	void qaRecord(AuditEntry entry) { record(std::move(entry)); }
	// The audit file's writer: paused as a stalled disk would be, and its drops.
	void qaPauseAuditWriter(bool paused) { m_auditWriter.pauseForTesting(paused); }
	quint64 qaAuditDropped() const { return m_auditWriter.dropped(); }
	// Entries lost, not counting loss reports that were dropped themselves.
	quint64 qaAuditEntriesLost() const { return m_auditWriter.dropped() - m_auditNoticeDrops; }

	// Puts every source a rule showed or hid "for N seconds" back now (unless
	// the streamer changed it since). Called before the collection is saved
	// for a switch or for shutdown, so a temporary state is never saved.
	void revertTemporaryVisibility(const char *why);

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
		// The cooldown clocks this run started, and what they read before, so
		// a run that never gets to act gives its cooldown back.
		QString runKey;
		QString userKey;
		qint64 startedAt = 0;
		qint64 previousRun = 0;
		qint64 previousUser = 0;
		QString preface; // put before the log note (a trace of unsaved changes)
	};

	void load();
	void save();
	void onBus(const events::BusEvent &event);
	void consider(const events::BusEvent &event, bool live);
	bool matches(const Rule &rule, const events::BusEvent &event, QString *skip) const;
	QString eventKey(const Rule &rule, const events::BusEvent &event) const;
	// Returns the queued run, or nullptr when the queue refused it (recorded
	// as dropped).
	Run *enqueue(const Rule &rule, const events::BusEvent &event, bool dry);
	void refundCooldown(const Run &run);
	void pruneUserCooldowns(qint64 now);
	bool testRun(const Rule &rule, bool traceOnly, const QString &preface, QString *why);
	void pump();
	void step();
	void finish(const QString &outcome, const QString &note);
	void execute(const Action &action);
	void afterAsync(quint64 token, int delayMs);
	QStringList runtimeProblems(const Rule &rule, bool test) const;
	AuditEntry startEntry(const Rule &rule, const events::BusEvent &event, bool dry) const;
	void record(AuditEntry entry);
	void appendAuditFile(const AuditEntry &entry);
	// Lines the writer had to drop (a stalled disk) are reported in the file
	// itself, so after a restart the log shows the gap instead of silently
	// holding fewer entries.
	void reportAuditLoss();
	void writeDirtyAudit();
	void loadAuditTail();
	TemplateValues valuesFor(const Run &run) const;

	// A source shown or hidden "for N seconds": what to put back, and when.
	struct TempVisibility {
		QString scene;
		qint64 item = 0;
		bool restoreTo = false; // before the first of overlapping changes
		bool applied = false;   // what the rule set
		qint64 deadline = 0;    // ms since epoch
	};
	static QString tempKey(const QString &scene, qint64 item);
	void restoreDueVisibility();
	void restoreOne(const TempVisibility &t, const char *why);
	void armTempTimer();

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

	QHash<QString, TempVisibility> m_tempVisibility; // scene uuid + ":" + item id
	QTimer m_tempTimer;

	std::deque<AuditEntry> m_audit; // newest first
	quint64 m_nextAudit = 1;
	// The newest entry's repeat count changed since it was written; written
	// again (same id) within 2 s, so the count survives a restart.
	quint64 m_auditDirtyId = 0;
	QTimer m_auditDirtyTimer;
	quint64 m_auditLossReported = 0; // writer drops already reported in the file
	quint64 m_auditNoticeDrops = 0;  // loss reports that were dropped themselves
	QTimer m_auditLossTimer;         // reports a loss once the writer catches up
	AsyncFileAppender m_auditWriter{"spindle-automation-log"};
};

} // namespace spindle::automation

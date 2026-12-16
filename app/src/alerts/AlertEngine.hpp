// SPDX-License-Identifier: GPL-2.0-or-later
//
// Studio alerts: plays the owner's alert clips for channel events.
//
// One path: alerts react to the event bus only (the one EventSub connection),
// so an event plays one alert. The bus already separates a gift bomb's gift
// event from its recipients' subscribe events; alerts take the gift event
// only. Follows are played once per user per session.
//
// Where alerts appear: a scene in the collection ("Studio alerts") holding a
// picture, a sound and a caption layer. The owner nests that scene in the
// scenes that should show alerts (one source, reused everywhere). Nothing
// plays while that scene is not part of the program output: alerts wait
// (up to holdSeconds) and play when it returns.
//
// Private auditions use a separate private stage (AlertsPage) and the same
// cue builder, so what is auditioned is what would play. Test alerts reach
// the program only through playTestOnProgram(), which the UI confirms first.
// Test events from the bus never play on program.
//
// One alert system: when the collection has an imported Twitch Alerts
// browser source, it stays in charge until the owner switches to Studio
// alerts, which hides it (recorded, restorable) so alerts never play twice.
//
// Storms: the queue holds at most kMaxPending alerts and drops the oldest
// with a counter; a burst of follows is merged into one alert ("Name and 12
// others"). Every alert has a hard time limit.
//
// Settings live in <config>/creator/alerts.json (schema 1). Media files are
// referenced where they are and never copied. Files are read on a worker
// thread only (pack folder scans and header checks); the UI thread works
// from the results.
//
// Start: an alert's files are checked, its cue is loaded into the hidden
// layers, and it plays when the stage reports ready (both clips open, first
// frames decoded), polled every 15 ms and limited to 4 s, after which it
// fails with that reason instead of playing late.
#pragma once

#include "alerts/AlertPack.hpp"
#include "engine/EngineTypes.hpp"
#include "events/EventBus.hpp"

#include <QColor>
#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QSize>
#include <QThreadPool>
#include <QTimer>
#include <QVector>

#include <atomic>
#include <deque>
#include <functional>
#include <memory>

namespace spindle {
class Studio;
}
namespace spindle::engine {
class AlertStage;
}

namespace spindle::alerts {

// Alert kinds Studio plays, in menu order.
QStringList alertKindKeys(); // follow, sub, resub, gift, bits, raid
QString alertKindLabel(const QString &key);
QString kindKeyFor(events::Kind kind); // "" when the kind does not alert

struct KindRule {
	QString key;
	bool enabled = true;
	QString video;       // absolute path; empty = not mapped
	QString audio;       // absolute path; empty = the clip's own sound
	int volume = 80;     // percent
	int minAmount = 0;   // bits, gifted subs or raid viewers needed (0 = any)
	QString caption;     // template; empty = no caption
	int maxSeconds = 0;  // 0 = play the whole clip
};

struct AlertLayout {
	int anchor = 1;            // 0..8, rows top to bottom (1 = top centre)
	int marginPct = 4;         // of the canvas height
	int scalePct = 100;        // 100 = the clip's own size on a 1080p canvas
	bool caption = true;
	QString font = QStringLiteral("Segoe UI");
	int fontSize = 44;         // px on a 1080p canvas
	bool bold = true;
	QColor color = QColor(0xFF, 0xFF, 0xFF);
	QColor outline = QColor(0x2A, 0x07, 0x10);
	int outlineSize = 6;
	int captionOffsetPct = -8; // caption top relative to the clip's bottom edge, % of the clip height
};

enum class AlertStatus { Pending, Playing, Played, Skipped, Missed, Failed, Cleared };
QString statusLabel(AlertStatus s);

struct AlertItem {
	quint64 id = 0;
	QString kind;        // kind key
	bool test = false;   // a test alert (labelled TEST)
	bool replay = false;
	QString name;        // display name (cleaned)
	int amount = 0;      // bits, months, gifted subs, raid viewers
	QString tier;
	int others = 0;      // merged follows
	QDateTime received;  // UTC
	QDateTime started;
	AlertStatus status = AlertStatus::Pending;
	QString note;        // why it was skipped, missed or failed
	QString caption;     // resolved caption
};

// Layout math, pure (canvas and clip sizes in pixels).
struct Placement {
	engine::ItemTransform video;
	engine::ItemTransform caption;
	int captionPx = 0; // font size in canvas pixels
};
Placement place(const AlertLayout &layout, QSize canvas, QSize clip);
// Caption from a template: {name} {amount} {bits} {subs} {months} {viewers} {tier}.
QString renderCaption(const QString &tmpl, const AlertItem &item);
// A display name made safe to show: no control, bidi or zero-width characters, at most 25 characters.
QString cleanName(const QString &name);
QString defaultCaption(const QString &kindKey);

// The imported Twitch Alerts browser source (found by its host; the page's
// address is never shown or logged).
struct TwitchAlertsSource {
	QString sourceUuid;
	QString name;
	QStringList visibleScenes;
	bool heldForReview = false; // imported web page not yet allowed by the owner
};

struct PackSummary {
	QString name;
	QString folder;
	int mapped = 0;
	int transparent = 0;
	int checking = 0;     // clips whose files are still being read
	QStringList problems; // plain text, one per issue
};

class AlertEngine final : public QObject {
	Q_OBJECT

public:
	static constexpr int kMaxPending = 50;
	static constexpr int kMaxHistory = 100;

	AlertEngine(Studio *studio, events::EventBus *bus, QObject *parent = nullptr);
	~AlertEngine() override;
	static AlertEngine *instance();
	Studio *studio() const { return m_studio; }

	// --- pack and rules ---
	// Reads the folder and checks its files on a worker thread, then applies
	// the pack here and calls done (unless context is gone by then).
	void usePack(const QString &folder, QObject *context, std::function<void(bool ok, const QString &error)> done);
	bool packBusy() const { return m_packBusy; }
	// QA only: the same, on the calling thread.
	bool qaUsePackNow(const QString &folder, QString *error);
	QString packFolder() const { return m_packFolder; }
	QString packName() const { return m_packName; }
	PackSummary packSummary() const;
	QVector<KindRule> rules() const;
	KindRule rule(const QString &key) const;
	void setRule(const KindRule &rule);
	AlertLayout layout() const { return m_layout; }
	void setLayout(const AlertLayout &layout);
	int masterVolume() const { return m_masterVolume; }
	void setMasterVolume(int percent);
	int gapMs() const { return m_gapMs; }
	int holdSeconds() const { return m_holdSeconds; }
	void setHoldSeconds(int seconds);
	// Cached probe of a mapped file. Never reads the disk: a file not checked
	// yet reports checking=true and is read on a worker thread (changed()
	// follows). Files are checked again, against their size and time, before
	// each alert and audition, and at most every few seconds while the
	// Alerts page asks for the summary.
	MediaInfo media(const QString &file) const;
	// Checks an alert's files on the worker thread, then calls done here
	// (unless context is gone). Auditions and the queue call it before load.
	void prepareMedia(const AlertItem &item, QObject *context, std::function<void()> done);

	// The cue for an alert, shared by auditions and the program.
	engine::AlertCue cueFor(const AlertItem &item, QString *error) const;
	AlertItem testItem(const QString &kindKey) const;
	QSize canvasSize() const;

	// --- on stream ---
	bool enabled() const { return m_enabled; }
	// Turning on refuses while Twitch Alerts is in charge (see useStudioAlerts).
	bool setEnabled(bool on, QString *error);
	QVector<TwitchAlertsSource> twitchAlerts() const { return m_twitch; }
	bool twitchAlertsVisible() const;    // in some scene, visible
	bool twitchAlertsHiddenByStudio() const;
	// Hides the Twitch Alerts source in every scene (recorded) and turns Studio alerts on.
	bool useStudioAlerts(QString *error);
	// Shows Twitch Alerts again where Studio hid it and turns Studio alerts off.
	bool restoreTwitchAlerts(QString *error);

	// The alert scene of the current collection.
	QString alertSceneUuid() const;
	bool alertSceneReady() const; // exists with its three layers
	bool createAlertScene(QString *error); // creates or repairs
	bool addAlertsToScene(const QString &sceneUuid, QString *error);
	QStringList scenesWithAlerts() const; // scene names
	bool alertsOnProgram() const;
	bool monitorProgramSound() const { return m_monitorProgram; }
	void setMonitorProgramSound(bool on);

	// --- queue ---
	QVector<AlertItem> pending() const;
	QVector<AlertItem> history() const;
	bool hasCurrent() const { return m_current.id != 0; }
	AlertItem current() const { return m_current; }
	qint64 currentElapsedMs() const;
	qint64 currentLimitMs() const { return m_limitMs; }
	bool paused() const { return m_paused; }
	void setPaused(bool paused);
	void skip();
	void clearPending();
	bool replay(quint64 historyId, QString *error);
	// Plays a TEST alert on the program (the UI confirms first). It goes to the front of the queue.
	bool playTestOnProgram(const QString &kindKey, QString *error);
	// An automation rule's "play an alert" action: queued like a channel
	// event (not at the front), with the given name and amount. Refuses when
	// Studio alerts are off, Twitch Alerts is in charge or the kind has no clip.
	bool playFromRule(const QString &kindKey, const QString &name, int amount, bool test, QString *error);
	// Why an alert of this kind cannot be played again now ("" when it can):
	// Studio alerts off, Twitch Alerts in charge, no alert scene, no clip.
	QString replayBlocker(const QString &kindKey) const;
	// Plays a channel event from the Activity list again on the program,
	// marked as a replay (and TEST when the event was a test). Queued like a
	// channel event; nothing is sent to Twitch.
	bool replayActivity(const QString &kindKey, const QString &name, int amount, const QString &tier, bool test,
			    QString *error);
	// Media state of the on-stream stage (the alert that is playing).
	engine::AlertPlayback stagePlayback() const;
	quint64 droppedCount() const { return m_dropped; }
	quint64 mergedCount() const { return m_merged; }
	quint64 ignoredCount() const { return m_ignored; }

	// The last program alert's wait from load() to ready(), in ms (-1 before the first).
	qint64 lastReadyMs() const { return m_lastReadyMs; }

	// QA: runs a bus event through the same intake as a live one, marked TEST.
	void qaIntake(const events::BusEvent &event);
	void qaSetHoldSeconds(int seconds) { m_holdSeconds = seconds; }

signals:
	void changed();      // settings, pack, scene or Twitch Alerts state
	void queueChanged(); // pending, current or history

private:
	void onBus(const events::BusEvent &event);
	void intake(const events::BusEvent &event, bool test);
	void enqueue(AlertItem item, bool front);
	void tick();
	void startNext();
	void finish(AlertStatus status, const QString &note);
	void toHistory(AlertItem item);
	void bindStage();
	void scheduleScan();
	void scan();
	void loadPrefs();
	void savePrefs();
	QJsonObject sceneRecord() const;
	void setSceneRecord(const QJsonObject &record);
	void applyProgramMonitoring();

	// Worker-thread file checks (no Qt objects, no engine calls).
	struct CheckedFile {
		QString path;
		qint64 stamp = -1;      // size ^ modification time; -1 when missing
		bool unchanged = false; // the cached result still holds
		MediaInfo info;
	};
	using Checked = QVector<CheckedFile>;
	struct PackLoad {
		PackScan scan;
		Checked checked;
	};
	static Checked checkFiles(const QVector<QPair<QString, qint64>> &known, const std::atomic_bool *cancel);
	static PackLoad loadPack(const QString &folder, const std::atomic_bool *cancel);
	bool applyPack(const PackLoad &load, QString *error);
	void checkInBackground(const QStringList &files, std::function<void()> done = {});
	void applyChecked(const Checked &checked);
	QStringList mediaFilesFor(const AlertItem &item) const;
	QStringList mappedFiles() const;

	Studio *m_studio = nullptr;
	events::EventBus *m_bus = nullptr;

	QString m_packFolder;
	QString m_packName;
	QHash<QString, KindRule> m_rules;
	AlertLayout m_layout;
	int m_masterVolume = 100;
	int m_gapMs = 800;
	int m_holdSeconds = 120;
	bool m_enabled = false;
	bool m_monitorProgram = false;
	QJsonObject m_sceneRecords;  // collection -> {scene, video, audio, caption}
	QJsonObject m_twitchRecords; // collection -> [hide records]
	QHash<QString, QPair<qint64, MediaInfo>> m_mediaCache; // touched on this thread only
	QSet<QString> m_checking;                              // files with a check in flight
	mutable QElapsedTimer m_lastRecheck; // throttles the recheck packSummary() asks for
	QThreadPool m_io; // one thread: pack reads and file checks
	std::shared_ptr<std::atomic_bool> m_cancel = std::make_shared<std::atomic_bool>(false);
	bool m_packBusy = false;

	QVector<TwitchAlertsSource> m_twitch;
	QTimer m_scanTimer;

	std::unique_ptr<engine::AlertStage> m_stage;
	std::deque<AlertItem> m_pending;
	std::deque<AlertItem> m_history;
	AlertItem m_current;
	quint64 m_loadedId = 0;
	quint64 m_preparingId = 0; // files being checked for this alert
	quint64 m_prepareGeneration = 0; // which check owns m_preparingId
	QElapsedTimer m_prepareClock; // since the current check started
	quint64 m_preparedId = 0;  // files checked for this alert
	qint64 m_lastReadyMs = -1;
	QElapsedTimer m_loadedAt;
	QElapsedTimer m_playClock;
	qint64 m_limitMs = 0;
	bool m_sawPlaying = false;
	QElapsedTimer m_gapClock;
	bool m_paused = false;
	QTimer m_tick;
	quint64 m_nextId = 1;
	quint64 m_dropped = 0;
	quint64 m_merged = 0;
	quint64 m_ignored = 0;
	QSet<QString> m_followed; // user ids that already had a follow alert this session
	std::deque<QString> m_followedOrder;
	QSet<QString> m_gifts; // community gift ids already queued
	std::deque<QString> m_giftsOrder;
};

} // namespace spindle::alerts

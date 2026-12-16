// SPDX-License-Identifier: GPL-2.0-or-later
//
// SpindleQueue: a strictly read-only view of Spindle's song-request queue.
//
// Spindle (the separate request-bot app) is the only owner of the queue and
// the only handler of chat commands (!song, !np, !sr, !request, !queue,
// !unrequest, !remove). Spindle Studio is not a second request bot and never
// writes the queue. Playing a request next, skipping and removing are done in
// Spindle.
//
// Database: %LOCALAPPDATA%\Spindle\requests.db (SQLite in WAL mode), table
// song_requests, as created by Spindle's queue_store.py. It is opened with
// SQLITE_OPEN_READONLY | SQLITE_OPEN_URI ("file:<path>?mode=ro"), then
// PRAGMA query_only=ON and a busy timeout. Only SELECT statements and
// read-only PRAGMAs (data_version, user_version, table_info) ever run: no
// schema change, no journal-mode change, no checkpoint. PRAGMA data_version
// is checked every 2 s and rows are re-read only when it changes. Every read
// runs on a worker thread; results arrive on the Qt main thread.
//
// Schema versions (PRAGMA user_version) read: 0 (Spindle 0.7.0 and earlier,
// which never set it) and 2 (the provider layout of Spindle's 0.8
// development line). Version 1 named two different layouts in Spindle's own
// history, so it is reported as unsupported, like any other number.
//
// "Spindle running" is detected without contacting Spindle: Spindle's
// single-instance named pipe (\\.\pipe\Vatari.Spindle.instance, a Qt
// QLocalServer) is probed with WaitNamedPipeW, which never connects to it.
#pragma once

#include <QDateTime>
#include <QMap>
#include <QMetaType>
#include <QObject>
#include <QString>
#include <QThread>
#include <QSet>
#include <QVector>

struct sqlite3; // winsqlite3.h: typedef struct sqlite3 sqlite3;
class QTimer;

namespace spindle::music {

inline constexpr int kSpindleQueuePollMs = 2000;
inline constexpr const char *kSpindleInstancePipe = "Vatari.Spindle.instance";

// One row of song_requests, with the exact stored values. Columns a given
// database does not have keep the defaults Spindle itself uses for them.
struct SpindleRequest {
	enum class State { InLine, Placing, Confirming, NeedsLook, InAppleMusic, Accepted, Played, Removed, Unknown };

	// Base columns (every Spindle version).
	qint64 id = 0;
	QString title;
	QString artist;
	QString album;
	qint64 durationMs = 0;
	QString trackId;
	QString url;
	QString viewerId;   // "local" = added by the streamer inside Spindle
	QString viewerName; // the requester's Twitch display name as stored
	QString status;     // pending | verifying | queued | played | removed
	QString createdAtRaw;
	QDateTime createdAt; // UTC; invalid when the stored text does not parse

	// Added in place by Spindle 0.7.0 (defaults '' / 0 when absent).
	QString explicitness; // Apple catalog trackExplicitness: explicit | cleaned | notExplicit | ''
	bool cleanRequested = false; // the requester asked for the clean version
	QString deliveryPhase;       // '' | claimed | add_in_flight | verified | quarantined | set_aside
	QString lastReason;          // Spindle's latest reason for this request
	QString updatedAtRaw;

	// Schema 2 only (defaults otherwise).
	QString provider = QStringLiteral("apple_music");
	QString deliveryOutcome; // confirmed | accepted | uncertain | not_sent | rejected | unavailable | ''
	int attempts = 0;
	int checks = 0;

	int position = 0; // 1-based place among the active requests, in Spindle's order (id ascending)

	// Presentation, mirroring Spindle's own read-only mapping
	// (spindle/gui/data.py) for everything the database alone can tell.
	// Wording that depends on Spindle's settings (background delivery,
	// game-safe mode) is not guessed.
	State state() const;
	QString stateLabel() const;  // short, for a chip
	QString stateDetail() const; // one sentence, plus Spindle's last reason when it has one
	bool isLocal() const { return viewerId == QLatin1String("local"); }
	QString requesterDisplay() const; // "@name", "You, in Spindle" or ""
	bool isExplicit() const { return explicitness == QLatin1String("explicit"); }
	bool isCleanVersion() const { return explicitness == QLatin1String("cleaned"); }
	bool isActive() const;
	QString providerName() const;
	// There is no "play next" column: Spindle places requests with Apple
	// Music's Play Next and records delivery_phase 'verified' once it has
	// seen the song in Playing Next. True for exactly those rows.
	bool confirmedInPlayingNext() const;
};

// A music service's name as Spindle shows it (providers/session.py
// display_name()): "apple_music" is "Apple Music", "fake_player" "Fake Player".
QString providerDisplayName(const QString &providerId);

struct SpindleQueueSnapshot {
	enum class Status {
		NotInstalled,       // no database file at the path
		Unavailable,        // the file exists but cannot be read right now (reason says why)
		Ok,                 // rows were read
		UnsupportedVersion, // user_version (or the table layout) is not one Spindle Studio reads
	};

	Status status = Status::NotInstalled;
	QString reason;       // why it is not Ok, or a note while Ok (for example a stale read)
	int userVersion = -1; // PRAGMA user_version, when it could be read
	bool spindleRunning = false;
	QString databasePath;

	QVector<SpindleRequest> active; // pending, verifying, queued: Spindle's order (id ascending)
	QVector<SpindleRequest> recent; // played and removed, newest first (at most 20)
	QMap<QString, int> statusCounts; // every row, by stored status
	int needsLook = 0;               // active rows Spindle flags for the streamer

	QDateTime lastUpdated; // local time the rows were last read
	QDateTime lastChecked; // local time data_version was last checked
	qint64 dataVersion = -1;
	bool stale = false; // the last check failed briefly; rows are from lastUpdated
};

// Probes \\.\pipe\<name> with WaitNamedPipeW (1 ms). Never opens or connects
// to the pipe, so the server sees nothing.
bool namedPipeExists(const QString &name);

// The synchronous core: one read-only SQLite connection, used from a single
// thread at a time (the queue's worker thread, or the self-test).
class SpindleDbReader {
public:
	explicit SpindleDbReader(const QString &path = QString());
	~SpindleDbReader();
	SpindleDbReader(const SpindleDbReader &) = delete;
	SpindleDbReader &operator=(const SpindleDbReader &) = delete;

	void setPath(const QString &path);
	QString path() const { return m_path; }

	// Checks data_version and re-reads the rows when it changed (or when
	// `force`). Returns true when state() changed in a way a view must show.
	bool poll(bool force = false);
	const SpindleQueueSnapshot &state() const { return m_state; }
	void close(); // releases the file handles; the next poll reopens

	bool isOpen() const { return m_db != nullptr; }
	// SQLite's own view: the connection is read-only and query_only is on.
	bool connectionReadOnly() const;
	int fullReads() const { return m_fullReads; } // how often rows were (re)read

private:
	bool open(QString *reason, int *code);
	bool readAll(QString *reason, int *code);
	void fail(int code, const QString &message);
	void setStatus(SpindleQueueSnapshot::Status status, const QString &reason);

	QString m_path;
	sqlite3 *m_db = nullptr;
	SpindleQueueSnapshot m_state;
	bool m_needRead = true; // data_version is per connection: a new connection always re-reads
	int m_transientFailures = 0;
	int m_fullReads = 0;
	QString m_loggedReason;
};

// Lives on SpindleQueue's worker thread.
class SpindleQueueWorker final : public QObject {
	Q_OBJECT

public:
	explicit SpindleQueueWorker(const QString &path);

	void startPolling();
	void stopPolling();
	void setPath(const QString &path);
	void pollNow(bool force);

signals:
	void snapshotReady(const spindle::music::SpindleQueueSnapshot &snapshot);

private:
	SpindleDbReader m_reader;
	QTimer *m_timer;
	bool m_running = false;
	bool m_sent = false;
};

class SpindleQueue final : public QObject {
	Q_OBJECT

public:
	// Reads Spindle's database at its default location.
	explicit SpindleQueue(QObject *parent = nullptr);
	// Reads the database at `databasePath` (QA fixtures). Empty = default.
	explicit SpindleQueue(const QString &databasePath, QObject *parent = nullptr);
	~SpindleQueue() override;

	// %LOCALAPPDATA%\Spindle\requests.db, the same rule Spindle uses
	// (spindle/settings.py data_dir()).
	static QString defaultDatabasePath();
	QString databasePath() const { return m_path; }
	void setDatabasePath(const QString &path); // empty = default

	// Pages turn polling on while they are visible and off when hidden. Off
	// also closes the database connection.
	void setPollingEnabled(bool enabled);
	bool pollingEnabled() const { return m_polling; }
	// Shared demand from visible views (Music page, Broadcast dock): polls
	// while at least one wants it. One reader, never two.
	void setWanted(const void *viewer, bool wanted);
	void refreshNow(); // forces a re-read on the worker thread

	const SpindleQueueSnapshot &snapshot() const { return m_snapshot; }
	SpindleQueueSnapshot::Status status() const { return m_snapshot.status; }
	QString statusReason() const { return m_snapshot.reason; }
	bool spindleRunning() const { return m_snapshot.spindleRunning; }
	const QVector<SpindleRequest> &requests() const { return m_snapshot.active; }
	const QVector<SpindleRequest> &recent() const { return m_snapshot.recent; }
	QMap<QString, int> statusCounts() const { return m_snapshot.statusCounts; }
	QDateTime lastUpdated() const { return m_snapshot.lastUpdated; }

signals:
	void changed();

private:
	void init();

	QString m_path;
	QThread m_thread;
	SpindleQueueWorker *m_worker = nullptr;
	SpindleQueueSnapshot m_snapshot;
	bool m_polling = false;
	QSet<const void *> m_viewers;
};

} // namespace spindle::music

Q_DECLARE_METATYPE(spindle::music::SpindleQueueSnapshot)

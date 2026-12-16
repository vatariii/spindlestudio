// SPDX-License-Identifier: GPL-2.0-or-later
#include "music/MusicSelfTest.hpp"

#include "music/GsmtcReader.hpp"
#include "music/NowPlayingTypes.hpp"
#include "music/SpindleControl.hpp"
#include "music/SpindleQueue.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QTimeZone>
#include <QTimer>
#include <QUuid>

#include <Windows.h>
#include <winsqlite/winsqlite3.h>

#include <string>
#include <vector>

#pragma comment(lib, "winsqlite3")

namespace spindle::music {

namespace {

using Status = SpindleQueueSnapshot::Status;
using State = SpindleRequest::State;

// Spindle's own statements (spindle/queue_store.py), word for word.
const char *const kCreateTable = R"(CREATE TABLE IF NOT EXISTS song_requests (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    title TEXT NOT NULL, artist TEXT NOT NULL, album TEXT NOT NULL,
    duration_ms INTEGER NOT NULL, track_id TEXT NOT NULL, url TEXT NOT NULL,
    viewer_id TEXT NOT NULL, viewer_name TEXT NOT NULL,
    status TEXT NOT NULL DEFAULT 'pending', created_at TEXT NOT NULL
))";

// Spindle 0.7.0 _ADDED_COLUMNS.
const char *const kAddedColumns[] = {
	"ALTER TABLE song_requests ADD COLUMN explicitness TEXT NOT NULL DEFAULT ''",
	"ALTER TABLE song_requests ADD COLUMN clean_requested INTEGER NOT NULL DEFAULT 0",
	"ALTER TABLE song_requests ADD COLUMN delivery_phase TEXT NOT NULL DEFAULT ''",
	"ALTER TABLE song_requests ADD COLUMN attempt_token TEXT NOT NULL DEFAULT ''",
	"ALTER TABLE song_requests ADD COLUMN before_snapshot TEXT NOT NULL DEFAULT ''",
	"ALTER TABLE song_requests ADD COLUMN delivery_backend TEXT NOT NULL DEFAULT ''",
	"ALTER TABLE song_requests ADD COLUMN last_reason TEXT NOT NULL DEFAULT ''",
	"ALTER TABLE song_requests ADD COLUMN updated_at TEXT NOT NULL DEFAULT ''",
};

// Schema 2 (_V1_COLUMNS and _V1_INDEXES of the 0.8 development line).
const char *const kSchema2[] = {
	"ALTER TABLE song_requests ADD COLUMN provider TEXT NOT NULL DEFAULT 'apple_music'",
	"ALTER TABLE song_requests ADD COLUMN delivery_outcome TEXT NOT NULL DEFAULT ''",
	"ALTER TABLE song_requests ADD COLUMN observation TEXT NOT NULL DEFAULT ''",
	"ALTER TABLE song_requests ADD COLUMN attempts INTEGER NOT NULL DEFAULT 0",
	"ALTER TABLE song_requests ADD COLUMN attempt_started_at TEXT NOT NULL DEFAULT ''",
	"ALTER TABLE song_requests ADD COLUMN checks INTEGER NOT NULL DEFAULT 0",
	"ALTER TABLE song_requests ADD COLUMN claim_owner TEXT NOT NULL DEFAULT ''",
	"CREATE INDEX IF NOT EXISTS song_requests_viewer ON song_requests(viewer_id, id)",
	"CREATE INDEX IF NOT EXISTS song_requests_status ON song_requests(status, id)",
	"PRAGMA user_version=2",
};

struct FixtureRow {
	const char *title;
	const char *viewerId;
	const char *viewerName;
	const char *status;
	const char *createdAt;
	const char *explicitness = "";
	int cleanRequested = 0;
	const char *phase = "";
	const char *lastReason = "";
	// Schema 2 only.
	const char *provider = "apple_music";
	const char *outcome = "";
	int attempts = 0;
};

class Checks {
public:
	Checks(QStringList *log, const QString &fixtureDir) : m_log(log), m_dir(fixtureDir) {}

	bool check(bool ok, const QString &name, const QString &detail = QString())
	{
		if (ok) {
			add(QStringLiteral("PASS: ") + name);
		} else {
			++m_failures;
			add(QStringLiteral("FAIL: ") + name +
			    (detail.isEmpty() ? QString() : QStringLiteral(" (") + detail + QLatin1Char(')')));
		}
		return ok;
	}
	void info(const QString &text) { add(QStringLiteral("INFO: ") + text); }
	int failures() const { return m_failures; }

private:
	void add(QString line)
	{
		// Keep the machine's folder names out of the evidence.
		if (!m_dir.isEmpty()) {
			line.replace(QDir::toNativeSeparators(m_dir), QStringLiteral("<fixture>"));
			line.replace(m_dir, QStringLiteral("<fixture>"));
		}
		if (m_log)
			m_log->append(line);
	}

	QStringList *m_log;
	QString m_dir;
	int m_failures = 0;
};

// The read-write connection that plays Spindle's part. Fixture files only.
class FixtureDb {
public:
	explicit FixtureDb(const QString &path)
	{
		const QByteArray file = QDir::toNativeSeparators(path).toUtf8();
		const int rc = sqlite3_open_v2(file.constData(), &m_db,
					       SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX, nullptr);
		if (rc != SQLITE_OK) {
			m_error = m_db ? QString::fromUtf8(sqlite3_errmsg(m_db)) : QString::fromUtf8(sqlite3_errstr(rc));
			close();
			return;
		}
		sqlite3_busy_timeout(m_db, 2000);
	}
	~FixtureDb() { close(); }
	FixtureDb(const FixtureDb &) = delete;
	FixtureDb &operator=(const FixtureDb &) = delete;

	bool ok() const { return m_db != nullptr; }
	QString error() const { return m_error; }

	bool exec(const char *sql)
	{
		if (!m_db)
			return false;
		char *message = nullptr;
		const int rc = sqlite3_exec(m_db, sql, nullptr, nullptr, &message);
		if (rc != SQLITE_OK) {
			m_error = message ? QString::fromUtf8(message) : QString::fromUtf8(sqlite3_errstr(rc));
			sqlite3_free(message);
			return false;
		}
		return true;
	}

	bool createSpindleTable(bool schema2)
	{
		bool ok = exec("PRAGMA journal_mode=WAL") && exec("PRAGMA synchronous=FULL") && exec(kCreateTable);
		for (const char *sql : kAddedColumns)
			ok = ok && exec(sql);
		if (schema2)
			for (const char *sql : kSchema2)
				ok = ok && exec(sql);
		return ok;
	}

	bool insert(const FixtureRow &row, bool schema2, int serial)
	{
		if (!m_db)
			return false;
		const char *sql =
			schema2 ? "INSERT INTO song_requests (title, artist, album, duration_ms, track_id, url, viewer_id, "
				  "viewer_name, status, created_at, explicitness, clean_requested, delivery_phase, "
				  "last_reason, updated_at, provider, delivery_outcome, attempts) "
				  "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14, ?15, ?16, ?17, ?18)"
				: "INSERT INTO song_requests (title, artist, album, duration_ms, track_id, url, viewer_id, "
				  "viewer_name, status, created_at, explicitness, clean_requested, delivery_phase, "
				  "last_reason, updated_at) "
				  "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14, ?15)";
		sqlite3_stmt *stmt = nullptr;
		int rc = sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr);
		if (rc != SQLITE_OK) {
			m_error = QString::fromUtf8(sqlite3_errmsg(m_db));
			return false;
		}
		const QByteArray artist = QByteArrayLiteral("Fake Artist ") + QByteArray::number(serial % 3 + 1);
		const QByteArray trackId = QByteArrayLiteral("fake-track-") + QByteArray::number(serial);
		const QByteArray url = QByteArrayLiteral("fake://track/") + QByteArray::number(serial);
		auto text = [stmt](int index, const char *value) {
			sqlite3_bind_text(stmt, index, value, -1, SQLITE_TRANSIENT);
		};
		text(1, row.title);
		text(2, artist.constData());
		text(3, "Fake Album");
		sqlite3_bind_int64(stmt, 4, 180000 + serial * 1000);
		text(5, trackId.constData());
		text(6, url.constData());
		text(7, row.viewerId);
		text(8, row.viewerName);
		text(9, row.status);
		text(10, row.createdAt);
		text(11, row.explicitness);
		sqlite3_bind_int64(stmt, 12, row.cleanRequested);
		text(13, row.phase);
		text(14, row.lastReason);
		text(15, row.createdAt);
		if (schema2) {
			text(16, row.provider);
			text(17, row.outcome);
			sqlite3_bind_int64(stmt, 18, row.attempts);
		}
		rc = sqlite3_step(stmt);
		if (rc != SQLITE_DONE)
			m_error = QString::fromUtf8(sqlite3_errmsg(m_db));
		sqlite3_finalize(stmt);
		return rc == SQLITE_DONE;
	}

	void close()
	{
		if (m_db) {
			sqlite3_close_v2(m_db);
			m_db = nullptr;
		}
	}

private:
	sqlite3 *m_db = nullptr;
	QString m_error;
};

QByteArray hashFile(const QString &path)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly))
		return QByteArrayLiteral("(absent)");
	QCryptographicHash hash(QCryptographicHash::Sha256);
	if (!hash.addData(&file))
		return QByteArrayLiteral("(unreadable)");
	return hash.result().toHex();
}

struct Fingerprint {
	QByteArray db;
	QByteArray wal;
	QDateTime modified;
	qint64 size = -1;

	bool operator==(const Fingerprint &o) const
	{
		return db == o.db && wal == o.wal && modified == o.modified && size == o.size;
	}
	bool operator!=(const Fingerprint &o) const { return !(*this == o); }
};

Fingerprint fingerprint(const QString &path)
{
	Fingerprint f;
	f.db = hashFile(path);
	f.wal = hashFile(path + QStringLiteral("-wal"));
	const QFileInfo info(path); // a fresh QFileInfo: no cached times
	f.modified = info.lastModified(QTimeZone::UTC);
	f.size = info.size();
	return f;
}

QString statusName(Status status)
{
	switch (status) {
	case Status::NotInstalled:
		return QStringLiteral("NotInstalled");
	case Status::Unavailable:
		return QStringLiteral("Unavailable");
	case Status::Ok:
		return QStringLiteral("Ok");
	case Status::UnsupportedVersion:
		return QStringLiteral("UnsupportedVersion");
	}
	return QStringLiteral("?");
}

QString describe(const SpindleQueueSnapshot &s)
{
	return QStringLiteral("status %1, user_version %2, %3 active, reason: %4")
		.arg(statusName(s.status))
		.arg(s.userVersion)
		.arg(s.active.size())
		.arg(s.reason.isEmpty() ? QStringLiteral("none") : s.reason);
}

// --- pure checks -------------------------------------------------------------

void testSessionChoice(Checks &c)
{
	const std::wstring apple = L"AppleInc.AppleMusicWin_nzyj5cx40ttqa!App";
	const std::wstring spotify = L"Spotify.exe";
	const std::wstring chrome = L"Chrome";
	auto cand = [](const std::wstring &id, bool playing, bool current, bool sticky) {
		GsmtcCandidate k;
		k.appId = id;
		k.playing = playing;
		k.isCurrent = current;
		k.isSticky = sticky;
		return k;
	};
	c.check(GsmtcReader::chooseSession({}) == -1, QStringLiteral("GSMTC: no sessions chooses nothing"));
	c.check(GsmtcReader::chooseSession({cand(chrome, false, true, false), cand(spotify, true, false, false)}) == 1,
		QStringLiteral("GSMTC: a playing session wins over the paused current one"));
	c.check(GsmtcReader::chooseSession({cand(spotify, true, false, false), cand(apple, true, false, false)}) == 1,
		QStringLiteral("GSMTC: Apple Music wins among playing sessions"));
	c.check(GsmtcReader::chooseSession({cand(spotify, true, false, true), cand(apple, true, false, false)}) == 0,
		QStringLiteral("GSMTC: the session shown last stays chosen while it plays"));
	c.check(GsmtcReader::chooseSession({cand(spotify, true, false, false), cand(chrome, true, true, false)}) == 1,
		QStringLiteral("GSMTC: Windows' current session wins among other playing sessions"));
	c.check(GsmtcReader::chooseSession({cand(spotify, false, false, true), cand(chrome, false, true, false)}) == 1,
		QStringLiteral("GSMTC: with nothing playing, Windows' current session wins"));
	c.check(GsmtcReader::chooseSession({cand(chrome, false, false, false), cand(spotify, false, false, true)}) == 1,
		QStringLiteral("GSMTC: with nothing playing and no current session, the last one stays"));
	c.check(GsmtcReader::chooseSession({cand(chrome, false, false, false), cand(apple, false, false, false)}) == 1,
		QStringLiteral("GSMTC: otherwise Apple Music is preferred"));

	c.check(GsmtcReader::isAppleMusic(apple) && !GsmtcReader::isAppleMusic(spotify),
		QStringLiteral("GSMTC: Apple Music is recognised by its AUMID"));
	c.check(GsmtcReader::knownAppName(apple) == L"Apple Music" && GsmtcReader::knownAppName(spotify) == L"Spotify" &&
			GsmtcReader::knownAppName(L"308046B0AF4A39CB") == L"Firefox" &&
			GsmtcReader::knownAppName(L"MSEdge") == L"Microsoft Edge" &&
			GsmtcReader::knownAppName(L"Fake.Player_123!App").empty(),
		QStringLiteral("GSMTC: friendly names for known players"));

	std::wstring artist = L"Fake Artist \u2014 Fake Album";
	std::wstring album;
	GsmtcReader::splitAppleArtistAlbum(&artist, &album);
	c.check(artist == L"Fake Artist" && album == L"Fake Album",
		QStringLiteral("GSMTC: Apple Music's \"Artist - Album\" (em dash) is split when the album is empty"));
	artist = L"Fake Artist \u2013 Fake Album";
	album.clear();
	GsmtcReader::splitAppleArtistAlbum(&artist, &album);
	c.check(artist == L"Fake Artist" && album == L"Fake Album", QStringLiteral("GSMTC: the en dash form splits too"));
	artist = L"Fake Artist \u2014 Fake Album";
	album = L"Real Album";
	GsmtcReader::splitAppleArtistAlbum(&artist, &album);
	c.check(artist == L"Fake Artist \u2014 Fake Album" && album == L"Real Album",
		QStringLiteral("GSMTC: nothing is split when the app reports an album"));
	artist = L"Fake-Artist";
	album.clear();
	GsmtcReader::splitAppleArtistAlbum(&artist, &album);
	c.check(artist == L"Fake-Artist" && album.empty(), QStringLiteral("GSMTC: an unspaced hyphen is not split"));
}

void testProgressClock(Checks &c)
{
	const QDateTime t0(QDate(2026, 12, 13), QTime(21, 0, 0), QTimeZone::UTC);
	NowPlaying np;
	np.available = true;
	np.title = QStringLiteral("Fake Song");
	np.positionMs = 10000;
	np.durationMs = 200000;
	np.positionUpdated = t0;
	np.status = NowPlaying::Playing;
	const bool playing = np.positionAt(t0.addMSecs(1500)) == 11500;
	np.rate = 2.0;
	const bool fast = np.positionAt(t0.addMSecs(1500)) == 13000;
	np.rate = 1.0;
	const bool clamped = np.positionAt(t0.addSecs(3600)) == 200000;
	const bool past = np.positionAt(t0.addSecs(-5)) == 10000;
	np.status = NowPlaying::Paused;
	const bool paused = np.positionAt(t0.addMSecs(1500)) == 10000;
	c.check(playing && fast && clamped && past && paused,
		QStringLiteral("Now playing: progress advances only while playing, at the reported rate, within the track"));
	c.check(playbackStatusText(NowPlaying::Changing) == QStringLiteral("Changing track"),
		QStringLiteral("Now playing: status wording"));
}

void testRequestMapping(Checks &c)
{
	SpindleRequest r;
	r.status = QStringLiteral("queued");
	r.provider = QStringLiteral("apple_music");
	const bool appleQueued = r.state() == State::InAppleMusic && r.stateLabel() == QStringLiteral("In Apple Music");
	r.deliveryPhase = QStringLiteral("verified");
	const bool verified = r.confirmedInPlayingNext() && r.stateLabel() == QStringLiteral("In Playing Next");
	r.provider = QStringLiteral("spotify");
	const bool other = r.state() == State::Accepted && !r.confirmedInPlayingNext() &&
			   r.providerName() == QStringLiteral("Spotify");
	c.check(appleQueued && verified && other,
		QStringLiteral("Spindle mapping: queued rows, Play Next confirmation and other providers"));

	SpindleRequest s;
	s.provider = QStringLiteral("synthetic");
	const bool synthetic = s.providerName() == QStringLiteral("Synthetic test provider");
	s.provider = QStringLiteral("fake_player");
	const bool titled = s.providerName() == QStringLiteral("Fake Player");
	c.check(synthetic && titled, QStringLiteral("Spindle mapping: provider names follow Spindle's display_name()"));

	// Spindle 0.9.0's control snapshot: each item names its own service, and
	// only Apple Music requests can be re-checked; an older owner names none.
	const ControlSnapshot cs = ControlSnapshot::fromJson(QJsonObject{
		{QStringLiteral("revision"), 3},
		{QStringLiteral("provider"), QStringLiteral("Spotify")},
		{QStringLiteral("items"),
		 QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("r1")},
					{QStringLiteral("state"), QStringLiteral("uncertain")},
					{QStringLiteral("provider"), QStringLiteral("apple_music")}},
			    QJsonObject{{QStringLiteral("id"), QStringLiteral("r2")},
					{QStringLiteral("state"), QStringLiteral("uncertain")},
					{QStringLiteral("provider"), QStringLiteral("spotify")}},
			    QJsonObject{{QStringLiteral("id"), QStringLiteral("r3")},
					{QStringLiteral("state"), QStringLiteral("uncertain")}}}}});
	const bool mixed = cs.items.size() == 3 && cs.provider == QStringLiteral("Spotify") &&
			   cs.items[0].providerName() == QStringLiteral("Apple Music") && cs.items[0].canRetry() &&
			   cs.items[1].providerName() == QStringLiteral("Spotify") && !cs.items[1].canRetry() &&
			   cs.items[2].providerName().isEmpty() && cs.items[2].canRetry();
	c.check(mixed, QStringLiteral("Spindle control: each item's own service; re-check offered for Apple Music only"));

	SpindleRequest t;
	t.status = QStringLiteral("verifying");
	t.deliveryPhase = QStringLiteral("quarantined");
	t.lastReason = QStringLiteral("Fake reason.");
	c.check(t.state() == State::NeedsLook && t.stateDetail().endsWith(QStringLiteral("Spindle: Fake reason.")),
		QStringLiteral("Spindle mapping: a quarantined request needs a look and shows Spindle's reason"));
	t.status = QStringLiteral("something_new");
	t.deliveryPhase.clear();
	c.check(t.state() == State::Unknown && t.stateLabel() == QStringLiteral("something_new"),
		QStringLiteral("Spindle mapping: an unknown status is shown as stored"));
}

void testDefaultPath(Checks &c)
{
	// The rule only; the real file is never opened here.
	const QString path = SpindleQueue::defaultDatabasePath();
	const QString root = qEnvironmentVariable("LOCALAPPDATA");
	const bool ok = root.isEmpty() ? path.endsWith(QStringLiteral("/.spindle/requests.db"))
				       : path == QDir::cleanPath(root + QStringLiteral("/Spindle/requests.db"));
	c.check(ok, QStringLiteral("Spindle queue: default path follows Spindle's data_dir() rule"));
}

void testNamedPipe(Checks &c)
{
	const QString name = QStringLiteral("SpindleStudio.selftest.") +
			     QUuid::createUuid().toString(QUuid::WithoutBraces);
	const std::wstring full = L"\\\\.\\pipe\\" + name.toStdWString();
	c.check(!namedPipeExists(name), QStringLiteral("Pipe probe: an absent pipe is reported absent"));
	HANDLE pipe = CreateNamedPipeW(full.c_str(), PIPE_ACCESS_INBOUND,
				       PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 0, 0, 0, nullptr);
	if (pipe == INVALID_HANDLE_VALUE) {
		c.check(false, QStringLiteral("Pipe probe: test pipe created"),
			QStringLiteral("CreateNamedPipeW error %1").arg(GetLastError()));
		return;
	}
	const bool seen = namedPipeExists(name);
	// The probe must not have connected: a client connection would make
	// ConnectNamedPipe report ERROR_PIPE_CONNECTED. Overlapped is not used,
	// so check without blocking via PeekNamedPipe, which succeeds once a
	// client is connected and fails with ERROR_PIPE_LISTENING,
	// ERROR_PIPE_NOT_CONNECTED or (inbound pipes on Windows 11)
	// ERROR_BAD_PIPE while none ever was. A client that connected and left
	// would give ERROR_BROKEN_PIPE or ERROR_NO_DATA instead.
	DWORD avail = 0;
	const BOOL peek = PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr);
	const DWORD peekError = peek ? 0 : GetLastError();
	CloseHandle(pipe);
	c.check(seen, QStringLiteral("Pipe probe: a listening pipe is reported present"));
	c.check(!peek && (peekError == ERROR_PIPE_LISTENING || peekError == ERROR_PIPE_NOT_CONNECTED ||
			  peekError == ERROR_BAD_PIPE),
		QStringLiteral("Pipe probe: the probe never connected to the pipe"),
		QStringLiteral("PeekNamedPipe %1, error %2").arg(peek).arg(peekError));
	c.check(!namedPipeExists(name), QStringLiteral("Pipe probe: a closed pipe is reported absent"));
}

// --- database checks ---------------------------------------------------------

void testQueueReader(Checks &c, const QString &dir)
{
	const QString dbPath = dir + QStringLiteral("/requests.db");
	FixtureDb spindle(dbPath);
	if (!c.check(spindle.ok() && spindle.createSpindleTable(false),
		     QStringLiteral("Fixture: Spindle 0.7.0 table created (WAL)"), spindle.error()))
		return;

	const FixtureRow rows[] = {
		{"Fake Song One", "fake_id_1", "fake_viewer_1", "pending", "2026-12-13T21:14:07.123456+00:00"},
		{"Fake Song Two", "fake_id_2", "fake_viewer_2", "verifying", "2026-12-13 21:15:00", "", 0, "add_in_flight",
		 "Waiting for Apple Music to show it."},
		{"Fake Song Three", "local", "Streamer", "queued", "2026-12-13T23:16:00+02:00", "cleaned", 1, "verified"},
		{"Fake Song Four", "fake_id_3", "fake_viewer_3", "pending", "2026-12-13T21:17:00+00:00", "", 0, "set_aside",
		 "Apple Music did not take it."},
		{"Fake Song Five", "fake_id_1", "fake_viewer_1", "verifying", "2026-12-13T21:18:00+00:00", "", 0,
		 "quarantined"},
		{"Fake Song Six", "fake_id_2", "fake_viewer_2", "played", "2026-12-13T21:19:00+00:00"},
		{"Fake Song Seven", "fake_id_3", "fake_viewer_3", "removed", "2026-12-13T21:20:00+00:00"},
		{"Fake Song Eight", "fake_id_1", "fake_viewer_1", "verifying", "2026-12-13T21:21:00+00:00", "explicit", 0,
		 "claimed"},
		{"Fake Song Nine", "fake_id_2", "fake_viewer_2", "pending", "2026-12-13T21:22:00+00:00"},
	};
	bool inserted = spindle.exec("BEGIN");
	int serial = 0;
	for (const FixtureRow &row : rows)
		inserted = inserted && spindle.insert(row, false, ++serial);
	inserted = inserted && spindle.exec("COMMIT") && spindle.exec("PRAGMA wal_checkpoint(TRUNCATE)");
	if (!c.check(inserted, QStringLiteral("Fixture: 9 fake requests written"), spindle.error()))
		return;

	const Fingerprint before = fingerprint(dbPath);
	SpindleDbReader reader(dbPath);
	const bool firstChanged = reader.poll(false);
	const SpindleQueueSnapshot &s = reader.state();
	c.check(firstChanged && s.status == Status::Ok && s.userVersion == 0,
		QStringLiteral("Reader: schema 0 database read"), describe(s));
	c.check(reader.connectionReadOnly(),
		QStringLiteral("Reader: SQLite reports the connection read-only with query_only on"));

	QVector<qint64> ids;
	QVector<int> positions;
	QVector<State> states;
	for (const SpindleRequest &r : s.active) {
		ids << r.id;
		positions << r.position;
		states << r.state();
	}
	c.check(ids == QVector<qint64>({1, 2, 3, 4, 5, 8, 9}) && positions == QVector<int>({1, 2, 3, 4, 5, 6, 7}),
		QStringLiteral("Reader: active requests in Spindle's order (id ascending)"),
		QStringLiteral("%1 active").arg(s.active.size()));
	c.check(states == QVector<State>({State::InLine, State::Confirming, State::InAppleMusic, State::NeedsLook,
					  State::NeedsLook, State::Placing, State::InLine}),
		QStringLiteral("Reader: states follow Spindle's status and delivery phase"));
	const auto &counts = s.statusCounts;
	c.check(counts.value(QStringLiteral("pending")) == 3 && counts.value(QStringLiteral("verifying")) == 3 &&
			counts.value(QStringLiteral("queued")) == 1 && counts.value(QStringLiteral("played")) == 1 &&
			counts.value(QStringLiteral("removed")) == 1 && s.needsLook == 2,
		QStringLiteral("Reader: status counts and needs-a-look count"));
	c.check(s.recent.size() == 2 && s.recent.at(0).id == 7 && s.recent.at(1).id == 6,
		QStringLiteral("Reader: recent requests newest first"));

	if (s.active.size() == 7) {
		const SpindleRequest &one = s.active.at(0);
		const SpindleRequest &two = s.active.at(1);
		const SpindleRequest &three = s.active.at(2);
		const SpindleRequest &eight = s.active.at(5);
		c.check(one.requesterDisplay() == QStringLiteral("@fake_viewer_1") &&
				three.requesterDisplay() == QStringLiteral("You, in Spindle"),
			QStringLiteral("Reader: requesters shown as @name, the streamer's own as \"You, in Spindle\""));
		c.check(three.confirmedInPlayingNext() && three.isCleanVersion() && three.cleanRequested &&
				eight.isExplicit() && !one.isExplicit(),
			QStringLiteral("Reader: Play Next confirmation, clean and explicit indicators"));
		c.check(two.stateDetail().contains(QStringLiteral("Spindle: Waiting for Apple Music to show it.")),
			QStringLiteral("Reader: Spindle's last reason is carried"));
		const QDateTime t1(QDate(2026, 12, 13), QTime(21, 14, 7, 123), QTimeZone::UTC);
		const QDateTime t2(QDate(2026, 12, 13), QTime(21, 15, 0), QTimeZone::UTC);
		const QDateTime t3(QDate(2026, 12, 13), QTime(21, 16, 0), QTimeZone::UTC);
		c.check(one.createdAt == t1 && two.createdAt == t2 && three.createdAt == t3,
			QStringLiteral("Reader: Spindle's timestamps parse (microseconds, naive as UTC, offsets)"));
		c.check(one.title == QStringLiteral("Fake Song One") && one.album == QStringLiteral("Fake Album") &&
				one.durationMs == 181000 && one.provider == QStringLiteral("apple_music"),
			QStringLiteral("Reader: stored values and schema-0 defaults"));
	}

	const int reads = reader.fullReads();
	const bool unchanged = !reader.poll(false) && reader.fullReads() == reads;
	c.check(unchanged, QStringLiteral("Reader: an unchanged data_version does not re-read the rows"));

	c.check(fingerprint(dbPath) == before,
		QStringLiteral("Reader: database and WAL unchanged by reading (SHA-256 and modification time)"));

	// Spindle commits a new request, then marks one played.
	inserted = spindle.insert({"Fake Song Ten", "fake_id_3", "fake_viewer_3", "pending", "2026-12-13T21:23:00+00:00"},
				  false, ++serial);
	Fingerprint afterWrite = fingerprint(dbPath);
	const bool sawInsert = reader.poll(false) && reader.state().active.size() == 8 &&
			       reader.fullReads() == reads + 1 && reader.state().active.last().title ==
								       QStringLiteral("Fake Song Ten");
	c.check(inserted && sawInsert, QStringLiteral("Change detection: a request committed by Spindle is picked up"),
		describe(reader.state()));
	c.check(fingerprint(dbPath) == afterWrite, QStringLiteral("Reader: no write after re-reading"));

	spindle.exec("UPDATE song_requests SET status = 'played', updated_at = '2026-12-13T21:24:00+00:00' WHERE id = 1");
	afterWrite = fingerprint(dbPath);
	const bool sawUpdate = reader.poll(false) && reader.state().active.size() == 7 &&
			       reader.state().statusCounts.value(QStringLiteral("played")) == 2 &&
			       reader.state().active.first().id == 2 && reader.state().active.first().position == 1;
	c.check(sawUpdate, QStringLiteral("Change detection: a status change by Spindle is picked up"),
		describe(reader.state()));
	c.check(fingerprint(dbPath) == afterWrite, QStringLiteral("Reader: still no write"));

	// Versions Spindle Studio does not know.
	spindle.exec("PRAGMA user_version=7");
	afterWrite = fingerprint(dbPath);
	reader.poll(false);
	c.check(reader.state().status == Status::UnsupportedVersion && reader.state().userVersion == 7 &&
			reader.state().active.isEmpty(),
		QStringLiteral("Versions: user_version 7 is reported unsupported, with no rows shown"),
		describe(reader.state()));
	c.check(fingerprint(dbPath) == afterWrite,
		QStringLiteral("Reader: no write while reporting an unsupported version"));
	spindle.exec("PRAGMA user_version=1");
	reader.poll(false);
	c.check(reader.state().status == Status::UnsupportedVersion && reader.state().userVersion == 1,
		QStringLiteral("Versions: the ambiguous user_version 1 is reported unsupported"), describe(reader.state()));
	spindle.exec("PRAGMA user_version=0");
	afterWrite = fingerprint(dbPath);
	reader.poll(false);
	c.check(reader.state().status == Status::Ok && reader.state().active.size() == 7,
		QStringLiteral("Versions: back to 0, the queue reads again"), describe(reader.state()));

	// A reopened connection re-reads (data_version is per connection).
	reader.close();
	const int beforeReopen = reader.fullReads();
	reader.poll(false);
	c.check(reader.fullReads() == beforeReopen + 1 && reader.state().status == Status::Ok,
		QStringLiteral("Reader: a reopened connection reads the rows again"));

	// The threaded wrapper, as the Music page uses it.
	if (QCoreApplication::instance()) {
		SpindleQueue queue(dbPath);
		QEventLoop loop;
		bool got = false;
		QObject::connect(&queue, &SpindleQueue::changed, &loop, [&]() {
			if (queue.status() == Status::Ok) {
				got = true;
				loop.quit();
			}
		});
		QTimer::singleShot(5000, &loop, &QEventLoop::quit);
		queue.setPollingEnabled(true);
		loop.exec();
		queue.setPollingEnabled(false);
		c.check(got && queue.requests().size() == 7 && queue.snapshot().databasePath == QDir::cleanPath(dbPath),
			QStringLiteral("SpindleQueue: worker thread delivers the snapshot to the main thread"),
			describe(queue.snapshot()));
	} else {
		c.info(QStringLiteral("SpindleQueue threaded check skipped: no QCoreApplication"));
	}

	reader.close();
	c.check(fingerprint(dbPath) == afterWrite,
		QStringLiteral("Reader: database and WAL unchanged after the readers read and closed"));
}

void testSchema2(Checks &c, const QString &dir)
{
	const QString dbPath = dir + QStringLiteral("/requests-schema2.db");
	FixtureDb spindle(dbPath);
	bool ok = spindle.ok() && spindle.createSpindleTable(true);
	FixtureRow other{"Fake Song Other", "fake_id_1", "fake_viewer_1", "queued", "2026-12-13T21:30:00+00:00"};
	other.phase = "accepted";
	other.provider = "spotify";
	other.outcome = "accepted";
	other.attempts = 1;
	FixtureRow apple{"Fake Song Apple", "fake_id_2", "fake_viewer_2", "queued", "2026-12-13T21:31:00+00:00"};
	apple.phase = "verified";
	apple.outcome = "confirmed";
	apple.attempts = 1;
	ok = ok && spindle.insert(other, true, 1) && spindle.insert(apple, true, 2);
	if (!c.check(ok, QStringLiteral("Fixture: schema 2 table created"), spindle.error()))
		return;
	const Fingerprint before = fingerprint(dbPath);
	SpindleDbReader reader(dbPath);
	reader.poll(false);
	const SpindleQueueSnapshot &s = reader.state();
	bool rows = s.status == Status::Ok && s.userVersion == 2 && s.active.size() == 2;
	if (rows) {
		const SpindleRequest &a = s.active.at(0);
		const SpindleRequest &b = s.active.at(1);
		rows = a.provider == QStringLiteral("spotify") && a.state() == State::Accepted && a.attempts == 1 &&
		       a.deliveryOutcome == QStringLiteral("accepted") && b.state() == State::InAppleMusic &&
		       b.confirmedInPlayingNext();
	}
	c.check(rows, QStringLiteral("Versions: schema 2 (provider layout) is read with its provider columns"),
		describe(s));
	reader.close();
	c.check(fingerprint(dbPath) == before, QStringLiteral("Reader: schema 2 database unchanged by reading"));
}

void testOddFiles(Checks &c, const QString &dir)
{
	{
		const QString path = dir + QStringLiteral("/missing/requests.db");
		SpindleDbReader reader(path);
		reader.poll(false);
		c.check(reader.state().status == Status::NotInstalled && !QFileInfo::exists(path) &&
				!QFileInfo::exists(dir + QStringLiteral("/missing")),
			QStringLiteral("Files: a missing database is reported not installed and is never created"),
			describe(reader.state()));
	}
	{
		// Rollback-journal database with an older, different table layout.
		const QString path = dir + QStringLiteral("/requests-odd.db");
		{
			FixtureDb db(path);
			db.exec("CREATE TABLE song_requests (id INTEGER PRIMARY KEY, title TEXT, artist TEXT, status TEXT)");
		}
		const Fingerprint before = fingerprint(path);
		SpindleDbReader reader(path);
		reader.poll(false);
		c.check(reader.state().status == Status::UnsupportedVersion &&
				reader.state().reason.contains(QStringLiteral("viewer_name")),
			QStringLiteral("Files: an unknown table layout is reported unsupported"), describe(reader.state()));
		reader.close();
		c.check(fingerprint(path) == before && !QFileInfo::exists(path + QStringLiteral("-journal")),
			QStringLiteral("Files: the odd database is unchanged and no journal was created"));
	}
	{
		const QString path = dir + QStringLiteral("/requests-empty.db");
		{
			FixtureDb db(path);
			db.exec("CREATE TABLE other_table (x INTEGER)");
		}
		SpindleDbReader reader(path);
		reader.poll(false);
		c.check(reader.state().status == Status::Unavailable && reader.state().userVersion == 0,
			QStringLiteral("Files: a database without Spindle's table is reported unavailable"),
			describe(reader.state()));
	}
	{
		const QString path = dir + QStringLiteral("/requests-garbage.db");
		QFile file(path);
		if (file.open(QIODevice::WriteOnly)) {
			file.write(QByteArray(4096, 'x'));
			file.close();
		}
		const Fingerprint before = fingerprint(path);
		SpindleDbReader reader(path);
		reader.poll(false);
		c.check(reader.state().status == Status::Unavailable,
			QStringLiteral("Files: a file that is not a database is reported unavailable"),
			describe(reader.state()));
		reader.close();
		c.check(fingerprint(path) == before, QStringLiteral("Files: the unreadable file is unchanged"));
	}
}

} // namespace

bool runMusicSelfTests(const QString &scratchDir, QStringList *log)
{
	const QString dir = QDir::cleanPath(QDir(scratchDir).absoluteFilePath(QStringLiteral("spindle-music-selftest")));
	Checks c(log, dir);

	testSessionChoice(c);
	testProgressClock(c);
	testRequestMapping(c);
	testDefaultPath(c);
	testNamedPipe(c);

	// Only this test's own subfolder is ever removed.
	QDir fixtures(dir);
	if (fixtures.exists() && !fixtures.removeRecursively())
		c.info(QStringLiteral("Could not clear the previous fixture folder; files are overwritten."));
	if (!c.check(QDir().mkpath(dir), QStringLiteral("Fixture: folder created"))) {
		c.info(QStringLiteral("%1 check(s) failed").arg(c.failures()));
		return false;
	}

	testQueueReader(c, dir);
	testSchema2(c, dir);
	testOddFiles(c, dir);

	c.info(c.failures() == 0 ? QStringLiteral("Music self-test: all checks passed")
				 : QStringLiteral("Music self-test: %1 check(s) failed").arg(c.failures()));
	return c.failures() == 0;
}

} // namespace spindle::music

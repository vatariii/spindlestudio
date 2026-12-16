// SPDX-License-Identifier: GPL-2.0-or-later
#include "music/SpindleQueue.hpp"

#include "core/Log.hpp"
#include "core/Paths.hpp"

#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QTimeZone>
#include <QTimer>
#include <QUrl>

#include <Windows.h>
#include <winsqlite/winsqlite3.h>

#include <string>

#pragma comment(lib, "winsqlite3")

namespace spindle::music {

namespace {

// song_requests as Spindle creates it (queue_store.py). The base columns
// exist in every version; the others were added in place later, so a given
// file may lack some of them.
const char *const kBaseColumns[] = {"id",       "title",     "artist",      "album",  "duration_ms", "track_id",
				    "url",      "viewer_id", "viewer_name", "status", "created_at"};

struct OptionalColumn {
	const char *name;
	const char *fallback; // Spindle's own column default
};
const OptionalColumn kOptionalColumns[] = {
	// Spindle 0.7.0 (_ADDED_COLUMNS)
	{"explicitness", "''"},
	{"clean_requested", "0"},
	{"delivery_phase", "''"},
	{"last_reason", "''"},
	{"updated_at", "''"},
	// Schema 2 (_V1_COLUMNS)
	{"provider", "'apple_music'"},
	{"delivery_outcome", "''"},
	{"attempts", "0"},
	{"checks", "0"},
};

constexpr int kRecentLimit = 20;
constexpr int kActiveLimit = 500; // Spindle caps the line far below this
constexpr int kBusyTimeoutMs = 1000;
constexpr int kTransientLimit = 3; // consecutive busy reads before the view says "unavailable"

class Statement {
public:
	Statement(sqlite3 *db, const QByteArray &sql)
	{
		m_rc = sqlite3_prepare_v2(db, sql.constData(), static_cast<int>(sql.size()), &m_stmt, nullptr);
	}
	~Statement()
	{
		if (m_stmt)
			sqlite3_finalize(m_stmt);
	}
	Statement(const Statement &) = delete;
	Statement &operator=(const Statement &) = delete;

	int prepared() const { return m_rc; }
	int step() { return m_stmt ? sqlite3_step(m_stmt) : m_rc; }
	QString text(int column) const
	{
		const auto *p = reinterpret_cast<const char *>(sqlite3_column_text(m_stmt, column));
		const int n = sqlite3_column_bytes(m_stmt, column);
		return p ? QString::fromUtf8(p, n) : QString();
	}
	qint64 int64(int column) const { return sqlite3_column_int64(m_stmt, column); }

private:
	sqlite3_stmt *m_stmt = nullptr;
	int m_rc = SQLITE_OK;
};

QString errorMessage(sqlite3 *db, int code)
{
	if (db)
		return QString::fromUtf8(sqlite3_errmsg(db));
	return QString::fromUtf8(sqlite3_errstr(code));
}

// Spindle stores datetime.now(timezone.utc).isoformat(), for example
// "2026-11-24T21:14:07.123456+00:00". Naive values count as UTC, as in
// Spindle's own local_time().
QDateTime parseTimestamp(const QString &raw)
{
	QString s = raw.trimmed();
	if (s.isEmpty())
		return QDateTime();
	if (s.size() > 10 && s.at(10) == QLatin1Char(' '))
		s[10] = QLatin1Char('T');
	static const QRegularExpression fraction(QStringLiteral("(\\.\\d{3})\\d+"));
	s.replace(fraction, QStringLiteral("\\1"));
	QDateTime dt = QDateTime::fromString(s, Qt::ISODateWithMs);
	if (!dt.isValid())
		return QDateTime();
	static const QRegularExpression zone(QStringLiteral("(Z|[+-]\\d{2}:?\\d{2})$"));
	if (!zone.match(s).hasMatch())
		dt = QDateTime(dt.date(), dt.time(), QTimeZone::UTC);
	return dt.toUTC();
}

SpindleRequest requestFrom(const Statement &st)
{
	SpindleRequest r;
	r.id = st.int64(0);
	r.title = st.text(1);
	r.artist = st.text(2);
	r.album = st.text(3);
	r.durationMs = st.int64(4);
	r.trackId = st.text(5);
	r.url = st.text(6);
	r.viewerId = st.text(7);
	r.viewerName = st.text(8);
	r.status = st.text(9);
	r.createdAtRaw = st.text(10);
	r.createdAt = parseTimestamp(r.createdAtRaw);
	r.explicitness = st.text(11);
	r.cleanRequested = st.int64(12) != 0;
	r.deliveryPhase = st.text(13);
	r.lastReason = st.text(14);
	r.updatedAtRaw = st.text(15);
	r.provider = st.text(16);
	if (r.provider.isEmpty())
		r.provider = QStringLiteral("apple_music");
	r.deliveryOutcome = st.text(17);
	r.attempts = static_cast<int>(st.int64(18));
	r.checks = static_cast<int>(st.int64(19));
	return r;
}

bool isApple(const QString &provider)
{
	return provider.isEmpty() || provider == QLatin1String("apple_music");
}

} // namespace

// --- SpindleRequest ------------------------------------------------------------

bool SpindleRequest::isActive() const
{
	return status == QLatin1String("pending") || status == QLatin1String("verifying") ||
	       status == QLatin1String("queued");
}

QString providerDisplayName(const QString &providerId)
{
	// Spindle's providers/session.py display_name().
	if (isApple(providerId))
		return QStringLiteral("Apple Music");
	if (providerId == QLatin1String("synthetic"))
		return QStringLiteral("Synthetic test provider");
	QStringList words = providerId.split(QLatin1Char('_'), Qt::SkipEmptyParts);
	for (QString &w : words)
		w = w.left(1).toUpper() + w.mid(1).toLower();
	return words.join(QLatin1Char(' '));
}

QString SpindleRequest::providerName() const
{
	return providerDisplayName(provider);
}

SpindleRequest::State SpindleRequest::state() const
{
	// Same order as Spindle's view_requests() / past_view().
	if (status == QLatin1String("queued"))
		return (!isApple(provider) || deliveryPhase == QLatin1String("accepted")) ? State::Accepted
											     : State::InAppleMusic;
	if (status == QLatin1String("pending") && deliveryPhase == QLatin1String("set_aside"))
		return State::NeedsLook;
	if (isActive() && deliveryPhase == QLatin1String("quarantined"))
		return State::NeedsLook;
	if (status == QLatin1String("verifying"))
		return deliveryPhase == QLatin1String("add_in_flight") ? State::Confirming : State::Placing;
	if (status == QLatin1String("pending"))
		return State::InLine;
	if (status == QLatin1String("played"))
		return State::Played;
	if (status == QLatin1String("removed"))
		return State::Removed;
	return State::Unknown;
}

QString SpindleRequest::stateLabel() const
{
	switch (state()) {
	case State::InLine:
		return QStringLiteral("In line");
	case State::Placing:
		return QStringLiteral("Placing");
	case State::Confirming:
		return QStringLiteral("Confirming");
	case State::NeedsLook:
		return QStringLiteral("Needs a look");
	case State::InAppleMusic:
		return confirmedInPlayingNext() ? QStringLiteral("In Playing Next") : QStringLiteral("In Apple Music");
	case State::Accepted:
		return QStringLiteral("Accepted");
	case State::Played:
		return QStringLiteral("Played");
	case State::Removed:
		return QStringLiteral("Removed");
	case State::Unknown:
		break;
	}
	return status.isEmpty() ? QStringLiteral("Unknown") : status;
}

QString SpindleRequest::stateDetail() const
{
	const QString player = providerName();
	const bool apple = isApple(provider);
	QString text;
	bool withReason = false;
	switch (state()) {
	case State::InLine:
		text = QStringLiteral("Waiting in Spindle's line.");
		break;
	case State::Placing:
		text = apple ? QStringLiteral("Spindle is placing it in Apple Music.")
			     : QStringLiteral("Spindle is sending it to %1.").arg(player);
		withReason = true;
		break;
	case State::Confirming:
		text = apple ? QStringLiteral("Sent to Apple Music. Spindle is confirming without sending it again.")
			     : QStringLiteral("Sent to %1. Spindle is checking without sending it again.").arg(player);
		withReason = true;
		break;
	case State::NeedsLook:
		if (deliveryPhase == QLatin1String("set_aside"))
			text = QStringLiteral("%1 could not take this request. Nothing was added; retry or remove it in "
					      "Spindle.")
				       .arg(player);
		else
			text = apple ? QStringLiteral("Check Playing Next in Apple Music, then mark it played or remove "
						      "it in Spindle.")
				     : QStringLiteral("Check %1's queue, then mark it played or resolved in Spindle.")
					       .arg(player);
		withReason = true;
		break;
	case State::InAppleMusic:
		text = confirmedInPlayingNext() ? QStringLiteral("Spindle confirmed it in Apple Music's Playing Next.")
						: QStringLiteral("Spindle marked it as queued in Apple Music.");
		break;
	case State::Accepted:
		text = QStringLiteral("Accepted by %1. That is not proof it is in the queue or will play next.")
			       .arg(player);
		break;
	case State::Played:
		text = QStringLiteral("Played.");
		break;
	case State::Removed:
		text = QStringLiteral("Removed from Spindle.");
		break;
	case State::Unknown:
		text = QStringLiteral("Status \"%1\" as stored by Spindle.").arg(status);
		break;
	}
	if (withReason && !lastReason.trimmed().isEmpty())
		text += QStringLiteral(" Spindle: %1").arg(lastReason.trimmed());
	return text;
}

QString SpindleRequest::requesterDisplay() const
{
	if (isLocal())
		return QStringLiteral("You, in Spindle");
	if (!viewerName.isEmpty())
		return QLatin1Char('@') + viewerName;
	return QString();
}

bool SpindleRequest::confirmedInPlayingNext() const
{
	return status == QLatin1String("queued") && deliveryPhase == QLatin1String("verified") && isApple(provider);
}

// --- named pipe probe ------------------------------------------------------

bool namedPipeExists(const QString &name)
{
	if (name.isEmpty())
		return false;
	const std::wstring full = L"\\\\.\\pipe\\" + name.toStdWString();
	// WaitNamedPipeW never opens the pipe. It returns at once with
	// ERROR_FILE_NOT_FOUND when no instance exists, succeeds when an
	// instance is listening, and fails with ERROR_SEM_TIMEOUT after the
	// timeout when every instance is busy. 1 ms, not 0: 0 means "the
	// server's default wait".
	if (WaitNamedPipeW(full.c_str(), 1))
		return true;
	const DWORD err = GetLastError();
	return err == ERROR_SEM_TIMEOUT || err == ERROR_PIPE_BUSY;
}

// --- SpindleDbReader -------------------------------------------------------

SpindleDbReader::SpindleDbReader(const QString &path) : m_path(path)
{
	m_state.databasePath = path;
}

SpindleDbReader::~SpindleDbReader()
{
	close();
}

void SpindleDbReader::setPath(const QString &path)
{
	if (path == m_path)
		return;
	close();
	m_path = path;
	m_state = SpindleQueueSnapshot{};
	m_state.databasePath = path;
	m_transientFailures = 0;
	m_loggedReason.clear();
}

void SpindleDbReader::close()
{
	if (m_db) {
		sqlite3_close_v2(m_db);
		m_db = nullptr;
	}
	m_needRead = true;
}

bool SpindleDbReader::connectionReadOnly() const
{
	if (!m_db)
		return false;
	if (sqlite3_db_readonly(m_db, "main") != 1)
		return false;
	Statement st(m_db, QByteArrayLiteral("PRAGMA query_only"));
	return st.prepared() == SQLITE_OK && st.step() == SQLITE_ROW && st.int64(0) == 1;
}

void SpindleDbReader::setStatus(SpindleQueueSnapshot::Status status, const QString &reason)
{
	m_state.status = status;
	m_state.reason = reason;
	if (status != SpindleQueueSnapshot::Status::Ok && reason != m_loggedReason) {
		m_loggedReason = reason;
		log::info("Music: Spindle queue: %s", reason.toUtf8().constData());
	} else if (status == SpindleQueueSnapshot::Status::Ok) {
		m_loggedReason.clear();
	}
}

bool SpindleDbReader::open(QString *reason, int *code)
{
	const QString absolute = QFileInfo(m_path).absoluteFilePath();
	// "file:///C:/.../requests.db?mode=ro": percent-encoded, so spaces, '?'
	// and '#' in the path are safe.
	const QString uri = QUrl::fromLocalFile(absolute).toString(QUrl::FullyEncoded) + QStringLiteral("?mode=ro");
	sqlite3 *db = nullptr;
	const int rc = sqlite3_open_v2(uri.toUtf8().constData(), &db,
				       SQLITE_OPEN_READONLY | SQLITE_OPEN_URI | SQLITE_OPEN_NOMUTEX, nullptr);
	if (rc != SQLITE_OK) {
		*code = db ? sqlite3_extended_errcode(db) : rc;
		*reason = errorMessage(db, rc);
		if (db)
			sqlite3_close_v2(db);
		return false;
	}
	sqlite3_extended_result_codes(db, 1);
	sqlite3_busy_timeout(db, kBusyTimeoutMs);
	// Defence in depth on top of the read-only open: refuse any statement
	// that would change the database, and never checkpoint on close (when
	// this happens to be the last connection, SQLite would otherwise try).
	sqlite3_exec(db, "PRAGMA query_only=ON", nullptr, nullptr, nullptr);
	sqlite3_db_config(db, SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, 1, static_cast<int *>(nullptr));
	m_db = db;
	m_needRead = true;
	return true;
}

void SpindleDbReader::fail(int code, const QString &message)
{
	const int primary = code & 0xff;
	if (primary == SQLITE_BUSY || primary == SQLITE_LOCKED) {
		// A writer (Spindle) or a recovery holds the file for a moment.
		++m_transientFailures;
		if (m_transientFailures < kTransientLimit && m_state.status == SpindleQueueSnapshot::Status::Ok) {
			m_state.stale = true;
			m_state.reason = QStringLiteral("Spindle is writing to its queue; showing the last read.");
			return;
		}
		close();
		m_state.active.clear();
		m_state.recent.clear();
		m_state.statusCounts.clear();
		m_state.needsLook = 0;
		m_state.stale = false;
		setStatus(SpindleQueueSnapshot::Status::Unavailable,
			  m_transientFailures < kTransientLimit
				  ? QStringLiteral("Spindle is writing to its queue. Trying again.")
				  : QStringLiteral("Spindle's queue stays busy. Spindle Studio keeps trying."));
		return;
	}

	close();
	m_state.active.clear();
	m_state.recent.clear();
	m_state.statusCounts.clear();
	m_state.needsLook = 0;
	m_state.stale = false;
	m_transientFailures = 0;

	QString text;
	if (code == SQLITE_READONLY_RECOVERY) {
		text = QStringLiteral("The queue needs a recovery that only Spindle can do (it was not closed cleanly). "
				      "Open Spindle once; Spindle Studio only reads.");
	} else if (code == SQLITE_READONLY_CANTINIT || code == SQLITE_READONLY_DIRECTORY) {
		text = QStringLiteral("The queue cannot be read read-only here: SQLite needs its shared-memory file next "
				      "to the database. Start Spindle, or check the folder's permissions.");
	} else {
		switch (primary) {
		case SQLITE_CANTOPEN:
			text = QStringLiteral("Spindle's queue could not be opened read-only (%1).").arg(message);
			break;
		case SQLITE_NOTADB:
		case SQLITE_CORRUPT:
			text = QStringLiteral("This file is not a readable Spindle queue database.");
			break;
		case SQLITE_PERM:
		case SQLITE_AUTH:
			text = QStringLiteral("Windows denied read access to Spindle's queue database.");
			break;
		case SQLITE_IOERR:
			text = QStringLiteral("Reading Spindle's queue failed with a disk error (%1).").arg(message);
			break;
		default:
			text = QStringLiteral("Spindle's queue could not be read (%1).").arg(message);
			break;
		}
	}
	setStatus(SpindleQueueSnapshot::Status::Unavailable, text);
}

bool SpindleDbReader::poll(bool force)
{
	const SpindleQueueSnapshot::Status status0 = m_state.status;
	const QString reason0 = m_state.reason;
	const bool stale0 = m_state.stale;
	const int version0 = m_state.userVersion;
	bool rowsRead = false;
	auto changed = [&]() {
		return rowsRead || status0 != m_state.status || reason0 != m_state.reason || stale0 != m_state.stale ||
		       version0 != m_state.userVersion;
	};

	m_state.databasePath = m_path;
	m_state.lastChecked = QDateTime::currentDateTime();

	if (m_path.isEmpty() || !QFileInfo::exists(m_path)) {
		close();
		m_state = SpindleQueueSnapshot{};
		m_state.databasePath = m_path;
		m_state.lastChecked = QDateTime::currentDateTime();
		setStatus(SpindleQueueSnapshot::Status::NotInstalled,
			  QStringLiteral("Spindle's request database was not found at %1. Spindle creates it the first "
					 "time it runs.")
				  .arg(paths::forDisplay(m_path)));
		return changed();
	}

	QString reason;
	int code = SQLITE_OK;
	if (!m_db && !open(&reason, &code)) {
		fail(code, reason);
		return changed();
	}

	// PRAGMA data_version changes when another connection commits. It is
	// read before the rows, so a commit in between only causes one extra
	// read later, never a missed change.
	qint64 dataVersion = -1;
	{
		Statement st(m_db, QByteArrayLiteral("PRAGMA data_version"));
		int rc = st.prepared();
		if (rc == SQLITE_OK)
			rc = st.step();
		if (rc != SQLITE_ROW) {
			const int ext = sqlite3_extended_errcode(m_db);
			const QString message = errorMessage(m_db, rc);
			fail(ext ? ext : rc, message);
			return changed();
		}
		dataVersion = st.int64(0);
	}
	if (!force && !m_needRead && dataVersion == m_state.dataVersion) {
		if (m_state.stale) {
			m_state.stale = false;
			m_state.reason.clear();
		}
		m_transientFailures = 0;
		return changed();
	}

	if (!readAll(&reason, &code)) {
		fail(code, reason);
		return changed();
	}
	m_state.dataVersion = dataVersion;
	m_needRead = false;
	m_transientFailures = 0;
	m_state.stale = false;
	rowsRead = true;
	return changed();
}

bool SpindleDbReader::readAll(QString *reason, int *code)
{
	auto failWith = [&](int rc) {
		const int ext = sqlite3_extended_errcode(m_db);
		*code = ext ? ext : rc;
		*reason = errorMessage(m_db, rc);
		return false;
	};

	// One read transaction, so every query below sees the same commit. A
	// deferred BEGIN on a read-only connection only takes a WAL read lock;
	// it is released by COMMIT right after the reads.
	int rc = sqlite3_exec(m_db, "BEGIN", nullptr, nullptr, nullptr);
	if (rc != SQLITE_OK)
		return failWith(rc);
	struct EndRead {
		sqlite3 *db;
		~EndRead() { sqlite3_exec(db, "COMMIT", nullptr, nullptr, nullptr); }
	} endRead{m_db};

	int userVersion = -1;
	{
		Statement st(m_db, QByteArrayLiteral("PRAGMA user_version"));
		rc = st.prepared();
		if (rc == SQLITE_OK)
			rc = st.step();
		if (rc != SQLITE_ROW)
			return failWith(rc);
		userVersion = static_cast<int>(st.int64(0));
	}

	QSet<QString> columns;
	{
		Statement st(m_db, QByteArrayLiteral("PRAGMA table_info(song_requests)"));
		rc = st.prepared();
		if (rc != SQLITE_OK)
			return failWith(rc);
		while ((rc = st.step()) == SQLITE_ROW)
			columns.insert(st.text(1));
		if (rc != SQLITE_DONE)
			return failWith(rc);
	}

	auto clearRows = [this]() {
		m_state.active.clear();
		m_state.recent.clear();
		m_state.statusCounts.clear();
		m_state.needsLook = 0;
	};

	m_state.userVersion = userVersion;
	++m_fullReads;
	m_state.lastUpdated = QDateTime::currentDateTime();

	if (userVersion != 0 && userVersion != 2) {
		clearRows();
		setStatus(SpindleQueueSnapshot::Status::UnsupportedVersion,
			  QStringLiteral("This queue was written by a Spindle version Spindle Studio does not read yet "
					 "(schema %1). Nothing was changed.")
				  .arg(userVersion));
		return true;
	}
	if (columns.isEmpty()) {
		clearRows();
		setStatus(SpindleQueueSnapshot::Status::Unavailable,
			  QStringLiteral("Spindle has not created its request table yet. Open Spindle once."));
		return true;
	}
	QStringList missing;
	for (const char *name : kBaseColumns)
		if (!columns.contains(QLatin1String(name)))
			missing << QLatin1String(name);
	if (!missing.isEmpty()) {
		clearRows();
		setStatus(SpindleQueueSnapshot::Status::UnsupportedVersion,
			  QStringLiteral("The queue table has a layout Spindle Studio does not know (schema %1, missing %2). "
					 "Nothing was changed.")
				  .arg(userVersion)
				  .arg(missing.join(QStringLiteral(", "))));
		return true;
	}

	// Column names are fixed identifiers from the lists above, never input.
	QStringList select;
	for (const char *name : kBaseColumns)
		select << QLatin1String(name);
	for (const OptionalColumn &c : kOptionalColumns)
		select << (columns.contains(QLatin1String(c.name))
				   ? QString::fromLatin1(c.name)
				   : QStringLiteral("%1 AS %2").arg(QLatin1String(c.fallback), QLatin1String(c.name)));
	const QString list = select.join(QStringLiteral(", "));

	QVector<SpindleRequest> active;
	{
		Statement st(m_db, QStringLiteral("SELECT %1 FROM song_requests WHERE status IN "
						  "('pending','verifying','queued') ORDER BY id ASC LIMIT %2")
					   .arg(list)
					   .arg(kActiveLimit)
					   .toUtf8());
		rc = st.prepared();
		if (rc != SQLITE_OK)
			return failWith(rc);
		while ((rc = st.step()) == SQLITE_ROW) {
			SpindleRequest r = requestFrom(st);
			r.position = active.size() + 1;
			active.append(r);
		}
		if (rc != SQLITE_DONE)
			return failWith(rc);
	}

	QVector<SpindleRequest> recent;
	{
		Statement st(m_db, QStringLiteral("SELECT %1 FROM song_requests WHERE status IN ('played','removed') "
						  "ORDER BY id DESC LIMIT %2")
					   .arg(list)
					   .arg(kRecentLimit)
					   .toUtf8());
		rc = st.prepared();
		if (rc != SQLITE_OK)
			return failWith(rc);
		while ((rc = st.step()) == SQLITE_ROW)
			recent.append(requestFrom(st));
		if (rc != SQLITE_DONE)
			return failWith(rc);
	}

	QMap<QString, int> counts;
	{
		Statement st(m_db, QByteArrayLiteral("SELECT status, COUNT(*) FROM song_requests GROUP BY status"));
		rc = st.prepared();
		if (rc != SQLITE_OK)
			return failWith(rc);
		while ((rc = st.step()) == SQLITE_ROW)
			counts.insert(st.text(0), static_cast<int>(st.int64(1)));
		if (rc != SQLITE_DONE)
			return failWith(rc);
	}

	int needsLook = 0;
	for (const SpindleRequest &r : active)
		if (r.state() == SpindleRequest::State::NeedsLook)
			++needsLook;

	m_state.active = active;
	m_state.recent = recent;
	m_state.statusCounts = counts;
	m_state.needsLook = needsLook;
	setStatus(SpindleQueueSnapshot::Status::Ok, QString());
	return true;
}

// --- SpindleQueueWorker ----------------------------------------------------

SpindleQueueWorker::SpindleQueueWorker(const QString &path) : m_reader(path), m_timer(new QTimer(this))
{
	m_timer->setInterval(kSpindleQueuePollMs);
	m_timer->setTimerType(Qt::CoarseTimer);
	connect(m_timer, &QTimer::timeout, this, [this]() { pollNow(false); });
}

void SpindleQueueWorker::startPolling()
{
	if (!m_timer->isActive())
		m_timer->start();
	pollNow(false);
}

void SpindleQueueWorker::stopPolling()
{
	m_timer->stop();
	m_reader.close(); // release the file while nobody looks
}

void SpindleQueueWorker::setPath(const QString &path)
{
	m_reader.setPath(path);
	m_sent = false;
	if (m_timer->isActive())
		pollNow(true);
}

void SpindleQueueWorker::pollNow(bool force)
{
	const bool running = namedPipeExists(QString::fromLatin1(kSpindleInstancePipe));
	const bool changed = m_reader.poll(force);
	if (!m_timer->isActive())
		m_reader.close(); // a one-off refresh while polling is off
	if (!changed && m_sent && running == m_running)
		return;
	m_running = running;
	m_sent = true;
	SpindleQueueSnapshot snapshot = m_reader.state();
	snapshot.spindleRunning = running;
	emit snapshotReady(snapshot);
}

// --- SpindleQueue ------------------------------------------------------------

SpindleQueue::SpindleQueue(QObject *parent) : SpindleQueue(QString(), parent) {}

SpindleQueue::SpindleQueue(const QString &databasePath, QObject *parent)
	: QObject(parent),
	  m_path(databasePath.isEmpty() ? defaultDatabasePath() : QDir::cleanPath(databasePath))
{
	init();
}

SpindleQueue::~SpindleQueue()
{
	// The worker is deleted on its own thread when the thread finishes
	// (finished -> deleteLater), which also closes the connection there.
	m_thread.quit();
	m_thread.wait();
}

void SpindleQueue::init()
{
	qRegisterMetaType<SpindleQueueSnapshot>();
	m_snapshot.databasePath = m_path;
	m_snapshot.status = SpindleQueueSnapshot::Status::Unavailable;
	m_snapshot.reason = QStringLiteral("Not read yet.");

	m_worker = new SpindleQueueWorker(m_path);
	m_worker->moveToThread(&m_thread);
	connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
	connect(
		m_worker, &SpindleQueueWorker::snapshotReady, this,
		[this](const SpindleQueueSnapshot &snapshot) {
			if (snapshot.databasePath != m_path)
				return; // from before setDatabasePath()
			m_snapshot = snapshot;
			emit changed();
		},
		Qt::QueuedConnection);
	m_thread.setObjectName(QStringLiteral("Spindle queue reader"));
	m_thread.start(QThread::LowPriority);
}

QString SpindleQueue::defaultDatabasePath()
{
	// Spindle's data_dir(): %LOCALAPPDATA%\Spindle, or ~/.spindle when the
	// variable is not set.
	const QString root = qEnvironmentVariable("LOCALAPPDATA");
	if (root.isEmpty())
		return QDir::cleanPath(QDir::homePath() + QStringLiteral("/.spindle/requests.db"));
	return QDir::cleanPath(root + QStringLiteral("/Spindle/requests.db"));
}

void SpindleQueue::setDatabasePath(const QString &path)
{
	const QString clean = path.isEmpty() ? defaultDatabasePath() : QDir::cleanPath(path);
	if (clean == m_path)
		return;
	m_path = clean;
	m_snapshot = SpindleQueueSnapshot{};
	m_snapshot.databasePath = clean;
	m_snapshot.status = SpindleQueueSnapshot::Status::Unavailable;
	m_snapshot.reason = QStringLiteral("Not read yet.");
	emit changed();
	SpindleQueueWorker *worker = m_worker;
	QMetaObject::invokeMethod(worker, [worker, clean]() { worker->setPath(clean); }, Qt::QueuedConnection);
}

void SpindleQueue::setPollingEnabled(bool enabled)
{
	if (enabled == m_polling)
		return;
	m_polling = enabled;
	SpindleQueueWorker *worker = m_worker;
	if (enabled)
		QMetaObject::invokeMethod(worker, [worker]() { worker->startPolling(); }, Qt::QueuedConnection);
	else
		QMetaObject::invokeMethod(worker, [worker]() { worker->stopPolling(); }, Qt::QueuedConnection);
}

void SpindleQueue::setWanted(const void *viewer, bool wanted)
{
	if (wanted)
		m_viewers.insert(viewer);
	else
		m_viewers.remove(viewer);
	setPollingEnabled(!m_viewers.isEmpty());
}

void SpindleQueue::refreshNow()
{
	SpindleQueueWorker *worker = m_worker;
	QMetaObject::invokeMethod(worker, [worker]() { worker->pollNow(true); }, Qt::QueuedConnection);
}

} // namespace spindle::music

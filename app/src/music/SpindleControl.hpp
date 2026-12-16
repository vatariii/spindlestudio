// SPDX-License-Identifier: GPL-2.0-or-later
//
// Client for Spindle's local control interface, protocol version 1
// (docs/SPINDLE_CONTROL_PROTOCOL.md). Spindle stays the single owner of the
// request queue, its database and its chat commands; Spindle Studio asks it
// to make changes and shows what Spindle reports back. Studio never writes
// to Spindle's database and never runs a second chat bot.
//
// Transport: a named pipe on this PC only, \\.\pipe\Vatari.Spindle.control.v1.<session id>.
// The client opens the pipe itself with SECURITY_IDENTIFICATION, so the
// server can identify this process but never act as it. Before a byte is
// read or written, it checks that the process serving the pipe runs in this
// Windows session under this Windows account (GetNamedPipeServerProcessId,
// ProcessIdToSessionId, the token's user SID); a pipe owned by anyone else is
// closed unread and not retried until the user asks (reconnectNow()).
//
// Messages are single-line JSON objects (UTF-8, newline-terminated, at most
// 64 KiB). A change that would not fit is refused before anything is sent;
// an incoming message that is too long or not a JSON object is a protocol
// violation and closes the connection. Every request carries version, requestId, an idempotencyKey (for
// changes), action, expectedRevision (for changes that depend on what the
// user saw) and payload. Every reply carries requestId, result (accepted,
// rejected, unavailable, conflict or uncertain), revision, reason and,
// usually, a snapshot of the queue.
//
// Control needs a lease: session.open grants one owner at a time; a second
// client is told "conflict" and stays read-only. session.open must be
// answered within 5 s or the connection is dropped and retried. The lease is
// renewed every 10 s and expires after 30 s without renewal: a refused
// renewal asks for the lease again, and a lease that runs out unanswered
// drops the connection.
//
// No reply within 5 s, or a dropped connection with a change in flight, is
// reported as "uncertain": the change may or may not have happened. The same
// idempotency key can be sent again safely; Spindle answers a repeat with the
// first answer instead of acting twice.
//
// Spindle versions that do not offer the pipe leave the client in the
// Unavailable state; Studio then falls back to its read-only database view.
#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QVector>

#include <functional>

class QLocalSocket;

namespace spindle::music {

inline constexpr int kSpindleControlVersion = 1;
inline constexpr int kSpindleControlMaxMessage = 64 * 1024;

struct ControlItem {
	QString id;
	int position = 0;
	QString title;
	QString artist;
	QString requester;
	// queued, placing, confirming, in_player, needs_look, uncertain, played,
	// cancelled, removed
	QString state;
	bool explicitContent = false;
	bool cleanVersion = false;
	// needs_look only: Spindle set it aside before anything reached the
	// player, so there is nothing to re-check or resolve; it can be removed.
	bool notSent = false;
	bool streamer = false; // the streamer's own request
	QDateTime createdAt;
	// The request's own music service ("apple_music", "spotify"). Spindle 0.9.0
	// can hold requests of more than one; an owner from before sends none.
	QString provider;
	QString providerName() const; // empty when the owner did not say

	bool delivered() const { return state == QLatin1String("in_player"); }
	bool active() const;
	QString stateLabel() const;
	QString stateDetail() const;
	// Actions Spindle accepts for this state.
	bool canCancel() const;
	bool canRemove() const;
	bool canRetry() const;
	bool canResolve() const;
	bool canMarkPlayed() const;
};

struct ControlSnapshot {
	bool valid = false;
	qint64 revision = 0;
	QString sessionEpoch;
	bool requestsEnabled = true;
	int perUserLimit = 0; // 0 = no limit
	int queueLimit = 0;   // 0 = no limit
	// The ranges the owner accepts (limitRanges); without them, the
	// protocol's 0-50 and 0-200 with 0 meaning no limit.
	int perUserMin = 0, perUserMax = 50;
	int queueMin = 0, queueMax = 200;
	QString contentPolicy = QStringLiteral("allow"); // allow, clean, block
	bool contentPolicySupported = true; // false: the owner has no such setting
	QString provider; // the music service Spindle uses now, by name
	QVector<ControlItem> items; // active first, in queue order; then recent
	bool itemsTruncated = false; // the owner left items out to fit one message
	QJsonObject raw;

	static ControlSnapshot fromJson(const QJsonObject &o);
	int activeCount() const;
};

struct ControlReply {
	QString requestId;
	QString action;
	// accepted, rejected, unavailable, conflict, uncertain
	QString result;
	qint64 revision = 0;
	QString reason;
	bool duplicate = false; // a repeat of an idempotency key already handled
	QJsonObject payload;

	bool accepted() const { return result == QLatin1String("accepted"); }
};

class SpindleControl final : public QObject {
	Q_OBJECT

public:
	enum class State {
		Off,         // not wanted (no visible view)
		Unavailable, // no control pipe: this Spindle does not offer control
		Connecting,
		Connected, // lease held: changes allowed
		ReadOnly,  // connected but another client holds the lease
		Refused,   // the pipe is not served by this account/session
		Lost,      // connection dropped; reconnecting
	};
	Q_ENUM(State)

	explicit SpindleControl(QObject *parent = nullptr);
	~SpindleControl() override;

	// \\.\pipe\ name without the prefix. The default is the production name
	// for this Windows session; QA points it at its own fake owner.
	static QString productionPipeName();
	void setPipeName(const QString &name);
	QString pipeName() const { return m_pipeName; }
	bool isProductionPipe() const { return m_pipeName == productionPipeName(); }
	// A test copy of Spindle's own control server (temporary database, stub
	// catalog), as Spindle's tests and Studio's end-to-end QA run it.
	bool isSpindleTestPipe() const { return m_pipeName.startsWith(QLatin1String("Vatari.Spindle.control-test.")); }

	// Demand-counted like the other readers: connects while any view wants
	// it, retrying with back-off; disconnects (releasing the lease) when none
	// does.
	void setWanted(const void *viewer, bool wanted);
	void reconnectNow();

	State state() const { return m_state; }
	QString stateText() const;
	QString detail() const { return m_detail; }
	const ControlSnapshot &snapshot() const { return m_snapshot; }
	QString sessionEpoch() const { return m_epoch; }
	int restartsSeen() const { return m_restarts; }
	bool canChange() const { return m_state == State::Connected; }

	// Sends a change. Returns the request id; the reply arrives through
	// replied(). idempotencyKey: empty = a new random key. expectedRevision:
	// -1 = do not check.
	QString send(const QString &action, const QJsonObject &payload = {}, const QString &idempotencyKey = {},
		     qint64 expectedRevision = -1);
	const ControlReply *lastReply() const { return m_lastReply.requestId.isEmpty() ? nullptr : &m_lastReply; }
	int pendingCount() const { return m_pending.size(); }

	// Server identity checks (also used by tests).
	static bool serverIsSameUserAndSession(quintptr pipeHandle, QString *why);

	// QA: renew more often than every 10 s so lease checks finish quickly.
	void setRenewIntervalForTesting(int ms)
	{
		m_renewBaseMs = ms;
		m_renew.setInterval(ms);
	}

	// Counters for QA and diagnostics.
	int handshakeTimeouts() const { return m_handshakeTimeouts; }
	int leaseLosses() const { return m_leaseLosses; }
	int protocolViolations() const { return m_violations; }

signals:
	void stateChanged(State state);
	void snapshotChanged();
	void replied(const ControlReply &reply);
	// The owner's session epoch changed: Spindle restarted.
	void ownerRestarted();

private:
	struct Pending {
		QString action;
		QDateTime sentAt;
	};
	void setState(State state, const QString &detail = QString());
	void tryConnect();
	void onConnected();
	void onDisconnected();
	void onReadyRead();
	void handleMessage(const QJsonObject &msg);
	// One newline-terminated line, or empty when it would exceed 64 KiB.
	static QByteArray encode(const QJsonObject &msg);
	bool writeMessage(const QJsonObject &msg);
	bool writeLine(const QByteArray &line);
	void failPending(const QString &reason);
	void checkTimeouts();
	void scheduleRetry();
	void fitRenewToLease();
	void openSession();
	void onOpenTimeout();
	void sendRenew();
	void leaseLost(const QString &why);
	void protocolViolation(const char *what);
	void resetSession();
	void dropSocket();
	QString fullPipePath() const;

	QString m_pipeName;
	QLocalSocket *m_socket = nullptr;
	QSet<const void *> m_viewers;
	State m_state = State::Off;
	QString m_detail;
	QString m_leaseId;
	QString m_epoch;
	int m_restarts = 0;
	QString m_openRequest;
	QDateTime m_openSentAt;
	QString m_renewRequest;
	QDateTime m_renewSentAt;
	QDateTime m_leaseValidUntil;
	int m_leaseSeconds = 30;
	int m_handshakeTimeouts = 0;
	int m_leaseLosses = 0;
	int m_violations = 0;
	ControlSnapshot m_snapshot;
	ControlReply m_lastReply;
	QHash<QString, Pending> m_pending;
	QByteArray m_buffer;
	QTimer m_retry;
	QTimer m_renew;
	int m_renewBaseMs = 10000; // the usual renew period; shorter when the lease is short
	QTimer m_timeouts;
	QTimer m_openTimer;
	int m_backoffMs = 2000;
};

} // namespace spindle::music

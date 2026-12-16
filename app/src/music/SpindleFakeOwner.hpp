// SPDX-License-Identifier: GPL-2.0-or-later
//
// A test owner that speaks Spindle control protocol v1 over a named pipe,
// for automated QA only. It is entirely in memory: it never opens Spindle's
// database, never talks to Twitch or Apple Music and never sends a chat
// message. It listens only on a QA pipe name (never the production name) and
// simulates delivery so that every state the client must handle can be
// produced on demand:
//   queued -> placing -> confirming -> in_player (confirmed)
//   title containing "[uncertain]"  -> uncertain
//   title containing "[needs-look]" -> needs_look
//   title containing "[hold]"       -> stays queued
// restart() drops every client and starts a new session epoch with the same
// queue (as Spindle restarting with its database); dropClients() only cuts
// the connections (a reconnect).
#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QVector>

class QLocalServer;
class QLocalSocket;

namespace spindle::music {

class SpindleFakeOwner final : public QObject {
	Q_OBJECT

public:
	explicit SpindleFakeOwner(QObject *parent = nullptr);
	~SpindleFakeOwner() override;

	// Refuses the production name.
	bool listen(const QString &pipeName, QString *error);
	void close();
	void restart();
	void dropClients();
	// Holds every reply back (to produce a client-side timeout).
	void setSilent(bool silent) { m_silent = silent; }
	// Delivery step length.
	void setStepMs(int ms) { m_stepMs = ms; }
	// Stage 4 protocol checks: hold back only the session.open or only the
	// session.renew answers, shorten the lease, end the lease as if it had
	// lapsed, and write raw bytes to every client.
	void setSilentOpen(bool silent) { m_silentOpen = silent; }
	void setSilentRenew(bool silent) { m_silentRenew = silent; }
	void setLeaseSeconds(int seconds) { m_leaseSeconds = seconds; }
	// Answers every session.open with "unavailable" (no lease to give now).
	void setOpenUnavailable(bool unavailable) { m_openUnavailable = unavailable; }
	void revokeLease() { m_leaseHolder.clear(); }
	void sendRaw(const QByteArray &bytes);
	int renewConflicts() const { return m_renewConflicts; }
	int opensAnswered() const { return m_opensAnswered; }

	QString epoch() const { return m_epoch; }
	qint64 revision() const { return m_revision; }
	int handledChanges() const { return m_changes; }
	int duplicatesAnswered() const { return m_duplicates; }
	int clientCount() const { return m_clients.size(); }
	QJsonObject snapshotJson() const;

private:
	struct Item {
		QString id;
		QString title;
		QString artist;
		QString requester;
		QString state;
		bool explicitContent = false;
		QDateTime createdAt;
	};
	struct Client {
		QByteArray buffer;
		QString leaseId;
		bool subscribed = false;
	};

	void onNewConnection();
	void onReadyRead(QLocalSocket *socket);
	QJsonObject handle(QLocalSocket *socket, const QJsonObject &msg);
	QJsonObject reply(const QJsonObject &msg, const QString &result, const QString &reason,
			  const QJsonObject &payload = {}) const;
	void send(QLocalSocket *socket, const QJsonObject &msg);
	void broadcast();
	void advance(const QString &id);
	Item *find(const QString &id);
	void changed();

	QString m_pipeName;
	QLocalServer *m_server = nullptr;
	QHash<QLocalSocket *, Client> m_clients;
	QString m_epoch;
	qint64 m_revision = 1;
	QString m_leaseHolder; // lease id
	QDateTime m_leaseExpires;
	QVector<Item> m_items;
	QHash<QString, QJsonObject> m_idempotency; // key -> first reply (bounded)
	QStringList m_idempotencyOrder;
	bool m_requestsEnabled = true;
	int m_perUser = 3;
	int m_queueMax = 25;
	QString m_policy = QStringLiteral("allow");
	bool m_silent = false;
	bool m_silentOpen = false;
	bool m_openUnavailable = false;
	bool m_silentRenew = false;
	int m_leaseSeconds = 30;
	int m_renewConflicts = 0;
	int m_opensAnswered = 0;
	int m_stepMs = 300;
	int m_changes = 0;
	int m_duplicates = 0;
	int m_nextId = 1;
};

} // namespace spindle::music

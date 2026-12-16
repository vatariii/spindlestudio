// SPDX-License-Identifier: GPL-2.0-or-later
#include "music/SpindleFakeOwner.hpp"

#include "music/SpindleControl.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QTimer>
#include <QUuid>

namespace spindle::music {

namespace {

constexpr int kIdempotencyCache = 256;

QString newId()
{
	return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

bool isActive(const QString &state)
{
	return state == QLatin1String("queued") || state == QLatin1String("placing") ||
	       state == QLatin1String("confirming") || state == QLatin1String("in_player") ||
	       state == QLatin1String("needs_look") || state == QLatin1String("uncertain");
}

} // namespace

SpindleFakeOwner::SpindleFakeOwner(QObject *parent) : QObject(parent), m_epoch(newId()) {}

SpindleFakeOwner::~SpindleFakeOwner()
{
	close();
}

bool SpindleFakeOwner::listen(const QString &pipeName, QString *error)
{
	if (pipeName == SpindleControl::productionPipeName() || !pipeName.contains(QLatin1String(".qa-"))) {
		if (error)
			*error = QStringLiteral("The test owner listens only on a QA pipe name.");
		return false;
	}
	close();
	m_pipeName = pipeName;
	m_server = new QLocalServer(this);
	// Owner-only access: a DACL for the current user.
	m_server->setSocketOptions(QLocalServer::UserAccessOption);
	connect(m_server, &QLocalServer::newConnection, this, &SpindleFakeOwner::onNewConnection);
	if (!m_server->listen(pipeName)) {
		if (error)
			*error = m_server->errorString();
		delete m_server;
		m_server = nullptr;
		return false;
	}
	return true;
}

void SpindleFakeOwner::close()
{
	const auto clients = m_clients.keys();
	m_clients.clear();
	for (QLocalSocket *s : clients) {
		s->disconnect(this);
		s->abort();
		s->deleteLater();
	}
	if (m_server) {
		m_server->close();
		m_server->deleteLater();
		m_server = nullptr;
	}
	m_leaseHolder.clear();
}

void SpindleFakeOwner::restart()
{
	const QString name = m_pipeName;
	close();
	// A new process: new epoch, no lease, no idempotency memory; the queue
	// survives, as it would in Spindle's database.
	m_epoch = newId();
	m_idempotency.clear();
	m_idempotencyOrder.clear();
	QString error;
	listen(name, &error);
}

void SpindleFakeOwner::dropClients()
{
	const auto clients = m_clients.keys();
	m_clients.clear();
	for (QLocalSocket *s : clients) {
		s->disconnect(this);
		s->disconnectFromServer();
		s->deleteLater();
	}
	m_leaseHolder.clear();
}

void SpindleFakeOwner::onNewConnection()
{
	while (QLocalSocket *s = m_server->nextPendingConnection()) {
		m_clients.insert(s, Client{});
		connect(s, &QLocalSocket::readyRead, this, [this, s]() { onReadyRead(s); });
		connect(s, &QLocalSocket::disconnected, this, [this, s]() {
			const Client c = m_clients.take(s);
			if (!c.leaseId.isEmpty() && c.leaseId == m_leaseHolder)
				m_leaseHolder.clear();
			s->deleteLater();
		});
	}
}

void SpindleFakeOwner::onReadyRead(QLocalSocket *socket)
{
	if (!m_clients.contains(socket))
		return;
	Client &c = m_clients[socket];
	c.buffer += socket->readAll();
	for (;;) {
		const int nl = c.buffer.indexOf('\n');
		if (nl < 0) {
			if (c.buffer.size() > kSpindleControlMaxMessage)
				socket->abort();
			return;
		}
		const QByteArray line = c.buffer.left(nl);
		c.buffer.remove(0, nl + 1);
		const QJsonDocument doc = QJsonDocument::fromJson(line);
		if (!doc.isObject())
			continue;
		const QJsonObject msg = doc.object();
		const QString action = msg.value(QStringLiteral("action")).toString();
		const QJsonObject answer = handle(socket, msg);
		const bool held = m_silent || (m_silentOpen && action == QLatin1String("session.open")) ||
				  (m_silentRenew && action == QLatin1String("session.renew"));
		if (!held && !answer.isEmpty()) {
			if (action == QLatin1String("session.open"))
				++m_opensAnswered;
			send(socket, answer);
		}
		if (!m_clients.contains(socket))
			return;
	}
}

QJsonObject SpindleFakeOwner::reply(const QJsonObject &msg, const QString &result, const QString &reason,
				    const QJsonObject &payload) const
{
	QJsonObject r{{QStringLiteral("version"), kSpindleControlVersion},
		      {QStringLiteral("requestId"), msg.value(QStringLiteral("requestId"))},
		      {QStringLiteral("result"), result},
		      {QStringLiteral("revision"), double(m_revision)},
		      {QStringLiteral("reason"), reason},
		      {QStringLiteral("snapshot"), snapshotJson()}};
	if (!payload.isEmpty())
		r[QStringLiteral("payload")] = payload;
	return r;
}

SpindleFakeOwner::Item *SpindleFakeOwner::find(const QString &id)
{
	for (Item &i : m_items)
		if (i.id == id)
			return &i;
	return nullptr;
}

void SpindleFakeOwner::changed()
{
	++m_revision;
	++m_changes;
	broadcast();
}

QJsonObject SpindleFakeOwner::handle(QLocalSocket *socket, const QJsonObject &msg)
{
	if (msg.value(QStringLiteral("version")).toInt() != kSpindleControlVersion)
		return reply(msg, QStringLiteral("rejected"), QStringLiteral("Unsupported protocol version."));
	const QString action = msg.value(QStringLiteral("action")).toString();
	const QJsonObject p = msg.value(QStringLiteral("payload")).toObject();
	Client &client = m_clients[socket];
	const QDateTime now = QDateTime::currentDateTimeUtc();
	if (!m_leaseHolder.isEmpty() && m_leaseExpires.isValid() && m_leaseExpires < now)
		m_leaseHolder.clear();

	if (action == QLatin1String("session.open")) {
		// A client refused the lease stays read-only and still sees
		// snapshots (protocol), so its subscription counts either way (MUS-4).
		client.subscribed = p.value(QStringLiteral("subscribe")).toBool();
		if (m_openUnavailable)
			return reply(msg, QStringLiteral("unavailable"), QStringLiteral("QA: no lease to give right now."),
				     QJsonObject{{QStringLiteral("sessionEpoch"), m_epoch}});
		if (!m_leaseHolder.isEmpty() && m_leaseHolder != client.leaseId)
			return reply(msg, QStringLiteral("conflict"),
				     QStringLiteral("Another app holds the control lease. Showing the queue read-only."),
				     QJsonObject{{QStringLiteral("sessionEpoch"), m_epoch}});
		client.leaseId = newId();
		m_leaseHolder = client.leaseId;
		m_leaseExpires = now.addSecs(m_leaseSeconds);
		return reply(msg, QStringLiteral("accepted"), QString(),
			     QJsonObject{{QStringLiteral("leaseId"), client.leaseId},
					 {QStringLiteral("sessionEpoch"), m_epoch},
					 {QStringLiteral("leaseSeconds"), m_leaseSeconds}});
	}
	if (action == QLatin1String("queue.snapshot"))
		return reply(msg, QStringLiteral("accepted"), QString());

	const QString lease = msg.value(QStringLiteral("leaseId")).toString();
	if (action == QLatin1String("session.renew") || action == QLatin1String("session.close")) {
		if (lease.isEmpty() || lease != m_leaseHolder) {
			if (action == QLatin1String("session.renew"))
				++m_renewConflicts;
			return reply(msg, QStringLiteral("conflict"), QStringLiteral("The lease is not held."));
		}
		if (action == QLatin1String("session.close"))
			m_leaseHolder.clear();
		else
			m_leaseExpires = now.addSecs(m_leaseSeconds);
		return reply(msg, QStringLiteral("accepted"), QString());
	}

	// Changes: lease, idempotency, revision.
	if (lease.isEmpty() || lease != m_leaseHolder)
		return reply(msg, QStringLiteral("conflict"), QStringLiteral("Another app holds the control lease."));
	const QString key = msg.value(QStringLiteral("idempotencyKey")).toString();
	if (key.isEmpty())
		return reply(msg, QStringLiteral("rejected"), QStringLiteral("A change needs an idempotency key."));
	if (m_idempotency.contains(key)) {
		++m_duplicates;
		QJsonObject first = m_idempotency.value(key);
		first[QStringLiteral("requestId")] = msg.value(QStringLiteral("requestId"));
		first[QStringLiteral("duplicate")] = true;
		first[QStringLiteral("snapshot")] = snapshotJson();
		return first;
	}
	const QJsonValue expected = msg.value(QStringLiteral("expectedRevision"));
	if (expected.isDouble() && qint64(expected.toDouble()) != m_revision)
		return reply(msg, QStringLiteral("conflict"),
			     QStringLiteral("The queue changed since it was shown (revision %1, now %2). Nothing was changed.")
				     .arg(qint64(expected.toDouble()))
				     .arg(m_revision));

	QJsonObject answer;
	const QString id = p.value(QStringLiteral("id")).toString();
	Item *item = id.isEmpty() ? nullptr : find(id);
	auto notFound = [&]() { return reply(msg, QStringLiteral("rejected"), QStringLiteral("No such request.")); };

	if (action == QLatin1String("request.add")) {
		const QString title = p.value(QStringLiteral("title")).toString().trimmed().left(200);
		const QString artist = p.value(QStringLiteral("artist")).toString().trimmed().left(200);
		const QString requester = p.value(QStringLiteral("requester")).toString().trimmed().left(50);
		const bool explicitContent = p.value(QStringLiteral("explicit")).toBool();
		int active = 0;
		int mine = 0;
		bool same = false;
		for (const Item &i : m_items) {
			if (!isActive(i.state))
				continue;
			++active;
			mine += i.requester.compare(requester, Qt::CaseInsensitive) == 0 ? 1 : 0;
			same = same || (i.title.compare(title, Qt::CaseInsensitive) == 0 &&
					i.artist.compare(artist, Qt::CaseInsensitive) == 0);
		}
		if (title.isEmpty())
			answer = reply(msg, QStringLiteral("rejected"), QStringLiteral("No song was named."));
		else if (!m_requestsEnabled)
			answer = reply(msg, QStringLiteral("rejected"), QStringLiteral("Requests are off."));
		else if (explicitContent && m_policy == QLatin1String("block"))
			answer = reply(msg, QStringLiteral("rejected"), QStringLiteral("Explicit songs are not allowed."));
		else if (same)
			answer = reply(msg, QStringLiteral("rejected"), QStringLiteral("That song is already in the queue."));
		else if (m_queueMax > 0 && active >= m_queueMax)
			answer = reply(msg, QStringLiteral("rejected"), QStringLiteral("The queue is full."));
		else if (m_perUser > 0 && mine >= m_perUser)
			answer = reply(msg, QStringLiteral("rejected"),
				       QStringLiteral("%1 already has %2 songs in the queue.").arg(requester).arg(mine));
		else {
			Item i;
			i.id = QStringLiteral("r%1").arg(m_nextId++);
			i.title = title;
			i.artist = artist;
			i.requester = requester;
			i.explicitContent = explicitContent && m_policy != QLatin1String("clean");
			i.state = QStringLiteral("queued");
			i.createdAt = now;
			m_items.append(i);
			changed();
			if (!title.contains(QLatin1String("[hold]")))
				QTimer::singleShot(m_stepMs, this, [this, iid = i.id]() { advance(iid); });
			answer = reply(msg, QStringLiteral("accepted"), QString(), QJsonObject{{QStringLiteral("id"), i.id}});
		}
	} else if (action == QLatin1String("request.cancel")) {
		if (!item)
			return notFound();
		if (item->state != QLatin1String("queued"))
			answer = reply(msg, QStringLiteral("rejected"),
				       QStringLiteral("Only a request still waiting in line can be cancelled."));
		else {
			item->state = QStringLiteral("cancelled");
			changed();
			answer = reply(msg, QStringLiteral("accepted"), QString());
		}
	} else if (action == QLatin1String("request.remove")) {
		if (!item)
			return notFound();
		if (!isActive(item->state) || item->state == QLatin1String("placing") ||
		    item->state == QLatin1String("confirming"))
			answer = reply(msg, QStringLiteral("rejected"), QStringLiteral("It cannot be removed right now."));
		else if (item->state == QLatin1String("in_player") && !p.value(QStringLiteral("acknowledgePlayer")).toBool())
			answer = reply(msg, QStringLiteral("rejected"),
				       QStringLiteral("It is already in the player's Play Next; removing it needs your "
						      "acknowledgement that it stays there."));
		else {
			item->state = QStringLiteral("removed");
			changed();
			answer = reply(msg, QStringLiteral("accepted"), QString());
		}
	} else if (action == QLatin1String("request.markPlayed")) {
		if (!item)
			return notFound();
		if (item->state != QLatin1String("in_player"))
			answer = reply(msg, QStringLiteral("rejected"), QStringLiteral("Only a delivered song can be marked played."));
		else {
			item->state = QStringLiteral("played");
			changed();
			answer = reply(msg, QStringLiteral("accepted"), QString());
		}
	} else if (action == QLatin1String("request.resolve")) {
		if (!item)
			return notFound();
		const QString outcome = p.value(QStringLiteral("outcome")).toString();
		if (item->state != QLatin1String("needs_look") && item->state != QLatin1String("uncertain"))
			answer = reply(msg, QStringLiteral("rejected"), QStringLiteral("Nothing to resolve."));
		else if (outcome != QLatin1String("delivered") && outcome != QLatin1String("not_delivered"))
			answer = reply(msg, QStringLiteral("rejected"), QStringLiteral("Unknown outcome."));
		else {
			item->state = outcome == QLatin1String("delivered") ? QStringLiteral("in_player")
									    : QStringLiteral("removed");
			changed();
			answer = reply(msg, QStringLiteral("accepted"), QString());
		}
	} else if (action == QLatin1String("request.retry")) {
		if (!item)
			return notFound();
		if (item->state != QLatin1String("needs_look") && item->state != QLatin1String("uncertain"))
			answer = reply(msg, QStringLiteral("rejected"), QStringLiteral("Nothing to retry."));
		else {
			// Re-check only: never a second Play Next.
			item->state = QStringLiteral("confirming");
			item->title.remove(QStringLiteral(" [uncertain]")).remove(QStringLiteral(" [needs-look]"));
			changed();
			QTimer::singleShot(m_stepMs, this, [this, iid = item->id]() { advance(iid); });
			answer = reply(msg, QStringLiteral("accepted"), QString());
		}
	} else if (action == QLatin1String("requests.setEnabled")) {
		m_requestsEnabled = p.value(QStringLiteral("enabled")).toBool(true);
		changed();
		answer = reply(msg, QStringLiteral("accepted"), QString());
	} else if (action == QLatin1String("limits.set")) {
		const int perUser = p.value(QStringLiteral("perUser")).toInt(-1);
		const int queueMax = p.value(QStringLiteral("queueMax")).toInt(-1);
		if (perUser < 0 || perUser > 50 || queueMax < 0 || queueMax > 200)
			answer = reply(msg, QStringLiteral("rejected"), QStringLiteral("Limits out of range."));
		else {
			m_perUser = perUser;
			m_queueMax = queueMax;
			changed();
			answer = reply(msg, QStringLiteral("accepted"), QString());
		}
	} else if (action == QLatin1String("content.setPolicy")) {
		const QString policy = p.value(QStringLiteral("policy")).toString();
		if (policy != QLatin1String("allow") && policy != QLatin1String("clean") && policy != QLatin1String("block"))
			answer = reply(msg, QStringLiteral("rejected"), QStringLiteral("Unknown policy."));
		else {
			m_policy = policy;
			changed();
			answer = reply(msg, QStringLiteral("accepted"), QString());
		}
	} else {
		return reply(msg, QStringLiteral("rejected"), QStringLiteral("Unknown action."));
	}
	m_idempotency.insert(key, answer);
	m_idempotencyOrder.append(key);
	while (m_idempotencyOrder.size() > kIdempotencyCache)
		m_idempotency.remove(m_idempotencyOrder.takeFirst());
	return answer;
}

void SpindleFakeOwner::advance(const QString &id)
{
	Item *i = find(id);
	if (!i)
		return;
	if (i->state == QLatin1String("queued"))
		i->state = QStringLiteral("placing");
	else if (i->state == QLatin1String("placing"))
		i->state = QStringLiteral("confirming");
	else if (i->state == QLatin1String("confirming"))
		i->state = i->title.contains(QLatin1String("[uncertain]"))    ? QStringLiteral("uncertain")
			   : i->title.contains(QLatin1String("[needs-look]")) ? QStringLiteral("needs_look")
									      : QStringLiteral("in_player");
	else
		return;
	changed();
	if (i->state == QLatin1String("placing") || i->state == QLatin1String("confirming"))
		QTimer::singleShot(m_stepMs, this, [this, id]() { advance(id); });
}

QJsonObject SpindleFakeOwner::snapshotJson() const
{
	QJsonArray items;
	int position = 0;
	for (const Item &i : m_items) {
		const bool active = isActive(i.state);
		items.append(QJsonObject{{QStringLiteral("id"), i.id},
					 {QStringLiteral("position"), active ? ++position : 0},
					 {QStringLiteral("title"), i.title},
					 {QStringLiteral("artist"), i.artist},
					 {QStringLiteral("requester"), i.requester},
					 {QStringLiteral("state"), i.state},
					 {QStringLiteral("explicit"), i.explicitContent},
					 {QStringLiteral("createdAt"), i.createdAt.toString(Qt::ISODate)}});
	}
	return QJsonObject{{QStringLiteral("revision"), double(m_revision)},
			   {QStringLiteral("sessionEpoch"), m_epoch},
			   {QStringLiteral("requestsEnabled"), m_requestsEnabled},
			   {QStringLiteral("limits"),
			    QJsonObject{{QStringLiteral("perUser"), m_perUser}, {QStringLiteral("queueMax"), m_queueMax}}},
			   {QStringLiteral("contentPolicy"), m_policy},
			   {QStringLiteral("provider"), QStringLiteral("test")},
			   {QStringLiteral("items"), items}};
}

void SpindleFakeOwner::send(QLocalSocket *socket, const QJsonObject &msg)
{
	QByteArray line = QJsonDocument(msg).toJson(QJsonDocument::Compact);
	line.append('\n');
	socket->write(line);
	socket->flush();
}

void SpindleFakeOwner::sendRaw(const QByteArray &bytes)
{
	for (auto it = m_clients.begin(); it != m_clients.end(); ++it) {
		it.key()->write(bytes);
		it.key()->flush();
	}
}

void SpindleFakeOwner::broadcast()
{
	if (m_silent)
		return;
	const QJsonObject event{{QStringLiteral("version"), kSpindleControlVersion},
				{QStringLiteral("event"), QStringLiteral("snapshot")},
				{QStringLiteral("revision"), double(m_revision)},
				{QStringLiteral("snapshot"), snapshotJson()}};
	for (auto it = m_clients.begin(); it != m_clients.end(); ++it)
		if (it.value().subscribed)
			send(it.key(), event);
}

} // namespace spindle::music

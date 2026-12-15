// SPDX-License-Identifier: GPL-2.0-or-later
#include "music/SpindleControl.hpp"

#include "core/Log.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QUuid>

#include <memory>

#include <windows.h>

namespace spindle::music {

namespace {

constexpr int kReplyTimeoutMs = 5000;
constexpr int kRenewMs = 10000;
constexpr int kMaxBackoffMs = 60000;

QString newId()
{
	return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

// The user SID of a process token, as an owned buffer.
std::unique_ptr<BYTE[]> tokenUser(HANDLE process)
{
	HANDLE token = nullptr;
	if (!OpenProcessToken(process, TOKEN_QUERY, &token))
		return nullptr;
	DWORD size = 0;
	GetTokenInformation(token, TokenUser, nullptr, 0, &size);
	std::unique_ptr<BYTE[]> buf;
	if (size > 0) {
		buf.reset(new BYTE[size]);
		if (!GetTokenInformation(token, TokenUser, buf.get(), size, &size))
			buf.reset();
	}
	CloseHandle(token);
	return buf;
}

} // namespace

// --- items ------------------------------------------------------------------------------

bool ControlItem::active() const
{
	return state == QLatin1String("queued") || state == QLatin1String("placing") ||
	       state == QLatin1String("confirming") || state == QLatin1String("in_player") ||
	       state == QLatin1String("needs_look") || state == QLatin1String("uncertain");
}

QString ControlItem::stateLabel() const
{
	if (state == QLatin1String("queued"))
		return QStringLiteral("In line");
	if (state == QLatin1String("placing"))
		return QStringLiteral("Placing");
	if (state == QLatin1String("confirming"))
		return QStringLiteral("Confirming");
	if (state == QLatin1String("in_player"))
		return QStringLiteral("In Play Next");
	if (state == QLatin1String("needs_look"))
		return notSent ? QStringLiteral("Set aside") : QStringLiteral("Needs a look");
	if (state == QLatin1String("uncertain"))
		return QStringLiteral("Not confirmed");
	if (state == QLatin1String("played"))
		return QStringLiteral("Played");
	if (state == QLatin1String("cancelled"))
		return QStringLiteral("Cancelled");
	if (state == QLatin1String("removed"))
		return QStringLiteral("Removed");
	return state;
}

QString ControlItem::stateDetail() const
{
	if (state == QLatin1String("queued"))
		return QStringLiteral("Waiting in Spindle's queue. Not in the player yet.");
	if (state == QLatin1String("placing"))
		return QStringLiteral("Spindle is adding it to the player's Play Next.");
	if (state == QLatin1String("confirming"))
		return QStringLiteral("Spindle is checking that the player took it.");
	if (state == QLatin1String("in_player"))
		return QStringLiteral("Confirmed in the player's Play Next. Removing it here does not take it out of the player.");
	if (state == QLatin1String("needs_look") && notSent)
		return QStringLiteral("Spindle set it aside before sending it: it is not in the player. Send it again from "
				      "Spindle's window, or remove it here.");
	if (state == QLatin1String("needs_look"))
		return QStringLiteral("Spindle could not tell whether the player took it. Check the player, then resolve it.");
	if (state == QLatin1String("uncertain"))
		return QStringLiteral("Spindle tried but could not confirm delivery. It may or may not be in Play Next.");
	return QString();
}

bool ControlItem::canCancel() const
{
	return state == QLatin1String("queued");
}

// Removing only takes a request off Spindle's list. A request that may or
// may not be in the player is resolved instead, so the streamer says which.
bool ControlItem::canRemove() const
{
	return state == QLatin1String("queued") || state == QLatin1String("in_player") ||
	       (state == QLatin1String("needs_look") && notSent);
}

// A read-only re-check, for a request that may already be in the player.
bool ControlItem::canRetry() const
{
	return state == QLatin1String("uncertain") || state == QLatin1String("confirming") ||
	       (state == QLatin1String("needs_look") && !notSent);
}

bool ControlItem::canResolve() const
{
	return state == QLatin1String("uncertain") || (state == QLatin1String("needs_look") && !notSent);
}

bool ControlItem::canMarkPlayed() const
{
	return state == QLatin1String("in_player");
}

ControlSnapshot ControlSnapshot::fromJson(const QJsonObject &o)
{
	ControlSnapshot s;
	if (o.isEmpty())
		return s;
	s.valid = true;
	s.raw = o;
	s.revision = qint64(o.value(QStringLiteral("revision")).toDouble());
	s.sessionEpoch = o.value(QStringLiteral("sessionEpoch")).toString();
	s.requestsEnabled = o.value(QStringLiteral("requestsEnabled")).toBool(true);
	const QJsonObject limits = o.value(QStringLiteral("limits")).toObject();
	s.perUserLimit = limits.value(QStringLiteral("perUser")).toInt();
	s.queueLimit = limits.value(QStringLiteral("queueMax")).toInt();
	const QJsonObject ranges = o.value(QStringLiteral("limitRanges")).toObject();
	auto range = [&ranges](const QString &key, int *lo, int *hi) {
		const QJsonArray r = ranges.value(key).toArray();
		if (r.size() != 2 || !r.at(0).isDouble() || !r.at(1).isDouble())
			return;
		const int a = r.at(0).toInt(), b = r.at(1).toInt();
		if (a >= 0 && b >= a && b <= 1000) {
			*lo = a;
			*hi = b;
		}
	};
	range(QStringLiteral("perUser"), &s.perUserMin, &s.perUserMax);
	range(QStringLiteral("queueMax"), &s.queueMin, &s.queueMax);
	s.contentPolicy = o.value(QStringLiteral("contentPolicy")).toString(QStringLiteral("allow"));
	s.contentPolicySupported = o.value(QStringLiteral("contentPolicySupported")).toBool(true);
	s.itemsTruncated = o.value(QStringLiteral("itemsTruncated")).toBool();
	s.provider = o.value(QStringLiteral("provider")).toString();
	for (const QJsonValue &v : o.value(QStringLiteral("items")).toArray()) {
		const QJsonObject i = v.toObject();
		ControlItem item;
		item.id = i.value(QStringLiteral("id")).toString();
		item.position = i.value(QStringLiteral("position")).toInt();
		item.title = i.value(QStringLiteral("title")).toString().left(300);
		item.artist = i.value(QStringLiteral("artist")).toString().left(300);
		item.requester = i.value(QStringLiteral("requester")).toString().left(100);
		item.state = i.value(QStringLiteral("state")).toString();
		item.explicitContent = i.value(QStringLiteral("explicit")).toBool();
		item.cleanVersion = i.value(QStringLiteral("clean")).toBool();
		item.notSent = item.state == QLatin1String("needs_look") && i.value(QStringLiteral("notSent")).toBool();
		item.streamer = i.value(QStringLiteral("streamer")).toBool();
		item.createdAt = QDateTime::fromString(i.value(QStringLiteral("createdAt")).toString(), Qt::ISODate);
		if (!item.id.isEmpty())
			s.items.append(item);
	}
	return s;
}

int ControlSnapshot::activeCount() const
{
	int n = 0;
	for (const ControlItem &i : items)
		n += i.active() ? 1 : 0;
	return n;
}

// --- client --------------------------------------------------------------------------------

SpindleControl::SpindleControl(QObject *parent) : QObject(parent), m_pipeName(productionPipeName())
{
	m_retry.setSingleShot(true);
	connect(&m_retry, &QTimer::timeout, this, &SpindleControl::tryConnect);
	m_renew.setInterval(kRenewMs);
	connect(&m_renew, &QTimer::timeout, this, [this]() {
		if (m_state == State::Connected)
			writeMessage(QJsonObject{{QStringLiteral("version"), kSpindleControlVersion},
						 {QStringLiteral("requestId"), newId()},
						 {QStringLiteral("action"), QStringLiteral("session.renew")},
						 {QStringLiteral("leaseId"), m_leaseId}});
	});
	m_timeouts.setInterval(500);
	connect(&m_timeouts, &QTimer::timeout, this, &SpindleControl::checkTimeouts);
}

SpindleControl::~SpindleControl()
{
	if (m_socket) {
		m_socket->disconnect(this);
		m_socket->abort();
	}
}

QString SpindleControl::productionPipeName()
{
	DWORD session = 0;
	ProcessIdToSessionId(GetCurrentProcessId(), &session);
	return QStringLiteral("Vatari.Spindle.control.v1.%1").arg(session);
}

void SpindleControl::setPipeName(const QString &name)
{
	if (name == m_pipeName)
		return;
	m_pipeName = name;
	if (m_socket) {
		m_socket->disconnect(this);
		m_socket->abort();
		m_socket->deleteLater();
		m_socket = nullptr;
	}
	failPending(QStringLiteral("The control connection was switched."));
	m_epoch.clear();
	m_snapshot = ControlSnapshot();
	m_backoffMs = 2000;
	m_retry.stop();
	// The state described the old pipe ("Reconnecting" to it, say): the new
	// one starts from nothing.
	setState(State::Off);
	if (!m_viewers.isEmpty())
		tryConnect();
}

void SpindleControl::setWanted(const void *viewer, bool wanted)
{
	const bool before = !m_viewers.isEmpty();
	if (wanted)
		m_viewers.insert(viewer);
	else
		m_viewers.remove(viewer);
	const bool after = !m_viewers.isEmpty();
	if (before == after)
		return;
	if (after) {
		m_backoffMs = 2000;
		tryConnect();
		return;
	}
	m_retry.stop();
	m_renew.stop();
	if (m_socket) {
		if (m_state == State::Connected && !m_leaseId.isEmpty())
			writeMessage(QJsonObject{{QStringLiteral("version"), kSpindleControlVersion},
						 {QStringLiteral("requestId"), newId()},
						 {QStringLiteral("action"), QStringLiteral("session.close")},
						 {QStringLiteral("leaseId"), m_leaseId}});
		m_socket->disconnect(this);
		m_socket->disconnectFromServer();
		m_socket->deleteLater();
		m_socket = nullptr;
	}
	failPending(QStringLiteral("The connection was closed."));
	m_leaseId.clear();
	setState(State::Off);
}

void SpindleControl::reconnectNow()
{
	m_backoffMs = 2000;
	if (!m_viewers.isEmpty() && (!m_socket || m_state != State::Connected))
		tryConnect();
}

QString SpindleControl::stateText() const
{
	switch (m_state) {
	case State::Off:
		return QStringLiteral("Not connected");
	case State::Unavailable:
		return QStringLiteral("Read-only");
	case State::Connecting:
		return QStringLiteral("Connecting");
	case State::Connected:
		return QStringLiteral("Control connected");
	case State::ReadOnly:
		return QStringLiteral("Another app has control");
	case State::Refused:
		return QStringLiteral("Control refused");
	case State::Lost:
		return QStringLiteral("Reconnecting");
	}
	return QString();
}

void SpindleControl::setState(State state, const QString &detail)
{
	const bool changed = state != m_state || detail != m_detail;
	m_state = state;
	m_detail = detail;
	if (changed)
		emit stateChanged(state);
}

void SpindleControl::tryConnect()
{
	if (m_viewers.isEmpty())
		return;
	if (m_socket) {
		m_socket->disconnect(this);
		m_socket->abort();
		m_socket->deleteLater();
	}
	m_buffer.clear();
	m_socket = new QLocalSocket(this);
	m_socket->setReadBufferSize(kSpindleControlMaxMessage * 4);
	connect(m_socket, &QLocalSocket::connected, this, &SpindleControl::onConnected);
	connect(m_socket, &QLocalSocket::disconnected, this, &SpindleControl::onDisconnected);
	connect(m_socket, &QLocalSocket::readyRead, this, &SpindleControl::onReadyRead);
	connect(m_socket, &QLocalSocket::errorOccurred, this, [this](QLocalSocket::LocalSocketError error) {
		if (error == QLocalSocket::ServerNotFoundError || error == QLocalSocket::ConnectionRefusedError) {
			if (m_state != State::Lost)
				setState(State::Unavailable,
					 QStringLiteral("Spindle is not offering control (it is closed, or Studio control is "
							"off in Spindle's Settings). The queue is shown read-only from "
							"Spindle's database."));
			scheduleRetry();
		} else if (error == QLocalSocket::PeerClosedError) {
			// handled by disconnected()
		} else {
			setState(State::Lost, m_socket ? m_socket->errorString() : QString());
			scheduleRetry();
		}
	});
	if (m_state == State::Off || m_state == State::Unavailable)
		setState(State::Connecting);
	m_socket->connectToServer(m_pipeName, QIODevice::ReadWrite);
}

void SpindleControl::scheduleRetry()
{
	if (m_viewers.isEmpty())
		return;
	m_retry.start(m_backoffMs);
	m_backoffMs = std::min(m_backoffMs * 2, kMaxBackoffMs);
}

bool SpindleControl::serverIsSameUserAndSession(quintptr pipeHandle, QString *why)
{
	auto fail = [why](const QString &text) {
		if (why)
			*why = text;
		return false;
	};
	ULONG pid = 0;
	if (!GetNamedPipeServerProcessId(reinterpret_cast<HANDLE>(pipeHandle), &pid) || pid == 0)
		return fail(QStringLiteral("The process serving the pipe could not be identified."));
	DWORD theirSession = 0;
	DWORD ourSession = 0;
	if (!ProcessIdToSessionId(pid, &theirSession) || !ProcessIdToSessionId(GetCurrentProcessId(), &ourSession))
		return fail(QStringLiteral("The Windows session of the pipe's process could not be read."));
	if (theirSession != ourSession)
		return fail(QStringLiteral("The pipe is served from another Windows session."));
	HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (!process)
		return fail(QStringLiteral("The pipe's process could not be inspected."));
	std::unique_ptr<BYTE[]> theirs = tokenUser(process);
	CloseHandle(process);
	std::unique_ptr<BYTE[]> ours = tokenUser(GetCurrentProcess());
	if (!theirs || !ours)
		return fail(QStringLiteral("The account of the pipe's process could not be read."));
	const auto *a = reinterpret_cast<TOKEN_USER *>(theirs.get());
	const auto *b = reinterpret_cast<TOKEN_USER *>(ours.get());
	if (!EqualSid(a->User.Sid, b->User.Sid))
		return fail(QStringLiteral("The pipe is served by another Windows account."));
	return true;
}

void SpindleControl::onConnected()
{
	QString why;
	if (!serverIsSameUserAndSession(quintptr(m_socket->socketDescriptor()), &why)) {
		log::warn("[spindle-control] refused pipe: %s", why.toUtf8().constData());
		m_socket->disconnect(this);
		m_socket->abort();
		m_socket->deleteLater();
		m_socket = nullptr;
		setState(State::Refused, why);
		scheduleRetry();
		return;
	}
	m_backoffMs = 2000;
	m_timeouts.start();
	openSession();
}

void SpindleControl::openSession()
{
	m_openRequest = newId();
	writeMessage(QJsonObject{{QStringLiteral("version"), kSpindleControlVersion},
				 {QStringLiteral("requestId"), m_openRequest},
				 {QStringLiteral("action"), QStringLiteral("session.open")},
				 {QStringLiteral("payload"),
				  QJsonObject{{QStringLiteral("client"), QStringLiteral("Spindle Studio")},
					      {QStringLiteral("subscribe"), true}}}});
}

void SpindleControl::onDisconnected()
{
	m_renew.stop();
	m_timeouts.stop();
	m_leaseId.clear();
	failPending(QStringLiteral("The connection to Spindle dropped before it answered."));
	if (m_socket) {
		m_socket->deleteLater();
		m_socket = nullptr;
	}
	if (m_viewers.isEmpty()) {
		setState(State::Off);
		return;
	}
	setState(State::Lost, QStringLiteral("The connection to Spindle dropped. Reconnecting."));
	m_backoffMs = 500;
	scheduleRetry();
}

void SpindleControl::onReadyRead()
{
	m_buffer += m_socket->readAll();
	for (;;) {
		const int nl = m_buffer.indexOf('\n');
		if (nl < 0) {
			if (m_buffer.size() > kSpindleControlMaxMessage) {
				log::warn("[spindle-control] message over 64 KiB; closing");
				m_socket->abort();
			}
			return;
		}
		const QByteArray line = m_buffer.left(nl);
		m_buffer.remove(0, nl + 1);
		if (line.size() > kSpindleControlMaxMessage)
			continue;
		QJsonParseError err{};
		const QJsonDocument doc = QJsonDocument::fromJson(line, &err);
		if (err.error != QJsonParseError::NoError || !doc.isObject())
			continue;
		handleMessage(doc.object());
	}
}

void SpindleControl::handleMessage(const QJsonObject &msg)
{
	if (msg.value(QStringLiteral("version")).toInt() != kSpindleControlVersion)
		return;
	// Pushed snapshot (subscription).
	if (msg.contains(QStringLiteral("event"))) {
		if (msg.value(QStringLiteral("event")).toString() == QLatin1String("snapshot")) {
			const ControlSnapshot s = ControlSnapshot::fromJson(msg.value(QStringLiteral("snapshot")).toObject());
			if (s.valid && s.revision >= m_snapshot.revision) {
				m_snapshot = s;
				emit snapshotChanged();
			}
		}
		return;
	}
	ControlReply reply;
	reply.requestId = msg.value(QStringLiteral("requestId")).toString();
	reply.result = msg.value(QStringLiteral("result")).toString();
	reply.revision = qint64(msg.value(QStringLiteral("revision")).toDouble());
	reply.reason = msg.value(QStringLiteral("reason")).toString().left(500);
	reply.duplicate = msg.value(QStringLiteral("duplicate")).toBool();
	reply.payload = msg.value(QStringLiteral("payload")).toObject();
	const QJsonObject snap = msg.value(QStringLiteral("snapshot")).toObject();
	if (!snap.isEmpty()) {
		const ControlSnapshot s = ControlSnapshot::fromJson(snap);
		if (s.valid && s.revision >= m_snapshot.revision) {
			m_snapshot = s;
			emit snapshotChanged();
		}
	}

	if (reply.requestId == m_openRequest) {
		m_openRequest.clear();
		const QString epoch = reply.payload.value(QStringLiteral("sessionEpoch")).toString();
		if (!m_epoch.isEmpty() && !epoch.isEmpty() && epoch != m_epoch) {
			++m_restarts;
			// A restarted owner may have reset its revision counter.
			m_snapshot = ControlSnapshot::fromJson(snap);
			emit snapshotChanged();
			emit ownerRestarted();
		}
		if (!epoch.isEmpty())
			m_epoch = epoch;
		if (reply.accepted()) {
			m_leaseId = reply.payload.value(QStringLiteral("leaseId")).toString();
			m_renew.start();
			setState(State::Connected);
		} else if (reply.result == QLatin1String("conflict")) {
			setState(State::ReadOnly, reply.reason.isEmpty()
							  ? QStringLiteral("Another app holds Spindle's control lease.")
							  : reply.reason);
			// Ask again later; the other client may let go.
			m_retry.start(15000);
		} else {
			setState(State::Refused, reply.reason);
		}
		return;
	}
	if (!m_pending.contains(reply.requestId))
		return; // renew/close acknowledgements, or a late answer already reported uncertain
	reply.action = m_pending.take(reply.requestId).action;
	if (reply.result.isEmpty())
		reply.result = QStringLiteral("uncertain");
	m_lastReply = reply;
	emit replied(reply);
}

void SpindleControl::writeMessage(const QJsonObject &msg)
{
	if (!m_socket || m_socket->state() != QLocalSocket::ConnectedState)
		return;
	QByteArray line = QJsonDocument(msg).toJson(QJsonDocument::Compact);
	if (line.size() > kSpindleControlMaxMessage)
		return;
	line.append('\n');
	m_socket->write(line);
	m_socket->flush();
}

QString SpindleControl::send(const QString &action, const QJsonObject &payload, const QString &idempotencyKey,
			     qint64 expectedRevision)
{
	const QString id = newId();
	ControlReply refused;
	refused.requestId = id;
	refused.action = action;
	if (m_state != State::Connected || !m_socket) {
		refused.result = QStringLiteral("unavailable");
		refused.reason = m_state == State::ReadOnly ? QStringLiteral("Another app holds Spindle's control lease.")
							     : QStringLiteral("Spindle's control interface is not connected.");
		m_lastReply = refused;
		QMetaObject::invokeMethod(this, [this, refused]() { emit replied(refused); }, Qt::QueuedConnection);
		return id;
	}
	QJsonObject msg{{QStringLiteral("version"), kSpindleControlVersion},
			{QStringLiteral("requestId"), id},
			{QStringLiteral("idempotencyKey"), idempotencyKey.isEmpty() ? newId() : idempotencyKey},
			{QStringLiteral("action"), action},
			{QStringLiteral("leaseId"), m_leaseId},
			{QStringLiteral("payload"), payload}};
	msg[QStringLiteral("expectedRevision")] = expectedRevision >= 0 ? QJsonValue(double(expectedRevision))
								       : QJsonValue(QJsonValue::Null);
	m_pending.insert(id, Pending{action, QDateTime::currentDateTimeUtc()});
	writeMessage(msg);
	return id;
}

void SpindleControl::failPending(const QString &reason)
{
	const auto pending = m_pending;
	m_pending.clear();
	for (auto it = pending.begin(); it != pending.end(); ++it) {
		ControlReply r;
		r.requestId = it.key();
		r.action = it.value().action;
		r.result = QStringLiteral("uncertain");
		r.reason = reason + QStringLiteral(" The change may or may not have happened; check the queue before "
						   "trying again.");
		m_lastReply = r;
		emit replied(r);
	}
}

void SpindleControl::checkTimeouts()
{
	const QDateTime now = QDateTime::currentDateTimeUtc();
	QStringList late;
	for (auto it = m_pending.begin(); it != m_pending.end(); ++it)
		if (it.value().sentAt.msecsTo(now) > kReplyTimeoutMs)
			late << it.key();
	for (const QString &id : late) {
		ControlReply r;
		r.requestId = id;
		r.action = m_pending.take(id).action;
		r.result = QStringLiteral("uncertain");
		r.reason = QStringLiteral("Spindle did not answer within 5 seconds. The change may or may not have "
					  "happened; check the queue before trying again.");
		m_lastReply = r;
		emit replied(r);
	}
}

} // namespace spindle::music

// SPDX-License-Identifier: GPL-2.0-or-later
#include "twitch/WebSocketClient.hpp"

#include "core/Log.hpp"
#include "twitch/TwitchHttp.hpp"

#include <QCryptographicHash>
#include <QHash>
#include <QPointer>
#include <QRandomGenerator>
#include <QSslError>
#include <QSslSocket>
#include <QStringDecoder>

#include <cstring>

namespace spindle::twitch {

namespace ws {

namespace {
const char *const kGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
constexpr qsizetype kMaxHandshakeBytes = 16 * 1024;
} // namespace

QByteArray encodeFrame(quint8 opcode, const QByteArray &payload, bool fin, const QByteArray &maskKey)
{
	const qsizetype len = payload.size();
	const bool masked = maskKey.size() == 4;
	const quint8 maskBit = masked ? 0x80 : 0x00;
	QByteArray out;
	out.reserve(len + 14);
	out.append(char((fin ? 0x80 : 0x00) | (opcode & 0x0F)));
	if (len < 126) {
		out.append(char(maskBit | quint8(len)));
	} else if (len <= 0xFFFF) {
		out.append(char(maskBit | 126));
		out.append(char((len >> 8) & 0xFF));
		out.append(char(len & 0xFF));
	} else {
		out.append(char(maskBit | 127));
		const quint64 l = quint64(len);
		for (int i = 7; i >= 0; --i)
			out.append(char((l >> (8 * i)) & 0xFF));
	}
	if (!masked) {
		out.append(payload);
		return out;
	}
	out.append(maskKey);
	const qsizetype start = out.size();
	out.append(payload);
	char *d = out.data() + start;
	for (qsizetype i = 0; i < len; ++i)
		d[i] = char(d[i] ^ maskKey.at(i % 4));
	return out;
}

QByteArray encodeClientFrame(quint8 opcode, const QByteArray &payload, bool fin)
{
	const quint32 r = QRandomGenerator::system()->generate();
	QByteArray mask(4, '\0');
	mask[0] = char((r >> 24) & 0xFF);
	mask[1] = char((r >> 16) & 0xFF);
	mask[2] = char((r >> 8) & 0xFF);
	mask[3] = char(r & 0xFF);
	return encodeFrame(opcode, payload, fin, mask);
}

QByteArray closePayload(quint16 code, const QString &reason)
{
	QByteArray out;
	out.append(char((code >> 8) & 0xFF));
	out.append(char(code & 0xFF));
	QString r = reason.left(60);
	QByteArray utf8 = r.toUtf8();
	while (utf8.size() > 123 && !r.isEmpty()) {
		r.chop(1);
		utf8 = r.toUtf8();
	}
	out.append(utf8);
	return out;
}

QByteArray acceptKeyFor(const QByteArray &secWebSocketKey)
{
	return QCryptographicHash::hash(secWebSocketKey + QByteArray(kGuid), QCryptographicHash::Sha1).toBase64();
}

QByteArray makeClientKey()
{
	quint32 words[4];
	QRandomGenerator::system()->fillRange(words);
	return QByteArray(reinterpret_cast<const char *>(words), int(sizeof(words))).toBase64();
}

QByteArray buildHandshakeRequest(const QUrl &url, const QByteArray &key)
{
	QByteArray resource = url.path(QUrl::FullyEncoded).toUtf8();
	if (resource.isEmpty())
		resource = "/";
	if (url.hasQuery())
		resource += '?' + url.query(QUrl::FullyEncoded).toUtf8();
	QByteArray host = url.host(QUrl::FullyEncoded).toUtf8();
	if (host.contains(':'))
		host = '[' + host + ']';
	const bool secure = url.scheme().compare(QLatin1String("wss"), Qt::CaseInsensitive) == 0;
	const int defaultPort = secure ? 443 : 80;
	if (url.port(defaultPort) != defaultPort)
		host += ':' + QByteArray::number(url.port());
	QByteArray req;
	req += "GET " + resource + " HTTP/1.1\r\n";
	req += "Host: " + host + "\r\n";
	req += "Upgrade: websocket\r\n";
	req += "Connection: Upgrade\r\n";
	req += "Sec-WebSocket-Key: " + key + "\r\n";
	req += "Sec-WebSocket-Version: 13\r\n";
	req += "User-Agent: SpindleStudio\r\n";
	req += "\r\n";
	return req;
}

bool verifyHandshakeResponse(const QByteArray &head, const QByteArray &key, QString *error)
{
	auto setError = [error](const QString &text) {
		if (error)
			*error = text;
		return false;
	};
	const QList<QByteArray> lines = head.split('\n');
	if (lines.isEmpty())
		return setError(QStringLiteral("Empty WebSocket handshake response."));
	const QByteArray status = lines.first().trimmed();
	const QList<QByteArray> parts = status.split(' ');
	if (parts.size() < 2 || !parts[0].startsWith("HTTP/1.1"))
		return setError(QStringLiteral("Unexpected WebSocket handshake response."));
	if (parts[1] != "101")
		return setError(QStringLiteral("The server answered HTTP %1 instead of opening a WebSocket.")
					.arg(QString::fromLatin1(parts[1].left(3))));
	// A header that appears more than once is one comma-separated list
	// (RFC 9110, 5.3), so repeated fields are combined, not overwritten.
	QHash<QByteArray, QByteArray> headers;
	for (int i = 1; i < lines.size(); ++i) {
		const QByteArray line = lines[i].trimmed();
		const qsizetype colon = line.indexOf(':');
		if (colon <= 0)
			continue;
		const QByteArray name = line.left(colon).trimmed().toLower();
		const QByteArray value = line.mid(colon + 1).trimmed();
		QByteArray &slot = headers[name];
		slot = slot.isEmpty() ? value : slot + ", " + value;
	}
	auto hasToken = [&headers](const char *name, const char *token) {
		for (const QByteArray &t : headers.value(name).split(','))
			if (t.trimmed().toLower() == token)
				return true;
		return false;
	};
	if (!hasToken("upgrade", "websocket"))
		return setError(QStringLiteral("The server did not upgrade to WebSocket."));
	if (!hasToken("connection", "upgrade"))
		return setError(QStringLiteral("The server did not confirm the connection upgrade."));
	if (headers.value("sec-websocket-accept") != acceptKeyFor(key))
		return setError(QStringLiteral("The server's Sec-WebSocket-Accept does not match."));
	if (!headers.value("sec-websocket-extensions").isEmpty())
		return setError(QStringLiteral("The server selected a WebSocket extension that was not offered."));
	if (!headers.value("sec-websocket-protocol").isEmpty())
		return setError(QStringLiteral("The server selected a WebSocket subprotocol that was not offered."));
	return true;
}

bool isValidUtf8(const QByteArray &bytes)
{
	QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
	const QString decoded = decoder(bytes);
	Q_UNUSED(decoded);
	return !decoder.hasError();
}

// --- FrameParser -----------------------------------------------------------

FrameParser::FrameParser(qint64 maxPayload) : m_maxPayload(maxPayload) {}

void FrameParser::reset()
{
	m_buf.clear();
	m_failCode = 0;
	m_failReason.clear();
}

void FrameParser::feed(const QByteArray &bytes)
{
	if (!m_failCode)
		m_buf.append(bytes);
}

void FrameParser::fail(quint16 code, const QString &reason)
{
	m_failCode = code;
	m_failReason = reason;
	m_buf.clear();
}

bool FrameParser::next(Frame *frame)
{
	if (m_failCode)
		return false;
	const qsizetype n = m_buf.size();
	if (n < 2)
		return false;
	const auto *p = reinterpret_cast<const uchar *>(m_buf.constData());
	const bool fin = (p[0] & 0x80) != 0;
	const quint8 rsv = p[0] & 0x70;
	const quint8 opcode = p[0] & 0x0F;
	const bool masked = (p[1] & 0x80) != 0;
	quint64 len = p[1] & 0x7F;
	qsizetype pos = 2;
	if (rsv) {
		fail(kCloseProtocolError, QStringLiteral("Reserved bits set without a negotiated extension."));
		return false;
	}
	const bool known = opcode == kOpContinuation || opcode == kOpText || opcode == kOpBinary || opcode == kOpClose ||
			   opcode == kOpPing || opcode == kOpPong;
	if (!known) {
		fail(kCloseProtocolError, QStringLiteral("Unknown WebSocket opcode %1.").arg(int(opcode)));
		return false;
	}
	const bool control = (opcode & 0x08) != 0;
	if (control && (!fin || len > 125)) {
		fail(kCloseProtocolError, QStringLiteral("Invalid control frame."));
		return false;
	}
	if (len == 126) {
		if (n < pos + 2)
			return false;
		len = (quint64(p[2]) << 8) | quint64(p[3]);
		pos += 2;
	} else if (len == 127) {
		if (n < pos + 8)
			return false;
		len = 0;
		for (int i = 0; i < 8; ++i)
			len = (len << 8) | quint64(p[pos + i]);
		pos += 8;
		if (len & (quint64(1) << 63)) {
			fail(kCloseProtocolError, QStringLiteral("Invalid frame length."));
			return false;
		}
	}
	// Checked from the header alone, before buffering the payload.
	if (len > quint64(m_maxPayload)) {
		fail(kCloseTooBig, QStringLiteral("Frame larger than the 1 MiB limit."));
		return false;
	}
	uchar mask[4] = {0, 0, 0, 0};
	if (masked) {
		if (n < pos + 4)
			return false;
		std::memcpy(mask, p + pos, 4);
		pos += 4;
	}
	if (quint64(n - pos) < len)
		return false;
	frame->fin = fin;
	frame->opcode = opcode;
	frame->masked = masked;
	frame->payload = m_buf.mid(pos, qsizetype(len));
	if (masked) {
		char *d = frame->payload.data();
		for (qsizetype i = 0; i < frame->payload.size(); ++i)
			d[i] = char(uchar(d[i]) ^ mask[i % 4]);
	}
	m_buf.remove(0, pos + qsizetype(len));
	return true;
}

// --- MessageReader ---------------------------------------------------------

MessageReader::MessageReader(bool rejectMaskedFrames, qint64 maxMessage)
	: m_parser(maxMessage),
	  m_rejectMasked(rejectMaskedFrames),
	  m_maxMessage(maxMessage)
{
}

void MessageReader::reset()
{
	m_parser.reset();
	m_inMessage = false;
	m_messageOpcode = 0;
	m_message.clear();
	m_stopped = false;
}

Event MessageReader::failure(quint16 code, const QString &reason)
{
	m_stopped = true;
	m_message.clear();
	m_inMessage = false;
	Event e;
	e.kind = Event::Kind::Error;
	e.code = code;
	e.reason = reason;
	return e;
}

QList<Event> MessageReader::feed(const QByteArray &bytes)
{
	QList<Event> out;
	if (m_stopped)
		return out;
	m_parser.feed(bytes);
	Frame f;
	while (m_parser.next(&f)) {
		if (f.masked && m_rejectMasked) {
			out << failure(kCloseProtocolError, QStringLiteral("The server sent a masked frame."));
			return out;
		}
		switch (f.opcode) {
		case kOpPing: {
			Event e;
			e.kind = Event::Kind::Ping;
			e.data = f.payload;
			out << e;
			break;
		}
		case kOpPong: {
			Event e;
			e.kind = Event::Kind::Pong;
			e.data = f.payload;
			out << e;
			break;
		}
		case kOpClose: {
			if (f.payload.size() == 1) {
				out << failure(kCloseProtocolError, QStringLiteral("Invalid close frame."));
				return out;
			}
			Event e;
			e.kind = Event::Kind::Close;
			if (f.payload.size() >= 2) {
				const auto *p = reinterpret_cast<const uchar *>(f.payload.constData());
				e.code = quint16((quint16(p[0]) << 8) | quint16(p[1]));
				e.reason = QString::fromUtf8(f.payload.mid(2));
			} else {
				e.code = kCloseNoStatus;
			}
			m_stopped = true;
			out << e;
			return out;
		}
		case kOpText:
		case kOpBinary:
			if (m_inMessage) {
				out << failure(kCloseProtocolError, QStringLiteral("A new message started before the last ended."));
				return out;
			}
			if (!f.fin) {
				m_inMessage = true;
				m_messageOpcode = f.opcode;
				m_message = f.payload;
				break;
			}
			m_messageOpcode = f.opcode;
			m_message = f.payload;
			Q_FALLTHROUGH();
		case kOpContinuation:
			if (f.opcode == kOpContinuation) {
				if (!m_inMessage) {
					out << failure(kCloseProtocolError, QStringLiteral("Continuation frame without a message."));
					return out;
				}
				if (qint64(m_message.size()) + qint64(f.payload.size()) > m_maxMessage) {
					out << failure(kCloseTooBig, QStringLiteral("Message larger than the 1 MiB limit."));
					return out;
				}
				m_message += f.payload;
				if (!f.fin)
					break;
			}
			{
				Event e;
				e.kind = m_messageOpcode == kOpText ? Event::Kind::Text : Event::Kind::Binary;
				e.data = m_message;
				m_message.clear();
				m_inMessage = false;
				if (e.kind == Event::Kind::Text && !isValidUtf8(e.data)) {
					out << failure(kCloseInvalidPayload, QStringLiteral("Text message is not valid UTF-8."));
					return out;
				}
				out << e;
			}
			break;
		default:
			break;
		}
	}
	if (m_parser.failed())
		out << failure(m_parser.failCode(), m_parser.failReason());
	return out;
}

} // namespace ws

// --- WebSocketClient -------------------------------------------------------

WebSocketClient::WebSocketClient(QObject *parent) : QObject(parent), m_reader(true)
{
	m_connectTimer.setSingleShot(true);
	connect(&m_connectTimer, &QTimer::timeout, this, [this]() {
		fail(ws::kCloseAbnormal, QStringLiteral("Timed out connecting to %1.").arg(m_url.host()));
	});
	m_closeTimer.setSingleShot(true);
	connect(&m_closeTimer, &QTimer::timeout, this, [this]() { finish(m_closeCode, m_closeReason); });
}

WebSocketClient::~WebSocketClient()
{
	abort();
}

bool WebSocketClient::open(const QUrl &url, int connectTimeoutMs)
{
	abort();
	const QString scheme = url.scheme().toLower();
	const bool secure = scheme == QLatin1String("wss");
	const bool plainLoopback = scheme == QLatin1String("ws") && http::isLoopbackHost(url.host());
	if (!url.isValid() || url.host().isEmpty() || !(secure || plainLoopback)) {
		log::warn("[ws] refusing to connect: only wss:// (or ws:// on loopback) is allowed");
		return false;
	}
	if (secure && !QSslSocket::supportsSsl()) {
		log::error("[ws] TLS is not available (the Qt TLS backend plugin is missing)");
		return false;
	}
	m_url = url;
	m_secure = secure;
	m_state = State::Connecting;
	m_closeSent = false;
	m_closeCode = ws::kCloseAbnormal;
	m_closeReason.clear();
	m_handshake.clear();
	m_reader.reset();
	m_key = ws::makeClientKey();

	m_socket = new QSslSocket(this);
	if (secure)
		connect(m_socket, &QSslSocket::encrypted, this, &WebSocketClient::onTransportReady);
	else
		connect(m_socket, &QAbstractSocket::connected, this, &WebSocketClient::onTransportReady);
	connect(m_socket, &QIODevice::readyRead, this, &WebSocketClient::onReadyRead);
	connect(m_socket, &QAbstractSocket::errorOccurred, this, &WebSocketClient::onSocketError);
	connect(m_socket, &QAbstractSocket::disconnected, this,
		[this]() { finish(m_closeCode, m_closeReason.isEmpty() ? QStringLiteral("Connection closed.") : m_closeReason); });
	connect(m_socket, &QSslSocket::sslErrors, this, [](const QList<QSslError> &errors) {
		// Never ignored: the socket fails and errorOccurred reports it.
		if (!errors.isEmpty())
			log::warn("[ws] TLS certificate problem: %s", errors.first().errorString().toUtf8().constData());
	});
	m_connectTimer.start(connectTimeoutMs);
	const quint16 port = quint16(url.port(secure ? 443 : 80));
	if (secure)
		m_socket->connectToHostEncrypted(url.host(), port); // SNI and peer verification use the host
	else
		m_socket->connectToHost(url.host(), port);
	return true;
}

void WebSocketClient::close(quint16 code, const QString &reason)
{
	switch (m_state) {
	case State::Open:
		sendFrame(ws::kOpClose, ws::closePayload(code, reason));
		m_closeSent = true;
		m_closeCode = code;
		m_closeReason = reason;
		m_state = State::Closing;
		m_closeTimer.start(3000);
		break;
	case State::Connecting:
	case State::Handshaking:
		finish(code, reason);
		break;
	case State::Idle:
	case State::Closing:
	case State::Closed:
		break;
	}
}

void WebSocketClient::abort()
{
	m_connectTimer.stop();
	m_closeTimer.stop();
	teardownSocket();
	if (m_state != State::Idle)
		m_state = State::Closed;
}

void WebSocketClient::teardownSocket()
{
	if (!m_socket)
		return;
	QSslSocket *s = m_socket;
	m_socket = nullptr;
	s->disconnect(this);
	s->abort();
	s->deleteLater();
}

void WebSocketClient::onTransportReady()
{
	if (m_state != State::Connecting || !m_socket)
		return;
	m_state = State::Handshaking;
	m_socket->write(ws::buildHandshakeRequest(m_url, m_key));
}

void WebSocketClient::onReadyRead()
{
	if (!m_socket)
		return;
	const QByteArray data = m_socket->readAll();
	if (m_state == State::Handshaking) {
		m_handshake += data;
		const qsizetype end = m_handshake.indexOf("\r\n\r\n");
		if (end < 0) {
			if (m_handshake.size() > ws::kMaxHandshakeBytes)
				fail(ws::kCloseProtocolError, QStringLiteral("WebSocket handshake response too large."));
			return;
		}
		const QByteArray head = m_handshake.left(end);
		const QByteArray rest = m_handshake.mid(end + 4);
		m_handshake.clear();
		QString error;
		if (!ws::verifyHandshakeResponse(head, m_key, &error)) {
			fail(ws::kCloseProtocolError, error);
			return;
		}
		m_connectTimer.stop();
		m_state = State::Open;
		QPointer<WebSocketClient> self(this);
		emit connected();
		if (!self || m_state != State::Open)
			return;
		if (!rest.isEmpty())
			processFrames(rest);
		return;
	}
	if (m_state == State::Open || m_state == State::Closing)
		processFrames(data);
}

void WebSocketClient::processFrames(const QByteArray &bytes)
{
	const QList<ws::Event> events = m_reader.feed(bytes);
	QPointer<WebSocketClient> self(this);
	for (const ws::Event &e : events) {
		if (!self || !m_socket)
			return;
		switch (e.kind) {
		case ws::Event::Kind::Text:
			if (m_state == State::Open)
				emit textMessage(QString::fromUtf8(e.data));
			break;
		case ws::Event::Kind::Binary:
			log::warn("[ws] ignored a binary message");
			break;
		case ws::Event::Kind::Ping:
			if (m_state == State::Open)
				sendFrame(ws::kOpPong, e.data);
			break;
		case ws::Event::Kind::Pong:
			break;
		case ws::Event::Kind::Close:
			m_closeCode = e.code;
			m_closeReason = e.reason;
			if (!m_closeSent) {
				// Echo the peer's code, then let the TCP connection end.
				sendFrame(ws::kOpClose,
					  e.code == ws::kCloseNoStatus ? QByteArray() : ws::closePayload(e.code, QString()));
				m_closeSent = true;
			}
			m_state = State::Closing;
			m_closeTimer.start(2000);
			m_socket->disconnectFromHost();
			return;
		case ws::Event::Kind::Error:
			fail(e.code, e.reason);
			return;
		}
	}
}

void WebSocketClient::sendFrame(quint8 opcode, const QByteArray &payload)
{
	if (m_socket)
		m_socket->write(ws::encodeClientFrame(opcode, payload));
}

void WebSocketClient::onSocketError()
{
	if (!m_socket)
		return;
	if (m_socket->error() == QAbstractSocket::RemoteHostClosedError) {
		finish(m_closeCode,
		       m_closeReason.isEmpty() ? QStringLiteral("The server closed the connection.") : m_closeReason);
		return;
	}
	fail(ws::kCloseAbnormal, QStringLiteral("Connection failed: %1").arg(m_socket->errorString()));
}

void WebSocketClient::fail(quint16 code, const QString &message)
{
	if (m_state == State::Closed || m_state == State::Idle)
		return;
	log::warn("[ws] %s", message.toUtf8().constData());
	if (m_socket && m_state == State::Open && !m_closeSent) {
		sendFrame(ws::kOpClose, ws::closePayload(code, message));
		m_closeSent = true;
		m_socket->flush();
	}
	QPointer<WebSocketClient> self(this);
	emit errorOccurred(message);
	if (!self)
		return;
	finish(code, message);
}

void WebSocketClient::finish(int code, const QString &reason)
{
	if (m_state == State::Closed || m_state == State::Idle)
		return;
	m_state = State::Closed;
	m_connectTimer.stop();
	m_closeTimer.stop();
	teardownSocket();
	emit closed(code, reason);
}

} // namespace spindle::twitch

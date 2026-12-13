// SPDX-License-Identifier: GPL-2.0-or-later
//
// Minimal RFC 6455 WebSocket client over QSslSocket, just enough for Twitch
// EventSub (QtWebSockets is not part of the build).
//
//  - wss:// only (TLS on port 443 by default, SNI and certificate checks use
//    the URL host); ws:// is accepted for loopback hosts only, for tests.
//  - HTTP/1.1 Upgrade with a random Sec-WebSocket-Key; the server's
//    Sec-WebSocket-Accept is verified; no extensions or subprotocols.
//  - Client frames are masked with a fresh random key per frame.
//  - Text messages (fragmented or not) up to 1 MiB; larger ones close the
//    connection with 1009. Invalid UTF-8 closes with 1007.
//  - Ping is answered with Pong. The client never sends data frames of its
//    own (EventSub treats inbound traffic as an error, close code 4001).
//  - Close frames are echoed and their code reported through closed().
//
// The framing code is free functions and plain classes so it can be tested
// offline (see TwitchSelfTest).
#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>

class QSslSocket;

namespace spindle::twitch {

namespace ws {

constexpr qint64 kMaxMessageBytes = 1024 * 1024;

constexpr quint8 kOpContinuation = 0x0;
constexpr quint8 kOpText = 0x1;
constexpr quint8 kOpBinary = 0x2;
constexpr quint8 kOpClose = 0x8;
constexpr quint8 kOpPing = 0x9;
constexpr quint8 kOpPong = 0xA;

constexpr quint16 kCloseNormal = 1000;
constexpr quint16 kCloseGoingAway = 1001;
constexpr quint16 kCloseProtocolError = 1002;
constexpr quint16 kCloseNoStatus = 1005;
constexpr quint16 kCloseAbnormal = 1006;
constexpr quint16 kCloseInvalidPayload = 1007;
constexpr quint16 kCloseTooBig = 1009;

// One frame. maskKey must be 4 bytes (masked) or empty (unmasked).
QByteArray encodeFrame(quint8 opcode, const QByteArray &payload, bool fin, const QByteArray &maskKey);
// A client frame masked with a random key.
QByteArray encodeClientFrame(quint8 opcode, const QByteArray &payload, bool fin = true);
// Close frame payload: 2-byte code + UTF-8 reason (kept within 123 bytes).
QByteArray closePayload(quint16 code, const QString &reason);
// base64(SHA-1(key + RFC 6455 GUID)).
QByteArray acceptKeyFor(const QByteArray &secWebSocketKey);
// base64 of 16 random bytes.
QByteArray makeClientKey();
QByteArray buildHandshakeRequest(const QUrl &url, const QByteArray &key);
// Checks the response head (status line + headers, without the blank line).
bool verifyHandshakeResponse(const QByteArray &head, const QByteArray &key, QString *error);
bool isValidUtf8(const QByteArray &bytes);

struct Frame {
	bool fin = true;
	quint8 opcode = 0;
	bool masked = false;
	QByteArray payload; // unmasked
};

// Incremental frame parser. Feed bytes in any chunking; pull frames with next().
class FrameParser {
public:
	explicit FrameParser(qint64 maxPayload = kMaxMessageBytes);
	void reset();
	void feed(const QByteArray &bytes);
	// The next complete frame; false when more bytes are needed or after a failure.
	bool next(Frame *frame);
	bool failed() const { return m_failCode != 0; }
	quint16 failCode() const { return m_failCode; }
	QString failReason() const { return m_failReason; }

private:
	void fail(quint16 code, const QString &reason);

	QByteArray m_buf;
	qint64 m_maxPayload;
	quint16 m_failCode = 0;
	QString m_failReason;
};

struct Event {
	enum class Kind { Text, Binary, Ping, Pong, Close, Error };
	Kind kind = Kind::Error;
	QByteArray data; // message, or ping/pong payload
	quint16 code = 0; // Close: peer's code (1005 when absent); Error: code to close with
	QString reason;
};

// Frames -> messages: reassembles fragments, validates control frames,
// enforces the message size limit and (for text) UTF-8.
class MessageReader {
public:
	explicit MessageReader(bool rejectMaskedFrames = true, qint64 maxMessage = kMaxMessageBytes);
	void reset();
	QList<Event> feed(const QByteArray &bytes);
	bool stopped() const { return m_stopped; }

private:
	Event failure(quint16 code, const QString &reason);

	FrameParser m_parser;
	bool m_rejectMasked;
	qint64 m_maxMessage;
	bool m_inMessage = false;
	quint8 m_messageOpcode = 0;
	QByteArray m_message;
	bool m_stopped = false; // after a Close or an Error nothing more is read
};

} // namespace ws

class WebSocketClient final : public QObject {
	Q_OBJECT

public:
	enum class State { Idle, Connecting, Handshaking, Open, Closing, Closed };
	static constexpr int kDefaultConnectTimeoutMs = 15000;

	explicit WebSocketClient(QObject *parent = nullptr);
	~WebSocketClient() override;

	// Starts connecting. Returns false (and emits nothing) for a refused URL.
	// The connect timeout covers TCP, TLS and the HTTP upgrade.
	bool open(const QUrl &url, int connectTimeoutMs = kDefaultConnectTimeoutMs);
	// Sends a close frame and waits briefly for the server to finish.
	void close(quint16 code = ws::kCloseNormal, const QString &reason = QString());
	// Drops the connection immediately. Does not emit closed().
	void abort();

	State state() const { return m_state; }
	QUrl url() const { return m_url; }

signals:
	void connected();
	void textMessage(const QString &message);
	// Emitted once per open(): the peer's close code (4000-4007 for EventSub),
	// a local protocol code (1002, 1007, 1009) or 1006 for a lost connection.
	void closed(int code, const QString &reason);
	void errorOccurred(const QString &message);

private:
	void onTransportReady();
	void onReadyRead();
	void onSocketError();
	void processFrames(const QByteArray &bytes);
	void sendFrame(quint8 opcode, const QByteArray &payload);
	void fail(quint16 code, const QString &message);
	void finish(int code, const QString &reason);
	void teardownSocket();

	QSslSocket *m_socket = nullptr;
	QUrl m_url;
	bool m_secure = true;
	State m_state = State::Idle;
	QByteArray m_key;
	QByteArray m_handshake;
	ws::MessageReader m_reader;
	QTimer m_connectTimer;
	QTimer m_closeTimer;
	bool m_closeSent = false;
	int m_closeCode = ws::kCloseAbnormal;
	QString m_closeReason;
};

} // namespace spindle::twitch

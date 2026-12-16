// SPDX-License-Identifier: GPL-2.0-or-later
#include "twitch/TwitchSelfTest.hpp"

#include "core/Log.hpp"
#include "twitch/EventSubClient.hpp"
#include "twitch/TwitchEvents.hpp"
#include "twitch/TwitchHttp.hpp"
#include "twitch/TwitchScopes.hpp"
#include "twitch/WebSocketClient.hpp"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QUrl>

namespace spindle::twitch {

namespace {

class Checker {
public:
	explicit Checker(QStringList *log) : m_log(log) {}

	void check(bool ok, const QString &name, const QString &detail = QString())
	{
		if (!ok)
			++m_failures;
		if (m_log)
			m_log->append(ok ? QStringLiteral("PASS: %1").arg(name)
					 : QStringLiteral("FAIL: %1%2").arg(name, detail.isEmpty() ? QString()
										     : QStringLiteral(" — ") + detail));
	}
	int failures() const { return m_failures; }

private:
	QStringList *m_log;
	int m_failures = 0;
};

QByteArray patternPayload(int size)
{
	QByteArray b(size, '\0');
	for (int i = 0; i < size; ++i)
		b[i] = char('a' + (i % 26));
	return b;
}

// Feeds bytes in chunks of `chunk` (1 = byte by byte).
QList<ws::Event> feedChunked(ws::MessageReader &reader, const QByteArray &bytes, int chunk)
{
	QList<ws::Event> out;
	for (qsizetype i = 0; i < bytes.size(); i += chunk)
		out += reader.feed(bytes.mid(i, chunk));
	return out;
}

QString isoNow(qint64 secondsAgo = 0)
{
	return QDateTime::currentDateTimeUtc().addSecs(-secondsAgo).toString(Qt::ISODateWithMs);
}

// RFC 3339 with nanoseconds, the way Twitch sends it.
QString isoNowNanos()
{
	QString s = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); // ...ss.zzzZ
	s.chop(1);
	return s + QStringLiteral("456789Z");
}

QByteArray eventSubMessage(const QString &id, const QString &messageType, const QString &timestamp,
			   const QJsonObject &payload)
{
	QJsonObject metadata;
	metadata.insert(QStringLiteral("message_id"), id);
	metadata.insert(QStringLiteral("message_type"), messageType);
	metadata.insert(QStringLiteral("message_timestamp"), timestamp);
	QJsonObject root;
	root.insert(QStringLiteral("metadata"), metadata);
	root.insert(QStringLiteral("payload"), payload);
	return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

QJsonObject notificationPayload(const QString &type, const QString &version, const QJsonObject &event)
{
	QJsonObject sub;
	sub.insert(QStringLiteral("id"), QStringLiteral("fake-subscription-0001"));
	sub.insert(QStringLiteral("type"), type);
	sub.insert(QStringLiteral("version"), version);
	sub.insert(QStringLiteral("status"), QStringLiteral("enabled"));
	QJsonObject payload;
	payload.insert(QStringLiteral("subscription"), sub);
	payload.insert(QStringLiteral("event"), event);
	return payload;
}

QJsonObject fakeBroadcaster(QJsonObject event)
{
	event.insert(QStringLiteral("broadcaster_user_id"), QStringLiteral("00000000"));
	event.insert(QStringLiteral("broadcaster_user_login"), QStringLiteral("fake_channel"));
	event.insert(QStringLiteral("broadcaster_user_name"), QStringLiteral("Fake_Channel"));
	return event;
}

void checkWebSocket(Checker &c)
{
	using namespace ws;

	// RFC 6455 section 1.3 handshake vector.
	c.check(acceptKeyFor(QByteArrayLiteral("dGhlIHNhbXBsZSBub25jZQ==")) == QByteArrayLiteral("s3pPLMBiTxaQ9kYGzzhZRbK+xOo="),
		QStringLiteral("Sec-WebSocket-Accept matches the RFC 6455 vector"));

	// RFC 6455 section 5.7 frame vectors.
	const QByteArray mask = QByteArray::fromHex("37fa213d");
	c.check(encodeFrame(kOpText, QByteArrayLiteral("Hello"), true, QByteArray()) == QByteArray::fromHex("810548656c6c6f"),
		QStringLiteral("unmasked text frame matches the RFC 6455 example"));
	const QByteArray maskedHello = encodeFrame(kOpText, QByteArrayLiteral("Hello"), true, mask);
	c.check(maskedHello == QByteArray::fromHex("818537fa213d7f9f4d5158"),
		QStringLiteral("masked text frame matches the RFC 6455 example"));

	{
		MessageReader reader(false);
		const QList<Event> ev = reader.feed(maskedHello);
		c.check(ev.size() == 1 && ev[0].kind == Event::Kind::Text && ev[0].data == "Hello",
			QStringLiteral("masked frame round trip"));
	}
	{
		const QByteArray payload = patternPayload(300);
		const QByteArray frame = encodeClientFrame(kOpText, payload);
		const bool header = frame.size() == 2 + 2 + 4 + 300 && quint8(frame[1]) == (0x80 | 126) &&
				    quint8(frame[2]) == 0x01 && quint8(frame[3]) == 0x2C;
		MessageReader reader(false);
		const QList<Event> ev = feedChunked(reader, frame, 7);
		c.check(header && ev.size() == 1 && ev[0].data == payload,
			QStringLiteral("16-bit length frame (300 bytes) round trip in 7-byte chunks"));
	}
	{
		const QByteArray payload = patternPayload(70000);
		const QByteArray frame = encodeClientFrame(kOpText, payload);
		const bool header = frame.size() == 2 + 8 + 4 + 70000 && quint8(frame[1]) == (0x80 | 127);
		MessageReader reader(false);
		const QList<Event> ev = feedChunked(reader, frame, 1000);
		c.check(header && ev.size() == 1 && ev[0].data == payload,
			QStringLiteral("64-bit length frame (70000 bytes) round trip in 1000-byte chunks"));
	}
	{
		QByteArray stream;
		stream += encodeClientFrame(kOpText, QByteArrayLiteral("Hel"), false);
		stream += encodeClientFrame(kOpContinuation, QByteArrayLiteral("lo "), false);
		stream += encodeClientFrame(kOpPing, QByteArrayLiteral("abc"));
		stream += encodeClientFrame(kOpContinuation, QByteArrayLiteral("world"), true);
		MessageReader reader(false);
		const QList<Event> ev = feedChunked(reader, stream, 1);
		c.check(ev.size() == 2 && ev[0].kind == Event::Kind::Ping && ev[0].data == "abc" &&
				ev[1].kind == Event::Kind::Text && ev[1].data == "Hello world",
			QStringLiteral("fragmented message with an interleaved ping, fed byte by byte"));
	}
	{
		MessageReader reader(true);
		const QList<Event> ev = reader.feed(encodeFrame(kOpPing, QByteArrayLiteral("keep"), true, QByteArray()));
		const QByteArray pong = encodeClientFrame(kOpPong, ev.value(0).data);
		MessageReader echo(false);
		const QList<Event> back = echo.feed(pong);
		c.check(ev.size() == 1 && ev[0].kind == Event::Kind::Ping && back.size() == 1 &&
				back[0].kind == Event::Kind::Pong && back[0].data == "keep",
			QStringLiteral("ping is parsed and its pong carries the same payload"));
	}
	{
		MessageReader reader(true);
		const QList<Event> ev =
			reader.feed(encodeFrame(kOpClose, closePayload(4003, QStringLiteral("unused")), true, QByteArray()));
		c.check(ev.size() == 1 && ev[0].kind == Event::Kind::Close && ev[0].code == 4003 &&
				ev[0].reason == QLatin1String("unused") && reader.stopped(),
			QStringLiteral("close frame reports code 4003 and its reason"));
	}
	{
		MessageReader reader(true);
		const QList<Event> ev = reader.feed(maskedHello);
		c.check(ev.size() == 1 && ev[0].kind == Event::Kind::Error && ev[0].code == kCloseProtocolError,
			QStringLiteral("masked frame from the server is a protocol error (1002)"));
	}
	{
		// Header announcing 2 MiB; refused before any payload arrives.
		QByteArray header = QByteArray::fromHex("817f"); // FIN + text, 64-bit length follows
		const quint64 len = 2ull * 1024 * 1024;
		for (int i = 7; i >= 0; --i)
			header.append(char((len >> (8 * i)) & 0xFF));
		MessageReader reader(true);
		const QList<Event> ev = reader.feed(header);
		c.check(ev.size() == 1 && ev[0].kind == Event::Kind::Error && ev[0].code == kCloseTooBig,
			QStringLiteral("frame over 1 MiB is refused with 1009"));
	}
	{
		QByteArray stream;
		stream += encodeFrame(kOpText, patternPayload(700 * 1024), false, QByteArray());
		stream += encodeFrame(kOpContinuation, patternPayload(700 * 1024), true, QByteArray());
		MessageReader reader(true);
		const QList<Event> ev = reader.feed(stream);
		c.check(ev.size() == 1 && ev[0].kind == Event::Kind::Error && ev[0].code == kCloseTooBig,
			QStringLiteral("fragmented message over 1 MiB is refused with 1009"));
	}
	{
		MessageReader reader(true);
		const QList<Event> ev = reader.feed(encodeFrame(kOpText, QByteArray::fromHex("c328"), true, QByteArray()));
		c.check(ev.size() == 1 && ev[0].kind == Event::Kind::Error && ev[0].code == kCloseInvalidPayload,
			QStringLiteral("invalid UTF-8 text is refused with 1007"));
	}
	{
		const QByteArray key = makeClientKey();
		const QByteArray good = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
					"Sec-WebSocket-Accept: " +
					acceptKeyFor(key);
		const QByteArray bad = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
				       "Sec-WebSocket-Accept: AAAAAAAAAAAAAAAAAAAAAAAAAAA=";
		QString error;
		const bool goodOk = verifyHandshakeResponse(good, key, &error);
		const bool badOk = verifyHandshakeResponse(bad, key, &error);
		const bool http200 = verifyHandshakeResponse("HTTP/1.1 200 OK\r\nContent-Length: 0", key, &error);
		c.check(QByteArray::fromBase64(key).size() == 16 && goodOk && !badOk && !http200,
			QStringLiteral("handshake accepts only a matching Sec-WebSocket-Accept on 101"));
		// Repeated fields form one list (Stage 4, F-24): a later field must not
		// hide an earlier one.
		const QByteArray split = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
					 "Connection: keep-alive\r\nSec-WebSocket-Accept: " +
					 acceptKeyFor(key);
		const QByteArray twoAccepts = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
					      "Sec-WebSocket-Accept: AAAAAAAAAAAAAAAAAAAAAAAAAAA=\r\nSec-WebSocket-Accept: " +
					      acceptKeyFor(key);
		const QByteArray lateExtension = good + "\r\nSec-WebSocket-Extensions: permessage-deflate\r\n"
							"Sec-WebSocket-Extensions:";
		c.check(verifyHandshakeResponse(split, key, &error) && !verifyHandshakeResponse(twoAccepts, key, &error) &&
				!verifyHandshakeResponse(lateExtension, key, &error),
			QStringLiteral("repeated handshake headers are combined, not overwritten"));
	}
	{
		const QByteArray req =
			buildHandshakeRequest(QUrl(QStringLiteral("wss://eventsub.wss.twitch.tv/ws")), QByteArrayLiteral("abc"));
		c.check(req.startsWith("GET /ws HTTP/1.1\r\nHost: eventsub.wss.twitch.tv\r\n") &&
				req.contains("Sec-WebSocket-Version: 13\r\n") && req.endsWith("\r\n\r\n"),
			QStringLiteral("handshake request line and Host header"));
	}
}

void checkEventSub(Checker &c)
{
	const QDateTime parsed = parseEventSubTimestamp(QStringLiteral("2023-07-19T14:56:51.634234626Z"));
	c.check(parsed.isValid() && parsed.time().msec() == 634 && parsed.time().second() == 51,
		QStringLiteral("EventSub timestamps with nanoseconds parse"));

	EventSubClient client(nullptr); // offline: never connects
	client.setPermittedScopesForTesting(scopesForGroups(defaultFeatureGroupKeys()));
	QList<ActivityEvent> got;
	QObject::connect(&client, &EventSubClient::activity, &client, [&got](const ActivityEvent &e) { got << e; });

	QJsonObject session;
	session.insert(QStringLiteral("id"), QStringLiteral("fake-session-0001"));
	session.insert(QStringLiteral("status"), QStringLiteral("connected"));
	session.insert(QStringLiteral("keepalive_timeout_seconds"), 10);
	session.insert(QStringLiteral("reconnect_url"), QJsonValue::Null);
	QJsonObject welcomePayload;
	welcomePayload.insert(QStringLiteral("session"), session);
	const bool welcomed = client.handleMessageForTesting(
		eventSubMessage(QStringLiteral("fake-msg-welcome"), QStringLiteral("session_welcome"), isoNow(), welcomePayload));
	c.check(welcomed && client.state() == EventSubState::Live && client.sessionId() == QLatin1String("fake-session-0001") &&
			client.activeTypes().contains(QStringLiteral("channel.follow")),
		QStringLiteral("welcome starts a test session with the permitted types"));

	const bool keepalive = client.handleMessageForTesting(eventSubMessage(
		QStringLiteral("fake-msg-keepalive"), QStringLiteral("session_keepalive"), isoNow(), QJsonObject()));
	c.check(keepalive, QStringLiteral("keepalive accepted"));

	QJsonObject follow;
	follow.insert(QStringLiteral("user_id"), QStringLiteral("00000123"));
	follow.insert(QStringLiteral("user_login"), QStringLiteral("fake_viewer_123"));
	follow.insert(QStringLiteral("user_name"), QStringLiteral("Fake_Viewer_123"));
	follow.insert(QStringLiteral("followed_at"), isoNow());
	const QByteArray followMsg =
		eventSubMessage(QStringLiteral("fake-msg-follow-1"), QStringLiteral("notification"), isoNow(),
				notificationPayload(QStringLiteral("channel.follow"), QStringLiteral("2"), fakeBroadcaster(follow)));
	const bool followed = client.handleMessageForTesting(followMsg);
	client.drainQueue();
	c.check(followed && got.size() == 1 && got[0].type == QLatin1String("channel.follow") &&
			got[0].userLogin == QLatin1String("fake_viewer_123") && got[0].userName == QLatin1String("Fake_Viewer_123") &&
			got[0].id == QLatin1String("fake-msg-follow-1") && got[0].fake,
		QStringLiteral("channel.follow notification becomes a fake-marked activity event"));

	QJsonObject chatMessage;
	chatMessage.insert(QStringLiteral("text"), QStringLiteral("This is a fake test message."));
	QJsonObject chat;
	chat.insert(QStringLiteral("chatter_user_id"), QStringLiteral("00000456"));
	chat.insert(QStringLiteral("chatter_user_login"), QStringLiteral("fake_viewer_456"));
	chat.insert(QStringLiteral("chatter_user_name"), QStringLiteral("Fake_Viewer_456"));
	chat.insert(QStringLiteral("message_id"), QStringLiteral("fake-chat-0001"));
	chat.insert(QStringLiteral("message"), chatMessage);
	const bool chatted = client.handleMessageForTesting(
		eventSubMessage(QStringLiteral("fake-msg-chat-1"), QStringLiteral("notification"), isoNowNanos(),
				notificationPayload(QStringLiteral("channel.chat.message"), QStringLiteral("1"),
						    fakeBroadcaster(chat))));
	client.drainQueue();
	c.check(chatted && got.size() == 2 && got[1].type == QLatin1String("channel.chat.message") &&
			got[1].userLogin == QLatin1String("fake_viewer_456") &&
			got[1].text == QLatin1String("This is a fake test message."),
		QStringLiteral("channel.chat.message notification carries the chat text"));

	const bool duplicate = client.handleMessageForTesting(followMsg);
	client.drainQueue();
	c.check(!duplicate && got.size() == 2, QStringLiteral("duplicate message_id is dropped"));

	const bool stale = client.handleMessageForTesting(
		eventSubMessage(QStringLiteral("fake-msg-follow-old"), QStringLiteral("notification"), isoNow(11 * 60),
				notificationPayload(QStringLiteral("channel.follow"), QStringLiteral("2"), fakeBroadcaster(follow))));
	client.drainQueue();
	c.check(!stale && got.size() == 2, QStringLiteral("message older than 10 minutes is rejected"));

	QJsonObject reconnectSession;
	reconnectSession.insert(QStringLiteral("id"), QStringLiteral("fake-session-0002"));
	reconnectSession.insert(QStringLiteral("status"), QStringLiteral("reconnecting"));
	reconnectSession.insert(QStringLiteral("reconnect_url"),
				QStringLiteral("wss://eventsub.wss.twitch.tv/ws?fake-reconnect"));
	QJsonObject reconnectPayload;
	reconnectPayload.insert(QStringLiteral("session"), reconnectSession);
	const bool reconnect = client.handleMessageForTesting(eventSubMessage(
		QStringLiteral("fake-msg-reconnect"), QStringLiteral("session_reconnect"), isoNow(), reconnectPayload));
	c.check(reconnect && client.state() == EventSubState::Live,
		QStringLiteral("session_reconnect is handled without opening a connection in a test session"));

	QJsonObject revokedSub;
	revokedSub.insert(QStringLiteral("id"), QStringLiteral("fake-subscription-0001"));
	revokedSub.insert(QStringLiteral("type"), QStringLiteral("channel.follow"));
	revokedSub.insert(QStringLiteral("version"), QStringLiteral("2"));
	revokedSub.insert(QStringLiteral("status"), QStringLiteral("authorization_revoked"));
	QJsonObject revocationPayload;
	revocationPayload.insert(QStringLiteral("subscription"), revokedSub);
	QString revokedType;
	QString revokedStatus;
	QObject::connect(&client, &EventSubClient::revoked, &client,
			 [&revokedType, &revokedStatus](const QString &type, const QString &status) {
				 revokedType = type;
				 revokedStatus = status;
			 });
	const bool revocation = client.handleMessageForTesting(eventSubMessage(
		QStringLiteral("fake-msg-revocation"), QStringLiteral("revocation"), isoNow(), revocationPayload));
	c.check(revocation && client.revokedTypes().contains(QStringLiteral("channel.follow")) &&
			!client.activeTypes().contains(QStringLiteral("channel.follow")) &&
			revokedType == QLatin1String("channel.follow") && revokedStatus == QLatin1String("authorization_revoked"),
		QStringLiteral("revocation marks the type revoked"));

	// Queue bound: 600 events without draining keeps the newest 500.
	got.clear();
	for (int i = 0; i < 600; ++i) {
		QJsonObject cheer;
		cheer.insert(QStringLiteral("is_anonymous"), false);
		cheer.insert(QStringLiteral("user_login"), QStringLiteral("fake_viewer_%1").arg(i));
		cheer.insert(QStringLiteral("user_name"), QStringLiteral("Fake_Viewer_%1").arg(i));
		cheer.insert(QStringLiteral("bits"), 100);
		cheer.insert(QStringLiteral("message"), QStringLiteral("Cheer100 fake"));
		client.handleMessageForTesting(eventSubMessage(
			QStringLiteral("fake-msg-cheer-%1").arg(i), QStringLiteral("notification"), isoNow(),
			notificationPayload(QStringLiteral("channel.cheer"), QStringLiteral("1"), fakeBroadcaster(cheer))));
	}
	const int queued = client.queuedEvents();
	const int dropped = client.droppedEvents();
	const int drained = client.drainQueue();
	c.check(queued == EventSubClient::kQueueCapacity && dropped == 100 && drained == EventSubClient::kQueueCapacity &&
			got.size() == EventSubClient::kQueueCapacity && got.first().userLogin == QLatin1String("fake_viewer_100") &&
			got.first().amount == 100,
		QStringLiteral("event queue keeps the newest 500 and counts 100 drops"),
		QStringLiteral("queued %1, dropped %2, drained %3").arg(queued).arg(dropped).arg(drained));

	QJsonObject gift;
	gift.insert(QStringLiteral("is_anonymous"), true);
	gift.insert(QStringLiteral("total"), 5);
	gift.insert(QStringLiteral("tier"), QStringLiteral("1000"));
	const ActivityEvent giftEvent = activityFromNotification(QStringLiteral("channel.subscription.gift"), gift);
	QJsonObject raid;
	raid.insert(QStringLiteral("from_broadcaster_user_login"), QStringLiteral("fake_raider_789"));
	raid.insert(QStringLiteral("from_broadcaster_user_name"), QStringLiteral("Fake_Raider_789"));
	raid.insert(QStringLiteral("viewers"), 42);
	const ActivityEvent raidEvent = activityFromNotification(QStringLiteral("channel.raid"), raid);
	c.check(giftEvent.userName == QLatin1String("Anonymous") && giftEvent.amount == 5 &&
			giftEvent.detail == QLatin1String("Tier 1") && raidEvent.userLogin == QLatin1String("fake_raider_789") &&
			raidEvent.amount == 42 && activityFromNotification(QStringLiteral("fake.unknown"), raid).type.isEmpty(),
		QStringLiteral("gift, raid and unknown notification mapping"));
}

void checkScopes(Checker &c)
{
	const QStringList defaults = scopesForGroups(defaultFeatureGroupKeys());
	const QStringList expected = {QStringLiteral("bits:read"),
				      QStringLiteral("channel:read:redemptions"),
				      QStringLiteral("channel:read:stream_key"),
				      QStringLiteral("channel:read:subscriptions"),
				      QStringLiteral("moderator:read:followers"),
				      QStringLiteral("user:read:chat")};
	c.check(defaults == expected, QStringLiteral("default feature groups request exactly the six read scopes"),
		defaults.join(QLatin1Char(' ')));
	// Stage 3 adds opt-in write groups (send chat, moderation, rewards). The
	// invariant: a scope that can change something on Twitch belongs only to
	// a group marked write and off by default, so it is requested only after
	// the owner ticks that group; read groups hold read scopes only.
	const auto changes = [](const QString &scope) {
		return scope.contains(QLatin1String("manage")) || scope.contains(QLatin1String("edit")) ||
		       scope.contains(QLatin1String("write")) || scope.contains(QLatin1String("bot"));
	};
	bool writeGated = true;
	QStringList offenders;
	for (const FeatureGroup &g : featureGroups()) {
		bool groupChanges = false;
		for (const QString &s : g.scopes)
			groupChanges = groupChanges || changes(s);
		if (groupChanges && (!g.write || g.defaultOn)) {
			writeGated = false;
			offenders << g.key;
		}
		if (!g.write)
			for (const QString &s : g.scopes)
				if (!s.contains(QLatin1String(":read"))) {
					writeGated = false;
					offenders << g.key;
				}
	}
	for (const QString &s : defaults)
		if (changes(s)) {
			writeGated = false;
			offenders << s;
		}
	c.check(writeGated, QStringLiteral("write scopes only in opt-in groups that are off by default"),
		offenders.join(QLatin1Char(' ')));
	c.check(botScopes() == QStringList{QStringLiteral("user:write:chat")},
		QStringLiteral("the bot account only ever gets permission to send chat"),
		botScopes().join(QLatin1Char(' ')));

	const QStringList none = permittedEventTypes(QStringList());
	const QStringList bitsOnly = permittedEventTypes({QStringLiteral("bits:read")});
	c.check(none == scopeFreeEventTypes() && bitsOnly.contains(QStringLiteral("channel.cheer")) &&
			!bitsOnly.contains(QStringLiteral("channel.follow")) &&
			!bitsOnly.contains(QStringLiteral("channel.chat.message")),
		QStringLiteral("only types whose scope was granted are subscribed"));
	c.check(eventTypeVersion(QStringLiteral("channel.follow")) == QLatin1String("2") &&
			eventTypeVersion(QStringLiteral("channel.raid")) == QLatin1String("1"),
		QStringLiteral("subscription versions"));
}

void checkHttpHelpers(Checker &c)
{
	const QByteArray body = http::formBody({{QStringLiteral("client_id"), QStringLiteral("fakeclientid0000")},
						{QStringLiteral("scopes"), QStringLiteral("bits:read user:read:chat")}});
	c.check(body == QByteArrayLiteral("client_id=fakeclientid0000&scopes=bits%3Aread%20user%3Aread%3Achat"),
		QStringLiteral("form bodies are percent-encoded"), QString::fromLatin1(body));
	c.check(http::isAllowedEndpoint(QUrl(QStringLiteral("https://id.twitch.tv"))) &&
			http::isAllowedEndpoint(QUrl(QStringLiteral("http://127.0.0.1:8080"))) &&
			!http::isAllowedEndpoint(QUrl(QStringLiteral("http://id.twitch.tv"))) &&
			!http::isAllowedEndpoint(QUrl(QStringLiteral("ftp://127.0.0.1"))),
		QStringLiteral("credentials are only sent over https (or http on loopback)"));

	// Stage 4, F-09: an empty request bucket is a rate limit (retry after the
	// reset); any other 429 is a quota that waiting does not lift.
	const qint64 now = 1'700'000'000'000;
	http::Response limited;
	limited.status = 429;
	limited.headers = {{"Ratelimit-Limit", "800"}, {"ratelimit-remaining", "0"}, {"Ratelimit-Reset", "1700000005"}};
	http::Response quota;
	quota.status = 429;
	quota.headers = {{"Ratelimit-Remaining", "799"}};
	http::Response bare;
	bare.status = 429;
	c.check(limited.rateLimited() && limited.rateLimitResetMs(now) == 5000 && !quota.rateLimited() &&
			!bare.rateLimited() && bare.rateLimitResetMs(now, 1234) == 1234,
		QStringLiteral("429: rate limit (bucket empty, wait for the reset) is told apart from a quota"));
	http::Response far;
	far.headers = {{"Ratelimit-Reset", "1700009999"}};
	http::Response past;
	past.headers = {{"Ratelimit-Reset", "1600000000"}};
	c.check(far.rateLimitResetMs(now) == 60000 && past.rateLimitResetMs(now) == 1000,
		QStringLiteral("rate-limit waits are clamped to 1-60 s"));
	http::Response repeated;
	repeated.headers = {{"Vary", "Accept"}, {"vary", "Origin"}};
	c.check(repeated.header("VARY") == "Accept, Origin", QStringLiteral("repeated reply headers are joined"));
}

void checkRedaction(Checker &c)
{
	const QString fakeToken = QStringLiteral("FAKE-test-token-0000000000");
	log::registerSecret(fakeToken);
	const QString line = log::redact(QStringLiteral("request with token %1 and again %1").arg(fakeToken));
	c.check(!line.contains(fakeToken) && line.contains(QLatin1String("[redacted]")),
		QStringLiteral("registered token is redacted from log text"));
	log::forgetSecret(fakeToken);

	const QString shapes = log::redact(QStringLiteral("Authorization: OAuth FAKEoauthvalue0000 "
							  "device_code=FAKEdevicecode0000 "
							  "{\"refresh_token\":\"FAKErefresh00000000\"}"));
	c.check(!shapes.contains(QLatin1String("FAKEoauthvalue0000")) && !shapes.contains(QLatin1String("FAKEdevicecode0000")) &&
			!shapes.contains(QLatin1String("FAKErefresh00000000")),
		QStringLiteral("authorization headers, device codes and refresh tokens are redacted by shape"));
}

} // namespace

bool runTwitchSelfTests(QStringList *log)
{
	Checker c(log);
	checkWebSocket(c);
	checkEventSub(c);
	checkScopes(c);
	checkHttpHelpers(c);
	checkRedaction(c);
	if (log)
		log->append(QStringLiteral("Twitch self-test (contract v%1): %2")
				    .arg(kEventContractVersion)
				    .arg(c.failures() == 0 ? QStringLiteral("all checks passed")
							   : QStringLiteral("%1 check(s) failed").arg(c.failures())));
	return c.failures() == 0;
}

} // namespace spindle::twitch

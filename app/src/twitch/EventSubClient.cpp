// SPDX-License-Identifier: GPL-2.0-or-later
#include "twitch/EventSubClient.hpp"

#include "core/Log.hpp"
#include "twitch/TwitchApi.hpp"
#include "twitch/TwitchHttp.hpp"
#include "twitch/TwitchScopes.hpp"
#include "twitch/WebSocketClient.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>
#include <QPointer>
#include <QRandomGenerator>
#include <QRegularExpression>

#include <algorithm>
#include <initializer_list>
#include <iterator>

namespace spindle::twitch {

namespace {

const char *const kDefaultUrl = "wss://eventsub.wss.twitch.tv/ws";
constexpr int kDrainBatch = 50;
constexpr int kMaxTextChars = 500;
constexpr int kMaxNameChars = 64;

QDateTime nowUtc()
{
	return QDateTime::currentDateTimeUtc();
}

// User-provided text is shown as plain text only; control characters are
// replaced and the length is bounded.
QString cleanText(const QString &in, int maxChars)
{
	QString out;
	out.reserve(std::min<qsizetype>(in.size(), maxChars));
	for (const QChar c : in) {
		if (out.size() >= maxChars)
			break;
		out.append(c.category() == QChar::Other_Control ? QChar(u' ') : c);
	}
	return out.trimmed();
}

QString str(const QJsonObject &o, const char *key)
{
	return o.value(QLatin1String(key)).toString();
}

QString tierName(const QString &tier)
{
	if (tier == QLatin1String("1000"))
		return QStringLiteral("Tier 1");
	if (tier == QLatin1String("2000"))
		return QStringLiteral("Tier 2");
	if (tier == QLatin1String("3000"))
		return QStringLiteral("Tier 3");
	return tier;
}

QString validColor(const QString &c)
{
	static const QRegularExpression re(QStringLiteral("^#[0-9A-Fa-f]{6}$"));
	return re.match(c).hasMatch() ? c.toUpper() : QString();
}

// Emote and badge ids go into CDN URLs: only plain id characters pass.
QString safeId(const QString &id, int maxChars = 64)
{
	static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9_:-]+$"));
	return id.size() <= maxChars && re.match(id).hasMatch() ? id : QString();
}

constexpr int kMaxFragments = 120;
constexpr int kMaxBadges = 8;

// "/me" arrives as \x01ACTION text\x01 in the plain text.
bool stripAction(QString &text)
{
	if (text.startsWith(QLatin1String("\x01" "ACTION ")) && text.endsWith(QChar(1))) {
		text = text.mid(8, text.size() - 9);
		return true;
	}
	return false;
}

void readMessage(ActivityEvent &e, const QJsonObject &message)
{
	QString text = message.value(QStringLiteral("text")).toString();
	e.action = stripAction(text);
	e.text = cleanText(text, kMaxTextChars);
	const QJsonArray frags = message.value(QStringLiteral("fragments")).toArray();
	for (const QJsonValue &v : frags) {
		if (e.fragments.size() >= kMaxFragments)
			break;
		const QJsonObject f = v.toObject();
		ChatFragment out;
		QString ftext = f.value(QStringLiteral("text")).toString();
		if (e.action && e.fragments.isEmpty())
			stripAction(ftext);
		if (e.action && ftext.endsWith(QChar(1)))
			ftext.chop(1);
		out.text = cleanText(ftext, kMaxTextChars);
		if (ftext.startsWith(QLatin1Char(' ')) || ftext.endsWith(QLatin1Char(' '))) {
			// cleanText trims; keep the spaces between fragments.
			if (ftext.startsWith(QLatin1Char(' ')))
				out.text.prepend(QLatin1Char(' '));
			if (ftext.endsWith(QLatin1Char(' ')) && !out.text.isEmpty())
				out.text.append(QLatin1Char(' '));
		}
		const QString type = f.value(QStringLiteral("type")).toString();
		if (type == QLatin1String("emote")) {
			const QJsonObject em = f.value(QStringLiteral("emote")).toObject();
			out.emoteId = safeId(em.value(QStringLiteral("id")).toString());
			for (const QJsonValue &fmt : em.value(QStringLiteral("format")).toArray())
				if (fmt.toString() == QLatin1String("animated"))
					out.animated = true;
			out.kind = out.emoteId.isEmpty() ? ChatFragment::Kind::Text : ChatFragment::Kind::Emote;
		} else if (type == QLatin1String("cheermote")) {
			out.kind = ChatFragment::Kind::Cheermote;
			out.bits = f.value(QStringLiteral("cheermote")).toObject().value(QStringLiteral("bits")).toInt();
		} else if (type == QLatin1String("mention")) {
			out.kind = ChatFragment::Kind::Mention;
		}
		if (out.text.isEmpty() && out.kind == ChatFragment::Kind::Text)
			continue;
		e.fragments.append(out);
	}
}

void readBadges(ActivityEvent &e, const QJsonArray &badges)
{
	for (const QJsonValue &v : badges) {
		if (e.badges.size() >= kMaxBadges)
			break;
		const QJsonObject b = v.toObject();
		ChatBadge out;
		out.setId = safeId(b.value(QStringLiteral("set_id")).toString());
		out.id = safeId(b.value(QStringLiteral("id")).toString());
		out.info = cleanText(b.value(QStringLiteral("info")).toString(), 16);
		if (!out.setId.isEmpty() && !out.id.isEmpty())
			e.badges.append(out);
	}
}

QString describeRevocation(const QString &status)
{
	if (status == QLatin1String("user_removed"))
		return QStringLiteral("Revoked by Twitch: the account is no longer available.");
	if (status == QLatin1String("authorization_revoked"))
		return QStringLiteral("Revoked: the permission was withdrawn on Twitch. Sign in again to restore it.");
	if (status == QLatin1String("version_removed"))
		return QStringLiteral("Revoked: Twitch retired this event version.");
	return QStringLiteral("Revoked by Twitch (%1).").arg(status);
}

} // namespace

QDateTime parseEventSubTimestamp(const QString &text)
{
	static const QRegularExpression re(
		QStringLiteral(R"(^(\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2})(?:\.(\d+))?(Z|[+-]\d{2}:\d{2})$)"));
	const QRegularExpressionMatch m = re.match(text.trimmed());
	if (!m.hasMatch())
		return QDateTime();
	QDateTime dt = QDateTime::fromString(m.captured(1) + m.captured(3), Qt::ISODate);
	if (!dt.isValid())
		return QDateTime();
	const QString fraction = m.captured(2);
	if (!fraction.isEmpty())
		dt = dt.addMSecs(fraction.left(3).leftJustified(3, QLatin1Char('0')).toInt());
	return dt.toUTC();
}

ActivityEvent activityFromNotification(const QString &type, const QJsonObject &event)
{
	ActivityEvent e;
	auto user = [&e, &event](const char *loginKey, const char *nameKey) {
		e.userLogin = cleanText(str(event, loginKey), kMaxNameChars);
		e.userName = cleanText(str(event, nameKey), kMaxNameChars);
		if (e.userName.isEmpty())
			e.userName = e.userLogin;
	};
	auto anonymous = [&e]() {
		e.userLogin.clear();
		e.userName = QStringLiteral("Anonymous");
	};

	auto userId = [&e, &event](const char *idKey) { e.userId = safeId(str(event, idKey)); };
	auto target = [&e, &event]() {
		e.targetUserId = safeId(str(event, "target_user_id"));
		e.targetLogin = cleanText(str(event, "target_user_login"), kMaxNameChars);
		e.targetName = cleanText(str(event, "target_user_name"), kMaxNameChars);
		if (e.targetName.isEmpty())
			e.targetName = e.targetLogin;
	};
	auto shared = [&e, &event]() {
		const QString source = str(event, "source_broadcaster_user_id");
		e.sharedChat = !source.isEmpty() && source != str(event, "broadcaster_user_id");
	};

	if (type == QLatin1String("channel.chat.message")) {
		user("chatter_user_login", "chatter_user_name");
		userId("chatter_user_id");
		e.messageId = safeId(str(event, "message_id"), 80);
		readMessage(e, event.value(QStringLiteral("message")).toObject());
		readBadges(e, event.value(QStringLiteral("badges")).toArray());
		e.color = validColor(str(event, "color"));
		e.amount = event.value(QStringLiteral("cheer")).toObject().value(QStringLiteral("bits")).toInt();
		const QJsonObject reply = event.value(QStringLiteral("reply")).toObject();
		if (!reply.isEmpty()) {
			e.reply.parentMessageId = safeId(str(reply, "parent_message_id"), 80);
			e.reply.parentUserName = cleanText(str(reply, "parent_user_name"), kMaxNameChars);
			e.reply.parentText = cleanText(str(reply, "parent_message_body"), 140);
		}
		e.rewardId = safeId(str(event, "channel_points_custom_reward_id"), 80);
		e.detail = cleanText(str(event, "message_type"), 40);
		shared();
	} else if (type == QLatin1String("channel.chat.notification")) {
		if (event.value(QStringLiteral("chatter_is_anonymous")).toBool())
			anonymous();
		else {
			user("chatter_user_login", "chatter_user_name");
			userId("chatter_user_id");
		}
		e.messageId = safeId(str(event, "message_id"), 80);
		e.noticeType = cleanText(str(event, "notice_type"), 40);
		readMessage(e, event.value(QStringLiteral("message")).toObject());
		readBadges(e, event.value(QStringLiteral("badges")).toArray());
		e.color = validColor(str(event, "color"));
		// The system line ("X gifted 5 subs!") is Twitch's own text.
		e.detail = cleanText(str(event, "system_message"), 300);
		const QString nt = e.noticeType;
		const QJsonObject body = event.value(nt.startsWith(QLatin1String("shared_chat_"))
							     ? QStringLiteral("shared_chat_") + nt.mid(12)
							     : nt)
						 .toObject();
		const QJsonObject o = body.isEmpty() ? event.value(nt).toObject() : body;
		if (nt == QLatin1String("community_sub_gift")) {
			e.amount = o.value(QStringLiteral("total")).toInt();
			e.groupId = safeId(o.value(QStringLiteral("id")).toString(), 80);
		} else if (nt == QLatin1String("sub_gift")) {
			e.amount = 1;
			e.groupId = safeId(o.value(QStringLiteral("community_gift_id")).toString(), 80);
			e.targetLogin = cleanText(o.value(QStringLiteral("recipient_user_login")).toString(), kMaxNameChars);
			e.targetName = cleanText(o.value(QStringLiteral("recipient_user_name")).toString(), kMaxNameChars);
		} else if (nt == QLatin1String("resub")) {
			e.amount = o.value(QStringLiteral("cumulative_months")).toInt();
		} else if (nt == QLatin1String("raid")) {
			e.amount = o.value(QStringLiteral("viewer_count")).toInt();
		}
		shared();
	} else if (type == QLatin1String("channel.chat.message_delete")) {
		target();
		e.messageId = safeId(str(event, "message_id"), 80);
	} else if (type == QLatin1String("channel.chat.clear")) {
		user("broadcaster_user_login", "broadcaster_user_name");
	} else if (type == QLatin1String("channel.chat.clear_user_messages")) {
		target();
	} else if (type == QLatin1String("channel.channel_points_custom_reward_redemption.update")) {
		user("user_login", "user_name");
		userId("user_id");
		const QJsonObject reward = event.value(QStringLiteral("reward")).toObject();
		e.detail = cleanText(reward.value(QStringLiteral("title")).toString(), kMaxNameChars * 2);
		e.amount = reward.value(QStringLiteral("cost")).toInt();
		e.rewardId = safeId(reward.value(QStringLiteral("id")).toString(), 80);
		e.groupId = safeId(str(event, "id"), 80);
		e.status = cleanText(str(event, "status"), 20).toLower();
		e.text = cleanText(str(event, "user_input"), kMaxTextChars);
	} else if (type == QLatin1String("channel.channel_points_custom_reward.add") ||
		   type == QLatin1String("channel.channel_points_custom_reward.update") ||
		   type == QLatin1String("channel.channel_points_custom_reward.remove")) {
		user("broadcaster_user_login", "broadcaster_user_name");
		e.rewardId = safeId(str(event, "id"), 80);
		e.detail = cleanText(str(event, "title"), kMaxNameChars * 2);
		e.amount = event.value(QStringLiteral("cost")).toInt();
		e.status = event.value(QStringLiteral("is_enabled")).toBool() ? QStringLiteral("enabled")
										 : QStringLiteral("disabled");
	} else if (type == QLatin1String("channel.follow")) {
		user("user_login", "user_name");
		userId("user_id");
	} else if (type == QLatin1String("channel.subscribe")) {
		user("user_login", "user_name");
		userId("user_id");
		e.detail = tierName(str(event, "tier"));
		e.isGift = event.value(QStringLiteral("is_gift")).toBool();
		if (e.isGift)
			e.detail += QStringLiteral(" · gifted");
	} else if (type == QLatin1String("channel.subscription.message")) {
		user("user_login", "user_name");
		e.detail = tierName(str(event, "tier"));
		e.amount = event.value(QStringLiteral("cumulative_months")).toInt();
		e.text = cleanText(event.value(QStringLiteral("message")).toObject().value(QStringLiteral("text")).toString(),
				   kMaxTextChars);
	} else if (type == QLatin1String("channel.subscription.gift")) {
		if (event.value(QStringLiteral("is_anonymous")).toBool())
			anonymous();
		else
			user("user_login", "user_name");
		e.detail = tierName(str(event, "tier"));
		e.amount = event.value(QStringLiteral("total")).toInt();
	} else if (type == QLatin1String("channel.cheer")) {
		if (event.value(QStringLiteral("is_anonymous")).toBool())
			anonymous();
		else
			user("user_login", "user_name");
		e.amount = event.value(QStringLiteral("bits")).toInt();
		e.text = cleanText(str(event, "message"), kMaxTextChars);
	} else if (type == QLatin1String("channel.raid")) {
		user("from_broadcaster_user_login", "from_broadcaster_user_name");
		userId("from_broadcaster_user_id");
		e.amount = event.value(QStringLiteral("viewers")).toInt();
	} else if (type == QLatin1String("channel.channel_points_custom_reward_redemption.add")) {
		user("user_login", "user_name");
		userId("user_id");
		const QJsonObject reward = event.value(QStringLiteral("reward")).toObject();
		e.detail = cleanText(reward.value(QStringLiteral("title")).toString(), kMaxNameChars * 2);
		e.amount = reward.value(QStringLiteral("cost")).toInt();
		e.rewardId = safeId(reward.value(QStringLiteral("id")).toString(), 80);
		e.groupId = safeId(str(event, "id"), 80);
		e.status = cleanText(str(event, "status"), 20).toLower();
		e.text = cleanText(str(event, "user_input"), kMaxTextChars);
	} else if (type == QLatin1String("stream.online")) {
		user("broadcaster_user_login", "broadcaster_user_name");
		e.detail = cleanText(str(event, "type"), kMaxNameChars);
	} else if (type == QLatin1String("stream.offline")) {
		user("broadcaster_user_login", "broadcaster_user_name");
	} else {
		return ActivityEvent();
	}
	e.type = type;
	return e;
}

QString describeEventSubClose(int code)
{
	switch (code) {
	case 1000:
		return QStringLiteral("Connection closed");
	case 1006:
		return QStringLiteral("Connection lost");
	case 4000:
		return QStringLiteral("Twitch had an internal error");
	case 4001:
		return QStringLiteral("Twitch received unexpected data from Spindle Studio");
	case 4002:
		return QStringLiteral("Twitch's ping went unanswered");
	case 4003:
		return QStringLiteral("No subscription was created in time");
	case 4004:
		return QStringLiteral("The reconnect took too long");
	case 4005:
		return QStringLiteral("Network timeout");
	case 4006:
		return QStringLiteral("Network error");
	case 4007:
		return QStringLiteral("Invalid reconnect address");
	default:
		return QStringLiteral("Connection closed (code %1)").arg(code);
	}
}

// --- EventSubClient --------------------------------------------------------

EventSubClient::EventSubClient(TwitchApi *api, QObject *parent)
	: QObject(parent),
	  m_api(api),
	  m_url(QString::fromLatin1(kDefaultUrl))
{
	m_watchdog.setSingleShot(true);
	connect(&m_watchdog, &QTimer::timeout, this, [this]() {
		log::warn("[eventsub] no message within the keepalive window; reconnecting");
		scheduleReconnect(QStringLiteral("Twitch stopped sending keepalives"));
	});
	m_reconnectTimer.setSingleShot(true);
	connect(&m_reconnectTimer, &QTimer::timeout, this, [this]() { openFresh(true); });
	m_subPauseTimer.setSingleShot(true);
	connect(&m_subPauseTimer, &QTimer::timeout, this, [this]() { sendNextSubscriptions(); });
	m_drainTimer.setSingleShot(true);
	m_drainTimer.setInterval(0);
	connect(&m_drainTimer, &QTimer::timeout, this, [this]() { drainQueue(kDrainBatch); });
}

EventSubClient::~EventSubClient()
{
	m_running = false;
	teardown();
}

bool EventSubClient::setUrlForTesting(const QUrl &url)
{
	const QString scheme = url.scheme().toLower();
	const bool ok = url.isValid() && !url.host().isEmpty() &&
			(scheme == QLatin1String("wss") ||
			 (scheme == QLatin1String("ws") && http::isLoopbackHost(url.host())));
	if (!ok) {
		log::warn("[eventsub] test address refused: only wss://, or ws:// on a loopback address, is allowed");
		return false;
	}
	m_url = url;
	return true;
}

void EventSubClient::setPermittedScopesForTesting(const QStringList &grantedScopes)
{
	m_permitted = permittedEventTypes(grantedScopes);
}

void EventSubClient::setState(EventSubState state, const QString &detail)
{
	if (state == m_state && detail == m_detail)
		return;
	const bool changed = state != m_state;
	m_state = state;
	m_detail = detail;
	if (changed)
		log::info("[eventsub] state: %s", eventSubStateName(state).toUtf8().constData());
	emit stateChanged(state, detail);
}

void EventSubClient::connectToTwitch(const TwitchIdentity &identity, const QStringList &grantedScopes)
{
	teardown();
	m_identity = identity;
	m_permitted = permittedEventTypes(grantedScopes);
	m_active.clear();
	m_revoked.clear();
	m_attempt = 0;
	if (!m_api || !identity.isValid()) {
		m_running = false;
		setState(EventSubState::Failed, QStringLiteral("Not signed in to Twitch."));
		return;
	}
	m_running = true;
	log::info("[eventsub] starting; %d event type(s) permitted", int(m_permitted.size()));
	openFresh(false);
}

void EventSubClient::stop()
{
	const bool wasRunning = m_running;
	m_running = false;
	teardown();
	m_active.clear();
	if (wasRunning)
		log::info("[eventsub] stopped");
	setState(EventSubState::Disconnected, QString());
}

WebSocketClient *EventSubClient::createSocket()
{
	auto *socket = new WebSocketClient(this);
	connect(socket, &WebSocketClient::textMessage, this,
		[this, socket](const QString &text) { onSocketText(socket, text); });
	connect(socket, &WebSocketClient::closed, this,
		[this, socket](int code, const QString &reason) { onSocketClosed(socket, code, reason); });
	connect(socket, &WebSocketClient::connected, this, [this, socket]() {
		// The welcome has to follow promptly; the watchdog covers it.
		if (socket == m_current)
			armWatchdog();
	});
	return socket;
}

void EventSubClient::openFresh(bool reconnecting)
{
	teardown();
	if (!m_running)
		return;
	m_current = createSocket();
	if (!m_current->open(m_url)) {
		m_current->deleteLater();
		m_current = nullptr;
		m_running = false;
		setState(EventSubState::Failed, QStringLiteral("Could not open a secure connection to Twitch EventSub."));
		return;
	}
	setState(reconnecting ? EventSubState::Reconnecting : EventSubState::Connecting,
		 reconnecting ? QStringLiteral("Reconnecting to Twitch…") : QStringLiteral("Connecting to Twitch…"));
}

void EventSubClient::teardown()
{
	m_watchdog.stop();
	m_reconnectTimer.stop();
	++m_subGeneration; // late subscription results are ignored
	m_pendingSubs = 0;
	m_subQueue.clear();
	m_subsInFlight = 0;
	m_subPauseTimer.stop();
	for (WebSocketClient **slot : {&m_current, &m_next}) {
		if (WebSocketClient *s = *slot) {
			*slot = nullptr;
			s->disconnect(this);
			s->abort();
			s->deleteLater();
		}
	}
	m_sessionId.clear();
}

void EventSubClient::scheduleReconnect(const QString &why)
{
	teardown();
	if (!m_running)
		return;
	const int base = std::min(kMaxBackoffSec, 1 << std::min(m_attempt, 6));
	++m_attempt;
	// +-20 % jitter so clients do not reconnect in lockstep.
	const double jitter = 0.8 + 0.4 * QRandomGenerator::global()->generateDouble();
	const int delayMs = std::max(500, int(double(base) * 1000.0 * jitter));
	m_reconnectTimer.start(delayMs);
	log::info("[eventsub] %s; reconnecting in %d ms", why.toUtf8().constData(), delayMs);
	setState(EventSubState::Reconnecting,
		 QStringLiteral("%1. Reconnecting in %2 s.")
			 .arg(why, QString::number(std::max(1, (delayMs + 500) / 1000))));
}

void EventSubClient::armWatchdog()
{
	if (m_current)
		m_watchdog.start((m_keepaliveSec + kWatchdogSlackSec) * 1000);
}

void EventSubClient::onSocketText(WebSocketClient *socket, const QString &text)
{
	Source source = Source::Current;
	if (socket == m_current)
		source = Source::Current;
	else if (socket == m_next)
		source = Source::Next;
	else
		return; // a socket being replaced
	handleMessage(text.toUtf8(), source);
}

void EventSubClient::onSocketClosed(WebSocketClient *socket, int code, const QString &reason)
{
	Q_UNUSED(reason);
	if (socket == m_next) {
		m_next = nullptr;
		socket->disconnect(this);
		socket->deleteLater();
		log::warn("[eventsub] the reconnect connection failed (%d)", code);
		if (m_current && m_current->state() == WebSocketClient::State::Open) {
			setState(EventSubState::Live, QStringLiteral("Connected (moving to Twitch's new connection failed)"));
			return;
		}
		scheduleReconnect(describeEventSubClose(code));
		return;
	}
	if (socket != m_current)
		return;
	m_current = nullptr;
	socket->disconnect(this);
	socket->deleteLater();
	m_watchdog.stop();
	if (!m_running)
		return;
	log::warn("[eventsub] connection closed (%d)", code);
	if (m_next) {
		// Twitch closes the old connection once the new one is up.
		setState(EventSubState::Reconnecting, QStringLiteral("Moving to Twitch's new connection…"));
		m_watchdog.start((m_keepaliveSec + kWatchdogSlackSec) * 1000);
		return;
	}
	scheduleReconnect(describeEventSubClose(code));
}

// --- dispatch --------------------------------------------------------------

bool EventSubClient::handleMessageForTesting(const QByteArray &json)
{
	return handleMessage(json, Source::Injected);
}

bool EventSubClient::rememberMessageId(const QString &id)
{
	const auto it = m_recentIndex.find(id);
	if (it != m_recentIndex.end()) {
		// Seen: move to the most-recent end.
		m_recentOrder.splice(m_recentOrder.end(), m_recentOrder, it.value());
		return false;
	}
	m_recentOrder.push_back(id);
	m_recentIndex.insert(id, std::prev(m_recentOrder.end()));
	while (int(m_recentOrder.size()) > kDedupeCapacity) {
		m_recentIndex.remove(m_recentOrder.front());
		m_recentOrder.pop_front();
	}
	return true;
}

bool EventSubClient::handleMessage(const QByteArray &json, Source source)
{
	QJsonParseError parseError;
	const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
	if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
		log::warn("[eventsub] ignored a message that is not a JSON object");
		return false;
	}
	const QJsonObject root = doc.object();
	const QJsonObject metadata = root.value(QStringLiteral("metadata")).toObject();
	const QJsonObject payload = root.value(QStringLiteral("payload")).toObject();
	const QString id = str(metadata, "message_id");
	const QString type = str(metadata, "message_type");
	if (id.isEmpty() || type.isEmpty()) {
		log::warn("[eventsub] ignored a message without id or type");
		return false;
	}
	// Any message on the live connection proves it is alive.
	if (source == Source::Current)
		armWatchdog();

	const QDateTime timestamp = parseEventSubTimestamp(str(metadata, "message_timestamp"));
	if (!timestamp.isValid()) {
		log::warn("[eventsub] ignored a message without a valid timestamp");
		return false;
	}
	if (timestamp.secsTo(nowUtc()) > kMaxMessageAgeSec) {
		if (!m_clockWarned) {
			m_clockWarned = true;
			log::warn("[eventsub] rejected a message older than 10 minutes (if this repeats, check the Windows "
				  "clock)");
		}
		return false;
	}
	if (!rememberMessageId(id))
		return false; // at-least-once delivery: already handled

	if (type == QLatin1String("session_welcome"))
		return onWelcome(payload, source);
	if (type == QLatin1String("session_keepalive"))
		return true;
	if (type == QLatin1String("notification"))
		return onNotification(metadata, payload, timestamp, source == Source::Injected);
	if (type == QLatin1String("session_reconnect"))
		return onReconnect(payload, source);
	if (type == QLatin1String("revocation"))
		return onRevocation(payload);
	log::info("[eventsub] ignored message type %s", type.left(40).toUtf8().constData());
	return false;
}

bool EventSubClient::onWelcome(const QJsonObject &payload, Source source)
{
	const QJsonObject session = payload.value(QStringLiteral("session")).toObject();
	const QString sessionId = str(session, "id");
	if (sessionId.isEmpty())
		return false;
	const int keepalive = session.value(QStringLiteral("keepalive_timeout_seconds")).toInt(10);
	const int keepaliveSec = std::clamp(keepalive > 0 ? keepalive : 10, 10, 600);

	if (source == Source::Injected) {
		if (m_current || m_next) {
			log::warn("[eventsub] test welcome ignored: a real connection is active");
			return false;
		}
		m_sessionId = sessionId;
		m_keepaliveSec = keepaliveSec;
		m_active.clear();
		for (const QString &type : m_permitted) {
			if (m_revoked.contains(type))
				continue;
			m_active << type;
			emit subscriptionStatus(type, true, QStringLiteral("Test session: nothing was sent to Twitch."));
		}
		setState(EventSubState::Live, QStringLiteral("Test session (not connected to Twitch)"));
		return true;
	}

	m_keepaliveSec = keepaliveSec;
	if (source == Source::Next) {
		// session_reconnect finished: subscriptions carry over.
		WebSocketClient *old = m_current;
		m_current = m_next;
		m_next = nullptr;
		m_sessionId = sessionId;
		if (old) {
			old->disconnect(this);
			if (old->state() == WebSocketClient::State::Open) {
				connect(old, &WebSocketClient::closed, old, &QObject::deleteLater);
				old->close(ws::kCloseNormal, QString());
			} else {
				old->abort();
				old->deleteLater();
			}
		}
		armWatchdog();
		m_attempt = 0;
		log::info("[eventsub] moved to the new connection; subscriptions carried over");
		setState(EventSubState::Live,
			 QStringLiteral("Receiving %1 event type(s)").arg(m_active.size()));
		return true;
	}

	// Fresh connection: subscriptions must be created within 10 seconds.
	m_sessionId = sessionId;
	armWatchdog();
	createSubscriptions();
	return true;
}

QJsonObject EventSubClient::conditionFor(const QString &type) const
{
	QJsonObject c;
	const QString id = m_identity.id;
	if (type == QLatin1String("channel.raid")) {
		c.insert(QStringLiteral("to_broadcaster_user_id"), id);
		return c;
	}
	c.insert(QStringLiteral("broadcaster_user_id"), id);
	if (type.startsWith(QLatin1String("channel.chat.")))
		c.insert(QStringLiteral("user_id"), id); // the token user reads the chat
	else if (type == QLatin1String("channel.follow"))
		c.insert(QStringLiteral("moderator_user_id"), id);
	return c;
}

void EventSubClient::createSubscriptions()
{
	++m_subGeneration; // results from an earlier attempt are ignored
	m_active.clear();
	m_pendingSubs = 0;
	m_okSubs = 0;
	m_transientSubFailures = 0;
	QStringList types;
	for (const QString &type : m_permitted)
		if (!m_revoked.contains(type))
			types << type;
	if (types.isEmpty() || !m_api) {
		m_running = false;
		teardown();
		setState(EventSubState::Failed, QStringLiteral("There are no events this sign-in may receive."));
		return;
	}
	setState(EventSubState::Subscribing, QStringLiteral("Subscribing to %1 event type(s)…").arg(types.size()));
	m_pendingSubs = int(types.size());
	m_subQueue = types;
	m_subsInFlight = 0;
	m_subRateLimited.clear();
	m_subPauseTimer.stop();
	sendNextSubscriptions();
}

void EventSubClient::sendNextSubscriptions()
{
	if (!m_api || m_sessionId.isEmpty() || m_subPauseTimer.isActive())
		return;
	const int generation = m_subGeneration;
	const QString sessionId = m_sessionId;
	QPointer<EventSubClient> self(this);
	while (m_subsInFlight < kMaxSubsInFlight && !m_subQueue.isEmpty()) {
		const QString type = m_subQueue.takeFirst();
		++m_subsInFlight;
		m_api->createEventSubSubscription(
			type, eventTypeVersion(type), conditionFor(type), sessionId,
			[self, generation, type](const SubscriptionResult &result) {
				if (self)
					self->onSubscriptionResult(generation, type, result);
			});
	}
}

void EventSubClient::onSubscriptionResult(int generation, const QString &type, const SubscriptionResult &result)
{
	if (generation != m_subGeneration)
		return;
	m_subsInFlight = std::max(0, m_subsInFlight - 1);
	if (result.rateLimited && m_subRateLimited.value(type) < kMaxRateLimitRetries) {
		// Twitch did not process the request: ask again once the bucket refills.
		m_subRateLimited[type] += 1;
		m_subQueue.prepend(type);
		const int wait = std::max(1000, result.retryAfterMs);
		log::warn("[eventsub] rate limited while subscribing; resuming in %d ms", wait);
		if (!m_subPauseTimer.isActive() || m_subPauseTimer.remainingTime() < wait)
			m_subPauseTimer.start(wait);
		return;
	}
	--m_pendingSubs;
	sendNextSubscriptions();
	if (result.ok) {
		++m_okSubs;
		if (!m_active.contains(type))
			m_active << type;
		emit subscriptionStatus(type, true,
					result.duplicate ? QStringLiteral("Already subscribed") : QStringLiteral("Subscribed"));
	} else {
		if (result.transient)
			++m_transientSubFailures;
		emit subscriptionStatus(type, false, result.error);
	}
	if (m_pendingSubs > 0)
		return;
	if (m_okSubs > 0) {
		m_attempt = 0;
		log::info("[eventsub] live with %d subscription(s)", m_okSubs);
		setState(EventSubState::Live, QStringLiteral("Receiving %1 event type(s)").arg(m_okSubs));
		return;
	}
	// Nothing subscribed: Twitch would close this unused connection (4003).
	if (m_transientSubFailures > 0) {
		scheduleReconnect(QStringLiteral("Could not subscribe to any event"));
		return;
	}
	m_running = false;
	teardown();
	setState(EventSubState::Failed,
		 QStringLiteral("Twitch refused every event subscription. Check the permissions in Settings › Connections."));
}

bool EventSubClient::onNotification(const QJsonObject &metadata, const QJsonObject &payload,
				    const QDateTime &timestamp, bool injected)
{
	QString type = str(payload.value(QStringLiteral("subscription")).toObject(), "type");
	if (type.isEmpty())
		type = str(metadata, "subscription_type");
	const QJsonObject event = payload.value(QStringLiteral("event")).toObject();
	if (type.isEmpty() || event.isEmpty())
		return false;
	ActivityEvent e = activityFromNotification(type, event);
	if (e.type.isEmpty()) {
		log::info("[eventsub] ignored unsupported notification %s", type.left(80).toUtf8().constData());
		return false;
	}
	e.id = str(metadata, "message_id");
	e.timestamp = timestamp;
	e.fake = injected;
	enqueue(e);
	return true;
}

bool EventSubClient::acceptableReconnectUrl(const QUrl &url) const
{
	if (!url.isValid() || url.scheme().compare(m_url.scheme(), Qt::CaseInsensitive) != 0)
		return false;
	const QString host = url.host().toLower();
	return host == m_url.host().toLower() || host.endsWith(QLatin1String(".twitch.tv"));
}

bool EventSubClient::onReconnect(const QJsonObject &payload, Source source)
{
	const QUrl target(str(payload.value(QStringLiteral("session")).toObject(), "reconnect_url"));
	if (source == Source::Injected) {
		if (m_current || m_next) {
			log::warn("[eventsub] test reconnect ignored: a real connection is active");
			return false;
		}
		log::info("[eventsub] test reconnect message handled (no connection opened)");
		return acceptableReconnectUrl(target);
	}
	if (source != Source::Current)
		return false;
	if (!acceptableReconnectUrl(target)) {
		log::warn("[eventsub] reconnect address refused; starting a fresh connection");
		scheduleReconnect(describeEventSubClose(4007));
		return false;
	}
	if (m_next) {
		WebSocketClient *stale = m_next;
		m_next = nullptr;
		stale->disconnect(this);
		stale->abort();
		stale->deleteLater();
	}
	m_next = createSocket();
	if (!m_next->open(target)) {
		m_next->deleteLater();
		m_next = nullptr;
		scheduleReconnect(describeEventSubClose(4007));
		return false;
	}
	log::info("[eventsub] Twitch asked to reconnect; opening the new connection");
	setState(EventSubState::Reconnecting, QStringLiteral("Moving to Twitch's new connection…"));
	return true;
}

bool EventSubClient::onRevocation(const QJsonObject &payload)
{
	const QJsonObject sub = payload.value(QStringLiteral("subscription")).toObject();
	const QString type = str(sub, "type");
	const QString status = str(sub, "status");
	if (type.isEmpty())
		return false;
	if (!m_revoked.contains(type))
		m_revoked << type;
	m_active.removeAll(type);
	log::warn("[eventsub] subscription %s revoked (%s)", type.left(80).toUtf8().constData(),
		  status.left(40).toUtf8().constData());
	emit subscriptionStatus(type, false, describeRevocation(status));
	emit revoked(type, status);
	return true;
}

// --- queue -----------------------------------------------------------------

void EventSubClient::enqueue(const ActivityEvent &event)
{
	if (int(m_queue.size()) >= kQueueCapacity) {
		m_queue.pop_front();
		++m_dropped;
		if (m_dropped == 1 || m_dropped % 100 == 0)
			log::warn("[eventsub] event queue full; %d event(s) dropped so far", m_dropped);
	}
	m_queue.push_back(event);
	if (!m_drainTimer.isActive())
		m_drainTimer.start();
}

int EventSubClient::drainQueue(int max)
{
	int emitted = 0;
	QPointer<EventSubClient> self(this);
	while (!m_queue.empty() && emitted < max) {
		const ActivityEvent e = m_queue.front();
		m_queue.pop_front();
		++emitted;
		emit activity(e);
		if (!self)
			return emitted;
	}
	if (!m_queue.empty() && !m_drainTimer.isActive())
		m_drainTimer.start();
	return emitted;
}

} // namespace spindle::twitch

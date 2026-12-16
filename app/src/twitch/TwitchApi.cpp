// SPDX-License-Identifier: GPL-2.0-or-later
#include "twitch/TwitchApi.hpp"

#include "core/Log.hpp"
#include "twitch/TwitchAuth.hpp"
#include "twitch/TwitchHttp.hpp"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <utility>

namespace spindle::twitch {

namespace {

QString describeFailure(const http::Response &r)
{
	if (r.status == 0)
		return r.errorText.isEmpty() ? QStringLiteral("Could not reach Twitch.") : r.errorText;
	const QString msg = r.message();
	return msg.isEmpty() ? QStringLiteral("HTTP %1").arg(r.status) : QStringLiteral("HTTP %1: %2").arg(r.status).arg(msg);
}

QJsonObject firstData(const http::Response &r)
{
	return r.json().value(QStringLiteral("data")).toArray().at(0).toObject();
}

} // namespace

TwitchApi::TwitchApi(TwitchAuth *auth, QObject *parent) : QObject(parent), m_auth(auth) {}

void TwitchApi::call(Method method, const QString &path, const QUrlQuery &query, const QByteArray &body,
		     RawCallback done, bool retried)
{
	if (!m_auth || !m_auth->hasToken() || m_auth->apiClientId().isEmpty()) {
		http::Response r;
		r.errorText = QStringLiteral("Not signed in to Twitch.");
		// Asynchronous like a real reply, so callers never re-enter themselves.
		QTimer::singleShot(0, this, [done = std::move(done), r]() { done(r); });
		return;
	}
	QUrl url = http::join(m_auth->helixBase(), path);
	if (!query.isEmpty())
		url.setQuery(query);
	QNetworkRequest req = http::makeRequest(url);
	req.setRawHeader(QByteArrayLiteral("Authorization"), QByteArrayLiteral("Bearer ") + m_auth->accessToken().toUtf8());
	req.setRawHeader(QByteArrayLiteral("Client-Id"), m_auth->apiClientId().toUtf8());
	QNetworkReply *reply = nullptr;
	switch (method) {
	case Method::Get:
		reply = m_auth->network()->get(req);
		break;
	case Method::Delete:
		reply = m_auth->network()->deleteResource(req);
		break;
	case Method::PostJson:
		req.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/json"));
		reply = m_auth->network()->post(req, body);
		break;
	case Method::PatchJson:
		req.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/json"));
		reply = m_auth->network()->sendCustomRequest(req, QByteArrayLiteral("PATCH"), body);
		break;
	}
	http::guard(reply);
	connect(reply, &QNetworkReply::finished, this, [this, reply, method, path, query, body, done, retried]() {
		reply->deleteLater();
		const http::Response r = http::readReply(reply);
		if (r.status == 401 && !retried) {
			// Expired or revoked token: refresh once, then retry once.
			log::info("[twitch] helix %s returned 401; renewing the token", path.toUtf8().constData());
			QPointer<TwitchApi> self(this);
			m_auth->refreshNow([self, method, path, query, body, done, r](bool ok) {
				if (!self)
					return;
				if (ok)
					self->call(method, path, query, body, done, true);
				else
					done(r);
			});
			return;
		}
		done(r);
	});
}

void TwitchApi::getUser(UserCallback done)
{
	call(Method::Get, QStringLiteral("/users"), QUrlQuery(), QByteArray(), [done](const http::Response &r) {
		if (r.status != 200) {
			done(std::nullopt, describeFailure(r));
			return;
		}
		const QJsonObject u = firstData(r);
		if (u.isEmpty()) {
			done(std::nullopt, QStringLiteral("Twitch returned no user."));
			return;
		}
		TwitchUser user;
		user.id = u.value(QStringLiteral("id")).toString();
		user.login = u.value(QStringLiteral("login")).toString();
		user.displayName = u.value(QStringLiteral("display_name")).toString();
		user.profileImageUrl = u.value(QStringLiteral("profile_image_url")).toString();
		user.broadcasterType = u.value(QStringLiteral("broadcaster_type")).toString();
		done(user, QString());
	});
}

void TwitchApi::getStreamKey(StreamKeyCallback done)
{
	const QString broadcaster = m_auth ? m_auth->identity().id : QString();
	if (broadcaster.isEmpty()) {
		QTimer::singleShot(0, this, [done]() { done(std::nullopt, QStringLiteral("Not signed in to Twitch.")); });
		return;
	}
	QUrlQuery q;
	q.addQueryItem(QStringLiteral("broadcaster_id"), broadcaster);
	call(Method::Get, QStringLiteral("/streams/key"), q, QByteArray(), [done](const http::Response &r) {
		if (r.status == 403) {
			done(std::nullopt, QStringLiteral("Twitch refused: the sign-in does not include the Stream key "
							  "permission. Sign out, enable Stream key, and sign in again."));
			return;
		}
		if (r.status != 200) {
			log::warn("[twitch] stream key request failed (HTTP %d)", r.status);
			done(std::nullopt, describeFailure(r));
			return;
		}
		const QString key = firstData(r).value(QStringLiteral("stream_key")).toString();
		if (key.isEmpty()) {
			done(std::nullopt, QStringLiteral("Twitch returned no stream key."));
			return;
		}
		log::registerSecret(key);
		log::info("[twitch] stream key received");
		done(key, QString());
	});
}

void TwitchApi::createEventSubSubscription(const QString &type, const QString &version, const QJsonObject &condition,
					   const QString &sessionId, SubscriptionCallback done)
{
	QJsonObject transport;
	transport.insert(QStringLiteral("method"), QStringLiteral("websocket"));
	transport.insert(QStringLiteral("session_id"), sessionId);
	QJsonObject o;
	o.insert(QStringLiteral("type"), type);
	o.insert(QStringLiteral("version"), version);
	o.insert(QStringLiteral("condition"), condition);
	o.insert(QStringLiteral("transport"), transport);
	const QByteArray body = QJsonDocument(o).toJson(QJsonDocument::Compact);
	call(Method::PostJson, QStringLiteral("/eventsub/subscriptions"), QUrlQuery(), body,
	     [done, type](const http::Response &r) {
		     SubscriptionResult res;
		     res.httpStatus = r.status;
		     if (r.status == 202) {
			     const QJsonObject d = firstData(r);
			     res.ok = true;
			     res.id = d.value(QStringLiteral("id")).toString();
			     res.status = d.value(QStringLiteral("status")).toString();
		     } else if (r.status == 409) {
			     res.ok = true;
			     res.duplicate = true;
			     res.status = QStringLiteral("already subscribed");
		     } else if (r.status == 403) {
			     res.error = QStringLiteral("The sign-in is missing the permission for this event.");
		     } else if (r.rateLimited()) {
			     // The request bucket is empty; Twitch did not process it.
			     res.rateLimited = true;
			     res.transient = true;
			     res.retryAfterMs = r.rateLimitResetMs(QDateTime::currentMSecsSinceEpoch());
			     res.error = QStringLiteral("Twitch's request rate limit was reached; retrying after it resets.");
		     } else if (r.status == 429) {
			     res.error = QStringLiteral("Twitch's subscription limit for this connection was reached.");
		     } else {
			     res.transient = r.status == 0 || r.status >= 500;
			     res.error = describeFailure(r);
		     }
		     if (!res.ok)
			     log::warn("[twitch] eventsub %s not created (HTTP %d)", type.toUtf8().constData(), r.status);
		     done(res);
	     });
}

// --- Stage 3 Helix calls ------------------------------------------------------

void TwitchApi::helix(Method method, const QString &path, const QUrlQuery &query, const QJsonObject &body,
		      ResultCallback done)
{
	const bool write = method != Method::Get;
	const QByteArray payload = body.isEmpty() ? QByteArray() : QJsonDocument(body).toJson(QJsonDocument::Compact);
	call(method, path, query, payload, [done, write, path](const http::Response &r) {
		HelixResult res;
		res.httpStatus = r.status;
		res.ok = r.status >= 200 && r.status < 300;
		if (res.ok) {
			const QJsonObject body = r.json();
			res.data = body.value(QStringLiteral("data")).toArray();
			res.cursor = body.value(QStringLiteral("pagination")).toObject().value(QStringLiteral("cursor")).toString();
		} else {
			res.uncertain = write && (r.status == 0 ? r.networkError : r.status >= 500);
			if (r.status == 0 && !r.networkError)
				res.uncertain = false; // never sent (not signed in)
			res.error = describeFailure(r);
			if (r.rateLimited()) {
				// Not processed; the caller decides whether to send it again.
				res.rateLimited = true;
				res.retryAfterMs = r.rateLimitResetMs(QDateTime::currentMSecsSinceEpoch());
				res.error = QStringLiteral("Twitch's request rate limit was reached. Try again in %1 s.")
						    .arg((res.retryAfterMs + 999) / 1000);
			}
			log::warn("[twitch] helix %s failed (HTTP %d%s)", path.toUtf8().constData(), r.status,
				  res.uncertain ? ", outcome unknown" : "");
		}
		done(res);
	});
}

void TwitchApi::sendChatMessage(const QString &broadcasterId, const QString &senderId, const QString &text,
				const QString &replyParentId, ResultCallback done)
{
	QJsonObject b{{QStringLiteral("broadcaster_id"), broadcasterId},
		      {QStringLiteral("sender_id"), senderId},
		      {QStringLiteral("message"), text.left(500)}};
	if (!replyParentId.isEmpty())
		b.insert(QStringLiteral("reply_parent_message_id"), replyParentId);
	helix(Method::PostJson, QStringLiteral("/chat/messages"), QUrlQuery(), b, [done](HelixResult r) {
		if (r.ok) {
			const QJsonObject d = r.first();
			if (!d.value(QStringLiteral("is_sent")).toBool()) {
				r.ok = false;
				const QJsonObject drop = d.value(QStringLiteral("drop_reason")).toObject();
				const QString msg = drop.value(QStringLiteral("message")).toString().left(200);
				r.error = msg.isEmpty() ? QStringLiteral("Twitch did not deliver the message.")
							: QStringLiteral("Twitch did not deliver the message: %1").arg(msg);
			}
		} else if (r.httpStatus == 403) {
			r.error = QStringLiteral("Twitch refused: this account may not send chat here, or the permission is "
						 "missing.");
		}
		done(r);
	});
}

void TwitchApi::deleteChatMessage(const QString &broadcasterId, const QString &moderatorId, const QString &messageId,
				  ResultCallback done)
{
	QUrlQuery q;
	q.addQueryItem(QStringLiteral("broadcaster_id"), broadcasterId);
	q.addQueryItem(QStringLiteral("moderator_id"), moderatorId);
	q.addQueryItem(QStringLiteral("message_id"), messageId);
	helix(Method::Delete, QStringLiteral("/moderation/chat"), q, {}, [done](HelixResult r) {
		if (r.httpStatus == 404)
			r.error = QStringLiteral("The message is gone already, or older than six hours.");
		else if (r.httpStatus == 400)
			r.error = QStringLiteral("Twitch does not allow deleting this message (a moderator's or yours).");
		done(r);
	});
}

void TwitchApi::banUser(const QString &broadcasterId, const QString &moderatorId, const QString &userId,
			int durationSec, const QString &reason, ResultCallback done)
{
	QUrlQuery q;
	q.addQueryItem(QStringLiteral("broadcaster_id"), broadcasterId);
	q.addQueryItem(QStringLiteral("moderator_id"), moderatorId);
	QJsonObject data{{QStringLiteral("user_id"), userId}};
	if (durationSec > 0)
		data.insert(QStringLiteral("duration"), std::clamp(durationSec, 1, 1209600));
	if (!reason.isEmpty())
		data.insert(QStringLiteral("reason"), reason.left(500));
	helix(Method::PostJson, QStringLiteral("/moderation/bans"), q, QJsonObject{{QStringLiteral("data"), data}},
	      std::move(done));
}

void TwitchApi::unbanUser(const QString &broadcasterId, const QString &moderatorId, const QString &userId,
			  ResultCallback done)
{
	QUrlQuery q;
	q.addQueryItem(QStringLiteral("broadcaster_id"), broadcasterId);
	q.addQueryItem(QStringLiteral("moderator_id"), moderatorId);
	q.addQueryItem(QStringLiteral("user_id"), userId);
	helix(Method::Delete, QStringLiteral("/moderation/bans"), q, {}, std::move(done));
}

void TwitchApi::getChatBadges(const QString &broadcasterId, ResultCallback done)
{
	QUrlQuery q;
	if (!broadcasterId.isEmpty())
		q.addQueryItem(QStringLiteral("broadcaster_id"), broadcasterId);
	helix(Method::Get, broadcasterId.isEmpty() ? QStringLiteral("/chat/badges/global") : QStringLiteral("/chat/badges"),
	      q, {}, std::move(done));
}

void TwitchApi::getUsers(const QStringList &ids, ResultCallback done)
{
	QUrlQuery q;
	for (const QString &id : ids.mid(0, 100))
		q.addQueryItem(QStringLiteral("id"), id);
	helix(Method::Get, QStringLiteral("/users"), q, {}, std::move(done));
}

void TwitchApi::getCustomRewards(const QString &broadcasterId, bool onlyManageable, ResultCallback done)
{
	QUrlQuery q;
	q.addQueryItem(QStringLiteral("broadcaster_id"), broadcasterId);
	if (onlyManageable)
		q.addQueryItem(QStringLiteral("only_manageable_rewards"), QStringLiteral("true"));
	helix(Method::Get, QStringLiteral("/channel_points/custom_rewards"), q, {}, [done](HelixResult r) {
		if (r.httpStatus == 403)
			r.error = QStringLiteral("Channel points need an Affiliate or Partner channel and the channel points "
						 "permission.");
		done(r);
	});
}

void TwitchApi::createCustomReward(const QString &broadcasterId, const QJsonObject &reward, ResultCallback done)
{
	QUrlQuery q;
	q.addQueryItem(QStringLiteral("broadcaster_id"), broadcasterId);
	helix(Method::PostJson, QStringLiteral("/channel_points/custom_rewards"), q, reward, [done](HelixResult r) {
		if (r.httpStatus == 400 && r.error.contains(QLatin1String("DUPLICATE"), Qt::CaseInsensitive))
			r.error = QStringLiteral("A reward with this title already exists.");
		done(r);
	});
}

void TwitchApi::updateCustomReward(const QString &broadcasterId, const QString &rewardId, const QJsonObject &changes,
				   ResultCallback done)
{
	QUrlQuery q;
	q.addQueryItem(QStringLiteral("broadcaster_id"), broadcasterId);
	q.addQueryItem(QStringLiteral("id"), rewardId);
	helix(Method::PatchJson, QStringLiteral("/channel_points/custom_rewards"), q, changes, [done](HelixResult r) {
		if (r.httpStatus == 403)
			r.error = QStringLiteral("Twitch refused: only the app that created a reward may change it.");
		done(r);
	});
}

void TwitchApi::deleteCustomReward(const QString &broadcasterId, const QString &rewardId, ResultCallback done)
{
	QUrlQuery q;
	q.addQueryItem(QStringLiteral("broadcaster_id"), broadcasterId);
	q.addQueryItem(QStringLiteral("id"), rewardId);
	helix(Method::Delete, QStringLiteral("/channel_points/custom_rewards"), q, {}, [done](HelixResult r) {
		if (r.httpStatus == 403)
			r.error = QStringLiteral("Twitch refused: only the app that created a reward may delete it.");
		done(r);
	});
}

void TwitchApi::getRedemptions(const QString &broadcasterId, const QString &rewardId, const QString &status,
			       const QString &after, ResultCallback done)
{
	QUrlQuery q;
	q.addQueryItem(QStringLiteral("broadcaster_id"), broadcasterId);
	q.addQueryItem(QStringLiteral("reward_id"), rewardId);
	q.addQueryItem(QStringLiteral("status"), status.isEmpty() ? QStringLiteral("UNFULFILLED") : status);
	q.addQueryItem(QStringLiteral("first"), QStringLiteral("50"));
	if (!after.isEmpty())
		q.addQueryItem(QStringLiteral("after"), after.left(512));
	helix(Method::Get, QStringLiteral("/channel_points/custom_rewards/redemptions"), q, {}, std::move(done));
}

void TwitchApi::updateRedemptions(const QString &broadcasterId, const QString &rewardId,
				  const QStringList &redemptionIds, const QString &status, ResultCallback done)
{
	QUrlQuery q;
	q.addQueryItem(QStringLiteral("broadcaster_id"), broadcasterId);
	q.addQueryItem(QStringLiteral("reward_id"), rewardId);
	for (const QString &id : redemptionIds.mid(0, 50))
		q.addQueryItem(QStringLiteral("id"), id);
	helix(Method::PatchJson, QStringLiteral("/channel_points/custom_rewards/redemptions"), q,
	      QJsonObject{{QStringLiteral("status"), status}}, [done](HelixResult r) {
		      if (r.httpStatus == 403)
			      r.error = QStringLiteral("Twitch refused: only the app that created the reward may change its "
						       "redemptions.");
		      done(r);
	      });
}

} // namespace spindle::twitch

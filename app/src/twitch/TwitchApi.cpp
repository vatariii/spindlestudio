// SPDX-License-Identifier: GPL-2.0-or-later
#include "twitch/TwitchApi.hpp"

#include "core/Log.hpp"
#include "twitch/TwitchAuth.hpp"
#include "twitch/TwitchHttp.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QTimer>
#include <QUrl>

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
	if (method == Method::Get) {
		reply = m_auth->network()->get(req);
	} else {
		req.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/json"));
		reply = m_auth->network()->post(req, body);
	}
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
		     } else if (r.status == 429) {
			     res.error = QStringLiteral("Twitch's subscription limit was reached.");
		     } else {
			     res.transient = r.status == 0 || r.status >= 500;
			     res.error = describeFailure(r);
		     }
		     if (!res.ok)
			     log::warn("[twitch] eventsub %s not created (HTTP %d)", type.toUtf8().constData(), r.status);
		     done(res);
	     });
}

} // namespace spindle::twitch

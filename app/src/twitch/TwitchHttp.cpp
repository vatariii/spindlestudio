// SPDX-License-Identifier: GPL-2.0-or-later
#include "twitch/TwitchHttp.hpp"

#include "core/Log.hpp"

#include <QHostAddress>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QVariant>

#include <algorithm>
#include <chrono>

namespace spindle::twitch::http {

QByteArray formBody(const FormFields &fields)
{
	QByteArray out;
	for (const auto &f : fields) {
		if (!out.isEmpty())
			out += '&';
		out += QUrl::toPercentEncoding(f.first);
		out += '=';
		out += QUrl::toPercentEncoding(f.second);
	}
	return out;
}

QNetworkRequest makeRequest(const QUrl &url)
{
	QNetworkRequest req(url);
	req.setTransferTimeout(std::chrono::milliseconds(kTransferTimeoutMs));
	req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
	req.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
	req.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
	req.setHeader(QNetworkRequest::UserAgentHeader, QByteArrayLiteral("SpindleStudio"));
	return req;
}

namespace {
constexpr char kTooLargeProperty[] = "spindleReplyTooLarge";
}

void guard(QNetworkReply *reply, qint64 maxBytes)
{
	if (!reply)
		return;
	auto check = [reply, maxBytes](qint64 received) {
		if (reply->property(kTooLargeProperty).toBool())
			return;
		const QVariant length = reply->header(QNetworkRequest::ContentLengthHeader);
		if (received <= maxBytes && !(length.isValid() && length.toLongLong() > maxBytes))
			return;
		reply->setProperty(kTooLargeProperty, true);
		log::warn("[twitch] a reply over %lld bytes was discarded", static_cast<long long>(maxBytes));
		reply->abort();
	};
	QObject::connect(reply, &QNetworkReply::metaDataChanged, reply, [check]() { check(0); });
	QObject::connect(reply, &QNetworkReply::downloadProgress, reply,
			 [check](qint64 received, qint64) { check(received); });
}

bool isLoopbackHost(const QString &host)
{
	if (host.compare(QLatin1String("localhost"), Qt::CaseInsensitive) == 0)
		return true;
	const QHostAddress addr(host);
	return !addr.isNull() && addr.isLoopback();
}

bool isAllowedEndpoint(const QUrl &url)
{
	if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty())
		return false;
	const QString scheme = url.scheme().toLower();
	if (scheme == QLatin1String("https"))
		return true;
	return scheme == QLatin1String("http") && isLoopbackHost(url.host());
}

QUrl join(const QUrl &base, const QString &path)
{
	QUrl u = base;
	QString p = u.path();
	while (p.endsWith(QLatin1Char('/')))
		p.chop(1);
	u.setPath(p + path);
	return u;
}

QJsonObject Response::json() const
{
	return QJsonDocument::fromJson(body).object();
}

QString Response::message() const
{
	const QJsonObject o = json();
	QString m = o.value(QStringLiteral("message")).toString();
	if (m.isEmpty())
		m = o.value(QStringLiteral("error")).toString();
	m = m.simplified();
	if (m.size() > 200)
		m = m.left(200) + QStringLiteral("…");
	return m;
}

QByteArray Response::header(const QByteArray &name) const
{
	QByteArray out;
	for (const auto &h : headers) {
		if (h.first.compare(name, Qt::CaseInsensitive) != 0)
			continue;
		if (!out.isEmpty())
			out += ", ";
		out += h.second.trimmed();
	}
	return out;
}

int Response::rateLimitRemaining() const
{
	bool ok = false;
	const int n = header(QByteArrayLiteral("Ratelimit-Remaining")).toInt(&ok);
	return ok ? n : -1;
}

int Response::rateLimitResetMs(qint64 nowMs, int fallbackMs) const
{
	bool ok = false;
	const qint64 reset = header(QByteArrayLiteral("Ratelimit-Reset")).toLongLong(&ok);
	if (!ok || reset <= 0)
		return fallbackMs;
	return int(std::clamp<qint64>(reset * 1000 - nowMs, 1000, 60000));
}

Response readReply(QNetworkReply *reply)
{
	Response r;
	if (!reply->property(kTooLargeProperty).toBool() && reply->bytesAvailable() > kMaxReplyBytes)
		reply->setProperty(kTooLargeProperty, true); // a reply created without guard()
	if (reply->property(kTooLargeProperty).toBool()) {
		r.networkError = true;
		r.tooLarge = true;
		r.errorText = QStringLiteral("Twitch sent a reply larger than %1 MB; it was discarded.")
				      .arg(kMaxReplyBytes / (1024 * 1024));
		return r;
	}
	const QVariant status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
	r.status = status.isValid() ? status.toInt() : 0;
	r.headers = reply->rawHeaderPairs();
	r.body = reply->readAll();
	if (r.status == 0) {
		r.networkError = true;
		r.errorText = reply->error() == QNetworkReply::OperationCanceledError
				      ? QStringLiteral("The request timed out or was cancelled.")
				      : reply->errorString();
	}
	return r;
}

} // namespace spindle::twitch::http

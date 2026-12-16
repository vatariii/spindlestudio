// SPDX-License-Identifier: GPL-2.0-or-later
//
// Small HTTP helpers shared by TwitchAuth and TwitchApi. Every request gets a
// 15 s transfer timeout, no redirects (credentials must never follow a
// redirect) and no caching. Response bodies of token endpoints are never
// logged; only Twitch's short "message" field is surfaced. A reply larger
// than kMaxReplyBytes is aborted and reported as a transport failure.
#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QNetworkRequest>
#include <QPair>
#include <QString>
#include <QUrl>

class QNetworkReply;

namespace spindle::twitch::http {

constexpr int kTransferTimeoutMs = 15000;
constexpr qint64 kMaxReplyBytes = 4 * 1024 * 1024;

using FormFields = QList<QPair<QString, QString>>;

// application/x-www-form-urlencoded body; every value is percent-encoded.
QByteArray formBody(const FormFields &fields);

// A request with the timeout, redirect and cache policy applied.
QNetworkRequest makeRequest(const QUrl &url);

// Aborts the reply as soon as it announces (Content-Length) or delivers more
// than maxBytes. Call it on every reply right after sending the request.
void guard(QNetworkReply *reply, qint64 maxBytes = kMaxReplyBytes);

// https everywhere; plain http only for loopback hosts (local mock servers in
// tests). Used to refuse endpoints that would send credentials in clear text.
bool isAllowedEndpoint(const QUrl &url);
bool isLoopbackHost(const QString &host);

// Appends a path to a base URL ("https://api.twitch.tv/helix" + "/users").
QUrl join(const QUrl &base, const QString &path);

struct Response {
	int status = 0;          // HTTP status, 0 when no response arrived
	bool networkError = false; // transport failure (DNS, TLS, timeout, ...)
	bool tooLarge = false;   // aborted by guard(); also a networkError
	QString errorText;       // transport error text, safe to show
	QByteArray body;
	QList<QPair<QByteArray, QByteArray>> headers; // as received
	QJsonObject json() const;
	// Twitch's error "message" (or "error") field, trimmed to 200 characters.
	QString message() const;
	// A header by case-insensitive name; repeated fields are joined with ", ".
	QByteArray header(const QByteArray &name) const;
	// Ratelimit-Remaining, or -1 when Twitch did not send it.
	int rateLimitRemaining() const;
	// Milliseconds until the Helix rate-limit bucket refills (Ratelimit-Reset,
	// Unix seconds), clamped to 1-60 s; fallbackMs when the header is missing.
	int rateLimitResetMs(qint64 nowMs, int fallbackMs = 1000) const;
	// HTTP 429 because the request bucket is empty: the request was not
	// processed and may be sent again after the reset. Any other 429 is a
	// quota (subscription count or cost) that waiting does not lift.
	bool rateLimited() const { return status == 429 && rateLimitRemaining() == 0; }
};

// Collects status/body from a finished reply. Does not delete it.
Response readReply(QNetworkReply *reply);

} // namespace spindle::twitch::http

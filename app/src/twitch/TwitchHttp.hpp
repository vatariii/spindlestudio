// SPDX-License-Identifier: GPL-2.0-or-later
//
// Small HTTP helpers shared by TwitchAuth and TwitchApi. Every request gets a
// 15 s transfer timeout, no redirects (credentials must never follow a
// redirect) and no caching. Response bodies of token endpoints are never
// logged; only Twitch's short "message" field is surfaced.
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

using FormFields = QList<QPair<QString, QString>>;

// application/x-www-form-urlencoded body; every value is percent-encoded.
QByteArray formBody(const FormFields &fields);

// A request with the timeout, redirect and cache policy applied.
QNetworkRequest makeRequest(const QUrl &url);

// https everywhere; plain http only for loopback hosts (local mock servers in
// tests). Used to refuse endpoints that would send credentials in clear text.
bool isAllowedEndpoint(const QUrl &url);
bool isLoopbackHost(const QString &host);

// Appends a path to a base URL ("https://api.twitch.tv/helix" + "/users").
QUrl join(const QUrl &base, const QString &path);

struct Response {
	int status = 0;          // HTTP status, 0 when no response arrived
	bool networkError = false; // transport failure (DNS, TLS, timeout, ...)
	QString errorText;       // transport error text, safe to show
	QByteArray body;
	QJsonObject json() const;
	// Twitch's error "message" (or "error") field, trimmed to 200 characters.
	QString message() const;
};

// Collects status/body from a finished reply. Does not delete it.
Response readReply(QNetworkReply *reply);

} // namespace spindle::twitch::http

// SPDX-License-Identifier: GPL-2.0-or-later
//
// Secrets (stream keys, OAuth tokens) live only in the Windows Credential
// Manager, as generic credentials scoped to the signed-in Windows user. They
// are never written to settings.json, collections, logs or exports. Reading a
// secret registers it with log::registerSecret() so it is scrubbed from any
// log line that might contain it.
#pragma once

#include <QByteArray>
#include <QString>

#include <optional>

namespace spindle::secrets {

// Target names are "<namespace>/<name>". The default namespace is
// "Vatari/Spindle Studio"; QA runs switch to an isolated namespace so tests
// never read or overwrite the user's real credentials.
void setNamespace(const QString &ns);
QString targetName(const QString &name);

bool write(const QString &name, const QByteArray &value, QString *error);
// std::nullopt when the credential does not exist or cannot be read (error set
// only for real failures, not for "not found").
std::optional<QByteArray> read(const QString &name, QString *error = nullptr);
bool exists(const QString &name);
// Removing a credential that does not exist succeeds.
bool remove(const QString &name, QString *error);

// Best-effort wipe of a secret held in memory: zeroes the buffer when this
// object is its only owner, then clears it. Qt strings are implicitly shared,
// so a buffer another object still references is only released, not zeroed.
void wipe(QString &value);
void wipe(QByteArray &value);

} // namespace spindle::secrets

// SPDX-License-Identifier: GPL-2.0-or-later
//
// What QA steps check about network use: TCP connections that processes of
// Spindle Studio's own process tree hold to other computers.
#pragma once

#include <QHash>
#include <QString>
#include <QStringList>

namespace spindle::qa {

// TCP connections the given processes (pid -> program name) hold to another
// computer, as "address:port (program)". Loopback and listening sockets are left
// out; IPv4 and IPv6.
QStringList externalConnections(const QHash<quint32, QString> &names);

} // namespace spindle::qa

// SPDX-License-Identifier: GPL-2.0-or-later
//
// What QA steps check about network use: TCP connections that processes of
// Spindle Studio's own process tree hold to other computers, and UDP sockets
// they have bound to an address other than loopback.
//
// A point sample: it sees the sockets that exist when it is called. A TCP
// connection opened and closed between two samples, a UDP socket that lived
// only between them, and a closed connection left in TIME_WAIT (owned by pid 0,
// not by the app) are not seen. Watching every connect and send would need an
// ETW kernel network trace, which needs administrator rights; that is out of
// scope for the QA steps, and the gap is stated in the qualification report.
#pragma once

#include <QHash>
#include <QString>
#include <QStringList>

namespace spindle::qa {

// TCP connections the given processes (pid -> program name) hold to another
// computer, as "address:port (program)", and UDP sockets they have bound to any
// address but loopback (the wildcard address included: such a socket can send
// to any computer), as "UDP address:port (program)". Loopback and listening TCP
// sockets are left out; IPv4 and IPv6.
QStringList externalConnections(const QHash<quint32, QString> &names);

} // namespace spindle::qa

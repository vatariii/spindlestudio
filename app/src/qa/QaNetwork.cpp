// SPDX-License-Identifier: GPL-2.0-or-later
#include "qa/QaNetwork.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>

#include <cstring>
#include <vector>

namespace spindle::qa {

namespace {

// A port as the TCP table stores it (network byte order in the low 16 bits).
int networkPort(DWORD stored)
{
	return int(((stored & 0xFF) << 8) | ((stored >> 8) & 0xFF));
}

QString ipv6Text(const unsigned char *a)
{
	QString addr;
	for (int k = 0; k < 16; k += 2)
		addr += QStringLiteral("%1%2").arg(k ? QStringLiteral(":") : QString()).arg((a[k] << 8) | a[k + 1], 0, 16);
	return addr;
}

// ::1, or ::ffff:127.x.x.x (an IPv4 loopback address on an IPv6 socket).
bool ipv6Loopback(const unsigned char *a)
{
	static const unsigned char loop6[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
	static const unsigned char mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
	return !std::memcmp(a, loop6, 16) || (!std::memcmp(a, mapped, 12) && a[12] == 127);
}

} // namespace

// TCP connections the given processes hold to another computer (loopback and
// listening sockets left out), as "address:port (program)"; UDP sockets bound to
// anything but loopback, as "UDP address:port (program)". See the header for
// what a point sample cannot see.
QStringList externalConnections(const QHash<quint32, QString> &names)
{
	QStringList out;
	auto keep = [&](const QString &endpoint) {
		if (!out.contains(endpoint))
			out << endpoint;
	};
	ULONG size = 0;
	if (GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0) == ERROR_INSUFFICIENT_BUFFER) {
		std::vector<unsigned char> buf(size);
		auto *t = reinterpret_cast<MIB_TCPTABLE_OWNER_PID *>(buf.data());
		if (GetExtendedTcpTable(t, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0) == NO_ERROR)
			for (DWORD i = 0; i < t->dwNumEntries; ++i) {
				const MIB_TCPROW_OWNER_PID &r = t->table[i];
				if (!names.contains(r.dwOwningPid) || r.dwState == MIB_TCP_STATE_LISTEN)
					continue;
				const unsigned char *a = reinterpret_cast<const unsigned char *>(&r.dwRemoteAddr);
				if (a[0] == 127 || r.dwRemoteAddr == 0)
					continue;
				keep(QStringLiteral("%1.%2.%3.%4:%5 (%6)")
					     .arg(a[0])
					     .arg(a[1])
					     .arg(a[2])
					     .arg(a[3])
					     .arg(networkPort(r.dwRemotePort))
					     .arg(names.value(r.dwOwningPid)));
			}
	}
	size = 0;
	if (GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET6, TCP_TABLE_OWNER_PID_ALL, 0) == ERROR_INSUFFICIENT_BUFFER) {
		std::vector<unsigned char> buf(size);
		auto *t = reinterpret_cast<MIB_TCP6TABLE_OWNER_PID *>(buf.data());
		if (GetExtendedTcpTable(t, &size, FALSE, AF_INET6, TCP_TABLE_OWNER_PID_ALL, 0) == NO_ERROR)
			for (DWORD i = 0; i < t->dwNumEntries; ++i) {
				const MIB_TCP6ROW_OWNER_PID &r = t->table[i];
				if (!names.contains(r.dwOwningPid) || r.dwState == MIB_TCP_STATE_LISTEN)
					continue;
				static const unsigned char loop6[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
				static const unsigned char any6[16] = {};
				if (!std::memcmp(r.ucRemoteAddr, loop6, 16) || !std::memcmp(r.ucRemoteAddr, any6, 16))
					continue;
				keep(QStringLiteral("[%1]:%2 (%3)")
					     .arg(ipv6Text(r.ucRemoteAddr))
					     .arg(networkPort(r.dwRemotePort))
					     .arg(names.value(r.dwOwningPid)));
			}
	}
	// UDP has no connections to list: a socket of the app's processes bound to a
	// non-loopback address, or to the wildcard address, is reported, since it can
	// send to another computer. (A socket that sends only to loopback without
	// binding first is bound to the wildcard by Windows and is reported too: the
	// check errs on the side of a finding.)
	size = 0;
	if (GetExtendedUdpTable(nullptr, &size, FALSE, AF_INET, UDP_TABLE_OWNER_PID, 0) == ERROR_INSUFFICIENT_BUFFER) {
		std::vector<unsigned char> buf(size);
		auto *t = reinterpret_cast<MIB_UDPTABLE_OWNER_PID *>(buf.data());
		if (GetExtendedUdpTable(t, &size, FALSE, AF_INET, UDP_TABLE_OWNER_PID, 0) == NO_ERROR)
			for (DWORD i = 0; i < t->dwNumEntries; ++i) {
				const MIB_UDPROW_OWNER_PID &r = t->table[i];
				if (!names.contains(r.dwOwningPid))
					continue;
				const unsigned char *a = reinterpret_cast<const unsigned char *>(&r.dwLocalAddr);
				if (a[0] == 127)
					continue;
				keep(QStringLiteral("UDP %1.%2.%3.%4:%5 (%6)")
					     .arg(a[0])
					     .arg(a[1])
					     .arg(a[2])
					     .arg(a[3])
					     .arg(networkPort(r.dwLocalPort))
					     .arg(names.value(r.dwOwningPid)));
			}
	}
	size = 0;
	if (GetExtendedUdpTable(nullptr, &size, FALSE, AF_INET6, UDP_TABLE_OWNER_PID, 0) == ERROR_INSUFFICIENT_BUFFER) {
		std::vector<unsigned char> buf(size);
		auto *t = reinterpret_cast<MIB_UDP6TABLE_OWNER_PID *>(buf.data());
		if (GetExtendedUdpTable(t, &size, FALSE, AF_INET6, UDP_TABLE_OWNER_PID, 0) == NO_ERROR)
			for (DWORD i = 0; i < t->dwNumEntries; ++i) {
				const MIB_UDP6ROW_OWNER_PID &r = t->table[i];
				if (!names.contains(r.dwOwningPid) || ipv6Loopback(r.ucLocalAddr))
					continue;
				keep(QStringLiteral("UDP [%1]:%2 (%3)")
					     .arg(ipv6Text(r.ucLocalAddr))
					     .arg(networkPort(r.dwLocalPort))
					     .arg(names.value(r.dwOwningPid)));
			}
	}
	return out;
}

} // namespace spindle::qa

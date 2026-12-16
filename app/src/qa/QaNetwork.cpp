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

} // namespace

// TCP connections the given processes hold to another computer (loopback and
// listening sockets left out), as "address:port (program)".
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
				QString addr;
				for (int k = 0; k < 16; k += 2)
					addr += QStringLiteral("%1%2").arg(k ? QStringLiteral(":") : QString()).arg(
						(r.ucRemoteAddr[k] << 8) | r.ucRemoteAddr[k + 1], 0, 16);
				keep(QStringLiteral("[%1]:%2 (%3)").arg(addr).arg(networkPort(r.dwRemotePort)).arg(names.value(r.dwOwningPid)));
			}
	}
	return out;
}

} // namespace spindle::qa

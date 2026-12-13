// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/ProcessStats.hpp"

#include <QSet>

#include <algorithm>

#include <Windows.h>
#include <TlHelp32.h>
#include <psapi.h>

namespace spindle::procstats {

namespace {

quint64 fileTime100ns(const FILETIME &ft)
{
	return (quint64(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

} // namespace

Totals Sampler::sample()
{
	Totals t;
	const quint32 self = GetCurrentProcessId();

	// Snapshot of every process, then the descendants of this one.
	struct Entry {
		quint32 pid, parent;
		QString name;
	};
	QVector<Entry> all;
	HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snap != INVALID_HANDLE_VALUE) {
		PROCESSENTRY32W pe{};
		pe.dwSize = sizeof(pe);
		if (Process32FirstW(snap, &pe)) {
			do {
				all.append({pe.th32ProcessID, pe.th32ParentProcessID, QString::fromWCharArray(pe.szExeFile)});
			} while (Process32NextW(snap, &pe));
		}
		CloseHandle(snap);
	}
	QSet<quint32> family{self};
	bool grew = true;
	while (grew) {
		grew = false;
		for (const Entry &e : all) {
			if (!family.contains(e.pid) && family.contains(e.parent) && e.pid != e.parent) {
				family.insert(e.pid);
				grew = true;
			}
		}
	}

	if (!m_clock.isValid())
		m_clock.start();
	const qint64 nowMs = m_clock.elapsed();
	const qint64 wallMs = m_lastMs >= 0 ? nowMs - m_lastMs : 0;
	SYSTEM_INFO si{};
	GetSystemInfo(&si);
	const double cpus = (std::max)(DWORD(1), si.dwNumberOfProcessors);

	QHash<quint32, Prev> next;
	double cpuSum = 0.0;
	bool cpuKnown = wallMs > 0;
	auto add = [&](quint32 pid, quint32 parent, const QString &name) {
		HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
		if (!h)
			h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
		if (!h)
			return;
		ProcessInfo p;
		p.pid = pid;
		p.parentPid = parent;
		p.name = name;
		PROCESS_MEMORY_COUNTERS_EX mc{};
		if (GetProcessMemoryInfo(h, reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&mc), sizeof(mc))) {
			p.workingSetBytes = mc.WorkingSetSize;
			p.privateBytes = mc.PrivateUsage;
		}
		FILETIME c{}, e{}, k{}, u{};
		if (GetProcessTimes(h, &c, &e, &k, &u)) {
			const quint64 cpu = fileTime100ns(k) + fileTime100ns(u);
			next.insert(pid, {cpu});
			const auto it = m_prev.constFind(pid);
			if (wallMs > 0 && it != m_prev.constEnd() && cpu >= it->cpu100ns) {
				p.cpuPercent = double(cpu - it->cpu100ns) / 10000.0 / double(wallMs) * 100.0 / cpus;
				cpuSum += p.cpuPercent;
			}
		}
		CloseHandle(h);
		t.workingSetBytes += p.workingSetBytes;
		t.privateBytes += p.privateBytes;
		t.processes.append(p);
	};

	for (const Entry &e : all)
		if (e.pid == self)
			add(e.pid, e.parent, e.name);
	for (const Entry &e : all)
		if (e.pid != self && family.contains(e.pid))
			add(e.pid, e.parent, e.name);

	m_prev = next;
	m_lastMs = nowMs;
	t.processCount = int(t.processes.size());
	t.childCount = (std::max)(0, t.processCount - 1);
	t.cpuPercent = cpuKnown ? cpuSum : -1.0;
	return t;
}

} // namespace spindle::procstats

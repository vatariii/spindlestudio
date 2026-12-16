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

void Sampler::scan()
{
	const quint32 self = GetCurrentProcessId();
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

	// Creation times are learned again on the first open after the scan, so
	// a PID that was reused while it was out of the family is never confused
	// with the process it used to name.
	m_family.clear();
	for (const Entry &e : all)
		if (e.pid == self)
			m_family.append({e.pid, e.parent, e.name, 0});
	if (m_family.isEmpty())
		m_family.append({self, 0, QStringLiteral("spindle-studio.exe"), 0});
	for (const Entry &e : all)
		if (e.pid != self && family.contains(e.pid))
			m_family.append({e.pid, e.parent, e.name, 0});
}

Totals Sampler::sample()
{
	Totals t;
	if (!m_clock.isValid())
		m_clock.start();
	const qint64 nowMs = m_clock.elapsed();

	m_lastScanned = m_family.isEmpty() || m_lost || m_lastScanMs < 0 || nowMs - m_lastScanMs >= m_rescanMs;
	if (m_lastScanned) {
		scan();
		m_lastScanMs = nowMs;
		m_lost = false;
	}

	const qint64 wallMs = m_lastMs >= 0 ? nowMs - m_lastMs : 0;
	// Every processor group: GetProcessTimes counts time on all of them, and
	// GetSystemInfo would count only the current group (64 at most).
	const double cpus = (std::max)(DWORD(1), GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
	const quint32 self = GetCurrentProcessId();

	QHash<quint32, Prev> next;
	double cpuSum = 0.0;
	const bool cpuKnown = wallMs > 0;
	for (Member &m : m_family) {
		HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ | SYNCHRONIZE, FALSE, m.pid);
		if (!h)
			h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, m.pid);
		if (!h) {
			if (m.pid != self)
				m_lost = true; // gone, or no longer ours to read: rescan next time
			continue;
		}
		bool running = true;
		const DWORD wait = WaitForSingleObject(h, 0);
		if (wait == WAIT_OBJECT_0) {
			running = false;
		} else if (wait == WAIT_FAILED) {
			DWORD code = 0;
			running = !GetExitCodeProcess(h, &code) || code == STILL_ACTIVE;
		}
		FILETIME c{}, e{}, k{}, u{};
		const bool timesOk = GetProcessTimes(h, &c, &e, &k, &u) != FALSE;
		const quint64 created = timesOk ? fileTime100ns(c) : 0;
		if (!running || (m.created != 0 && created != 0 && created != m.created)) {
			// Exited, or the PID now names a different process.
			CloseHandle(h);
			if (m.pid != self)
				m_lost = true;
			continue;
		}
		if (m.created == 0)
			m.created = created;

		ProcessInfo p;
		p.pid = m.pid;
		p.parentPid = m.parent;
		p.name = m.name;
		PROCESS_MEMORY_COUNTERS_EX mc{};
		if (GetProcessMemoryInfo(h, reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&mc), sizeof(mc))) {
			p.workingSetBytes = mc.WorkingSetSize;
			p.privateBytes = mc.PrivateUsage;
		}
		if (timesOk) {
			const quint64 cpu = fileTime100ns(k) + fileTime100ns(u);
			next.insert(m.pid, {cpu, created});
			const auto it = m_prev.constFind(m.pid);
			if (cpuKnown && it != m_prev.constEnd() && it->created == created && cpu >= it->cpu100ns) {
				p.cpuPercent = double(cpu - it->cpu100ns) / 10000.0 / double(wallMs) * 100.0 / cpus;
				cpuSum += p.cpuPercent;
			}
		}
		CloseHandle(h);
		t.workingSetBytes += p.workingSetBytes;
		t.privateBytes += p.privateBytes;
		t.processes.append(p);
	}

	m_prev = next;
	m_lastMs = nowMs;
	t.processCount = int(t.processes.size());
	t.childCount = (std::max)(0, t.processCount - 1);
	t.cpuPercent = cpuKnown ? cpuSum : -1.0;
	return t;
}

} // namespace spindle::procstats

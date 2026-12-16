// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/HostStats.hpp"

#include <QDateTime>
#include <QSet>

#include <algorithm>
#include <vector>

#include <winsock2.h>
#include <ws2ipdef.h>
#include <Windows.h>
#include <iphlpapi.h>
#include <pdh.h>
#include <pdhmsg.h>

namespace spindle::hoststats {

namespace {

quint64 ft(const FILETIME &t)
{
	return (quint64(t.dwHighDateTime) << 32) | t.dwLowDateTime;
}

bool validStatus(DWORD status)
{
	return status == PDH_CSTATUS_VALID_DATA || status == PDH_CSTATUS_NEW_DATA;
}

} // namespace

struct HostSampler::Pdh {
	PDH_HQUERY gpuQuery = nullptr;
	PDH_HCOUNTER gpuCounter = nullptr;
	bool gpuPrimed = false;
	QString gpuStatus;

	PDH_HQUERY diskQuery = nullptr;
	PDH_HCOUNTER diskCounter = nullptr;
	bool diskPrimed = false;

	std::vector<BYTE> buffer;

	Pdh()
	{
		if (PdhOpenQueryW(nullptr, 0, &gpuQuery) == ERROR_SUCCESS) {
			if (PdhAddEnglishCounterW(gpuQuery, L"\\GPU Engine(*)\\Utilization Percentage", 0, &gpuCounter) !=
			    ERROR_SUCCESS) {
				PdhCloseQuery(gpuQuery);
				gpuQuery = nullptr;
				gpuCounter = nullptr;
				gpuStatus = QStringLiteral("Windows does not provide GPU Engine counters on this PC. They come "
							   "from the display driver; Task Manager's GPU columns need them too.");
			}
		} else {
			gpuQuery = nullptr;
			gpuStatus = QStringLiteral("Windows performance counters could not be opened.");
		}
		if (PdhOpenQueryW(nullptr, 0, &diskQuery) == ERROR_SUCCESS) {
			if (PdhAddEnglishCounterW(diskQuery, L"\\PhysicalDisk(_Total)\\Disk Bytes/sec", 0, &diskCounter) !=
			    ERROR_SUCCESS) {
				PdhCloseQuery(diskQuery);
				diskQuery = nullptr;
				diskCounter = nullptr;
			}
		} else {
			diskQuery = nullptr;
		}
	}

	~Pdh()
	{
		if (gpuQuery)
			PdhCloseQuery(gpuQuery);
		if (diskQuery)
			PdhCloseQuery(diskQuery);
	}
};

HostSampler::HostSampler() : m_pdh(std::make_unique<Pdh>())
{
	m_netClock.start();
}

HostSampler::~HostSampler() = default;

void HostSampler::setGpuWanted(bool wanted)
{
	if (wanted == m_gpuWanted)
		return;
	m_gpuWanted = wanted;
	// Utilisation is a rate between two collections: start again from one.
	m_pdh->gpuPrimed = false;
}

void HostSampler::primeGpu()
{
	Pdh &p = *m_pdh;
	if (!m_gpuWanted || !p.gpuQuery || p.gpuPrimed)
		return;
	++m_gpuQueries;
	p.gpuPrimed = PdhCollectQueryData(p.gpuQuery) == ERROR_SUCCESS;
}

bool HostSampler::parseEngineInstance(const QString &name, EngineInstance *out)
{
	if (!name.startsWith(QLatin1String("pid_")))
		return false;
	const int luid = name.indexOf(QLatin1String("_luid_"));
	const int phys = luid < 0 ? -1 : name.indexOf(QLatin1String("_phys_"), luid);
	const int eng = phys < 0 ? -1 : name.indexOf(QLatin1String("_eng_"), phys);
	const int type = eng < 0 ? -1 : name.indexOf(QLatin1String("_engtype_"), eng);
	if (type < 0)
		return false;
	bool ok = false;
	const quint32 pid = name.mid(4, luid - 4).toUInt(&ok);
	if (!ok)
		return false;
	out->pid = pid;
	out->engineKey = name.mid(luid + 6, phys - luid - 6) + QLatin1Char('/') + name.mid(phys + 6, eng - phys - 6) +
			 QLatin1Char('/') + name.mid(eng + 5, type - eng - 5);
	out->engineType = name.mid(type + 9).trimmed();
	return !out->engineType.isEmpty();
}

HostSample HostSampler::sample()
{
	QElapsedTimer cost;
	cost.start();
	HostSample s;
	s.wallMs = QDateTime::currentMSecsSinceEpoch();
	QElapsedTimer part;
	part.start();
	s.cpuPercent = readCpu();
	readMemory(s);
	s.cpuMemWallMs = double(part.nsecsElapsed()) / 1e6;
	if (cancelled())
		return s;
	part.restart();
	s.app = m_proc.sample();
	s.procWallMs = double(part.nsecsElapsed()) / 1e6;
	if (cancelled())
		return s;
	part.restart();
	readNetwork(s);
	s.netWallMs = double(part.nsecsElapsed()) / 1e6;
	if (cancelled())
		return s;
	readCounters(s);
	s.gpuQueries = m_gpuQueries;
	s.sampleWallMs = double(cost.nsecsElapsed()) / 1e6;
	return s;
}

double HostSampler::readCpu()
{
	FILETIME idle{}, kernel{}, user{};
	if (!GetSystemTimes(&idle, &kernel, &user)) {
		m_haveTimes = false;
		return -1.0;
	}
	const quint64 i = ft(idle), k = ft(kernel), u = ft(user);
	double result = -1.0;
	if (m_haveTimes && i >= m_idle && k >= m_kernel && u >= m_user) {
		// Kernel time includes idle time.
		const quint64 total = (k - m_kernel) + (u - m_user);
		const quint64 idleDelta = i - m_idle;
		if (total > 0)
			result = std::clamp(100.0 * (1.0 - double(idleDelta) / double(total)), 0.0, 100.0);
	}
	m_idle = i;
	m_kernel = k;
	m_user = u;
	m_haveTimes = true;
	return result;
}

void HostSampler::readMemory(HostSample &s)
{
	MEMORYSTATUSEX m{};
	m.dwLength = sizeof(m);
	if (!GlobalMemoryStatusEx(&m) || m.ullTotalPhys == 0 || m.ullAvailPhys > m.ullTotalPhys)
		return;
	s.memKnown = true;
	s.memTotalBytes = m.ullTotalPhys;
	s.memUsedBytes = m.ullTotalPhys - m.ullAvailPhys;
}

void HostSampler::readNetwork(HostSample &s)
{
	PMIB_IF_TABLE2 table = nullptr;
	if (GetIfTable2(&table) != NO_ERROR || !table) {
		m_net.clear();
		m_netLastMs = -1;
		return;
	}
	const qint64 now = m_netClock.elapsed();
	const double seconds = m_netLastMs >= 0 ? double(now - m_netLastMs) / 1000.0 : 0.0;
	QHash<quint64, QPair<quint64, quint64>> next;
	double down = 0.0, up = 0.0;
	bool measured = false;
	for (ULONG n = 0; n < table->NumEntries; ++n) {
		const MIB_IF_ROW2 &row = table->Table[n];
		// Physical adapters only: a virtual switch, VPN tunnel or filter
		// driver would count the same bytes a second time.
		if (row.Type == IF_TYPE_SOFTWARE_LOOPBACK || row.TunnelType != TUNNEL_TYPE_NONE)
			continue;
		if (!row.InterfaceAndOperStatusFlags.HardwareInterface || row.InterfaceAndOperStatusFlags.FilterInterface)
			continue;
		if (row.OperStatus != IfOperStatusUp)
			continue;
		++s.netAdapters;
		next.insert(row.InterfaceLuid.Value, {row.InOctets, row.OutOctets});
		const auto it = m_net.constFind(row.InterfaceLuid.Value);
		if (seconds > 0.0 && it != m_net.constEnd() && row.InOctets >= it->first && row.OutOctets >= it->second) {
			down += double(row.InOctets - it->first) / seconds;
			up += double(row.OutOctets - it->second) / seconds;
			measured = true;
		}
	}
	FreeMibTable(table);
	m_net = next;
	m_netLastMs = now;
	if (measured) {
		s.netDownBps = down;
		s.netUpBps = up;
	}
}

void HostSampler::readCounters(HostSample &s)
{
	Pdh &p = *m_pdh;

	if (p.diskQuery && PdhCollectQueryData(p.diskQuery) == ERROR_SUCCESS) {
		if (p.diskPrimed) {
			PDH_FMT_COUNTERVALUE v{};
			if (PdhGetFormattedCounterValue(p.diskCounter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, nullptr, &v) ==
				    ERROR_SUCCESS &&
			    validStatus(v.CStatus))
				s.diskBytesPerSec = std::max(0.0, v.doubleValue);
		}
		p.diskPrimed = true;
	}

	GpuReading &g = s.gpu;
	if (!m_gpuWanted) {
		g.status = QStringLiteral("Paused: the GPU Engine counters are read while Insights is open or a stream or "
					  "recording runs.");
		return;
	}
	QElapsedTimer gpuClock;
	gpuClock.start();
	struct Stamp {
		QElapsedTimer &clock;
		HostSample &sample;
		~Stamp() { sample.gpuWallMs = double(clock.nsecsElapsed()) / 1e6; }
	} stamp{gpuClock, s};
	if (!p.gpuQuery) {
		g.status = p.gpuStatus;
		return;
	}
	++m_gpuQueries;
	if (PdhCollectQueryData(p.gpuQuery) != ERROR_SUCCESS) {
		g.status = QStringLiteral("The GPU Engine counters did not answer this time.");
		p.gpuPrimed = false;
		return;
	}
	if (!p.gpuPrimed) {
		// Utilisation is a rate: it needs two collections.
		p.gpuPrimed = true;
		g.status = QStringLiteral("Starting the GPU Engine counters; the first reading follows on the next sample.");
		return;
	}
	DWORD size = 0, count = 0;
	PDH_STATUS st = PdhGetFormattedCounterArrayW(p.gpuCounter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count, nullptr);
	if (st != PDH_MORE_DATA || size == 0) {
		g.status = st == ERROR_SUCCESS || st == PDH_NO_DATA
				   ? QStringLiteral("Windows reported no GPU engines.")
				   : QStringLiteral("The GPU Engine counters could not be read.");
		return;
	}
	p.buffer.resize(size);
	auto *items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W *>(p.buffer.data());
	st = PdhGetFormattedCounterArrayW(p.gpuCounter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count, items);
	if (st != ERROR_SUCCESS) {
		g.status = QStringLiteral("The GPU Engine counters could not be read.");
		return;
	}

	QSet<quint32> family;
	for (const procstats::ProcessInfo &pi : s.app.processes)
		family.insert(pi.pid);
	QHash<QString, double> host3D, hostEnc, app3D, appEnc;
	QHash<quint32, double> pid3D;
	int parsed = 0;
	for (DWORD n = 0; n < count; ++n) {
		if (!validStatus(items[n].FmtValue.CStatus))
			continue;
		EngineInstance e;
		if (!parseEngineInstance(QString::fromWCharArray(items[n].szName), &e))
			continue;
		++parsed;
		const double v = std::max(0.0, items[n].FmtValue.doubleValue);
		const bool is3D = e.engineType.compare(QLatin1String("3D"), Qt::CaseInsensitive) == 0;
		const bool isEnc = e.engineType.startsWith(QLatin1String("VideoEncode"), Qt::CaseInsensitive);
		if (is3D) {
			host3D[e.engineKey] += v;
			if (family.contains(e.pid)) {
				app3D[e.engineKey] += v;
				pid3D[e.pid] = std::max(pid3D.value(e.pid, 0.0), v);
			}
		} else if (isEnc) {
			hostEnc[e.engineKey] += v;
			if (family.contains(e.pid))
				appEnc[e.engineKey] += v;
		}
	}
	g.instances = parsed;
	auto busiest = [](const QHash<QString, double> &engines) {
		double m = 0.0;
		for (double v : engines)
			m = std::max(m, std::min(v, 100.0));
		return m;
	};
	if (host3D.isEmpty()) {
		g.status = parsed == 0 ? QStringLiteral("Windows reported no GPU engine activity to read.")
				       : QStringLiteral("Windows reported %1 GPU engine instances, but none of them is a 3D "
							"engine.")
						 .arg(parsed);
		return;
	}
	g.available = true;
	g.busiest3D = busiest(host3D);
	g.app3D = busiest(app3D);
	if (!hostEnc.isEmpty()) {
		g.videoEncode = busiest(hostEnc);
		g.appVideoEncode = busiest(appEnc);
	}
	for (procstats::ProcessInfo &pi : s.app.processes)
		pi.gpu3DPercent = std::min(pid3D.value(pi.pid, 0.0), 100.0);
	g.status = QStringLiteral("Windows GPU Engine counters, %1 instances: the busiest engine of each type, as Task "
				  "Manager shows it. Not a total GPU figure; memory and temperature are not measured.")
			   .arg(parsed);
}

} // namespace spindle::hoststats

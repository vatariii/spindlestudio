// SPDX-License-Identifier: GPL-2.0-or-later
//
// Stage 4 active soak (qualification protocol, section 3): the studio preset
// on air for hours, with everything a creator's evening puts through the app
// at the same time.
//
//   * 2560x1440 at 60 fps, NV12 / Rec. 709 limited. NVENC H.264 1080p60 at
//     6000 kbps CBR to a local RTMP listener (loopback only, throwaway key)
//     and NVENC AV1 CQP 18 P5 quarter-res multipass in Hybrid MP4 with
//     tracks 1-3, both running for the whole soak.
//   * A real window capture of the QA GPU load (tests/tools/gpuload, started
//     by the QA script and calibrated to a total 3D-engine use), a test
//     pattern, three steady tones (one per track) and a looping 1080p60 clip
//     (bounded media decode) in a nested scene.
//   * TEST events through the broker: chat ten a second (with a command every
//     five seconds; no emote or badge pictures, which the overlay page would
//     load from Twitch's CDN: the chat's picture path is covered offline by
//     s4chatstall), two other events a second, moderation (a deleted message
//     every minute, a viewer's messages cleared every five, the chat cleared
//     every thirty), an alert from the generated sync pack at a fixed interval.
//   * Automation armed against a fixture outlet: TEST events are traced as a
//     dry run, and every two minutes a fixture follow runs a rule for real
//     (a temporary hide of a badge, a reply into the fixture, a wait).
//   * A scene switch every minute, the next workspace page every 20 s, and,
//     when the owner's Liquid Glass folder is given, its overlay on program
//     with a page reload every ten minutes.
//
// Every 10 s a sample of the process (private bytes, working set, the heaps
// only when asked for (S4-31),
// libobs allocations, handles, GDI and USER objects, threads), the outputs
// (frames, drops, lag, skips), every bounded model, the UI's timer lateness,
// the disk and any connection the process family holds to another computer
// is appended to s4-soak-samples.jsonl, so a crash still leaves the series.
// The statistics (slopes and their intervals) are computed afterwards by
// tests/tools/soak/analyze_soak.py; this step checks what must hold at every
// moment and writes s4-soak.json.
//
// Safety: the run ends early, outputs stopped cleanly, when the recording
// drive falls below 8 GB free, or when the stop file the QA script watches
// with (GPU temperature) appears. Global audio devices are muted for the
// whole run so no room sound is ever recorded.
#include "qa/QaRunner.hpp"

#include "qa/QaNetwork.hpp"

#include "alerts/AlertEngine.hpp"
#include "app/Studio.hpp"
#include "automation/Automation.hpp"
#include "automation/AutomationEngine.hpp"
#include "chat/ChatAssets.hpp"
#include "chat/ChatModel.hpp"
#include "chat/ChatService.hpp"
#include "chat/ImageCache.hpp"
#include "core/AppSettings.hpp"
#include "core/Log.hpp"
#include "core/ProcessStats.hpp"
#include "core/TestMedia.hpp"
#include "engine/BroadcastEngine.hpp"
#include "events/EventBus.hpp"
#include "events/TestEvents.hpp"
#include "overlay/LiquidGlassOverlay.hpp"
#include "twitch/TwitchBroker.hpp"
#include "ui/MainWindow.hpp"
#include "ui/SettingsPage.hpp"
#include "ui/chat/ChatView.hpp"
#include "ui/twitch/ActivityPage.hpp"

#include <QApplication>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>
#include <QUuid>

#include <obs.h>
#include <util/bmem.h>
#include <util/profiler.h>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <vector>

#pragma comment(lib, "iphlpapi.lib")

namespace spindle::qa {

using namespace engine;
using namespace automation;

namespace {

// --- measuring the process ----------------------------------------------------------------

quint64 heapBytes()
{
	HANDLE heaps[256];
	const DWORD n = GetProcessHeaps(256, heaps);
	quint64 total = 0;
	for (DWORD i = 0; i < n && i < 256; ++i) {
		HEAP_SUMMARY hs{};
		hs.cb = sizeof(hs);
		if (HeapSummary(heaps[i], 0, &hs))
			total += hs.cbAllocated;
	}
	return total;
}

// Committed private memory of this process by region size (S4-31), from a
// VirtualQuery walk (no heap lock is taken).
QJsonObject privateRegions()
{
	static const quint64 edges[] = {64 * 1024, 1024 * 1024, 16 * 1024 * 1024};
	static const char *names[] = {"under64K", "64Kto1M", "1Mto16M", "over16M"};
	quint64 bytes[4] = {}, count[4] = {};
	quint64 mapped = 0, image = 0;
	MEMORY_BASIC_INFORMATION mbi{};
	const char *addr = nullptr;
	while (VirtualQuery(addr, &mbi, sizeof(mbi)) == sizeof(mbi)) {
		if (mbi.State == MEM_COMMIT) {
			if (mbi.Type == MEM_PRIVATE) {
				int b = 0;
				while (b < 3 && mbi.RegionSize >= edges[b])
					++b;
				bytes[b] += mbi.RegionSize;
				++count[b];
			} else if (mbi.Type == MEM_MAPPED) {
				mapped += mbi.RegionSize;
			} else if (mbi.Type == MEM_IMAGE) {
				image += mbi.RegionSize;
			}
		}
		const char *next = static_cast<const char *>(mbi.BaseAddress) + mbi.RegionSize;
		if (next <= addr)
			break;
		addr = next;
	}
	QJsonObject o;
	for (int b = 0; b < 4; ++b)
		o[QLatin1String(names[b])] = QJsonArray{double(count[b]), std::round(bytes[b] / 1048576.0 * 10) / 10};
	o[QStringLiteral("mappedMB")] = std::round(mapped / 1048576.0 * 10) / 10;
	o[QStringLiteral("imageMB")] = std::round(image / 1048576.0 * 10) / 10;
	return o;
}

// A heap census (S4-31, opt-in): every busy heap block by size, and the committed
// private regions. Two censuses show which allocation sizes grow; the later one samples
// blocks of those sizes, and new regions, so the module addresses and text inside them
// name the code that made them. Walked under each heap's lock, into memory that is not
// on any heap (allocating from a heap while walking it would change the walk).
struct Census {
	double t = 0;
	std::map<quint64, std::pair<quint64, quint64>> bySize; // block size -> (count, bytes)
	std::map<quint64, quint64> regions;                    // committed private region base -> size
};

struct RawBuf {
	quint64 *p = nullptr;
	size_t cap = 0;
	explicit RawBuf(size_t n) : cap(n)
	{
		if (n)
			p = static_cast<quint64 *>(VirtualAlloc(nullptr, n * sizeof(quint64), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
		if (!p)
			cap = 0;
	}
	~RawBuf()
	{
		if (p)
			VirtualFree(p, 0, MEM_RELEASE);
	}
	RawBuf(const RawBuf &) = delete;
	RawBuf &operator=(const RawBuf &) = delete;
};

struct ModuleRange {
	quint64 base, end;
	QString name;
};

std::vector<ModuleRange> loadedModules()
{
	std::vector<ModuleRange> out;
	HMODULE mods[1024];
	DWORD needed = 0;
	if (!EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &needed))
		return out;
	const DWORD n = std::min<DWORD>(needed / sizeof(HMODULE), 1024);
	for (DWORD i = 0; i < n; ++i) {
		MODULEINFO mi{};
		wchar_t name[MAX_PATH] = {};
		if (!GetModuleInformation(GetCurrentProcess(), mods[i], &mi, sizeof(mi)))
			continue;
		GetModuleBaseNameW(GetCurrentProcess(), mods[i], name, MAX_PATH);
		out.push_back({quint64(mi.lpBaseOfDll), quint64(mi.lpBaseOfDll) + mi.SizeOfImage, QString::fromWCharArray(name)});
	}
	std::sort(out.begin(), out.end(), [](const ModuleRange &a, const ModuleRange &b) { return a.base < b.base; });
	return out;
}

// What a copied block holds: module addresses (vtables, functions) and readable text.
QJsonObject describeBytes(const unsigned char *bytes, size_t n, const std::vector<ModuleRange> &mods)
{
	QJsonArray ptrs;
	for (size_t i = 0; i + 8 <= n; i += 8) {
		quint64 v;
		memcpy(&v, bytes + i, 8);
		auto it = std::upper_bound(mods.begin(), mods.end(), v,
					   [](quint64 x, const ModuleRange &m) { return x < m.base; });
		if (it == mods.begin())
			continue;
		--it;
		if (v < it->end)
			ptrs.append(QStringLiteral("+%1 %2+0x%3").arg(i).arg(it->name).arg(v - it->base, 0, 16));
	}
	QJsonArray text;
	QByteArray run;
	for (size_t i = 0; i <= n; ++i) {
		const unsigned char c = i < n ? bytes[i] : 0;
		if (c >= 32 && c < 127) {
			run.append(char(c));
			continue;
		}
		// UTF-16 text: skip the zero byte between characters.
		if (c == 0 && i > 0 && i + 1 < n && bytes[i - 1] != 0 && bytes[i + 1] >= 32 && bytes[i + 1] < 127 && !run.isEmpty())
			continue;
		if (run.size() >= 5)
			text.append(QString::fromLatin1(run.left(80)));
		run.clear();
	}
	QJsonObject o;
	o[QStringLiteral("hex")] =
		QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(bytes), int(std::min<size_t>(n, 64))).toHex(' '));
	if (!ptrs.isEmpty())
		o[QStringLiteral("modulePointers")] = ptrs;
	if (!text.isEmpty())
		o[QStringLiteral("text")] = text;
	return o;
}

Census heapCensus(const QString &file, double t, const Census *before)
{
	Census c;
	c.t = t;
	QElapsedTimer timer;
	timer.start();
	HANDLE heaps[256];
	const DWORD nh = std::min<DWORD>(GetProcessHeaps(256, heaps), 256);
	QJsonArray perHeap;
	// Large busy blocks (64 KiB and up), to tell regions that hold one from others.
	RawBuf large(2 * 65536);
	size_t nLarge = 0;
	for (DWORD h = 0; h < nh; ++h) {
		if (!HeapLock(heaps[h]))
			continue;
		size_t count = 0;
		PROCESS_HEAP_ENTRY e{};
		while (HeapWalk(heaps[h], &e))
			if (e.wFlags & PROCESS_HEAP_ENTRY_BUSY)
				++count;
		RawBuf sizes(count + 1024);
		size_t filled = 0;
		e = PROCESS_HEAP_ENTRY{};
		while (sizes.p && HeapWalk(heaps[h], &e)) {
			if (!(e.wFlags & PROCESS_HEAP_ENTRY_BUSY))
				continue;
			if (filled < sizes.cap)
				sizes.p[filled++] = e.cbData;
			if (e.cbData >= 65536 && nLarge < 65536 && large.p) {
				large.p[2 * nLarge] = quint64(e.lpData);
				large.p[2 * nLarge + 1] = e.cbData;
				++nLarge;
			}
		}
		HeapUnlock(heaps[h]);
		quint64 bytes = 0;
		for (size_t i = 0; i < filled; ++i) {
			auto &v = c.bySize[sizes.p[i]];
			++v.first;
			v.second += sizes.p[i];
			bytes += sizes.p[i];
		}
		perHeap.append(QJsonArray{double(h), double(filled), std::round(bytes / 1048576.0 * 10) / 10});
	}
	const double walkMs = double(timer.elapsed());
	MEMORY_BASIC_INFORMATION mbi{};
	const char *addr = nullptr;
	std::map<quint64, DWORD> protect;
	while (VirtualQuery(addr, &mbi, sizeof(mbi)) == sizeof(mbi)) {
		if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE) {
			c.regions[quint64(mbi.BaseAddress)] = mbi.RegionSize;
			protect[quint64(mbi.BaseAddress)] = mbi.Protect;
		}
		const char *next = static_cast<const char *>(mbi.BaseAddress) + mbi.RegionSize;
		if (next <= addr)
			break;
		addr = next;
	}

	QJsonObject out;
	out[QStringLiteral("t")] = t;
	out[QStringLiteral("walkMs")] = walkMs;
	out[QStringLiteral("heaps")] = perHeap; // [index, busy blocks, busy MB]
	out[QStringLiteral("distinctSizes")] = double(c.bySize.size());
	if (before) {
		struct Delta {
			quint64 size;
			qint64 dCount, dBytes;
			quint64 count;
		};
		std::vector<Delta> deltas;
		for (const auto &[size, v] : c.bySize) {
			auto it = before->bySize.find(size);
			const quint64 bc = it == before->bySize.end() ? 0 : it->second.first;
			const quint64 bb = it == before->bySize.end() ? 0 : it->second.second;
			deltas.push_back({size, qint64(v.first) - qint64(bc), qint64(v.second) - qint64(bb), v.first});
		}
		for (const auto &[size, v] : before->bySize)
			if (!c.bySize.count(size))
				deltas.push_back({size, -qint64(v.first), -qint64(v.second), 0});
		qint64 total = 0;
		for (const Delta &d : deltas)
			total += d.dBytes;
		out[QStringLiteral("sinceT")] = before->t;
		out[QStringLiteral("busyDeltaMB")] = std::round(total / 1048576.0 * 100) / 100;
		std::sort(deltas.begin(), deltas.end(), [](const Delta &a, const Delta &b) { return a.dBytes > b.dBytes; });
		QJsonArray top;
		for (size_t i = 0; i < deltas.size() && i < 60; ++i)
			top.append(QJsonArray{double(deltas[i].size), double(deltas[i].dCount), double(deltas[i].dBytes),
					      double(deltas[i].count)});
		out[QStringLiteral("growthBySize")] = top; // [size, +count, +bytes, count now]
		// Growth by size band, so many small sizes add up.
		static const quint64 edges[] = {32, 64, 128, 256, 512, 1024, 4096, 16384, 65536, 1048576, ~0ull};
		qint64 band[11] = {}, bandN[11] = {};
		for (const Delta &d : deltas) {
			int b = 0;
			while (d.size >= edges[b])
				++b;
			band[b] += d.dBytes;
			bandN[b] += d.dCount;
		}
		QJsonObject bands;
		for (int b = 0; b < 11; ++b)
			bands[QStringLiteral("under%1").arg(b < 10 ? QString::number(edges[b]) : QStringLiteral("Inf"))] =
				QJsonArray{double(bandN[b]), double(std::llround(band[b] / 1024.0))};
		out[QStringLiteral("growthByBandKB")] = bands; // [+count, +KB]

		// Samples of the sizes that grew most: up to 16 blocks each, spread over the heap.
		const std::vector<ModuleRange> mods = loadedModules();
		constexpr int kSizes = 16, kPer = 16, kBytes = 512;
		struct Want {
			quint64 size, every, seen;
			int taken;
		} want[kSizes] = {};
		int nWant = 0;
		for (size_t i = 0; i < deltas.size() && nWant < kSizes; ++i)
			if (deltas[i].dBytes >= 128 * 1024 && deltas[i].dCount > 0)
				want[nWant++] = {deltas[i].size, std::max<quint64>(1, deltas[i].count / kPer), 0, 0};
		const size_t slot = 1 + kBytes / 8;
		RawBuf copies(size_t(kSizes) * kPer * slot);
		for (DWORD h = 0; h < nh && copies.p && nWant > 0; ++h) {
			if (!HeapLock(heaps[h]))
				continue;
			PROCESS_HEAP_ENTRY e{};
			while (HeapWalk(heaps[h], &e)) {
				if (!(e.wFlags & PROCESS_HEAP_ENTRY_BUSY))
					continue;
				for (int w = 0; w < nWant; ++w) {
					if (e.cbData != want[w].size || want[w].taken >= kPer)
						continue;
					if (want[w].seen++ % want[w].every != 0)
						break;
					quint64 *dst = copies.p + (size_t(w) * kPer + want[w].taken) * slot;
					dst[0] = quint64(e.lpData);
					memcpy(dst + 1, e.lpData, std::min<size_t>(e.cbData, kBytes));
					++want[w].taken;
					break;
				}
			}
			HeapUnlock(heaps[h]);
		}
		QJsonArray samples;
		for (int w = 0; w < nWant && copies.p; ++w) {
			QJsonObject sz;
			sz[QStringLiteral("size")] = double(want[w].size);
			QJsonArray blocks;
			for (int k = 0; k < want[w].taken; ++k) {
				const quint64 *src = copies.p + (size_t(w) * kPer + k) * slot;
				blocks.append(describeBytes(reinterpret_cast<const unsigned char *>(src + 1),
							    std::min<size_t>(want[w].size, kBytes), mods));
			}
			sz[QStringLiteral("blocks")] = blocks;
			samples.append(sz);
		}
		out[QStringLiteral("samples")] = samples;

		// New or resized committed private regions: does a large heap block sit in it,
		// and what do the others hold?
		quint64 newBytes[2] = {}, newCount[2] = {};
		QJsonArray other;
		for (const auto &[base, size] : c.regions) {
			auto it = before->regions.find(base);
			if (it != before->regions.end() && it->second == size)
				continue;
			int kind = 1; // no large heap block in it
			for (size_t i = 0; i < nLarge; ++i) {
				const quint64 b = large.p[2 * i];
				if (b >= base && b < base + size) {
					kind = 0;
					break;
				}
			}
			newBytes[kind] += size;
			++newCount[kind];
			const DWORD p = protect[base];
			const bool readable = !(p & (PAGE_GUARD | PAGE_NOACCESS)) &&
					      (p & (PAGE_READWRITE | PAGE_READONLY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE));
			if (kind == 1 && size >= 65536 && other.size() < 40 && readable) {
				unsigned char buf[512];
				SIZE_T got = 0;
				if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(base), buf, sizeof(buf), &got) && got) {
					QJsonObject r = describeBytes(buf, got, mods);
					r[QStringLiteral("regionKB")] = double(size / 1024);
					MEMORY_BASIC_INFORMATION m2{};
					if (VirtualQuery(reinterpret_cast<void *>(base), &m2, sizeof(m2)))
						r[QStringLiteral("allocBaseOffsetKB")] = double((base - quint64(m2.AllocationBase)) / 1024);
					other.append(r);
				}
			}
		}
		out[QStringLiteral("newRegionsMB")] =
			QJsonObject{{QStringLiteral("withLargeHeapBlock"), QJsonArray{double(newCount[0]), std::round(newBytes[0] / 1048576.0 * 10) / 10}},
				    {QStringLiteral("other"), QJsonArray{double(newCount[1]), std::round(newBytes[1] / 1048576.0 * 10) / 10}}};
		out[QStringLiteral("newOtherSamples")] = other;
	}
	out[QStringLiteral("totalMs")] = double(timer.elapsed());
	QFile f(file);
	if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
		f.write(QJsonDocument(out).toJson(QJsonDocument::Indented));
	return c;
}

int threadsOfThisProcess()
{
	const DWORD self = GetCurrentProcessId();
	HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snap == INVALID_HANDLE_VALUE)
		return -1;
	PROCESSENTRY32W pe{};
	pe.dwSize = sizeof(pe);
	int n = -1;
	for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
		if (pe.th32ProcessID == self) {
			n = int(pe.cntThreads);
			break;
		}
	CloseHandle(snap);
	return n;
}

// --- libobs's own frame timings (the profiler ObsEngine runs) -------------------------------

// Microseconds -> count, for the graphics thread's frame interval and render time.
struct FrameHistograms {
	std::map<uint64_t, uint64_t> interval;
	std::map<uint64_t, uint64_t> render;
	bool found = false;
};

FrameHistograms frameHistograms()
{
	FrameHistograms h;
	profiler_snapshot_t *snap = profile_snapshot_create();
	if (!snap)
		return h;
	profiler_snapshot_enumerate_roots(
		snap,
		[](void *ctx, profiler_snapshot_entry_t *e) -> bool {
			const char *name = profiler_snapshot_entry_name(e);
			// One root per graphics thread: every video reset starts a new one
			// under the same name. Counts are summed over all of them (the old
			// ones no longer change), so a difference covers whichever runs.
			if (!name || std::strncmp(name, "obs_graphics_thread(", 20) != 0)
				return true;
			auto *out = static_cast<FrameHistograms *>(ctx);
			auto copy = [](profiler_time_entries_t *t, std::map<uint64_t, uint64_t> &m) {
				if (!t)
					return;
				for (size_t i = 0; i < t->num; ++i)
					m[t->array[i].time_delta] += t->array[i].count;
			};
			copy(profiler_snapshot_entry_times_between_calls(e), out->interval);
			copy(profiler_snapshot_entry_times(e), out->render);
			out->found = true;
			return true;
		},
		&h);
	profile_snapshot_free(snap);
	return h;
}

std::map<uint64_t, uint64_t> minus(const std::map<uint64_t, uint64_t> &a, const std::map<uint64_t, uint64_t> &b)
{
	std::map<uint64_t, uint64_t> d;
	for (const auto &[k, v] : a) {
		const auto it = b.find(k);
		const uint64_t base = it == b.end() ? 0 : it->second;
		if (v > base)
			d[k] = v - base;
	}
	return d;
}

QJsonObject summary(const std::map<uint64_t, uint64_t> &h, double frameUs)
{
	uint64_t total = 0;
	for (const auto &[k, v] : h)
		total += v;
	auto at = [&](double q) -> double {
		if (!total)
			return 0;
		const uint64_t want = uint64_t(std::ceil(q * double(total)));
		uint64_t seen = 0;
		for (const auto &[k, v] : h) {
			seen += v;
			if (seen >= want)
				return double(k) / 1000.0;
		}
		return double(h.rbegin()->first) / 1000.0;
	};
	uint64_t late = 0; // more than 1.5 frames apart
	for (const auto &[k, v] : h)
		if (double(k) > frameUs * 1.5)
			late += v;
	return {{QStringLiteral("count"), double(total)},
		{QStringLiteral("p50Ms"), at(0.50)},
		{QStringLiteral("p95Ms"), at(0.95)},
		{QStringLiteral("p99Ms"), at(0.99)},
		{QStringLiteral("p999Ms"), at(0.999)},
		{QStringLiteral("maxMs"), total ? double(h.rbegin()->first) / 1000.0 : 0.0},
		{QStringLiteral("over1_5Frames"), double(late)}};
}

// --- a fixture outlet: armed rules reply into nothing ------------------------------------------

class FixtureOutlet final : public TwitchOutlet {
public:
	bool fixture() const override { return true; }
	QString chatBlocker() const override { return QString(); }
	void sendBotChat(const QString &, Done done) override
	{
		QTimer::singleShot(20, qApp, [done]() {
			twitch::HelixResult r;
			r.httpStatus = 200;
			r.ok = true;
			done(r);
		});
	}
	QString botUserId() const override { return QStringLiteral("fixture-bot"); }
	QString broadcasterId() const override { return QStringLiteral("fixture-broadcaster"); }
};

// A moderation event as EventSub sends it: the message or the viewer it acts on.
twitch::ActivityEvent moderation(const QString &type, const QString &messageId, const QString &targetUserId)
{
	twitch::ActivityEvent t;
	t.type = type;
	t.fake = true;
	t.timestamp = QDateTime::currentDateTimeUtc();
	t.messageId = messageId;
	t.targetUserId = targetUserId;
	return t;
}

// UI timer lateness in whole milliseconds, 0..999 and one bucket for a second or more:
// constant memory for any length of run, so the instrument does not add to the slope it
// measures.
struct LateHistogram {
	std::array<quint64, 1001> n{};
	quint64 total = 0;
	double worst = 0;
	void add(double ms)
	{
		++n[size_t(std::clamp(ms, 0.0, 1000.0))];
		++total;
		worst = std::max(worst, ms);
	}
	double quantile(double q) const
	{
		if (!total)
			return 0;
		const quint64 want = quint64(std::ceil(q * double(total)));
		quint64 seen = 0;
		for (size_t i = 0; i < n.size(); ++i) {
			seen += n[i];
			if (seen >= want)
				return double(i);
		}
		return 1000;
	}
	quint64 over(int ms) const
	{
		quint64 c = 0;
		for (size_t i = size_t(ms) + 1; i < n.size(); ++i)
			c += n[i];
		return c;
	}
};

QString compact(const QJsonObject &o)
{
	return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

double r1(double v)
{
	return std::round(v * 10) / 10;
}

} // namespace

void QaRunner::stepStage4Soak()
{
	const int minutes = std::clamp(m_script.value(QStringLiteral("soakMinutes")).toInt(240), 2, 300);
	const int alertEvery = std::clamp(m_script.value(QStringLiteral("alertEverySec")).toInt(15), 8, 30);
	const QString gpuWindow = m_script.value(QStringLiteral("gpuWindow")).toString();
	const QString clip = m_script.value(QStringLiteral("soakClip")).toString();
	const QString pack = m_script.value(QStringLiteral("syncPack")).toString();
	const QString lgm = m_script.value(QStringLiteral("lgmSource")).toString();
	const QString stopFile = m_script.value(QStringLiteral("soakStopFile")).toString();
	// Off unless asked for (S4-31): HeapSummary walks every process heap under its lock, and
	// its cost grows with the heap (11 to 116 ms a sample over 90 minutes), so sampling it
	// every 10 s stalled the threads that allocate, the render thread among them, and the
	// soak measured its own lag and skipped frames.
	const bool sampleHeap = m_script.value(QStringLiteral("soakHeapSummary")).toBool(false);
	// Minutes at which to take a heap census (see heapCensus); none unless asked for.
	std::vector<double> censusAt;
	for (const QJsonValue &v : m_script.value(QStringLiteral("soakHeapCensus")).toArray())
		censusAt.push_back(v.toDouble() * 60.0);
	const int port = m_script.value(QStringLiteral("rtmpPort")).toInt(19380);
	const QString ffmpeg = m_script.value(QStringLiteral("ffmpeg")).toString();

	BroadcastEngine *e = m_studio->engine();
	chat::ChatService *chatSvc = chat::ChatService::instance();
	twitch::TwitchBroker *broker = twitch::TwitchBroker::instance();
	alerts::AlertEngine *alertsEng = alerts::AlertEngine::instance();
	AutomationEngine *ae = AutomationEngine::instance();
	overlay::LiquidGlassOverlay *ov = overlay::LiquidGlassOverlay::instance();
	auto *activity = qobject_cast<ui::ActivityPage *>(m_window->page(QStringLiteral("activity")));
	QWidget *chatPage = m_window->page(QStringLiteral("chat"));
	ui::ChatView *chatView = chatPage ? chatPage->findChild<ui::ChatView *>() : nullptr;
	if (!e || !chatSvc || !broker || !alertsEng || !ae || !activity || !chatView)
		return fail(QStringLiteral("a service or page is missing"));
	if (broker->state() != twitch::ConnectionState::SignedOut && broker->state() != twitch::ConnectionState::NeedsClientId)
		return fail(QStringLiteral("a Twitch account is in use; the soak runs only without one"));
	if (e->outputsActive())
		return fail(QStringLiteral("an output is already active"));
	if (ffmpeg.isEmpty() || !e->streamingAvailable())
		return fail(QStringLiteral("no local RTMP listener (ffmpeg) or streaming unavailable"));
	if (pack.isEmpty() || !QFileInfo(pack).isDir())
		return fail(QStringLiteral("the generated sync pack is missing"));
	m_watchdog.start((minutes * 60 + 900) * 1000);
	holdFixtureMedia();
	// No line carries a picture (see above); the run checks that none is fetched.
	chat::ImageCache *images = chatSvc->assets()->images();
	const quint64 fetchedBefore = images->fetchedCount();

	auto problems = std::make_shared<QStringList>();
	auto expect = [problems](bool ok, const QString &what) {
		if (!ok && !problems->contains(what))
			problems->append(what);
		return ok;
	};
	auto d = std::make_shared<QJsonObject>();

	// --- the preset, a collection of its own, no room sound ----------------------------------
	QString err, err2;
	if (!m_window->settingsPage()->applyStudioPreset(&err, false))
		return fail(QStringLiteral("studio preset not applied: %1").arg(err));
	if (!m_studio->createCollection(QStringLiteral("QA Soak 4"), false, &err) &&
	    !m_studio->openCollection(QStringLiteral("QA Soak 4"), &err2))
		return fail(QStringLiteral("soak collection not opened: %1 / %2").arg(err, err2));
	auto muted = std::make_shared<QStringList>();
	for (const AudioChannelInfo &c : e->audioChannels())
		if (c.global && !c.muted && e->setMuted(c.sourceUuid, true))
			muted->append(c.sourceUuid);

	const VideoConfig v = m_studio->settings().profile().video;
	const QString sceneA = e->createScene(QStringLiteral("Soak program"), &err);
	const QString sceneB = e->createScene(QStringLiteral("Soak media"), &err);
	if (sceneA.isEmpty() || sceneB.isEmpty())
		return fail(QStringLiteral("soak scenes not created: %1").arg(err));
	e->addSource(sceneA, QStringLiteral("spindle_test_pattern"), QStringLiteral("Soak pattern"), QString(), &err);
	bool captureAdded = false;
	if (!gpuWindow.isEmpty()) {
		const qint64 cap = e->addSource(sceneA, QStringLiteral("window_capture"), QStringLiteral("Soak GPU load"),
						compact({{QStringLiteral("window"), gpuWindow},
							 {QStringLiteral("method"), 2}, // Windows Graphics Capture
							 {QStringLiteral("priority"), 0},
							 {QStringLiteral("cursor"), false},
							 {QStringLiteral("client_area"), true}}),
						&err);
		captureAdded = cap > 0;
		if (captureAdded) {
			ItemTransform t;
			e->itemTransform(sceneA, cap, &t);
			t.posX = double(v.baseWidth) - 1280.0 - 40.0;
			t.posY = double(v.baseHeight) - 720.0 - 40.0;
			e->setItemTransform(sceneA, cap, t);
		}
	}
	expect(gpuWindow.isEmpty() || captureAdded, QStringLiteral("window capture of the GPU load not added: %1").arg(err));
	(*d)[QStringLiteral("windowCapture")] = captureAdded;
	const QString mediaDir = QDir(m_out).filePath(QStringLiteral("media"));
	const struct {
		int hz;
		uint32_t mixers;
	} tones[] = {{440, 0x1}, {1000, 0x2}, {2500, 0x4}};
	for (const auto &t : tones) {
		const QString path = testmedia::ensureSteadyTone(mediaDir, t.hz, &err);
		const QString name = QStringLiteral("Soak tone %1 Hz").arg(t.hz);
		e->addSource(sceneA, QStringLiteral("ffmpeg_source"), name,
			     compact({{QStringLiteral("local_file"), QDir::toNativeSeparators(path)},
				      {QStringLiteral("is_local_file"), true},
				      {QStringLiteral("looping"), true},
				      {QStringLiteral("restart_on_activate"), false}}),
			     &err);
		for (const SceneItemInfo &it : e->sceneItems(sceneA))
			if (it.name == name) {
				e->setMixers(it.sourceUuid, t.mixers);
				e->setMonitoring(it.sourceUuid, false, nullptr);
				e->setVolumeDb(it.sourceUuid, -12.0f);
			}
	}
	// Scene B: scene A nested, the clip on top (decoded at 1080p60, shown smaller).
	e->addExistingScene(sceneB, sceneA, &err);
	if (!clip.isEmpty() && QFileInfo(clip).isFile()) {
		const qint64 item = e->addSource(sceneB, QStringLiteral("ffmpeg_source"), QStringLiteral("Soak clip"),
						 compact({{QStringLiteral("local_file"), QDir::toNativeSeparators(clip)},
							  {QStringLiteral("is_local_file"), true},
							  {QStringLiteral("looping"), true},
							  {QStringLiteral("restart_on_activate"), false}}),
						 &err);
		if (item > 0) {
			ItemTransform t;
			e->itemTransform(sceneB, item, &t);
			t.posX = 40;
			t.posY = double(v.baseHeight) - 540.0 - 40.0;
			t.scaleX = t.scaleY = 0.5;
			e->setItemTransform(sceneB, item, t);
		}
	}
	// A badge the fixture rule hides for a few seconds.
	const qint64 badge = e->addSource(sceneA, QStringLiteral("color_source"), QStringLiteral("Soak badge"),
					  compact({{QStringLiteral("color"), double(0xFFC9B5EEu)},
						   {QStringLiteral("width"), 320},
						   {QStringLiteral("height"), 120}}),
					  &err);
	if (badge > 0) {
		ItemTransform t;
		e->itemTransform(sceneA, badge, &t);
		t.posX = 60;
		t.posY = 60;
		e->setItemTransform(sceneA, badge, t);
	}
	// Alerts from the generated pack, on the program.
	{
		QString why;
		expect(alertsEng->qaUsePackNow(pack, &why), QStringLiteral("sync pack not used: %1").arg(why));
		expect(alertsEng->createAlertScene(&why), QStringLiteral("alerts scene not created: %1").arg(why));
		expect(alertsEng->addAlertsToScene(sceneA, &why), QStringLiteral("alerts not added: %1").arg(why));
		expect(alertsEng->setEnabled(true, &why), QStringLiteral("alerts not turned on: %1").arg(why));
	}
	e->setCurrentScene(sceneA);

	// --- automation: armed against the fixture outlet ----------------------------------------
	const Mode modeBefore = ae->mode();
	for (const Rule &r : ae->rules())
		ae->removeRule(r.id);
	ae->clearAudit();
	ae->qaUseOutlet(std::make_unique<FixtureOutlet>());
	{
		Rule follow;
		follow.name = QStringLiteral("QA soak follow");
		follow.enabled = true;
		follow.trigger.kind = QStringLiteral("follow");
		Action hide;
		hide.type = kActSource;
		hide.sceneUuid = sceneA;
		hide.itemId = badge;
		hide.visible = false;
		hide.durationMs = 3000;
		Action wait;
		wait.type = kActWait;
		wait.durationMs = 200;
		Action reply;
		reply.type = kActReply;
		reply.text = QStringLiteral("Thanks for the follow, {user}!");
		follow.actions = {hide, wait, reply};
		Rule command;
		command.name = QStringLiteral("QA soak command");
		command.enabled = true;
		command.trigger.kind = QStringLiteral("command");
		command.trigger.command = QStringLiteral("soak");
		Action answer;
		answer.type = kActReply;
		answer.text = QStringLiteral("Hello {user}");
		command.actions = {answer};
		for (const Rule &r : {follow, command}) {
			QString why;
			expect(ae->saveRule(r, &why), QStringLiteral("soak rule not saved: %1").arg(why));
		}
		QString why;
		expect(ae->arm(&why), QStringLiteral("automation not armed: %1").arg(why));
	}

	// --- the overlay, when the owner's folder is given ----------------------------------------
	auto overlayOn = std::make_shared<bool>(false);
	if (!lgm.isEmpty() && ov && QFileInfo(QDir(lgm).filePath(QStringLiteral("script.js"))).isFile()) {
		ov->setUp(lgm, this, [=](bool ok, const QString &why) {
			if (!ok) {
				expect(false, QStringLiteral("overlay not set up: %1").arg(why));
				return;
			}
			QString e2;
			*overlayOn = !ov->addToScene(sceneA, &e2).isEmpty();
			ov->setTestOnProgram(true);
			expect(*overlayOn, QStringLiteral("overlay not added: %1").arg(e2));
		});
	}

	// --- outputs -------------------------------------------------------------------------------
	const QString recDir = QDir(m_out).filePath(QStringLiteral("soak-recording"));
	QDir().mkpath(recDir);
	{
		ProfileConfig p = m_studio->settings().profile();
		p.recording.directory = QDir::toNativeSeparators(recDir);
		p.stream.service = QStringLiteral("custom");
		p.stream.server = QStringLiteral("rtmp://127.0.0.1:%1/live").arg(port);
		p.stream.vodTrack = false;
		p.stream.reconnectRetries = 3;
		p.stream.reconnectDelaySec = 2;
		m_studio->updateProfile(p);
	}
	const QString key = QStringLiteral("spindle-qa-soak-") + QUuid::createUuid().toString(QUuid::Id128);
	if (!m_studio->setStreamKey(QStringLiteral("custom"), key, &err))
		return fail(QStringLiteral("throwaway key not stored: %1").arg(err));
	auto *listener = new QProcess(this);
	const QString listenerLog = QDir(m_out).filePath(QStringLiteral("soak-rtmp-listener.log"));
	listener->setProgram(ffmpeg);
	// Everything received is decoded nowhere and kept nowhere: -c copy into the
	// null muxer. Its progress lines (every 30 s) say how much arrived.
	listener->setArguments({QStringLiteral("-hide_banner"), QStringLiteral("-loglevel"), QStringLiteral("info"),
				QStringLiteral("-stats_period"), QStringLiteral("30"), QStringLiteral("-timeout"),
				QStringLiteral("120"), QStringLiteral("-listen"), QStringLiteral("1"), QStringLiteral("-i"),
				QStringLiteral("rtmp://127.0.0.1:%1/live/qa").arg(port), QStringLiteral("-map"), QStringLiteral("0"),
				QStringLiteral("-c"), QStringLiteral("copy"), QStringLiteral("-f"), QStringLiteral("null"),
				QStringLiteral("-")});
	listener->setStandardOutputFile(QProcess::nullDevice());
	listener->setStandardErrorFile(listenerLog);
	listener->start();
	if (!listener->waitForStarted(5000)) {
		m_studio->removeStreamKey(QStringLiteral("custom"), nullptr);
		return fail(QStringLiteral("the local RTMP listener did not start"));
	}

	m_window->showMaximized();
	m_window->showPage(QStringLiteral("broadcast"));

	struct State {
		QTimer tick;
		QElapsedTimer clock;
		QElapsedTimer sinceTick;
		std::vector<double> lateMs; // since the last sample (at most 100: reserved, reused)
		bool sampledLastTick = false; // diagnostic (S4-31)
		double lateAfterSample = 0;
		double lateOtherMax = 0;
		LateHistogram late;
		procstats::Sampler family{10000};
		// Largest size each bounded model reached at any sample.
		int maxChat = 0, maxLayouts = 0, maxActivity = 0, maxRecent = 0, maxPending = 0, maxHistory = 0,
		    maxAudit = 0, maxQueue = 0;
		// Every automation run of the whole soak, by outcome, read from the audit as it
		// goes (the audit itself keeps only the latest entries).
		quint64 lastAuditId = 0;
		QMap<QString, int> armedOutcomes;
		QMap<QString, int> dryOutcomes;
		bool outputsStopped = false; // samples after this are not part of the series
		QFile samples;
		quint64 n = 0;
		quint64 injected = 0;
		int alertsQueued = 0;
		int pageIndex = 0;
		int sceneFlips = 0;
		int deletes = 0, userClears = 0, chatClears = 0, overlayReloads = 0, fixtureFollows = 0;
		QString lastMessageId;
		QString lastUserId;
		bool sceneIsA = true;
		bool stopping = false;
		QString endReason = QStringLiteral("time");
		QStringList external;
		FrameHistograms framesAtStart;
		FrameHistograms framesAtWarmup;
		bool warmupMarked = false;
		EngineStats statsAtStart;
		int samplesWritten = 0;
		quint32 maxStreamDropped = 0;
		int maxReconnects = 0;
		bool streamFailed = false;
		bool recordingFailed = false;
		size_t censusNext = 0;
		std::shared_ptr<Census> census;
	};
	auto st = std::make_shared<State>();
	st->samples.setFileName(QDir(m_out).filePath(QStringLiteral("s4-soak-samples.jsonl")));
	if (!st->samples.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
		expect(false, QStringLiteral("the sample file could not be written"));

	const QStringList pages{QStringLiteral("broadcast"), QStringLiteral("chat"),     QStringLiteral("alerts"),
				QStringLiteral("activity"),  QStringLiteral("broadcast"), QStringLiteral("automation"),
				QStringLiteral("chat"),      QStringLiteral("insights"),  QStringLiteral("broadcast"),
				QStringLiteral("music"),     QStringLiteral("scenes"),    QStringLiteral("audio")};
	const QStringList chatKinds{QStringLiteral("chat"),       QStringLiteral("chat-long"), QStringLiteral("chat"),
				    QStringLiteral("chat-reply"), QStringLiteral("chat"),       QStringLiteral("chat-long"),
				    QStringLiteral("chat-mod"),   QStringLiteral("chat")};
	const QStringList otherKinds{QStringLiteral("follow"), QStringLiteral("sub"),   QStringLiteral("resub"),
				     QStringLiteral("gift"),   QStringLiteral("cheer"), QStringLiteral("raid"),
				     QStringLiteral("redemption"), QStringLiteral("notice")};
	const int warmupMin = std::min(30, std::max(1, minutes / 4));
	(*d)[QStringLiteral("minutes")] = minutes;
	(*d)[QStringLiteral("heapSummary")] = sampleHeap;
	(*d)[QStringLiteral("warmupMinutes")] = warmupMin;
	(*d)[QStringLiteral("alertEverySec")] = alertEvery;

	auto takeSample = [=]() {
		const double t = st->clock.elapsed() / 1000.0;
		QJsonObject s;
		s[QStringLiteral("t")] = r1(t);
		PROCESS_MEMORY_COUNTERS_EX mc{};
		if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&mc), sizeof(mc))) {
			s[QStringLiteral("privateMB")] = std::round(mc.PrivateUsage / 1048576.0 * 100) / 100;
			s[QStringLiteral("workingSetMB")] = std::round(mc.WorkingSetSize / 1048576.0 * 100) / 100;
		}
		// What each part of the sample costs on the UI thread (S4-31).
		QElapsedTimer part;
		QJsonObject cost;
		auto lap = [&](const char *name) {
			cost[QLatin1String(name)] = std::round(part.nsecsElapsed() / 1e4) / 100;
			part.restart();
		};
		part.start();
		if (sampleHeap)
			s[QStringLiteral("heapMB")] = std::round(heapBytes() / 1048576.0 * 100) / 100;
		lap("heap");
		s[QStringLiteral("libobsAllocs")] = double(bnum_allocs());
		const procstats::Totals tot = st->family.sample();
		lap("family");
		s[QStringLiteral("familyPrivateMB")] = std::round(tot.privateBytes / 1048576.0 * 10) / 10;
		s[QStringLiteral("family")] = tot.processCount;
		// The same, without the QA step's own RTMP listener (an ffmpeg.exe
		// child that buffers what it receives): the soak gates the app's
		// family on this one, so the harness cannot pass or fail it.
		quint64 familyNoListener = 0;
		for (const procstats::ProcessInfo &p : tot.processes)
			if (p.name.compare(QStringLiteral("ffmpeg.exe"), Qt::CaseInsensitive) != 0)
				familyNoListener += p.privateBytes;
		s[QStringLiteral("familyPrivateNoListenerMB")] = std::round(familyNoListener / 1048576.0 * 10) / 10;
		DWORD h = 0;
		GetProcessHandleCount(GetCurrentProcess(), &h);
		s[QStringLiteral("handles")] = double(h);
		s[QStringLiteral("gdi")] = double(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS));
		s[QStringLiteral("user")] = double(GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS));
		s[QStringLiteral("threads")] = threadsOfThisProcess();
		lap("counters");
		const EngineStats es = e->stats(recDir);
		lap("stats");
		s[QStringLiteral("fps")] = r1(es.activeFps);
		s[QStringLiteral("renderMs")] = std::round(es.avgRenderMs * 1000) / 1000;
		s[QStringLiteral("renderLagged")] = double(es.renderLagged - st->statsAtStart.renderLagged);
		s[QStringLiteral("renderTotal")] = double(es.renderTotal - st->statsAtStart.renderTotal);
		s[QStringLiteral("encodeSkipped")] = double(es.encodeSkipped - st->statsAtStart.encodeSkipped);
		s[QStringLiteral("encodeTotal")] = double(es.encodeTotal - st->statsAtStart.encodeTotal);
		s[QStringLiteral("captureStalled")] = es.captureStalled;
		s[QStringLiteral("diskFreeGB")] = es.diskKnown ? std::round(es.diskFreeBytes / 1073741824.0 * 10) / 10 : -1.0;
		const StreamStatus ss = e->streamingStatus();
		const OutputStatus rs = e->recordingStatus();
		s[QStringLiteral("streamPhase")] = int(ss.phase);
		s[QStringLiteral("streamDropped")] = double(ss.droppedFrames);
		s[QStringLiteral("streamTotal")] = double(ss.totalFrames);
		s[QStringLiteral("streamKbps")] = r1(ss.kbps);
		s[QStringLiteral("reconnects")] = ss.reconnectAttempts;
		s[QStringLiteral("recordPhase")] = int(rs.phase);
		s[QStringLiteral("recordDropped")] = double(rs.droppedFrames);
		s[QStringLiteral("recordTotal")] = double(rs.totalFrames);
		st->maxStreamDropped = std::max(st->maxStreamDropped, ss.droppedFrames);
		st->maxReconnects = std::max(st->maxReconnects, ss.reconnectAttempts);
		st->streamFailed = st->streamFailed || ss.phase == StreamPhase::Failed;
		st->recordingFailed = st->recordingFailed || rs.phase == OutputPhase::Failed;
		const int chatRows = chatSvc->model()->rowCount();
		const int layouts = chatView->chatDelegate()->cachedLayouts();
		const int activityRows = activity->rowCount();
		const int recent = int(broker->recentActivity().size());
		const int pending = int(alertsEng->pending().size());
		const int history = int(alertsEng->history().size());
		const QVector<AuditEntry> audit = ae->audit();
		const int queued = ae->queuedCount();
		lap("models");
		st->maxChat = std::max(st->maxChat, chatRows);
		st->maxLayouts = std::max(st->maxLayouts, layouts);
		st->maxActivity = std::max(st->maxActivity, activityRows);
		st->maxRecent = std::max(st->maxRecent, recent);
		st->maxPending = std::max(st->maxPending, pending);
		st->maxHistory = std::max(st->maxHistory, history);
		st->maxAudit = std::max(st->maxAudit, int(audit.size()));
		st->maxQueue = std::max(st->maxQueue, queued);
		quint64 newest = st->lastAuditId;
		for (const AuditEntry &a : audit) {
			// Runs still going are read once they end.
			if (a.id <= st->lastAuditId || a.outcome.isEmpty() || a.outcome == QLatin1String("running"))
				continue;
			(a.mode == QLatin1String("armed") ? st->armedOutcomes : st->dryOutcomes)[a.outcome] += 1;
			newest = std::max(newest, a.id);
		}
		st->lastAuditId = newest;
		s[QStringLiteral("chatRows")] = chatRows;
		s[QStringLiteral("chatLayouts")] = layouts;
		s[QStringLiteral("activityRows")] = activityRows;
		s[QStringLiteral("brokerRecent")] = recent;
		s[QStringLiteral("alertPending")] = pending;
		s[QStringLiteral("alertHistory")] = history;
		s[QStringLiteral("audit")] = int(audit.size());
		s[QStringLiteral("automationQueue")] = queued;
		s[QStringLiteral("injected")] = double(st->injected);
		double lateMax = 0;
		for (double l : st->lateMs)
			lateMax = std::max(lateMax, l);
		s[QStringLiteral("uiLateMaxMs")] = r1(lateMax);
		st->lateMs.clear();
		// The tick right after a sample against every other tick (S4-31): a sample that
		// stalls the app shows here first.
		s[QStringLiteral("uiLateAfterSampleMs")] = r1(st->lateAfterSample);
		s[QStringLiteral("uiLateOtherMaxMs")] = r1(st->lateOtherMax);
		st->lateOtherMax = 0;
		QHash<quint32, QString> names;
		for (const procstats::ProcessInfo &p : tot.processes)
			names.insert(p.pid, p.name);
		const QStringList ext = externalConnections(names);
		lap("external");
		s[QStringLiteral("external")] = int(ext.size());
		// Populations that could grow, and private memory by region size, once a minute (S4-31).
		if (st->samplesWritten % 6 == 0) {
			s[QStringLiteral("widgets")] = int(QApplication::allWidgets().size());
			s[QStringLiteral("windowObjects")] = int(m_window->findChildren<QObject *>().size());
			s[QStringLiteral("appObjects")] = int(qApp->findChildren<QObject *>().size());
			int sources = 0;
			obs_enum_sources([](void *p, obs_source_t *) { ++*static_cast<int *>(p); return true; }, &sources);
			s[QStringLiteral("obsSources")] = sources;
			s[QStringLiteral("privateRegions")] = privateRegions();
			lap("populations");
		}
		if (st->censusNext < censusAt.size() && t >= censusAt[st->censusNext]) {
			const QString file =
				QDir(m_out).filePath(QStringLiteral("heap-census-%1.json").arg(int(std::lround(t / 60.0))));
			st->census = std::make_shared<Census>(heapCensus(file, r1(t), st->census.get()));
			++st->censusNext;
			lap("census");
		}
		s[QStringLiteral("sampleCostMs")] = cost;
		for (const QString &x : ext)
			if (!st->external.contains(x))
				st->external << x;
		if (st->samples.isOpen() && !st->outputsStopped) {
			st->samples.write(QJsonDocument(s).toJson(QJsonDocument::Compact));
			st->samples.write("\n");
			st->samples.flush();
		}
		if (!st->outputsStopped)
			++st->samplesWritten;
		return s;
	};

	auto finish = std::make_shared<std::function<void()>>();
	auto beginStop = [=](const QString &why) {
		if (st->stopping)
			return;
		st->stopping = true;
		st->endReason = why;
		st->tick.stop();
		(*finish)();
	};

	connect(&st->tick, &QTimer::timeout, this, [=]() {
		if (st->stopping)
			return;
		if (st->sinceTick.isValid()) {
			const double late = std::max(0.0, double(st->sinceTick.nsecsElapsed()) / 1e6 - 100.0);
			if (st->lateMs.size() < 1000)
				st->lateMs.push_back(late);
			if (st->sampledLastTick)
				st->lateAfterSample = late;
			else
				st->lateOtherMax = std::max(st->lateOtherMax, late);
			st->late.add(late);
		}
		st->sinceTick.start();
		const quint64 i = st->n++;

		// Chat, ten lines a second, a command every five seconds.
		twitch::ActivityEvent c = events::makeTestEvent(chatKinds.at(int(i % chatKinds.size())));
		// No badges: the overlay page would load their pictures from Twitch's CDN.
		c.badges.clear();
		if (i % 50 == 25) {
			c.text = QStringLiteral("!soak hello");
			twitch::ChatFragment f;
			f.kind = twitch::ChatFragment::Kind::Text;
			f.text = c.text;
			c.fragments = {f};
		}
		st->lastMessageId = c.messageId;
		st->lastUserId = c.userId;
		broker->injectFakeEvent(c);
		++st->injected;
		// Two other events a second.
		if (i % 5 == 2) {
			broker->injectFakeEvent(events::makeTestEvent(otherKinds.at(int((i / 5) % otherKinds.size()))));
			++st->injected;
		}
		// Moderation.
		if (i % 600 == 300 && !st->lastMessageId.isEmpty()) {
			broker->injectFakeEvent(moderation(QStringLiteral("channel.chat.message_delete"), st->lastMessageId, st->lastUserId));
			++st->deletes;
		}
		if (i % 3000 == 1500 && !st->lastUserId.isEmpty()) {
			broker->injectFakeEvent(moderation(QStringLiteral("channel.chat.clear_user_messages"), QString(), st->lastUserId));
			++st->userClears;
		}
		if (i % 18000 == 17000) {
			broker->injectFakeEvent(moderation(QStringLiteral("channel.chat.clear"), QString(), QString()));
			++st->chatClears;
		}
		// An alert at the fixed interval.
		if (i % quint64(alertEvery * 10) == quint64(alertEvery * 5)) {
			twitch::ActivityEvent f = events::makeTestEvent(QStringLiteral("follow"));
			f.userId = QStringLiteral("soak-%1").arg(i);
			f.userLogin = QStringLiteral("soak_viewer_%1").arg(i);
			f.userName = QStringLiteral("Soak_Viewer_%1").arg(i);
			events::BusEvent ev;
			ev.origin = events::Origin::Test;
			ev.at = QDateTime::currentDateTimeUtc();
			ev.twitch = f;
			ev.kind = events::kindOf(f);
			alertsEng->qaIntake(ev);
			++st->alertsQueued;
		}
		// A fixture follow every two minutes runs the armed rule for real.
		if (i % 1200 == 600) {
			twitch::ActivityEvent f;
			f.type = QStringLiteral("channel.follow");
			f.id = QStringLiteral("qa-soak-fx-%1").arg(i);
			f.timestamp = QDateTime::currentDateTimeUtc();
			f.userId = QStringLiteral("qa-soak-fx-%1").arg(i);
			f.userLogin = f.userId;
			f.userName = QStringLiteral("QaSoakFixture%1").arg(i);
			events::BusEvent ev;
			ev.origin = events::Origin::Live;
			ev.at = QDateTime::currentDateTimeUtc();
			ev.kind = events::kindOf(f);
			ev.twitch = f;
			ae->qaProcessLive(ev);
			++st->fixtureFollows;
		}
		// Pages, scenes, the overlay.
		if (i % 200 == 199) {
			st->pageIndex = (st->pageIndex + 1) % pages.size();
			m_window->showPage(pages.at(st->pageIndex));
		}
		if (i % 600 == 599) {
			st->sceneIsA = !st->sceneIsA;
			e->setCurrentScene(st->sceneIsA ? sceneA : sceneB);
			++st->sceneFlips;
		}
		if (*overlayOn && i % 6000 == 5999) {
			ov->qaReloadPages();
			++st->overlayReloads;
		}
		// The warm-up mark for the frame-time distribution.
		if (!st->warmupMarked && st->clock.elapsed() >= qint64(warmupMin) * 60000) {
			st->framesAtWarmup = frameHistograms();
			st->warmupMarked = true;
		}
		st->sampledLastTick = (i % 100 == 0);
		if (i % 100 == 0) {
			const QJsonObject s = takeSample();
			if (s.value(QStringLiteral("diskFreeGB")).toDouble(100) >= 0 &&
			    s.value(QStringLiteral("diskFreeGB")).toDouble(100) < 8.0)
				return beginStop(QStringLiteral("recording drive below 8 GB free"));
			if (!stopFile.isEmpty() && QFileInfo::exists(stopFile))
				return beginStop(QStringLiteral("stop file (the QA script ended the run)"));
			if (st->recordingFailed || st->streamFailed)
				return beginStop(QStringLiteral("an output failed"));
		}
		if (st->clock.elapsed() >= qint64(minutes) * 60000)
			beginStop(QStringLiteral("time"));
	});

	*finish = [=]() {
		takeSample();
		const FrameHistograms framesEnd = frameHistograms();
		const double frameUs = 1e6 * double(v.fpsDen) / double(std::max<uint32_t>(1, v.fpsNum));
		const StreamStatus ssEnd = e->streamingStatus();
		const OutputStatus rsEnd = e->recordingStatus();
		(*d)[QStringLiteral("endReason")] = st->endReason;
		(*d)[QStringLiteral("ranMinutes")] = r1(st->clock.elapsed() / 60000.0);
		(*d)[QStringLiteral("streamAtEnd")] = QJsonObject{{QStringLiteral("phase"), int(ssEnd.phase)},
								  {QStringLiteral("dropped"), double(ssEnd.droppedFrames)},
								  {QStringLiteral("total"), double(ssEnd.totalFrames)},
								  {QStringLiteral("bytesSent"), double(ssEnd.bytesSent)},
								  {QStringLiteral("reconnects"), st->maxReconnects},
								  {QStringLiteral("encoder"), ssEnd.encoderName},
								  {QStringLiteral("size"), QStringLiteral("%1x%2").arg(ssEnd.width).arg(ssEnd.height)}};
		(*d)[QStringLiteral("recordingAtEnd")] = QJsonObject{{QStringLiteral("phase"), int(rsEnd.phase)},
								     {QStringLiteral("dropped"), double(rsEnd.droppedFrames)},
								     {QStringLiteral("total"), double(rsEnd.totalFrames)},
								     {QStringLiteral("encoder"), rsEnd.encoderName},
								     {QStringLiteral("file"), QFileInfo(rsEnd.path).fileName()}};
		(*d)[QStringLiteral("recordingPath")] = QDir::toNativeSeparators(rsEnd.path);
		const EngineStats es = e->stats(recDir);
		const double lagged = es.renderLagged - st->statsAtStart.renderLagged;
		const double rendered = es.renderTotal - st->statsAtStart.renderTotal;
		const double skipped = es.encodeSkipped - st->statsAtStart.encodeSkipped;
		const double encoded = es.encodeTotal - st->statsAtStart.encodeTotal;
		(*d)[QStringLiteral("frames")] = QJsonObject{
			{QStringLiteral("rendered"), rendered},
			{QStringLiteral("renderLagged"), lagged},
			{QStringLiteral("renderLagPercent"), rendered > 0 ? std::round(lagged / rendered * 1e5) / 1e3 : -1.0},
			{QStringLiteral("encoded"), encoded},
			{QStringLiteral("encodeSkipped"), skipped},
			{QStringLiteral("encodeSkipPercent"), encoded > 0 ? std::round(skipped / encoded * 1e5) / 1e3 : -1.0}};
		(*d)[QStringLiteral("graphicsThread")] = QJsonObject{
			{QStringLiteral("profilerFound"), framesEnd.found},
			{QStringLiteral("intervalWholeRun"), summary(minus(framesEnd.interval, st->framesAtStart.interval), frameUs)},
			{QStringLiteral("renderWholeRun"), summary(minus(framesEnd.render, st->framesAtStart.render), frameUs)},
			{QStringLiteral("intervalAfterWarmup"),
			 st->warmupMarked ? summary(minus(framesEnd.interval, st->framesAtWarmup.interval), frameUs) : QJsonObject()},
			{QStringLiteral("renderAfterWarmup"),
			 st->warmupMarked ? summary(minus(framesEnd.render, st->framesAtWarmup.render), frameUs) : QJsonObject()}};
		// The UI thread: how late the 100 ms load timer fired (whole ms).
		(*d)[QStringLiteral("uiTimer")] = QJsonObject{{QStringLiteral("ticks"), double(st->late.total)},
							      {QStringLiteral("lateP50Ms"), st->late.quantile(0.5)},
							      {QStringLiteral("lateP99Ms"), st->late.quantile(0.99)},
							      {QStringLiteral("lateP999Ms"), st->late.quantile(0.999)},
							      {QStringLiteral("lateMaxMs"), r1(st->late.worst)},
							      {QStringLiteral("lateOver50Ms"), double(st->late.over(50))}};
		// Bounded models, at their largest.
		const int chatCap = chatSvc->model()->capacity();
		const int chatSlack = std::max(10, chatCap / 20);
		(*d)[QStringLiteral("max")] = QJsonObject{{QStringLiteral("chatRows"), st->maxChat},
							  {QStringLiteral("chatCapacity"), chatCap},
							  {QStringLiteral("chatLayouts"), st->maxLayouts},
							  {QStringLiteral("activityRows"), st->maxActivity},
							  {QStringLiteral("brokerRecent"), st->maxRecent},
							  {QStringLiteral("alertPending"), st->maxPending},
							  {QStringLiteral("alertHistory"), st->maxHistory},
							  {QStringLiteral("audit"), st->maxAudit},
							  {QStringLiteral("automationQueue"), st->maxQueue}};
		expect(st->maxChat <= chatCap + chatSlack, QStringLiteral("chat history above its size (%1)").arg(st->maxChat));
		expect(st->maxLayouts <= chatCap + chatSlack,
		       QStringLiteral("chat layouts kept beyond the history (%1)").arg(st->maxLayouts));
		expect(st->maxActivity <= twitch::TwitchBroker::kRecentCapacity,
		       QStringLiteral("Activity above its size (%1)").arg(st->maxActivity));
		expect(st->maxRecent <= twitch::TwitchBroker::kRecentCapacity,
		       QStringLiteral("recent events above their size (%1)").arg(st->maxRecent));
		expect(st->maxPending <= alerts::AlertEngine::kMaxPending, QStringLiteral("alert queue above its size"));
		expect(st->maxHistory <= alerts::AlertEngine::kMaxHistory, QStringLiteral("alert history above its size"));
		expect(st->maxAudit <= AutomationEngine::kAuditCapacity, QStringLiteral("automation log above its size"));
		expect(st->maxQueue <= AutomationEngine::kMaxQueue, QStringLiteral("automation queue above its size"));
		expect(st->maxChat > 0 && st->maxActivity > 0, QStringLiteral("chat or Activity rows did not arrive"));
		(*d)[QStringLiteral("load")] = QJsonObject{{QStringLiteral("injected"), double(st->injected)},
							   {QStringLiteral("alertsQueued"), st->alertsQueued},
							   {QStringLiteral("deletes"), st->deletes},
							   {QStringLiteral("userClears"), st->userClears},
							   {QStringLiteral("chatClears"), st->chatClears},
							   {QStringLiteral("fixtureFollows"), st->fixtureFollows},
							   {QStringLiteral("sceneSwitches"), st->sceneFlips},
							   {QStringLiteral("overlay"), *overlayOn},
							   {QStringLiteral("overlayReloads"), st->overlayReloads}};
		(*d)[QStringLiteral("externalConnections")] = QJsonArray::fromStringList(st->external);
		(*d)[QStringLiteral("chatImagesFetched")] = double(images->fetchedCount() - fetchedBefore);
		(*d)[QStringLiteral("chatImagesRefused")] = double(images->refusedCount());
		expect(images->fetchedCount() == fetchedBefore,
		       QStringLiteral("%1 chat image(s) fetched from the network").arg(images->fetchedCount() - fetchedBefore));
		(*d)[QStringLiteral("samples")] = st->samplesWritten;
		shot(m_window, QStringLiteral("soak-end"));

		expect(st->endReason == QLatin1String("time"), QStringLiteral("the soak ended early: %1").arg(st->endReason));
		expect(!st->streamFailed && ssEnd.phase == StreamPhase::Live, QStringLiteral("the stream was not live to the end"));
		expect(!st->recordingFailed && rsEnd.phase == OutputPhase::Active,
		       QStringLiteral("the recording was not active to the end"));
		expect(st->maxReconnects == 0, QStringLiteral("the stream reconnected %1 time(s)").arg(st->maxReconnects));
		expect(ssEnd.droppedFrames == 0, QStringLiteral("%1 stream frames dropped").arg(ssEnd.droppedFrames));
		expect(st->external.isEmpty(),
		       QStringLiteral("%1 connection(s) to other computers").arg(st->external.size()));

		// Stop both outputs, the stream first, and wait for the files to close.
		st->outputsStopped = true;
		m_studio->stopStreaming();
		m_studio->stopRecording();
		waitFor([e]() { return !e->outputsActive(); }, 90000, [=](bool stopped) {
			expect(stopped, QStringLiteral("the outputs did not stop within 90 s"));
			(*d)[QStringLiteral("stoppedCleanly")] = stopped;
			const OutputStatus rsDone = e->recordingStatus();
			expect(rsDone.phase != OutputPhase::Failed, QStringLiteral("the recording failed while stopping: %1").arg(rsDone.lastError));
			// The listener ends when the stream closes.
			waitFor([listener]() { return listener->state() == QProcess::NotRunning; }, 30000, [=](bool ended) {
				if (!ended)
					listener->kill();
				QString received;
				{
					QFile lf(listenerLog);
					if (lf.open(QIODevice::ReadOnly)) {
						const QString text = QString::fromUtf8(lf.readAll());
						static const QRegularExpression timeRe(QStringLiteral("time=(\\d+):(\\d+):(\\d+\\.\\d+)"));
						auto it = timeRe.globalMatch(text);
						QRegularExpressionMatch last;
						while (it.hasNext())
							last = it.next();
						if (last.hasMatch()) {
							const double secs = last.captured(1).toDouble() * 3600 + last.captured(2).toDouble() * 60 +
									    last.captured(3).toDouble();
							(*d)[QStringLiteral("listenerReceivedSeconds")] = r1(secs);
							received = QString::number(secs, 'f', 0);
						}
					}
				}
				expect(!received.isEmpty(), QStringLiteral("the listener reported nothing received"));
				// Alerts: each one queued played to the end, none failed.
				waitFor([alertsEng]() { return !alertsEng->hasCurrent() && alertsEng->pending().isEmpty(); }, 30000,
					[=](bool) {
						int played = 0, failed = 0;
						for (const alerts::AlertItem &h : alertsEng->history()) {
							played += h.status == alerts::AlertStatus::Played;
							failed += h.status == alerts::AlertStatus::Failed;
						}
						(*d)[QStringLiteral("alerts")] = QJsonObject{{QStringLiteral("queued"), st->alertsQueued},
											     {QStringLiteral("playedInHistory"), played},
											     {QStringLiteral("failedInHistory"), failed}};
						expect(failed == 0, QStringLiteral("%1 alert(s) failed").arg(failed));
						expect(played >= std::min(st->alertsQueued, alerts::AlertEngine::kMaxHistory) - 1,
						       QStringLiteral("only %1 alerts played").arg(played));
						// Every run of the soak, read from the audit as it went.
						takeSample();
						auto asJson = [](const QMap<QString, int> &m) {
							QJsonObject o;
							for (auto it = m.begin(); it != m.end(); ++it)
								o[it.key()] = it.value();
							return o;
						};
						const int armedDone = st->armedOutcomes.value(QStringLiteral("done"));
						int armedOther = 0;
						for (auto it = st->armedOutcomes.begin(); it != st->armedOutcomes.end(); ++it)
							if (it.key() != QLatin1String("done"))
								armedOther += it.value();
						bool badgeVisible = false;
						for (const SceneItemInfo &it : e->sceneItems(sceneA))
							if (it.id == badge)
								badgeVisible = it.visible;
						(*d)[QStringLiteral("automation")] =
							QJsonObject{{QStringLiteral("armed"), asJson(st->armedOutcomes)},
								    {QStringLiteral("dryRun"), asJson(st->dryOutcomes)},
								    {QStringLiteral("fixtureFollows"), st->fixtureFollows},
								    {QStringLiteral("badgeVisibleAtEnd"), badgeVisible}};
						expect(armedOther == 0,
						       QStringLiteral("%1 armed automation run(s) did not finish").arg(armedOther));
						expect(armedDone >= st->fixtureFollows - 1,
						       QStringLiteral("only %1 of %2 fixture runs done").arg(armedDone).arg(st->fixtureFollows));
						expect(badge <= 0 || badgeVisible, QStringLiteral("the badge was not put back"));

						// Put things back (the QA config is thrown away, but a later step may run).
						QString why;
						alertsEng->setEnabled(false, &why);
						ae->disarm();
						for (const Rule &r : ae->rules())
							ae->removeRule(r.id);
						ae->qaUseOutlet(nullptr);
						if (modeBefore != Mode::Armed)
							ae->setMode(modeBefore);
						if (ov && *overlayOn)
							ov->setTestOnProgram(false);
						for (const QString &u : *muted)
							e->setMuted(u, false);
						m_studio->removeStreamKey(QStringLiteral("custom"), nullptr);
						m_studio->saveCollectionNow();
						if (st->samples.isOpen())
							st->samples.close();
						listener->deleteLater();
						// The timer's slot holds the state: let both go.
						QObject::disconnect(&st->tick, nullptr, nullptr, nullptr);
						(*d)[QStringLiteral("problems")] = QJsonArray::fromStringList(*problems);
						QFile f(QDir(m_out).filePath(QStringLiteral("s4-soak.json")));
						if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
							f.write(QJsonDocument(*d).toJson());
						if (problems->isEmpty())
							pass(QStringLiteral("Active soak %1 min: outputs live to the end, %2 TEST events, %3 alerts, "
									    "no drops, no reconnects, no external connections")
								     .arg((*d)[QStringLiteral("ranMinutes")].toDouble())
								     .arg(st->injected)
								     .arg(st->alertsQueued),
							     *d);
						else
							fail(problems->join(QStringLiteral("; ")), *d);
					});
			});
		});
	};

	// --- start: recording, then the stream; the load once both run ----------------------------
	QTimer::singleShot(1500, this, [=]() {
		QString why;
		if (!m_studio->startRecording(&why)) {
			expect(false, QStringLiteral("recording did not start: %1").arg(why));
			(*d)[QStringLiteral("problems")] = QJsonArray::fromStringList(*problems);
			listener->kill();
			m_studio->removeStreamKey(QStringLiteral("custom"), nullptr);
			return fail(problems->join(QStringLiteral("; ")), *d);
		}
		if (!m_studio->startStreaming(&why)) {
			expect(false, QStringLiteral("stream did not start: %1").arg(why));
			m_studio->stopRecording();
			listener->kill();
			m_studio->removeStreamKey(QStringLiteral("custom"), nullptr);
			return fail(problems->join(QStringLiteral("; ")), *d);
		}
		waitFor(
			[e]() {
				const auto p = e->streamingStatus().phase;
				const auto r = e->recordingStatus().phase;
				return (p == StreamPhase::Live || p == StreamPhase::Failed) &&
				       (r == OutputPhase::Active || r == OutputPhase::Failed);
			},
			30000, [=](bool) {
				if (e->streamingStatus().phase != StreamPhase::Live ||
				    e->recordingStatus().phase != OutputPhase::Active) {
					expect(false, QStringLiteral("outputs not running: %1 %2")
							      .arg(e->streamingStatus().lastError, e->recordingStatus().lastError));
					m_studio->stopStreaming();
					m_studio->stopRecording();
					listener->kill();
					m_studio->removeStreamKey(QStringLiteral("custom"), nullptr);
					return fail(problems->join(QStringLiteral("; ")), *d);
				}
				log::info("[qa] active soak started: %d min, alert every %d s, capture %s, overlay %s", minutes,
					  alertEvery, captureAdded ? "on" : "off", lgm.isEmpty() ? "not given" : "given");
				st->statsAtStart = e->stats(recDir);
				st->framesAtStart = frameHistograms();
				st->clock.start();
				st->tick.setTimerType(Qt::PreciseTimer);
				st->tick.start(100);
			});
	});
}

} // namespace spindle::qa

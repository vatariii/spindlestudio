// SPDX-License-Identifier: GPL-2.0-or-later
#include "qa/QaGraphicsSampler.hpp"

#include <obs.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QStringList>
#include <QTextStream>

#include <algorithm>
#include <iterator>
#include <type_traits>

#include <windows.h>
#include <dbghelp.h>
#include <psapi.h>

namespace spindle::qa {

namespace {

// Walks the stack of a suspended thread from its registers, using the x64
// unwind tables only (no allocation, no dbghelp). Kept free of C++ objects
// so the structured exception guard is allowed.
uint32_t unwind(CONTEXT ctx, uint64_t *pcs, uint32_t max)
{
	uint32_t depth = 0;
	__try {
		while (depth < max && ctx.Rip) {
			pcs[depth++] = ctx.Rip;
			DWORD64 base = 0;
			PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &base, nullptr);
			if (fn) {
				void *handlerData = nullptr;
				DWORD64 establisher = 0;
				RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, ctx.Rip, fn, &ctx, &handlerData, &establisher,
						 nullptr);
			} else {
				// A leaf function: the return address is on top of the stack.
				if (!ctx.Rsp)
					break;
				ctx.Rip = *reinterpret_cast<const DWORD64 *>(ctx.Rsp);
				ctx.Rsp += 8;
			}
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) {
	}
	return depth;
}

void recordThreadId(void *param)
{
	*static_cast<unsigned long *>(param) = GetCurrentThreadId();
}

// dbghelp, loaded from System32 only when a report is written, so the
// application never imports it.
struct DbgHelp {
	HMODULE dll = nullptr;
	decltype(&SymSetOptions) setOptions = nullptr;
	decltype(&SymInitializeW) initialize = nullptr;
	decltype(&SymLoadModuleExW) loadModule = nullptr;
	decltype(&SymGetModuleInfoW64) moduleInfo = nullptr;
	decltype(&SymFromAddrW) fromAddr = nullptr;
	decltype(&SymCleanup) cleanup = nullptr;

	bool load()
	{
		dll = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		if (!dll)
			return false;
		auto get = [this](auto &fn, const char *name) {
			fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(GetProcAddress(dll, name));
			return fn != nullptr;
		};
		return get(setOptions, "SymSetOptions") && get(initialize, "SymInitializeW") &&
		       get(loadModule, "SymLoadModuleExW") && get(moduleInfo, "SymGetModuleInfoW64") &&
		       get(fromAddr, "SymFromAddrW") && get(cleanup, "SymCleanup");
	}
	~DbgHelp()
	{
		if (dll)
			FreeLibrary(dll);
	}
};

} // namespace

GraphicsSampler::~GraphicsSampler()
{
	stop();
	if (m_handle)
		CloseHandle(m_handle);
}

bool GraphicsSampler::start(QString *why)
{
	if (m_thread.joinable())
		return true;
	unsigned long tid = 0;
	obs_queue_task(OBS_TASK_GRAPHICS, &recordThreadId, &tid, true);
	if (!tid) {
		*why = QStringLiteral("the graphics thread did not run the task");
		return false;
	}
	m_tid = tid;
	m_handle = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_LIMITED_INFORMATION, FALSE, tid);
	if (!m_handle) {
		*why = QStringLiteral("OpenThread failed (%1)").arg(GetLastError());
		return false;
	}
	m_samples.resize(kMaxSamples);
	m_count.store(0);
	m_stop.store(false);
	m_thread = std::thread([this]() { run(); });
	return true;
}

void GraphicsSampler::stop()
{
	m_stop.store(true);
	if (m_thread.joinable())
		m_thread.join();
}

void GraphicsSampler::run()
{
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
	HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
	uint32_t seed = 0x9e3779b9u ^ GetCurrentThreadId();
	const HANDLE target = static_cast<HANDLE>(m_handle);
	while (!m_stop.load(std::memory_order_relaxed)) {
		// 4-6 ms apart, jittered so the samples do not lock onto the 60 Hz frame.
		seed = seed * 1664525u + 1013904223u;
		const LONGLONG waitUs = 4000 + LONGLONG(seed >> 16) % 2000;
		if (timer) {
			LARGE_INTEGER due;
			due.QuadPart = -waitUs * 10;
			SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
			WaitForSingleObject(timer, INFINITE);
		} else {
			Sleep(5);
		}
		const size_t i = m_count.load(std::memory_order_relaxed);
		if (i >= m_samples.size())
			break;
		if (SuspendThread(target) == DWORD(-1)) {
			m_failures.fetch_add(1);
			continue;
		}
		CONTEXT ctx;
		ZeroMemory(&ctx, sizeof(ctx));
		ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
		uint32_t depth = 0;
		if (GetThreadContext(target, &ctx))
			depth = unwind(ctx, m_samples[i].pc, kDepth);
		ResumeThread(target);
		if (!depth) {
			m_failures.fetch_add(1);
			continue;
		}
		m_samples[i].depth = depth;
		m_count.store(i + 1, std::memory_order_release);
	}
	if (timer)
		CloseHandle(timer);
}

QJsonObject GraphicsSampler::report(const QString &textPath)
{
	stop();
	const size_t n = m_count.load(std::memory_order_acquire);
	QJsonObject out{{QStringLiteral("samples"), double(n)}, {QStringLiteral("failures"), double(m_failures.load())}};
	if (!n)
		return out;

	// Names, after sampling has stopped. Only the folder of the executable is
	// searched (where the build's .pdb files are), never a symbol server; system
	// DLLs without symbols resolve to their nearest export.
	// A session of its own (a made-up handle value, as dbghelp allows when it is
	// not asked to read the process), so it cannot collide with another
	// SymInitialize in this process; the modules are loaded from their files.
	HANDLE proc = reinterpret_cast<HANDLE>(uintptr_t(0x5a17u));
	DbgHelp dbg;
	const bool loaded = dbg.load();
	if (loaded)
		dbg.setOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS);
	const std::wstring searchPath = QDir::toNativeSeparators(QCoreApplication::applicationDirPath()).toStdWString();
	bool symbols = loaded && dbg.initialize(proc, searchPath.c_str(), FALSE);
	if (symbols) {
		HMODULE mods[1024];
		DWORD needed = 0;
		if (EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &needed)) {
			const DWORD count = std::min<DWORD>(needed / sizeof(HMODULE), DWORD(std::size(mods)));
			for (DWORD m = 0; m < count; ++m) {
				wchar_t path[MAX_PATH];
				MODULEINFO info = {};
				if (!GetModuleFileNameW(mods[m], path, MAX_PATH) ||
				    !GetModuleInformation(GetCurrentProcess(), mods[m], &info, sizeof(info)))
					continue;
				dbg.loadModule(proc, nullptr, path, nullptr, DWORD64(info.lpBaseOfDll), info.SizeOfImage,
					       nullptr, 0);
			}
		}
	} else {
		out[QStringLiteral("symbolError")] = double(GetLastError());
	}
	QHash<uint64_t, QString> names;
	auto nameOf = [&](uint64_t pc) -> QString {
		auto it = names.constFind(pc);
		if (it != names.constEnd())
			return *it;
		QString name = QStringLiteral("0x%1").arg(pc, 0, 16);
		if (symbols) {
			alignas(SYMBOL_INFOW) char buf[sizeof(SYMBOL_INFOW) + 256 * sizeof(wchar_t)] = {};
			auto *sym = reinterpret_cast<SYMBOL_INFOW *>(buf);
			sym->SizeOfStruct = sizeof(SYMBOL_INFOW);
			sym->MaxNameLen = 255;
			IMAGEHLP_MODULEW64 mod = {};
			mod.SizeOfStruct = sizeof(mod);
			const QString module = dbg.moduleInfo(proc, pc, &mod) ? QString::fromWCharArray(mod.ModuleName)
									     : QStringLiteral("?");
			DWORD64 disp = 0;
			if (dbg.fromAddr(proc, pc, &disp, sym))
				name = module + QLatin1Char('!') + QString::fromWCharArray(sym->Name, int(sym->NameLen));
			else
				name = module + QStringLiteral("!?");
		}
		names.insert(pc, name);
		return name;
	};

	QHash<QString, int> phases, rdChild, rdLeaf, rdSig;
	int inRd = 0;
	for (size_t i = 0; i < n; ++i) {
		const Sample &s = m_samples[i];
		QStringList frames;
		frames.reserve(int(s.depth));
		for (uint32_t d = 0; d < s.depth; ++d)
			frames << nameOf(s.pc[d]);
		auto has = [&](QLatin1String fn) {
			for (const QString &f : frames)
				if (f.endsWith(QLatin1Char('!') + fn))
					return true;
			return false;
		};
		int rd = -1;
		for (int k = 0; k < frames.size(); ++k)
			if (frames.at(k).endsWith(QLatin1String("!render_display"))) {
				rd = k;
				break;
			}
		QString phase;
		if (rd >= 0)
			phase = QStringLiteral("render_display");
		else if (has(QLatin1String("output_frame")) || has(QLatin1String("render_video")))
			phase = QStringLiteral("output_frame");
		else if (has(QLatin1String("tick_sources")))
			phase = QStringLiteral("tick_sources");
		else if (has(QLatin1String("os_sleepto_ns")) || has(QLatin1String("os_sleepto_ns_fast")))
			phase = QStringLiteral("sleeping until the next frame");
		else
			phase = QStringLiteral("other: ") + frames.value(std::min<qsizetype>(3, frames.size() - 1));
		++phases[phase];
		if (rd >= 0) {
			++inRd;
			++rdLeaf[frames.first()];
			if (rd > 0)
				++rdChild[frames.at(rd - 1)];
			QStringList sig = frames.mid(0, std::min(rd, 10));
			++rdSig[sig.join(QStringLiteral(" < "))];
		}
	}
	if (symbols)
		dbg.cleanup(proc);

	auto top = [](const QHash<QString, int> &h, int count) {
		QVector<QPair<int, QString>> v;
		for (auto it = h.cbegin(); it != h.cend(); ++it)
			v.append({it.value(), it.key()});
		std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
		QJsonArray a;
		for (qsizetype i = 0; i < v.size() && i < count; ++i)
			a.append(QJsonObject{{QStringLiteral("what"), v.at(i).second}, {QStringLiteral("count"), v.at(i).first}});
		return a;
	};
	out[QStringLiteral("symbols")] = symbols;
	out[QStringLiteral("inRenderDisplay")] = inRd;
	out[QStringLiteral("phases")] = top(phases, 20);
	out[QStringLiteral("renderDisplayCallees")] = top(rdChild, 15);
	out[QStringLiteral("renderDisplayLeaves")] = top(rdLeaf, 15);
	out[QStringLiteral("renderDisplayStacks")] = top(rdSig, 25);

	QFile f(textPath);
	if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
		QTextStream t(&f);
		t << "Graphics thread samples: " << n << " (failures " << m_failures.load() << ")\n";
		t << "Inside render_display: " << inRd << "\n\n";
		auto dump = [&t](const char *title, const QJsonArray &a) {
			t << title << "\n";
			for (const QJsonValue &v : a)
				t << QStringLiteral("%1  ").arg(v[QStringLiteral("count")].toInt(), 7)
				  << v[QStringLiteral("what")].toString() << "\n";
			t << "\n";
		};
		dump("Phases:", out[QStringLiteral("phases")].toArray());
		dump("Called by render_display:", out[QStringLiteral("renderDisplayCallees")].toArray());
		dump("Innermost frame inside render_display:", out[QStringLiteral("renderDisplayLeaves")].toArray());
		dump("Stacks inside render_display (innermost first):", out[QStringLiteral("renderDisplayStacks")].toArray());
	}
	return out;
}

} // namespace spindle::qa

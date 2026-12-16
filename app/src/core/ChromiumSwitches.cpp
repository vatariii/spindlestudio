// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/ChromiumSwitches.hpp"

#include <Windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cwchar>
#include <iterator>

namespace spindle::chromium {

namespace {

// Set by the first process for the copy it starts (its own pid); the copy reads
// and clears it, so nothing it starts later inherits it.
constexpr wchar_t kRelaunchedFrom[] = L"SPINDLE_STUDIO_RELAUNCHED_FROM";
// "1": run without the switches (Chromium's background services stay on).
constexpr wchar_t kOptOut[] = L"SPINDLE_STUDIO_CHROMIUM_BACKGROUND_NETWORKING";
constexpr wchar_t kDisableFeatures[] = L"--disable-features=";

LaunchResult g_result;

bool startsWith(const std::wstring &s, const std::wstring &prefix)
{
	return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

std::vector<std::wstring> splitFeatures(const std::wstring &list)
{
	std::vector<std::wstring> out;
	size_t start = 0;
	while (start <= list.size()) {
		const size_t comma = list.find(L',', start);
		const std::wstring item = list.substr(start, comma == std::wstring::npos ? std::wstring::npos : comma - start);
		if (!item.empty() && std::find(out.begin(), out.end(), item) == out.end())
			out.push_back(item);
		if (comma == std::wstring::npos)
			break;
		start = comma + 1;
	}
	return out;
}

// The value of the last "<name>=" argument (Chromium keeps the last one), and
// whether there was one.
bool lastValue(const std::vector<std::wstring> &argv, const std::wstring &prefix, std::wstring *value)
{
	bool found = false;
	for (size_t i = 1; i < argv.size(); ++i)
		if (startsWith(argv[i], prefix)) {
			*value = argv[i].substr(prefix.size());
			found = true;
		}
	return found;
}

bool hasSwitch(const std::vector<std::wstring> &argv, const std::wstring &sw)
{
	const size_t eq = sw.find(L'=');
	if (eq == std::wstring::npos)
		return std::find(argv.begin() + (argv.empty() ? 0 : 1), argv.end(), sw) != argv.end();
	const std::wstring prefix = sw.substr(0, eq + 1);
	const std::wstring wanted = sw.substr(eq + 1);
	std::wstring have;
	if (!lastValue(argv, prefix, &have))
		return false;
	if (prefix != kDisableFeatures)
		return have == wanted;
	const std::vector<std::wstring> haveList = splitFeatures(have);
	for (const std::wstring &f : splitFeatures(wanted))
		if (std::find(haveList.begin(), haveList.end(), f) == haveList.end())
			return false;
	return true;
}

// Quoted so that CommandLineToArgvW (which Chromium and the C runtime both
// follow) reads the argument back unchanged.
std::wstring quoted(const std::wstring &arg, bool programName)
{
	if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos)
		return arg;
	// argv[0] is read up to the closing quote, without backslash escapes; a
	// Windows path cannot contain a quote.
	if (programName)
		return L"\"" + arg + L"\"";
	std::wstring out = L"\"";
	for (auto it = arg.begin();; ++it) {
		size_t backslashes = 0;
		while (it != arg.end() && *it == L'\\') {
			++it;
			++backslashes;
		}
		if (it == arg.end()) {
			out.append(backslashes * 2, L'\\');
			break;
		}
		if (*it == L'"') {
			out.append(backslashes * 2 + 1, L'\\');
			out.push_back(L'"');
		} else {
			out.append(backslashes, L'\\');
			out.push_back(*it);
		}
	}
	out.push_back(L'"');
	return out;
}

std::vector<std::wstring> argvOf(const wchar_t *commandLine)
{
	std::vector<std::wstring> out;
	int n = 0;
	LPWSTR *argv = CommandLineToArgvW(commandLine, &n);
	if (!argv)
		return out;
	for (int i = 0; i < n; ++i)
		out.emplace_back(argv[i]);
	LocalFree(argv);
	return out;
}

std::wstring modulePath()
{
	std::wstring path(32768, L'\0');
	const DWORD n = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
	if (n == 0 || n >= path.size())
		return {};
	path.resize(n);
	return path;
}

} // namespace

const std::vector<std::wstring> &switches()
{
	static const std::vector<std::wstring> list = {
		// What Chromium itself groups as background networking: the variations
		// seed, Safe Browsing list updates and similar periodic fetches.
		L"--disable-background-networking",
		// The component updater (Widevine, CRLSet, PKI metadata, safety lists,
		// on-device models): about 100 MB on the first launch.
		L"--disable-component-update",
		// Profile services outside both groups in Chromium 150: the network time
		// query, the AI-mode eligibility check and the Optimization Guide's
		// hints and prediction models.
		L"--disable-features=NetworkTimeServiceQuerying,AimServerEligibilityEnabled,"
		L"AimServerRequestOnStartupEnabled,OptimizationHints,OptimizationTargetPrediction",
		// Chrome's own Google-account endpoint (it lists the Google accounts in
		// the cookie jar at startup even with browser sign-in disallowed, which
		// obs-browser does). A .localhost name never reaches DNS, and port 9 is on
		// Chromium's list of blocked ports, so the request fails before a socket
		// opens. Web pages that sign in to Google are not affected: this is only
		// the address of Chrome's account features.
		L"--gaia-url=http://gaia.localhost:9/",
	};
	return list;
}

bool hasSwitches(const std::vector<std::wstring> &argv)
{
	for (const std::wstring &sw : switches())
		if (!hasSwitch(argv, sw))
			return false;
	return true;
}

std::wstring commandLineWithSwitches(const std::vector<std::wstring> &argv)
{
	std::wstring out;
	for (size_t i = 0; i < argv.size(); ++i) {
		if (i)
			out.push_back(L' ');
		out += quoted(argv[i], i == 0);
	}
	for (const std::wstring &sw : switches()) {
		if (hasSwitch(argv, sw))
			continue;
		std::wstring add = sw;
		std::wstring have;
		if (startsWith(sw, kDisableFeatures) && lastValue(argv, kDisableFeatures, &have)) {
			// Keep the features the command line already turns off.
			std::vector<std::wstring> merged = splitFeatures(have);
			for (const std::wstring &f : splitFeatures(sw.substr(std::wcslen(kDisableFeatures))))
				if (std::find(merged.begin(), merged.end(), f) == merged.end())
					merged.push_back(f);
			add = kDisableFeatures;
			for (size_t i = 0; i < merged.size(); ++i)
				add += (i ? L"," : L"") + merged[i];
		}
		out.push_back(L' ');
		out += quoted(add, false);
	}
	return out;
}

LaunchResult relaunchWithSwitchesIfNeeded()
{
	LaunchResult r;
	wchar_t buf[32] = {};
	const DWORD n = GetEnvironmentVariableW(kRelaunchedFrom, buf, DWORD(std::size(buf)));
	if (n > 0 && n < std::size(buf)) {
		r.relaunchedFrom = std::wcstoul(buf, nullptr, 10);
		SetEnvironmentVariableW(kRelaunchedFrom, nullptr);
	}

	const std::vector<std::wstring> argv = argvOf(GetCommandLineW());
	if (hasSwitches(argv)) {
		r.state = State::Present;
		return g_result = r;
	}
	if (r.relaunchedFrom) {
		// Never a second relaunch: something rewrote the command line.
		r.state = State::StillMissing;
		r.note = L"the relaunched copy is still missing them";
		return g_result = r;
	}
	const DWORD o = GetEnvironmentVariableW(kOptOut, buf, DWORD(std::size(buf)));
	if (o == 1 && buf[0] == L'1') {
		r.state = State::OptedOut;
		r.note = std::wstring(kOptOut) + L"=1";
		return g_result = r;
	}
	if (IsDebuggerPresent()) {
		r.state = State::Debugger;
		r.note = L"a debugger is attached; pass the switches in the debug arguments";
		return g_result = r;
	}

	const std::wstring exe = modulePath();
	if (exe.empty() || argv.empty()) {
		r.state = State::RelaunchFailed;
		r.note = L"the executable path or command line could not be read";
		return g_result = r;
	}
	std::wstring commandLine = commandLineWithSwitches(argv);

	// The copy starts the way this process was started: shown, minimized or
	// maximized as the shortcut asked, with the shortcut's identity (taskbar
	// pinning) and, when there are any, the same standard handles.
	STARTUPINFOW si{};
	GetStartupInfoW(&si);
	si.cb = sizeof(si);
	si.lpReserved = nullptr;
	si.cbReserved2 = 0;
	si.lpReserved2 = nullptr;
	const BOOL inheritHandles = (si.dwFlags & STARTF_USESTDHANDLES) ? TRUE : FALSE;

	SetEnvironmentVariableW(kRelaunchedFrom, std::to_wstring(GetCurrentProcessId()).c_str());
	PROCESS_INFORMATION pi{};
	const BOOL ok = CreateProcessW(exe.c_str(), commandLine.data(), nullptr, nullptr, inheritHandles, 0, nullptr,
				       nullptr, &si, &pi);
	const DWORD error = ok ? 0 : GetLastError();
	SetEnvironmentVariableW(kRelaunchedFrom, nullptr);
	if (!ok) {
		r.state = State::RelaunchFailed;
		r.note = L"CreateProcess failed with error " + std::to_wstring(error);
		return g_result = r;
	}
	// This process was started by the user, so it may bring a window to the
	// front; the copy may only if it is allowed to.
	AllowSetForegroundWindow(pi.dwProcessId);
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	r.state = State::Relaunched;
	r.childPid = pi.dwProcessId;
	return g_result = r;
}

const LaunchResult &launchResult()
{
	return g_result;
}

const char *stateName(State s)
{
	switch (s) {
	case State::Present:
		return "present";
	case State::Relaunched:
		return "relaunched";
	case State::OptedOut:
		return "opted out";
	case State::Debugger:
		return "debugger attached";
	case State::StillMissing:
		return "still missing";
	case State::RelaunchFailed:
		return "relaunch failed";
	}
	return "unknown";
}

} // namespace spindle::chromium

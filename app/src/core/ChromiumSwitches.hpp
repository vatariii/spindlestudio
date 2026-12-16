// SPDX-License-Identifier: GPL-2.0-or-later
//
// The Chromium switches Spindle Studio runs with.
//
// The browser source (obs-browser) runs Chromium (CEF, Chrome runtime) inside
// this process, and CEF on Windows takes Chromium's switches from this
// process's own command line only (GetCommandLineW): obs-browser has no setting
// for them, and CEF reads no environment variable or policy that could carry
// them. Left alone, Chromium's profile services contact Google from the first
// launch on: the component updater downloads about 100 MB (Widevine, revocation
// and certificate lists, safety lists, on-device models), and the network time,
// Optimization Guide, AI-mode eligibility and Google account services call home
// every session. Spindle Studio uses none of them.
//
// So the very first thing main() does is check its own command line. When the
// switches are missing, it starts the same executable again with every original
// argument plus the switches, and the first process exits. QA launchers pass the
// switches themselves (scripts/qa-chromium-switches.ps1), so they keep one
// process and its pid.
//
// What the switches cost: no Widevine, so DRM-protected video does not play in
// a browser source; Chromium keeps the certificate and safety lists it was built
// with instead of updating them; no Chrome account features (none are used).
#pragma once

#include <string>
#include <vector>

namespace spindle::chromium {

// The switches, as they appear on the command line.
const std::vector<std::wstring> &switches();

// Whether these arguments (argv[0] first, as CommandLineToArgvW returns them)
// carry every switch. A --disable-features that also lists other features
// counts, as does the same switch given more than once (Chromium keeps the last).
bool hasSwitches(const std::vector<std::wstring> &argv);

// The command line for a copy of this process: the original arguments, quoted
// the way CommandLineToArgvW reads them back, followed by the missing switches.
// A --disable-features already there is merged into the one added (Chromium
// keeps the last).
std::wstring commandLineWithSwitches(const std::vector<std::wstring> &argv);

enum class State {
	Present,        // the command line carries the switches
	Relaunched,     // a copy with the switches was started: exit now
	OptedOut,       // SPINDLE_STUDIO_CHROMIUM_BACKGROUND_NETWORKING=1
	Debugger,       // a debugger is attached; relaunching would leave it behind
	StillMissing,   // this is the relaunched copy and the switches are missing
	RelaunchFailed, // CreateProcess failed: carry on without the switches
};

struct LaunchResult {
	State state = State::Present;
	unsigned long childPid = 0;      // Relaunched: the copy's pid
	unsigned long relaunchedFrom = 0; // in the copy: the pid that started it
	std::wstring note;               // why, for the log
};

// Call first thing in main(), before any window, thread or library starts.
LaunchResult relaunchWithSwitchesIfNeeded();

// The result of that call, for the log and QA.
const LaunchResult &launchResult();
const char *stateName(State s);

} // namespace spindle::chromium

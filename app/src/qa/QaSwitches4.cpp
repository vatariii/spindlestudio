// SPDX-License-Identifier: GPL-2.0-or-later
//
// S4-23: the browser source's Chromium must not contact Google on its own.
//
// obs-browser runs Chromium (CEF, Chrome runtime) inside Spindle Studio. Out of
// the box its profile services download about 100 MB of components on the
// first launch and call Google every session (network time, Optimization
// Guide, AI-mode eligibility, the Google account list). Spindle Studio starts
// itself with the Chromium switches that turn them off (core/ChromiumSwitches).
//
// s4switches  reports how this process got its switches: present on the
//             command line, or added by a relaunch (relaunchedFrom is then the
//             first process's pid), with the app's own list so the QA scripts
//             can compare it with theirs. It also builds relaunch command lines
//             from awkward arguments and checks that they parse back unchanged.
// s4quiet     shows a local page in a browser source for quietSeconds (60)
//             while it lists, twice a second, every TCP connection the app's
//             process tree holds to another computer, then checks the browser
//             profile for downloaded components. Passes with no connection and
//             no component. It also writes s4-modules.json: every module the
//             process tree has loaded meanwhile, for the licence inventory.
#include "qa/QaRunner.hpp"

#include "qa/QaChain.hpp"
#include "qa/QaNetwork.hpp"

#include "app/Studio.hpp"
#include "core/ChromiumSwitches.hpp"
#include "core/Paths.hpp"
#include "core/ProcessStats.hpp"
#include "engine/BroadcastEngine.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVector>

#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <memory>

namespace spindle::qa {

using namespace engine;

namespace {

// Folders the component updater and the profile services create in the
// browser profile (plugin_config/obs-browser) when they download.
const char *const kComponentFolders[] = {
	"WidevineCdm",       "CertificateRevocation", "PKIMetadata",          "OptimizationHints",
	"OnDeviceHeadSuggestModel", "Subresource Filter", "SafetyTips",       "Crowd Deny",
	"ZxcvbnData",        "hyphen-data",           "MEIPreload",           "FileTypePolicies",
	"OriginTrials",      "TrustTokenKeyCommitments", "FirstPartySetsPreloaded", "SSLErrorAssistant",
	"AmountExtractionHeuristicRegexes", "CaptchaProviders", "ActorSafetyLists",
	"PrivacySandboxAttestationsPreloaded", "WasmTtsEngine", "optimization_guide_model_store",
};

std::vector<std::wstring> argvOf(const std::wstring &commandLine)
{
	std::vector<std::wstring> out;
	int n = 0;
	LPWSTR *argv = CommandLineToArgvW(commandLine.c_str(), &n);
	if (!argv)
		return out;
	for (int i = 0; i < n; ++i)
		out.emplace_back(argv[i]);
	LocalFree(argv);
	return out;
}

// Every module (DLL or EXE) loaded in the app's process tree, by process name,
// for the licence inventory (tests/tools/inventory/license_inventory.py). Paths
// under the app's own folder are given relative to it; Windows' own files as
// <windows>/...; anything else as <other>/<file name>, so no user path is kept.
QJsonObject moduleInventory(const QVector<procstats::ProcessInfo> &processes)
{
	const QString appRoot = QDir::cleanPath(QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(QStringLiteral("../..")));
	wchar_t winDir[MAX_PATH] = {};
	GetWindowsDirectoryW(winDir, MAX_PATH);
	const QString windows = QDir::cleanPath(QDir::fromNativeSeparators(QString::fromWCharArray(winDir)));
	auto under = [](const QString &path, const QString &dir) {
		return path.startsWith(dir + QLatin1Char('/'), Qt::CaseInsensitive);
	};
	QMap<QString, QSet<QString>> byProcess;
	for (const procstats::ProcessInfo &p : processes) {
		const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, p.pid);
		if (snap == INVALID_HANDLE_VALUE)
			continue;
		MODULEENTRY32W me{};
		me.dwSize = sizeof(me);
		for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me)) {
			const QString path = QDir::cleanPath(QDir::fromNativeSeparators(QString::fromWCharArray(me.szExePath)));
			QString shown;
			if (under(path, appRoot))
				shown = path.mid(appRoot.size() + 1);
			else if (under(path, windows))
				shown = QStringLiteral("<windows>/") + path.mid(windows.size() + 1);
			else
				shown = QStringLiteral("<other>/") + QFileInfo(path).fileName();
			byProcess[p.name.toLower()].insert(shown);
		}
		CloseHandle(snap);
	}
	QJsonObject out;
	for (auto it = byProcess.cbegin(); it != byProcess.cend(); ++it) {
		QStringList list(it.value().cbegin(), it.value().cend());
		list.sort(Qt::CaseInsensitive);
		out.insert(it.key(), QJsonArray::fromStringList(list));
	}
	return out;
}

// The relaunch command line must give every original argument back unchanged,
// whatever it holds, followed by the switches; an existing --disable-features
// keeps its features. Returns the cases that did not come back as expected.
QStringList commandLineRoundTrip()
{
	const std::vector<std::vector<std::wstring>> cases = {
		{LR"(C:\Program Files\Spindle Studio\bin\64bit\spindle-studio.exe)"},
		{LR"(C:\Spindle\spindle-studio.exe)", L"--config-dir", LR"(D:\My Folder\cfg\)", L"plain"},
		{LR"(C:\Spindle\spindle-studio.exe)", LR"(say "hi")", LR"(back\\slash\")", L"", L"tab\there"},
		{LR"(C:\Spindle\spindle-studio.exe)", L"--disable-features=Foo,Bar", L"--scale", L"1.25"},
		{LR"(C:\Spindle\spindle-studio.exe)", L"--disable-background-networking", L"--disable-features=Foo,NetworkTimeServiceQuerying"},
	};
	QStringList bad;
	for (size_t c = 0; c < cases.size(); ++c) {
		const std::vector<std::wstring> &in = cases[c];
		const std::vector<std::wstring> out = argvOf(chromium::commandLineWithSwitches(in));
		bool ok = out.size() >= in.size() && std::equal(in.begin(), in.end(), out.begin()) &&
			  chromium::hasSwitches(out);
		// The features the original command line turned off stay off.
		for (const std::wstring &a : in)
			if (a.rfind(L"--disable-features=", 0) == 0) {
				std::wstring last;
				for (const std::wstring &o : out)
					if (o.rfind(L"--disable-features=", 0) == 0)
						last = o;
				ok = ok && last.find(L"Foo") != std::wstring::npos;
			}
		// A command line that already has every switch gains nothing.
		if (ok) {
			const std::vector<std::wstring> again = argvOf(chromium::commandLineWithSwitches(out));
			ok = again == out;
		}
		if (!ok)
			bad << QStringLiteral("case %1").arg(c + 1);
	}
	return bad;
}

const char kQuietPage[] = R"(<!DOCTYPE html>
<html><head><meta charset="utf-8">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'unsafe-inline'">
<title>QA quiet page</title>
<style>
html, body { margin: 0; height: 100%; background: transparent; font: 600 48px system-ui, sans-serif; }
.bar { position: absolute; left: 0; top: 40%; width: 30%; height: 80px; border-radius: 40px;
       background: linear-gradient(90deg, #6d5dfc, #36c2b4); animation: slide 3s ease-in-out infinite alternate; }
p { position: absolute; left: 60px; bottom: 60px; color: #f4f2ff; margin: 0; }
@keyframes slide { to { transform: translateX(230%); } }
</style></head>
<body><div class="bar"></div><p>QA: a local page, nothing to fetch</p></body></html>
)";

} // namespace

void QaRunner::stepStage4Switches()
{
	const chromium::LaunchResult &r = chromium::launchResult();
	QJsonObject d;
	d[QStringLiteral("state")] = QString::fromLatin1(chromium::stateName(r.state));
	d[QStringLiteral("relaunchedFrom")] = double(r.relaunchedFrom);
	d[QStringLiteral("pid")] = double(QCoreApplication::applicationPid());
	d[QStringLiteral("note")] = QString::fromStdWString(r.note);
	QJsonArray list;
	for (const std::wstring &sw : chromium::switches())
		list.append(QString::fromStdWString(sw));
	d[QStringLiteral("switches")] = list;
	// The command line as CEF reads it, checked again here.
	const bool onCommandLine = chromium::hasSwitches(argvOf(GetCommandLineW()));
	d[QStringLiteral("onCommandLine")] = onCommandLine;
	const QStringList roundTrip = commandLineRoundTrip();
	d[QStringLiteral("roundTripFailures")] = QJsonArray::fromStringList(roundTrip);
	if (!roundTrip.isEmpty())
		return fail(QStringLiteral("relaunch command line wrong for %1").arg(roundTrip.join(QStringLiteral(", "))), d);
	if (r.state != chromium::State::Present || !onCommandLine)
		return fail(QStringLiteral("Chromium switches %1 (%2)")
				    .arg(QString::fromLatin1(chromium::stateName(r.state)), QString::fromStdWString(r.note)),
			    d);
	pass(r.relaunchedFrom ? QStringLiteral("Chromium switches present; added by a relaunch from process %1")
					.arg(r.relaunchedFrom)
			      : QStringLiteral("Chromium switches present on the command line"),
	     d);
}

void QaRunner::stepStage4Quiet()
{
	BroadcastEngine *e = m_studio->engine();
	const int seconds = std::clamp(m_script.value(QStringLiteral("quietSeconds")).toInt(60), 10, 900);
	m_watchdog.start((seconds + 90) * 1000);

	const QString page = QDir(m_out).filePath(QStringLiteral("qa-quiet-page.html"));
	{
		QFile f(page);
		if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
			return fail(QStringLiteral("the local page could not be written"));
		f.write(kQuietPage);
	}
	const QString scene = e->currentSceneUuid();
	if (scene.isEmpty())
		return fail(QStringLiteral("no current scene"));
	QString err;
	const qint64 item = e->addSource(scene, QStringLiteral("browser_source"), QStringLiteral("QA quiet page"),
					 compactJson({{QStringLiteral("is_local_file"), true},
						      {QStringLiteral("local_file"), QDir::toNativeSeparators(page)},
						      {QStringLiteral("width"), 1280},
						      {QStringLiteral("height"), 720},
						      {QStringLiteral("reroute_audio"), false},
						      {QStringLiteral("shutdown"), false}}),
					 &err);
	if (item <= 0)
		return fail(QStringLiteral("browser source not added: %1").arg(err));

	struct State {
		QTimer tick;
		QElapsedTimer clock;
		procstats::Sampler family{1000};
		QStringList external;
		int samples = 0;
		int browserProcessesMax = 0;
		QVector<procstats::ProcessInfo> lastProcesses;
	};
	auto st = std::make_shared<State>();
	st->clock.start();
	st->tick.setInterval(500);
	connect(&st->tick, &QTimer::timeout, this, [=]() {
		const procstats::Totals tot = st->family.sample();
		QHash<quint32, QString> names;
		int browser = 0;
		for (const procstats::ProcessInfo &p : tot.processes) {
			names.insert(p.pid, p.name);
			if (p.name.compare(QStringLiteral("obs-browser-page.exe"), Qt::CaseInsensitive) == 0)
				++browser;
		}
		st->browserProcessesMax = std::max(st->browserProcessesMax, browser);
		for (const QString &x : externalConnections(names))
			if (!st->external.contains(x))
				st->external << x;
		++st->samples;
		st->lastProcesses = tot.processes;
		if (st->clock.elapsed() < qint64(seconds) * 1000)
			return;

		st->tick.stop();
		QObject::disconnect(&st->tick, nullptr, nullptr, nullptr);
		// What the whole tree has loaded while the page shows, for the licence inventory.
		const QJsonObject modules = moduleInventory(st->lastProcesses);
		{
			QFile mf(QDir(m_out).filePath(QStringLiteral("s4-modules.json")));
			if (mf.open(QIODevice::WriteOnly | QIODevice::Truncate))
				mf.write(QJsonDocument(modules).toJson(QJsonDocument::Indented));
		}
		e->removeItem(scene, item);

		QJsonObject d;
		d[QStringLiteral("seconds")] = seconds;
		d[QStringLiteral("samples")] = st->samples;
		d[QStringLiteral("browserProcessesMax")] = st->browserProcessesMax;
		d[QStringLiteral("externalConnections")] = QJsonArray::fromStringList(st->external);
		d[QStringLiteral("chromiumSwitches")] = QString::fromLatin1(chromium::stateName(chromium::launchResult().state));
		QJsonObject moduleCounts;
		for (auto it = modules.constBegin(); it != modules.constEnd(); ++it)
			moduleCounts.insert(it.key(), it.value().toArray().size());
		d[QStringLiteral("modulesByProcess")] = moduleCounts;
		d[QStringLiteral("modulesFile")] = QStringLiteral("s4-modules.json");

		const QDir profile(QDir(paths::pluginConfigDir()).filePath(QStringLiteral("obs-browser")));
		QStringList components;
		for (const char *name : kComponentFolders)
			if (profile.exists(QString::fromLatin1(name)))
				components << QString::fromLatin1(name);
		// The cache writes its own metadata.json when the profile starts; anything
		// else in it is a downloaded package.
		int cachedCrx = 0;
		for (QDirIterator it(profile.filePath(QStringLiteral("component_crx_cache")), QDir::Files,
				     QDirIterator::Subdirectories);
		     it.hasNext();) {
			it.next();
			if (it.fileName() != QLatin1String("metadata.json"))
				++cachedCrx;
		}
		d[QStringLiteral("componentFolders")] = QJsonArray::fromStringList(components);
		d[QStringLiteral("componentCrxFiles")] = cachedCrx;

		QStringList problems;
		if (st->browserProcessesMax == 0)
			problems << QStringLiteral("no browser helper process ran");
		if (!st->external.isEmpty())
			problems << QStringLiteral("%1 connection(s) to other computers: %2")
					    .arg(st->external.size())
					    .arg(st->external.join(QStringLiteral(", ")));
		if (!components.isEmpty() || cachedCrx)
			problems << QStringLiteral("Chromium components downloaded: %1 (%2 cached package file(s))")
					    .arg(components.join(QStringLiteral(", ")))
					    .arg(cachedCrx);
		problems.isEmpty()
			? pass(QStringLiteral("A browser source ran %1 s with no connection to another computer and no "
					      "Chromium component downloaded")
				       .arg(seconds),
			       d)
			: fail(problems.join(QStringLiteral("; ")), d);
	});
	st->tick.start();
}

} // namespace spindle::qa

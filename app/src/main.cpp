// SPDX-License-Identifier: GPL-2.0-or-later
//
// Spindle Studio entry point.
//
//   spindle-studio.exe [--config-dir <dir>] [--qa <script.json>] [--qa-out <dir>]
//                      [--scale <factor>]
//
// --config-dir  isolates all Spindle Studio state (settings, collections,
//               logs) in <dir>; used by QA and for side-by-side test setups.
// --qa          runs a scripted QA session (see src/qa/QaRunner.hpp), writes
//               results and screenshots to --qa-out and exits. It needs a
//               --config-dir other than the owner's own folder.
// --scale       forces a UI scale factor (1.0 / 1.25 / 1.5) for DPI checks.
//
// Chromium switches for the browser source are added to the command line by
// starting the executable again when they are missing (core/ChromiumSwitches.hpp).
#include "BuildInfo.hpp"
#include "alerts/AlertEngine.hpp"
#include "automation/AutomationEngine.hpp"
#include "automation/Rewards.hpp"
#include "app/Onboarding.hpp"
#include "app/Studio.hpp"
#include "core/AppSettings.hpp"
#include "core/ChromiumSwitches.hpp"
#include "core/Log.hpp"
#include "core/Paths.hpp"
#include "core/SecretStore.hpp"
#include "engine/ObsEngine.hpp"
#include "engine/ObsTranslator.hpp"
#include "events/EngineEvents.hpp"
#include "events/EventBus.hpp"
#include "chat/ChatService.hpp"
#include "overlay/LiquidGlassOverlay.hpp"
#include "qa/QaRunner.hpp"
#include "twitch/TwitchBroker.hpp"
#include "ui/MainWindow.hpp"
#include "ui/OnboardingDialog.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QIcon>
#include <QTimer>

#include <Windows.h>

#include <cstdio>
#include <filesystem>
#include <memory>

using namespace spindle;

namespace {

struct Args {
	QString configDir;
	QString qaScript;
	QString qaOut;
	double scale = 0.0;
};

Args parseArgs(int argc, char *argv[])
{
	Args a;
	for (int i = 1; i < argc; ++i) {
		const QString arg = QString::fromLocal8Bit(argv[i]);
		const bool hasValue = i + 1 < argc;
		if (arg == QLatin1String("--config-dir") && hasValue)
			a.configDir = QString::fromLocal8Bit(argv[++i]);
		else if (arg == QLatin1String("--qa") && hasValue)
			a.qaScript = QString::fromLocal8Bit(argv[++i]);
		else if (arg == QLatin1String("--qa-out") && hasValue)
			a.qaOut = QString::fromLocal8Bit(argv[++i]);
		else if (arg == QLatin1String("--scale") && hasValue)
			a.scale = QString::fromLocal8Bit(argv[++i]).toDouble();
	}
	return a;
}

// libobs resolves ../../data and ../../core relative to the working
// directory, exactly like obs64.exe, so run from the executable's folder.
void enterExecutableDirectory()
{
	wchar_t path[MAX_PATH * 2] = {};
	const DWORD n = GetModuleFileNameW(nullptr, path, DWORD(std::size(path)));
	if (n == 0 || n >= std::size(path))
		return;
	const std::filesystem::path dir = std::filesystem::path(path).parent_path();
	SetCurrentDirectoryW(dir.c_str());
}

class InstanceLock {
public:
	explicit InstanceLock(const QString &configDir)
	{
		const QByteArray hash =
			QCryptographicHash::hash(QDir::cleanPath(configDir).toLower().toUtf8(), QCryptographicHash::Sha1)
				.toHex()
				.left(16);
		const std::wstring name = L"Local\\SpindleStudio-" + QString::fromLatin1(hash).toStdWString();
		m_handle = CreateMutexW(nullptr, TRUE, name.c_str());
		m_owned = m_handle && GetLastError() != ERROR_ALREADY_EXISTS;
	}
	~InstanceLock()
	{
		if (m_handle) {
			if (m_owned)
				ReleaseMutex(m_handle);
			CloseHandle(m_handle);
		}
	}
	bool owned() const { return m_owned; }

private:
	HANDLE m_handle = nullptr;
	bool m_owned = false;
};

} // namespace

int main(int argc, char *argv[])
{
	// Before anything else: the browser source's Chromium reads its switches
	// from this command line, so a launch without them becomes a launch of a
	// copy with them (core/ChromiumSwitches.hpp).
	if (chromium::relaunchWithSwitchesIfNeeded().state == chromium::State::Relaunched)
		return 0;

	const Args args = parseArgs(argc, argv);
	if (args.scale >= 0.5 && args.scale <= 3.0)
		qputenv("QT_SCALE_FACTOR", QByteArray::number(args.scale, 'f', 2));
	QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
	// Only the libobs displays are native windows. Without this, Qt makes every
	// sibling of a display native, and each of those makes its ancestors native
	// in turn: a scroll area's whole content becomes a system window that draws
	// past the scroll area's edge. The displays clip themselves (NativeClip).
	QCoreApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings);
	enterExecutableDirectory();

	QApplication app(argc, argv);
	QApplication::setApplicationName(QString::fromLatin1(build::kAppName));
	QApplication::setOrganizationName(QStringLiteral("Vatari"));
	QApplication::setApplicationVersion(QString::fromLatin1(build::kVersion));
	QApplication::setWindowIcon(QIcon(QStringLiteral(":/res/images/spindle-mark.png")));
	ui::theme::apply(app);
	ui::installPlainTextGuard(&app);

	QString error;
	// A QA script saves settings, renames scenes and switches collections: it
	// only ever runs against a separate configuration folder, never the
	// owner's own (QAL-1).
	if (!args.qaScript.isEmpty()) {
		const QString own = paths::defaultConfigDir();
		const QString chosen = args.configDir.isEmpty() ? QString()
							       : QDir::cleanPath(QDir(args.configDir).absolutePath());
		if (chosen.isEmpty() || chosen.compare(own, Qt::CaseInsensitive) == 0 ||
		    chosen.startsWith(own + QLatin1Char('/'), Qt::CaseInsensitive)) {
			std::fprintf(stderr, "--qa needs --config-dir <a separate folder>; it never runs against "
					     "the owner's own configuration folder.\n");
			return 2;
		}
	}
	if (!paths::initialize(args.configDir, &error)) {
		ui::showError(nullptr, QStringLiteral("Spindle Studio cannot start"), error);
		return 1;
	}

	// A separate configuration folder (QA runs, tests) gets its own
	// credential namespace, so it never reads or replaces the real stream
	// key or Twitch sign-in.
	if (!args.configDir.isEmpty() || !args.qaScript.isEmpty()) {
		const QByteArray tag = QCryptographicHash::hash(QDir::cleanPath(paths::configDir()).toLower().toUtf8(),
								QCryptographicHash::Sha1)
					       .toHex()
					       .left(12);
		secrets::setNamespace(QStringLiteral("Vatari/Spindle Studio Isolated/") + QString::fromLatin1(tag));
	}

	InstanceLock lock(paths::configDir());
	if (!lock.owned()) {
		ui::showError(nullptr, QStringLiteral("Spindle Studio is already running"),
			      QStringLiteral("Another Spindle Studio window is using this configuration folder:\n%1")
				      .arg(QDir::toNativeSeparators(paths::configDir())));
		return 1;
	}

	log::install(paths::logsDir());
	log::info("[app] %s %s (%s, git %s) on upstream libobs %s (%s)", build::kAppName, build::kVersion,
		  build::kStage, build::kGitHash, build::kUpstreamVersion, build::kUpstreamCommit);
	log::info("[app] config dir: %s", QDir::toNativeSeparators(paths::configDir()).toUtf8().constData());
	{
		const chromium::LaunchResult &cr = chromium::launchResult();
		const QByteArray note = QString::fromStdWString(cr.note).toUtf8();
		if (cr.state == chromium::State::Present && cr.relaunchedFrom)
			log::info("[app] Chromium switches present (started again by process %lu to add them)",
				  cr.relaunchedFrom);
		else if (cr.state == chromium::State::Present)
			log::info("[app] Chromium switches present");
		else
			log::warn("[app] Chromium switches %s (%s): the browser source's Chromium may contact Google "
				  "for its background services",
				  chromium::stateName(cr.state), note.constData());
	}

	AppSettings settings;
	if (!settings.load(paths::settingsFile(), &error))
		log::warn("[app] settings could not be read (%s); defaults are used and the file is left untouched "
			  "until the next save",
			  error.toUtf8().constData());

	engine::ObsTranslator translator(QStringLiteral("../../data/obs-studio/locale/en-US.ini"));
	if (!translator.isEmpty())
		app.installTranslator(&translator);

	int rc = 0;
	const bool qa = !args.qaScript.isEmpty();
	{
		auto engine = std::make_unique<engine::ObsEngine>(paths::pluginConfigDir());
		engine->setBrowserHardwareAcceleration(settings.browserHwAccel);
		if (!engine->start(settings.profile(), &error)) {
			log::error("[app] engine failed to start: %s", error.toUtf8().constData());
			// A QA run is unattended: report through the log and the exit
			// code instead of a dialog that nobody will close.
			if (!qa)
				ui::showError(nullptr, QStringLiteral("The broadcast engine could not start"),
					      error + QStringLiteral("\n\nLog: ") +
						      QDir::toNativeSeparators(log::currentLogFile()));
			engine->shutdown();
			log::uninstall();
			return 2;
		}

		Studio studio(engine.get(), &settings);

		// One path for channel and Studio events to chat, alerts, the
		// overlay and automation (see events/EventBus.hpp).
		events::EventBus eventBus;
		events::connectEngineEvents(engine.get(), &eventBus);

		// Twitch broker: public Client ID only (no secret); tokens live in
		// the Windows Credential Manager. start() only re-validates a saved
		// sign-in; it never begins a new one.
		twitch::TwitchBroker twitchBroker;
		twitchBroker.setClientId(settings.twitchClientId);
		QObject::connect(&twitchBroker, &twitch::TwitchBroker::clientIdChanged, &studio,
				 [&studio](const QString &id) {
					 if (studio.settings().twitchClientId == id)
						 return;
					 studio.settings().twitchClientId = id;
					 studio.saveSettings();
				 });
		QObject::connect(&twitchBroker, &twitch::TwitchBroker::activity, &eventBus,
				 [&eventBus](const twitch::ActivityEvent &e) { eventBus.publishTwitch(e); });

		// Creator features, fed by the bus (Stage 3).
		chat::ChatService chatService(&twitchBroker, &eventBus);
		overlay::LiquidGlassOverlay chatOverlay(&studio, &eventBus, &chatService);
		alerts::AlertEngine alertEngine(&studio, &eventBus);
		// Channel points and automation: read-only and dry run until the owner
		// grants permissions and arms rules (never armed at start).
		automation::RewardsService rewardsService(&twitchBroker, &eventBus);
		automation::AutomationEngine automationEngine(&studio, &eventBus, &alertEngine, &twitchBroker,
							      &rewardsService);

		// A QA run never reads the owner's Spindle database (its request
		// history would end up in screenshots and evidence): the read-only
		// queue view reads a QA-owned path that exists only if a step makes it.
		if (qa && settings.spindleDbPath.isEmpty()) {
			const QString qaDir = args.qaOut.isEmpty() ? QDir(paths::configDir()).filePath(QStringLiteral("qa"))
								   : args.qaOut;
			settings.spindleDbPath = QDir(qaDir).filePath(QStringLiteral("spindle-qa/requests.db"));
		}

		auto window = std::make_unique<ui::MainWindow>(&studio);

		if (!settings.onboardingComplete) {
			if (qa) {
				// Scripted runs take the dialog's defaults, but record inside the
				// QA output folder rather than the user's Videos folder.
				OnboardingChoices choices;
				if (!args.qaOut.isEmpty())
					choices.recordingDir = QDir(args.qaOut).filePath(QStringLiteral("recordings"));
				if (!completeOnboarding(studio, choices, &error))
					log::error("[qa] onboarding failed: %s", error.toUtf8().constData());
			} else {
				ui::OnboardingDialog dlg(&studio, nullptr);
				if (dlg.exec() != QDialog::Accepted)
					log::info("[app] onboarding skipped; a blank collection is used");
				if (!settings.onboardingComplete) {
					OnboardingChoices choices;
					choices.buildTestScenes = false;
					completeOnboarding(studio, choices, &error);
				}
			}
		} else if (!studio.activeCollection().isEmpty()) {
			if (!studio.openCollection(studio.activeCollection(), &error)) {
				log::error("[app] could not open collection: %s", error.toUtf8().constData());
				ui::showError(nullptr, QStringLiteral("Scene collection not opened"),
					      error + QStringLiteral("\n\nThe file was left unchanged. Choose another "
								     "collection on the Scenes page."));
			}
		}

		window->restoreWorkspace();
		window->show();
		twitchBroker.start();

		std::unique_ptr<qa::QaRunner> runner;
		if (qa) {
			runner = std::make_unique<qa::QaRunner>(&studio, window.get(), args.qaScript, args.qaOut);
			QTimer::singleShot(0, runner.get(), &qa::QaRunner::start);
		}

		rc = app.exec();
		if (runner)
			rc = runner->exitCode();

		window->saveWorkspace();
		studio.finalSave();
		runner.reset();
		twitchBroker.shutdown();
		window.reset();
		engine->shutdown();
	}
	log::info("[app] exit code %d", rc);
	log::uninstall();
	return rc;
}

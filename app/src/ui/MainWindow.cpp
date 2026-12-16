// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/MainWindow.hpp"

#include "BuildInfo.hpp"
#include "app/HealthMonitor.hpp"
#include "app/Studio.hpp"
#include "assets/AssetLibrary.hpp"
#include "core/GlobalHotkeys.hpp"
#include "core/Log.hpp"
#include "music/NowPlayingService.hpp"
#include "music/SpindleControl.hpp"
#include "music/SpindleQueue.hpp"
#include "twitch/TwitchBroker.hpp"
#include "ui/AudioPage.hpp"
#include "ui/BroadcastPage.hpp"
#include "ui/Icons.hpp"
#include "ui/OutputBar.hpp"
#include "ui/PerformanceStrip.hpp"
#include "alerts/AlertEngine.hpp"
#include "ui/chat/ChatPage.hpp"
#include "ui/alerts/AlertsPage.hpp"
#include "automation/AutomationEngine.hpp"
#include "automation/Rewards.hpp"
#include "ui/automation/AutomationPage.hpp"
#include "ui/automation/RuleFlow.hpp"
#include "ui/insights/InsightsPage.hpp"
#include "chat/ChatService.hpp"
#include "ui/ScenesPage.hpp"
#include "ui/SettingsPage.hpp"
#include "ui/Sidebar.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"
#include "ui/assets/AssetsPage.hpp"
#include "ui/broadcast/ActivityDock.hpp"
#include "ui/broadcast/NowPlayingDock.hpp"
#include "ui/music/MusicPage.hpp"
#include "ui/twitch/ActivityPage.hpp"
#include "ui/twitch/TwitchAccountPanel.hpp"

#include <QCloseEvent>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QShortcut>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>

namespace spindle::ui {

using namespace engine;

MainWindow::MainWindow(Studio *studio, QWidget *parent) : QMainWindow(parent), m_studio(studio)
{
	setWindowTitle(QStringLiteral("Spindle Studio"));
	setMinimumSize(1100, 680);

	auto *central = new QWidget(this);
	auto *root = new QHBoxLayout(central);
	root->setContentsMargins(0, 0, 0, 0);
	root->setSpacing(0);

	m_sidebar = new Sidebar(central);
	root->addWidget(m_sidebar);

	auto *content = new QWidget(central);
	auto *contentLay = new QVBoxLayout(content);
	contentLay->setContentsMargins(0, 0, 0, 0);
	contentLay->setSpacing(0);

	// Notification banner (errors stay until dismissed; info hides itself).
	m_banner = new QFrame(content);
	m_banner->setObjectName(QStringLiteral("Card"));
	auto *bannerLay = new QHBoxLayout(m_banner);
	bannerLay->setContentsMargins(12, 8, 8, 8);
	bannerLay->setSpacing(10);
	m_bannerIcon = new QLabel(m_banner);
	m_bannerText = label(QString(), nullptr, m_banner);
	m_bannerText->setWordWrap(true);
	m_bannerText->setTextInteractionFlags(Qt::TextSelectableByMouse);
	auto *dismiss = toolButton(QStringLiteral("check"), QStringLiteral("Dismiss"), m_banner);
	bannerLay->addWidget(m_bannerIcon, 0, Qt::AlignTop);
	bannerLay->addWidget(m_bannerText, 1);
	bannerLay->addWidget(dismiss, 0, Qt::AlignTop);
	m_banner->hide();

	// Studio header: program context plus recording and streaming, above
	// every page.
	m_output = new OutputBar(studio, content);
	contentLay->addWidget(m_output);

	auto *bannerWrap = new QHBoxLayout;
	bannerWrap->setContentsMargins(12, 10, 12, 0);
	bannerWrap->addWidget(m_banner);
	contentLay->addLayout(bannerWrap);
	m_bannerTimer.setSingleShot(true);
	connect(&m_bannerTimer, &QTimer::timeout, m_banner, &QWidget::hide);
	m_quitTimer.setInterval(100);
	connect(&m_quitTimer, &QTimer::timeout, this, &MainWindow::quitTick);
	connect(dismiss, &QToolButton::clicked, m_banner, &QWidget::hide);

	m_stack = new QStackedWidget(content);
	contentLay->addWidget(m_stack, 1);
	// One health collector for the status strip and Insights.
	m_healthMonitor = new HealthMonitor(studio, this);
	m_strip = new PerformanceStrip(studio, m_healthMonitor, content);
	contentLay->addWidget(m_strip);
	root->addWidget(content, 1);
	setCentralWidget(central);

	// Before Settings, which shows and edits the hotkeys.
	m_hotkeys = new GlobalHotkeys(this);
	m_hotkeys->configure(studio->settings().globalHotkeys, studio->settings().hotkeyBindings);
	connect(m_hotkeys, &GlobalHotkeys::triggered, this, &MainWindow::runHotkey);

	m_broadcast = new BroadcastPage(studio, m_stack);
	m_broadcast->setOutputBar(m_output);
	m_scenes = new ScenesPage(studio, m_stack);
	m_audio = new AudioPage(studio, m_stack);
	m_settings = new SettingsPage(studio, this, m_stack);
	m_pages.insert(QStringLiteral("broadcast"), m_broadcast);
	m_pages.insert(QStringLiteral("scenes"), m_scenes);
	m_pages.insert(QStringLiteral("audio"), m_audio);
	m_pages.insert(QStringLiteral("settings"), m_settings);

	// Music: now playing from Windows media sessions (read-only unless the
	// user presses a transport button) and Spindle's request queue (read-only).
	m_nowPlaying = new music::NowPlayingService(this);
	m_spindleQueue = new music::SpindleQueue(studio->settings().spindleDbPath, this);
	m_spindleControl = new music::SpindleControl(this);
	auto *musicPage = new MusicPage(studio, m_nowPlaying, m_spindleQueue, m_spindleControl, m_stack);
	m_music = musicPage;
	connect(musicPage, &MusicPage::pageRequested, this, &MainWindow::showPage);
	m_pages.insert(QStringLiteral("music"), musicPage);
	auto *npDock = new NowPlayingDock(m_nowPlaying, m_spindleQueue);
	m_broadcast->addSideTab(npDock, QStringLiteral("nowplaying"), QStringLiteral("Now playing"));
	connect(npDock, &NowPlayingDock::openMusicRequested, this, [this]() { showPage(QStringLiteral("music")); });
	connect(m_broadcast, &BroadcastPage::pageRequested, this, &MainWindow::showPage);
	connect(m_broadcast, &BroadcastPage::openSettingsSection, this, [this](const QString &section) {
		showPage(QStringLiteral("settings"));
		m_settings->showSection(section);
	});
	connect(m_scenes, &ScenesPage::pageRequested, this, &MainWindow::showPage);
	connect(m_scenes, &ScenesPage::openSettingsSection, this, [this](const QString &section) {
		showPage(QStringLiteral("settings"));
		m_settings->showSection(section);
	});

	// Assets: the user's own media, referenced where it lives. The library is
	// a child of the window created after the central widget, so it outlives
	// the page (children are destroyed in creation order).
	m_assetLibrary = new assets::AssetLibrary(QString(), this);
	{
		QString error;
		if (!m_assetLibrary->load(&error))
			log::warn("[assets] library index not loaded: %s", qUtf8Printable(error));
	}
	m_pages.insert(QStringLiteral("assets"), new AssetsPage(studio, m_assetLibrary, m_stack));

	// Twitch: the broker is created by main() before the window.
	if (twitch::TwitchBroker *broker = twitch::TwitchBroker::instance()) {
		auto *activity = new ActivityPage(broker, m_stack);
		connect(activity, &ActivityPage::openConnectionsRequested, this, [this]() {
			showPage(QStringLiteral("settings"));
			m_settings->showSection(QStringLiteral("connections"));
		});
		m_pages.insert(QStringLiteral("activity"), activity);
		m_settings->setConnectionsWidget(new TwitchAccountPanel(broker, m_settings));
		auto *actDock = new ActivityDock(broker);
		m_broadcast->addSideTab(actDock, QStringLiteral("activity"), QStringLiteral("Activity"));
		connect(actDock, &ActivityDock::openActivityRequested, this, [this]() { showPage(QStringLiteral("activity")); });
		connect(actDock, &ActivityDock::openConnectionsRequested, this, [this]() {
			showPage(QStringLiteral("settings"));
			m_settings->showSection(QStringLiteral("connections"));
		});
		if (chat::ChatService *chatService = chat::ChatService::instance()) {
			auto *chatPage = new ChatPage(chatService, false, m_stack);
			m_pages.insert(QStringLiteral("chat"), chatPage);
			auto *chatDock = new ChatPage(chatService, true);
			m_broadcast->addSideTab(chatDock, QStringLiteral("chat"), QStringLiteral("Chat"));
			auto openConnections = [this]() {
				showPage(QStringLiteral("settings"));
				m_settings->showSection(QStringLiteral("connections"));
			};
			connect(chatPage, &ChatPage::openConnectionsRequested, this, openConnections);
			connect(chatDock, &ChatPage::openConnectionsRequested, this, openConnections);
			// Activity's "Show in Chat": the Chat page, showing only that viewer.
			connect(activity, &ActivityPage::showInChatRequested, this,
				[this, chatPage](const QString &login, const QString &displayName) {
					showPage(QStringLiteral("chat"));
					chatPage->showViewer(login, displayName);
				});
		}
		// The Go Live confirmation names the connected channel.
		m_output->setChannelNameProvider([broker]() -> QString {
			if (broker->state() != twitch::ConnectionState::Connected &&
			    broker->state() != twitch::ConnectionState::Refreshing)
				return QString();
			const twitch::TwitchIdentity id = broker->identity();
			return id.displayName.isEmpty() ? id.login : id.displayName;
		});
	}
	if (alerts::AlertEngine *alertEngine = alerts::AlertEngine::instance())
		m_pages.insert(QStringLiteral("alerts"), new AlertsPage(alertEngine, m_stack));
	if (automation::AutomationEngine *automationEngine = automation::AutomationEngine::instance()) {
		auto *automationPage = new AutomationPage(automationEngine, automation::RewardsService::instance(),
							  twitch::TwitchBroker::instance(), m_stack);
		connect(automationPage, &AutomationPage::openConnectionsRequested, this, [this]() {
			showPage(QStringLiteral("settings"));
			m_settings->showSection(QStringLiteral("connections"));
		});
		m_pages.insert(QStringLiteral("automation"), automationPage);
	}
	m_pages.insert(QStringLiteral("insights"), new InsightsPage(studio, m_healthMonitor, m_stack));
	// Every sidebar entry has a real page; the creator services above are
	// always constructed before the window (main.cpp).
	for (const NavEntry &e : Sidebar::entries()) {
		Q_ASSERT(m_pages.contains(e.key));
		if (QWidget *page = m_pages.value(e.key))
			m_stack->addWidget(page);
	}

	connect(m_sidebar, &Sidebar::pageRequested, this, &MainWindow::showPage);
	connect(m_sidebar, &Sidebar::expandedChanged, this,
		[this](bool expanded) { m_studio->settings().workspace.sidebarExpanded = expanded; });

	// Ctrl+1 … Ctrl+0 jump to the navigation entries in order.
	const auto &entries = Sidebar::entries();
	static const Qt::Key keys[] = {Qt::Key_1, Qt::Key_2, Qt::Key_3, Qt::Key_4, Qt::Key_5,
				       Qt::Key_6, Qt::Key_7, Qt::Key_8, Qt::Key_9, Qt::Key_0};
	for (int i = 0; i < entries.size() && i < 10; ++i) {
		const QString key = entries[i].key;
		auto *s = new QShortcut(QKeySequence(Qt::CTRL | keys[i]), this);
		connect(s, &QShortcut::activated, this, [this, key]() { showPage(key); });
	}
	auto *prefs = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Comma), this);
	connect(prefs, &QShortcut::activated, this, [this]() { showPage(QStringLiteral("settings")); });
	auto *rec = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_R), this);
	connect(rec, &QShortcut::activated, this, [this]() {
		// The window stays enabled while the outputs end for a quit; a new
		// recording must not start then (UIC-1).
		if (!m_quitting)
			m_output->toggleRecording();
	});
	auto *nav = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_B), this);
	connect(nav, &QShortcut::activated, this, [this]() { m_sidebar->setExpanded(!m_sidebar->expanded()); });

	connect(studio, &Studio::notify, this, &MainWindow::notify);
	connect(studio->engine(), &BroadcastEngine::engineMessage, this, &MainWindow::notify);
}

void MainWindow::notify(const QString &level, const QString &text)
{
	m_lastNotice = text;
	const bool error = level == QLatin1String("error");
	const bool warn = level == QLatin1String("warn");
	m_bannerIcon->setPixmap(icon(error ? QStringLiteral("warning") : warn ? QStringLiteral("warning") : QStringLiteral("info"),
				     error ? theme::rec : warn ? theme::warn : theme::lilac)
					.pixmap(QSize(18, 18)));
	m_bannerText->setText(text);
	m_banner->setAccessibleName(error ? QStringLiteral("Error") : QStringLiteral("Notice"));
	m_banner->show();
	if (error)
		m_bannerTimer.stop();
	else
		m_bannerTimer.start(warn ? 12000 : 7000);
}

void MainWindow::qaNotice(const QString &text)
{
	if (!text.isEmpty())
		notify(QStringLiteral("warn"), text);
	m_bannerTimer.stop();
	m_banner->setVisible(!text.isEmpty());
}

void MainWindow::runHotkey(const QString &id)
{
	if (m_quitting)
		return;
	BroadcastEngine *e = m_studio->engine();
	const QString label = GlobalHotkeys::actionLabel(id);
	auto refuse = [this, &label](const QString &why) {
		notify(QStringLiteral("warn"), QStringLiteral("Hotkey “%1”: %2").arg(label, why));
	};
	if (id == QLatin1String("studio.transition") || id == QLatin1String("studio.cut")) {
		if (!e->studioMode())
			return refuse(QStringLiteral("Studio Mode is off. Turn it on to prepare a scene in Preview."));
		QString why;
		if (!e->transitionToProgram(id == QLatin1String("studio.cut"), &why))
			refuse(why);
	} else if (id == QLatin1String("studio.toggle")) {
		m_broadcast->setStudioMode(!e->studioMode());
	} else if (id == QLatin1String("scene.next") || id == QLatin1String("scene.previous")) {
		// Preview in Studio Mode, Program otherwise: the same as a click in
		// the scene list.
		const QVector<SceneInfo> scenes = e->scenes();
		if (scenes.isEmpty())
			return refuse(QStringLiteral("there are no scenes."));
		const QString current = e->editSceneUuid();
		int at = 0;
		for (int i = 0; i < scenes.size(); ++i)
			if (scenes[i].uuid == current)
				at = i;
		const int step = id == QLatin1String("scene.next") ? 1 : -1;
		e->selectScene(scenes[(at + step + scenes.size()) % scenes.size()].uuid);
	} else if (id == QLatin1String("record.toggle")) {
		// The record button's own path: free-space and folder checks included.
		m_output->toggleRecording();
	} else if (id == QLatin1String("audio.mic") || id == QLatin1String("audio.desktop")) {
		const QString role = id == QLatin1String("audio.mic") ? QStringLiteral("mic") : QStringLiteral("desktop");
		QVector<AudioChannelInfo> channels;
		for (const AudioChannelInfo &c : e->audioChannels())
			if (c.global && c.role == role)
				channels.append(c);
		if (channels.isEmpty())
			return refuse(role == QLatin1String("mic") ? QStringLiteral("there is no microphone in the mixer.")
								  : QStringLiteral("there is no desktop audio in the mixer."));
		// Any unmuted: mute them all; all muted: unmute them all.
		bool anyOn = false;
		for (const AudioChannelInfo &c : channels)
			anyOn = anyOn || !c.muted;
		for (const AudioChannelInfo &c : channels)
			e->setMuted(c.sourceUuid, anyOn);
	} else if (id == QLatin1String("alerts.pause")) {
		if (alerts::AlertEngine *a = alerts::AlertEngine::instance())
			a->setPaused(!a->paused());
	} else if (id == QLatin1String("automation.disarm")) {
		// Disarming only: arming stays an owner action on the Automation page.
		if (automation::AutomationEngine *a = automation::AutomationEngine::instance();
		    a && a->mode() == automation::Mode::Armed)
			a->disarm();
	}
}

void MainWindow::showPage(const QString &key)
{
	QWidget *w = m_pages.value(key);
	if (!w)
		return;
	m_stack->setCurrentWidget(w);
	m_sidebar->setCurrent(key);
	for (const NavEntry &e : Sidebar::entries())
		if (e.key == key)
			m_output->setPageName(e.label);
	m_studio->settings().workspace.page = key;
}

QString MainWindow::currentPage() const
{
	return m_pages.key(m_stack->currentWidget());
}

void MainWindow::applyLowImpact(bool on)
{
	m_healthMonitor->setLowImpact(on);
	m_broadcast->setLowImpact(on);
	m_audio->setLowImpact(on);
}

void MainWindow::restoreWorkspace()
{
	const WorkspacePrefs &ws = m_studio->settings().workspace;
	bool restored = false;
	if (!ws.windowGeometry.isEmpty())
		restored = restoreGeometry(ws.windowGeometry);
	if (!restored) {
		const QRect avail = screen() ? screen()->availableGeometry() : QRect(0, 0, 1600, 900);
		resize(std::min(avail.width() - 80, 1600), std::min(avail.height() - 80, 940));
		move(avail.center() - rect().center());
	}
	if (!ws.windowState.isEmpty())
		restoreState(ws.windowState);
	m_sidebar->setExpanded(ws.sidebarExpanded);
	m_broadcast->restoreLayout();
	applyLowImpact(ws.lowImpactMode);
	showPage(m_pages.contains(ws.page) ? ws.page : QStringLiteral("broadcast"));
}

void MainWindow::saveWorkspace()
{
	WorkspacePrefs &ws = m_studio->settings().workspace;
	ws.windowGeometry = saveGeometry();
	ws.windowState = saveState();
	ws.sidebarExpanded = m_sidebar->expanded();
	m_broadcast->saveLayout();
	m_studio->saveSettings();
}

void MainWindow::showEvent(QShowEvent *event)
{
	QMainWindow::showEvent(event);
	if (!m_darkApplied) {
		applyDarkTitleBar(this);
		m_darkApplied = true;
	}
}

void MainWindow::closeEvent(QCloseEvent *event)
{
	if (m_quitReady) {
		saveWorkspace();
		m_hotkeys->releaseAll();
		event->accept();
		return;
	}
	if (m_quitting) {
		event->ignore(); // already ending the outputs; the window closes when they are done
		return;
	}
	// A rule changed in the automation Flow and not saved: asked as when
	// leaving it (Save, Discard, Keep editing) instead of lost on quit.
	if (auto *automation = qobject_cast<AutomationPage *>(page(QStringLiteral("automation")));
	    automation && automation->ruleFlow() && automation->ruleFlow()->isDirty()) {
		showPage(QStringLiteral("automation"));
		if (!automation->ruleFlow()->settleChanges()) {
			event->ignore();
			return;
		}
	}
	const StreamPhase phase = m_studio->engine()->streamingStatus().phase;
	const bool streaming = phase != StreamPhase::Idle && phase != StreamPhase::Failed;
	const OutputPhase rp = m_studio->engine()->recordingStatus().phase;
	const bool recording = rp != OutputPhase::Inactive && rp != OutputPhase::Failed;
	// Global hotkeys are held while the question is open, so none can start
	// an output the answer below does not know about (UIC-1).
	if (streaming || recording)
		m_hotkeys->setHeld(true);
	if ((streaming || recording) &&
	    !confirm(this,
		     streaming ? QStringLiteral("Stream in progress") : QStringLiteral("Recording in progress"),
		     streaming && recording
			     ? QStringLiteral("Quitting ends the stream and stops the recording (the file is finished "
					      "first). Quit Spindle Studio?")
		     : streaming ? QStringLiteral("Quitting ends the stream. Quit Spindle Studio?")
				 : QStringLiteral("Quitting stops the recording and finishes the file first. Quit Spindle "
						  "Studio?"),
		     streaming ? QStringLiteral("End stream and quit") : QStringLiteral("Stop recording and quit"))) {
		m_hotkeys->setHeld(false);
		event->ignore();
		return;
	}
	if (streaming || recording) {
		// End the outputs first, with the event loop running, so the stream
		// ends cleanly and the recording file is finished; then close.
		event->ignore();
		setQuitting(true, streaming && recording ? QStringLiteral("Ending the stream and finishing the recording before "
									    "Spindle Studio quits…")
				  : streaming		 ? QStringLiteral("Ending the stream before Spindle Studio quits…")
							 : QStringLiteral("Finishing the recording before Spindle Studio quits…"));
		if (streaming)
			m_studio->stopStreaming();
		if (recording)
			m_studio->stopRecording();
		m_quitClock.start();
		m_quitTimer.start();
		quitTick();
		return;
	}
	saveWorkspace();
	m_hotkeys->releaseAll();
	event->accept();
}

void MainWindow::setQuitting(bool on, const QString &notice)
{
	m_quitting = on;
	m_hotkeys->setHeld(on);
	// Nothing can be started while the outputs are ending.
	m_sidebar->setEnabled(!on);
	m_stack->setEnabled(!on);
	m_output->setEnabled(!on);
	if (on)
		notify(QStringLiteral("info"), notice);
}

void MainWindow::quitTick()
{
	if (!m_quitting) {
		m_quitTimer.stop();
		return;
	}
	const bool active = m_studio->engine()->outputsActive();
	// libobs normally finishes a recording in well under a second; a stuck
	// output is left to the engine's shutdown, which stops it by force.
	if (active && m_quitClock.elapsed() < 20000)
		return;
	m_quitTimer.stop();
	log::info("[app] outputs %s %lld ms after quit was confirmed", active ? "still running" : "finished",
		  qint64(m_quitClock.elapsed()));
	if (m_qaHoldQuit) {
		setQuitting(false);
		emit quitFinished(!active);
		return;
	}
	m_quitReady = true;
	close();
}

} // namespace spindle::ui

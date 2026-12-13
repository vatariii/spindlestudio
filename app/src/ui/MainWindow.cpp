// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/MainWindow.hpp"

#include "BuildInfo.hpp"
#include "app/Studio.hpp"
#include "core/Log.hpp"
#include "ui/AudioPage.hpp"
#include "ui/BroadcastPage.hpp"
#include "ui/Icons.hpp"
#include "ui/OutputBar.hpp"
#include "ui/PerformanceStrip.hpp"
#include "ui/PlannedPage.hpp"
#include "ui/ScenesPage.hpp"
#include "ui/SettingsPage.hpp"
#include "ui/Sidebar.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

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
	auto *bannerWrap = new QHBoxLayout;
	bannerWrap->setContentsMargins(12, 10, 12, 0);
	bannerWrap->addWidget(m_banner);
	contentLay->addLayout(bannerWrap);
	m_bannerTimer.setSingleShot(true);
	connect(&m_bannerTimer, &QTimer::timeout, m_banner, &QWidget::hide);
	connect(dismiss, &QToolButton::clicked, m_banner, &QWidget::hide);

	m_stack = new QStackedWidget(content);
	contentLay->addWidget(m_stack, 1);
	m_strip = new PerformanceStrip(studio, content);
	contentLay->addWidget(m_strip);
	root->addWidget(content, 1);
	setCentralWidget(central);

	m_broadcast = new BroadcastPage(studio, m_stack);
	m_scenes = new ScenesPage(studio, m_stack);
	m_audio = new AudioPage(studio, m_stack);
	m_settings = new SettingsPage(studio, this, m_stack);
	m_pages.insert(QStringLiteral("broadcast"), m_broadcast);
	m_pages.insert(QStringLiteral("scenes"), m_scenes);
	m_pages.insert(QStringLiteral("audio"), m_audio);
	m_pages.insert(QStringLiteral("settings"), m_settings);
	for (const NavEntry &e : Sidebar::entries())
		if (e.planned)
			m_pages.insert(e.key, new PlannedPage(e.key, m_stack));
	for (const NavEntry &e : Sidebar::entries())
		m_stack->addWidget(m_pages.value(e.key));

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
	auto *rec = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_R), this);
	connect(rec, &QShortcut::activated, this, [this]() { m_broadcast->outputBar()->toggleRecording(); });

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

void MainWindow::showPage(const QString &key)
{
	QWidget *w = m_pages.value(key);
	if (!w)
		return;
	m_stack->setCurrentWidget(w);
	m_sidebar->setCurrent(key);
	m_studio->settings().workspace.page = key;
}

QString MainWindow::currentPage() const
{
	return m_pages.key(m_stack->currentWidget());
}

void MainWindow::applyLowImpact(bool on)
{
	m_strip->setLowImpact(on);
	m_broadcast->setLowImpact(on);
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
	if (m_studio->engine()->outputsActive() &&
	    !confirm(this, QStringLiteral("Recording in progress"),
		     QStringLiteral("Quitting stops the recording and finishes the file first. Quit Spindle Studio?"),
		     QStringLiteral("Stop recording and quit"))) {
		event->ignore();
		return;
	}
	saveWorkspace();
	event->accept();
}

} // namespace spindle::ui

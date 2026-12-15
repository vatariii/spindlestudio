// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QHash>
#include <QMainWindow>
#include <QTimer>

class QFrame;
class QLabel;
class QStackedWidget;
class QToolButton;

namespace spindle {
class HealthMonitor;
class Studio;
}
namespace spindle::music {
class NowPlayingService;
class SpindleControl;
class SpindleQueue;
}
namespace spindle::assets {
class AssetLibrary;
}

namespace spindle::ui {

class AudioPage;
class BroadcastPage;
class MusicPage;
class OutputBar;
class PerformanceStrip;
class ScenesPage;
class SettingsPage;
class Sidebar;

class MainWindow final : public QMainWindow {
	Q_OBJECT

public:
	explicit MainWindow(Studio *studio, QWidget *parent = nullptr);

	void showPage(const QString &key);
	QString currentPage() const;
	QWidget *page(const QString &key) const { return m_pages.value(key); }
	BroadcastPage *broadcastPage() const { return m_broadcast; }
	MusicPage *musicPage() const { return m_music; }
	PerformanceStrip *performanceStrip() const { return m_strip; }
	HealthMonitor *healthMonitor() const { return m_healthMonitor; }
	OutputBar *outputBar() const { return m_output; }
	SettingsPage *settingsPage() const { return m_settings; }
	Sidebar *sidebar() const { return m_sidebar; }
	music::NowPlayingService *nowPlaying() const { return m_nowPlaying; }
	music::SpindleQueue *spindleQueue() const { return m_spindleQueue; }
	music::SpindleControl *spindleControl() const { return m_spindleControl; }
	assets::AssetLibrary *assetLibrary() const { return m_assetLibrary; }

	void restoreWorkspace();
	void saveWorkspace();
	void applyLowImpact(bool on);

	// Last banner text (QA reads it to verify user-facing errors).
	QString lastNotice() const { return m_lastNotice; }

protected:
	void closeEvent(QCloseEvent *event) override;
	void showEvent(QShowEvent *event) override;

private:
	void notify(const QString &level, const QString &text);

	Studio *m_studio;
	Sidebar *m_sidebar;
	QStackedWidget *m_stack;
	PerformanceStrip *m_strip;
	HealthMonitor *m_healthMonitor = nullptr;
	OutputBar *m_output;
	BroadcastPage *m_broadcast;
	ScenesPage *m_scenes;
	AudioPage *m_audio;
	SettingsPage *m_settings;
	music::NowPlayingService *m_nowPlaying = nullptr;
	music::SpindleQueue *m_spindleQueue = nullptr;
	music::SpindleControl *m_spindleControl = nullptr;
	MusicPage *m_music = nullptr;
	assets::AssetLibrary *m_assetLibrary = nullptr;
	QHash<QString, QWidget *> m_pages;

	QFrame *m_banner;
	QLabel *m_bannerIcon;
	QLabel *m_bannerText;
	QTimer m_bannerTimer;
	QString m_lastNotice;
	bool m_darkApplied = false;
};

} // namespace spindle::ui

// SPDX-License-Identifier: GPL-2.0-or-later
//
// Scripted QA session (spindle-studio.exe --qa script.json --qa-out dir).
//
// Drives the running application through the same Studio / engine / page
// entry points the workspace uses and records evidence: results.json,
// results.txt and window screenshots (PrintWindow with full content, so the
// native D3D preview is included). It never opens a public stream and never
// touches OBS Studio's own configuration.
//
// Script:
//   {
//     "tag": "100",                       screenshot file prefix
//     "steps": ["baseline", "screens", ...],
//     "recordSeconds": 8,
//     "fixture": "C:/.../tests/fixtures/obs-config/basic"
//   }
// Steps: baseline, screens, scene-crud, scene-switch, visibility-transform,
// audio, settings, record, error-path, migration, perf-sample,
// persist-write, persist-verify; Stage 2: stream-local, stream-fail,
// stream-vod, record-av1, browser-source, media, test-pattern, filters,
// transitions, redaction, secrets.
// Stage 2 script keys: "ffmpeg" (path; used only as an RTMP listener on
// 127.0.0.1), "rtmpPort", "av1Seconds", "browserUrl", "alphaWebm",
// "loopMp4", "stingerFile".
#pragma once

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <functional>

class QImage;
class QProcess;
class QWidget;

namespace spindle {
class Studio;
}
namespace spindle::ui {
class MainWindow;
}
namespace spindle::music {
struct NowPlaying;
}

namespace spindle::qa {

// An invented track with generated artwork. QA shows it instead of the real
// player for the whole run, so no screenshot shows what the owner is playing.
music::NowPlaying qaFixtureTrack();

class QaRunner final : public QObject {
	Q_OBJECT

public:
	QaRunner(Studio *studio, ui::MainWindow *window, const QString &scriptPath, const QString &outDir,
		 QObject *parent = nullptr);

	int exitCode() const { return m_exitCode; }

public slots:
	void start();

private:
	void runNext();
	void report(const QString &status, const QString &detail, const QJsonObject &data = {});
	void pass(const QString &detail, const QJsonObject &data = {}) { report(QStringLiteral("pass"), detail, data); }
	void fail(const QString &detail, const QJsonObject &data = {}) { report(QStringLiteral("fail"), detail, data); }
	void skip(const QString &detail) { report(QStringLiteral("skip"), detail); }
	void after(int ms, std::function<void()> fn);
	void waitFor(std::function<bool()> condition, int timeoutMs, std::function<void(bool)> then);
	// Saves a screenshot of a top-level window as <tag>-<name>.png and,
	// when preview stats are requested, measures the preview region.
	QString shot(QWidget *window, const QString &name, QJsonObject *previewStats = nullptr);
	// The program preview region of the main window, as captured on screen.
	QImage previewGrab();
	// A native child window (preview, audition) as captured on screen.
	QImage nativeGrab(QWidget *widget);
	// ffmpeg listening on a loopback RTMP URL, writing what it receives.
	QProcess *startRtmpListener(const QString &url, const QString &outFile);
	void finishAll();

	void stepBaseline();
	void stepScreens();
	void stepSceneCrud();
	void stepSceneSwitch();
	void stepVisibilityTransform();
	void stepAudio();
	void stepSettings();
	void stepRecord();
	void stepErrorPath();
	void stepMigration();
	void stepPerfSample();
	void stepPersistWrite();
	void stepPersistVerify();
	// Stage 2 (QaStage2.cpp)
	void stepStreamLocal();
	void stepStreamFail();
	void stepStreamVod();
	void stepRecordAv1();
	void stepBrowserSource();
	void stepMedia();
	void stepTestPattern();
	void stepFilters();
	void stepTransitions();
	void stepRedaction();
	void stepSecrets();
	void stepTwitch();
	void stepMusic();
	void stepAssets();
	void stepGoLiveSheet();
	void stepMaximized();
	// Stage 2 final refinement (QaFinal.cpp).
	void stepWorkspace();
	void stepTonearm();
	void stepSpindleControl();
	void stepPages();
	void stepOverload();
	void stepTwitchAuth();
	void stepStreamRecord();
	void stepMeters();
	// Stage 3 (QaStage3.cpp).
	void stepStarMigration();
	void stepStarPersist();
	// Stage 3 creator features (QaCreator.cpp).
	void stepChat();
	void stepOverlay();
	void stepAlerts();
	void stepAlertSync();
	// Stage 3 automation, commands and channel points (QaAutomation.cpp).
	void stepAutomation();
	void stepInsights();
	void stepSpindleE2E();
	// Bounded synthetic creator load with resource sampling (QaSoak.cpp).
	void stepCreatorSoak();
	void stepLeakProbe();
	// Puts the invented track back in place of the real player.
	void holdFixtureMedia();

	QString mainSceneUuid() const;
	void removeQaScene(const QString &scene);

	Studio *m_studio;
	ui::MainWindow *m_window;
	QString m_scriptPath;
	QString m_out;
	QString m_tag = QStringLiteral("qa");
	QJsonObject m_script;
	QStringList m_steps;
	int m_index = -1;
	QString m_current;
	bool m_reported = true;
	QElapsedTimer m_stepTimer;
	QElapsedTimer m_total;
	QTimer m_watchdog;
	QJsonArray m_results;
	int m_failures = 0;
	int m_exitCode = 3;
};

// A copy of a collection that is safe to open in QA: captures removed, web
// pages blanked (QaStage3.cpp). With keepAlertsMarker, a held Twitch Alerts
// page keeps its host and path only, so alert detection can be exercised.
QJsonObject sanitizedCollectionCopy(const QJsonObject &in, QJsonObject *report, bool keepAlertsMarker = false);

} // namespace spindle::qa

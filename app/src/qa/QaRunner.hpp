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
#include <QSet>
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
	// The whole window as composited (DirectX content included); origin is the
	// image's top left on the screen, in physical pixels.
	QImage windowGrab(QPoint *origin);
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
	// Stage 4: many alerts, spaced and queued back to back, recorded under load
	// (QaAlerts.cpp); the -tone variant also plays a steady tone to find gaps.
	void stepAlertStress();
	void stepAlertStressTone();
	void runAlertStress(bool withTone);
	void stepStage4Layout();
	void stepStage4Quit();
	void stepStage4NowPlaying();
	void stepStage4Insights();
	void stepStage4AudioProps();
	// Studio Mode: Preview/Program, Transition, recording isolation (QaStudioMode.cpp).
	void stepStage4Studio();
	// Global hotkeys (QaHotkeys.cpp).
	void stepStage4Hotkeys();
	void stepStage4Scenes();
	void stepStage4Chat();
	// The automation Flow editor (QaFlow.cpp).
	void stepStage4Flow();
	// The Activity page: filters, search, details, replay, Show in Chat (QaActivity.cpp).
	void stepStage4Activity();
	void stepStage4NativeClip();
	void stepStage4Minimize();
	void stepStage4Findings();
	// The 4-hour active soak: both outputs, GPU load, capture, events, alerts (QaSoak4.cpp).
	void stepStage4Soak();
	// Spindle Studio's half of the W1-W3 comparison with stock OBS (QaBench4.cpp).
	void stepStage4Bench();
	// S4-22 / F-18: chat line changes (deletes, clears, pictures) do not hold the UI.
	void stepStage4ChatStall();
	// F-06 / F-07: overlay pages after a reload or a new source, and moderation that
	// never waits behind a message held for its picture (QaOverlaySync.cpp).
	void stepStage4OverlaySync();
	// Writes the QA probe overlay (index.html, styles.css, config.js, script.js) into
	// folder, for steps that need a set-up overlay (QaOverlaySync.cpp).
	static bool writeOverlayProbe(const QString &folder);
	// S4-23: Chromium switches and no Google traffic from the browser source (QaSwitches4.cpp).
	void stepStage4Switches();
	void stepStage4Quiet();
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
	// Each step run is a generation; after() and waitFor() callbacks carry the
	// one they were made in. Those of a step the watchdog failed are dropped;
	// those of an earlier step that still run (its own clean-up) cannot record
	// a result under the step that runs now (QAL-8).
	quint64 m_generation = 0;
	quint64 m_running = 0; // generation of the callback running now; 0: none
	QSet<quint64> m_abandoned;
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

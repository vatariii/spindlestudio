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
// persist-write, persist-verify.
#pragma once

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <functional>

class QWidget;

namespace spindle {
class Studio;
}
namespace spindle::ui {
class MainWindow;
}

namespace spindle::qa {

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

	QString mainSceneUuid() const;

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

} // namespace spindle::qa

// SPDX-License-Identifier: GPL-2.0-or-later
#include "qa/QaRunner.hpp"

#include "BuildInfo.hpp"
#include "app/Studio.hpp"
#include "core/Log.hpp"
#include "core/Paths.hpp"
#include "migration/ObsImport.hpp"
#include "music/NowPlayingService.hpp"
#include "music/SpindleControl.hpp"
#include "qa/QaGeneration.hpp"
#include "qa/QaTransitionProbe.hpp"
#include "ui/BroadcastPage.hpp"
#include "ui/MainWindow.hpp"
#include "ui/MigrationDialog.hpp"
#include "ui/OnboardingDialog.hpp"
#include "ui/OutputBar.hpp"
#include "ui/SettingsPage.hpp"
#include "ui/Sidebar.hpp"
#include "ui/Widgets.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonDocument>
#include <QLinearGradient>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QSaveFile>
#include <QSet>

#include <Windows.h>
#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <memory>

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif

namespace spindle::qa {

using namespace engine;

music::NowPlaying qaFixtureTrack()
{
	music::NowPlaying np;
	np.available = true;
	np.sourceAppId = QStringLiteral("SpindleStudio.QA.Fixture");
	np.sourceAppName = QStringLiteral("Test player");
	np.title = QStringLiteral("Slow Light Over the Harbour");
	np.artist = QStringLiteral("Marlow Vance");
	np.album = QStringLiteral("Coastline Sessions");
	np.durationMs = 214000;
	np.positionMs = 87000;
	np.positionUpdated = QDateTime::currentDateTimeUtc();
	np.status = music::NowPlaying::Playing;
	np.controls.playPauseToggle = np.controls.next = np.controls.previous = true;
	QImage art(512, 512, QImage::Format_RGB32);
	QPainter p(&art);
	QLinearGradient sky(0, 0, 0, 512);
	sky.setColorAt(0.0, QColor(0x2A, 0x1E, 0x4A));
	sky.setColorAt(0.6, QColor(0xC9, 0x6F, 0x89));
	sky.setColorAt(1.0, QColor(0xE7, 0xC6, 0xA9));
	p.fillRect(art.rect(), sky);
	p.setRenderHint(QPainter::Antialiasing);
	p.setPen(Qt::NoPen);
	p.setBrush(QColor(0xF6, 0xD9, 0x8E));
	p.drawEllipse(QPointF(256, 330), 120, 120);
	p.setBrush(QColor(0x19, 0x1B, 0x23));
	p.drawRect(0, 360, 512, 152);
	p.end();
	np.artwork = art;
	return np;
}

void QaRunner::holdFixtureMedia()
{
	if (!m_window || !m_window->nowPlaying())
		return;
	const music::NowPlaying fixture = qaFixtureTrack();
	m_window->nowPlaying()->setFixture(&fixture);
}

namespace {

constexpr const char *kFixtureSecretMarker = "SPINDLE-FIXTURE-FAKE-SECRET";

// Captures a top-level window including DirectX content (Windows 8.1+).
QImage captureWindow(QWidget *window, QPoint *origin)
{
	const HWND hwnd = reinterpret_cast<HWND>(window->winId());
	RECT wr{};
	if (!GetWindowRect(hwnd, &wr))
		return {};
	RECT frame = wr;
	DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame));
	const int w = wr.right - wr.left;
	const int h = wr.bottom - wr.top;
	if (w <= 0 || h <= 0)
		return {};

	HDC screen = GetDC(nullptr);
	HDC mem = CreateCompatibleDC(screen);
	BITMAPINFO bi{};
	bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bi.bmiHeader.biWidth = w;
	bi.bmiHeader.biHeight = -h;
	bi.bmiHeader.biPlanes = 1;
	bi.bmiHeader.biBitCount = 32;
	bi.bmiHeader.biCompression = BI_RGB;
	void *bits = nullptr;
	HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
	QImage image;
	if (bmp) {
		HGDIOBJ old = SelectObject(mem, bmp);
		if (PrintWindow(hwnd, mem, PW_RENDERFULLCONTENT)) {
			GdiFlush();
			image = QImage(static_cast<const uchar *>(bits), w, h, w * 4, QImage::Format_RGB32).copy();
		}
		SelectObject(mem, old);
		DeleteObject(bmp);
	}
	DeleteDC(mem);
	ReleaseDC(nullptr, screen);
	if (image.isNull())
		return {};
	const QRect crop(frame.left - wr.left, frame.top - wr.top, frame.right - frame.left, frame.bottom - frame.top);
	if (origin)
		*origin = QPoint(frame.left, frame.top);
	return image.copy(crop.intersected(image.rect()));
}

QJsonObject regionStats(const QImage &image, const QRect &region)
{
	QJsonObject o;
	const QRect r = region.intersected(image.rect());
	if (r.width() < 8 || r.height() < 8)
		return o;
	double sum = 0, sum2 = 0;
	int n = 0;
	QSet<int> buckets;
	for (int gy = 0; gy < 48; ++gy) {
		for (int gx = 0; gx < 64; ++gx) {
			const int x = r.left() + (r.width() - 1) * gx / 63;
			const int y = r.top() + (r.height() - 1) * gy / 47;
			const QRgb px = image.pixel(x, y);
			const double l = 0.2126 * qRed(px) + 0.7152 * qGreen(px) + 0.0722 * qBlue(px);
			sum += l;
			sum2 += l * l;
			++n;
			buckets.insert(((qRed(px) >> 4) << 8) | ((qGreen(px) >> 4) << 4) | (qBlue(px) >> 4));
		}
	}
	const double mean = sum / n;
	o[QStringLiteral("x")] = r.x();
	o[QStringLiteral("y")] = r.y();
	o[QStringLiteral("width")] = r.width();
	o[QStringLiteral("height")] = r.height();
	o[QStringLiteral("meanLuma")] = std::round(mean * 10) / 10;
	o[QStringLiteral("stddevLuma")] = std::round(std::sqrt(std::max(0.0, sum2 / n - mean * mean)) * 10) / 10;
	o[QStringLiteral("colourBuckets")] = int(buckets.size());
	return o;
}

QMap<QString, QString> hashTree(const QString &root)
{
	QMap<QString, QString> out;
	QDirIterator it(root, QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
	while (it.hasNext()) {
		const QString f = it.next();
		out.insert(QDir(root).relativeFilePath(f), migration::sha256File(f));
	}
	return out;
}

bool writeText(const QString &path, const QByteArray &data)
{
	QSaveFile f(path);
	if (!f.open(QIODevice::WriteOnly))
		return false;
	f.write(data);
	return f.commit();
}

QString phaseName(OutputPhase p)
{
	switch (p) {
	case OutputPhase::Inactive:
		return QStringLiteral("inactive");
	case OutputPhase::Starting:
		return QStringLiteral("starting");
	case OutputPhase::Active:
		return QStringLiteral("active");
	case OutputPhase::Stopping:
		return QStringLiteral("stopping");
	case OutputPhase::Failed:
		return QStringLiteral("failed");
	}
	return QString();
}

} // namespace

QaRunner::QaRunner(Studio *studio, ui::MainWindow *window, const QString &scriptPath, const QString &outDir,
		   QObject *parent)
	: QObject(parent),
	  m_studio(studio),
	  m_window(window),
	  m_scriptPath(scriptPath),
	  m_out(outDir)
{
	m_watchdog.setSingleShot(true);
	// Chains take the generation they were made in and run as it (QAL-8).
	auto &hooks = generationHooks();
	hooks.current = [this]() { return m_running != 0 ? m_running : m_generation; };
	hooks.abandoned = [this](quint64 gen) { return m_abandoned.contains(gen); };
	hooks.runAs = [this](quint64 gen, const std::function<void()> &fn) {
		const quint64 outer = m_running;
		m_running = gen;
		fn();
		m_running = outer;
	};
	connect(this, &QObject::destroyed, []() { generationHooks() = GenerationHooks(); });
	connect(&m_watchdog, &QTimer::timeout, this,
		[this]() {
			m_abandoned.insert(m_generation);
			fail(QStringLiteral("Step did not finish within its time limit."));
		});
}

void QaRunner::start()
{
	m_total.start();
	if (m_out.isEmpty())
		m_out = QDir(paths::configDir()).filePath(QStringLiteral("qa"));
	QDir().mkpath(m_out);
	QFile f(m_scriptPath);
	QJsonParseError pe{};
	if (f.open(QIODevice::ReadOnly))
		m_script = QJsonDocument::fromJson(f.readAll(), &pe).object();
	if (m_script.isEmpty()) {
		log::error("[qa] script '%s' missing or invalid", m_scriptPath.toUtf8().constData());
		m_failures = 1;
		finishAll();
		return;
	}
	m_tag = m_script.value(QStringLiteral("tag")).toString(m_tag);
	// Screenshots never show what the owner is playing: the invented track
	// stands in for the real player for the whole run.
	holdFixtureMedia();
	// Nor does it talk to a Spindle the owner may have running: the control
	// client waits on a test pipe nobody serves, unless a step sets another.
	if (music::SpindleControl *c = m_window->spindleControl())
		c->setPipeName(QStringLiteral("Vatari.Spindle.control-test.qa-idle-%1").arg(QCoreApplication::applicationPid()));
	// Nor does it record into the owner's Videos folder, the default for a new
	// profile: every step records under the QA output unless it sets its own
	// folder there (QAX-4).
	if (m_studio) {
		ProfileConfig p = m_studio->settings().profile();
		p.recording.directory = QDir(m_out).filePath(QStringLiteral("recordings"));
		QDir().mkpath(p.recording.directory);
		m_studio->updateProfile(p);
	}
	for (const QJsonValue &v : m_script.value(QStringLiteral("steps")).toArray())
		m_steps << v.toString();
	log::info("[qa] starting %d step(s), tag %s, out %s", int(m_steps.size()), m_tag.toUtf8().constData(),
		  QDir::toNativeSeparators(m_out).toUtf8().constData());
	// The window is shown by main(); give the preview and meters time to start.
	after(2500, [this]() { runNext(); });
}

void QaRunner::runNext()
{
	m_watchdog.stop();
	if (++m_index >= m_steps.size()) {
		finishAll();
		return;
	}
	m_current = m_steps.at(m_index);
	m_reported = false;
	++m_generation;
	m_stepTimer.start();
	m_watchdog.start(120000);
	log::info("[qa] step %s", m_current.toUtf8().constData());
	static const QMap<QString, void (QaRunner::*)()> steps = {
		{QStringLiteral("baseline"), &QaRunner::stepBaseline},
		{QStringLiteral("screens"), &QaRunner::stepScreens},
		{QStringLiteral("scene-crud"), &QaRunner::stepSceneCrud},
		{QStringLiteral("scene-switch"), &QaRunner::stepSceneSwitch},
		{QStringLiteral("visibility-transform"), &QaRunner::stepVisibilityTransform},
		{QStringLiteral("audio"), &QaRunner::stepAudio},
		{QStringLiteral("settings"), &QaRunner::stepSettings},
		{QStringLiteral("record"), &QaRunner::stepRecord},
		{QStringLiteral("error-path"), &QaRunner::stepErrorPath},
		{QStringLiteral("migration"), &QaRunner::stepMigration},
		{QStringLiteral("perf-sample"), &QaRunner::stepPerfSample},
		{QStringLiteral("persist-write"), &QaRunner::stepPersistWrite},
		{QStringLiteral("persist-verify"), &QaRunner::stepPersistVerify},
		{QStringLiteral("stream-local"), &QaRunner::stepStreamLocal},
		{QStringLiteral("stream-fail"), &QaRunner::stepStreamFail},
		{QStringLiteral("stream-vod"), &QaRunner::stepStreamVod},
		{QStringLiteral("record-av1"), &QaRunner::stepRecordAv1},
		{QStringLiteral("browser-source"), &QaRunner::stepBrowserSource},
		{QStringLiteral("media"), &QaRunner::stepMedia},
		{QStringLiteral("test-pattern"), &QaRunner::stepTestPattern},
		{QStringLiteral("filters"), &QaRunner::stepFilters},
		{QStringLiteral("transitions"), &QaRunner::stepTransitions},
		{QStringLiteral("redaction"), &QaRunner::stepRedaction},
		{QStringLiteral("secrets"), &QaRunner::stepSecrets},
		{QStringLiteral("twitch"), &QaRunner::stepTwitch},
		{QStringLiteral("music"), &QaRunner::stepMusic},
		{QStringLiteral("assets"), &QaRunner::stepAssets},
		{QStringLiteral("golive-sheet"), &QaRunner::stepGoLiveSheet},
		{QStringLiteral("maximized"), &QaRunner::stepMaximized},
		{QStringLiteral("workspace"), &QaRunner::stepWorkspace},
		{QStringLiteral("tonearm"), &QaRunner::stepTonearm},
		{QStringLiteral("spindle-control"), &QaRunner::stepSpindleControl},
		{QStringLiteral("pages"), &QaRunner::stepPages},
		{QStringLiteral("overload"), &QaRunner::stepOverload},
		{QStringLiteral("twitch-auth"), &QaRunner::stepTwitchAuth},
		{QStringLiteral("stream-record"), &QaRunner::stepStreamRecord},
		{QStringLiteral("meters"), &QaRunner::stepMeters},
		{QStringLiteral("star-migration"), &QaRunner::stepStarMigration},
		{QStringLiteral("star-persist"), &QaRunner::stepStarPersist},
		{QStringLiteral("chat"), &QaRunner::stepChat},
		{QStringLiteral("overlay"), &QaRunner::stepOverlay},
		{QStringLiteral("alerts"), &QaRunner::stepAlerts},
		{QStringLiteral("alertsync"), &QaRunner::stepAlertSync},
		{QStringLiteral("alertstress"), &QaRunner::stepAlertStress},
		{QStringLiteral("alertstress-tone"), &QaRunner::stepAlertStressTone},
		{QStringLiteral("s4layout"), &QaRunner::stepStage4Layout},
		{QStringLiteral("s4quit"), &QaRunner::stepStage4Quit},
		{QStringLiteral("s4nowplaying"), &QaRunner::stepStage4NowPlaying},
		{QStringLiteral("s4insights"), &QaRunner::stepStage4Insights},
		{QStringLiteral("s4audioprops"), &QaRunner::stepStage4AudioProps},
		{QStringLiteral("s4studio"), &QaRunner::stepStage4Studio},
		{QStringLiteral("s4hotkeys"), &QaRunner::stepStage4Hotkeys},
		{QStringLiteral("s4scenes"), &QaRunner::stepStage4Scenes},
		{QStringLiteral("s4chat"), &QaRunner::stepStage4Chat},
		{QStringLiteral("s4flow"), &QaRunner::stepStage4Flow},
		{QStringLiteral("s4activity"), &QaRunner::stepStage4Activity},
		{QStringLiteral("s4nativeclip"), &QaRunner::stepStage4NativeClip},
		{QStringLiteral("s4minimize"), &QaRunner::stepStage4Minimize},
		{QStringLiteral("s4findings"), &QaRunner::stepStage4Findings},
		{QStringLiteral("s4soak"), &QaRunner::stepStage4Soak},
		{QStringLiteral("s4bench"), &QaRunner::stepStage4Bench},
		{QStringLiteral("s4chatstall"), &QaRunner::stepStage4ChatStall},
		{QStringLiteral("s4overlaysync"), &QaRunner::stepStage4OverlaySync},
		{QStringLiteral("s4switches"), &QaRunner::stepStage4Switches},
		{QStringLiteral("s4quiet"), &QaRunner::stepStage4Quiet},
		{QStringLiteral("automation"), &QaRunner::stepAutomation},
		{QStringLiteral("insights"), &QaRunner::stepInsights},
		{QStringLiteral("spindle-e2e"), &QaRunner::stepSpindleE2E},
		{QStringLiteral("creator-soak"), &QaRunner::stepCreatorSoak},
		{QStringLiteral("leak-probe"), &QaRunner::stepLeakProbe},
	};
	const auto fn = steps.value(m_current);
	if (!fn) {
		fail(QStringLiteral("Unknown step"));
		return;
	}
	(this->*fn)();
}

void QaRunner::report(const QString &status, const QString &detail, const QJsonObject &data)
{
	if (m_running != 0 && m_running != m_generation) {
		log::warn("[qa] a late result of an earlier step ignored (now %s): %s - %s", m_current.toUtf8().constData(),
			  status.toUtf8().constData(), detail.toUtf8().constData());
		return;
	}
	if (m_reported)
		return;
	m_reported = true;
	m_watchdog.stop();
	QJsonObject o;
	o[QStringLiteral("step")] = m_current;
	o[QStringLiteral("status")] = status;
	o[QStringLiteral("detail")] = detail;
	o[QStringLiteral("ms")] = qint64(m_stepTimer.elapsed());
	if (!data.isEmpty())
		o[QStringLiteral("data")] = data;
	m_results.append(o);
	if (status == QLatin1String("fail"))
		++m_failures;
	log::info("[qa] %s: %s - %s", m_current.toUtf8().constData(), status.toUtf8().constData(),
		  detail.toUtf8().constData());
	QTimer::singleShot(150, this, &QaRunner::runNext);
}

void QaRunner::after(int ms, std::function<void()> fn)
{
	// The generation of the code that asked, not of whatever step runs now.
	const quint64 gen = m_running != 0 ? m_running : m_generation;
	QTimer::singleShot(ms, this, [this, gen, fn]() {
		if (m_abandoned.contains(gen))
			return;
		const quint64 outer = m_running;
		m_running = gen;
		fn();
		m_running = outer;
	});
}

void QaRunner::waitFor(std::function<bool()> condition, int timeoutMs, std::function<void(bool)> then)
{
	auto *timer = new QTimer(this);
	auto clock = std::make_shared<QElapsedTimer>();
	clock->start();
	// The generation of the code that asked, not of whatever step runs now.
	const quint64 gen = m_running != 0 ? m_running : m_generation;
	connect(timer, &QTimer::timeout, this, [this, gen, timer, clock, condition, timeoutMs, then]() {
		if (m_abandoned.contains(gen)) {
			timer->stop();
			timer->deleteLater();
			return;
		}
		const bool ok = condition();
		if (!ok && clock->elapsed() < timeoutMs)
			return;
		timer->stop();
		timer->deleteLater();
		const quint64 outer = m_running;
		m_running = gen;
		then(ok);
		m_running = outer;
	});
	timer->start(50);
}

QString QaRunner::shot(QWidget *window, const QString &name, QJsonObject *previewStats)
{
	QApplication::processEvents();
	QPoint origin;
	QImage image = captureWindow(window, &origin);
	QString method = QStringLiteral("PrintWindow");
	if (image.isNull()) {
		image = window->grab().toImage();
		method = QStringLiteral("QWidget::grab");
	}
	const QString file = QDir(m_out).filePath(QStringLiteral("%1-%2.png").arg(m_tag, name));
	image.save(file);
	if (previewStats) {
		QWidget *preview = m_window->broadcastPage()->previewWidget();
		RECT pr{};
		if (preview && preview->isVisible() && GetWindowRect(reinterpret_cast<HWND>(preview->winId()), &pr)) {
			const QRect region(pr.left - origin.x(), pr.top - origin.y(), pr.right - pr.left, pr.bottom - pr.top);
			*previewStats = regionStats(image, region);
		}
		(*previewStats)[QStringLiteral("capture")] = method;
	}
	return QFileInfo(file).fileName();
}

QImage QaRunner::previewGrab()
{
	QApplication::processEvents();
	QPoint origin;
	const QImage image = captureWindow(m_window, &origin);
	QWidget *preview = m_window->broadcastPage()->previewWidget();
	RECT pr{};
	if (image.isNull() || !preview || !preview->isVisible() ||
	    !GetWindowRect(reinterpret_cast<HWND>(preview->winId()), &pr))
		return {};
	return image.copy(QRect(pr.left - origin.x(), pr.top - origin.y(), pr.right - pr.left, pr.bottom - pr.top));
}

QImage QaRunner::windowGrab(QPoint *origin)
{
	QApplication::processEvents();
	return captureWindow(m_window, origin);
}

QImage QaRunner::nativeGrab(QWidget *widget)
{
	QApplication::processEvents();
	QPoint origin;
	const QImage image = captureWindow(m_window, &origin);
	RECT r{};
	if (image.isNull() || !widget || !widget->isVisible() ||
	    !GetWindowRect(reinterpret_cast<HWND>(widget->winId()), &r))
		return {};
	return image.copy(QRect(r.left - origin.x(), r.top - origin.y(), r.right - r.left, r.bottom - r.top));
}

QString QaRunner::mainSceneUuid() const
{
	const auto scenes = m_studio->engine()->scenes();
	for (const SceneInfo &s : scenes)
		if (s.name == QLatin1String("Main"))
			return s.uuid;
	return scenes.isEmpty() ? QString() : scenes.first().uuid;
}

// ---------------------------------------------------------------------------

void QaRunner::stepBaseline()
{
	BroadcastEngine *e = m_studio->engine();
	QJsonObject d;
	d[QStringLiteral("version")] = QLatin1String(build::kVersion);
	d[QStringLiteral("gitHash")] = QLatin1String(build::kGitHash);
	d[QStringLiteral("upstream")] = QLatin1String(build::kUpstreamVersion);
	d[QStringLiteral("upstreamCommit")] = QLatin1String(build::kUpstreamCommit);
	d[QStringLiteral("contract")] = QStringLiteral("%1.%2").arg(e->contractMajor()).arg(e->contractMinor());
	d[QStringLiteral("engine")] = e->description();
	d[QStringLiteral("health")] = int(e->health());
	d[QStringLiteral("modules")] = QJsonArray::fromStringList(e->loadedModules());
	d[QStringLiteral("registeredTypes")] = int(e->registeredTypeIds().size());
	d[QStringLiteral("collection")] = m_studio->activeCollection();
	d[QStringLiteral("profile")] = m_studio->settings().activeProfile;
	d[QStringLiteral("onboardingComplete")] = m_studio->settings().onboardingComplete;
	QJsonArray scenes;
	for (const SceneInfo &s : e->scenes())
		scenes.append(s.name);
	d[QStringLiteral("scenes")] = scenes;
	QJsonArray encoders;
	for (const EncoderTypeInfo &enc : e->videoEncoders())
		encoders.append(QStringLiteral("%1 (%2%3)").arg(enc.id, enc.codec, enc.hardware ? QStringLiteral(", hw") : QString()));
	d[QStringLiteral("videoEncoders")] = encoders;
	d[QStringLiteral("autoEncoder")] = e->resolveVideoEncoder(QString());
	// Degraded means a module of the allowlist did not load: a QA run on such a
	// build tests less than it claims, so it fails here (QAL-9).
	const bool ok = e->health() == EngineHealth::Ready && !scenes.isEmpty();
	ok ? pass(QStringLiteral("Engine running with %1 scene(s)").arg(scenes.size()), d)
	   : fail(e->health() == EngineHealth::Degraded ? QStringLiteral("Engine degraded: a module did not load")
							 : QStringLiteral("Engine not ready or no scenes"),
		  d);
}

void QaRunner::stepScreens()
{
	auto pages = std::make_shared<QStringList>(QStringList{QStringLiteral("broadcast"), QStringLiteral("scenes"),
							       QStringLiteral("audio"), QStringLiteral("settings"),
							       QStringLiteral("assets"), QStringLiteral("activity"),
							       QStringLiteral("automation")});
	auto files = std::make_shared<QJsonArray>();
	auto preview = std::make_shared<QJsonObject>();
	auto next = std::make_shared<std::function<void(int)>>();
	*next = [this, pages, files, preview, next](int i) {
		if (i < pages->size()) {
			m_window->showPage(pages->at(i));
			after(i == 0 ? 1200 : 700, [this, pages, files, preview, next, i]() {
				QJsonObject stats;
				const bool isBroadcast = pages->at(i) == QLatin1String("broadcast");
				files->append(shot(m_window, QStringLiteral("page-") + pages->at(i), isBroadcast ? &stats : nullptr));
				if (isBroadcast)
					*preview = stats;
				(*next)(i + 1);
			});
			return;
		}
		// Dialogs: onboarding (rejected, so nothing is created) and the
		// migration review scanning the synthetic fixture only.
		auto *onboarding = new ui::OnboardingDialog(m_studio, m_window);
		// Same folder QA onboarding used, so the capture shows no user profile path.
		if (auto *folder = onboarding->findChild<QLineEdit *>(QStringLiteral("onboardingFolder")))
			folder->setText(QDir::toNativeSeparators(QDir(m_out).filePath(QStringLiteral("recordings"))));
		onboarding->setModal(false);
		onboarding->show();
		after(600, [this, files, preview, onboarding]() {
			files->append(shot(onboarding, QStringLiteral("dialog-onboarding")));
			onboarding->reject();
			onboarding->deleteLater();
			const QString fixture = m_script.value(QStringLiteral("fixture")).toString();
			if (fixture.isEmpty() || !QFileInfo(fixture).isDir()) {
				m_window->showPage(QStringLiteral("broadcast"));
				pass(QStringLiteral("%1 screenshot(s); migration dialog skipped (no fixture)").arg(files->size()),
				     QJsonObject{{QStringLiteral("files"), *files}, {QStringLiteral("preview"), *preview}});
				return;
			}
			auto *mig = new ui::MigrationDialog(m_studio, m_window);
			mig->setModal(false);
			mig->show();
			if (auto *folder = mig->findChild<QLineEdit *>(QStringLiteral("migrationFolder")))
				folder->setText(QDir::toNativeSeparators(fixture));
			if (auto *scan = mig->findChild<QPushButton *>(QStringLiteral("migrationScan")))
				scan->click();
			after(800, [this, files, preview, mig]() {
				files->append(shot(mig, QStringLiteral("dialog-migration")));
				mig->reject();
				mig->deleteLater();
				m_window->showPage(QStringLiteral("broadcast"));
				const bool previewLive = preview->value(QStringLiteral("stddevLuma")).toDouble() > 3.0;
				QJsonObject d{{QStringLiteral("files"), *files}, {QStringLiteral("preview"), *preview}};
				previewLive ? pass(QStringLiteral("%1 screenshot(s); preview region shows rendered content")
							   .arg(files->size()),
						   d)
					    : fail(QStringLiteral("Preview region in the screenshot is uniform (not rendered?)"), d);
			});
		});
	};
	(*next)(0);
}

void QaRunner::stepSceneCrud()
{
	BroadcastEngine *e = m_studio->engine();
	QString err;
	const int before = int(e->scenes().size());
	const QString a = e->createScene(QStringLiteral("QA scene"), &err);
	if (a.isEmpty()) {
		fail(QStringLiteral("createScene failed: ") + err);
		return;
	}
	const QString b = e->duplicateScene(a, QStringLiteral("QA scene copy"), &err);
	if (b.isEmpty()) {
		fail(QStringLiteral("duplicateScene failed: ") + err);
		return;
	}
	if (!e->renameSource(b, QStringLiteral("QA scene renamed"), &err)) {
		fail(QStringLiteral("rename failed: ") + err);
		return;
	}
	QString dupErr;
	const bool dupRefused = !e->renameSource(b, QStringLiteral("Main"), &dupErr);
	auto indexOf = [e](const QString &uuid) {
		const auto s = e->scenes();
		for (int i = 0; i < s.size(); ++i)
			if (s[i].uuid == uuid)
				return i;
		return -1;
	};
	auto nameOf = [e](const QString &uuid) {
		for (const SceneInfo &s : e->scenes())
			if (s.uuid == uuid)
				return s.name;
		return QString();
	};
	const int idx0 = indexOf(b);
	e->moveScene(b, -1);
	const int idx1 = indexOf(b);
	e->moveScene(b, +1);
	const int idx2 = indexOf(b);
	QJsonObject d{{QStringLiteral("scenesBefore"), before},
		      {QStringLiteral("afterCreate"), int(e->scenes().size())},
		      {QStringLiteral("renamedTo"), nameOf(b)},
		      {QStringLiteral("duplicateNameRefused"), dupRefused},
		      {QStringLiteral("duplicateNameError"), dupErr},
		      {QStringLiteral("orderIndices"), QJsonArray{idx0, idx1, idx2}}};
	const bool namesOk = nameOf(a) == QLatin1String("QA scene") && nameOf(b) == QLatin1String("QA scene renamed");
	const bool orderOk = idx0 >= 0 && idx1 != idx0 && idx2 == idx0;
	const bool removedB = e->removeScene(b, &err);
	const bool removedA = e->removeScene(a, &err);
	after(400, [this, e, before, d, namesOk, orderOk, removedA, removedB, dupRefused]() mutable {
		const int afterRemove = int(e->scenes().size());
		d[QStringLiteral("afterRemove")] = afterRemove;
		const bool ok = namesOk && orderOk && removedA && removedB && afterRemove == before && dupRefused;
		ok ? pass(QStringLiteral("create, duplicate, rename, reorder and delete changed engine state"), d)
		   : fail(QStringLiteral("scene CRUD mismatch"), d);
	});
}

void QaRunner::stepSceneSwitch()
{
	BroadcastEngine *e = m_studio->engine();
	const auto scenes = e->scenes();
	if (scenes.size() < 2) {
		fail(QStringLiteral("Needs at least two scenes"));
		return;
	}
	const QString from = e->currentSceneUuid();
	QString to;
	for (const SceneInfo &s : scenes)
		if (s.uuid != from && (to.isEmpty() || s.name == QLatin1String("Be right back")))
			to = s.uuid;
	auto changes = std::make_shared<int>(0);
	auto conn = std::make_shared<QMetaObject::Connection>(
		connect(e, &BroadcastEngine::currentSceneChanged, this, [changes](const QString &) { ++*changes; }));
	QElapsedTimer clock;
	clock.start();
	if (!e->setCurrentScene(to)) {
		disconnect(*conn);
		fail(QStringLiteral("setCurrentScene refused"));
		return;
	}
	// The switch must use the program transition (it animates), unless that
	// transition is a cut: the engine's own note would name it after a silent cut.
	const TransitionProbe probe = probeTransitionTo(to);
	const bool transitionOk = probe.output && (probe.id == QLatin1String("cut_transition") || probe.animating);
	waitFor([e, to]() { return e->currentSceneUuid() == to; }, 4000,
		[this, e, from, to, changes, conn, clock, probe, transitionOk](bool ok) {
			if (!ok) {
				disconnect(*conn);
				fail(QStringLiteral("Program scene did not change"));
				return;
			}
			const qint64 switchMs = clock.elapsed();
			after(700, [this, e, from, to, changes, conn, switchMs, probe, transitionOk]() {
				QJsonObject stats;
				const QString file = shot(m_window, QStringLiteral("scene-switched"), &stats);
				e->setCurrentScene(from);
				waitFor([e, from]() { return e->currentSceneUuid() == from; }, 4000,
					[this, changes, conn, switchMs, file, stats, probe, transitionOk](bool back) {
						disconnect(*conn);
						QJsonObject d{{QStringLiteral("changeSignals"), *changes},
							      {QStringLiteral("switchObservedMs"), switchMs},
							      {QStringLiteral("screenshot"), file},
							      {QStringLiteral("preview"), stats},
							      {QStringLiteral("outputTransition"), probe.id},
							      {QStringLiteral("animated"), probe.animating}};
						if (!transitionOk)
							return fail(QStringLiteral("The switch did not run the program transition "
										   "(\"%1\" did not animate)")
									    .arg(probe.name),
								    d);
						back && *changes >= 2
							? pass(QStringLiteral("Switched program scene and back"), d)
							: fail(QStringLiteral("Switch back failed or no change signals"), d);
					});
			});
		});
}

void QaRunner::stepVisibilityTransform()
{
	BroadcastEngine *e = m_studio->engine();
	const QString scene = mainSceneUuid();
	SceneItemInfo item;
	for (const SceneItemInfo &i : e->sceneItems(scene))
		if (i.name.startsWith(QLatin1String("Caption")))
			item = i;
	if (!item.id) {
		fail(QStringLiteral("No Caption item in the Main scene"));
		return;
	}
	auto find = [e, scene](int64_t id, int *index) {
		const auto items = e->sceneItems(scene);
		for (int i = 0; i < items.size(); ++i)
			if (items[i].id == id) {
				if (index)
					*index = i;
				return items[i];
			}
		return SceneItemInfo();
	};
	QJsonObject d;
	e->setItemVisible(scene, item.id, false);
	const bool hidden = !find(item.id, nullptr).visible;
	e->setItemVisible(scene, item.id, true);
	const bool shown = find(item.id, nullptr).visible;
	e->setItemLocked(scene, item.id, true);
	const bool locked = find(item.id, nullptr).locked;
	e->setItemLocked(scene, item.id, false);
	const bool unlocked = !find(item.id, nullptr).locked;
	d[QStringLiteral("visibility")] = hidden && shown;
	d[QStringLiteral("lock")] = locked && unlocked;

	ItemTransform orig;
	e->itemTransform(scene, item.id, &orig);
	ItemTransform t = orig;
	t.posX += 40;
	t.posY -= 20;
	t.rotation = 3;
	t.scaleX = orig.scaleX * 0.9;
	t.scaleY = orig.scaleY * 0.9;
	t.cropLeft = 6;
	e->setItemTransform(scene, item.id, t);
	ItemTransform r;
	e->itemTransform(scene, item.id, &r);
	const bool transformOk = std::abs(r.posX - t.posX) < 0.01 && std::abs(r.posY - t.posY) < 0.01 &&
				 std::abs(r.rotation - 3) < 0.01 && std::abs(r.scaleX - t.scaleX) < 0.001 &&
				 std::abs(r.scaleY - t.scaleY) < 0.001 && r.cropLeft == 6;
	d[QStringLiteral("transform")] = transformOk;
	d[QStringLiteral("readBack")] = QJsonObject{{QStringLiteral("posX"), r.posX},     {QStringLiteral("posY"), r.posY},
						    {QStringLiteral("rotation"), r.rotation}, {QStringLiteral("scaleX"), r.scaleX},
						    {QStringLiteral("cropLeft"), r.cropLeft}};

	int i0 = -1, i1 = -1, i2 = -1;
	find(item.id, &i0);
	e->moveItem(scene, item.id, -1);
	find(item.id, &i1);
	e->moveItem(scene, item.id, +1);
	find(item.id, &i2);
	const bool orderOk = i0 >= 0 && i1 != i0 && i2 == i0;
	d[QStringLiteral("orderIndices")] = QJsonArray{i0, i1, i2};

	after(500, [this, e, scene, item, orig, d, transformOk, orderOk, hidden, shown, locked, unlocked]() mutable {
		d[QStringLiteral("screenshot")] = shot(m_window, QStringLiteral("transform-applied"));
		e->setItemTransform(scene, item.id, orig);
		ItemTransform back;
		e->itemTransform(scene, item.id, &back);
		const bool restored = std::abs(back.posX - orig.posX) < 0.01 && back.cropLeft == orig.cropLeft;
		d[QStringLiteral("restored")] = restored;
		const bool ok = hidden && shown && locked && unlocked && transformOk && orderOk && restored;
		ok ? pass(QStringLiteral("Visibility, lock, transform, crop and order changed engine state"), d)
		   : fail(QStringLiteral("Item state mismatch"), d);
	});
}

void QaRunner::stepAudio()
{
	BroadcastEngine *e = m_studio->engine();
	AudioChannelInfo tone;
	for (const AudioChannelInfo &c : e->audioChannels())
		if (c.name.startsWith(QLatin1String("Test tone")))
			tone = c;
	if (tone.sourceUuid.isEmpty()) {
		fail(QStringLiteral("Test tone channel not found in the mixer"));
		return;
	}
	auto maxPeak = std::make_shared<float>(-INFINITY);
	auto sampler = new QTimer(this);
	connect(sampler, &QTimer::timeout, this, [e, tone, maxPeak]() {
		const AudioLevels l = e->audioLevels(tone.sourceUuid);
		for (int c = 0; c < std::min(l.channels, 2); ++c)
			*maxPeak = std::max(*maxPeak, l.peakDb[c]);
	});
	sampler->start(40);
	after(2500, [this, e, tone, maxPeak, sampler]() {
		sampler->stop();
		sampler->deleteLater();
		const float livePeak = *maxPeak;
		auto state = [e, &tone]() {
			for (const AudioChannelInfo &c : e->audioChannels())
				if (c.sourceUuid == tone.sourceUuid)
					return c;
			return AudioChannelInfo();
		};
		e->setMuted(tone.sourceUuid, true);
		const bool muted = state().muted;
		e->setVolumeDb(tone.sourceUuid, -12.0f);
		const float vol = state().volumeDb;
		const uint32_t origMixers = state().mixers;
		e->setMixers(tone.sourceUuid, 0x3);
		const uint32_t mixers = state().mixers;
		e->setMixers(tone.sourceUuid, origMixers);
		e->setVolumeDb(tone.sourceUuid, 0.0f);
		e->setMuted(tone.sourceUuid, false);
		const AudioChannelInfo restored = state();
		QJsonObject d{{QStringLiteral("channels"), int(e->audioChannels().size())},
			      {QStringLiteral("tonePeakDbfs"), std::isfinite(livePeak) ? double(livePeak) : -999.0},
			      {QStringLiteral("muteApplied"), muted},
			      {QStringLiteral("volumeDbRead"), double(vol)},
			      {QStringLiteral("mixersRead"), int(mixers)},
			      {QStringLiteral("restoredUnmuted"), !restored.muted},
			      {QStringLiteral("restoredVolumeDb"), double(restored.volumeDb)},
			      {QStringLiteral("monitoringRisk"), e->monitoringFeedbackRisk()}};
		// The test tone is generated at -20 dBFS (TestMedia ensureTone): the meter
		// must read it within 1 dB, not merely show something (QAL-9).
		const bool ok = std::isfinite(livePeak) && std::abs(livePeak + 20.0f) <= 1.0f && muted &&
				std::abs(vol + 12.0f) < 0.2f && mixers == 0x3 &&
				!restored.muted && std::abs(restored.volumeDb) < 0.2f;
		ok ? pass(QStringLiteral("Meter live (peak %1 dBFS); mute, volume and track routing applied")
				  .arg(double(livePeak), 0, 'f', 1),
			  d)
		   : fail(QStringLiteral("Audio state mismatch"), d);
	});
}

void QaRunner::stepSettings()
{
	ui::SettingsPage *sp = m_window->settingsPage();
	m_window->showPage(QStringLiteral("settings"));
	const VideoConfig orig = m_studio->settings().profile().video;
	QJsonObject d;
	QString err;
	sp->baseResolution()->setCurrentText(QStringLiteral("12x"));
	const bool badRejected = !sp->applyVideoFromForm(&err) && !err.isEmpty();
	d[QStringLiteral("invalidRejected")] = badRejected;
	d[QStringLiteral("invalidMessage")] = err;
	sp->loadFromProfile();

	sp->baseResolution()->setCurrentText(QStringLiteral("1280x720"));
	sp->outputResolution()->setCurrentText(QStringLiteral("1280x720"));
	sp->fps()->setCurrentIndex(sp->fps()->findData(QStringLiteral("30/1")));
	err.clear();
	const bool applied = sp->applyVideoFromForm(&err);
	const EngineStats s = m_studio->engine()->stats(m_studio->settings().profile().recording.directory);
	d[QStringLiteral("applied")] = applied;
	d[QStringLiteral("applyError")] = err;
	d[QStringLiteral("engineBase")] = QStringLiteral("%1x%2").arg(s.baseWidth).arg(s.baseHeight);
	d[QStringLiteral("profileFps")] = int(m_studio->settings().profile().video.fpsNum);
	const bool changed = applied && s.baseWidth == 1280 && s.baseHeight == 720 &&
			     m_studio->settings().profile().video.fpsNum == 30;
	after(1200, [this, sp, orig, d, badRejected, changed]() mutable {
		d[QStringLiteral("screenshot")] = shot(m_window, QStringLiteral("settings-720p30"));
		sp->baseResolution()->setCurrentText(QStringLiteral("%1x%2").arg(orig.baseWidth).arg(orig.baseHeight));
		sp->outputResolution()->setCurrentText(QStringLiteral("%1x%2").arg(orig.outputWidth).arg(orig.outputHeight));
		sp->fps()->setCurrentIndex(sp->fps()->findData(QStringLiteral("%1/%2").arg(orig.fpsNum).arg(orig.fpsDen)));
		QString err;
		const bool restored = sp->applyVideoFromForm(&err);
		const EngineStats s = m_studio->engine()->stats(QString());
		d[QStringLiteral("restoredBase")] = QStringLiteral("%1x%2").arg(s.baseWidth).arg(s.baseHeight);
		const bool ok = badRejected && changed && restored && s.baseWidth == orig.baseWidth;
		m_window->showPage(QStringLiteral("broadcast"));
		ok ? pass(QStringLiteral("Invalid input refused; video reset to 1280x720@30 and restored"), d)
		   : fail(QStringLiteral("Video settings mismatch"), d);
	});
}

void QaRunner::stepRecord()
{
	BroadcastEngine *e = m_studio->engine();
	ui::SettingsPage *sp = m_window->settingsPage();
	const QString dir = QDir(m_out).filePath(QStringLiteral("recordings"));
	QDir().mkpath(dir);
	sp->recordingFolder()->setText(QDir::toNativeSeparators(dir));
	sp->recordingFormat()->setCurrentIndex(sp->recordingFormat()->findData(QStringLiteral("hybrid_mp4")));
	QString err;
	if (!sp->saveOutputFromForm(&err)) {
		fail(QStringLiteral("Output settings not saved: ") + err);
		return;
	}
	const int seconds = std::clamp(m_script.value(QStringLiteral("recordSeconds")).toInt(8), 3, 60);
	m_window->showPage(QStringLiteral("broadcast"));
	ui::OutputBar *bar = m_window->broadcastPage()->outputBar();
	auto phases = std::make_shared<QStringList>();
	auto conn = std::make_shared<QMetaObject::Connection>(connect(
		e, &BroadcastEngine::recordingStatusChanged, this,
		[phases](const OutputStatus &s) { phases->append(phaseName(s.phase)); }));
	bar->toggleRecording();
	waitFor([e]() { return e->recordingStatus().phase == OutputPhase::Active ||
			       e->recordingStatus().phase == OutputPhase::Failed; },
		15000, [this, e, bar, seconds, phases, conn](bool) {
			const OutputStatus st = e->recordingStatus();
			if (st.phase != OutputPhase::Active) {
				disconnect(*conn);
				fail(QStringLiteral("Recording did not start: ") + st.lastError,
				     QJsonObject{{QStringLiteral("phases"), QJsonArray::fromStringList(*phases)}});
				return;
			}
			const QString main = mainSceneUuid();
			after(seconds * 400, [this, e, main]() {
				for (const SceneInfo &s : e->scenes())
					if (s.uuid != main)
						e->setCurrentScene(s.uuid);
			});
			auto mid = std::make_shared<QJsonObject>();
			after(seconds * 400 + 900, [this, mid]() {
				QJsonObject stats;
				(*mid)[QStringLiteral("screenshot")] = shot(m_window, QStringLiteral("recording-active"), &stats);
				(*mid)[QStringLiteral("preview")] = stats;
			});
			after(seconds * 700, [e, main]() { e->setCurrentScene(main); });
			after(seconds * 1000, [this, e, bar, phases, conn, mid]() {
				const OutputStatus active = e->recordingStatus();
				bar->toggleRecording();
				waitFor([e]() { return e->recordingStatus().phase == OutputPhase::Inactive ||
						       e->recordingStatus().phase == OutputPhase::Failed; },
					30000, [this, e, active, phases, conn, mid](bool) {
						disconnect(*conn);
						const OutputStatus st = e->recordingStatus();
						const QFileInfo fi(st.path);
						QJsonObject d = *mid;
						d[QStringLiteral("phases")] = QJsonArray::fromStringList(*phases);
						d[QStringLiteral("path")] = QDir::toNativeSeparators(st.path);
						d[QStringLiteral("bytes")] = fi.exists() ? fi.size() : -1;
						d[QStringLiteral("encoder")] = active.encoderName;
						d[QStringLiteral("elapsedMs")] = active.elapsedMs;
						d[QStringLiteral("totalFrames")] = int(active.totalFrames);
						d[QStringLiteral("droppedFrames")] = int(active.droppedFrames);
						d[QStringLiteral("notice")] = m_window->lastNotice();
						writeText(QDir(m_out).filePath(QStringLiteral("last-recording.txt")),
							  QDir::toNativeSeparators(st.path).toUtf8());
						// Frames the recording dropped: at most 1 % of those it wrote.
						const bool framesOk = active.totalFrames > 0 &&
								      qint64(active.droppedFrames) * 100 <= qint64(active.totalFrames);
						const bool ok = st.phase == OutputPhase::Inactive && fi.exists() && fi.size() > 0;
						if (ok && !framesOk)
							return fail(QStringLiteral("Recording dropped %1 of %2 frames (more than 1 %)")
									    .arg(active.droppedFrames)
									    .arg(active.totalFrames),
								    d);
						ok ? pass(QStringLiteral("Recorded %1 (%2)")
								  .arg(fi.fileName(), ui::formatBytes(quint64(fi.size()))),
							  d)
						   : fail(QStringLiteral("Recording did not finish cleanly: ") + st.lastError, d);
					});
			});
		});
}

void QaRunner::stepErrorPath()
{
	BroadcastEngine *e = m_studio->engine();
	const QString blocker = QDir(m_out).filePath(QStringLiteral("not-a-folder"));
	writeText(blocker, "This file stands where a folder is expected.\n");
	ProfileConfig p = m_studio->settings().profile();
	const QString origDir = p.recording.directory;
	p.recording.directory = blocker + QStringLiteral("/recordings");
	m_studio->updateProfile(p);
	m_window->showPage(QStringLiteral("broadcast"));
	m_window->broadcastPage()->outputBar()->toggleRecording();
	after(700, [this, e, origDir]() {
		const OutputStatus st = e->recordingStatus();
		QJsonObject d{{QStringLiteral("phase"), phaseName(st.phase)},
			      {QStringLiteral("error"), st.lastError},
			      {QStringLiteral("notice"), m_window->lastNotice()},
			      {QStringLiteral("outputsActive"), e->outputsActive()}};
		d[QStringLiteral("screenshot")] = shot(m_window, QStringLiteral("error-path"));
		const bool refused = st.phase == OutputPhase::Failed && !st.lastError.isEmpty() && !e->outputsActive() &&
				     m_window->lastNotice().contains(st.lastError.left(20));
		ProfileConfig p = m_studio->settings().profile();
		p.recording.directory = origDir;
		m_studio->updateProfile(p);
		if (!refused) {
			fail(QStringLiteral("Invalid folder was not refused with a visible error"), d);
			return;
		}
		// Recovery: the next recording works without a restart.
		m_window->broadcastPage()->outputBar()->toggleRecording();
		waitFor([e]() { return e->recordingStatus().phase == OutputPhase::Active ||
				       e->recordingStatus().phase == OutputPhase::Failed; },
			15000, [this, e, d](bool) mutable {
				if (e->recordingStatus().phase != OutputPhase::Active) {
					d[QStringLiteral("recoveryError")] = e->recordingStatus().lastError;
					fail(QStringLiteral("Recording did not recover after the error"), d);
					return;
				}
				after(1500, [this, e, d]() mutable {
					m_window->broadcastPage()->outputBar()->toggleRecording();
					waitFor([e]() { return e->recordingStatus().phase == OutputPhase::Inactive; }, 30000,
						[this, e, d](bool ok) mutable {
							d[QStringLiteral("recoveryFile")] =
								QDir::toNativeSeparators(e->recordingStatus().path);
							ok ? pass(QStringLiteral("Invalid folder refused with a visible error; "
										 "next recording succeeded"),
								  d)
							   : fail(QStringLiteral("Recovery recording did not stop"), d);
						});
				});
			});
	});
}

// "Scene: item, item | Scene: ..." with source uuids, so a collection that
// comes back renamed ("Background 2"), emptied or re-identified is caught.
static QString collectionFingerprint(BroadcastEngine *e)
{
	QStringList parts;
	for (const SceneInfo &sc : e->scenes()) {
		QStringList items;
		for (const SceneItemInfo &it : e->sceneItems(sc.uuid))
			items << QStringLiteral("%1#%2").arg(it.name, it.sourceUuid);
		parts << QStringLiteral("%1#%2: %3").arg(sc.name, sc.uuid, items.join(QStringLiteral(", ")));
	}
	return parts.join(QStringLiteral(" | "));
}

static int savedSourceCount(const QString &file)
{
	QFile f(file);
	if (!f.open(QIODevice::ReadOnly))
		return -1;
	return int(QJsonDocument::fromJson(f.readAll()).object().value(QStringLiteral("sources")).toArray().size());
}

void QaRunner::stepMigration()
{
	const QString fixture = m_script.value(QStringLiteral("fixture")).toString();
	if (fixture.isEmpty() || !QFileInfo(fixture).isDir()) {
		skip(QStringLiteral("No fixture folder in the script"));
		return;
	}
	BroadcastEngine *e = m_studio->engine();
	const auto before = hashTree(fixture);
	const QStringList ids = e->registeredTypeIds();
	const migration::DiscoveryReport report = migration::discover(fixture, QSet<QString>(ids.begin(), ids.end()));
	const QByteArray text = report.toText().toUtf8();
	const QByteArray json = QJsonDocument(report.toJson()).toJson();
	writeText(QDir(m_out).filePath(QStringLiteral("migration-report.txt")), text);
	writeText(QDir(m_out).filePath(QStringLiteral("migration-report.json")), json);
	const bool leaked = text.contains(kFixtureSecretMarker) || json.contains(kFixtureSecretMarker);

	QJsonObject d{{QStringLiteral("found"), report.found},
		      {QStringLiteral("collections"), int(report.collections.size())},
		      {QStringLiteral("profiles"), int(report.profiles.size())},
		      {QStringLiteral("secretMarkerInReport"), leaked}};
	const migration::CollectionReport *col = nullptr;
	int missing = 0, unsupported = 0;
	for (const auto &c : report.collections) {
		missing += int(c.missingFiles.size());
		unsupported += int(c.unsupportedTypes.size());
		if (c.parsed && !col)
			col = &c;
	}
	d[QStringLiteral("missingFiles")] = missing;
	d[QStringLiteral("unsupportedTypes")] = unsupported;
	if (!report.found || !col || leaked) {
		fail(QStringLiteral("Discovery failed or leaked the fixture secret"), d);
		return;
	}

	const QString target = QStringLiteral("QA import %1").arg(QDateTime::currentDateTime().toString(QStringLiteral("HHmmss")));
	migration::ImportRecord rec;
	QString err;
	if (!migration::importCollection(*col, target, &rec, &err)) {
		d[QStringLiteral("importError")] = err;
		fail(QStringLiteral("Import failed"), d);
		return;
	}
	d[QStringLiteral("importedAs")] = rec.collectionName;
	d[QStringLiteral("sourceHashUnchanged")] = rec.sourceSha256 == migration::sha256File(col->file);
	d[QStringLiteral("heldWebPages")] = rec.heldWebPages;

	// Open the copy in the engine, save it, and check unsupported data survived.
	const QString previous = m_studio->activeCollection();
	m_studio->saveCollectionNow();
	const QString fingerprintBefore = collectionFingerprint(e);
	const int sourcesBefore = savedSourceCount(m_studio->collectionPath(previous));
	const bool opened = m_studio->openCollection(rec.collectionName, &err);
	d[QStringLiteral("opened")] = opened;
	d[QStringLiteral("openError")] = err;
	d[QStringLiteral("scenesLoaded")] = int(e->scenes().size());
	d[QStringLiteral("missingAssetsReported")] = int(e->missingAssets().size());
	int keptSources = 0, keptItems = 0, keptFilters = 0;
	for (const PreservedData &k : e->preservedData()) {
		keptSources += k.kind == PreservedData::Kind::Source;
		keptItems += k.kind == PreservedData::Kind::SceneItem;
		keptFilters += k.kind == PreservedData::Kind::Filter;
	}
	// The imported overlay must be held (blank) until it is explicitly allowed.
	bool heldBlank = false, allowedRestores = false;
	{
		const auto held = m_studio->heldWebPages();
		d[QStringLiteral("heldAfterOpen")] = int(held.size());
		for (const auto &h : held) {
			const QJsonObject before =
				QJsonDocument::fromJson(e->sourceSettingsJson(h.uuid).toUtf8()).object();
			heldBlank = before.value(QStringLiteral("url")).toString() == QLatin1String("about:blank") &&
				    h.host == QLatin1String("example.invalid");
			QString aerr;
			if (m_studio->allowHeldWebPage(h.uuid, &aerr)) {
				const QJsonObject after =
					QJsonDocument::fromJson(e->sourceSettingsJson(h.uuid).toUtf8()).object();
				allowedRestores = after.value(QStringLiteral("url")).toString().startsWith(
							  QLatin1String("https://example.invalid/")) &&
						  !m_studio->isHeldWebPage(h.uuid);
			}
			break;
		}
	}
	d[QStringLiteral("heldPageBlank")] = heldBlank;
	d[QStringLiteral("allowRestoresUrl")] = allowedRestores;
	d[QStringLiteral("keptSources")] = keptSources;
	d[QStringLiteral("keptItems")] = keptItems;
	d[QStringLiteral("keptFilters")] = keptFilters;
	err.clear();
	const bool savedOk = m_studio->saveCollectionNow(&err);
	d[QStringLiteral("saveOk")] = savedOk;
	d[QStringLiteral("saveError")] = err;
	QJsonObject savedRoot;
	{
		QFile saved(m_studio->collectionPath(rec.collectionName));
		if (saved.open(QIODevice::ReadOnly))
			savedRoot = QJsonDocument::fromJson(saved.readAll()).object();
	} // closed before the collection is switched and rolled back
	// Unsupported sources present, their scene items back in "Intro", and the
	// VST filter back on the microphone.
	QSet<QString> savedTypes;
	QStringList introItems;
	for (const QJsonValue &v : savedRoot.value(QStringLiteral("sources")).toArray()) {
		const QJsonObject o = v.toObject();
		savedTypes.insert(o.value(QStringLiteral("versioned_id")).toString(o.value(QStringLiteral("id")).toString()));
		if (o.value(QStringLiteral("name")).toString() == QLatin1String("Intro"))
			for (const QJsonValue &it : o.value(QStringLiteral("settings")).toObject().value(QStringLiteral("items")).toArray())
				introItems << it.toObject().value(QStringLiteral("name")).toString();
	}
	QStringList gameplayItems, lowerThirdFilters;
	for (const QJsonValue &v : savedRoot.value(QStringLiteral("sources")).toArray()) {
		const QJsonObject o = v.toObject();
		if (o.value(QStringLiteral("name")).toString() == QLatin1String("Gameplay"))
			for (const QJsonValue &it : o.value(QStringLiteral("settings")).toObject().value(QStringLiteral("items")).toArray())
				gameplayItems << it.toObject().value(QStringLiteral("name")).toString();
		if (o.value(QStringLiteral("name")).toString() == QLatin1String("Fixture lower third"))
			for (const QJsonValue &f : o.value(QStringLiteral("filters")).toArray())
				lowerThirdFilters << f.toObject().value(QStringLiteral("versioned_id")).toString();
	}
	bool groupKept = false;
	for (const QJsonValue &v : savedRoot.value(QStringLiteral("groups")).toArray())
		groupKept = groupKept || v.toObject().value(QStringLiteral("name")).toString() == QLatin1String("Fixture group");
	d[QStringLiteral("nestedSceneKept")] = gameplayItems.contains(QStringLiteral("Intro"));
	d[QStringLiteral("groupKept")] = groupKept;
	d[QStringLiteral("unknownFilterInGroupKept")] = lowerThirdFilters.contains(QStringLiteral("spindle_fixture_unknown_filter"));
	QStringList micFilters;
	for (const QJsonValue &f : savedRoot.value(QStringLiteral("AuxAudioDevice1")).toObject().value(QStringLiteral("filters")).toArray())
		micFilters << f.toObject().value(QStringLiteral("versioned_id")).toString();
	bool preserved = savedOk;
	for (const auto &c : report.collections)
		if (c.file == col->file)
			for (const QString &t : c.unsupportedTypes)
				preserved = preserved && savedTypes.contains(t);
	preserved = preserved && introItems.contains(QStringLiteral("Fixture overlay")) &&
		    introItems.contains(QStringLiteral("Fixture plugin widget")) && micFilters.contains(QStringLiteral("vst_filter"));
	d[QStringLiteral("introItemsAfterSave")] = QJsonArray::fromStringList(introItems);
	d[QStringLiteral("micFiltersAfterSave")] = QJsonArray::fromStringList(micFilters);
	d[QStringLiteral("unsupportedPreservedAfterSave")] = preserved;
	// Switching back must give the same collection: same names, same uuids,
	// and a save afterwards must still contain every source.
	err.clear();
	const bool reopened = m_studio->openCollection(previous, &err);
	const QString fingerprintAfter = collectionFingerprint(e);
	err.clear();
	const bool resaved = m_studio->saveCollectionNow(&err);
	const int sourcesAfter = savedSourceCount(m_studio->collectionPath(previous));
	const bool roundTrip = reopened && resaved && fingerprintAfter == fingerprintBefore &&
			       sourcesBefore > 0 && sourcesAfter == sourcesBefore;
	d[QStringLiteral("switchBackOk")] = reopened;
	d[QStringLiteral("switchBackIdentical")] = fingerprintAfter == fingerprintBefore;
	d[QStringLiteral("savedSourcesBefore")] = sourcesBefore;
	d[QStringLiteral("savedSourcesAfter")] = sourcesAfter;
	if (fingerprintAfter != fingerprintBefore) {
		d[QStringLiteral("fingerprintBefore")] = fingerprintBefore;
		d[QStringLiteral("fingerprintAfter")] = fingerprintAfter;
	}

	QString rbErr;
	const bool rolledBack = migration::rollbackImport(rec.manifestPath, m_studio->activeCollection(), &rbErr);
	d[QStringLiteral("rolledBack")] = rolledBack;
	d[QStringLiteral("rollbackError")] = rbErr;
	d[QStringLiteral("importedFileGone")] = !QFileInfo::exists(m_studio->collectionPath(rec.collectionName));
	bool historyOk = false;
	for (const auto &h : migration::importHistory())
		if (h.id == rec.id)
			historyOk = h.rolledBack;
	d[QStringLiteral("historyMarked")] = historyOk;
	const bool fixtureUnchanged = hashTree(fixture) == before;
	d[QStringLiteral("fixtureUnchanged")] = fixtureUnchanged;

	log::flush();
	const bool secretInLog = QFile::exists(log::currentLogFile()) && [&]() {
		QFile f(log::currentLogFile());
		return f.open(QIODevice::ReadOnly) && f.readAll().contains(kFixtureSecretMarker);
	}();
	d[QStringLiteral("fixtureSecretInLog")] = secretInLog;
	const bool ok = opened && preserved && roundTrip && rolledBack && historyOk && fixtureUnchanged &&
			d.value(QStringLiteral("importedFileGone")).toBool() && missing > 0 && unsupported > 0 &&
			rec.heldWebPages == 1 && heldBlank && allowedRestores && !secretInLog &&
			d.value(QStringLiteral("nestedSceneKept")).toBool() && groupKept &&
			d.value(QStringLiteral("unknownFilterInGroupKept")).toBool();
	ok ? pass(QStringLiteral("Discovered, imported a copy (remote page held for review), loaded it, preserved nested "
				 "scenes, groups and unknown data, A→B→A identical, rolled back"),
		  d)
	   : fail(QStringLiteral("Migration round trip mismatch"), d);
}

void QaRunner::stepPerfSample()
{
	BroadcastEngine *e = m_studio->engine();
	const QString dir = m_studio->settings().profile().recording.directory;
	auto samples = std::make_shared<QJsonArray>();
	auto first = std::make_shared<EngineStats>(e->stats(dir));
	auto timer = new QTimer(this);
	connect(timer, &QTimer::timeout, this, [e, dir, samples]() {
		const EngineStats s = e->stats(dir);
		samples->append(QJsonObject{{QStringLiteral("fps"), std::round(s.activeFps * 100) / 100},
					    {QStringLiteral("renderMs"), std::round(s.avgRenderMs * 1000) / 1000},
					    {QStringLiteral("cpu"), std::round(s.cpuPercent * 10) / 10},
					    {QStringLiteral("rssMB"), double(s.residentBytes / (1024 * 1024))}});
	});
	timer->start(1000);
	const int seconds = std::clamp(m_script.value(QStringLiteral("perfSeconds")).toInt(10), 3, 120);
	after(seconds * 1000 + 100, [this, e, dir, samples, first, timer]() {
		timer->stop();
		timer->deleteLater();
		const EngineStats last = e->stats(dir);
		double fpsMin = 1e9, renderMax = 0, cpuSum = 0;
		for (const QJsonValue &v : *samples) {
			fpsMin = std::min(fpsMin, v[QStringLiteral("fps")].toDouble());
			renderMax = std::max(renderMax, v[QStringLiteral("renderMs")].toDouble());
			cpuSum += v[QStringLiteral("cpu")].toDouble();
		}
		QJsonObject d{{QStringLiteral("samples"), *samples},
			      {QStringLiteral("targetFps"), last.targetFps},
			      {QStringLiteral("fpsMin"), fpsMin},
			      {QStringLiteral("renderMsMax"), renderMax},
			      {QStringLiteral("cpuAvg"), samples->isEmpty() ? 0.0 : cpuSum / samples->size()},
			      {QStringLiteral("laggedFrames"), int(last.renderLagged - first->renderLagged)},
			      {QStringLiteral("renderedFrames"), int(last.renderTotal - first->renderTotal)},
			      {QStringLiteral("lowImpact"), m_studio->settings().workspace.lowImpactMode}};
		// Frames rendered late: at most 1 % of those rendered.
		const qint64 lagged = qint64(last.renderLagged) - qint64(first->renderLagged);
		const qint64 rendered = qint64(last.renderTotal) - qint64(first->renderTotal);
		if (!samples->isEmpty() && fpsMin >= last.targetFps * 0.95 && (rendered <= 0 || lagged * 100 > rendered))
			return fail(QStringLiteral("%1 of %2 frames rendered late (more than 1 %)").arg(lagged).arg(rendered), d);
		const bool ok = !samples->isEmpty() && fpsMin >= last.targetFps * 0.95;
		ok ? pass(QStringLiteral("Idle preview held %1 fps (min %2), render max %3 ms")
				  .arg(last.targetFps)
				  .arg(fpsMin)
				  .arg(renderMax),
			  d)
		   : fail(QStringLiteral("Frame rate fell below 95% of target"), d);
	});
}

void QaRunner::stepPersistWrite()
{
	BroadcastEngine *e = m_studio->engine();
	QString err;
	QString brb;
	for (const SceneInfo &s : e->scenes())
		if (s.name == QLatin1String("Be right back"))
			brb = s.uuid;
	if (brb.isEmpty() || !e->renameSource(brb, QStringLiteral("Be right back (QA persist)"), &err)) {
		fail(QStringLiteral("Could not rename the break scene: ") + err);
		return;
	}
	const QString main = mainSceneUuid();
	int64_t caption = 0;
	for (const SceneItemInfo &i : e->sceneItems(main))
		if (i.name == QLatin1String("Caption"))
			caption = i.id;
	ItemTransform t;
	e->itemTransform(main, caption, &t);
	t.posX = 123;
	e->setItemTransform(main, caption, t);
	ProfileConfig p = m_studio->settings().profile();
	p.transition.durationMs = 450;
	m_studio->updateProfile(p);
	m_window->sidebar()->setExpanded(false);
	m_studio->saveCollectionNow(&err);
	m_studio->saveSettings();
	const QJsonObject expect{{QStringLiteral("scene"), QStringLiteral("Be right back (QA persist)")},
				 {QStringLiteral("captionPosX"), 123},
				 {QStringLiteral("transitionMs"), 450},
				 {QStringLiteral("sidebarExpanded"), false},
				 {QStringLiteral("collection"), m_studio->activeCollection()}};
	writeText(QDir(m_out).filePath(QStringLiteral("persist-expect.json")), QJsonDocument(expect).toJson());
	pass(QStringLiteral("Wrote persistence markers; they are checked after a restart"), expect);
}

void QaRunner::stepPersistVerify()
{
	QFile f(QDir(m_out).filePath(QStringLiteral("persist-expect.json")));
	if (!f.open(QIODevice::ReadOnly)) {
		fail(QStringLiteral("persist-expect.json not found (run persist-write first)"));
		return;
	}
	const QJsonObject expect = QJsonDocument::fromJson(f.readAll()).object();
	BroadcastEngine *e = m_studio->engine();
	QString brb;
	for (const SceneInfo &s : e->scenes())
		if (s.name == expect.value(QStringLiteral("scene")).toString())
			brb = s.uuid;
	const QString main = mainSceneUuid();
	double posX = -1;
	int64_t caption = 0;
	for (const SceneItemInfo &i : e->sceneItems(main))
		if (i.name == QLatin1String("Caption")) {
			caption = i.id;
			ItemTransform t;
			e->itemTransform(main, i.id, &t);
			posX = t.posX;
		}
	QJsonObject d{{QStringLiteral("sceneFound"), !brb.isEmpty()},
		      {QStringLiteral("captionPosX"), posX},
		      {QStringLiteral("transitionMs"), m_studio->settings().profile().transition.durationMs},
		      {QStringLiteral("sidebarExpanded"), m_window->sidebar()->expanded()},
		      {QStringLiteral("collection"), m_studio->activeCollection()}};
	const bool ok = !brb.isEmpty() && std::abs(posX - 123) < 0.01 &&
			m_studio->settings().profile().transition.durationMs == 450 && !m_window->sidebar()->expanded() &&
			m_studio->activeCollection() == expect.value(QStringLiteral("collection")).toString();
	// Restore the defaults so later runs start from the same state.
	QString err;
	if (!brb.isEmpty())
		e->renameSource(brb, QStringLiteral("Be right back"), &err);
	if (caption) {
		ItemTransform t;
		e->itemTransform(main, caption, &t);
		t.posX = 64;
		e->setItemTransform(main, caption, t);
	}
	ProfileConfig p = m_studio->settings().profile();
	p.transition.durationMs = 300;
	m_studio->updateProfile(p);
	m_window->sidebar()->setExpanded(true);
	ok ? pass(QStringLiteral("Scene, transform, transition and workspace values survived a restart"), d)
	   : fail(QStringLiteral("Persisted values differ after restart"), d);
}

void QaRunner::finishAll()
{
	m_watchdog.stop();
	int passed = 0, skipped = 0;
	QStringList lines;
	lines << QStringLiteral("Spindle Studio QA — tag %1 — %2").arg(m_tag, QDateTime::currentDateTime().toString(Qt::ISODate));
	for (const QJsonValue &v : m_results) {
		const QJsonObject o = v.toObject();
		const QString status = o.value(QStringLiteral("status")).toString();
		passed += status == QLatin1String("pass");
		skipped += status == QLatin1String("skip");
		lines << QStringLiteral("[%1] %2 (%3 ms): %4")
				 .arg(status.toUpper(), o.value(QStringLiteral("step")).toString())
				 .arg(o.value(QStringLiteral("ms")).toInteger())
				 .arg(o.value(QStringLiteral("detail")).toString());
	}
	lines << QStringLiteral("passed %1, failed %2, skipped %3, total %4 ms")
			 .arg(passed)
			 .arg(m_failures)
			 .arg(skipped)
			 .arg(m_total.elapsed());
	QJsonObject root{{QStringLiteral("tag"), m_tag},
			 {QStringLiteral("app"), QStringLiteral("%1 %2 (%3)").arg(QLatin1String(build::kAppName),
										  QLatin1String(build::kVersion),
										  QLatin1String(build::kGitHash))},
			 {QStringLiteral("when"), QDateTime::currentDateTime().toString(Qt::ISODate)},
			 {QStringLiteral("results"), m_results},
			 {QStringLiteral("passed"), passed},
			 {QStringLiteral("failed"), m_failures},
			 {QStringLiteral("skipped"), skipped},
			 {QStringLiteral("totalMs"), qint64(m_total.elapsed())},
			 {QStringLiteral("log"), QDir::toNativeSeparators(log::currentLogFile())}};
	writeText(QDir(m_out).filePath(m_tag + QStringLiteral("-results.json")), QJsonDocument(root).toJson());
	writeText(QDir(m_out).filePath(m_tag + QStringLiteral("-results.txt")), lines.join(QLatin1Char('\n')).toUtf8() + '\n');
	m_exitCode = m_failures ? 1 : 0;
	log::info("[qa] finished: %d passed, %d failed, %d skipped", passed, m_failures, skipped);
	QTimer::singleShot(300, qApp, &QCoreApplication::quit);
}

} // namespace spindle::qa

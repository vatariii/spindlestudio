// SPDX-License-Identifier: GPL-2.0-or-later
//
// Stage 3 QA for the Liquid Glass chat overlay. Uses the owner's overlay
// folder read-only (given by the QA script; skipped when absent), makes the
// private copy inside the QA config folder, renders marked test chat in a
// real browser source on the program preview and in the private preview,
// and checks the imported-overlay handling with an inert stand-in page (the
// owner's original page would connect to Twitch by itself, so it is never
// loaded here). Studio makes no request in this step; like any chat overlay,
// the page shows the test emote from Twitch's public emote CDN (the only
// image hosts its policy allows).
#include "qa/QaRunner.hpp"

#include "app/Studio.hpp"
#include "engine/BroadcastEngine.hpp"
#include "events/EventBus.hpp"
#include "events/TestEvents.hpp"
#include "overlay/LiquidGlassOverlay.hpp"
#include "ui/MainWindow.hpp"
#include "ui/chat/OverlayPanel.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>

#include <cmath>
#include <functional>
#include <memory>

namespace spindle::qa {

namespace {

struct Steps : std::enable_shared_from_this<Steps> {
	QVector<std::function<void(std::function<void()>)>> list;
	std::function<void()> done;
	int index = 0;
	void then(std::function<void(std::function<void()>)> s) { list.append(std::move(s)); }
	void run()
	{
		if (index >= list.size()) {
			if (done)
				done();
			return;
		}
		auto s = list.at(index++);
		auto self = shared_from_this();
		s([self]() { QTimer::singleShot(0, [self]() { self->run(); }); });
	}
};

// Share of sampled pixels that differ clearly between two captures.
double changedFraction(const QImage &a, const QImage &b, const QRect &region)
{
	if (a.isNull() || b.isNull() || a.size() != b.size())
		return -1;
	const QRect r = region.intersected(a.rect());
	int changed = 0, n = 0;
	for (int y = r.top(); y <= r.bottom(); y += 2)
		for (int x = r.left(); x <= r.right(); x += 2) {
			const QRgb pa = a.pixel(x, y), pb = b.pixel(x, y);
			if (qAbs(qRed(pa) - qRed(pb)) > 28 || qAbs(qGreen(pa) - qGreen(pb)) > 28 ||
			    qAbs(qBlue(pa) - qBlue(pb)) > 28)
				++changed;
			++n;
		}
	return n ? double(changed) / n : -1;
}

QRect lowerLeft(const QImage &img)
{
	return QRect(0, img.height() / 5, img.width() * 45 / 100, img.height() * 4 / 5);
}

double round4(double v)
{
	return std::round(v * 10000) / 10000;
}

QJsonObject parse(const QString &json)
{
	return QJsonDocument::fromJson(json.toUtf8()).object();
}

} // namespace

void QaRunner::stepOverlay()
{
	m_watchdog.start(150000);
	overlay::LiquidGlassOverlay *ov = overlay::LiquidGlassOverlay::instance();
	events::EventBus *bus = events::EventBus::instance();
	engine::BroadcastEngine *eng = m_studio->engine();
	if (!ov || !bus || !eng)
		return fail(QStringLiteral("overlay service, bus or engine missing"));
	const QString source = m_script.value(QStringLiteral("lgmSource")).toString();
	if (source.isEmpty() || !QFileInfo(QDir(source).filePath(QStringLiteral("script.js"))).isFile())
		return skip(QStringLiteral("The owner's Liquid Glass folder was not given to this QA run."));

	auto d = std::make_shared<QJsonObject>();
	auto problems = std::make_shared<QStringList>();
	auto expect = [problems](bool ok, const QString &what) {
		if (!ok)
			problems->append(what);
		return ok;
	};

	// --- the copy ------------------------------------------------------------------
	const overlay::LgSourceCheck before = overlay::LiquidGlassOverlay::checkFolder(source);
	if (!before.ok)
		return fail(QStringLiteral("owner's overlay folder refused: %1").arg(before.problem));
	(*d)[QStringLiteral("version")] = before.version;
	// The copy is made on a worker thread; the rest of the step follows it.
	const qint64 setUpCalled = overlay::LiquidGlassOverlay::qaClockNs();
	ov->setUp(source, this, [=](bool setUpOk, const QString &setUpError) {
		QString error;
		if (!setUpOk)
			return fail(QStringLiteral("set up failed: %1").arg(setUpError));
		const overlay::LgSourceCheck afterCopy = overlay::LiquidGlassOverlay::checkFolder(source);
		expect(afterCopy.hash == before.hash, QStringLiteral("owner's folder changed during the copy"));
		(*d)[QStringLiteral("ownerFolderUnchanged")] = afterCopy.hash == before.hash;

		QDir copy(overlay::LiquidGlassOverlay::copyDir());
		QStringList files = copy.entryList(QDir::Files, QDir::Name);
		for (const QString &f : QDir(copy.filePath(QStringLiteral("fonts"))).entryList(QDir::Files, QDir::Name))
			files << QStringLiteral("fonts/") + f;
		(*d)[QStringLiteral("copyFiles")] = QJsonArray::fromStringList(files);
		expect(!files.contains(QStringLiteral("twitch-auth.js")), QStringLiteral("twitch-auth.js was copied"));
		expect(!copy.exists(QStringLiteral("dev")) && !copy.exists(QStringLiteral("tools")),
		       QStringLiteral("dev/ or tools/ was copied"));
		QString page;
		{
			QFile f(overlay::LiquidGlassOverlay::pagePath());
			if (f.open(QIODevice::ReadOnly))
				page = QString::fromUtf8(f.readAll());
		}
		const qsizetype iConfig = page.indexOf(QStringLiteral("src=\"config.js\""));
		const qsizetype iLook = page.indexOf(QStringLiteral("src=\"studio-config.js\""));
		const qsizetype iGuard = page.indexOf(QStringLiteral("src=\"studio-guard.js\""));
		const qsizetype iScript = page.indexOf(QStringLiteral("src=\"script.js\""));
		const qsizetype iBridge = page.indexOf(QStringLiteral("src=\"studio-bridge.js\""));
		const bool order = iConfig >= 0 && iConfig < iLook && iLook < iGuard && iGuard < iScript && iScript < iBridge;
		const bool csp = page.contains(QStringLiteral("connect-src 'none'"));
		const bool noToken = !page.contains(QStringLiteral("twitch-auth"));
		(*d)[QStringLiteral("pageScriptOrder")] = order;
		(*d)[QStringLiteral("pageCspNoConnections")] = csp;
		(*d)[QStringLiteral("pageWithoutTokenScript")] = noToken;
		expect(order && csp && noToken, QStringLiteral("generated page is not as expected"));

		// --- payloads ------------------------------------------------------------------
		{
			QJsonObject p;
			auto make = [](const QString &kind) {
				events::BusEvent ev;
				ev.origin = events::Origin::Test;
				ev.at = QDateTime::currentDateTimeUtc();
				ev.twitch = events::makeTestEvent(kind);
				ev.kind = events::kindOf(ev.twitch);
				return ev;
			};
			const QJsonObject emote = ov->payloadFor(make(QStringLiteral("chat-emote")));
			const QString emoteText = emote.value(QStringLiteral("text")).toString();
			const QJsonArray ranges = emote.value(QStringLiteral("emotes")).toArray();
			const int kappa = int(emoteText.left(emoteText.indexOf(QStringLiteral("Kappa"))).toUcs4().size());
			const bool emoteOk = ranges.size() == 1 &&
					     ranges.at(0).toObject().value(QStringLiteral("start")).toInt() == kappa &&
					     ranges.at(0).toObject().value(QStringLiteral("end")).toInt() == kappa + 4 &&
					     ranges.at(0).toObject().value(QStringLiteral("url")).toString().startsWith(
						     QStringLiteral("https://static-cdn.jtvnw.net/"));
			p[QStringLiteral("emoteRange")] = emoteOk;

			// Code points, not UTF-16 units: an emoji before the emote.
			events::BusEvent ev = make(QStringLiteral("chat"));
			twitch::ChatFragment t;
			t.text = QString::fromUtf8("\xF0\x9F\x98\x80 hi ");
			twitch::ChatFragment e;
			e.kind = twitch::ChatFragment::Kind::Emote;
			e.text = QStringLiteral("Kappa");
			e.emoteId = QStringLiteral("25");
			ev.twitch.fragments = {t, e};
			const QJsonArray r2 = ov->payloadFor(ev).value(QStringLiteral("emotes")).toArray();
			const bool cpOk = r2.size() == 1 && r2.at(0).toObject().value(QStringLiteral("start")).toInt() == 5;
			p[QStringLiteral("emoteAfterEmojiCodePoints")] = cpOk;

			const QJsonObject longMsg = ov->payloadFor(make(QStringLiteral("chat-long")));
			const bool markupData = longMsg.value(QStringLiteral("text")).toString().contains(QStringLiteral("<script>"));
			p[QStringLiteral("markupStaysText")] = markupData;
			const QString modRole = ov->payloadFor(make(QStringLiteral("chat-mod"))).value(QStringLiteral("role")).toString();
			p[QStringLiteral("modRole")] = modRole;
			const QString noticeRole =
				ov->payloadFor(make(QStringLiteral("notice"))).value(QStringLiteral("role")).toString();
			p[QStringLiteral("noticeRole")] = noticeRole;
			(*d)[QStringLiteral("payloads")] = p;
			expect(emoteOk && cpOk && markupData && modRole == QLatin1String("mod") &&
				       noticeRole == QLatin1String("system"),
			       QStringLiteral("payload checks failed"));
		}

		// --- scenes: Studio's copy and an imported stand-in --------------------------------
		const QString scene = eng->currentSceneUuid();
		const QString fixtureDir = QDir(m_out).filePath(QStringLiteral("legacy-overlay-standin"));
		QDir().mkpath(fixtureDir);
		{
			QFile html(QDir(fixtureDir).filePath(QStringLiteral("index.html")));
			QFile js(QDir(fixtureDir).filePath(QStringLiteral("script.js")));
			if (html.open(QIODevice::WriteOnly))
				html.write("<!DOCTYPE html><html><head><meta charset=\"utf-8\"></head><body></body></html>\n");
			if (js.open(QIODevice::WriteOnly))
				js.write("/* Inert QA stand-in for an imported overlay: window.LiquidGlassChat */\n");
		}
		const QJsonObject standin{{QStringLiteral("is_local_file"), true},
					  {QStringLiteral("local_file"),
					   QDir::toNativeSeparators(QDir(fixtureDir).filePath(QStringLiteral("index.html")))},
					  {QStringLiteral("width"), 800},
					  {QStringLiteral("height"), 600}};
		const int64_t standinItem = eng->addSource(scene, QStringLiteral("browser_source"), QStringLiteral("QA imported overlay"),
							   QString::fromUtf8(QJsonDocument(standin).toJson(QJsonDocument::Compact)), &error);
		expect(standinItem > 0, QStringLiteral("stand-in source not added: %1").arg(error));
		const QString instance = ov->addToScene(scene, &error);
		expect(!instance.isEmpty(), QStringLiteral("overlay not added to the scene: %1").arg(error));
		{
			const QJsonObject st = parse(eng->sourceSettingsJson(instance));
			(*d)[QStringLiteral("instanceControlLevel")] = st.value(QStringLiteral("webpage_control_level")).toInt(-1);
			expect(st.value(QStringLiteral("webpage_control_level")).toInt(-1) == 0,
			       QStringLiteral("overlay source may control Studio"));
		}
		// Refusals at the engine boundary.
		{
			const bool badName = eng->dispatchBrowserEvent(instance, QStringLiteral("bad name');alert(1);//"),
								       QStringLiteral("{}"));
			const bool notObject = eng->dispatchBrowserEvent(instance, QStringLiteral("spindle-lgm"), QStringLiteral("[1]"));
			const bool notJson = eng->dispatchBrowserEvent(instance, QStringLiteral("spindle-lgm"), QStringLiteral("x"));
			(*d)[QStringLiteral("refusesBadEventName")] = !badName;
			(*d)[QStringLiteral("refusesNonObject")] = !notObject && !notJson;
			expect(!badName && !notObject && !notJson, QStringLiteral("engine accepted a refused event"));
		}

		auto steps = std::make_shared<Steps>();
		steps->then([=](auto next) { after(600, next); }); // scan settles

		// Imported overlay: hide (and unload while hidden), restore, hide again.
		steps->then([=](auto next) {
			QString err;
			const QVector<overlay::LgLegacy> legacy = ov->legacyOverlays();
			const bool found = legacy.size() == 1 && !legacy.first().visibleScenes.isEmpty();
			(*d)[QStringLiteral("legacyDetected")] = found;
			(*d)[QStringLiteral("instancesDetected")] = int(ov->instances().size());
			expect(found, QStringLiteral("imported overlay stand-in not detected"));
			expect(ov->instances().size() == 1, QStringLiteral("Studio's overlay source not detected"));
			const QString legacyUuid = found ? legacy.first().sourceUuid : QString();
			ov->hideLegacy(&err);
			bool hidden = true;
			for (const engine::SceneItemInfo &it : eng->sceneItems(scene))
				if (it.sourceUuid == legacyUuid && it.visible)
					hidden = false;
			const bool unloads = parse(eng->sourceSettingsJson(legacyUuid)).value(QStringLiteral("shutdown")).toBool();
			ov->restoreLegacy(&err);
			bool restored = false;
			for (const engine::SceneItemInfo &it : eng->sceneItems(scene))
				if (it.sourceUuid == legacyUuid && it.visible)
					restored = true;
			const bool shutdownBack =
				!parse(eng->sourceSettingsJson(legacyUuid)).value(QStringLiteral("shutdown")).toBool();
			(*d)[QStringLiteral("legacyHide")] = hidden && unloads;
			(*d)[QStringLiteral("legacyRestore")] = restored && shutdownBack;
			expect(hidden && unloads && restored && shutdownBack, QStringLiteral("imported overlay hide/restore"));
			ov->hideLegacy(&err);
			next();
		});

		// Program: test messages only when allowed, rendered by the real page.
		auto base = std::make_shared<QImage>();
		auto withTests = std::make_shared<QImage>();
		steps->then([=](auto next) {
			m_window->showMaximized();
			m_window->showPage(QStringLiteral("broadcast"));
			after(3200, next); // page load
		});
		steps->then([=](auto next) {
			*base = previewGrab();
			ov->setTestOnProgram(true);
			const QStringList kinds{QStringLiteral("chat"), QStringLiteral("chat-mod"), QStringLiteral("chat-emote"),
						QStringLiteral("notice")};
			for (int i = 0; i < kinds.size(); ++i)
				after(250 * i, [bus, kind = kinds.at(i)]() { bus->publishTwitch(events::makeTestEvent(kind)); });
			after(3200, next);
		});
		steps->then([=](auto next) {
			*withTests = previewGrab();
			const double shown = changedFraction(*base, *withTests, lowerLeft(*base));
			(*d)[QStringLiteral("programChangedWithTests")] = round4(shown);
			(*d)[QStringLiteral("shotProgram")] = shot(m_window, QStringLiteral("overlay-program"));
			expect(shown > 0.01, QStringLiteral("test chat did not render on the program overlay"));
			ov->setTestOnProgram(false);
			bus->publishTwitch(events::makeTestEvent(QStringLiteral("chat")));
			after(2500, next);
		});
		steps->then([=](auto next) {
			const QImage later = previewGrab();
			const double moved = changedFraction(*withTests, later, lowerLeft(later));
			(*d)[QStringLiteral("programChangedTestOff")] = round4(moved);
			expect(moved >= 0 && moved < 0.004, QStringLiteral("a test message reached the program while not allowed"));
			next();
		});

		// Private preview on the Chat page.
		auto previewBase = std::make_shared<QImage>();
		steps->then([=](auto next) {
			m_window->showPage(QStringLiteral("chat"));
			after(3200, next);
		});
		steps->then([=](auto next) {
			auto *panel = m_window->findChild<ui::OverlayPanel *>();
			const bool running = panel && panel->previewRunning();
			(*d)[QStringLiteral("previewRunning")] = running;
			expect(running, QStringLiteral("private preview not running"));
			*previewBase = panel && panel->previewWidget() ? nativeGrab(panel->previewWidget()) : QImage();
			const QStringList kinds{QStringLiteral("chat"), QStringLiteral("chat-emote"), QStringLiteral("chat-long"),
						QStringLiteral("chat-mod"), QStringLiteral("notice")};
			for (int i = 0; i < kinds.size(); ++i)
				after(300 * i, [ov, kind = kinds.at(i)]() { ov->sendPreviewTest(kind); });
			after(3600, next);
		});
		steps->then([=](auto next) {
			auto *panel = m_window->findChild<ui::OverlayPanel *>();
			const QImage now = panel && panel->previewWidget() ? nativeGrab(panel->previewWidget()) : QImage();
			const double shown = changedFraction(*previewBase, now, now.rect());
			(*d)[QStringLiteral("previewChangedWithTests")] = round4(shown);
			expect(shown > 0.01, QStringLiteral("test chat did not render in the private preview"));
			(*d)[QStringLiteral("shotChatOverlay")] = shot(m_window, QStringLiteral("chat-overlay"));
			auto *dialog = new ui::OverlayLookDialog(ov, m_window);
			dialog->setAttribute(Qt::WA_DeleteOnClose);
			dialog->show();
			after(500, [=]() {
				(*d)[QStringLiteral("shotLook")] = shot(dialog, QStringLiteral("overlay-look"));
				dialog->close();
				ov->setLookValue(QStringLiteral("variant"), QStringLiteral("a"));
				ov->sendPreviewTest(QStringLiteral("chat"));
				after(1800, next);
			});
		});
		steps->then([=](auto next) {
			(*d)[QStringLiteral("shotChatOverlayGlass")] = shot(m_window, QStringLiteral("chat-overlay-style-a"));
			ov->resetLook();
			(*d)[QStringLiteral("dispatched")] = double(ov->dispatched());
			(*d)[QStringLiteral("delivered")] = double(ov->delivered());
			next();
		});
		steps->done = [=]() {
			m_window->showPage(QStringLiteral("broadcast"));
			if (problems->isEmpty())
				pass(QStringLiteral("Overlay copy, typed bridge, program and private preview, imported overlay"), *d);
			else
				fail(problems->join(QStringLiteral("; ")), *d);
		};
		steps->run();
	});
	// The GUI thread only starts the copy.
	(*d)[QStringLiteral("setUpCallMs")] =
		double(overlay::LiquidGlassOverlay::qaClockNs() - setUpCalled) / 1e6;
}

} // namespace spindle::qa

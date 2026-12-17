// SPDX-License-Identifier: GPL-2.0-or-later
//
// Stage 4 QA: Studio Mode (Preview/Program). A red scene on Program and a blue
// scene in Preview are recorded; the recording must stay red until the
// explicit Transition, which the QA script checks frame by frame. The step
// also cuts and re-targets in the middle of a fade, deletes the preview scene,
// stages a scene nested in Program, saves and reopens the collection, and
// leaves Studio Mode without changing Program.

#include "qa/QaRunner.hpp"

#include "qa/QaChain.hpp"

#include "app/Studio.hpp"
#include "core/AppSettings.hpp"
#include "core/Paths.hpp"
#include "engine/BroadcastEngine.hpp"
#include "ui/BroadcastPage.hpp"
#include "ui/InspectorPanel.hpp"
#include "ui/MainWindow.hpp"
#include "ui/ScenesPanel.hpp"
#include "ui/SourcesPanel.hpp"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QTimer>

#include <functional>
#include <memory>

namespace spindle::qa {

using namespace engine;

namespace {

const QString kCollection = QStringLiteral("QA Studio Mode");
const QString kRed = QStringLiteral("QA Studio Red");
const QString kBlue = QStringLiteral("QA Studio Blue");
const QString kNest = QStringLiteral("QA Studio Nest");

QString compact(const QJsonObject &o)
{
	return compactJson(o);
}

// Mean colour of the middle of an image ("" when there is no image).
QString centreColour(const QImage &image, QColor *out = nullptr)
{
	if (image.isNull() || image.width() < 8 || image.height() < 8)
		return QString();
	const QRect r(image.width() / 4, image.height() / 4, image.width() / 2, image.height() / 2);
	qint64 red = 0, green = 0, blue = 0, n = 0;
	for (int y = r.top(); y <= r.bottom(); y += 3)
		for (int x = r.left(); x <= r.right(); x += 3) {
			const QRgb p = image.pixel(x, y);
			red += qRed(p);
			green += qGreen(p);
			blue += qBlue(p);
			++n;
		}
	const QColor c(int(red / n), int(green / n), int(blue / n));
	if (out)
		*out = c;
	return c.name();
}

bool isRed(const QColor &c)
{
	return c.red() > 160 && c.green() < 80 && c.blue() < 80;
}

bool isBlue(const QColor &c)
{
	return c.blue() > 160 && c.red() < 80 && c.green() < 80;
}

QStringList visibleLabels(QWidget *root)
{
	QStringList out;
	if (!root)
		return out;
	for (QLabel *l : root->findChildren<QLabel *>())
		if (l->isVisibleTo(root) && !l->text().isEmpty())
			out << l->text();
	return out;
}

bool anyContains(const QStringList &texts, const QString &needle)
{
	for (const QString &t : texts)
		if (t.contains(needle))
			return true;
	return false;
}

// Chooses a scene the way a click on its row does.
bool clickScene(ui::ScenesPanel *panel, const QString &name)
{
	auto *list = panel ? panel->findChild<QListWidget *>() : nullptr;
	if (!list)
		return false;
	for (int i = 0; i < list->count(); ++i)
		if (list->item(i)->text() == name) {
			list->setCurrentRow(i);
			return true;
		}
	return false;
}

} // namespace

void QaRunner::stepStage4Studio()
{
	m_watchdog.start(180000);
	BroadcastEngine *eng = m_studio->engine();
	if (eng->outputsActive()) {
		waitFor([eng]() { return !eng->outputsActive(); }, 20000, [this](bool stopped) {
			if (!stopped)
				return fail(QStringLiteral("an output is still active; the QA collection cannot be opened"));
			stepStage4Studio();
		});
		return;
	}

	auto d = std::make_shared<QJsonObject>();
	auto problems = std::make_shared<QStringList>();
	auto expect = [problems](bool ok, const QString &what) {
		if (!ok)
			problems->append(what);
		return ok;
	};
	const QString previous = m_studio->activeCollection();
	ui::BroadcastPage *page = m_window->broadcastPage();
	page->setStudioMode(false);

	QString err, err2;
	if (!m_studio->createCollection(kCollection, false, &err) && !m_studio->openCollection(kCollection, &err2))
		return fail(QStringLiteral("QA collection not opened: %1 / %2").arg(err, err2));
	m_window->showPage(QStringLiteral("broadcast"));

	const VideoConfig &v = m_studio->settings().profile().video;
	auto colourScene = [&](const QString &name, quint32 abgr, const QString &source) {
		const QString uuid = eng->createScene(name, &err);
		if (!uuid.isEmpty())
			eng->addSource(uuid, QStringLiteral("color_source"), source,
				       compact({{QStringLiteral("color"), double(abgr)},
					        {QStringLiteral("width"), int(v.baseWidth)},
					        {QStringLiteral("height"), int(v.baseHeight)}}),
				       &err);
		return uuid;
	};
	const QString red = colourScene(kRed, 0xFF0000FFu, QStringLiteral("QA red"));
	const QString blue = colourScene(kBlue, 0xFFFF0000u, QStringLiteral("QA blue"));
	const QString nest = eng->createScene(kNest, &err);
	if (red.isEmpty() || blue.isEmpty() || nest.isEmpty())
		return fail(QStringLiteral("QA scenes not created: %1").arg(err));
	if (eng->addExistingScene(nest, red, &err) <= 0)
		return fail(QStringLiteral("nested scene not added: %1").arg(err));
	eng->setCurrentScene(red);
	expect(eng->setCurrentTransition(QStringLiteral("Fade"), &err), QStringLiteral("Fade not chosen: %1").arg(err));
	eng->setTransitionDurationMs(1000);

	auto steps = std::make_shared<Chain>();
	auto rec = std::make_shared<QJsonObject>();
	auto clock = std::make_shared<QElapsedTimer>();

	// --- on: Preview starts as Program ----------------------------------------------------
	steps->then([=](auto next) {
		page->setStudioMode(true);
		after(800, [=]() {
			QJsonObject s;
			s[QStringLiteral("studioMode")] = eng->studioMode();
			s[QStringLiteral("previewIsProgram")] = eng->previewSceneUuid() == red;
			s[QStringLiteral("settingsFlag")] = m_studio->settings().workspace.studioMode;
			QWidget *preview = page->studioPreviewWidget();
			s[QStringLiteral("studioPreviewShown")] = preview && preview->isVisible();
			s[QStringLiteral("transitionEnabled")] = page->transitionButton()->isEnabled();
			QString why;
			const bool committed = eng->transitionToProgram(false, &why);
			s[QStringLiteral("sameSceneRefusal")] = why;
			expect(eng->studioMode(), QStringLiteral("Studio Mode did not turn on"));
			expect(eng->previewSceneUuid() == red, QStringLiteral("Preview did not start as Program"));
			expect(eng->editSceneUuid() == red, QStringLiteral("edit scene is not the preview"));
			expect(preview && preview->isVisible(), QStringLiteral("no studio preview display"));
			expect(!page->transitionButton()->isEnabled(), QStringLiteral("Transition enabled with Preview = Program"));
			expect(!committed && !why.isEmpty(), QStringLiteral("same-scene commit was not refused"));
			expect(m_studio->settings().workspace.studioMode, QStringLiteral("workspace flag not set"));
			(*d)[QStringLiteral("enable")] = s;
			next();
		});
	});

	// --- a click on a scene stages it; Program and the recording stay --------------------
	steps->then([=](auto next) {
		expect(clickScene(page->scenesPanel(), kBlue), QStringLiteral("blue scene row not found"));
		after(900, [=]() {
			QJsonObject s;
			// Source rows are widgets: their names are labels.
			const QStringList sources = visibleLabels(page->sourcesPanel());
			const QStringList inspector = visibleLabels(page->inspector());
			QColor prog, prev;
			s[QStringLiteral("programDisplay")] = centreColour(previewGrab(), &prog);
			s[QStringLiteral("previewDisplay")] = centreColour(nativeGrab(page->studioPreviewWidget()), &prev);
			s[QStringLiteral("sources")] = QJsonArray::fromStringList(sources);
			s[QStringLiteral("transitionEnabled")] = page->transitionButton()->isEnabled();
			s[QStringLiteral("blueOnProgram")] = eng->sourceOnProgram(blue);
			expect(eng->previewSceneUuid() == blue, QStringLiteral("the click did not stage the scene in Preview"));
			expect(eng->currentSceneUuid() == red, QStringLiteral("the click changed Program"));
			expect(!eng->sourceOnProgram(blue), QStringLiteral("the staged scene is active on Program"));
			expect(page->transitionButton()->isEnabled(), QStringLiteral("Transition disabled with a staged scene"));
			expect(sources.contains(QStringLiteral("QA blue")) && !sources.contains(QStringLiteral("QA red")),
			       QStringLiteral("Sources does not follow Preview"));
			expect(anyContains(inspector, kBlue), QStringLiteral("Inspector does not show the preview scene"));
			expect(isRed(prog), QStringLiteral("Program display is not red: %1").arg(prog.name()));
			expect(isBlue(prev), QStringLiteral("Preview display is not blue: %1").arg(prev.name()));
			s[QStringLiteral("screenshot")] = shot(m_window, QStringLiteral("studio-mode"));
			(*d)[QStringLiteral("stage")] = s;
			next();
		});
	});

	// --- record: cut, fade, re-target mid-fade, cut mid-fade --------------------------------
	steps->then([=](auto next) {
		QString why;
		if (!m_studio->startRecording(&why)) {
			expect(false, QStringLiteral("recording did not start: %1").arg(why));
			return next();
		}
		waitFor([eng]() { return eng->recordingStatus().phase == OutputPhase::Active; }, 15000, [=](bool ok) {
			if (!expect(ok, QStringLiteral("recording never became active")))
				return next();
			clock->start();
			after(400, [=]() {
				expect(anyContains(visibleLabels(page), QStringLiteral("Recording")),
				       QStringLiteral("Program tally does not show the recording"));
			});
			after(2000, [=]() {
				QString e;
				(*rec)[QStringLiteral("cutAtMs")] = double(clock->elapsed());
				expect(eng->transitionToProgram(true, &e), QStringLiteral("cut refused: %1").arg(e));
				expect(eng->currentSceneUuid() == blue && eng->lastSwitchTransition() == QLatin1String("Cut"),
				       QStringLiteral("cut did not put blue on Program"));
				expect(!page->transitionButton()->isEnabled(), QStringLiteral("Transition enabled after commit"));
				after(1500, [=]() {
					QString e2;
					eng->selectScene(red);
					(*rec)[QStringLiteral("fadeAtMs")] = double(clock->elapsed());
					expect(eng->transitionToProgram(false, &e2), QStringLiteral("fade refused: %1").arg(e2));
					expect(eng->lastSwitchTransition() == QLatin1String("Fade"),
					       QStringLiteral("commit did not use Fade: %1").arg(eng->lastSwitchTransition()));
					after(300, [=]() {
						QString e3;
						eng->selectScene(blue);
						(*rec)[QStringLiteral("retargetAtMs")] = double(clock->elapsed());
						expect(eng->transitionToProgram(false, &e3), QStringLiteral("re-target refused: %1").arg(e3));
						after(300, [=]() {
							QString e4;
							eng->selectScene(red);
							(*rec)[QStringLiteral("finalCutAtMs")] = double(clock->elapsed());
							expect(eng->transitionToProgram(true, &e4),
							       QStringLiteral("cut mid-fade refused: %1").arg(e4));
							expect(eng->currentSceneUuid() == red, QStringLiteral("final cut did not put red on Program"));
							after(2200, [=]() {
								(*rec)[QStringLiteral("stopAtMs")] = double(clock->elapsed());
								QColor prog;
								(*rec)[QStringLiteral("programDisplayAtEnd")] = centreColour(previewGrab(), &prog);
								expect(isRed(prog), QStringLiteral("Program display is not red after the cut mid-fade"));
								// S4-29: when the recording is announced stopped, the
								// engine must no longer report an active output, or
								// Settings › Output stays locked.
								auto activeAtStop = std::make_shared<int>(-1);
								auto conn = std::make_shared<QMetaObject::Connection>();
								*conn = connect(eng, &BroadcastEngine::recordingStatusChanged, this,
										[eng, activeAtStop, conn](const OutputStatus &s) {
											if (s.phase != OutputPhase::Inactive &&
											    s.phase != OutputPhase::Failed)
												return;
											*activeAtStop = eng->outputsActive() ? 1 : 0;
											QObject::disconnect(*conn);
										});
								m_studio->stopRecording();
								waitFor([eng]() { return eng->recordingStatus().phase == OutputPhase::Inactive ||
											 eng->recordingStatus().phase == OutputPhase::Failed; },
									30000, [=](bool) {
										QObject::disconnect(*conn);
										(*rec)[QStringLiteral("outputsActiveWhenStopped")] = *activeAtStop;
										expect(*activeAtStop == 0,
										       QStringLiteral("the recording was announced stopped while an "
												      "output was still active (S4-29)"));
										QPushButton *preset = nullptr;
										for (QPushButton *b : m_window->findChildren<QPushButton *>())
											if (b->text().startsWith(QStringLiteral("Apply studio preset")))
												preset = b;
										(*rec)[QStringLiteral("outputSettingsUnlocked")] =
											preset && preset->isEnabled();
										expect(preset && preset->isEnabled(),
										       QStringLiteral("Settings › Output stayed locked after the "
												      "recording stopped (S4-29)"));
										const OutputStatus st = eng->recordingStatus();
										(*rec)[QStringLiteral("recording")] = QDir::toNativeSeparators(st.path);
										QFile f(QDir(m_out).filePath(QStringLiteral("studio-recording.json")));
										if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
											f.write(QJsonDocument(*rec).toJson());
										expect(QFileInfo::exists(st.path), QStringLiteral("no recording file"));
										QJsonObject r = *rec;
										r[QStringLiteral("recording")] = QFileInfo(st.path).fileName();
										(*d)[QStringLiteral("record")] = r;
										next();
									});
							});
						});
					});
				});
			});
		});
	});

	// --- the preview scene is deleted: Preview falls back to Program --------------------------
	steps->then([=](auto next) {
		QString e;
		const QString temp = eng->createScene(QStringLiteral("QA Studio Temp"), &e);
		eng->selectScene(temp);
		const bool staged = eng->previewSceneUuid() == temp;
		eng->removeScene(temp, &e);
		after(300, [=]() {
			QJsonObject s;
			s[QStringLiteral("staged")] = staged;
			s[QStringLiteral("previewIsProgram")] = eng->previewSceneUuid() == eng->currentSceneUuid();
			expect(staged, QStringLiteral("temporary scene was not staged"));
			expect(eng->previewSceneUuid() == eng->currentSceneUuid(),
			       QStringLiteral("deleting the preview scene did not fall back to Program"));
			(*d)[QStringLiteral("deletePreview")] = s;
			next();
		});
	});

	// --- a scene nested in Program is staged: edits are live and say so --------------------
	steps->then([=](auto next) {
		QString e;
		eng->selectScene(nest);
		expect(eng->transitionToProgram(true, &e), QStringLiteral("nest cut refused: %1").arg(e));
		clickScene(page->scenesPanel(), kRed);
		after(500, [=]() {
			QJsonObject s;
			const QStringList pageLabels = visibleLabels(page);
			s[QStringLiteral("previewOnProgram")] = eng->sourceOnProgram(red);
			s[QStringLiteral("liveChip")] = anyContains(pageLabels, QStringLiteral("Edits are live"));
			s[QStringLiteral("sourcesNote")] = anyContains(visibleLabels(page->sourcesPanel()), QStringLiteral("on Program"));
			expect(eng->previewSceneUuid() == red && eng->currentSceneUuid() == nest,
			       QStringLiteral("nested staging did not leave Preview red / Program nest"));
			expect(eng->sourceOnProgram(red), QStringLiteral("nested scene not reported on Program"));
			expect(s.value(QStringLiteral("liveChip")).toBool(), QStringLiteral("no \"Edits are live\" warning"));
			expect(s.value(QStringLiteral("sourcesNote")).toBool(), QStringLiteral("Sources gives no live-edit note"));
			s[QStringLiteral("screenshot")] = shot(m_window, QStringLiteral("studio-nested"));
			(*d)[QStringLiteral("nested")] = s;
			next();
		});
	});

	// --- saved like OBS: current_scene = Preview, current_program_scene = Program ----------
	steps->then([=](auto next) {
		QString e;
		expect(m_studio->saveCollectionNow(&e), QStringLiteral("collection not saved: %1").arg(e));
		QFile f(m_studio->collectionPath(kCollection));
		QJsonObject root;
		if (f.open(QIODevice::ReadOnly))
			root = QJsonDocument::fromJson(f.readAll()).object();
		QJsonObject s;
		s[QStringLiteral("current_scene")] = root.value(QStringLiteral("current_scene")).toString();
		s[QStringLiteral("current_program_scene")] = root.value(QStringLiteral("current_program_scene")).toString();
		expect(s.value(QStringLiteral("current_scene")).toString() == kRed, QStringLiteral("current_scene is not the preview"));
		expect(s.value(QStringLiteral("current_program_scene")).toString() == kNest,
		       QStringLiteral("current_program_scene is not Program"));
		// Reopen it (by way of the previous collection) in Studio Mode.
		QString e1, e2;
		const bool away = !previous.isEmpty() && previous != kCollection && m_studio->openCollection(previous, &e1);
		const bool back = m_studio->openCollection(kCollection, &e2);
		after(800, [=]() {
			QJsonObject t = s;
			QString programName, previewName;
			for (const SceneInfo &sc : eng->scenes()) {
				if (sc.uuid == eng->currentSceneUuid())
					programName = sc.name;
				if (sc.uuid == eng->previewSceneUuid())
					previewName = sc.name;
			}
			t[QStringLiteral("reopenedVia")] = away ? previous : QString();
			t[QStringLiteral("reopenedProgram")] = programName;
			t[QStringLiteral("reopenedPreview")] = previewName;
			expect(back, QStringLiteral("collection not reopened: %1").arg(e2));
			expect(programName == kNest && previewName == kRed,
			       QStringLiteral("reopened as Program %1 / Preview %2").arg(programName, previewName));
			expect(page->studioPreviewWidget() != nullptr, QStringLiteral("studio preview gone after reopening"));
			(*d)[QStringLiteral("collection")] = t;
			next();
		});
	});

	// ENG-1: the editor outline is drawn from libobs' per-item selected flag, so
	// a scene that stops being edited must not keep it.
	auto uuidOf = [eng](const QString &name) {
		for (const SceneInfo &sc : eng->scenes())
			if (sc.name == name)
				return sc.uuid;
		return QString();
	};
	auto selectedIn = [eng](const QString &scene) {
		int n = 0;
		for (const SceneItemInfo &i : eng->sceneItems(scene))
			if (i.selected)
				++n;
		return n;
	};
	// Selects the first item of `from`, moves the editor to `to` and back with
	// `go`, and records how many items are still flagged in either scene.
	auto staleSelection = [=](const QString &key, std::function<void(const QString &)> go, auto next) {
		const QString from = uuidOf(kRed);
		const QString to = uuidOf(kBlue);
		const QVector<SceneItemInfo> items = eng->sceneItems(from);
		if (!expect(!from.isEmpty() && !to.isEmpty() && !items.isEmpty(),
			    QStringLiteral("%1: QA scenes not found").arg(key)))
			return next();
		go(from);
		eng->selectItem(from, items.first().id);
		const int flagged = selectedIn(from);
		const int64_t engineSel = eng->selectedItem();
		after(300, [=]() {
			go(to);
			after(1300, [=]() {
				const int whileAway = selectedIn(from);
				go(from);
				after(1300, [=]() {
					QJsonObject s;
					s[QStringLiteral("flaggedAfterSelect")] = flagged;
					s[QStringLiteral("engineSelectedAfterSelect")] = double(engineSel);
					s[QStringLiteral("flaggedInLeftSceneWhileAway")] = whileAway;
					s[QStringLiteral("flaggedAfterReturn")] = selectedIn(from);
					s[QStringLiteral("flaggedInOtherScene")] = selectedIn(to);
					s[QStringLiteral("engineSelectedAfterReturn")] = double(eng->selectedItem());
					expect(flagged == 1 && engineSel == items.first().id,
					       QStringLiteral("%1: the item was not selected (%2 flagged)").arg(key).arg(flagged));
					expect(whileAway == 0, QStringLiteral("%1: the scene left behind kept %2 selected item(s)")
								       .arg(key)
								       .arg(whileAway));
					expect(selectedIn(from) == 0 && selectedIn(to) == 0 && eng->selectedItem() == 0,
					       QStringLiteral("%1: a stale selection outline remains after switching back").arg(key));
					(*d)[key] = s;
					next();
				});
			});
		});
	};

	// --- ENG-1 in Studio Mode: staging another scene clears the outline -------------------
	steps->then([=](auto next) {
		staleSelection(QStringLiteral("staleSelectionStudio"), [eng](const QString &u) { eng->selectScene(u); },
			       next);
	});

	// --- settings keep the choice; leaving never changes Program --------------------------
	steps->then([=](auto next) {
		QString e;
		m_studio->saveSettings(&e);
		QFile f(paths::settingsFile());
		bool saved = false;
		if (f.open(QIODevice::ReadOnly))
			saved = QJsonDocument::fromJson(f.readAll())
					.object()
					.value(QStringLiteral("workspace"))
					.toObject()
					.value(QStringLiteral("studio_mode"))
					.toBool(false);
		const QString programBefore = eng->currentSceneUuid();
		page->setStudioMode(false);
		after(500, [=]() {
			QJsonObject s;
			s[QStringLiteral("settingsSaved")] = saved;
			s[QStringLiteral("programUnchanged")] = eng->currentSceneUuid() == programBefore;
			s[QStringLiteral("studioPreviewGone")] = page->studioPreviewWidget() == nullptr;
			s[QStringLiteral("editIsProgram")] = eng->editSceneUuid() == programBefore;
			expect(saved, QStringLiteral("settings.json does not keep studio_mode"));
			expect(!eng->studioMode(), QStringLiteral("Studio Mode did not turn off"));
			expect(eng->currentSceneUuid() == programBefore, QStringLiteral("leaving Studio Mode changed Program"));
			expect(page->studioPreviewWidget() == nullptr, QStringLiteral("the preview display still exists"));
			expect(eng->editSceneUuid() == programBefore, QStringLiteral("edits do not go to Program after leaving"));
			expect(!page->transitionButton()->isVisible(), QStringLiteral("Transition button still shown"));
			QString why;
			expect(!eng->transitionToProgram(false, &why), QStringLiteral("commit accepted with Studio Mode off"));
			m_studio->saveSettings();
			(*d)[QStringLiteral("disable")] = s;
			next();
		});
	});

	// --- ENG-1 without Studio Mode: a scene switch clears the outline ----------------------
	steps->then([=](auto next) {
		staleSelection(QStringLiteral("staleSelectionProgram"),
			       [eng](const QString &u) { eng->setCurrentScene(u); }, next);
	});

	steps->done = [=]() {
		if (!previous.isEmpty() && previous != kCollection) {
			QString e;
			m_studio->openCollection(previous, &e);
		}
		if (problems->isEmpty())
			pass(QStringLiteral("Studio Mode: staged scene stays off Program and the recording until Transition; "
					    "cut, fade, re-target and cut mid-fade end on the right scene; deleted preview "
					    "falls back; nested staging warns; saved and reopened like OBS; leaving keeps Program; "
					    "no selection outline outlives a scene change"),
			     *d);
		else
			fail(problems->join(QStringLiteral("; ")), *d);
	};
	steps->run();
}

} // namespace spindle::qa

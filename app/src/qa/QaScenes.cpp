// SPDX-License-Identifier: GPL-2.0-or-later
//
// Stage 4 QA: the Scenes page stage manager and missing-media relink. A QA
// collection has two scenes with an image whose file is missing, a second
// image whose name exists twice in the new folder (ambiguous: the user must
// confirm it), and a colour-grade filter whose LUT is missing, one hidden item,
// a nested scene and a scene transition. The step checks the cards (counts,
// tally, transition, badges), search, the accessible list, choosing a scene
// with and without Studio Mode, then relinks from a folder: proposals, the
// ambiguous row held back until confirmed, the sources' new paths, the report,
// a log without paths, and the relinked paths surviving a save and reopen.

#include "qa/QaRunner.hpp"

#include "qa/QaChain.hpp"

#include "app/Studio.hpp"
#include "core/AppSettings.hpp"
#include "core/Log.hpp"
#include "engine/BroadcastEngine.hpp"
#include "ui/BroadcastPage.hpp"
#include "ui/MainWindow.hpp"
#include "ui/RelinkDialog.hpp"
#include "ui/SceneStage.hpp"
#include "ui/ScenesPage.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollBar>
#include <QTreeWidget>

#include <memory>

namespace spindle::qa {

using namespace engine;

namespace {

const QString kCollection = QStringLiteral("QA Stage Manager");
const QString kSceneA = QStringLiteral("QA Stage A");
const QString kSceneB = QStringLiteral("QA Stage B");

bool writePng(const QString &path, const QColor &colour)
{
	QDir().mkpath(QFileInfo(path).absolutePath());
	QImage image(64, 64, QImage::Format_ARGB32);
	image.fill(colour);
	return image.save(path, "PNG");
}

QString itemSource(BroadcastEngine *eng, const QString &scene, const QString &name)
{
	for (const SceneItemInfo &i : eng->sceneItems(scene))
		if (i.name == name)
			return i.sourceUuid;
	return QString();
}

QString settingString(BroadcastEngine *eng, const QString &sourceUuid, const QString &key)
{
	return QJsonDocument::fromJson(eng->sourceSettingsJson(sourceUuid).toUtf8()).object().value(key).toString();
}

QJsonObject cardJson(const ui::SceneCard &c)
{
	return {{QStringLiteral("name"), c.name},
		{QStringLiteral("sources"), c.sources},
		{QStringLiteral("hidden"), c.hidden},
		{QStringLiteral("nested"), c.nested},
		{QStringLiteral("missingFiles"), c.missingFiles},
		{QStringLiteral("program"), c.program},
		{QStringLiteral("preview"), c.preview},
		{QStringLiteral("transition"), c.transitionText()},
		{QStringLiteral("accessible"), c.accessibleDescription()}};
}

const ui::SceneCard *cardNamed(ui::SceneStageList *list, const QString &name)
{
	for (const ui::SceneCard &c : list->cards())
		if (c.name == name)
			return &c;
	return nullptr;
}

QString samePath(const QString &p)
{
	return QDir::cleanPath(QDir::fromNativeSeparators(p)).toLower();
}

} // namespace

void QaRunner::stepStage4Scenes()
{
	m_watchdog.start(180000);
	BroadcastEngine *eng = m_studio->engine();
	if (eng->outputsActive()) {
		waitFor([eng]() { return !eng->outputsActive(); }, 20000, [this](bool stopped) {
			if (!stopped)
				return fail(QStringLiteral("an output is still active; the QA collection cannot be opened"));
			stepStage4Scenes();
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
	ui::BroadcastPage *broadcast = m_window->broadcastPage();
	ui::ScenesPage *page = m_window->scenesPage();
	broadcast->setStudioMode(false);

	QString err, err2;
	if (!m_studio->createCollection(kCollection, false, &err) && !m_studio->openCollection(kCollection, &err2))
		return fail(QStringLiteral("QA collection not opened: %1 / %2").arg(err, err2));

	// Media: the collection points at "old"; the files now live in "moved".
	const QString media = QDir(m_out).filePath(QStringLiteral("scene-media"));
	const QString oldLogo = media + QStringLiteral("/old/Overlays/qa-logo.png");
	const QString oldBadge = media + QStringLiteral("/old/Badges/qa-badge.png");
	const QString oldLut = media + QStringLiteral("/old/Grading/qa-lut.png");
	const QString moved = media + QStringLiteral("/moved");
	const QString newLogo = moved + QStringLiteral("/Stream/Overlays/qa-logo.png");
	const QString newLut = moved + QStringLiteral("/Stream/Grading/qa-lut.png");
	const QString decoyLut = moved + QStringLiteral("/Downloads/qa-lut.png");
	const QString badgeOne = moved + QStringLiteral("/Set one/qa-badge.png");
	const QString badgeTwo = moved + QStringLiteral("/Set two/qa-badge.png");
	QDir(media).removeRecursively();

	const VideoConfig &v = m_studio->settings().profile().video;
	auto colour = [&](quint32 abgr) {
		return compactJson({{QStringLiteral("color"), double(abgr)},
				    {QStringLiteral("width"), int(v.baseWidth / 4)},
				    {QStringLiteral("height"), int(v.baseHeight / 4)}});
	};
	const QString a = eng->createScene(kSceneA, &err);
	const QString b = eng->createScene(kSceneB, &err);
	if (a.isEmpty() || b.isEmpty())
		return fail(QStringLiteral("QA scenes not created: %1").arg(err));
	// Only the two QA scenes (a new collection starts with one of its own; a
	// rerun in the same QA folder finds the earlier ones).
	for (const SceneInfo &s : eng->scenes())
		if (s.uuid != a && s.uuid != b)
			eng->removeScene(s.uuid, &err);
	const int64_t backdrop = eng->addSource(a, QStringLiteral("color_source"), QStringLiteral("QA backdrop"),
						 colour(0xFF402020u), &err);
	eng->setItemVisible(a, backdrop, false);
	eng->addSource(a, QStringLiteral("image_source"), QStringLiteral("QA logo"),
		       compactJson({{QStringLiteral("file"), oldLogo}}), &err);
	eng->addSource(a, QStringLiteral("image_source"), QStringLiteral("QA badge"),
		       compactJson({{QStringLiteral("file"), oldBadge}}), &err);
	eng->addSource(b, QStringLiteral("color_source"), QStringLiteral("QA panel"), colour(0xFF203040u), &err);
	eng->addExistingScene(b, a, &err);
	const QString panel = itemSource(eng, b, QStringLiteral("QA panel"));
	const QString logo = itemSource(eng, a, QStringLiteral("QA logo"));
	const QString badge = itemSource(eng, a, QStringLiteral("QA badge"));
	expect(eng->addFilter(panel, QStringLiteral("clut_filter"), QStringLiteral("QA grade"),
			      compactJson({{QStringLiteral("image_path"), oldLut}}), &err),
	       QStringLiteral("LUT filter not added: %1").arg(err));
	expect(eng->setSceneTransitionOverride(b, QStringLiteral("Fade"), 700),
	       QStringLiteral("scene transition override not set"));
	eng->setCurrentScene(a);
	page->setSceneView(true);
	page->sceneSearch()->clear();
	m_window->showPage(QStringLiteral("scenes"));

	auto steps = std::make_shared<Chain>();

	// --- cards: counts, tally, transition, badges --------------------------------------------
	steps->then([=](auto next) {
		after(900, [=]() {
			QJsonObject s;
			const QVector<MissingAsset> missing = eng->missingAssets();
			QJsonArray owners;
			int sources = 0, filters = 0;
			for (const MissingAsset &m : missing) {
				owners.append(QStringLiteral("%1|%2|%3")
						      .arg(m.owner == MissingAsset::Owner::Filter ? QStringLiteral("filter")
											      : QStringLiteral("source"),
							   m.sourceName, m.filterName));
				sources += m.owner == MissingAsset::Owner::Source ? 1 : 0;
				filters += m.owner == MissingAsset::Owner::Filter ? 1 : 0;
			}
			s[QStringLiteral("missing")] = owners;
			expect(sources == 2 && filters == 1,
			       QStringLiteral("missing media: %1 source file(s), %2 filter file(s); expected 2 and 1")
				       .arg(sources)
				       .arg(filters));
			ui::SceneStageList *list = page->stageList();
			const ui::SceneCard *ca = cardNamed(list, kSceneA);
			const ui::SceneCard *cb = cardNamed(list, kSceneB);
			if (expect(ca && cb, QStringLiteral("scene cards missing"))) {
				s[QStringLiteral("cardA")] = cardJson(*ca);
				s[QStringLiteral("cardB")] = cardJson(*cb);
				expect(ca->sources == 3 && ca->hidden == 1 && ca->missingFiles == 2 && ca->program,
				       QStringLiteral("card A counts/tally wrong"));
				expect(cb->sources == 2 && cb->nested == 1 && cb->missingFiles == 1 && !cb->program,
				       QStringLiteral("card B counts/tally wrong"));
				expect(cb->ownTransition && cb->transition == QStringLiteral("Fade · 700 ms"),
				       QStringLiteral("card B transition: %1").arg(cb->transitionText()));
				expect(!ca->ownTransition, QStringLiteral("card A shows an own transition"));
				expect(ca->accessibleDescription().contains(QStringLiteral("2 missing files")) &&
					       ca->accessibleDescription().contains(QStringLiteral("On Program")),
				       QStringLiteral("card A accessible text: %1").arg(ca->accessibleDescription()));
			}
			expect(list->cardView() && list->isVisible() && list->visibleCount() == 2,
			       QStringLiteral("cards not shown"));
			expect(page->relinkButton()->isEnabled(), QStringLiteral("Relink disabled with missing media"));
			// No scroll trap: the list is exactly as tall as its cards.
			s[QStringLiteral("listHeight")] = list->height();
			s[QStringLiteral("cardHeight")] = list->cardHeight();
			expect(list->verticalScrollBar()->maximum() == 0, QStringLiteral("the scene list scrolls by itself"));
			s[QStringLiteral("screenshot")] = shot(m_window, QStringLiteral("scenes-stage-cards"));
			(*d)[QStringLiteral("cards")] = s;
			next();
		});
	});

	// --- search and the accessible list ------------------------------------------------------
	steps->then([=](auto next) {
		QJsonObject s;
		ui::SceneStageList *list = page->stageList();
		page->sceneSearch()->setText(QStringLiteral("stage b"));
		s[QStringLiteral("matchB")] = list->visibleCount();
		expect(list->visibleCount() == 1, QStringLiteral("search “stage b” shows %1").arg(list->visibleCount()));
		page->sceneSearch()->setText(QStringLiteral("nothing like this"));
		s[QStringLiteral("matchNone")] = list->visibleCount();
		expect(list->visibleCount() == 0 && !list->isVisible(), QStringLiteral("empty search still shows cards"));
		page->sceneSearch()->clear();
		page->setSceneView(false);
		after(400, [=]() mutable {
			s[QStringLiteral("listMode")] = !list->cardView();
			s[QStringLiteral("savedView")] = m_studio->settings().workspace.sceneView;
			expect(!list->cardView() && list->visibleCount() == 2, QStringLiteral("list view not shown"));
			expect(m_studio->settings().workspace.sceneView == QLatin1String("list"),
			       QStringLiteral("list view not kept in settings"));
			s[QStringLiteral("screenshot")] = shot(m_window, QStringLiteral("scenes-stage-list"));
			page->setSceneView(true);
			(*d)[QStringLiteral("searchAndList")] = s;
			next();
		});
	});

	// --- choosing a scene: Program without Studio Mode, Preview with it -----------------------
	steps->then([=](auto next) {
		ui::SceneStageList *list = page->stageList();
		emit list->itemActivated(list->item(list->rowOf(b)));
		after(500, [=]() {
			QJsonObject s;
			s[QStringLiteral("programIsB")] = eng->currentSceneUuid() == b;
			expect(eng->currentSceneUuid() == b, QStringLiteral("activating a card did not switch Program"));
			broadcast->setStudioMode(true);
			after(700, [=]() mutable {
				emit list->itemActivated(list->item(list->rowOf(a)));
				after(700, [=]() mutable {
					const ui::SceneCard *ca = cardNamed(list, kSceneA);
					const ui::SceneCard *cb = cardNamed(list, kSceneB);
					s[QStringLiteral("previewIsA")] = eng->previewSceneUuid() == a;
					s[QStringLiteral("programStillB")] = eng->currentSceneUuid() == b;
					expect(eng->previewSceneUuid() == a && eng->currentSceneUuid() == b,
					       QStringLiteral("Studio Mode: activation did not stage the scene in Preview"));
					expect(ca && cb && ca->preview && !ca->program && cb->program,
					       QStringLiteral("cards do not show Program and Preview"));
					s[QStringLiteral("screenshot")] = shot(m_window, QStringLiteral("scenes-stage-studio"));
					broadcast->setStudioMode(false);
					(*d)[QStringLiteral("choose")] = s;
					after(500, next);
				});
			});
		});
	});

	// --- relink: search, review, ambiguous held back, apply ------------------------------------
	auto dialog = std::make_shared<QPointer<ui::RelinkDialog>>();
	steps->then([=](auto next) {
		bool written = writePng(newLogo, Qt::white) && writePng(newLut, Qt::gray) && writePng(decoyLut, Qt::black) &&
			       writePng(badgeOne, Qt::red) && writePng(badgeTwo, Qt::blue);
		expect(written, QStringLiteral("QA media not written"));
		*dialog = page->openRelink();
		ui::RelinkDialog *dlg = *dialog;
		dlg->searchFolder(moved);
		waitFor([dialog]() { return *dialog && !(*dialog)->searching() && (*dialog)->proposedCount() > 0; }, 20000,
			[=](bool ok) {
				QJsonObject s;
				ui::RelinkDialog *dl = *dialog;
				if (!expect(ok && dl, QStringLiteral("the folder search did not finish")))
					return next();
				s[QStringLiteral("proposed")] = dl->proposedCount();
				s[QStringLiteral("checked")] = dl->checkedCount();
				s[QStringLiteral("status")] = dl->statusText();
				expect(dl->proposedCount() == 3, QStringLiteral("%1 proposals, expected 3").arg(dl->proposedCount()));
				expect(dl->checkedCount() == 2,
				       QStringLiteral("%1 rows checked, expected 2 (the ambiguous one waits)").arg(dl->checkedCount()));
				expect(dl->statusText().contains(QStringLiteral("Found 3 of 3")),
				       QStringLiteral("search report: %1").arg(dl->statusText()));
				s[QStringLiteral("screenshot")] = shot(dl, QStringLiteral("relink-review"));
				dl->apply();
				s[QStringLiteral("firstApply")] = dl->statusText();
				expect(dl->statusText().startsWith(QStringLiteral("Relinked 2 files.")) &&
					       dl->statusText().contains(QStringLiteral("1 still missing")),
				       QStringLiteral("first relink report: %1").arg(dl->statusText()));
				(*d)[QStringLiteral("relinkSearch")] = s;
				next();
			});
	});
	steps->then([=](auto next) {
		// The sources apply the new paths on their next video tick.
		waitFor([eng]() { return eng->missingAssets().size() == 1; }, 5000, [=](bool ok) {
			QJsonObject s;
			s[QStringLiteral("leftAfterFirst")] = int(eng->missingAssets().size());
			expect(ok, QStringLiteral("after the first relink %1 file(s) still missing, expected 1")
					   .arg(eng->missingAssets().size()));
			if (!eng->missingAssets().isEmpty())
				expect(eng->missingAssets().first().sourceName == QLatin1String("QA badge"),
				       QStringLiteral("the file left is not the ambiguous badge"));
			s[QStringLiteral("logoFile")] = QFileInfo(settingString(eng, logo, QStringLiteral("file"))).fileName();
			expect(samePath(settingString(eng, logo, QStringLiteral("file"))) == samePath(newLogo),
			       QStringLiteral("the logo does not point at the moved file"));
			// Confirm the ambiguous row the way the user does: tick it, relink.
			ui::RelinkDialog *dl = *dialog;
			if (dl) {
				QTreeWidget *t = dl->table();
				for (int i = 0; i < t->topLevelItemCount(); ++i)
					if (t->topLevelItem(i)->text(0).contains(QStringLiteral("QA badge")))
						t->topLevelItem(i)->setCheckState(0, Qt::Checked);
				dl->apply();
				s[QStringLiteral("secondApply")] = dl->statusText();
				expect(dl->statusText().startsWith(QStringLiteral("Relinked 1 file.")),
				       QStringLiteral("second relink report: %1").arg(dl->statusText()));
			}
			waitFor([eng]() { return eng->missingAssets().isEmpty(); }, 5000, [=](bool none) mutable {
				expect(none, QStringLiteral("files still missing after relinking all"));
				const QString badgeFile = settingString(eng, badge, QStringLiteral("file"));
				s[QStringLiteral("badgeFolder")] = QFileInfo(badgeFile).dir().dirName();
				expect(samePath(badgeFile) == samePath(badgeOne) || samePath(badgeFile) == samePath(badgeTwo),
				       QStringLiteral("the badge was not relinked to a found file"));
				after(400, [=]() mutable {
					const ui::SceneCard *ca = cardNamed(page->stageList(), kSceneA);
					expect(ca && ca->missingFiles == 0, QStringLiteral("card A still shows missing files"));
					expect(!page->relinkButton()->isEnabled(),
					       QStringLiteral("Relink still enabled with nothing missing"));
					if (ui::RelinkDialog *dl = *dialog) {
						s[QStringLiteral("screenshot")] = shot(dl, QStringLiteral("relink-done"));
						dl->close();
					}
					s[QStringLiteral("cardsScreenshot")] = shot(m_window, QStringLiteral("scenes-stage-relinked"));
					(*d)[QStringLiteral("relinkApply")] = s;
					next();
				});
			});
		});
	});

	// --- the log has counts, never the paths --------------------------------------------------
	steps->then([=](auto next) {
		auto readLog = []() {
			QFile f(log::currentLogFile());
			return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
		};
		waitFor([readLog]() { return readLog().contains(QStringLiteral("[scenes] relink:")); }, 6000,
			[=](bool logged) {
				// libobs itself names a file it cannot open when a source
				// loads (as in OBS Studio); the relink lines and the new
				// locations must never appear.
				const QString text = readLog();
				bool pathInRelinkLines = false;
				for (const QString &line : text.split(QLatin1Char('\n')))
					if (line.contains(QStringLiteral("[scenes]")) &&
					    (line.contains(QStringLiteral("scene-media"), Qt::CaseInsensitive) ||
					     line.contains(QStringLiteral(":/")) || line.contains(QStringLiteral(":\\"))))
						pathInRelinkLines = true;
				const bool newPathsLogged = text.contains(QStringLiteral("scene-media/moved"), Qt::CaseInsensitive) ||
							    text.contains(QStringLiteral("scene-media\\moved"), Qt::CaseInsensitive);
				QJsonObject s;
				s[QStringLiteral("relinkLogged")] = logged;
				s[QStringLiteral("pathInRelinkLines")] = pathInRelinkLines;
				s[QStringLiteral("newPathsLogged")] = newPathsLogged;
				expect(logged, QStringLiteral("the relink is not in the log"));
				expect(!pathInRelinkLines, QStringLiteral("a relink log line contains a path"));
				expect(!newPathsLogged, QStringLiteral("the log contains a relinked location"));
				(*d)[QStringLiteral("log")] = s;
				next();
			});
	});

	// --- saved: reopening keeps the relinked paths ----------------------------------------------
	steps->then([=](auto next) {
		QString e;
		expect(m_studio->saveCollectionNow(&e), QStringLiteral("collection not saved: %1").arg(e));
		{
			// The LUT filter must point at the moved file, not at the decoy
			// with the same name (QAX-2). Filter settings are read from the
			// saved collection, the only place the engine API exposes them.
			QFile f(m_studio->collectionPath(kCollection));
			QString saved = f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
			const QString text = QDir::fromNativeSeparators(saved.replace(QStringLiteral("\\\\"), QStringLiteral("/")));
			const bool toNew = text.contains(QDir::fromNativeSeparators(newLut), Qt::CaseInsensitive);
			const bool toDecoy = text.contains(QDir::fromNativeSeparators(decoyLut), Qt::CaseInsensitive);
			(*d)[QStringLiteral("lutRelink")] =
				QJsonObject{{QStringLiteral("pointsAtMovedFile"), toNew}, {QStringLiteral("pointsAtDecoy"), toDecoy}};
			expect(toNew && !toDecoy, QStringLiteral("the LUT filter does not point at the moved file"));
		}
		const QString other = previous.isEmpty() || previous == kCollection ? QString() : previous;
		if (!other.isEmpty())
			m_studio->openCollection(other, &e);
		else
			m_studio->createCollection(QStringLiteral("QA Stage Manager other"), false, &e);
		after(600, [=]() {
			QString e2;
			expect(m_studio->openCollection(kCollection, &e2), QStringLiteral("QA collection not reopened: %1").arg(e2));
			after(900, [=]() {
				QJsonObject s;
				s[QStringLiteral("missingAfterReopen")] = int(eng->missingAssets().size());
				expect(eng->missingAssets().isEmpty(),
				       QStringLiteral("%1 file(s) missing after reopening").arg(eng->missingAssets().size()));
				int lut = 0;
				for (const SceneInfo &sc : eng->scenes())
					if (sc.name == kSceneB)
						for (const SceneItemInfo &i : eng->sceneItems(sc.uuid))
							if (i.name == QLatin1String("QA panel"))
								lut = int(eng->filters(i.sourceUuid).size());
				s[QStringLiteral("panelFilters")] = lut;
				expect(lut == 1, QStringLiteral("the LUT filter did not survive the reopen"));
				(*d)[QStringLiteral("reopen")] = s;
				next();
			});
		});
	});

	steps->done = [=]() {
		page->setSceneView(true);
		if (!previous.isEmpty() && previous != kCollection) {
			QString e;
			m_studio->openCollection(previous, &e);
		}
		if (problems->isEmpty())
			pass(QStringLiteral("Scenes stage manager: cards show counts, tally, transition and missing-media "
					    "badges; search, list view and Program/Preview choosing work; relink finds moved "
					    "files, holds the ambiguous one for confirmation, reports, logs no paths and "
					    "survives a reopen"),
			     *d);
		else
			fail(problems->join(QStringLiteral("; ")), *d);
	};
	steps->run();
}

} // namespace spindle::qa

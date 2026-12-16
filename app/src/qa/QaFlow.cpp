// SPDX-License-Identifier: GPL-2.0-or-later
//
// Stage 4 QA: the automation Flow editor, in the isolated QA config.
//
// - A rule built in the Flow (name, trigger, conditions, four actions) holds
//   the values its controls show; add, move (buttons, keyboard shortcut
//   objects and a drop on the action list), remove, undo and redo edit one
//   typed draft; nothing is saved before Save, and a new rule is saved off.
// - The List view's rule dialog reads the saved rule back unchanged, and the
//   Flow opens every starter (saved through the dialog's model) without
//   changing it: one model, the same meaning in both views.
// - Leaving a changed draft (another view, another rule, quitting) asks first;
//   Keep editing keeps it, Discard drops it and nothing reaches the rules file.
// - On/off acts at once, outside undo.
// - Trace while armed stays a dry run: the program scene and the source do
//   not change, the bot sends nothing, and each card shows what it would do.
// - A new rule with an id of its own still counts against the rule limit.
// - S4-09: a rule naming a scene that no longer exists keeps the scene's
//   remembered name in the List dialog (not "(missing scene)").
// - S4-10: a 32.3 s wait is saved as 32300 ms.

#include "qa/QaRunner.hpp"

#include "qa/QaChain.hpp"

#include "app/Studio.hpp"
#include "automation/Automation.hpp"
#include "automation/AutomationEngine.hpp"
#include "automation/Rewards.hpp"
#include "engine/BroadcastEngine.hpp"
#include "ui/MainWindow.hpp"
#include "ui/automation/AutomationPage.hpp"
#include "ui/automation/RuleDialog.hpp"
#include "ui/automation/RuleFlow.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QSpinBox>
#include <QToolButton>
#include <QTreeWidget>

#include <memory>

namespace spindle::qa {

using namespace automation;

namespace {

// Bot chat recorder: nothing can reach Twitch from this step.
class FlowOutlet final : public TwitchOutlet {
public:
	QStringList sent;
	bool fixture() const override { return true; }
	QString chatBlocker() const override { return QString(); }
	void sendBotChat(const QString &text, Done done) override
	{
		sent << text;
		QTimer::singleShot(30, qApp, [done]() {
			twitch::HelixResult r;
			r.ok = true;
			r.httpStatus = 200;
			done(r);
		});
	}
	QString botUserId() const override { return QStringLiteral("qa-flow-bot"); }
	QString broadcasterId() const override { return QStringLiteral("qa-flow-broadcaster"); }
};

template <typename T> T *byName(QWidget *root, const QString &accessibleName)
{
	for (T *w : root->findChildren<T *>())
		if (w->accessibleName() == accessibleName && w->isVisibleTo(root))
			return w;
	return nullptr;
}

QStringList types(const Rule &r)
{
	QStringList out;
	for (const Action &a : r.actions)
		out << a.type;
	return out;
}

QString compact(const Rule &r)
{
	return QString::fromUtf8(QJsonDocument(toJson(r)).toJson(QJsonDocument::Compact));
}

} // namespace

void QaRunner::stepStage4Flow()
{
	m_watchdog.start(150000);
	engine::BroadcastEngine *eng = m_studio->engine();
	AutomationEngine *ae = AutomationEngine::instance();
	RewardsService *rs = RewardsService::instance();
	auto *page = qobject_cast<ui::AutomationPage *>(m_window->page(QStringLiteral("automation")));
	if (!eng || !ae || !page || !page->ruleFlow())
		return fail(QStringLiteral("broadcast engine, automation engine or the automation page missing"));
	if (eng->outputsActive())
		return fail(QStringLiteral("an output is active before the flow step"));
	ui::RuleFlow *flow = page->ruleFlow();

	auto d = std::make_shared<QJsonObject>();
	auto problems = std::make_shared<QStringList>();
	auto expect = [problems](bool ok, const QString &what) {
		if (!ok)
			problems->append(what);
		return ok;
	};
	(*d)[QStringLiteral("modeAtStart")] = modeKey(ae->mode());
	expect(ae->mode() != Mode::Armed, QStringLiteral("automation was armed at start"));

	auto outletOwned = std::make_unique<FlowOutlet>();
	FlowOutlet *outlet = outletOwned.get();
	ae->qaUseOutlet(std::move(outletOwned));
	if (!ae->usingFixture())
		return fail(QStringLiteral("QA outlet not in place; stopped before anything could reach Twitch"));
	for (const Rule &r : ae->rules())
		ae->removeRule(r.id);
	ae->clearAudit();
	ae->setMode(Mode::DryRun);

	QString err;
	const QString startScene = eng->currentSceneUuid();
	const QString sceneA = eng->createScene(QStringLiteral("QA flow A"), &err);
	const QString sceneB = eng->createScene(QStringLiteral("QA flow B"), &err);
	if (sceneA.isEmpty() || sceneB.isEmpty())
		return fail(QStringLiteral("QA scenes not created: %1").arg(err), *d);
	auto color = [&](const QString &scene, const QString &name, quint32 argb) {
		return eng->addSource(scene, QStringLiteral("color_source"), name,
				      QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("color"), double(argb)},
										  {QStringLiteral("width"), 320},
										  {QStringLiteral("height"), 180}})
							       .toJson(QJsonDocument::Compact)),
				      &err);
	};
	color(sceneA, QStringLiteral("QA flow backdrop"), 0xFF2A2236u);
	const qint64 badge = color(sceneA, QStringLiteral("QA flow badge"), 0xFFC9B5EEu);
	color(sceneB, QStringLiteral("QA flow backdrop B"), 0xFF22362Au);
	eng->setItemVisible(sceneA, badge, false);
	eng->setCurrentScene(sceneA);
	auto badgeVisible = [eng, sceneA, badge]() {
		for (const engine::SceneItemInfo &it : eng->sceneItems(sceneA))
			if (it.id == badge)
				return it.visible;
		return false;
	};

	auto id = std::make_shared<QString>();
	auto chain = std::make_shared<Chain>();

	// 1. A new rule, built in the Flow.
	chain->then([=](std::function<void()> next) {
		m_window->showMaximized();
		m_window->showPage(QStringLiteral("automation"));
		page->showTab(QStringLiteral("rules"));
		expect(page->setRulesView(true), QStringLiteral("could not switch to the Flow view"));
		after(400, [=]() {
			expect(flow->newRule(), QStringLiteral("newRule refused"));
			QJsonObject s;
			s[QStringLiteral("isNew")] = flow->isNew();
			s[QStringLiteral("dirtyUntouched")] = flow->isDirty();
			s[QStringLiteral("saveEnabledUntouched")] = flow->saveButton()->isEnabled();
			s[QStringLiteral("switchEnabledForNew")] = flow->enabledBox()->isEnabled();
			s[QStringLiteral("railNewItem")] = flow->rail()->currentItem() ? flow->rail()->currentItem()->text()
										      : QString();
			expect(flow->isNew() && !flow->isDirty() && !flow->saveButton()->isEnabled(),
			       QStringLiteral("an untouched new rule looked changed or saveable"));
			expect(!flow->enabledBox()->isEnabled(), QStringLiteral("a new rule's on/off switch was enabled"));

			flow->setName(QStringLiteral("QA flow raid"));
			flow->setTrigger(QStringLiteral("raid"));
			auto *amount = byName<QSpinBox>(flow, QStringLiteral("At least"));
			auto *scene = byName<QComboBox>(flow, QStringLiteral("Only while this scene is on program"));
			if (expect(amount && scene, QStringLiteral("amount or scene condition not shown for a raid"))) {
				amount->setValue(5);
				scene->setCurrentIndex(scene->findData(sceneA));
			}
			flow->addAction(kActScene);
			flow->addAction(kActWait);
			flow->addAction(kActSource);
			flow->addAction(kActReply);
			s[QStringLiteral("cards")] = flow->actionCount();
			// The controls of each card write the draft.
			if (auto *to = byName<QComboBox>(flow->actionCard(0), QStringLiteral("Scene to switch to")))
				to->setCurrentIndex(to->findData(sceneB));
			if (auto *wait = byName<QDoubleSpinBox>(flow->actionCard(1), QStringLiteral("Wait, in seconds")))
				wait->setValue(32.3);
			if (auto *in = byName<QComboBox>(flow->actionCard(2), QStringLiteral("Scene of the source")))
				in->setCurrentIndex(in->findData(sceneA));
			if (auto *src = byName<QComboBox>(flow->actionCard(2), QStringLiteral("Source to show or hide")))
				src->setCurrentIndex(src->findData(QVariant::fromValue<qlonglong>(badge)));
			if (auto *back = byName<QSpinBox>(flow->actionCard(2), QStringLiteral("Put back after")))
				back->setValue(5);
			if (auto *reply = byName<QLineEdit>(flow->actionCard(3), QStringLiteral("Bot reply")))
				reply->setText(QStringLiteral("Welcome in, raiders of {user}!"));
			const Rule r = flow->draft();
			s[QStringLiteral("types")] = QJsonArray::fromStringList(types(r));
			s[QStringLiteral("waitMs")] = r.actions.size() > 1 ? r.actions[1].durationMs : -1;
			s[QStringLiteral("draft")] = compact(r);
			expect(types(r) == QStringList({kActScene, kActWait, kActSource, kActReply}),
			       QStringLiteral("actions not in the order added"));
			expect(r.trigger.kind == QLatin1String("raid") && r.when.minAmount == 5 && r.when.sceneUuid == sceneA,
			       QStringLiteral("trigger or conditions not in the draft"));
			expect(r.actions.size() == 4 && r.actions[0].sceneUuid == sceneB && r.actions[2].itemId == badge &&
				       r.actions[2].durationMs == 5000 && r.actions[3].text.contains(QLatin1String("{user}")),
			       QStringLiteral("action controls did not write the draft"));
			expect(r.actions.size() > 1 && r.actions[1].durationMs == 32300,
			       QStringLiteral("S4-10: a 32.3 s wait was not 32300 ms"));
			expect(flow->isDirty() && flow->saveButton()->isEnabled(), QStringLiteral("a valid draft was not saveable"));
			expect(ae->rules().isEmpty(), QStringLiteral("something was saved before Save"));
			(*d)[QStringLiteral("build")] = s;
			next();
		});
	});

	// 2. Reorder, remove, undo, redo; buttons, shortcuts and a drop.
	chain->then([=](std::function<void()> next) {
		QJsonObject s;
		const QStringList start = types(flow->draft());
		flow->moveAction(1, 3);
		s[QStringLiteral("afterMove")] = QJsonArray::fromStringList(types(flow->draft()));
		expect(types(flow->draft()) == QStringList({kActScene, kActSource, kActReply, kActWait}),
		       QStringLiteral("moveAction(1, 3) wrong"));
		flow->undo();
		expect(types(flow->draft()) == start, QStringLiteral("undo did not restore the order"));
		flow->redo();
		expect(types(flow->draft()) != start, QStringLiteral("redo did not move again"));
		flow->undo();
		flow->removeAction(1);
		expect(flow->actionCount() == 3, QStringLiteral("remove did not remove"));
		flow->undo();
		expect(types(flow->draft()) == start && flow->draft().actions[1].durationMs == 32300,
		       QStringLiteral("undo of remove did not bring the wait back"));
		// Buttons on the card.
		if (auto *down = flow->actionCard(0)->findChild<QToolButton *>(QStringLiteral("FlowDown"))) {
			s[QStringLiteral("downName")] = down->accessibleName();
			down->click();
		}
		expect(types(flow->draft()) == QStringList({kActWait, kActScene, kActSource, kActReply}),
		       QStringLiteral("the Move down button did not move"));
		if (auto *up = flow->actionCard(1)->findChild<QToolButton *>(QStringLiteral("FlowUp")))
			up->click();
		expect(types(flow->draft()) == start, QStringLiteral("the Move up button did not move back"));
		// Every card has the keyboard equivalents.
		int keyed = 0;
		for (int i = 0; i < flow->actionCount(); ++i) {
			bool hasUp = false, hasDown = false;
			for (QShortcut *sc : flow->actionCard(i)->findChildren<QShortcut *>()) {
				hasUp |= sc->key() == QKeySequence(Qt::CTRL | Qt::Key_Up) &&
					 sc->context() == Qt::WidgetWithChildrenShortcut;
				hasDown |= sc->key() == QKeySequence(Qt::CTRL | Qt::Key_Down) &&
					   sc->context() == Qt::WidgetWithChildrenShortcut;
			}
			keyed += hasUp && hasDown ? 1 : 0;
		}
		s[QStringLiteral("cardsWithCtrlUpDown")] = keyed;
		expect(keyed == flow->actionCount(), QStringLiteral("a card lacks Ctrl+Up / Ctrl+Down"));
		QStringList names;
		for (int i = 0; i < flow->actionCount(); ++i)
			for (QToolButton *b : flow->actionCard(i)->findChildren<QToolButton *>())
				names << b->accessibleName();
		s[QStringLiteral("buttonNames")] = QJsonArray::fromStringList(names);
		expect(names.contains(QStringLiteral("Move action 2 up")) && names.contains(QStringLiteral("Remove action 4")),
		       QStringLiteral("card buttons lack numbered accessible names"));

		// A drop of the first card below the third one's middle: it ends third.
		after(200, [=]() mutable {
			QWidget *area = flow->actionsArea();
			QMimeData mime;
			mime.setData(QStringLiteral("application/x-spindle-flow-action"), QByteArray("0"));
			const QPoint p(area->width() / 2, flow->actionCard(2)->geometry().center().y() + 6);
			QDragEnterEvent enter(p, Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
			QCoreApplication::sendEvent(area, &enter);
			QDragMoveEvent move(p, Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
			QCoreApplication::sendEvent(area, &move);
			const QFrame *dropLine = area->findChild<QFrame *>(QStringLiteral("FlowDropLine"));
			const bool lineShown = dropLine && dropLine->isVisible(); // missing: a failed check, not a crash (QAX-9)
			QDropEvent drop(QPointF(p), Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
			QCoreApplication::sendEvent(area, &drop);
			s[QStringLiteral("dropAccepted")] = enter.isAccepted() && drop.isAccepted();
			s[QStringLiteral("dropLineShown")] = lineShown;
			s[QStringLiteral("afterDrop")] = QJsonArray::fromStringList(types(flow->draft()));
			expect(types(flow->draft()) == QStringList({kActWait, kActSource, kActScene, kActReply}),
			       QStringLiteral("the drop did not move the first action to third"));
			expect(lineShown, QStringLiteral("no drop line while dragging"));
			flow->undo();
			expect(types(flow->draft()) == start, QStringLiteral("undo of the drop wrong"));
			// A foreign drag is not taken.
			QMimeData text;
			text.setText(QStringLiteral("hello"));
			QDragEnterEvent foreign(p, Qt::CopyAction, &text, Qt::LeftButton, Qt::NoModifier);
			foreign.setAccepted(false);
			QCoreApplication::sendEvent(area, &foreign);
			s[QStringLiteral("foreignDragAccepted")] = foreign.isAccepted();
			expect(!foreign.isAccepted(), QStringLiteral("a text drag was accepted on the action list"));
			// The redemption step is offered only for a reward trigger.
			(*d)[QStringLiteral("edit")] = s;
			next();
		});
	});

	// 3. Save: a new rule is saved off; the List dialog reads it back unchanged.
	chain->then([=](std::function<void()> next) {
		QJsonObject s;
		const Mode modeBefore = ae->mode();
		QString why;
		const bool saved = flow->save(&why);
		*id = flow->currentId();
		const auto r = ae->rule(*id);
		s[QStringLiteral("saved")] = saved;
		s[QStringLiteral("why")] = why;
		s[QStringLiteral("enabledAfterSave")] = r && r->enabled;
		s[QStringLiteral("dirtyAfterSave")] = flow->isDirty();
		expect(saved && r && !flow->isNew() && !flow->isDirty(), QStringLiteral("save failed: %1").arg(why));
		expect(r && !r->enabled, QStringLiteral("a new rule was saved turned on"));
		expect(ae->mode() == modeBefore && ae->mode() != Mode::Armed, QStringLiteral("saving changed the mode"));
		if (r) {
			ui::RuleDialog dlg(ae, rs, *r, false, m_window);
			const bool same = compact(dlg.rule()) == compact(*r);
			s[QStringLiteral("dialogReadsSame")] = same;
			if (!same) {
				s[QStringLiteral("flowSaved")] = compact(*r);
				s[QStringLiteral("dialogRead")] = compact(dlg.rule());
			}
			expect(same, QStringLiteral("the List dialog does not read the Flow's rule the same"));
			expect(r->actions.size() == 4 && r->actions[1].durationMs == 32300,
			       QStringLiteral("the saved wait is not 32300 ms"));
		}
		// Every starter (made by the model the dialog uses) opens unchanged.
		QJsonArray starters;
		for (const Starter &st : automation::starters()) {
			if (st.rule.isCommand())
				continue;
			const QString sid = ae->addStarter(st.key);
			const bool opened = flow->openRule(sid);
			const bool dirty = flow->isDirty();
			starters.append(QJsonObject{{QStringLiteral("key"), st.key},
						    {QStringLiteral("opened"), opened},
						    {QStringLiteral("dirty"), dirty},
						    {QStringLiteral("cards"), flow->actionCount()}});
			expect(opened && !dirty, QStringLiteral("starter %1 changed just by opening it").arg(st.key));
			ae->removeRule(sid);
		}
		s[QStringLiteral("starters")] = starters;
		expect(flow->openRule(*id), QStringLiteral("could not reopen the QA rule"));
		// List and back keeps the same rule open.
		expect(page->setRulesView(false) && !page->rulesFlowView(), QStringLiteral("could not switch to List"));
		auto *tree = page->findChild<QTreeWidget *>(QStringLiteral("AutomationRules"));
		const QString listed = tree && tree->currentItem() ? tree->currentItem()->text(1) : QString();
		s[QStringLiteral("listSelected")] = listed;
		expect(listed == QLatin1String("QA flow raid"), QStringLiteral("the List did not select the Flow's rule"));
		expect(page->setRulesView(true) && flow->currentId() == *id,
		       QStringLiteral("back in the Flow, the rule was not open"));
		(*d)[QStringLiteral("save")] = s;
		next();
	});

	// 4. Leaving a changed draft asks: Keep editing, then Discard.
	chain->then([=](std::function<void()> next) {
		auto s = std::make_shared<QJsonObject>();
		flow->setName(QStringLiteral("QA flow raid (edited)"));
		auto answer = [=](const char *button) {
			QTimer::singleShot(400, this, [=]() {
				auto *dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget());
				if (!dlg || dlg->objectName() != QLatin1String("FlowSettleDialog")) {
					problems->append(QStringLiteral("no unsaved-changes question"));
					if (dlg)
						dlg->reject();
					return;
				}
				if (!(*s).contains(QStringLiteral("shot")))
					(*s)[QStringLiteral("shot")] = shot(dlg, QStringLiteral("flow-unsaved-question"));
				auto *keep = dlg->findChild<QPushButton *>(QStringLiteral("FlowSettleKeep"));
				(*s)[QStringLiteral("keepIsDefault")] = keep && keep->isDefault();
				if (auto *b = dlg->findChild<QPushButton *>(QLatin1String(button)))
					b->click();
				else
					dlg->reject();
			});
		};
		answer("FlowSettleKeep");
		const bool left = page->setRulesView(false);
		(*s)[QStringLiteral("keepLeft")] = left;
		expect(!left && page->rulesFlowView() && flow->isDirty(),
		       QStringLiteral("Keep editing did not keep the draft in the Flow"));
		answer("FlowSettleDiscard");
		const bool left2 = page->setRulesView(false);
		(*s)[QStringLiteral("discardLeft")] = left2;
		const auto r = ae->rule(*id);
		expect(left2 && !page->rulesFlowView() && r && r->name == QLatin1String("QA flow raid"),
		       QStringLiteral("Discard did not leave, or the change reached the rules file"));
		expect(page->setRulesView(true), QStringLiteral("could not return to the Flow"));
		expect(!flow->isDirty() && flow->draft().name == QLatin1String("QA flow raid"),
		       QStringLiteral("the discarded change is still in the Flow"));
		(*s)[QStringLiteral("keepIsDefault")] = (*s).value(QStringLiteral("keepIsDefault"));
		expect((*s).value(QStringLiteral("keepIsDefault")).toBool(),
		       QStringLiteral("Keep editing is not the default button"));
		(*d)[QStringLiteral("unsaved")] = *s;
		next();
	});

	// 4b. Quitting with a changed draft asks the same question; Keep editing keeps the window.
	chain->then([=](std::function<void()> next) {
		QJsonObject s;
		flow->setName(QStringLiteral("QA flow raid (before quit)"));
		auto asked = std::make_shared<bool>(false);
		QTimer::singleShot(400, this, [=]() {
			auto *dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget());
			if (dlg && dlg->objectName() == QLatin1String("FlowSettleDialog")) {
				*asked = true;
				if (auto *keep = dlg->findChild<QPushButton *>(QStringLiteral("FlowSettleKeep")))
					keep->click();
			} else if (dlg) {
				dlg->reject();
			}
		});
		m_window->close();
		s[QStringLiteral("askedOnQuit")] = *asked;
		s[QStringLiteral("windowStillOpen")] = m_window->isVisible();
		s[QStringLiteral("draftKept")] = flow->isDirty();
		expect(*asked && m_window->isVisible() && flow->isDirty(),
		       QStringLiteral("quitting with unsaved Flow changes did not ask, or did not keep them"));
		flow->revert();
		expect(!flow->isDirty(), QStringLiteral("revert after the quit question left changes"));
		(*d)[QStringLiteral("quit")] = s;
		next();
	});

	// 5. On/off acts at once and stays out of undo.
	chain->then([=](std::function<void()> next) {
		QJsonObject s;
		flow->enabledBox()->setChecked(true);
		const auto on = ae->rule(*id);
		s[QStringLiteral("enabledAtOnce")] = on && on->enabled;
		expect(on && on->enabled, QStringLiteral("the switch did not turn the saved rule on"));
		expect(!flow->isDirty(), QStringLiteral("turning on made the draft look changed"));
		flow->setName(QStringLiteral("QA flow raid 2"));
		flow->undo();
		const auto still = ae->rule(*id);
		s[QStringLiteral("enabledAfterUndo")] = still && still->enabled && flow->draft().enabled;
		expect(still && still->enabled && flow->draft().enabled, QStringLiteral("undo touched the on/off switch"));
		expect(ae->mode() != Mode::Armed, QStringLiteral("turning a rule on armed automation"));
		(*d)[QStringLiteral("switch")] = s;
		next();
	});

	// 6. Trace while armed: a dry run, step by step on the cards.
	chain->then([=](std::function<void()> next) {
		QString why;
		eng->setCurrentScene(sceneA);
		expect(ae->arm(&why), QStringLiteral("QA could not arm: %1").arg(why));
		const QString programBefore = eng->currentSceneUuid();
		const bool badgeBefore = badgeVisible();
		const int sentBefore = int(outlet->sent.size());
		QString traceWhy;
		const bool started = flow->trace(&traceWhy);
		expect(started, QStringLiteral("trace refused: %1").arg(traceWhy));
		waitFor([=]() { return !flow->actionTrace(3).isEmpty(); }, 8000, [=](bool ok) {
			QJsonObject s;
			QJsonArray badges;
			for (int i = 0; i < flow->actionCount(); ++i)
				badges.append(flow->actionTrace(i));
			s[QStringLiteral("badges")] = badges;
			s[QStringLiteral("summary")] = flow->traceSummary();
			s[QStringLiteral("programUnchanged")] = eng->currentSceneUuid() == programBefore;
			s[QStringLiteral("badgeUnchanged")] = badgeVisible() == badgeBefore;
			s[QStringLiteral("botSent")] = int(outlet->sent.size()) - sentBefore;
			const QVector<AuditEntry> log = ae->audit();
			const AuditEntry e = log.isEmpty() ? AuditEntry() : log.first();
			s[QStringLiteral("entryMode")] = e.mode;
			s[QStringLiteral("entryOutcome")] = e.outcome;
			s[QStringLiteral("entryNote")] = e.note;
			s[QStringLiteral("entryTest")] = e.test;
			expect(ok, QStringLiteral("the trace never reached the cards"));
			expect(eng->currentSceneUuid() == programBefore && badgeVisible() == badgeBefore,
			       QStringLiteral("a trace while armed changed the program"));
			expect(int(outlet->sent.size()) == sentBefore, QStringLiteral("a trace sent a bot message"));
			expect(e.mode == QLatin1String("dry run") && e.outcome == QLatin1String("dry run") && e.test &&
				       e.note.startsWith(QLatin1String("Trace")),
			       QStringLiteral("the trace was not logged as a TEST dry run"));
			bool allWould = flow->actionCount() == 4;
			for (int i = 0; i < flow->actionCount(); ++i)
				allWould &= flow->actionTrace(i) == QLatin1String("Would run");
			expect(allWould, QStringLiteral("cards do not all read Would run"));
			s[QStringLiteral("shot")] = shot(m_window, QStringLiteral("flow-traced"));
			// An unsaved change is traced as such, and a later edit marks it out of date.
			flow->setName(QStringLiteral("QA flow raid, traced unsaved"));
			flow->trace();
			waitFor([=]() { return !flow->actionTrace(0).isEmpty(); }, 8000, [=](bool ok2) mutable {
				const QVector<AuditEntry> log2 = ae->audit();
				s[QStringLiteral("unsavedNote")] = log2.isEmpty() ? QString() : log2.first().note;
				expect(ok2 && !log2.isEmpty() &&
					       log2.first().note.startsWith(QLatin1String("Trace of unsaved changes.")),
				       QStringLiteral("a trace of unsaved changes was not marked so"));
				flow->addAction(kActWait);
				s[QStringLiteral("staleSummary")] = flow->traceSummary();
				s[QStringLiteral("staleBadge")] = flow->actionTrace(0);
				expect(flow->traceSummary().contains(QLatin1String("Out of date")) && flow->actionTrace(0).isEmpty(),
				       QStringLiteral("an edited draft still showed the old trace"));
				flow->revert();
				ae->disarm();
				expect(ae->mode() == Mode::DryRun, QStringLiteral("disarm did not return to dry run"));
				(*d)[QStringLiteral("trace")] = s;
				next();
			});
		});
	});

	// 7. The rule limit holds for a new rule with an id of its own.
	chain->then([=](std::function<void()> next) {
		QJsonObject s;
		QStringList fillers;
		Rule filler;
		filler.trigger.kind = QStringLiteral("manual");
		Action w;
		w.type = kActWait;
		w.durationMs = 500;
		filler.actions << w;
		while (ae->rules().size() < kMaxRules) {
			filler.name = QStringLiteral("QA filler %1").arg(fillers.size() + 1);
			QString fid;
			if (!ae->saveRule(filler, nullptr, &fid))
				break;
			fillers << fid;
		}
		s[QStringLiteral("rules")] = int(ae->rules().size());
		Rule extra = filler;
		extra.id = QStringLiteral("qa-flow-preset-id");
		extra.name = QStringLiteral("QA one too many");
		QString why;
		const bool engineTook = ae->saveRule(extra, &why);
		s[QStringLiteral("engineTookPresetId")] = engineTook;
		s[QStringLiteral("engineWhy")] = why;
		expect(!engineTook && ae->rules().size() == kMaxRules,
		       QStringLiteral("a new rule with its own id went past the limit"));
		// The same through the Flow.
		flow->newRule();
		flow->setName(QStringLiteral("QA one too many (flow)"));
		flow->addAction(kActWait);
		QString why2;
		const bool flowTook = flow->save(&why2);
		s[QStringLiteral("flowTook")] = flowTook;
		s[QStringLiteral("flowWhy")] = why2;
		expect(!flowTook && flow->isNew() && ae->rules().size() == kMaxRules,
		       QStringLiteral("the Flow saved past the limit"));
		flow->revert();
		for (const QString &f : fillers)
			ae->removeRule(f);
		(*d)[QStringLiteral("limit")] = s;
		next();
	});

	// 8. S4-09: a missing scene keeps its remembered name; a reward shows its id.
	chain->then([=](std::function<void()> next) {
		QJsonObject s;
		Rule r;
		r.name = QStringLiteral("QA missing scene");
		r.trigger.kind = QStringLiteral("redemption");
		r.trigger.rewardId = QStringLiteral("qa-flow-reward-0001");
		r.trigger.rewardTitle = QStringLiteral("QA reward");
		Action a;
		a.type = kActScene;
		a.sceneUuid = QStringLiteral("qa-flow-missing-scene");
		a.sceneName = QStringLiteral("Old BRB");
		r.actions << a;
		QString sid, why;
		expect(ae->saveRule(r, &why, &sid), QStringLiteral("missing-scene rule not saved: %1").arg(why));
		const auto saved = ae->rule(sid);
		if (saved) {
			ui::RuleDialog dlg(ae, rs, *saved, false, m_window);
			s[QStringLiteral("dialogSceneName")] = dlg.rule().actions.value(0).sceneName;
			expect(dlg.rule().actions.value(0).sceneName == QLatin1String("Old BRB"),
			       QStringLiteral("S4-09: the dialog replaced the remembered scene name"));
		}
		expect(flow->openRule(sid) && !flow->isDirty(), QStringLiteral("the Flow changed a missing-scene rule on open"));
		auto *box = byName<QComboBox>(flow->actionCard(0), QStringLiteral("Scene to switch to"));
		s[QStringLiteral("flowShows")] = box ? box->currentText() : QString();
		expect(box && box->currentText() == QLatin1String("Old BRB (missing)"),
		       QStringLiteral("the Flow does not name the missing scene"));
		s[QStringLiteral("rewardId")] = flow->rewardIdLabel()->text();
		s[QStringLiteral("rewardIdSelectable")] =
			bool(flow->rewardIdLabel()->textInteractionFlags() & Qt::TextSelectableByMouse);
		expect(flow->rewardIdLabel()->isVisibleTo(flow) &&
			       flow->rewardIdLabel()->text().contains(QLatin1String("qa-flow-reward-0001")),
		       QStringLiteral("the reward's immutable id is not shown"));
		s[QStringLiteral("problems")] = flow->problemsText();
		expect(flow->problemsText().contains(QLatin1String("Old BRB")),
		       QStringLiteral("the missing scene is not named in the problems"));
		ae->removeRule(sid);
		(*d)[QStringLiteral("missing")] = s;
		next();
	});

	// 9. Screenshots: the QA rule at full size and in a small window.
	chain->then([=](std::function<void()> next) {
		flow->openRule(*id);
		after(300, [=]() {
			(*d)[QStringLiteral("shotFull")] = shot(m_window, QStringLiteral("flow-full"));
			m_window->showNormal();
			m_window->resize(1100, 680);
			after(500, [=]() {
				(*d)[QStringLiteral("shotSmall")] = shot(m_window, QStringLiteral("flow-1100x680"));
				// The board keeps room to work in a small window.
				int board = 0;
				for (QScrollArea *a : flow->findChildren<QScrollArea *>())
					if (a->widget() && a->widget()->objectName() == QLatin1String("FlowCanvas"))
						board = a->viewport()->height();
				(*d)[QStringLiteral("boardHeightSmall")] = board;
				expect(board >= 200, QStringLiteral("the board is only %1 px tall at 1100x680").arg(board));
				QJsonObject a11y;
				a11y[QStringLiteral("rail")] = flow->rail()->accessibleName();
				a11y[QStringLiteral("add")] = flow->addActionButton()->accessibleName();
				a11y[QStringLiteral("card0")] = flow->actionCard(0) ? flow->actionCard(0)->accessibleName() : QString();
				(*d)[QStringLiteral("a11y")] = a11y;
				m_window->showMaximized();
				after(300, next);
			});
		});
	});

	chain->done = [=]() {
		ae->disarm();
		for (const Rule &r : ae->rules())
			ae->removeRule(r.id);
		if (!startScene.isEmpty())
			eng->setCurrentScene(startScene);
		QString e2;
		eng->removeScene(sceneA, &e2);
		eng->removeScene(sceneB, &e2);
		page->setRulesView(true);
		m_window->showPage(QStringLiteral("broadcast"));
		(*d)[QStringLiteral("modeAtEnd")] = modeKey(ae->mode());
		if (ae->mode() == Mode::Armed)
			problems->append(QStringLiteral("automation left armed"));
		if (eng->outputsActive())
			problems->append(QStringLiteral("an output started during the flow step"));
		if (problems->isEmpty())
			pass(QStringLiteral("Flow editor: one typed model with the List, undo, reorder, safe leave, dry trace"),
			     *d);
		else
			fail(problems->join(QStringLiteral("; ")), *d);
	};
	chain->run();
}

} // namespace spindle::qa

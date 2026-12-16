// SPDX-License-Identifier: GPL-2.0-or-later
//
// Stage 4 QA: chat quick actions and the shared chat pause.
//
// - With the page's own rules, a TEST line offers no reply or moderation:
//   the bar shows only "More", and R / T / Delete do nothing.
// - With every action allowed (a display-only policy installed by QA), the
//   bar shows Reply, Delete, Time out and More with accessible names and the
//   keyboard keys in the tooltips; R, T and Delete emit the matching action,
//   modified keys do not, and the page's own check still blocks the action
//   (no confirmation opens for a TEST line).
// - Pointing at a message holds new lines back (the list does not move under
//   the pointer), names the held count, and resumes when the pointer leaves
//   or rests for the idle time.
// - S4-08: a chat view scrolled up and then hidden must not keep the shared
//   chat model paused, or the other chat view (the Broadcast dock) freezes.

#include "qa/QaRunner.hpp"

#include "qa/QaChain.hpp"

#include "chat/ChatModel.hpp"
#include "chat/ChatService.hpp"
#include "events/TestEvents.hpp"
#include "twitch/TwitchBroker.hpp"
#include "app/Studio.hpp"
#include "engine/BroadcastEngine.hpp"
#include "ui/BroadcastPage.hpp"
#include "ui/MainWindow.hpp"
#include "ui/chat/ChatPage.hpp"
#include "ui/chat/ChatView.hpp"

#include <QApplication>
#include <QDialog>
#include <QTimer>
#include <QFrame>
#include <QJsonArray>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollBar>
#include <QToolButton>

#include <memory>

namespace spindle::qa {

namespace {

QModelIndex lastMessageRow(ui::ChatView *view)
{
	QAbstractItemModel *m = view->model();
	for (int r = m->rowCount() - 1; r >= 0; --r) {
		const QModelIndex idx = m->index(r, 0);
		const chat::ChatLine *l = view->lineAtIndex(idx);
		if (l && l->type == chat::ChatLine::Type::Message && !l->deleted)
			return idx;
	}
	return {};
}

void sendKey(QWidget *w, int key, Qt::KeyboardModifiers mods = Qt::NoModifier, const QString &text = QString())
{
	QKeyEvent press(QEvent::KeyPress, key, mods, text);
	QCoreApplication::sendEvent(w, &press);
	QKeyEvent release(QEvent::KeyRelease, key, mods, text);
	QCoreApplication::sendEvent(w, &release);
}

void pointAt(ui::ChatView *view, const QPoint &pos)
{
	QWidget *vp = view->viewport();
	QMouseEvent move(QEvent::MouseMove, QPointF(pos), QPointF(vp->mapToGlobal(pos)), Qt::NoButton, Qt::NoButton,
			 Qt::NoModifier);
	QCoreApplication::sendEvent(vp, &move);
}

void leaveList(ui::ChatView *view)
{
	QEvent leave(QEvent::Leave);
	QCoreApplication::sendEvent(view->viewport(), &leave);
}

QJsonObject buttonJson(QToolButton *b)
{
	return {{QStringLiteral("shown"), !b->isHidden()},
		{QStringLiteral("enabled"), b->isEnabled()},
		{QStringLiteral("name"), b->accessibleName()},
		{QStringLiteral("tip"), b->toolTip()}};
}

} // namespace

void QaRunner::stepStage4Chat()
{
	m_watchdog.start(90000);
	if (m_studio->engine()->outputsActive())
		return fail(QStringLiteral("an output is active before the chat step"));
	chat::ChatService *svc = chat::ChatService::instance();
	twitch::TwitchBroker *broker = twitch::TwitchBroker::instance();
	if (!svc || !broker)
		return fail(QStringLiteral("chat service or broker missing"));
	chat::ChatModel *model = svc->model();
	auto *page = m_window->findChild<ui::ChatPage *>(QStringLiteral("ChatPage"));
	auto *dock = m_window->findChild<ui::ChatPage *>(QStringLiteral("ChatDock"));
	if (!page || !dock || !page->view() || !dock->view())
		return fail(QStringLiteral("chat page or Broadcast chat dock missing"));
	ui::ChatView *view = page->view();
	QFrame *bar = view->quickActionBar();
	QToolButton *bReply = view->quickButton(QStringLiteral("reply"));
	QToolButton *bDelete = view->quickButton(QStringLiteral("delete"));
	QToolButton *bTimeout = view->quickButton(QStringLiteral("timeout"));
	QToolButton *bMore = view->quickButton(QStringLiteral("more"));
	if (!bar || !bReply || !bDelete || !bTimeout || !bMore)
		return fail(QStringLiteral("quick action bar missing"));

	auto d = std::make_shared<QJsonObject>();
	auto problems = std::make_shared<QStringList>();
	auto expect = [problems](bool ok, const QString &what) {
		if (!ok)
			problems->append(what);
		return ok;
	};
	const ui::ChatQuickPolicy pagePolicy = view->quickActionPolicy();
	auto emitted = std::make_shared<QStringList>();
	auto conn = std::make_shared<QMetaObject::Connection>(
		connect(view, &ui::ChatView::quickAction, this,
			[emitted](const chat::ChatLine &, const QString &action) { emitted->append(action); }));
	auto chain = std::make_shared<Chain>();

	// 1. Lines, and the page's own rules for a TEST line.
	chain->then([=](std::function<void()> next) {
		m_window->showMaximized();
		m_window->showPage(QStringLiteral("chat"));
		model->clearView();
		for (int i = 0; i < 46; ++i) {
			const QString kind = i % 9 == 4 ? QStringLiteral("chat-long")
					     : i % 5 == 2 ? QStringLiteral("chat-reply")
							  : QStringLiteral("chat");
			broker->injectFakeEvent(events::makeTestEvent(kind));
		}
		broker->injectFakeEvent(events::makeTestEvent(QStringLiteral("notice")));
		after(800, next);
	});
	chain->then([=](std::function<void()> next) {
		const QModelIndex idx = lastMessageRow(view);
		const chat::ChatLine *line = view->lineAtIndex(idx);
		if (!expect(line != nullptr, QStringLiteral("no message row")))
			return next();
		const ui::ChatQuickActions a = page->quickActionsFor(*line);
		view->setCurrentIndex(idx);
		view->showQuickActions(idx, false);
		const QRect row = view->visualRect(idx);
		const QRect geo = bar->geometry();
		emitted->clear();
		sendKey(view, Qt::Key_R, Qt::NoModifier, QStringLiteral("r"));
		sendKey(view, Qt::Key_T, Qt::NoModifier, QStringLiteral("t"));
		sendKey(view, Qt::Key_Delete);
		const bool noModal = QApplication::activeModalWidget() == nullptr;
		(*d)[QStringLiteral("testLine")] = QJsonObject{
			{QStringLiteral("replyEnabled"), a.replyEnabled},
			{QStringLiteral("deleteEnabled"), a.deleteEnabled},
			{QStringLiteral("timeoutEnabled"), a.timeoutEnabled},
			{QStringLiteral("why"), a.why},
			{QStringLiteral("barShown"), bar->isVisible()},
			{QStringLiteral("reply"), buttonJson(bReply)},
			{QStringLiteral("delete"), buttonJson(bDelete)},
			{QStringLiteral("timeout"), buttonJson(bTimeout)},
			{QStringLiteral("more"), buttonJson(bMore)},
			{QStringLiteral("keysEmitted"), QJsonArray::fromStringList(*emitted)},
			{QStringLiteral("noModal"), noModal}};
		expect(!a.replyEnabled && !a.deleteEnabled && !a.timeoutEnabled,
		       QStringLiteral("a TEST line allows reply or moderation"));
		expect(a.why.contains(QStringLiteral("Test message")), QStringLiteral("TEST line reason missing"));
		expect(bar->isVisible() && !bMore->isHidden(), QStringLiteral("bar or More not shown for a message"));
		expect(!(bReply->isEnabled() && !bReply->isHidden()) && !(bDelete->isEnabled() && !bDelete->isHidden()) &&
			       !(bTimeout->isEnabled() && !bTimeout->isHidden()),
		       QStringLiteral("an action is offered for a TEST line"));
		expect(emitted->isEmpty(), QStringLiteral("keys acted on a TEST line"));
		expect(noModal, QStringLiteral("a dialog opened for a TEST line"));
		expect(geo.intersects(row) && geo.right() <= view->viewport()->width() && geo.top() >= 0,
		       QStringLiteral("bar not beside its row"));
		next();
	});

	// 2. Every action allowed (display only): buttons, names, keys, clicks.
	chain->then([=](std::function<void()> next) {
		view->setQuickActionPolicy([](const chat::ChatLine &) {
			ui::ChatQuickActions a;
			a.reply = a.replyEnabled = a.moderate = a.deleteEnabled = a.timeoutEnabled = true;
			return a;
		});
		const QModelIndex idx = lastMessageRow(view);
		const chat::ChatLine *line = view->lineAtIndex(idx);
		view->setCurrentIndex(idx);
		view->showQuickActions(idx, false);
		after(250, [=]() {
			(*d)[QStringLiteral("shotQuick")] = shot(m_window, QStringLiteral("chat-quick-actions"));
			const QString name = line ? line->name : QString();
			QJsonObject o{{QStringLiteral("reply"), buttonJson(bReply)},
				      {QStringLiteral("delete"), buttonJson(bDelete)},
				      {QStringLiteral("timeout"), buttonJson(bTimeout)},
				      {QStringLiteral("more"), buttonJson(bMore)},
				      {QStringLiteral("barWidth"), bar->width()},
				      {QStringLiteral("barHeight"), bar->height()}};
			bool allShown = true;
			for (QToolButton *b : {bReply, bDelete, bTimeout, bMore})
				allShown = allShown && !b->isHidden() && b->isEnabled();
			expect(allShown, QStringLiteral("not every allowed action is shown"));
			expect(bReply->toolTip().contains(QStringLiteral("(R)")) &&
				       bTimeout->toolTip().contains(QStringLiteral("(T)")) &&
				       bDelete->toolTip().contains(QStringLiteral("(Delete)")),
			       QStringLiteral("keyboard keys missing from tooltips"));
			expect(!name.isEmpty() && bReply->accessibleName().contains(name) &&
				       bTimeout->accessibleName().contains(name) && bDelete->accessibleName().contains(name),
			       QStringLiteral("accessible names do not name the chatter"));

			emitted->clear();
			sendKey(view, Qt::Key_R, Qt::NoModifier, QStringLiteral("r"));
			sendKey(view, Qt::Key_T, Qt::NoModifier, QStringLiteral("t"));
			sendKey(view, Qt::Key_Delete);
			// Modified keys are not quick actions. (Not Ctrl+R: that is the
			// window's recording shortcut.)
			sendKey(view, Qt::Key_R, Qt::AltModifier);
			sendKey(view, Qt::Key_T, Qt::ShiftModifier, QStringLiteral("T"));
			const QStringList keys = *emitted;
			emitted->clear();
			// A confirmation would be a modal exec() inside click(): watch for
			// one from inside that loop, close it and count it (QAX-1). The
			// reply path shows no dialog, so the reply target is checked too.
			auto modals = std::make_shared<int>(0);
			auto watch = std::make_shared<QTimer>();
			watch->setInterval(20);
			QObject::connect(watch.get(), &QTimer::timeout, [modals]() {
				if (QWidget *m = QApplication::activeModalWidget()) {
					++*modals;
					if (auto *dlg = qobject_cast<QDialog *>(m))
						dlg->reject();
					else
						m->close();
				}
			});
			watch->start();
			const bool replyingBefore = page->replying();
			bReply->click();
			bTimeout->click();
			bDelete->click();
			QCoreApplication::processEvents();
			watch->stop();
			const QStringList clicks = *emitted;
			const bool noModal = *modals == 0 && QApplication::activeModalWidget() == nullptr &&
					     page->replying() == replyingBefore;
			o[QStringLiteral("keysEmitted")] = QJsonArray::fromStringList(keys);
			o[QStringLiteral("clicksEmitted")] = QJsonArray::fromStringList(clicks);
			o[QStringLiteral("pageBlockedTestLine")] = noModal;
			expect(keys == QStringList({QStringLiteral("reply"), QStringLiteral("timeout"), QStringLiteral("delete")}),
			       QStringLiteral("keys emitted %1").arg(keys.join(QLatin1Char(','))));
			expect(clicks == QStringList({QStringLiteral("reply"), QStringLiteral("timeout"), QStringLiteral("delete")}),
			       QStringLiteral("clicks emitted %1").arg(clicks.join(QLatin1Char(','))));
			expect(noModal, QStringLiteral("the page acted on a TEST line"));

			// Shown but not allowed for this line: disabled, says why, does nothing.
			view->setQuickActionPolicy([](const chat::ChatLine &) {
				ui::ChatQuickActions a;
				a.reply = a.moderate = true;
				a.why = QStringLiteral("QA: not for this line");
				return a;
			});
			view->showQuickActions(idx, false);
			emitted->clear();
			sendKey(view, Qt::Key_R, Qt::NoModifier, QStringLiteral("r"));
			bTimeout->click();
			o[QStringLiteral("disabledTip")] = bDelete->toolTip();
			expect(!bReply->isEnabled() && !bDelete->isEnabled() && !bTimeout->isEnabled() &&
				       bDelete->toolTip() == QStringLiteral("QA: not for this line") && emitted->isEmpty(),
			       QStringLiteral("disabled actions acted or gave no reason"));
			(*d)[QStringLiteral("allowed")] = o;
			view->setQuickActionPolicy(pagePolicy);
			view->hideQuickActions();
			next();
		});
	});

	// 3. Pointing at a message holds new lines; leaving resumes.
	chain->then([=](std::function<void()> next) {
		view->clearFocus();
		view->jumpToLatest();
		after(300, [=]() {
			const QModelIndex idx = lastMessageRow(view);
			const chat::ChatLine *line = view->lineAtIndex(idx);
			const quint64 seq = line ? line->seq : 0;
			pointAt(view, view->visualRect(idx).center());
			const bool held = view->isHoldingForPointer() && model->isPaused();
			const chat::ChatLine *bound = view->quickActionLine();
			const bool boundOk = bound && bound->seq == seq && bar->isVisible();
			const int rowsBefore = model->rowCount();
			for (int i = 0; i < 5; ++i)
				broker->injectFakeEvent(events::makeTestEvent(QStringLiteral("chat")));
			const bool waited = model->rowCount() == rowsBefore && model->pendingCount() == 5;
			auto *newButton = view->findChild<QPushButton *>(QStringLiteral("ChatNewMessages"));
			after(250, [=]() {
				const QString buttonText = newButton ? newButton->text() : QString();
				const bool named = newButton && newButton->isVisible() &&
						   buttonText.contains(QStringLiteral("held while you point")) &&
						   buttonText.startsWith(QStringLiteral("5 "));
				(*d)[QStringLiteral("shotHold")] = shot(m_window, QStringLiteral("chat-pointer-hold"));
				leaveList(view);
				after(300, [=]() {
					const bool resumed = !model->isPaused() && model->rowCount() == rowsBefore + 5 &&
							     !view->isHoldingForPointer() && !bar->isVisible();
					QScrollBar *sb = view->verticalScrollBar();
					const bool atEnd = sb->value() >= sb->maximum() - 8;
					(*d)[QStringLiteral("pointerHold")] = QJsonObject{
						{QStringLiteral("held"), held},
						{QStringLiteral("boundToLine"), boundOk},
						{QStringLiteral("linesWaited"), waited},
						{QStringLiteral("button"), buttonText},
						{QStringLiteral("resumedOnLeave"), resumed},
						{QStringLiteral("atLatest"), atEnd}};
					expect(held && boundOk, QStringLiteral("pointing did not hold the list"));
					expect(waited, QStringLiteral("new lines moved the list under the pointer"));
					expect(named, QStringLiteral("held count not shown: %1").arg(buttonText));
					expect(resumed && atEnd, QStringLiteral("leaving did not resume"));
					next();
				});
			});
		});
	});

	// 3b. A resting pointer stops holding after the idle time.
	chain->then([=](std::function<void()> next) {
		const QModelIndex idx = lastMessageRow(view);
		pointAt(view, view->visualRect(idx).center());
		const bool held = view->isHoldingForPointer();
		after(8700, [=]() {
			const bool released = !view->isHoldingForPointer() && !model->isPaused() && !bar->isVisible();
			(*d)[QStringLiteral("idleRelease")] = QJsonObject{{QStringLiteral("held"), held},
									  {QStringLiteral("released"), released}};
			expect(held && released, QStringLiteral("a resting pointer kept holding the list"));
			next();
		});
	});

	// 4. S4-08: scroll the Chat page up, switch to Broadcast: the dock must
	// keep receiving lines.
	chain->then([=](std::function<void()> next) {
		view->verticalScrollBar()->triggerAction(QAbstractSlider::SliderToMinimum);
		after(300, [=]() {
			const bool pausedByScroll = !view->isFollowing() && model->isPaused();
			m_window->showPage(QStringLiteral("broadcast"));
			m_window->broadcastPage()->showSideTab(QStringLiteral("chat"));
			after(500, [=]() {
				ui::ChatView *dv = dock->view();
				const int dockRows = dv->model()->rowCount();
				for (int i = 0; i < 3; ++i)
					broker->injectFakeEvent(events::makeTestEvent(QStringLiteral("chat")));
				after(400, [=]() {
					const int dockAfter = dv->model()->rowCount();
					const bool dockLive = !model->isPaused() && dockAfter == dockRows + 3;
					(*d)[QStringLiteral("hiddenViewPause")] = QJsonObject{
						{QStringLiteral("pausedByScroll"), pausedByScroll},
						{QStringLiteral("dockVisible"), dv->isVisible()},
						{QStringLiteral("modelPausedAfterHide"), model->isPaused()},
						{QStringLiteral("dockRowsBefore"), dockRows},
						{QStringLiteral("dockRowsAfter"), dockAfter}};
					expect(pausedByScroll, QStringLiteral("scrolling up did not pause (precondition)"));
					expect(dockLive, QStringLiteral("S4-08: the dock froze while the hidden Chat page held "
									"the pause"));
					(*d)[QStringLiteral("shotDock")] = shot(m_window, QStringLiteral("chat-dock-live"));
					m_window->showPage(QStringLiteral("chat"));
					after(500, [=]() {
						QScrollBar *sb = view->verticalScrollBar();
						const bool back = view->isFollowing() && sb->value() >= sb->maximum() - 8;
						(*d)[QStringLiteral("chatPageBackAtLatest")] = back;
						expect(back, QStringLiteral("Chat page not at the latest line after returning"));
						next();
					});
				});
			});
		});
	});

	chain->done = [=]() {
		disconnect(*conn);
		view->setQuickActionPolicy(pagePolicy);
		view->hideQuickActions();
		view->jumpToLatest();
		model->clearView();
		m_window->showPage(QStringLiteral("broadcast"));
		// No key sent here may reach a window shortcut (recording, streaming).
		if (m_studio->engine()->outputsActive())
			problems->append(QStringLiteral("an output started during the chat step"));
		if (problems->isEmpty())
			pass(QStringLiteral("Chat quick actions, keyboard equivalents, pointer hold and shared pause"), *d);
		else
			fail(problems->join(QStringLiteral("; ")), *d);
	};
	chain->run();
}

} // namespace spindle::qa

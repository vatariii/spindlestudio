// SPDX-License-Identifier: GPL-2.0-or-later
//
// Stage 4 QA: the Activity page, in the isolated QA config.
//
// - Every listed kind arrives marked TEST; chat messages are not listed.
// - Filters (All, Follows, Subs, Bits, Raids, Redemptions) count and show the
//   right events; search matches every word; no match offers "Show all".
// - The details of the selected event name the viewer, amount, message and
//   source (a test event says it did not come from Twitch).
// - Replay is refused, with the reason shown, until Studio alerts can play
//   that kind; then it queues a local alert marked replay and TEST, adds no
//   event and starts no output. Kinds without an alert say so.
// - Show in Chat opens Chat showing only that viewer, with a chip to undo it.
// - The list holds at most 200 events, and filtering 200 rows is quick.
// - Clear list empties it; the default and 1100x680 windows are captured.

#include "qa/QaRunner.hpp"

#include "qa/QaChain.hpp"

#include "alerts/AlertEngine.hpp"
#include "app/Studio.hpp"
#include "chat/ChatModel.hpp"
#include "chat/ChatService.hpp"
#include "engine/BroadcastEngine.hpp"
#include "events/TestEvents.hpp"
#include "twitch/TwitchBroker.hpp"
#include "ui/MainWindow.hpp"
#include "ui/chat/ChatPage.hpp"
#include "ui/twitch/ActivityPage.hpp"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QLabel>
#include <QListView>
#include <QPushButton>

#include <memory>

namespace spindle::qa {

using engine::BroadcastEngine;

namespace {

QPushButton *buttonWithText(QWidget *root, const QString &text)
{
	for (QPushButton *b : root->findChildren<QPushButton *>())
		if (b->text() == text)
			return b;
	return nullptr;
}

QPushButton *categoryButton(QWidget *root, const QString &key)
{
	for (QPushButton *b : root->findChildren<QPushButton *>())
		if (b->property("category").toString() == key)
			return b;
	return nullptr;
}

bool visibleLabel(QWidget *root, const QString &text)
{
	for (QLabel *l : root->findChildren<QLabel *>())
		if (l->text() == text && l->isVisibleTo(root))
			return true;
	return false;
}

twitch::ActivityEvent searchable()
{
	twitch::ActivityEvent e;
	e.type = QStringLiteral("channel.cheer");
	e.userLogin = QStringLiteral("qa_searcher");
	e.userName = QStringLiteral("QA_Searcher");
	e.amount = 100;
	e.text = QStringLiteral("hello purple world");
	return e;
}

} // namespace

void QaRunner::stepStage4Activity()
{
	m_watchdog.start(120000);
	BroadcastEngine *eng = m_studio->engine();
	twitch::TwitchBroker *broker = twitch::TwitchBroker::instance();
	alerts::AlertEngine *ae = alerts::AlertEngine::instance();
	chat::ChatService *chatSvc = chat::ChatService::instance();
	auto *page = qobject_cast<ui::ActivityPage *>(m_window->page(QStringLiteral("activity")));
	auto *chatPage = m_window->findChild<ui::ChatPage *>(QStringLiteral("ChatPage"));
	if (!eng || !broker || !ae || !chatSvc || !page || !chatPage)
		return fail(QStringLiteral("a creator service or page is missing"));
	if (broker->state() != twitch::ConnectionState::SignedOut &&
	    broker->state() != twitch::ConnectionState::NeedsClientId)
		return fail(QStringLiteral("a Twitch account is in use; this step runs only without one"));
	if (eng->outputsActive()) {
		waitFor([eng]() { return !eng->outputsActive(); }, 20000, [this](bool stopped) {
			if (!stopped)
				return fail(QStringLiteral("an output is still active; the QA collection cannot be opened"));
			stepStage4Activity();
		});
		return;
	}
	QString err, err2;
	if (!m_studio->createCollection(QStringLiteral("QA Activity"), false, &err) &&
	    !m_studio->openCollection(QStringLiteral("QA Activity"), &err2))
		return fail(QStringLiteral("QA collection not opened: %1 / %2").arg(err, err2));
	{
		QString why;
		ae->setEnabled(false, &why); // replay must start blocked
	}

	auto d = std::make_shared<QJsonObject>();
	auto problems = std::make_shared<QStringList>();
	auto expect = [problems](bool ok, const QString &what) {
		if (!ok)
			problems->append(what);
		return ok;
	};
	auto chain = std::make_shared<Chain>();
	auto names = std::make_shared<QHash<QString, QString>>(); // kind -> viewer name of its event
	QListView *list = page->list();
	QWidget *noMatch = nullptr;

	// 1. Empty, then one test event of each kind (and a chat message, which is not listed).
	chain->then([=](std::function<void()> next) {
		m_window->showMaximized();
		m_window->showPage(QStringLiteral("activity"));
		broker->clearRecentActivity();
		after(200, [=]() {
			(*d)[QStringLiteral("emptyRows")] = page->rowCount();
			expect(page->rowCount() == 0, QStringLiteral("the list is not empty after Clear"));
			expect(!list->isVisibleTo(page), QStringLiteral("the list shows while there are no events"));
			expect(visibleLabel(page, QStringLiteral("No activity yet")), QStringLiteral("no empty state"));
			const QStringList kinds = {QStringLiteral("follow"), QStringLiteral("sub"),   QStringLiteral("resub"),
						   QStringLiteral("gift"),   QStringLiteral("cheer"), QStringLiteral("raid"),
						   QStringLiteral("redemption")};
			for (const QString &k : kinds) {
				twitch::ActivityEvent e = events::makeTestEvent(k);
				names->insert(k, e.userName);
				broker->injectFakeEvent(e);
			}
			broker->injectFakeEvent(events::makeTestEvent(QStringLiteral("chat")));
			after(200, [=]() {
				QJsonObject counts;
				for (const QString &c : {QStringLiteral("all"), QStringLiteral("follows"), QStringLiteral("subs"),
							QStringLiteral("bits"), QStringLiteral("raids"), QStringLiteral("redemptions")})
					counts[c] = page->categoryCount(c);
				(*d)[QStringLiteral("counts")] = counts;
				expect(page->rowCount() == 7, QStringLiteral("%1 rows listed, expected 7").arg(page->rowCount()));
				expect(counts.value(QStringLiteral("follows")).toInt() == 1 &&
					       counts.value(QStringLiteral("subs")).toInt() == 3 &&
					       counts.value(QStringLiteral("bits")).toInt() == 1 &&
					       counts.value(QStringLiteral("raids")).toInt() == 1 &&
					       counts.value(QStringLiteral("redemptions")).toInt() == 1,
				       QStringLiteral("category counts are wrong"));
				expect(list->isVisibleTo(page), QStringLiteral("the list is hidden with events in it"));
				// Every row reads as a test event to assistive technology.
				bool allTest = true;
				for (int r = 0; r < list->model()->rowCount(); ++r)
					allTest = allTest && list->model()
								     ->index(r, 0)
								     .data(Qt::AccessibleTextRole)
								     .toString()
								     .startsWith(QLatin1String("Test event. "));
				(*d)[QStringLiteral("rowsSayTest")] = allTest;
				expect(allTest, QStringLiteral("a test row does not say it is a test"));
				next();
			});
		});
	});

	// 2. Filters.
	chain->then([=](std::function<void()> next) {
		QJsonObject shown;
		for (const QString &c : {QStringLiteral("follows"), QStringLiteral("subs"), QStringLiteral("bits"),
					QStringLiteral("raids"), QStringLiteral("redemptions"), QStringLiteral("all")}) {
			QPushButton *b = categoryButton(page, c);
			if (!expect(b, QStringLiteral("no %1 filter button").arg(c)))
				continue;
			b->click();
			shown[c] = page->shownCount();
			expect(b->isChecked() && page->category() == c, QStringLiteral("the %1 filter is not selected").arg(c));
			expect(page->shownCount() == page->categoryCount(c),
			       QStringLiteral("the %1 filter shows %2 of %3").arg(c).arg(page->shownCount()).arg(page->categoryCount(c)));
		}
		(*d)[QStringLiteral("shownByFilter")] = shown;
		QPushButton *subs = categoryButton(page, QStringLiteral("subs"));
		(*d)[QStringLiteral("subsButton")] = subs ? subs->text() : QString();
		(*d)[QStringLiteral("subsAccessible")] = subs ? subs->accessibleName() : QString();
		expect(subs && subs->accessibleName() == QLatin1String("Show subscriptions, 3 listed"),
		       QStringLiteral("the Subs filter's accessible name does not give its count"));
		next();
	});

	// 3. Search: every word must match; no match offers "Show all events".
	chain->then([=](std::function<void()> next) {
		broker->injectFakeEvent(searchable());
		after(150, [=]() {
			QJsonObject s;
			page->setSearchText(QStringLiteral("purple QA_SEARCHER"));
			s[QStringLiteral("twoWords")] = page->shownCount();
			expect(page->shownCount() == 1, QStringLiteral("two-word search shows %1 rows").arg(page->shownCount()));
			page->setSearchText(QStringLiteral("purple nobody"));
			s[QStringLiteral("oneWordMissing")] = page->shownCount();
			expect(page->shownCount() == 0, QStringLiteral("a search with a missing word still matches"));
			QPushButton *showAll = buttonWithText(page, QStringLiteral("Show all events"));
			expect(showAll && showAll->isVisibleTo(page), QStringLiteral("no match does not offer Show all events"));
			s[QStringLiteral("noMatchShot")] = shot(m_window, QStringLiteral("activity-no-match"));
			if (showAll)
				showAll->click();
			s[QStringLiteral("afterShowAll")] = page->shownCount();
			expect(page->shownCount() == page->rowCount() && page->category() == QLatin1String("all"),
			       QStringLiteral("Show all events does not reset the filter"));
			page->setCategory(QStringLiteral("bits"));
			page->setSearchText(QStringLiteral("purple"));
			s[QStringLiteral("bitsPurple")] = page->shownCount();
			expect(page->shownCount() == 1, QStringLiteral("Bits + search shows %1").arg(page->shownCount()));
			page->setCategory(QStringLiteral("raids"));
			s[QStringLiteral("raidsPurple")] = page->shownCount();
			expect(page->shownCount() == 0, QStringLiteral("Raids + search still matches"));
			page->setCategory(QStringLiteral("all"));
			page->setSearchText(QString());
			(*d)[QStringLiteral("search")] = s;
			next();
		});
	});

	// 4. Details of the newest event (the searchable cheer).
	chain->then([=](std::function<void()> next) {
		expect(page->selectShown(0), QStringLiteral("the newest row cannot be selected"));
		after(100, [=]() {
			const QString text = page->detailsText();
			(*d)[QStringLiteral("details")] = text;
			expect(text.startsWith(QLatin1String("Cheer (TEST)")), QStringLiteral("the details do not say TEST"));
			expect(text.contains(QLatin1String("Viewer: QA_Searcher")), QStringLiteral("the details miss the viewer"));
			expect(text.contains(QLatin1String("Amount: 100 Bits")), QStringLiteral("the details miss the amount"));
			expect(text.contains(QLatin1String("Message: hello purple world")),
			       QStringLiteral("the details miss the message"));
			expect(text.contains(QLatin1String("Source: Test event made in Spindle Studio. It did not come from Twitch.")),
			       QStringLiteral("the details do not say the event is local"));
			(*d)[QStringLiteral("shotDetails")] = shot(m_window, QStringLiteral("activity-details"));
			next();
		});
	});

	// 5. Replay is refused while Studio alerts are off, with the reason shown.
	chain->then([=](std::function<void()> next) {
		const QString why = ae->replayBlocker(QStringLiteral("bits"));
		(*d)[QStringLiteral("blockedWhy")] = why;
		expect(!why.isEmpty(), QStringLiteral("replay is allowed with Studio alerts off"));
		expect(!page->replayButton()->isEnabled(), QStringLiteral("Replay alert is enabled while blocked"));
		expect(visibleLabel(page, why), QStringLiteral("the reason replay is blocked is not shown"));
		next();
	});

	// 6. With the QA alert pack and scene, a follow replays as a local alert marked replay and TEST.
	chain->then([=](std::function<void()> next) {
		const QString pack = m_script.value(QStringLiteral("syncPack")).toString();
		if (pack.isEmpty() || !QFileInfo(pack).isDir()) {
			(*d)[QStringLiteral("replay")] = QStringLiteral("skipped: no QA alert pack");
			problems->append(QStringLiteral("the QA alert pack was not generated"));
			return next();
		}
		QString why;
		expect(ae->qaUsePackNow(pack, &why), QStringLiteral("QA pack not used: %1").arg(why));
		expect(ae->createAlertScene(&why), QStringLiteral("alerts scene not created: %1").arg(why));
		expect(ae->setEnabled(true, &why), QStringLiteral("alerts not turned on: %1").arg(why));
		ae->setPaused(true); // the replay waits in the queue where it can be read
		ae->clearPending();
		page->setCategory(QStringLiteral("follows"));
		page->selectShown(0);
		after(200, [=]() {
			QJsonObject r;
			const QString program = eng->currentSceneUuid();
			const int rowsBefore = page->rowCount();
			r[QStringLiteral("enabled")] = page->replayButton()->isEnabled();
			expect(page->replayButton()->isEnabled(),
			       QStringLiteral("Replay alert is disabled for a follow: %1").arg(ae->replayBlocker(QStringLiteral("follow"))));
			page->replayButton()->click();
			after(150, [=]() mutable {
				const QVector<alerts::AlertItem> pending = ae->pending();
				r[QStringLiteral("pending")] = int(pending.size());
				const alerts::AlertItem item = pending.isEmpty() ? alerts::AlertItem{} : pending.last();
				r[QStringLiteral("kind")] = item.kind;
				r[QStringLiteral("replay")] = item.replay;
				r[QStringLiteral("test")] = item.test;
				r[QStringLiteral("name")] = item.name;
				expect(item.kind == QLatin1String("follow") && item.replay && item.test,
				       QStringLiteral("the replay is not queued as a TEST follow replay"));
				expect(item.name == names->value(QStringLiteral("follow")),
				       QStringLiteral("the replay names %1, not the follower").arg(item.name));
				expect(visibleLabel(page, QStringLiteral("Queued: it plays after any alert already waiting.")),
				       QStringLiteral("the replay is not confirmed on the page"));
				r[QStringLiteral("rowsAdded")] = page->rowCount() - rowsBefore;
				expect(page->rowCount() == rowsBefore, QStringLiteral("a replay added an activity event"));
				expect(!eng->outputsActive(), QStringLiteral("an output started"));
				expect(eng->currentSceneUuid() == program, QStringLiteral("the program scene changed"));
				r[QStringLiteral("shot")] = shot(m_window, QStringLiteral("activity-replay-queued"));
				ae->clearPending();
				ae->setPaused(false);
				// A raid has no clip in the QA pack; a redemption has no alert at all.
				page->setCategory(QStringLiteral("raids"));
				page->selectShown(0);
				after(100, [=]() mutable {
					const QString raidWhy = ae->replayBlocker(QStringLiteral("raid"));
					r[QStringLiteral("raidWhy")] = raidWhy;
					expect(!raidWhy.isEmpty() && !page->replayButton()->isEnabled() && visibleLabel(page, raidWhy),
					       QStringLiteral("a raid without a clip is not refused with its reason"));
					page->setCategory(QStringLiteral("redemptions"));
					page->selectShown(0);
					after(100, [=]() mutable {
						const bool noAlert = !page->replayButton()->isEnabled() &&
								     visibleLabel(page, QStringLiteral("This kind of event has no alert."));
						r[QStringLiteral("redemptionNoAlert")] = noAlert;
						expect(noAlert, QStringLiteral("a redemption does not say it has no alert"));
						page->setCategory(QStringLiteral("all"));
						(*d)[QStringLiteral("replay")] = r;
						next();
					});
				});
			});
		});
	});

	// 7. Show in Chat: Chat shows only that viewer; the chip clears it.
	chain->then([=](std::function<void()> next) {
		twitch::ActivityEvent mine = events::makeTestEvent(QStringLiteral("chat"));
		mine.userLogin = QStringLiteral("qa_searcher");
		mine.userName = QStringLiteral("QA_Searcher");
		broker->injectFakeEvent(mine);
		broker->injectFakeEvent(events::makeTestEvent(QStringLiteral("chat")));
		page->setSearchText(QStringLiteral("qa_searcher"));
		page->selectShown(0);
		after(200, [=]() {
			QJsonObject c;
			expect(page->chatButton()->isEnabled(), QStringLiteral("Show in Chat is disabled"));
			page->chatButton()->click();
			after(200, [=]() mutable {
				c[QStringLiteral("page")] = m_window->currentPage();
				c[QStringLiteral("viewer")] = chatPage->viewerFilter();
				expect(m_window->currentPage() == QLatin1String("chat"), QStringLiteral("Chat did not open"));
				expect(chatPage->viewerFilter() == QLatin1String("qa_searcher"),
				       QStringLiteral("Chat is not filtered to the viewer"));
				auto *filter = chatPage->findChild<chat::ChatFilter *>();
				int rows = 0, others = 0;
				if (filter)
					for (int r = 0; r < filter->rowCount(); ++r) {
						const chat::ChatLine *l =
							chatSvc->model()->lineAt(filter->mapToSource(filter->index(r, 0)).row());
						++rows;
						if (!l || l->login.compare(QLatin1String("qa_searcher"), Qt::CaseInsensitive) != 0)
							++others;
					}
				c[QStringLiteral("rows")] = rows;
				c[QStringLiteral("others")] = others;
				expect(rows >= 1 && others == 0, QStringLiteral("Chat shows %1 lines, %2 from others").arg(rows).arg(others));
				auto *chip = chatPage->findChild<QPushButton *>(QStringLiteral("ChatViewerFilter"));
				c[QStringLiteral("chip")] = chip ? chip->text() : QString();
				expect(chip && chip->isVisibleTo(chatPage) && chip->text().contains(QLatin1String("QA_Searcher")),
				       QStringLiteral("the viewer chip is not shown"));
				c[QStringLiteral("shot")] = shot(m_window, QStringLiteral("activity-chat-viewer"));
				if (chip)
					chip->click();
				c[QStringLiteral("afterChip")] = chatPage->viewerFilter();
				expect(chatPage->viewerFilter().isEmpty() && chip && !chip->isVisibleTo(chatPage),
				       QStringLiteral("the chip does not clear the viewer filter"));
				(*d)[QStringLiteral("showInChat")] = c;
				page->setSearchText(QString());
				m_window->showPage(QStringLiteral("activity"));
				after(150, next);
			});
		});
	});

	// 8. At most 200 events; filtering 200 rows is quick.
	chain->then([=](std::function<void()> next) {
		const QStringList kinds = {QStringLiteral("follow"), QStringLiteral("sub"),   QStringLiteral("resub"),
					   QStringLiteral("gift"),   QStringLiteral("cheer"), QStringLiteral("raid"),
					   QStringLiteral("redemption")};
		QElapsedTimer t;
		t.start();
		for (int i = 0; i < 230; ++i)
			broker->injectFakeEvent(events::makeTestEvent(kinds.at(i % kinds.size())));
		const qint64 injectMs = t.elapsed();
		after(300, [=]() {
			QJsonObject p;
			p[QStringLiteral("inject230Ms")] = double(injectMs);
			p[QStringLiteral("rows")] = page->rowCount();
			p[QStringLiteral("brokerRows")] = int(broker->recentActivity().size());
			expect(page->rowCount() == twitch::TwitchBroker::kRecentCapacity,
			       QStringLiteral("%1 rows after 230 events, expected 200").arg(page->rowCount()));
			QJsonObject timing;
			qint64 worst = 0;
			auto timeIt = [&](const QString &what, const std::function<void()> &fn) {
				QElapsedTimer e;
				e.start();
				fn();
				const qint64 us = e.nsecsElapsed() / 1000;
				timing[what] = double(us) / 1000.0;
				worst = std::max(worst, us);
			};
			for (const QString &c : {QStringLiteral("follows"), QStringLiteral("subs"), QStringLiteral("bits"),
						QStringLiteral("raids"), QStringLiteral("redemptions"), QStringLiteral("all")})
				timeIt(QStringLiteral("filter:") + c, [&]() { page->setCategory(c); });
			timeIt(QStringLiteral("search:test"), [&]() { page->setSearchText(QStringLiteral("test")); });
			timeIt(QStringLiteral("search:test viewer"), [&]() { page->setSearchText(QStringLiteral("test viewer")); });
			timeIt(QStringLiteral("search:none"), [&]() { page->setSearchText(QStringLiteral("zzzz-none")); });
			timeIt(QStringLiteral("search:clear"), [&]() { page->setSearchText(QString()); });
			p[QStringLiteral("timingMs")] = timing;
			p[QStringLiteral("worstMs")] = double(worst) / 1000.0;
			expect(worst < 50000, QStringLiteral("filtering 200 rows took %1 ms").arg(double(worst) / 1000.0));
			// Scrolling the whole list paints every row once.
			QElapsedTimer s;
			s.start();
			list->scrollToBottom();
			list->viewport()->repaint();
			list->scrollToTop();
			list->viewport()->repaint();
			p[QStringLiteral("scrollPaintMs")] = double(s.nsecsElapsed() / 1000) / 1000.0;
			(*d)[QStringLiteral("capacity")] = p;
			next();
		});
	});

	// 9. A small window: list and details both keep room.
	chain->then([=](std::function<void()> next) {
		page->selectShown(0);
		m_window->showNormal();
		m_window->resize(1100, 680);
		after(500, [=]() {
			QJsonObject s;
			s[QStringLiteral("shot")] = shot(m_window, QStringLiteral("activity-1100x680"));
			s[QStringLiteral("listHeight")] = list->viewport()->height();
			s[QStringLiteral("listWidth")] = list->viewport()->width();
			expect(list->viewport()->height() >= 200,
			       QStringLiteral("the list is only %1 px tall at 1100x680").arg(list->viewport()->height()));
			expect(list->viewport()->width() >= 360,
			       QStringLiteral("the list is only %1 px wide at 1100x680").arg(list->viewport()->width()));
			(*d)[QStringLiteral("small")] = s;
			m_window->showMaximized();
			after(300, next);
		});
	});

	// 10. Clear list.
	chain->then([=](std::function<void()> next) {
		QPushButton *clear = buttonWithText(page, QStringLiteral("Clear list"));
		expect(clear && clear->isEnabled(), QStringLiteral("Clear list is missing or disabled"));
		if (clear)
			clear->click();
		after(150, [=]() {
			(*d)[QStringLiteral("afterClear")] = page->rowCount();
			expect(page->rowCount() == 0 && !list->isVisibleTo(page), QStringLiteral("Clear list leaves rows"));
			expect(!page->selectedEvent(), QStringLiteral("a cleared event is still selected"));
			next();
		});
	});

	chain->done = [=]() {
		QString why;
		ae->setPaused(false);
		ae->clearPending();
		ae->setEnabled(false, &why);
		(*d)[QStringLiteral("outputsActive")] = eng->outputsActive();
		if (eng->outputsActive())
			problems->append(QStringLiteral("an output is active at the end"));
		if (!problems->isEmpty()) {
			(*d)[QStringLiteral("problems")] = QJsonArray::fromStringList(*problems);
			return fail(problems->join(QStringLiteral("; ")), *d);
		}
		pass(QStringLiteral("Activity filters, search, details, local replay, Show in Chat and the 200-event list work"), *d);
	};
	Q_UNUSED(noMatch);
	chain->run();
}

} // namespace spindle::qa

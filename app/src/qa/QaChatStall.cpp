// SPDX-License-Identifier: GPL-2.0-or-later
//
// S4-22 (F-18): the chat list must not hold the UI thread when lines change.
//
// The first soak trial showed the UI timer 80-130 ms late once a minute, at
// each moderation delete: every changed line made both chat lists (the Chat
// page and the Broadcast dock) throw away the layout of every line they held
// and lay out the whole history again, about 0.1 ms a line. Emote pictures
// arriving did the same.
//
// This step fills the chat to its 1000-line history with TEST lines, then,
// with a zero-interval timer running (it fires on every pass of the event
// loop, so the longest gap between two firings is the longest the UI thread
// was busy elsewhere), measures how long the UI thread is away for: nothing (the baseline), a moderation delete, a viewer's lines cleared,
// an emote picture arriving that one line waits for, a picture no line waits
// for, a full chat clear and, for scale, a forced full relayout of the
// visible list. Once with the Chat page shown, once with the Broadcast page
// and its chat dock. Pictures are made locally; while the step runs the image
// cache starts no request (qaHoldFetches) and drops what waited afterwards.
#include "qa/QaRunner.hpp"

#include "qa/QaChain.hpp"

#include "app/Studio.hpp"
#include "chat/ChatAssets.hpp"
#include "chat/ChatModel.hpp"
#include "chat/ChatService.hpp"
#include "chat/ImageCache.hpp"
#include "engine/BroadcastEngine.hpp"
#include "events/TestEvents.hpp"
#include "twitch/TwitchBroker.hpp"
#include "ui/BroadcastPage.hpp"
#include "ui/MainWindow.hpp"
#include "ui/chat/ChatPage.hpp"
#include "ui/chat/ChatView.hpp"

#include <QDateTime>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>

namespace spindle::qa {

namespace {

// Runs act() and then keeps a zero-interval timer for windowMs; reports the
// longest the UI thread was away (the largest gap between two firings; a
// Windows timer of a few milliseconds would only resolve to the 15.6 ms system
// tick). Synchronous work in act() counts: the first gap starts before it.
void measureStall(QObject *ctx, int windowMs, const std::function<void()> &act,
		  const std::function<void(double)> &then)
{
	auto *timer = new QTimer(ctx);
	timer->setInterval(0);
	auto clock = std::make_shared<QElapsedTimer>();
	auto last = std::make_shared<qint64>(0);
	auto worst = std::make_shared<double>(0);
	QObject::connect(timer, &QTimer::timeout, ctx, [=]() {
		const qint64 now = clock->nsecsElapsed();
		*worst = std::max(*worst, double(now - *last) / 1e6);
		*last = now;
		if (now >= qint64(windowMs) * 1000000) {
			timer->stop();
			timer->deleteLater();
			then(std::round(std::max(0.0, *worst) * 10) / 10);
		}
	});
	clock->start();
	timer->start();
	if (act)
		act();
}

QImage picture(const QColor &fill, int w, int h)
{
	QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
	img.fill(Qt::transparent);
	QPainter p(&img);
	p.setRenderHint(QPainter::Antialiasing, true);
	QPainterPath path;
	path.addRoundedRect(QRectF(2, 2, w - 4, h - 4), 10, 10);
	p.fillPath(path, fill);
	return img;
}

twitch::ActivityEvent moderation(const QString &type, const QString &messageId, const QString &targetUserId)
{
	twitch::ActivityEvent t;
	t.type = type;
	t.fake = true;
	t.timestamp = QDateTime::currentDateTimeUtc();
	t.messageId = messageId;
	t.targetUserId = targetUserId;
	if (!targetUserId.isEmpty()) {
		t.targetLogin = targetUserId;
		t.targetName = targetUserId;
	}
	return t;
}

twitch::ChatFragment fragment(twitch::ChatFragment::Kind kind, const QString &text, const QString &emoteId = QString())
{
	twitch::ChatFragment f;
	f.kind = kind;
	f.text = text;
	f.emoteId = emoteId;
	return f;
}

} // namespace

void QaRunner::stepStage4ChatStall()
{
	m_watchdog.start(180000);
	chat::ChatService *svc = chat::ChatService::instance();
	twitch::TwitchBroker *broker = twitch::TwitchBroker::instance();
	if (!svc || !broker)
		return fail(QStringLiteral("chat service or broker missing"));
	if (m_studio->engine()->outputsActive())
		return fail(QStringLiteral("an output is active before the step"));
	chat::ChatModel *model = svc->model();
	chat::ImageCache *images = svc->assets()->images();
	auto *page = m_window->findChild<ui::ChatPage *>(QStringLiteral("ChatPage"));
	auto *dock = m_window->findChild<ui::ChatPage *>(QStringLiteral("ChatDock"));
	if (!page || !dock || !page->view() || !dock->view())
		return fail(QStringLiteral("chat page or Broadcast chat dock missing"));

	// Pictures on: the lines draw emotes and badges. Nothing is fetched.
	const chat::ChatPrefs prefsBefore = svc->prefs();
	{
		chat::ChatPrefs p = prefsBefore;
		p.loadImages = true;
		p.capacity = chat::ChatModel::kDefaultCapacity;
		svc->setPrefs(p);
	}
	images->qaHoldFetches(true);
	const quint64 fetchedBefore = images->fetchedCount();
	images->insertLocal(chat::twitchEmoteUrl(QStringLiteral("25"), false), picture(QColor(0xC9, 0xB5, 0xEE), 56, 56), 24);
	model->clearView();
	page->view()->jumpToLatest();
	dock->view()->jumpToLatest();

	auto problems = std::make_shared<QStringList>();
	auto expect = [problems](bool ok, const QString &what) {
		if (!ok && !problems->contains(what))
			problems->append(what);
	};
	auto d = std::make_shared<QJsonObject>();
	auto chain = std::make_shared<Chain>();
	const QString waitUrl = chat::twitchEmoteUrl(QStringLiteral("qa-stall-wait"), false);
	const QString otherUrl = chat::twitchEmoteUrl(QStringLiteral("qa-stall-other"), false);
	const QString viewer = QStringLiteral("qa-stall-viewer");
	auto injected = std::make_shared<int>(0);

	// Fills the history with TEST lines in bursts: ordinary kinds, five lines
	// from one viewer, and one line that waits for an emote picture (round 1).
	auto fill = [=](int round, std::function<void()> next) {
		const QStringList kinds{QStringLiteral("chat"),       QStringLiteral("chat-emote"), QStringLiteral("chat-mod"),
					QStringLiteral("chat-reply"), QStringLiteral("chat-long"),  QStringLiteral("chat")};
		auto batch = std::make_shared<int>(0);
		auto step = std::make_shared<std::function<void()>>();
		*step = [=]() {
			for (int i = 0; i < 100; ++i) {
				const int n = *batch * 100 + i;
				twitch::ActivityEvent e = events::makeTestEvent(kinds.at(n % kinds.size()));
				if (n % 197 == 50) {
					e.userId = viewer;
					e.userLogin = QStringLiteral("qa_stall_viewer");
					e.userName = QStringLiteral("QaStallViewer");
				}
				if (round == 1 && n == 990) {
					e.fragments = {fragment(twitch::ChatFragment::Kind::Text, QStringLiteral("waiting for ")),
						       fragment(twitch::ChatFragment::Kind::Emote, QStringLiteral("QaWait"),
								QStringLiteral("qa-stall-wait")),
						       fragment(twitch::ChatFragment::Kind::Text, QStringLiteral(" to arrive"))};
					e.text = QStringLiteral("waiting for QaWait to arrive");
				}
				broker->injectFakeEvent(e);
				++*injected;
			}
			if (++*batch < 11)
				return after(40, *step);
			after(1500, next); // let both lists lay out and settle
		};
		(*step)();
	};

	// One round of measurements with the given page in front.
	auto runRound = [=](int r, const QString &pageKey, ui::ChatView *front) {
		const QString tag = QStringLiteral("round%1").arg(r);
		auto res = std::make_shared<QJsonObject>();
		chain->then([=](std::function<void()> next) {
			model->clearView();
			m_window->showPage(pageKey);
			if (pageKey == QLatin1String("broadcast"))
				m_window->broadcastPage()->showSideTab(QStringLiteral("chat"));
			after(300, [=]() { fill(r, next); });
		});
		chain->then([=](std::function<void()> next) {
			(*res)[QStringLiteral("page")] = pageKey;
			(*res)[QStringLiteral("rows")] = model->rowCount();
			(*res)[QStringLiteral("layoutsCached")] = front->chatDelegate()->cachedLayouts();
			measureStall(this, 600, nullptr, [=](double ms) {
				(*res)[QStringLiteral("idleMs")] = ms;
				next();
			});
		});
		chain->then([=](std::function<void()> next) {
			const chat::ChatLine *target = nullptr;
			for (int row = model->rowCount() - 300; row >= 0 && !target; --row)
				if (const chat::ChatLine *l = model->lineAt(row))
					if (l->type == chat::ChatLine::Type::Message && !l->deleted && !l->messageId.isEmpty() &&
					    l->userId != viewer)
						target = l;
			if (!target) {
				expect(false, QStringLiteral("%1: no line to delete").arg(tag));
				return next();
			}
			const QString id = target->messageId, user = target->userId;
			measureStall(
				this, 600,
				[=]() { broker->injectFakeEvent(moderation(QStringLiteral("channel.chat.message_delete"), id, user)); },
				[=](double ms) {
					(*res)[QStringLiteral("deleteOneMs")] = ms;
					bool marked = false;
					for (int row = 0; row < model->rowCount(); ++row)
						if (const chat::ChatLine *l = model->lineAt(row); l && l->messageId == id)
							marked = l->deleted;
					expect(marked, QStringLiteral("%1: the deleted line is not marked").arg(tag));
					shot(front, QStringLiteral("chatstall-%1-deleted").arg(r));
					next();
				});
		});
		chain->then([=](std::function<void()> next) {
			measureStall(
				this, 600,
				[=]() {
					broker->injectFakeEvent(
						moderation(QStringLiteral("channel.chat.clear_user_messages"), QString(), viewer));
				},
				[=](double ms) {
					(*res)[QStringLiteral("clearOneViewerMs")] = ms;
					next();
				});
		});
		if (r == 1) {
			chain->then([=](std::function<void()> next) {
				const bool waitingBefore = front->chatDelegate()->awaitsAny({waitUrl});
				(*res)[QStringLiteral("lineWaitsForPicture")] = waitingBefore;
				expect(waitingBefore, QStringLiteral("no line waits for the held emote picture"));
				measureStall(
					this, 600,
					[=]() { images->insertLocal(waitUrl, picture(QColor(0x91, 0xD0, 0xAF), 112, 56), 24); },
					[=](double ms) {
						(*res)[QStringLiteral("awaitedPictureMs")] = ms;
						const bool waitingAfter = front->chatDelegate()->awaitsAny({waitUrl});
						(*res)[QStringLiteral("lineWaitsAfterArrival")] = waitingAfter;
						expect(!waitingAfter, QStringLiteral("the line still waits after its picture arrived"));
						next();
					});
			});
			chain->then([=](std::function<void()> next) {
				measureStall(
					this, 600,
					[=]() { images->insertLocal(otherUrl, picture(QColor(0xE7, 0xC6, 0xA9), 56, 56), 24); },
					[=](double ms) {
						(*res)[QStringLiteral("unrelatedPictureMs")] = ms;
						next();
					});
			});
			chain->then([=](std::function<void()> next) {
				measureStall(
					this, 600, [=]() { front->relayout(); },
					[=](double ms) {
						(*res)[QStringLiteral("forcedFullRelayoutMs")] = ms;
						next();
					});
			});
		}
		chain->then([=](std::function<void()> next) {
			measureStall(
				this, 800,
				[=]() {
					broker->injectFakeEvent(moderation(QStringLiteral("channel.chat.clear"), QString(), QString()));
				},
				[=](double ms) {
					(*res)[QStringLiteral("clearAllMs")] = ms;
					int deleted = 0, messages = 0;
					for (int row = 0; row < model->rowCount(); ++row)
						if (const chat::ChatLine *l = model->lineAt(row); l && l->type == chat::ChatLine::Type::Message) {
							++messages;
							deleted += l->deleted ? 1 : 0;
						}
					expect(messages > 0 && deleted == messages,
					       QStringLiteral("%1: %2 of %3 lines marked deleted after the clear").arg(tag).arg(deleted).arg(messages));
					shot(m_window, QStringLiteral("chatstall-%1-cleared").arg(r));
					(*d)[tag] = *res;
					// A single line: well within one frame at 60 fps. A full clear: two
					// frames (the F-18 bar is 50 ms).
					auto check = [&](const char *key, double limit) {
						const double v = res->value(QLatin1String(key)).toDouble(-1);
						if (v >= limit)
							expect(false, QStringLiteral("%1 %2: %3 ms (limit %4 ms)").arg(tag, QLatin1String(key)).arg(v).arg(limit));
					};
					check("idleMs", 16.7);
					check("deleteOneMs", 16.7);
					check("clearOneViewerMs", 16.7);
					check("awaitedPictureMs", 16.7);
					check("unrelatedPictureMs", 16.7);
					check("clearAllMs", 33.4);
					next();
				});
		});
	};

	runRound(1, QStringLiteral("chat"), page->view());
	runRound(2, QStringLiteral("broadcast"), dock->view());

	chain->done = [=]() {
		(*d)[QStringLiteral("linesInjected")] = *injected;
		(*d)[QStringLiteral("picturesFetched")] = double(images->fetchedCount() - fetchedBefore);
		expect(images->fetchedCount() == fetchedBefore, QStringLiteral("a chat picture was fetched from the network"));
		images->qaHoldFetches(false);
		model->clearView();
		svc->setPrefs(prefsBefore);
		m_window->showPage(QStringLiteral("broadcast"));
		problems->isEmpty()
			? pass(QStringLiteral("Chat changes do not hold the UI (1000 lines, Chat page and dock)"), *d)
			: fail(problems->join(QStringLiteral("; ")), *d);
	};
	chain->run();
}

} // namespace spindle::qa

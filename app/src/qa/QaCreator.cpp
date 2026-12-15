// SPDX-License-Identifier: GPL-2.0-or-later
//
// Stage 3 QA for the creator features. Everything here uses test events
// (marked fake, shown as TEST) and locally made images: no network request,
// no Twitch account, nothing sent anywhere.
#include "qa/QaRunner.hpp"

#include "chat/ChatAssets.hpp"
#include "chat/ChatModel.hpp"
#include "chat/ChatService.hpp"
#include "chat/ImageCache.hpp"
#include "events/EventBus.hpp"
#include "events/TestEvents.hpp"
#include "twitch/TwitchBroker.hpp"
#include "ui/MainWindow.hpp"
#include "ui/chat/ChatPage.hpp"
#include "ui/chat/ChatView.hpp"

#include <QBuffer>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>

#include <memory>

namespace spindle::qa {

namespace {

QImage testGlyph(const QColor &fill, const QString &letter, int w = 56, int h = 56)
{
	QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
	img.fill(Qt::transparent);
	QPainter p(&img);
	p.setRenderHint(QPainter::Antialiasing, true);
	QPainterPath path;
	path.addRoundedRect(QRectF(2, 2, w - 4, h - 4), 12, 12);
	p.fillPath(path, fill);
	QFont f;
	f.setPixelSize(h / 2);
	f.setBold(true);
	p.setFont(f);
	p.setPen(QColor(20, 18, 28));
	p.drawText(QRect(0, 0, w, h), Qt::AlignCenter, letter);
	return img;
}

twitch::ActivityEvent chatEvent(const QString &type)
{
	twitch::ActivityEvent e;
	e.type = type;
	e.fake = true;
	return e;
}

} // namespace

void QaRunner::stepChat()
{
	m_watchdog.start(110000);
	chat::ChatService *svc = chat::ChatService::instance();
	twitch::TwitchBroker *broker = twitch::TwitchBroker::instance();
	events::EventBus *bus = events::EventBus::instance();
	if (!svc || !broker || !bus)
		return fail(QStringLiteral("chat service, broker or bus missing"));
	chat::ChatModel *model = svc->model();
	QJsonObject data;
	QStringList problems;

	// Offline: no image is fetched in QA. Locally made images stand in for a
	// Twitch emote, a 7TV emote and two badges.
	chat::ChatPrefs prefs = svc->prefs();
	prefs.loadImages = true;
	prefs.sevenTv = true;
	svc->setPrefs(prefs);
	chat::ImageCache *images = svc->assets()->images();
	images->insertLocal(chat::twitchEmoteUrl(QStringLiteral("25"), false), testGlyph(QColor(0xC9, 0xB5, 0xEE), "K"), 24);
	const QString sevenUrl = QStringLiteral("https://cdn.7tv.app/emote/qatest01/2x.webp");
	images->insertLocal(sevenUrl, testGlyph(QColor(0x9F, 0xD4, 0xFF), "7", 84, 56), 24);
	svc->assets()->addTestEmote({QStringLiteral("qatest01"), QStringLiteral("QaWave"), sevenUrl, false});
	const QString modBadge = QStringLiteral("https://static-cdn.jtvnw.net/badges/v1/qa-mod/2");
	const QString subBadge = QStringLiteral("https://static-cdn.jtvnw.net/badges/v1/qa-sub/2");
	images->insertLocal(modBadge, testGlyph(QColor(0x91, 0xD0, 0xAF), "M", 36, 36), 18);
	images->insertLocal(subBadge, testGlyph(QColor(0xE7, 0xC6, 0xA9), "S", 36, 36), 18);
	svc->assets()->addTestBadge(QStringLiteral("moderator"), QStringLiteral("1"), {modBadge, QStringLiteral("Moderator")});
	svc->assets()->addTestBadge(QStringLiteral("subscriber"), QStringLiteral("0"), {subBadge, QStringLiteral("Subscriber")});

	// URL allowlist and decoder (pure checks).
	{
		const bool ok = chat::ImageCache::isAllowedUrl(QUrl(QStringLiteral("https://static-cdn.jtvnw.net/x.png"))) &&
				chat::ImageCache::isAllowedUrl(QUrl(QStringLiteral("https://cdn.7tv.app/emote/a/2x.webp"))) &&
				!chat::ImageCache::isAllowedUrl(QUrl(QStringLiteral("http://static-cdn.jtvnw.net/x.png"))) &&
				!chat::ImageCache::isAllowedUrl(QUrl(QStringLiteral("https://evil.example/x.png"))) &&
				!chat::ImageCache::isAllowedUrl(QUrl(QStringLiteral("https://user@static-cdn.jtvnw.net/x.png"))) &&
				!chat::ImageCache::isAllowedUrl(QUrl(QStringLiteral("https://static-cdn.jtvnw.net:8443/x.png"))) &&
				!chat::ImageCache::isAllowedUrl(QUrl(QStringLiteral("file:///C:/x.png")));
		data[QStringLiteral("urlAllowlist")] = ok;
		if (!ok)
			problems << QStringLiteral("URL allowlist");
		QString why;
		const QImage notImage = chat::ImageCache::decode(QByteArray("<svg onload=alert(1)>"), 24, &why);
		const bool refused = notImage.isNull();
		data[QStringLiteral("decoderRefusesNonImage")] = refused;
		if (!refused)
			problems << QStringLiteral("decoder accepted non-image");
		QImage huge(2000, 10, QImage::Format_ARGB32);
		huge.fill(Qt::red);
		QByteArray png;
		{
			QBuffer b(&png);
			b.open(QIODevice::WriteOnly);
			huge.save(&b, "PNG");
		}
		const bool refusedHuge = chat::ImageCache::decode(png, 24, &why).isNull();
		data[QStringLiteral("decoderRefusesOversize")] = refusedHuge;
		if (!refusedHuge)
			problems << QStringLiteral("decoder accepted 2000 px image");
	}

	// Bus: kinds, gift dedup, duplicates.
	{
		int giftBombs = 0, giftRecipients = 0, alertable = 0;
		auto conn = std::make_shared<QMetaObject::Connection>();
		*conn = connect(bus, &events::EventBus::published, this, [&](const events::BusEvent &e) {
			if (e.kind == events::Kind::GiftBomb)
				++giftBombs;
			if (e.kind == events::Kind::GiftedSubReceived)
				++giftRecipients;
			if (e.isAlertable())
				++alertable;
		});
		twitch::ActivityEvent gift = events::makeTestEvent(QStringLiteral("gift"));
		broker->injectFakeEvent(gift);
		for (int i = 0; i < 5; ++i) {
			twitch::ActivityEvent sub = events::makeTestEvent(QStringLiteral("sub"));
			sub.isGift = true;
			broker->injectFakeEvent(sub);
		}
		const quint64 dupBefore = bus->duplicateCount();
		twitch::ActivityEvent once = events::makeTestEvent(QStringLiteral("follow"));
		once.id = QStringLiteral("fake-qa-duplicate");
		bus->publishTwitch(once);
		bus->publishTwitch(once);
		disconnect(*conn);
		const bool ok = giftBombs == 1 && giftRecipients == 5 && alertable == 2 &&
				bus->duplicateCount() == dupBefore + 1;
		data[QStringLiteral("giftDedup")] = QJsonObject{{QStringLiteral("giftBombs"), giftBombs},
								 {QStringLiteral("recipients"), giftRecipients},
								 {QStringLiteral("alertable"), alertable},
								 {QStringLiteral("duplicatesDropped"),
								  qint64(bus->duplicateCount() - dupBefore)}};
		if (!ok)
			problems << QStringLiteral("gift dedup / duplicates");
	}

	m_window->showMaximized();
	m_window->showPage(QStringLiteral("chat"));
	model->clearView();

	// Lines: every kind of test message.
	for (const QString &k : {QStringLiteral("chat"), QStringLiteral("chat-mod"), QStringLiteral("chat-emote"),
				 QStringLiteral("chat-reply"), QStringLiteral("chat-long"), QStringLiteral("notice")})
		broker->injectFakeEvent(events::makeTestEvent(k));
	twitch::ActivityEvent seven = events::makeTestEvent(QStringLiteral("chat"));
	seven.fragments = {twitch::ChatFragment{twitch::ChatFragment::Kind::Text, QStringLiteral("7TV works QaWave nice"),
						QString(), false, 0}};
	broker->injectFakeEvent(seven);
	twitch::ActivityEvent toDelete = events::makeTestEvent(QStringLiteral("chat"));
	toDelete.fragments = {twitch::ChatFragment{twitch::ChatFragment::Kind::Text,
						   QStringLiteral("This test message gets deleted"), QString(), false, 0}};
	broker->injectFakeEvent(toDelete);
	twitch::ActivityEvent del = chatEvent(QStringLiteral("channel.chat.message_delete"));
	del.messageId = toDelete.messageId;
	del.targetUserId = toDelete.userId;
	broker->injectFakeEvent(del);
	twitch::ActivityEvent timedOut = events::makeTestEvent(QStringLiteral("chat"));
	timedOut.fragments = {twitch::ChatFragment{twitch::ChatFragment::Kind::Text,
						   QStringLiteral("Test spam line that a timeout removes"), QString(), false, 0}};
	broker->injectFakeEvent(timedOut);
	twitch::ActivityEvent clearUser = chatEvent(QStringLiteral("channel.chat.clear_user_messages"));
	clearUser.targetUserId = timedOut.userId;
	clearUser.targetLogin = timedOut.userLogin;
	clearUser.targetName = timedOut.userName;
	broker->injectFakeEvent(clearUser);

	int deleted = 0;
	bool markupKept = false;
	for (int r = 0; r < model->rowCount(); ++r) {
		const chat::ChatLine *l = model->lineAt(r);
		if (l->deleted)
			++deleted;
		if (l->text.contains(QStringLiteral("<script>alert(1)</script>")))
			markupKept = true;
	}
	data[QStringLiteral("lines")] = model->rowCount();
	data[QStringLiteral("deletedLines")] = deleted;
	data[QStringLiteral("markupKeptAsText")] = markupKept;
	if (deleted != 2)
		problems << QStringLiteral("expected 2 deleted lines, got %1").arg(deleted);
	if (!markupKept)
		problems << QStringLiteral("markup text altered");

	// Pause keeps new lines waiting; resume appends them in order.
	{
		const int before = model->rowCount();
		model->setPaused(true);
		for (int i = 0; i < 3; ++i)
			broker->injectFakeEvent(events::makeTestEvent(QStringLiteral("chat")));
		const bool waited = model->rowCount() == before && model->pendingCount() == 3;
		model->setPaused(false);
		const bool flushed = model->rowCount() == before + 3 && model->pendingCount() == 0;
		data[QStringLiteral("pauseResume")] = waited && flushed;
		if (!(waited && flushed))
			problems << QStringLiteral("pause/resume");
	}

	ui::ChatPage *page = m_window->findChild<ui::ChatPage *>(QStringLiteral("ChatPage"));
	after(900, [=]() mutable {
		QJsonObject d = data;
		QStringList prob = problems;
		d[QStringLiteral("shotChat")] = shot(m_window, QStringLiteral("chat"));
		m_window->showPage(QStringLiteral("broadcast"));
		after(700, [=]() mutable {
			d[QStringLiteral("shotBroadcast")] = shot(m_window, QStringLiteral("broadcast-with-chat"));
			m_window->showPage(QStringLiteral("chat"));
			// Load: 3000 messages in bursts of 100 while the page is shown; the
			// history stays bounded and the UI keeps up.
			chat::ChatPrefs p = svc->prefs();
			const int capBefore = p.capacity;
			p.capacity = 1000;
			svc->setPrefs(p);
			QElapsedTimer t;
			t.start();
			auto burst = std::make_shared<int>(0);
			auto maxBurstMs = std::make_shared<qint64>(0);
			auto doBurst = std::make_shared<std::function<void()>>();
			*doBurst = [=]() mutable {
				QElapsedTimer bt;
				bt.start();
				for (int i = 0; i < 100; ++i)
					broker->injectFakeEvent(events::makeTestEvent(i % 7 == 0 ? QStringLiteral("chat-emote")
										      : QStringLiteral("chat")));
				*maxBurstMs = std::max(*maxBurstMs, bt.elapsed());
				if (++*burst < 30) {
					QTimer::singleShot(40, this, [doBurst]() { (*doBurst)(); });
					return;
				}
				const qint64 total = t.elapsed();
				after(600, [=]() mutable {
					d[QStringLiteral("load")] = QJsonObject{
						{QStringLiteral("messages"), 3000},
						{QStringLiteral("totalMs"), total},
						{QStringLiteral("maxBurstOf100Ms"), *maxBurstMs},
						{QStringLiteral("rowsAfter"), model->rowCount()},
						{QStringLiteral("capacity"), 1000}};
					if (model->rowCount() > 1000 + 60)
						prob << QStringLiteral("history not bounded (%1 rows)").arg(model->rowCount());
					if (*maxBurstMs > 1500)
						prob << QStringLiteral("burst of 100 took %1 ms").arg(*maxBurstMs);
					if (page && page->view()) {
						QScrollBar *sb = page->view()->verticalScrollBar();
						d[QStringLiteral("followsLatest")] = sb->value() >= sb->maximum() - 8;
					}
					d[QStringLiteral("shotLoad")] = shot(m_window, QStringLiteral("chat-load"));
					chat::ChatPrefs restore = svc->prefs();
					restore.capacity = capBefore;
					svc->setPrefs(restore);
					model->clearView();
					m_window->showPage(QStringLiteral("broadcast"));
					if (prob.isEmpty())
						pass(QStringLiteral("Chat lines, deletion, pause, bounded history and load"), d);
					else
						fail(prob.join(QStringLiteral("; ")), d);
				});
			};
			(*doBurst)();
		});
	});
}

} // namespace spindle::qa

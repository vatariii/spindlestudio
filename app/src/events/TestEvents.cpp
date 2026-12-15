// SPDX-License-Identifier: GPL-2.0-or-later
#include "events/TestEvents.hpp"

#include <QRandomGenerator>

namespace spindle::events {

using twitch::ActivityEvent;
using twitch::ChatBadge;
using twitch::ChatFragment;

namespace {
ChatFragment text(const QString &t)
{
	ChatFragment f;
	f.kind = ChatFragment::Kind::Text;
	f.text = t;
	return f;
}
} // namespace

QStringList testEventKinds()
{
	return {QStringLiteral("follow"),     QStringLiteral("sub"),       QStringLiteral("resub"),
		QStringLiteral("gift"),       QStringLiteral("cheer"),     QStringLiteral("raid"),
		QStringLiteral("redemption"), QStringLiteral("chat"),      QStringLiteral("chat-mod"),
		QStringLiteral("chat-emote"), QStringLiteral("chat-reply"), QStringLiteral("chat-long"),
		QStringLiteral("notice")};
}

ActivityEvent makeTestEvent(const QString &kind)
{
	ActivityEvent e;
	const int n = int(QRandomGenerator::global()->bounded(100, 1000));
	e.userLogin = QStringLiteral("test_viewer_%1").arg(n);
	e.userName = QStringLiteral("Test_Viewer_%1").arg(n);
	e.userId = QStringLiteral("test-%1").arg(n);
	e.fake = true;
	if (kind == QLatin1String("follow")) {
		e.type = QStringLiteral("channel.follow");
	} else if (kind == QLatin1String("sub")) {
		e.type = QStringLiteral("channel.subscribe");
		e.detail = QStringLiteral("Tier 1");
	} else if (kind == QLatin1String("resub")) {
		e.type = QStringLiteral("channel.subscription.message");
		e.detail = QStringLiteral("Tier 1");
		e.amount = 3;
		e.text = QStringLiteral("Three months already! (test message)");
	} else if (kind == QLatin1String("gift")) {
		e.type = QStringLiteral("channel.subscription.gift");
		e.detail = QStringLiteral("Tier 1");
		e.amount = 5;
		e.groupId = QStringLiteral("test-gift-%1").arg(n);
	} else if (kind == QLatin1String("cheer")) {
		e.type = QStringLiteral("channel.cheer");
		e.amount = 100;
		e.text = QStringLiteral("Cheer100 This is a test cheer.");
	} else if (kind == QLatin1String("raid")) {
		e.type = QStringLiteral("channel.raid");
		e.userLogin = QStringLiteral("test_raider_%1").arg(n);
		e.userName = QStringLiteral("Test_Raider_%1").arg(n);
		e.amount = 25;
	} else if (kind == QLatin1String("redemption")) {
		e.type = QStringLiteral("channel.channel_points_custom_reward_redemption.add");
		e.detail = QStringLiteral("Hydrate (test reward)");
		e.amount = 500;
		e.rewardId = QStringLiteral("test-reward");
		e.groupId = QStringLiteral("test-redemption-%1").arg(n);
		e.status = QStringLiteral("unfulfilled");
	} else if (kind.startsWith(QLatin1String("chat"))) {
		e.type = QStringLiteral("channel.chat.message");
		e.messageId = QStringLiteral("test-msg-%1-%2").arg(n).arg(QRandomGenerator::global()->generate());
		static const char *colors[] = {"#8A2BE2", "#1E90FF", "#FF7F50", "#2E8B57", ""};
		e.color = QString::fromLatin1(colors[n % 5]);
		if (kind == QLatin1String("chat-mod")) {
			e.badges = {ChatBadge{QStringLiteral("moderator"), QStringLiteral("1"), QString()}};
			e.fragments = {text(QStringLiteral("Test message from a moderator. Remember to stay hydrated!"))};
		} else if (kind == QLatin1String("chat-emote")) {
			ChatFragment em;
			em.kind = ChatFragment::Kind::Emote;
			em.text = QStringLiteral("Kappa");
			em.emoteId = QStringLiteral("25");
			e.fragments = {text(QStringLiteral("Test emote ")), em, text(QStringLiteral(" works"))};
		} else if (kind == QLatin1String("chat-reply")) {
			e.reply.parentMessageId = QStringLiteral("test-parent");
			e.reply.parentUserName = QStringLiteral("Test_Viewer_100");
			e.reply.parentText = QStringLiteral("What song is this?");
			e.fragments = {text(QStringLiteral("@Test_Viewer_100 it is in the now playing panel (test reply)"))};
		} else if (kind == QLatin1String("chat-long")) {
			e.fragments = {text(QStringLiteral(
				"This is a long test message to check wrapping: <b>not bold</b> <script>alert(1)</script> "
				"%1 %2 {{template}} https://example.invalid/averyveryveryverylongpathwithoutanyspacesatalltocheckbreaking "
				"and some more words after it."))};
		} else {
			e.badges = {ChatBadge{QStringLiteral("subscriber"), QStringLiteral("0"), QStringLiteral("3")}};
			e.fragments = {text(QStringLiteral("Hello from a test chat message."))};
		}
		e.text = QString();
		for (const ChatFragment &f : e.fragments)
			e.text += f.text;
	} else if (kind == QLatin1String("notice")) {
		e.type = QStringLiteral("channel.chat.notification");
		e.noticeType = QStringLiteral("resub");
		e.messageId = QStringLiteral("test-notice-%1").arg(n);
		e.detail = QStringLiteral("Test_Viewer_%1 subscribed at Tier 1. They've subscribed for 3 months! (test)").arg(n);
		e.fragments = {text(QStringLiteral("Glad to be here (test)"))};
	} else {
		return ActivityEvent();
	}
	return e;
}

} // namespace spindle::events

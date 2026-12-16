// SPDX-License-Identifier: GPL-2.0-or-later
//
// Stage 4 QA step s4findings: direct reproductions of the audit findings that
// had no test of their own. Each check records its measurements and problems
// under its finding id and the step moves on, so one run shows the state of
// every finding. SPINDLE_QA_FINDINGS (a comma list such as "F-01,F-04") runs
// a subset.
//  F-01 the log queue with a stalled writer: 4 threads x 2500 messages, the
//       enqueue latency, every accepted line written, every drop counted,
//       canaries scrubbed, and a flush that drains while the writer is paused.
//  F-02 a host sample blocked past the 5 s shutdown wait: the monitor goes
//       without aborting the process, and the thread ends later on its own.
//  F-04 synthetic secrets through diagnostics::sanitize, log::redact, the log
//       file and an exported report. Leaks are recorded by canary id only.
//  F-05 a control pipe that denies access: Refused, no retry of its own, one
//       attempt per Try again, and no connection made to the pipe.
//  F-10 handshake timeout, lease expiry and conflict, owner restart, and the
//       64 KiB limit in both directions.
//  F-11 temporary visibility: overlap, a manual change, a save, a collection
//       switch and the final save while a source is temporarily hidden.
//  F-12 runs blocked before they start or dropped from a full queue spend no
//       cooldown; the per-viewer cooldown table is pruned oldest first.
//  F-13 reward list back-off, the paged backlog, a live event racing the
//       backlog read, and back-off while the backlog keeps failing.
//  F-15 recording refused on a full or nearly full drive; no collection
//       switch while recording.
//  F-22 clearing a full chat behind an active filter; whole-word mentions.
//  F-26 the automation log after a restart: repeat counts kept, lines the
//       stalled writer dropped reported.
//  F-27 the overlay page copy: comments, raw text, refused constructs and
//       where the policy goes.
// Nothing reaches Twitch, Spindle or the owner's files: Twitch calls go to
// fixtures, the pipes have QA names and the collections are QA collections.
#include "qa/QaRunner.hpp"

#include "qa/QaChain.hpp"

#include "alerts/AlertEngine.hpp"
#include "app/Diagnostics.hpp"
#include "app/HealthMonitor.hpp"
#include "app/Studio.hpp"
#include "automation/Automation.hpp"
#include "automation/AutomationEngine.hpp"
#include "automation/Rewards.hpp"
#include "chat/ChatModel.hpp"
#include "core/AppSettings.hpp"
#include "core/Log.hpp"
#include "core/TestMedia.hpp"
#include "engine/BroadcastEngine.hpp"
#include "engine/ObsEngine.hpp"
#include "events/EventBus.hpp"
#include "music/SpindleControl.hpp"
#include "music/SpindleFakeOwner.hpp"
#include "overlay/LiquidGlassOverlay.hpp"
#include "twitch/TwitchBroker.hpp"
#include "ui/MainWindow.hpp"
#include "ui/Widgets.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QCoreApplication>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSettings>
#include <QSysInfo>
#include <QThread>
#include <QToolTip>
#include <QUuid>

#include <util/base.h>

#include <windows.h>
#include <sddl.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace spindle::qa {

using namespace engine;
using namespace automation;

namespace {

QString shortId()
{
	return QUuid::createUuid().toString(QUuid::Id128).left(12);
}

// The current log file from a mark on (its size when the mark was taken).
qint64 logMark()
{
	log::flush();
	return QFileInfo(log::currentLogFile()).size();
}

QString logSince(qint64 mark)
{
	log::flush();
	QFile f(log::currentLogFile());
	if (!f.open(QIODevice::ReadOnly))
		return QString();
	if (mark > 0 && mark <= f.size())
		f.seek(mark);
	return QString::fromUtf8(f.readAll());
}

struct Finding {
	QJsonObject data;
	QStringList problems;
	bool expect(bool ok, const QString &what)
	{
		if (!ok)
			problems << what;
		return ok;
	}
};

qint64 percentile(const std::vector<qint64> &sorted, double p)
{
	if (sorted.empty())
		return -1;
	const size_t i = std::min(sorted.size() - 1, size_t(p * double(sorted.size())));
	return sorted.at(i);
}

QString cpuName()
{
	QSettings reg(QStringLiteral("HKEY_LOCAL_MACHINE\\HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0"),
		      QSettings::NativeFormat);
	return reg.value(QStringLiteral("ProcessorNameString")).toString().simplified();
}

// --- F-01 ----------------------------------------------------------------------------------------

void runF01(Finding &f)
{
	const QString tag = QStringLiteral("qaf01-%1").arg(shortId());
	const QString secret = QStringLiteral("QaF01Secret%1").arg(shortId());
	const QString keyBody = QStringLiteral("QaCanaryKeyAbcdef12");
	const std::string key = "live_123456789_" + keyBody.toStdString();
	log::registerSecret(secret);
	const qint64 mark = logMark();
	const log::testing::QueueStats before = log::testing::stats();

	constexpr int kThreads = 4;
	constexpr int kPerThread = 2500;
	// Built first, so only the enqueue itself is timed.
	std::vector<std::vector<std::string>> messages(kThreads);
	for (int t = 0; t < kThreads; ++t) {
		messages[t].reserve(kPerThread);
		for (int j = 0; j < kPerThread; ++j) {
			std::string m = "[qa-f01] " + tag.toStdString() + " t" + std::to_string(t) + " n" + std::to_string(j);
			if (j % 50 == 0)
				m += " key " + key;
			if (j % 50 == 25)
				m += " secret " + secret.toStdString();
			if (j % 100 == 10)
				m += " pad " + std::string(1500, 'x'); // several slots
			messages[t].push_back(std::move(m));
		}
	}
	std::vector<std::vector<qint64>> latency(kThreads);
	std::vector<int> accepted(kThreads, 0), rejected(kThreads, 0);
	std::atomic<int> ready{0};
	std::atomic<bool> go{false};
	log::testing::pauseWriter(true);
	QElapsedTimer burst;
	std::vector<std::thread> threads;
	for (int t = 0; t < kThreads; ++t)
		threads.emplace_back([&, t]() {
			latency[t].reserve(kPerThread);
			++ready;
			while (!go.load())
				std::this_thread::yield();
			for (const std::string &m : messages[t]) {
				const auto a = std::chrono::steady_clock::now();
				const bool ok = log::testing::enqueueRaw(LOG_INFO, m.c_str());
				const auto b = std::chrono::steady_clock::now();
				latency[t].push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count());
				++(ok ? accepted[t] : rejected[t]);
			}
		});
	while (ready.load() < kThreads)
		std::this_thread::yield();
	burst.start();
	go.store(true);
	for (std::thread &th : threads)
		th.join();
	const qint64 burstUs = burst.nsecsElapsed() / 1000;
	const log::testing::QueueStats during = log::testing::stats();
	log::testing::pauseWriter(false);
	log::flush();
	const log::testing::QueueStats afterStats = log::testing::stats();

	std::vector<qint64> all;
	int acc = 0, rej = 0;
	for (int t = 0; t < kThreads; ++t) {
		all.insert(all.end(), latency[t].begin(), latency[t].end());
		acc += accepted[t];
		rej += rejected[t];
	}
	std::sort(all.begin(), all.end());
	const double p50 = percentile(all, 0.50) / 1000.0, p99 = percentile(all, 0.99) / 1000.0,
		     p999 = percentile(all, 0.999) / 1000.0, max = all.empty() ? -1 : all.back() / 1000.0;

	const QString text = logSince(mark);
	const int written = int(text.count(tag + QStringLiteral(" t")));
	qint64 noticed = 0;
	static const QRegularExpression notice(QStringLiteral("--- (\\d+) log message\\(s\\) dropped"));
	for (auto it = notice.globalMatch(text); it.hasNext();)
		noticed += it.next().captured(1).toLongLong();
	const bool keyLeaked = text.contains(keyBody);
	const bool secretLeaked = text.contains(secret);

	// A flush drains the queue while the writer is still paused.
	const QString tag2 = QStringLiteral("qaf01flush-%1").arg(shortId());
	const qint64 mark2 = logMark();
	log::testing::pauseWriter(true);
	int queued2 = 0;
	for (int i = 0; i < 3; ++i)
		queued2 += log::testing::enqueueRaw(LOG_INFO, (QStringLiteral("[qa-f01] %1 %2").arg(tag2).arg(i)).toUtf8().constData())
				   ? 1
				   : 0;
	const int flushedWhilePaused = int(logSince(mark2).count(tag2));
	log::testing::pauseWriter(false);
	log::forgetSecret(secret);

	f.data = QJsonObject{
		{QStringLiteral("hardware"),
		 QJsonObject{{QStringLiteral("cpu"), cpuName()},
			     {QStringLiteral("logicalProcessors"), int(std::thread::hardware_concurrency())},
			     {QStringLiteral("os"), QSysInfo::prettyProductName()}}},
		{QStringLiteral("threads"), kThreads},
		{QStringLiteral("messages"), kThreads * kPerThread},
		{QStringLiteral("capacitySlots"), before.capacitySlots},
		{QStringLiteral("slotBytes"), before.slotBytes},
		{QStringLiteral("usedSlotsAtEnd"), during.usedSlots},
		{QStringLiteral("accepted"), acc},
		{QStringLiteral("rejected"), rej},
		{QStringLiteral("burstUs"), burstUs},
		{QStringLiteral("enqueueUs"),
		 QJsonObject{{QStringLiteral("p50"), p50},
			     {QStringLiteral("p99"), p99},
			     {QStringLiteral("p999"), p999},
			     {QStringLiteral("max"), max}}},
		{QStringLiteral("droppedCounterGrew"), qint64(afterStats.droppedTotal - before.droppedTotal)},
		{QStringLiteral("droppedNoticesSum"), noticed},
		{QStringLiteral("taggedLinesWritten"), written},
		{QStringLiteral("streamKeyCanaryInLog"), keyLeaked},
		{QStringLiteral("registeredSecretInLog"), secretLeaked},
		{QStringLiteral("flushWhilePaused"), QStringLiteral("%1 of %2 queued lines written").arg(flushedWhilePaused).arg(queued2)}};
	f.expect(rej > 0, QStringLiteral("the stalled writer never filled the queue, so overflow was not exercised"));
	f.expect(p99 >= 0 && p99 < 50.0, QStringLiteral("p99 enqueue %1 µs (limit 50 µs)").arg(p99, 0, 'f', 2));
	f.expect(written == acc, QStringLiteral("%1 accepted lines but %2 written").arg(acc).arg(written));
	f.expect(noticed >= rej, QStringLiteral("%1 rejected but the log reports %2 dropped").arg(rej).arg(noticed));
	f.expect(qint64(afterStats.droppedTotal - before.droppedTotal) >= rej,
		 QStringLiteral("the drop counter grew less than the rejections"));
	f.expect(!keyLeaked && !secretLeaked, QStringLiteral("a canary reached the log file unscrubbed"));
	f.expect(queued2 == 3 && flushedWhilePaused == 3, QStringLiteral("a flush while the writer is paused did not write"));
}

// --- F-04 ----------------------------------------------------------------------------------------

struct Canary {
	QString id;
	QString text;
	QStringList secrets; // none of these may survive
};

QVector<Canary> canaries(const QString &registered)
{
	return {
		{QStringLiteral("c1-userinfo"), QStringLiteral("rtmp://qauserc1:QaPassw0rdC1@ingest.example.test/live/QaPathC1"),
		 {QStringLiteral("qauserc1"), QStringLiteral("QaPassw0rdC1"), QStringLiteral("QaPathC1")}},
		{QStringLiteral("c2-percent-encoded"),
		 QStringLiteral("srt://ingest.example.test:9000?streamid=publish%3Alive%2FQaEncC2Secret&passphrase=QaPassC2phrase"),
		 {QStringLiteral("QaEncC2Secret"), QStringLiteral("QaPassC2phrase")}},
		{QStringLiteral("c3-at-in-password"), QStringLiteral("rtmps://qa:pw@QaC3Secret@ingest.example.test/app"),
		 {QStringLiteral("QaC3Secret"), QStringLiteral("pw@")}},
		{QStringLiteral("c4-ipv6"), QStringLiteral("rtmp://[fd00::1234]:1935/live/QaC4KeyValue"),
		 {QStringLiteral("QaC4KeyValue")}},
		{QStringLiteral("c5-srt-query"),
		 QStringLiteral("srt://203.0.113.5:9000?mode=caller&streamid=QaC5Stream&passphrase=QaC5Passphrase"),
		 {QStringLiteral("QaC5Stream"), QStringLiteral("QaC5Passphrase")}},
		{QStringLiteral("c6-empty-host"), QStringLiteral("rtmp:///live/QaC6KeyValue"), {QStringLiteral("QaC6KeyValue")}},
		{QStringLiteral("c7-single-slash"), QStringLiteral("rtmp:/ingest.example.test/live/QaC7KeyValue"),
		 {QStringLiteral("QaC7KeyValue")}},
		{QStringLiteral("c8-encoder-json"),
		 QStringLiteral("{\"bitrate\":6000,\"password\":\"QaC8Password\",\"passphrase\":\"QaC8Phrase\",\"api_key\":"
				"\"QaC8ApiKey\",\"token\":\"QaC8Token\",\"secret\":\"QaC8Secret\",\"stream_key\":\"QaC8StreamKey\","
				"\"key\":\"QaC8KeyValue\",\"nested\":{\"auth_token\":\"QaC8AuthToken\",\"url\":"
				"\"https://u:QaC8UrlPass@example.test/x?sig=QaC8Sig\"}}"),
		 {QStringLiteral("QaC8Password"), QStringLiteral("QaC8Phrase"), QStringLiteral("QaC8ApiKey"),
		  QStringLiteral("QaC8Token"), QStringLiteral("QaC8Secret"), QStringLiteral("QaC8StreamKey"),
		  QStringLiteral("QaC8KeyValue"), QStringLiteral("QaC8AuthToken"), QStringLiteral("QaC8UrlPass"),
		  QStringLiteral("QaC8Sig")}},
		{QStringLiteral("c9-registered"), QStringLiteral("the value is %1 here").arg(registered), {registered}},
		{QStringLiteral("c10-live-key"), QStringLiteral("key live_123456789_QaC10abcdefgh used"),
		 {QStringLiteral("QaC10abcdefgh")}},
		{QStringLiteral("c11-bearer"), QStringLiteral("Authorization: Bearer QaC11TokenValue123"),
		 {QStringLiteral("QaC11TokenValue123")}},
		{QStringLiteral("c12-query-token"), QStringLiteral("https://api.example.test/cb?access_token=QaC12AccessTok&x=1"),
		 {QStringLiteral("QaC12AccessTok")}},
		{QStringLiteral("c13-plain-assignment"), QStringLiteral("password=QaC13Pass secret: QaC13Secret"),
		 {QStringLiteral("QaC13Pass"), QStringLiteral("QaC13Secret")}},
	};
}

QJsonArray leaks(const QVector<Canary> &list, const std::function<QString(const Canary &)> &seen)
{
	QJsonArray out;
	for (const Canary &c : list) {
		const QString s = seen(c);
		for (const QString &secret : c.secrets)
			if (s.contains(secret)) {
				out.append(c.id);
				break;
			}
	}
	return out;
}

// --- F-13 ----------------------------------------------------------------------------------------

twitch::HelixResult helix(int status, const QJsonArray &data = {}, const QString &cursor = {})
{
	twitch::HelixResult r;
	r.httpStatus = status;
	r.ok = status >= 200 && status < 300;
	r.data = data;
	r.cursor = cursor;
	if (!r.ok)
		r.error = QStringLiteral("Twitch is unavailable (QA fixture, HTTP %1).").arg(status);
	return r;
}

// One manageable reward with three pages of waiting redemptions (50, 50, 20).
class BacklogRewards final : public RewardsBackend {
public:
	int listFailuresLeft = 0; // the reward list answers 503 this many times
	bool backlogFails = false;
	bool hold = false; // backlog pages wait for release()
	QVector<qint64> listCalls;    // ms since `clock` started, onlyManageable=false calls
	QVector<qint64> backlogCalls; // ms
	QStringList cursors;
	QElapsedTimer clock;
	std::vector<std::function<void()>> held;

	BacklogRewards() { clock.start(); }
	bool fixture() const override { return true; }
	QString readBlocker() const override { return QString(); }
	QString writeBlocker() const override { return QString(); }
	void listRewards(bool onlyManageable, Done done) override
	{
		if (!onlyManageable)
			listCalls << clock.elapsed();
		twitch::HelixResult r;
		if (!onlyManageable && listFailuresLeft > 0) {
			--listFailuresLeft;
			r = helix(503);
		} else {
			r = helix(200, QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("qa-bl")},
							      {QStringLiteral("title"), QStringLiteral("QA backlog")},
							      {QStringLiteral("cost"), 100},
							      {QStringLiteral("is_enabled"), true}}});
		}
		QTimer::singleShot(20, qApp, [done, r]() { done(r); });
	}
	void createReward(const QJsonObject &, Done done) override { refuse(done); }
	void updateReward(const QString &, const QJsonObject &, Done done) override { refuse(done); }
	void updateRedemption(const QString &, const QString &, const QString &, Done done) override { refuse(done); }
	void listUnfulfilled(const QString &rewardId, const QString &after, Done done) override
	{
		backlogCalls << clock.elapsed();
		cursors << after;
		twitch::HelixResult r;
		if (backlogFails) {
			r = helix(503);
		} else {
			const int page = after.isEmpty() ? 0 : after == QLatin1String("c1") ? 1 : 2;
			const int count = page < 2 ? 50 : 20;
			QJsonArray data;
			for (int i = 0; i < count; ++i)
				data.append(QJsonObject{
					{QStringLiteral("id"), QStringLiteral("bl-%1-%2").arg(page).arg(i)},
					{QStringLiteral("user_name"), QStringLiteral("QaViewer%1").arg(page * 50 + i)},
					{QStringLiteral("user_input"), QString()},
					{QStringLiteral("status"), QStringLiteral("UNFULFILLED")},
					{QStringLiteral("redeemed_at"),
					 QDateTime::currentDateTimeUtc().addSecs(-(page * 50 + i)).toString(Qt::ISODate)},
					{QStringLiteral("reward"), QJsonObject{{QStringLiteral("id"), rewardId},
									       {QStringLiteral("title"), QStringLiteral("QA backlog")},
									       {QStringLiteral("cost"), 100}}}});
			r = helix(200, data, page == 0 ? QStringLiteral("c1") : page == 1 ? QStringLiteral("c2") : QString());
		}
		if (hold) {
			held.push_back([done, r]() { done(r); });
			return;
		}
		QTimer::singleShot(20, qApp, [done, r]() { done(r); });
	}
	void release()
	{
		auto list = std::move(held);
		held.clear();
		for (auto &fn : list)
			fn();
	}

private:
	static void refuse(Done done)
	{
		QTimer::singleShot(10, qApp, [done]() { done(helix(403)); });
	}
};

events::BusEvent liveTwitch(twitch::ActivityEvent t)
{
	events::BusEvent e;
	e.origin = events::Origin::Live;
	e.at = QDateTime::currentDateTimeUtc();
	e.kind = events::kindOf(t);
	e.twitch = std::move(t);
	return e;
}

twitch::ActivityEvent twitchEvent(const QString &type, const QString &id, const QString &user)
{
	twitch::ActivityEvent t;
	t.type = type;
	t.id = id;
	t.timestamp = QDateTime::currentDateTimeUtc();
	t.userLogin = user.toLower();
	t.userName = user;
	t.userId = QStringLiteral("uid-") + user.toLower();
	return t;
}

class QuietOutlet final : public TwitchOutlet {
public:
	bool fixture() const override { return true; }
	QString chatBlocker() const override { return QString(); }
	void sendBotChat(const QString &, Done done) override
	{
		QTimer::singleShot(20, qApp, [done]() { done(helix(200)); });
	}
	QString botUserId() const override { return QStringLiteral("fixture-bot"); }
	QString broadcasterId() const override { return QStringLiteral("fixture-broadcaster"); }
};

// --- F-11: the saved visibility of a scene item ------------------------------------------------

// The "visible" saved for item `itemId` of the scene with `sceneUuid`, or
// -1 when the file has no such item.
int savedVisible(const QJsonValue &v, const QString &sceneUuid, qint64 itemId)
{
	if (v.isArray()) {
		for (const QJsonValue &x : v.toArray()) {
			const int r = savedVisible(x, sceneUuid, itemId);
			if (r >= 0)
				return r;
		}
		return -1;
	}
	if (!v.isObject())
		return -1;
	const QJsonObject o = v.toObject();
	if (o.value(QStringLiteral("uuid")).toString() == sceneUuid) {
		for (const QJsonValue &it : o.value(QStringLiteral("settings")).toObject().value(QStringLiteral("items")).toArray()) {
			const QJsonObject item = it.toObject();
			if (qint64(item.value(QStringLiteral("id")).toDouble()) == itemId)
				return item.value(QStringLiteral("visible")).toBool(true) ? 1 : 0;
		}
	}
	for (auto it = o.begin(); it != o.end(); ++it)
		if (it.value().isArray() || it.value().isObject()) {
			const int r = savedVisible(it.value(), sceneUuid, itemId);
			if (r >= 0)
				return r;
		}
	return -1;
}

int savedVisibleIn(const QString &file, const QString &sceneUuid, qint64 itemId)
{
	QFile f(file);
	if (!f.open(QIODevice::ReadOnly))
		return -1;
	return savedVisible(QJsonDocument::fromJson(f.readAll()).object(), sceneUuid, itemId);
}

// --- F-22 ----------------------------------------------------------------------------------------

events::BusEvent chatEvent(const QString &type, const QString &messageId, int user, const QString &text)
{
	twitch::ActivityEvent t = twitchEvent(type, QStringLiteral("qa-%1").arg(messageId), QStringLiteral("QaChatter%1").arg(user));
	t.messageId = messageId;
	t.text = text;
	return liveTwitch(t);
}

void runF22(Finding &f)
{
	chat::ChatModel model;
	model.setCapacity(chat::ChatModel::kMaxCapacity);
	model.setOwner(QStringLiteral("uid-owner"), QStringLiteral("vat"));
	chat::ChatFilter filter;
	filter.setSourceModel(&model);
	const QString msgType = QStringLiteral("channel.chat.message");
	for (int i = 0; i < chat::ChatModel::kMaxCapacity; ++i)
		model.apply(chatEvent(msgType, QStringLiteral("m%1").arg(i), i % 50,
				      i % 10 == 0 ? QStringLiteral("hello @vat number %1").arg(i)
						  : QStringLiteral("hello chat number %1").arg(i)));
	filter.setMode(chat::ChatFilter::Mode::Mentions);
	filter.setSearch(QStringLiteral("hello"));
	const int rows = model.rowCount(), shown = filter.rowCount();

	auto timed = [&](const events::BusEvent &e) {
		QElapsedTimer t;
		t.start();
		model.apply(e);
		return t.nsecsElapsed() / 1e6;
	};
	events::BusEvent del = chatEvent(QStringLiteral("channel.chat.message_delete"), QStringLiteral("m4990"), 0, QString());
	const double deleteMs = timed(del);
	events::BusEvent userClear = chatEvent(QStringLiteral("channel.chat.clear_user_messages"), QStringLiteral("x"), 0, QString());
	userClear.twitch.targetUserId = QStringLiteral("uid-qachatter7");
	userClear.twitch.targetLogin = QStringLiteral("qachatter7");
	const double userClearMs = timed(userClear);
	const double clearMs = timed(chatEvent(QStringLiteral("channel.chat.clear"), QStringLiteral("y"), 0, QString()));
	int deleted = 0;
	for (int i = 0; i < model.rowCount(); ++i)
		if (const chat::ChatLine *l = model.lineAt(i))
			deleted += l->deleted ? 1 : 0;

	struct Case {
		const char *text;
		bool expected;
	};
	const Case cases[] = {
		{"hi @vat", true},        {"hi @vatari", false},   {"@vat, hi", true},     {"@VAT hi", true},
		{"email@vat", false},     {"@vat_", false},        {"@vat1 x", false},     {"(@vat)", true},
		{"@vat\u00e4", false},         {"@vat!", true},         {"vat", false},         {"@@vat", true},
		{"x @vatari @vat", true}, {"@vat\u00e9", false},   {"@vat\u3000ok", true}, {"", false},
	};
	QJsonArray wrong;
	for (const Case &c : cases)
		if (chat::mentionsLogin(QString::fromUtf8(c.text), QStringLiteral("vat")) != c.expected)
			wrong.append(QString::fromUtf8(c.text));
	f.data = QJsonObject{{QStringLiteral("rows"), rows},
			     {QStringLiteral("shownByActiveFilter"), shown},
			     {QStringLiteral("filterActive"), filter.isActive()},
			     {QStringLiteral("deleteOneMs"), deleteMs},
			     {QStringLiteral("clearOneViewerMs"), userClearMs},
			     {QStringLiteral("clearAllMs"), clearMs},
			     {QStringLiteral("linesMarkedDeleted"), deleted},
			     {QStringLiteral("mentionCases"), int(std::size(cases))},
			     {QStringLiteral("mentionCasesWrong"), wrong}};
	f.expect(rows == chat::ChatModel::kMaxCapacity, QStringLiteral("the chat did not hold %1 lines").arg(rows));
	f.expect(filter.isActive() && shown == chat::ChatModel::kMaxCapacity / 10,
		 QStringLiteral("the mentions filter shows %1 lines").arg(shown));
	f.expect(clearMs < 5.0, QStringLiteral("clearing %1 lines took %2 ms (limit 5 ms)").arg(rows).arg(clearMs, 0, 'f', 2));
	f.expect(deleteMs < 5.0 && userClearMs < 5.0, QStringLiteral("a delete or a viewer clear took 5 ms or more"));
	f.expect(deleted >= rows - 1, QStringLiteral("only %1 lines marked deleted after the clear").arg(deleted));
	f.expect(wrong.isEmpty(), QStringLiteral("mention cases decided wrongly"));
}

// --- F-27 ----------------------------------------------------------------------------------------

void runF27(Finding &f)
{
	const QString head = QStringLiteral("<head><meta charset=\"utf-8\"><title>Overlay</title>"
					    "<link rel=\"stylesheet\" href=\"style.css\"></head>");
	const QString scripts = QStringLiteral("<script src=\"config.js\"></script>\n<script src=\"twitch-auth.js\"></script>\n"
					       "<script src=\"script.js\"></script>");
	auto page = [](const QString &h, const QString &body) {
		return QStringLiteral("<!doctype html>\n<html>%1\n<body><div id=\"chat\"></div>\n%2\n</body></html>").arg(h, body);
	};
	struct Case {
		QString id;
		QString html;
		bool accepted;
	};
	const QVector<Case> cases{
		{QStringLiteral("valid"), page(head, scripts), true},
		{QStringLiteral("commented-script"),
		 page(head, QStringLiteral("<!-- <script src=\"evil.js\"></script> -->\n") + scripts), true},
		{QStringLiteral("unknown-script"), page(head, QStringLiteral("<script src=\"evil.js\"></script>\n") + scripts), false},
		{QStringLiteral("inline-script"), page(head, QStringLiteral("<script>alert(1)</script>\n") + scripts), false},
		{QStringLiteral("head-in-comment"), QStringLiteral("<!-- <head> -->") + page(head, scripts), true},
		{QStringLiteral("unclosed-comment"), page(head, scripts + QStringLiteral("\n<!-- never closed")), false},
		{QStringLiteral("no-head"), page(QString(), scripts), false},
		{QStringLiteral("script-before-head"),
		 QStringLiteral("<!doctype html><html><script src=\"config.js\"></script>%1<body>"
				"<script src=\"script.js\"></script></body></html>")
			 .arg(head),
		 false},
		{QStringLiteral("meta-refresh"),
		 page(QStringLiteral("<head><meta http-equiv=\"Refresh\" content=\"0;url=https://example.test/\"></head>"), scripts),
		 false},
		{QStringLiteral("base"), page(QStringLiteral("<head><base href=\"https://example.test/\"></head>"), scripts), false},
		{QStringLiteral("plaintext"), page(head, scripts + QStringLiteral("<plaintext>")), false},
		{QStringLiteral("script-before-config"),
		 page(head, QStringLiteral("<script src=\"script.js\"></script>\n<script src=\"config.js\"></script>")), false},
		{QStringLiteral("script-in-title"),
		 page(QStringLiteral("<head><title><script src=\"evil.js\"></script></title></head>"), scripts), true},
		{QStringLiteral("script-in-textarea"),
		 page(head, QStringLiteral("<textarea><script>alert(1)</script></textarea>\n") + scripts), true},
		{QStringLiteral("gt-in-attribute"), page(head, QStringLiteral("<div title=\"a>b\" data-x='c>d'></div>\n") + scripts),
		 true},
		{QStringLiteral("uppercase"),
		 QStringLiteral("<!DOCTYPE html><HTML><HEAD><TITLE>x</TITLE></HEAD><BODY><SCRIPT SRC=\"config.js\"></SCRIPT>"
				"<SCRIPT SRC=\"script.js\"></SCRIPT></BODY></HTML>"),
		 true},
		{QStringLiteral("unterminated-tag"), page(head, scripts) + QStringLiteral("<div class=\"x"), false},
		{QStringLiteral("unclosed-script"), page(head, scripts + QStringLiteral("<script src=\"badges.js\">")), false},
		{QStringLiteral("no-config"), page(head, QStringLiteral("<script src=\"script.js\"></script>")), false},
		// MUS-5: content before <head> makes the browser ignore that tag, so
		// the policy would land outside the real head.
		{QStringLiteral("element-before-head"),
		 QStringLiteral("<!doctype html><html><div id=\"chat\"></div>%1<body>%2</body></html>").arg(head, scripts), false},
		{QStringLiteral("text-before-head"),
		 QStringLiteral("<!doctype html><html>Overlay %1<body>%2</body></html>").arg(head, scripts), false},
		// An end tag or a non-HTML space before <head> does the same; HTML
		// white space and a leading byte order mark do not.
		{QStringLiteral("end-tag-before-head"),
		 QStringLiteral("<!doctype html><html></br>%1<body>%2</body></html>").arg(head, scripts), false},
		{QStringLiteral("nbsp-before-head"),
		 QStringLiteral("<!doctype html><html>%1%2<body>%3</body></html>").arg(QString(QChar(0x00A0)), head, scripts), false},
		{QStringLiteral("html-space-before-head"),
		 QStringLiteral("<!doctype html>\r\n<html>\t\f %1<body>%2</body></html>").arg(head, scripts), true},
		{QStringLiteral("bom-start"), QString(QChar(0xFEFF)) + page(head, scripts), true},
	};
	QJsonArray results;
	for (const Case &c : cases) {
		QString error;
		const QString out = overlay::LiquidGlassOverlay::transformIndexForTesting(c.html, &error);
		const bool accepted = !out.isEmpty();
		QJsonObject r{{QStringLiteral("case"), c.id}, {QStringLiteral("accepted"), accepted}};
		if (!accepted)
			r[QStringLiteral("reason")] = error;
		f.expect(accepted == c.accepted, QStringLiteral("%1: %2").arg(c.id, accepted ? QStringLiteral("accepted")
												: QStringLiteral("refused: ") + error));
		if (accepted) {
			const int policies = int(out.count(QStringLiteral("Content-Security-Policy")));
			const qsizetype headAt = out.indexOf(QStringLiteral("<head>"), 0, Qt::CaseInsensitive);
			const qsizetype policyAt = out.indexOf(QStringLiteral("Content-Security-Policy"));
			// Right after the real <head>: before anything else that head holds.
			const QString between = out.mid(headAt + 6, policyAt - headAt - 6);
			const bool rightAfterHead = headAt >= 0 && policyAt > headAt && !between.contains(QLatin1Char('<') + QStringLiteral("meta charset")) &&
						   !between.contains(QStringLiteral("<title"), Qt::CaseInsensitive) &&
						   !between.contains(QStringLiteral("<script"), Qt::CaseInsensitive);
			r[QStringLiteral("policies")] = policies;
			r[QStringLiteral("policyRightAfterHead")] = rightAfterHead;
			r[QStringLiteral("twitchAuthLeftOut")] = !out.contains(QStringLiteral("twitch-auth"));
			f.expect(policies == 1, QStringLiteral("%1: %2 policies in the copy").arg(c.id).arg(policies));
			f.expect(rightAfterHead, QStringLiteral("%1: the policy is not right after the real <head>").arg(c.id));
			f.expect(!out.contains(QStringLiteral("twitch-auth")), QStringLiteral("%1: twitch-auth.js kept").arg(c.id));
			if (c.id == QLatin1String("commented-script"))
				f.expect(!out.contains(QStringLiteral("evil.js")), QStringLiteral("commented script kept in the copy"));
			if (c.id == QLatin1String("gt-in-attribute"))
				f.expect(out.contains(QStringLiteral("title=\"a>b\"")), QStringLiteral("an attribute with '>' was cut"));
			if (c.id == QLatin1String("valid"))
				f.expect(out.contains(QStringLiteral("studio-guard.js")) && out.contains(QStringLiteral("studio-bridge.js")),
					 QStringLiteral("the guard or the bridge is missing from the copy"));
		}
		results.append(r);
	}
	f.data = QJsonObject{{QStringLiteral("cases"), results}};
}

// Coverage review (UIA-1, UIA-3, UIB-1): text from outside never becomes
// HTML in a label or a tooltip. Nothing is shown and nothing is loaded.
void runPlainText(Finding &f)
{
	const QString payload = QStringLiteral("<img src=\"file://qa.invalid/x.png\" width=3000><h1>spoof</h1>");
	QWidget host;
	QLabel *elided = ui::elidedLabel(payload, &host);
	QLabel *helper = ui::label(payload, nullptr, &host);
	auto *raw = new QLabel(payload, &host); // any other label in the app
	host.ensurePolished();
	raw->ensurePolished();
	const QString tip = ui::plainToolTip(payload);
	f.data = QJsonObject{{QStringLiteral("elidedFormat"), int(elided->textFormat())},
			     {QStringLiteral("labelFormat"), int(helper->textFormat())},
			     {QStringLiteral("polishedRawFormat"), int(raw->textFormat())},
			     {QStringLiteral("tooltip"), tip},
			     {QStringLiteral("plainTooltipUnchanged"), ui::plainToolTip(QStringLiteral("plain text")) ==
										       QLatin1String("plain text")}};
	f.expect(elided->textFormat() == Qt::PlainText, QStringLiteral("the elided label is not plain text"));
	f.expect(helper->textFormat() == Qt::PlainText, QStringLiteral("ui::label is not plain text"));
	f.expect(raw->textFormat() == Qt::PlainText, QStringLiteral("a polished QLabel is not plain text"));
	f.expect(!tip.contains(QStringLiteral("<img")) && tip.contains(QStringLiteral("&lt;img")),
		 QStringLiteral("the tooltip text is not escaped"));
	f.expect(ui::plainToolTip(QStringLiteral("plain text")) == QLatin1String("plain text"),
		 QStringLiteral("plain tooltip text was changed"));
	// Qt's tooltip label must still read the escaped text as rich text, or it
	// shows "&lt;img" instead of "<img" (review of UIA-1).
	// The label is looked up by its text, not by whether it is visible: right
	// after showText() it is not visible yet, even with the fade effect off
	// (logs 458 and 471).
	QToolTip::showText(QPoint(0, 0), tip);
	int tipFormat = -1;
	QJsonArray labels;
	for (QWidget *top : QApplication::topLevelWidgets()) {
		auto *l = qobject_cast<QLabel *>(top);
		if (!l || !l->inherits("QTipLabel"))
			continue;
		const bool ours = l->text() == tip;
		labels.append(QJsonObject{{QStringLiteral("format"), int(l->textFormat())},
					  {QStringLiteral("visible"), l->isVisible()},
					  {QStringLiteral("ourText"), ours}});
		if (ours)
			tipFormat = int(l->textFormat());
	}
	const bool shownNow = QToolTip::isVisible();
	QToolTip::hideText();
	QJsonObject d = f.data;
	d[QStringLiteral("tipLabelFormat")] = tipFormat;
	d[QStringLiteral("tipLabels")] = labels;
	d[QStringLiteral("tipVisibleAtOnce")] = shownNow;
	d[QStringLiteral("fadeTooltipEffect")] = QApplication::isEffectEnabled(Qt::UI_FadeTooltip);
	f.data = d;
	f.expect(tipFormat >= 0, QStringLiteral("no tooltip label holds the tooltip text"));
	f.expect(tipFormat >= 0 && tipFormat != int(Qt::PlainText),
		 QStringLiteral("the tooltip label is plain text, so escaped tooltips show their escaping"));
}

// Waits for one reply of a control connection (or reports "timeout").
void controlReply(music::SpindleControl *c, const QString &id, int timeoutMs,
		  std::function<void(const music::ControlReply &, qint64 ms)> then)
{
	auto done = std::make_shared<bool>(false);
	auto conn = std::make_shared<QMetaObject::Connection>();
	auto clock = std::make_shared<QElapsedTimer>();
	clock->start();
	*conn = QObject::connect(c, &music::SpindleControl::replied, c, [=](const music::ControlReply &r) {
		if (*done || r.requestId != id)
			return;
		*done = true;
		QObject::disconnect(*conn);
		then(r, clock->elapsed());
	});
	QTimer::singleShot(timeoutMs, c, [=]() {
		if (*done)
			return;
		*done = true;
		QObject::disconnect(*conn);
		music::ControlReply r;
		r.requestId = id;
		r.result = QStringLiteral("timeout");
		then(r, clock->elapsed());
	});
}

} // namespace

void QaRunner::stepStage4Findings()
{
	m_watchdog.start(480000);
	const QStringList only = qEnvironmentVariable("SPINDLE_QA_FINDINGS").split(QLatin1Char(','), Qt::SkipEmptyParts);
	auto want = [only](const char *id) { return only.isEmpty() || only.contains(QString::fromLatin1(id)); };
	auto report = std::make_shared<QJsonObject>();
	auto record = [report](const char *id, const Finding &f) {
		QJsonObject o = f.data;
		o[QStringLiteral("ok")] = f.problems.isEmpty();
		o[QStringLiteral("problems")] = QJsonArray::fromStringList(f.problems);
		(*report)[QString::fromLatin1(id)] = o;
	};
	auto chain = std::make_shared<Chain>();

	// --- synchronous checks ----------------------------------------------------------------
	chain->then([=](std::function<void()> next) {
		if (want("F-27")) {
			Finding f;
			runF27(f);
			record("F-27", f);
		}
		if (want("F-22")) {
			Finding f;
			runF22(f);
			record("F-22", f);
		}
		if (want("F-01")) {
			Finding f;
			runF01(f);
			record("F-01", f);
		}
		if (want("UIA-1")) {
			Finding f;
			runPlainText(f);
			record("UIA-1", f);
		}
		next();
	});

	// --- UIA-2: an Alerts event checkbox survives its own toggle --------------------------
	chain->then([=](std::function<void()> next) {
		if (!want("UIA-2"))
			return next();
		Finding f;
		QWidget *alertsPage = m_window->page(QStringLiteral("alerts"));
		QCheckBox *found = nullptr;
		if (alertsPage)
			for (QCheckBox *b : alertsPage->findChildren<QCheckBox *>())
				if (b->accessibleName().startsWith(QLatin1String("Play ")) &&
				    b->accessibleName().endsWith(QLatin1String(" alerts"))) {
					found = b;
					break;
				}
		if (!f.expect(found != nullptr, QStringLiteral("no Alerts event checkbox found"))) {
			record("UIA-2", f);
			return next();
		}
		const QPointer<QCheckBox> box(found);
		const QString name = found->accessibleName();
		const bool before = found->isChecked();
		found->toggle(); // toggled -> setRule -> changed -> refresh, synchronously
		const bool aliveAfterToggle = !box.isNull();
		const bool flipped = box && box->isChecked() != before;
		if (box)
			box->toggle(); // back to how it was
		QTimer::singleShot(300, this, [=]() mutable {
			Finding g = f;
			g.data = QJsonObject{{QStringLiteral("checkbox"), name},
					     {QStringLiteral("aliveAfterToggle"), aliveAfterToggle},
					     {QStringLiteral("flipped"), flipped},
					     {QStringLiteral("aliveAfterRestore"), !box.isNull()},
					     {QStringLiteral("restored"), box && box->isChecked() == before}};
			g.expect(aliveAfterToggle, QStringLiteral("the checkbox was deleted inside its own toggled signal"));
			g.expect(flipped, QStringLiteral("the toggle did not stick"));
			g.expect(!box.isNull() && box->isChecked() == before, QStringLiteral("the rule was not restored"));
			record("UIA-2", g);
			next();
		});
	});

	// --- UIC-4: the Audio page track matrix text follows a route changed elsewhere --------
	chain->then([=](std::function<void()> next) {
		if (!want("UIC-4"))
			return next();
		auto f = std::make_shared<Finding>();
		BroadcastEngine *eng = m_studio->engine();
		QWidget *audioPage = m_window->page(QStringLiteral("audio"));
		// Its own fixture channel, so the check never depends on the
		// computer's audio devices (an isolated profile may have none).
		QString err;
		const QString scene = eng->currentSceneUuid();
		const QString tone = testmedia::ensureSteadyTone(QDir(m_out).filePath(QStringLiteral("media")), 330, &err);
		const QJsonObject toneSettings{{QStringLiteral("local_file"), QDir::toNativeSeparators(tone)},
					       {QStringLiteral("is_local_file"), true},
					       {QStringLiteral("looping"), true}};
		const QString toneName = QStringLiteral("QA track tone");
		const qint64 item = scene.isEmpty() || tone.isEmpty()
					    ? 0
					    : eng->addSource(scene, QStringLiteral("ffmpeg_source"), toneName,
							     QString::fromUtf8(QJsonDocument(toneSettings).toJson(QJsonDocument::Compact)),
							     &err);
		if (!f->expect(item > 0 && audioPage, QStringLiteral("no fixture audio channel or Audio page: %1").arg(err))) {
			record("UIC-4", *f);
			return next();
		}
		m_window->showPage(QStringLiteral("audio"));
		auto channel = [eng, toneName]() {
			for (const AudioChannelInfo &c : eng->audioChannels())
				if (c.name == toneName)
					return c;
			return AudioChannelInfo();
		};
		auto cellFor = [audioPage, toneName]() -> QPushButton * {
			const QString want2 = QStringLiteral("%1 on track 2").arg(toneName);
			for (QPushButton *b : audioPage->findChildren<QPushButton *>())
				if (b->accessibleName().startsWith(want2))
					return b;
			return nullptr;
		};
		auto cleanup = [=]() {
			eng->removeItem(scene, item);
			m_window->showPage(QStringLiteral("broadcast"));
		};
		waitFor([=]() { return !channel().sourceUuid.isEmpty() && cellFor(); }, 5000, [=](bool found) {
			if (!f->expect(found, QStringLiteral("no track 2 cell for the fixture tone"))) {
				cleanup();
				record("UIC-4", *f);
				return next();
			}
			const AudioChannelInfo c = channel();
			QPointer<QPushButton> cell = cellFor();
			const uint32_t original = c.mixers;
			const bool turnOn = !(original & 2u);
			eng->setMixers(c.sourceUuid, turnOn ? (original | 2u) : (original & ~2u)); // as the inspector does
			QTimer::singleShot(800, this, [=]() {
				const bool checked = cell && cell->isChecked();
				const QString text = cell ? cell->text() : QString();
				f->data = QJsonObject{{QStringLiteral("channel"), c.name},
						      {QStringLiteral("routedOn"), turnOn},
						      {QStringLiteral("checked"), checked},
						      {QStringLiteral("text"), text}};
				f->expect(checked == turnOn, QStringLiteral("the cell's checked state did not follow the route"));
				f->expect(text == (turnOn ? QStringLiteral("On") : QStringLiteral("—")),
					  QStringLiteral("the cell reads \"%1\" while the route is %2")
						  .arg(text, turnOn ? QStringLiteral("on") : QStringLiteral("off")));
				cleanup();
				QTimer::singleShot(300, this, [=]() {
					record("UIC-4", *f);
					next();
				});
			});
		});
	});

	// --- F-04: secrets in reports and logs -------------------------------------------------
	chain->then([=](std::function<void()> next) {
		if (!want("F-04"))
			return next();
		Finding f;
		const QString registered = QStringLiteral("QaC9Registered%1").arg(shortId());
		log::registerSecret(registered);
		const QVector<Canary> list = canaries(registered);
		const qint64 mark = logMark();
		for (const Canary &c : list)
			log::info("[qa-f04] %s %s", c.id.toUtf8().constData(), c.text.toUtf8().constData());
		const QString logText = logSince(mark);

		ProfileConfig &p = m_studio->settings().profile();
		const QString server = p.stream.server, recJson = p.recording.videoEncoderSettingsJson,
			      streamJson = p.stream.videoEncoderSettingsJson;
		p.stream.server = list.at(0).text;
		p.recording.videoEncoderSettingsJson = list.at(7).text;
		p.stream.videoEncoderSettingsJson = list.at(7).text;
		const QString file = QDir(m_out).filePath(QStringLiteral("s4-findings-report.txt"));
		QString err;
		const bool exported = diagnostics::exportReport(m_studio, file, &err);
		p.stream.server = server;
		p.recording.videoEncoderSettingsJson = recJson;
		p.stream.videoEncoderSettingsJson = streamJson;
		QString reportText;
		{
			QFile rf(file);
			if (rf.open(QIODevice::ReadOnly))
				reportText = QString::fromUtf8(rf.readAll());
		}
		QFile::remove(file); // only the leak ids are kept

		const QJsonArray viaSanitize = leaks(list, [](const Canary &c) { return diagnostics::sanitize(c.text); });
		const QJsonArray viaRedact = leaks(list, [](const Canary &c) { return log::redact(c.text); });
		const QJsonArray inLog = leaks(list, [&logText](const Canary &) { return logText; });
		const QJsonArray inReport = leaks(list, [&reportText](const Canary &) { return reportText; });
		log::forgetSecret(registered);
		// Redaction must not eat what a report is for: ordinary settings,
		// API paths and error text stay as they are.
		const QStringList ordinary = {
			QStringLiteral("{\"bitrate\":6000,\"keyint_sec\":2,\"rate_control\":\"CBR\",\"preset\":\"p5\",\"use_auth\":false}"),
			QStringLiteral("[twitch] helix /channels/followers failed (HTTP 503)"),
			QStringLiteral("[twitch] could not validate the token: Connection refused"),
			QStringLiteral("[hotkeys] key: Ctrl+Shift+F1 for Start recording"),
			QStringLiteral("[scenes] 12:30:45 note: /live is a folder name"),
		};
		QJsonArray changedOrdinary;
		for (int i = 0; i < ordinary.size(); ++i)
			if (diagnostics::sanitize(ordinary.at(i)) != ordinary.at(i))
				changedOrdinary.append(i);
		f.data = QJsonObject{{QStringLiteral("canaries"), int(list.size())},
				     {QStringLiteral("ordinaryTextChanged"), changedOrdinary},
				     {QStringLiteral("leakedBySanitize"), viaSanitize},
				     {QStringLiteral("leakedByLogRedact"), viaRedact},
				     {QStringLiteral("leakedToLogFile"), inLog},
				     {QStringLiteral("reportExported"), exported},
				     {QStringLiteral("reportBytes"), reportText.size()},
				     {QStringLiteral("leakedToReport"), inReport},
				     {QStringLiteral("reportHasCanaryLines"), reportText.contains(QStringLiteral("[qa-f04]"))}};
		f.expect(changedOrdinary.isEmpty(),
			 QStringLiteral("redaction changed %1 ordinary lines that hold no secret").arg(changedOrdinary.size()));
		f.expect(viaSanitize.isEmpty(), QStringLiteral("sanitize leaks %1 canaries").arg(viaSanitize.size()));
		f.expect(viaRedact.isEmpty(), QStringLiteral("log redaction leaks %1 canaries").arg(viaRedact.size()));
		f.expect(inLog.isEmpty(), QStringLiteral("the log file holds %1 canaries").arg(inLog.size()));
		f.expect(exported, QStringLiteral("the report was not exported: %1").arg(err));
		f.expect(inReport.isEmpty(), QStringLiteral("the exported report holds %1 canaries").arg(inReport.size()));
		f.expect(reportText.contains(QStringLiteral("[qa-f04]")),
			 QStringLiteral("the report's log tail did not include the canary lines (the check would see nothing)"));
		record("F-04", f);
		next();
	});

	// --- F-02: a host sample blocked past the shutdown wait --------------------------------
	chain->then([=](std::function<void()> next) {
		if (!want("F-02"))
			return next();
		auto f = std::make_shared<Finding>();
		HealthMonitor *appMonitor = HealthMonitor::instance();
		auto *hm = new HealthMonitor(m_studio);
		waitFor([hm]() { return hm->hostSamples() >= 1; }, 8000, [=](bool sampled) {
			f->expect(sampled, QStringLiteral("the second monitor took no host sample"));
			QThread *thread = hm->qaSamplingThread();
			hm->qaStallNextSample(9000);
			waitFor([hm]() { return hm->qaSamplerStalled(); }, 6000, [=](bool stalled) {
				f->expect(stalled, QStringLiteral("the sampler did not enter the injected stall"));
				const qint64 mark = logMark();
				QElapsedTimer t;
				t.start();
				delete hm; // waits 5 s, then leaves the thread to finish on its own
				const qint64 deleteMs = t.elapsed();
				const bool runningAfter = !thread->isFinished();
				const bool instanceKept = HealthMonitor::instance() == appMonitor;
				QElapsedTimer t2;
				t2.start();
				waitFor([thread]() { return thread->isFinished(); }, 15000, [=](bool finished) {
					const qint64 finishedAfterMs = t2.elapsed();
					if (finished)
						delete thread;
					const bool logged = logSince(mark).contains(
						QStringLiteral("[health] sampling thread did not stop within 5 s"));
					// The ordinary case: a monitor whose sampler is idle goes at once.
					auto *quick = new HealthMonitor(m_studio);
					waitFor([quick]() { return quick->hostSamples() >= 1; }, 8000, [=](bool) {
						QElapsedTimer t3;
						t3.start();
						delete quick;
						const qint64 quickMs = t3.elapsed();
						f->data = QJsonObject{{QStringLiteral("stallMs"), 9000},
								      {QStringLiteral("destructorMs"), deleteMs},
								      {QStringLiteral("threadStillRunningAfterDestructor"), runningAfter},
								      {QStringLiteral("threadFinishedLaterMs"), finished ? finishedAfterMs : -1},
								      {QStringLiteral("warningLogged"), logged},
								      {QStringLiteral("appMonitorUntouched"), instanceKept},
								      {QStringLiteral("idleDestructorMs"), quickMs}};
						f->expect(deleteMs >= 4500 && deleteMs < 7000,
							  QStringLiteral("the destructor took %1 ms (expected the 5 s wait)").arg(deleteMs));
						f->expect(runningAfter, QStringLiteral("the stalled thread had already ended"));
						f->expect(finished, QStringLiteral("the stalled thread never finished"));
						f->expect(logged, QStringLiteral("no warning about the thread left running"));
						f->expect(instanceKept, QStringLiteral("a QA monitor replaced the app's monitor"));
						f->expect(quickMs < 1500, QStringLiteral("an idle monitor took %1 ms to go").arg(quickMs));
						record("F-02", *f);
						next();
					});
				});
			});
		});
	});

	// --- F-05: a pipe that denies access ---------------------------------------------------
	chain->then([=](std::function<void()> next) {
		if (!want("F-05"))
			return next();
		auto f = std::make_shared<Finding>();
		const QString name = QStringLiteral("Vatari.Spindle.control.v1.qa-%1").arg(shortId());
		const std::wstring path = (QStringLiteral("\\\\.\\pipe\\") + name).toStdWString();
		PSECURITY_DESCRIPTOR sd = nullptr;
		HANDLE squat = INVALID_HANDLE_VALUE;
		DWORD made = 0;
		// Everyone is denied everything: any open of this pipe fails with access denied.
		if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(D;;GA;;;WD)", SDDL_REVISION_1, &sd, nullptr)) {
			SECURITY_ATTRIBUTES sa{DWORD(sizeof(SECURITY_ATTRIBUTES)), sd, FALSE};
			squat = CreateNamedPipeW(path.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
						 PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_NOWAIT | PIPE_REJECT_REMOTE_CLIENTS, 1,
						 4096, 4096, 0, &sa);
			made = squat == INVALID_HANDLE_VALUE ? GetLastError() : 0;
			LocalFree(sd);
		}
		if (squat == INVALID_HANDLE_VALUE) {
			f->expect(false, QStringLiteral("the denying pipe could not be made (Windows error %1)").arg(made));
			record("F-05", *f);
			return next();
		}
		ConnectNamedPipe(squat, nullptr); // PIPE_NOWAIT: starts listening and returns at once
		auto *ctl = new music::SpindleControl();
		const qint64 mark = logMark();
		ctl->setPipeName(name);
		ctl->setWanted(ctl, true);
		const QString denied = QStringLiteral("access to the control pipe was denied");
		after(4000, [=]() {
			const auto stateHeld = ctl->state();
			const int deniedFirst = int(logSince(mark).count(denied));
			ctl->reconnectNow();
			after(700, [=]() {
				const int deniedAfterRetry = int(logSince(mark).count(denied));
				const auto stateAfterRetry = ctl->state();
				// No client ever reached the pipe, so not a byte was offered to it.
				const BOOL connected = ConnectNamedPipe(squat, nullptr);
				const DWORD why = GetLastError();
				const bool neverConnected = !connected && why == ERROR_PIPE_LISTENING;
				CloseHandle(squat);
				ctl->setWanted(ctl, false);
				ctl->deleteLater();
				f->data = QJsonObject{
					{QStringLiteral("stateAfter4s"), stateHeld == music::SpindleControl::State::Refused
										 ? QStringLiteral("refused")
										 : QString::number(int(stateHeld))},
					{QStringLiteral("deniedAttemptsIn4s"), deniedFirst},
					{QStringLiteral("deniedAttemptsAfterTryAgain"), deniedAfterRetry},
					{QStringLiteral("refusedAfterTryAgain"), stateAfterRetry == music::SpindleControl::State::Refused},
					{QStringLiteral("pipeNeverConnected"), neverConnected},
					{QStringLiteral("connectNamedPipeError"), qint64(why)},
					{QStringLiteral("residual"),
					 QStringLiteral("A pipe served by another Windows account or session needs a second account "
							"or an elevated helper; those identity checks are exercised only by code "
							"review and the same-account positive path.")}};
				f->expect(stateHeld == music::SpindleControl::State::Refused,
					  QStringLiteral("the connection was not refused"));
				f->expect(deniedFirst == 1, QStringLiteral("%1 attempts in 4 s (expected 1: no retry of its own)").arg(deniedFirst));
				f->expect(deniedAfterRetry == 2, QStringLiteral("Try again made %1 attempts in all (expected 2)").arg(deniedAfterRetry));
				f->expect(stateAfterRetry == music::SpindleControl::State::Refused,
					  QStringLiteral("Try again did not end refused"));
				f->expect(neverConnected, QStringLiteral("a client connected to the denying pipe"));
				record("F-05", *f);
				next();
			});
		});
	});

	// --- F-10: handshake, lease, restart, 64 KiB -------------------------------------------
	chain->then([=](std::function<void()> next) {
		if (!want("F-10"))
			return next();
		using State = music::SpindleControl::State;
		auto f = std::make_shared<Finding>();
		auto owner = std::make_shared<music::SpindleFakeOwner>();
		auto *ctl = new music::SpindleControl();
		ctl->setRenewIntervalForTesting(500);
		const QString pipe = QStringLiteral("Vatari.Spindle.control.v1.qa-%1").arg(shortId());
		QString err;
		if (!owner->listen(pipe, &err)) {
			f->expect(false, QStringLiteral("the QA owner did not listen: %1").arg(err));
			delete ctl;
			record("F-10", *f);
			return next();
		}
		owner->setStepMs(250);
		auto sub = std::make_shared<Chain>();
		auto connected = [=](const QString &what, int ms, std::function<void()> then) {
			waitFor([ctl]() { return ctl->state() == State::Connected; }, ms, [=](bool ok) {
				f->expect(ok, QStringLiteral("%1: not connected (%2)").arg(what, ctl->stateText()));
				then();
			});
		};
		sub->then([=](std::function<void()> n) {
			ctl->setPipeName(pipe);
			ctl->setWanted(ctl, true);
			connected(QStringLiteral("first connection"), 8000, n);
		});
		// Handshake: an owner that never answers session.open.
		sub->then([=](std::function<void()> n) {
			const int before = ctl->handshakeTimeouts();
			owner->setSilentOpen(true);
			auto clock = std::make_shared<QElapsedTimer>();
			clock->start();
			owner->dropClients();
			waitFor([ctl, before]() { return ctl->handshakeTimeouts() > before; }, 15000, [=](bool timedOut) {
				f->data[QStringLiteral("handshakeTimeoutAfterDropMs")] = timedOut ? clock->elapsed() : -1;
				f->expect(timedOut, QStringLiteral("no handshake timeout with a silent owner"));
				owner->setSilentOpen(false);
				ctl->reconnectNow();
				connected(QStringLiteral("after the handshake timeout"), 8000, n);
			});
		});
		// Lease expiry: renewals go unanswered until the 2 s lease runs out.
		sub->then([=](std::function<void()> n) {
			owner->setLeaseSeconds(2);
			owner->dropClients();
			waitFor([ctl]() { return ctl->state() == State::Connected; }, 9000, [=](bool) {
				const int before = ctl->leaseLosses();
				owner->setSilentRenew(true);
				auto clock = std::make_shared<QElapsedTimer>();
				clock->start();
				waitFor([ctl, before]() { return ctl->leaseLosses() > before; }, 8000, [=](bool lost) {
					f->data[QStringLiteral("leaseExpiryNoticedMs")] = lost ? clock->elapsed() : -1;
					f->expect(lost, QStringLiteral("an unrenewed 2 s lease was not noticed"));
					owner->setSilentRenew(false);
					owner->setLeaseSeconds(30);
					connected(QStringLiteral("after the lease expired"), 9000, n);
				});
			});
		});
		// Lease conflict: the owner gives the lease up; the next renewal is refused.
		sub->then([=](std::function<void()> n) {
			const int before = ctl->leaseLosses();
			const int conflicts = owner->renewConflicts();
			owner->revokeLease();
			waitFor([ctl, before]() { return ctl->leaseLosses() > before; }, 6000, [=](bool lost) {
				f->data[QStringLiteral("renewConflictsAnswered")] = owner->renewConflicts() - conflicts;
				f->expect(lost && owner->renewConflicts() > conflicts, QStringLiteral("a revoked lease was not noticed"));
				connected(QStringLiteral("after the lease conflict"), 9000, n);
			});
		});
		// Epoch: a restarted owner is recognised.
		sub->then([=](std::function<void()> n) {
			const int before = ctl->restartsSeen();
			owner->restart();
			waitFor([ctl, before]() { return ctl->restartsSeen() > before && ctl->state() == State::Connected; }, 12000,
				[=](bool seen) {
					f->data[QStringLiteral("restartsSeen")] = ctl->restartsSeen() - before;
					f->expect(seen, QStringLiteral("the owner's restart (new epoch) was not recognised"));
					n();
				});
		});
		// 64 KiB, outbound: over the limit is refused here, just under goes out.
		sub->then([=](std::function<void()> n) {
			const QString over = ctl->send(QStringLiteral("queue.snapshot"),
						       QJsonObject{{QStringLiteral("pad"), QString(66 * 1024, QLatin1Char('a'))}});
			controlReply(ctl, over, 3000, [=](const music::ControlReply &r, qint64 ms) {
				f->data[QStringLiteral("outboundOver")] = QJsonObject{{QStringLiteral("result"), r.result},
										   {QStringLiteral("ms"), ms}};
				f->expect(r.result == QLatin1String("rejected") && r.reason.contains(QStringLiteral("64 KiB")) && ms < 500,
					  QStringLiteral("a change over 64 KiB was not refused at once (%1)").arg(r.result));
				const QString under = ctl->send(QStringLiteral("queue.snapshot"),
								QJsonObject{{QStringLiteral("pad"), QString(63 * 1024, QLatin1Char('a'))}});
				controlReply(ctl, under, 4000, [=](const music::ControlReply &r2, qint64 ms2) {
					f->data[QStringLiteral("outboundUnder")] = QJsonObject{{QStringLiteral("result"), r2.result},
											    {QStringLiteral("ms"), ms2}};
					f->expect(r2.result == QLatin1String("accepted"),
						  QStringLiteral("a message just under 64 KiB was not answered (%1)").arg(r2.result));
					n();
				});
			});
		});
		// 64 KiB, inbound: an owner line over the limit closes the connection.
		sub->then([=](std::function<void()> n) {
			const int before = ctl->protocolViolations();
			owner->sendRaw(QByteArray(70 * 1024, 'x'));
			waitFor([ctl, before]() { return ctl->protocolViolations() > before; }, 5000, [=](bool closed) {
				f->expect(closed, QStringLiteral("an inbound message over 64 KiB was accepted"));
				connected(QStringLiteral("after the oversized message"), 9000, n);
			});
		});
		sub->done = [=]() {
			f->data[QStringLiteral("handshakeTimeouts")] = ctl->handshakeTimeouts();
			f->data[QStringLiteral("leaseLosses")] = ctl->leaseLosses();
			f->data[QStringLiteral("protocolViolations")] = ctl->protocolViolations();
			ctl->setWanted(ctl, false);
			ctl->deleteLater();
			owner->close();
			record("F-10", *f);
			next();
		};
		sub->run();
	});

	// --- F-13: rewards back-off, backlog pages, race ---------------------------------------
	chain->then([=](std::function<void()> next) {
		if (!want("F-13"))
			return next();
		RewardsService *rs = RewardsService::instance();
		if (!rs) {
			Finding f;
			f.expect(false, QStringLiteral("no rewards service"));
			record("F-13", f);
			return next();
		}
		auto f = std::make_shared<Finding>();
		auto owned = std::make_unique<BacklogRewards>();
		BacklogRewards *fx = owned.get();
		rs->setBackend(std::move(owned));
		rs->clearInbox();
		if (!rs->usingFixture()) {
			f->expect(false, QStringLiteral("the rewards fixture is not in place; stopped"));
			record("F-13", *f);
			return next();
		}
		auto sub = std::make_shared<Chain>();
		// 1. The reward list fails twice, then recovers; the backlog is read in pages.
		sub->then([=](std::function<void()> n) {
			fx->listFailuresLeft = 2;
			const int added = rs->backlogAdded();
			rs->refresh();
			waitFor([rs, fx]() { return rs->known() && !rs->hydrating() && fx->cursors.size() >= 3; }, 15000, [=](bool ok) {
				QJsonArray gaps;
				for (int i = 1; i < fx->listCalls.size(); ++i)
					gaps.append(fx->listCalls.at(i) - fx->listCalls.at(i - 1));
				const int inbox = int(rs->inbox().size());
				f->data[QStringLiteral("listRetryGapsMs")] = gaps;
				f->data[QStringLiteral("backlogCursors")] = QJsonArray::fromStringList(fx->cursors);
				f->data[QStringLiteral("backlogAdded")] = rs->backlogAdded() - added;
				f->data[QStringLiteral("inboxAfterBacklog")] = inbox;
				f->expect(ok, QStringLiteral("the list did not recover and hydrate"));
				f->expect(gaps.size() == 2 && gaps.at(0).toInteger() >= 1800 && gaps.at(1).toInteger() >= 3600,
					  QStringLiteral("the list retries did not back off (2 s, then 4 s)"));
				f->expect(fx->cursors == QStringList({QString(), QStringLiteral("c1"), QStringLiteral("c2")}),
					  QStringLiteral("the backlog pages were not followed by cursor"));
				f->expect(inbox == 120, QStringLiteral("%1 waiting redemptions in the inbox (expected 120)").arg(inbox));
				n();
			});
		});
		// 2. A live redemption and a settled one arrive while the first page is in flight.
		sub->then([=](std::function<void()> n) {
			rs->clearInbox();
			fx->cursors.clear();
			fx->hold = true;
			rs->hydrateInbox();
			waitFor([fx]() { return !fx->held.empty(); }, 3000, [=](bool inFlight) {
				f->expect(inFlight, QStringLiteral("the backlog read did not start"));
				twitch::ActivityEvent add = twitchEvent(
					QStringLiteral("channel.channel_points_custom_reward_redemption.add"), QStringLiteral("qa-live-5"),
					QStringLiteral("QaViewer5"));
				add.groupId = QStringLiteral("bl-0-5");
				add.rewardId = QStringLiteral("qa-bl");
				add.detail = QStringLiteral("QA backlog");
				add.status = QStringLiteral("unfulfilled");
				rs->qaInject(liveTwitch(add));
				twitch::ActivityEvent settled = twitchEvent(
					QStringLiteral("channel.channel_points_custom_reward_redemption.update"), QStringLiteral("qa-upd-7"),
					QStringLiteral("QaViewer7"));
				settled.groupId = QStringLiteral("bl-0-7");
				settled.rewardId = QStringLiteral("qa-bl");
				settled.status = QStringLiteral("fulfilled");
				rs->qaInject(liveTwitch(settled));
				fx->hold = false;
				fx->release();
				waitFor([rs, fx]() { return !rs->hydrating() && fx->cursors.size() >= 3; }, 6000, [=](bool) {
					int five = 0, seven = 0, liveFive = 0;
					for (const Redemption &d : rs->inbox()) {
						five += d.id == QLatin1String("bl-0-5") ? 1 : 0;
						liveFive += d.id == QLatin1String("bl-0-5") && !d.backlog ? 1 : 0;
						seven += d.id == QLatin1String("bl-0-7") ? 1 : 0;
					}
					const int inbox = int(rs->inbox().size());
					f->data[QStringLiteral("race")] = QJsonObject{{QStringLiteral("inbox"), inbox},
										      {QStringLiteral("liveAndBacklogSameId"), five},
										      {QStringLiteral("keptTheLiveOne"), liveFive == 1},
										      {QStringLiteral("settledMeanwhile"), seven}};
					f->expect(five == 1 && liveFive == 1, QStringLiteral("a redemption read twice (%1 entries)").arg(five));
					f->expect(seven == 0, QStringLiteral("a redemption settled meanwhile came back from the backlog"));
					f->expect(inbox == 119, QStringLiteral("%1 in the inbox after the race (expected 119)").arg(inbox));
					n();
				});
			});
		});
		// 3. The backlog keeps failing: the retries back off.
		sub->then([=](std::function<void()> n) {
			rs->clearInbox();
			fx->backlogCalls.clear();
			fx->backlogFails = true;
			rs->hydrateInbox();
			after(16000, [=]() {
				QJsonArray gaps;
				bool grows = true;
				for (int i = 1; i < fx->backlogCalls.size(); ++i) {
					const qint64 gap = fx->backlogCalls.at(i) - fx->backlogCalls.at(i - 1);
					if (i >= 2 && gap < qint64(1.6 * double(gaps.last().toInteger())))
						grows = false;
					gaps.append(gap);
				}
				f->data[QStringLiteral("failingBacklogReadsIn16s")] = int(fx->backlogCalls.size());
				f->data[QStringLiteral("failingBacklogGapsMs")] = gaps;
				f->expect(fx->backlogCalls.size() <= 5 && grows,
					  QStringLiteral("a failing backlog was read %1 times in 16 s without backing off")
						  .arg(fx->backlogCalls.size()));
				// Backing off must not mean giving up: at least three reads, and
				// once the backlog works again the next retry reads all of it (QA4-14).
				f->expect(fx->backlogCalls.size() >= 3,
					  QStringLiteral("a failing backlog was read only %1 times in 16 s (no retries)")
						  .arg(fx->backlogCalls.size()));
				fx->backlogFails = false;
				fx->backlogCalls.clear();
				auto since = std::make_shared<QElapsedTimer>();
				since->start();
				// 119, not 120: bl-0-7 was settled during the race above, and a
				// settled redemption never comes back from the backlog.
				waitFor(
					[=]() { return !fx->backlogCalls.isEmpty() && !rs->hydrating() && rs->inbox().size() == 119; },
					RewardsService::kMaxBackoffMs + 5000, [=](bool recovered) {
						f->data[QStringLiteral("recoveredAfterMs")] = recovered ? since->elapsed() : -1;
						f->data[QStringLiteral("inboxAfterRecovery")] = int(rs->inbox().size());
						f->expect(recovered, QStringLiteral("the backlog worked again but no retry read it within %1 s")
									     .arg((RewardsService::kMaxBackoffMs + 5000) / 1000));
						n();
					});
			});
		});
		sub->done = [=]() {
			rs->setBackend(makeHelixBackend(twitch::TwitchBroker::instance()));
			rs->clearInbox();
			record("F-13", *f);
			next();
		};
		sub->run();
	});

	// --- F-15: recording and free space ----------------------------------------------------
	chain->then([=](std::function<void()> next) {
		if (!want("F-15"))
			return next();
		BroadcastEngine *eng = m_studio->engine();
		auto f = std::make_shared<Finding>();
		if (eng->outputsActive()) {
			f->expect(false, QStringLiteral("an output was already active"));
			record("F-15", *f);
			return next();
		}
		QString full, low;
		ObsEngine::qaOverrideFreeSpace(true, 0);
		const bool startedFull = m_studio->startRecording(&full);
		if (startedFull)
			m_studio->stopRecording();
		ObsEngine::qaOverrideFreeSpace(true, 100LL * 1024 * 1024);
		const bool startedLow = m_studio->startRecording(&low);
		if (startedLow)
			m_studio->stopRecording();
		f->data[QStringLiteral("fullDrive")] = startedFull ? QStringLiteral("started") : full;
		f->data[QStringLiteral("lowDrive")] = startedLow ? QStringLiteral("started") : low;
		f->expect(!startedFull && full.contains(QStringLiteral("drive is full")), QStringLiteral("a full drive did not stop the recording"));
		f->expect(!startedLow && low.contains(QStringLiteral("Less than 512 MB")),
			  QStringLiteral("a drive with 100 MB free did not stop the recording"));
		waitFor([eng]() { return !eng->outputsActive(); }, 15000, [=](bool) {
			const qint64 mark = logMark();
			ObsEngine::qaOverrideFreeSpace(true, -1);
			QString unknown;
			const bool startedUnknown = m_studio->startRecording(&unknown);
			f->data[QStringLiteral("unknownFreeSpace")] = startedUnknown ? QStringLiteral("started") : unknown;
			f->expect(startedUnknown, QStringLiteral("unknown free space refused the recording: %1").arg(unknown));
			waitFor([eng]() { return eng->outputsActive(); }, 8000, [=](bool active) {
				QString why;
				const bool switched = m_studio->openCollection(m_studio->activeCollection(), &why);
				f->data[QStringLiteral("switchWhileRecording")] = switched ? QStringLiteral("switched") : why;
				f->expect(active && !switched && why.contains(QStringLiteral("before switching scene collections")),
					  QStringLiteral("a collection switch was not refused while recording"));
				f->data[QStringLiteral("unknownSpaceWarned")] =
					logSince(mark).contains(QStringLiteral("could not report the free space"));
				m_studio->stopRecording();
				waitFor([eng]() { return !eng->outputsActive(); }, 20000, [=](bool stopped) {
					ObsEngine::qaOverrideFreeSpace(false);
					f->expect(stopped, QStringLiteral("the recording did not stop"));
					record("F-15", *f);
					next();
				});
			});
		});
	});

	// --- F-11 / F-12 / F-26: automation in a QA collection ---------------------------------
	chain->then([=](std::function<void()> next) {
		if (!want("F-11") && !want("F-12") && !want("F-26"))
			return next();
		AutomationEngine *ae = AutomationEngine::instance();
		alerts::AlertEngine *alertEngine = alerts::AlertEngine::instance();
		BroadcastEngine *eng = m_studio->engine();
		if (!ae || !eng || eng->outputsActive()) {
			Finding f;
			f.expect(false, QStringLiteral("no automation engine, or an output is active"));
			record("F-11", f);
			return next();
		}
		const QString previous = m_studio->activeCollection();
		const QString collA = QStringLiteral("QA Findings"), collB = QStringLiteral("QA Findings B");
		QString err, err2;
		if (!m_studio->createCollection(collA, false, &err) && !m_studio->openCollection(collA, &err2)) {
			Finding f;
			f.expect(false, QStringLiteral("QA collection not opened: %1 / %2").arg(err, err2));
			record("F-11", f);
			return next();
		}
		const Mode modeBefore = ae->mode();
		const bool alertsBefore = alertEngine && alertEngine->enabled();
		ae->qaUseOutlet(std::make_unique<QuietOutlet>());
		for (const Rule &r : ae->rules())
			ae->removeRule(r.id);
		ae->clearAudit();
		QString why;
		ae->arm(&why);

		const VideoConfig &v = m_studio->settings().profile().video;
		const QString scene = eng->createScene(QStringLiteral("QA findings"), &err);
		auto color = [eng, scene](const QString &name, quint32 argb, int w, int h) {
			QString e;
			return eng->addSource(scene, QStringLiteral("color_source"), name,
					      QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("color"), double(argb)},
											  {QStringLiteral("width"), w},
											  {QStringLiteral("height"), h}})
								       .toJson(QJsonDocument::Compact)),
					      &e);
		};
		color(QStringLiteral("QA findings backdrop"), 0xFF262033u, int(v.baseWidth), int(v.baseHeight));
		const qint64 badge = color(QStringLiteral("QA findings badge"), 0xFFC9B5EEu, int(v.baseWidth) / 4, int(v.baseHeight) / 4);
		eng->setCurrentScene(scene);
		auto visible = [eng, scene, badge]() {
			for (const SceneItemInfo &it : eng->sceneItems(scene))
				if (it.id == badge)
					return it.visible ? 1 : 0;
			return -1;
		};
		auto ruleId = [ae](const QString &name) {
			for (const Rule &r : ae->rules())
				if (r.name == name)
					return r.id;
			return QString();
		};
		auto hideFor = [=](const QString &name, int ms) {
			Rule r;
			r.name = name;
			r.enabled = true;
			r.trigger.kind = QStringLiteral("manual");
			Action a;
			a.type = kActSource;
			a.sceneUuid = scene;
			a.itemId = badge;
			a.visible = false;
			a.durationMs = ms;
			r.actions = {a};
			QString w;
			ae->saveRule(r, &w);
			return ruleId(name);
		};
		const QString r3 = hideFor(QStringLiteral("QA hide 3 s"), 3000);
		const QString r8 = hideFor(QStringLiteral("QA hide 8 s"), 8000);
		auto f11 = std::make_shared<Finding>();
		auto f12 = std::make_shared<Finding>();
		auto f26 = std::make_shared<Finding>();
		f11->expect(!scene.isEmpty() && badge > 0 && !r3.isEmpty() && !r8.isEmpty() && ae->mode() == Mode::Armed,
			    QStringLiteral("setup failed (scene, badge, rules or arming)"));
		auto sub = std::make_shared<Chain>();

		if (want("F-11")) {
			// Overlap: a second run while hidden keeps it hidden until the later end.
			sub->then([=](std::function<void()> n) {
				QString w;
				ae->runTest(r3, &w);
				after(1000, [=]() {
					const int hiddenFirst = visible();
					QString w2;
					ae->runTest(r3, &w2);
					after(2500, [=]() { // 3.5 s after the first run, 2.5 s after the second
						const int stillHidden = visible();
						after(1600, [=]() { // 4.1 s after the second run
							const int back = visible();
							f11->data[QStringLiteral("overlap")] =
								QJsonObject{{QStringLiteral("hiddenAfterFirst"), hiddenFirst == 0},
									    {QStringLiteral("hiddenPastFirstEnd"), stillHidden == 0},
									    {QStringLiteral("shownAfterSecondEnd"), back == 1},
									    {QStringLiteral("temporaryLeft"), ae->qaTemporaryCount()}};
							f11->expect(hiddenFirst == 0 && stillHidden == 0 && back == 1 &&
									    ae->qaTemporaryCount() == 0,
								    QStringLiteral("overlapping temporary changes did not end at the later end"));
							n();
						});
					});
				});
			});
			// Manual change during the window: the streamer's choice stands.
			sub->then([=](std::function<void()> n) {
				QString w;
				ae->runTest(r3, &w);
				after(700, [=]() {
					const qint64 mark = logMark();
					eng->setItemVisible(scene, badge, true); // the streamer shows it again
					after(3200, [=]() {
						const bool logged =
							logSince(mark).contains(QStringLiteral("left as the streamer set it"));
						f11->data[QStringLiteral("manualChange")] =
							QJsonObject{{QStringLiteral("visibleAtEnd"), visible() == 1},
								    {QStringLiteral("leftAsSetLogged"), logged},
								    {QStringLiteral("temporaryLeft"), ae->qaTemporaryCount()}};
						f11->expect(visible() == 1 && logged && ae->qaTemporaryCount() == 0,
							    QStringLiteral("a manual change during the window was not left as set"));
						n();
					});
				});
			});
			// A save while hidden keeps the lasting state; a collection switch puts it back.
			sub->then([=](std::function<void()> n) {
				QString w;
				ae->runTest(r8, &w);
				after(500, [=]() {
					QString e;
					const bool saved = m_studio->saveCollectionNow(&e);
					const int inFile = savedVisibleIn(m_studio->collectionPath(collA), scene, badge);
					const int live = visible();
					f11->data[QStringLiteral("saveWhileHidden")] =
						QJsonObject{{QStringLiteral("saved"), saved},
							    {QStringLiteral("savedVisible"), inFile},
							    {QStringLiteral("liveVisible"), live}};
					f11->expect(saved && inFile == 1,
						    QStringLiteral("a save while temporarily hidden wrote the item hidden (saved %1)").arg(inFile));
					f11->expect(live == 0, QStringLiteral("the save disturbed the temporary state on program"));
					QString e1, e2;
					const bool away = m_studio->createCollection(collB, false, &e1) || m_studio->openCollection(collB, &e2);
					const int fileAfterSwitch = savedVisibleIn(m_studio->collectionPath(collA), scene, badge);
					QString e3;
					const bool back = m_studio->openCollection(collA, &e3);
					after(300, [=]() {
						f11->data[QStringLiteral("collectionSwitch")] =
							QJsonObject{{QStringLiteral("switchedAway"), away},
								    {QStringLiteral("savedVisible"), fileAfterSwitch},
								    {QStringLiteral("switchedBack"), back},
								    {QStringLiteral("visibleAfterReload"), visible()},
								    {QStringLiteral("temporaryLeft"), ae->qaTemporaryCount()}};
						f11->expect(away && back && fileAfterSwitch == 1 && visible() == 1 &&
								    ae->qaTemporaryCount() == 0,
							    QStringLiteral("a collection switch did not put the source back first"));
						eng->setCurrentScene(scene);
						n();
					});
				});
			});
			// The final save at shutdown puts it back first.
			sub->then([=](std::function<void()> n) {
				QString w;
				ae->runTest(r8, &w);
				after(500, [=]() {
					const int hidden = visible();
					m_studio->finalSave();
					const int inFile = savedVisibleIn(m_studio->collectionPath(collA), scene, badge);
					f11->data[QStringLiteral("finalSave")] =
						QJsonObject{{QStringLiteral("hiddenBefore"), hidden == 0},
							    {QStringLiteral("visibleAfter"), visible() == 1},
							    {QStringLiteral("savedVisible"), inFile},
							    {QStringLiteral("temporaryLeft"), ae->qaTemporaryCount()}};
					f11->expect(hidden == 0 && visible() == 1 && inFile == 1 && ae->qaTemporaryCount() == 0,
						    QStringLiteral("the final save did not put the source back first"));
					n();
				});
			});
			// AUT-1: a lasting hide that finds the source already hidden by a
			// "for N seconds" run replaces that run: the timer must not show it.
			sub->then([=](std::function<void()> n) {
				const QString lasting = hideFor(QStringLiteral("QA hide lasting"), 0);
				QString w;
				ae->runTest(r3, &w);
				after(700, [=]() {
					QString w2;
					ae->runTest(lasting, &w2);
					after(3600, [=]() { // past the 3 s run's end
						const int stillHidden = visible();
						const int temporaryLeft = ae->qaTemporaryCount();
						f11->data[QStringLiteral("lastingOverTemporary")] =
							QJsonObject{{QStringLiteral("hiddenAfterTemporaryEnd"), stillHidden == 0},
								    {QStringLiteral("temporaryLeft"), temporaryLeft}};
						f11->expect(stillHidden == 0 && temporaryLeft == 0,
							    QStringLiteral("a lasting hide over a temporary one was undone by its timer (AUT-1)"));
						eng->setItemVisible(scene, badge, true);
						ae->removeRule(lasting);
						n();
					});
				});
			});
		}

		if (want("F-12")) {
			// A run blocked before it starts (alerts off) spends no cooldown.
			sub->then([=](std::function<void()> n) {
				QString w;
				if (alertEngine)
					alertEngine->setEnabled(false, &w);
				Rule r;
				r.name = QStringLiteral("QA follow alert");
				r.enabled = true;
				r.trigger.kind = QStringLiteral("follow");
				r.when.cooldownSec = 60;
				Action a;
				a.type = kActAlert;
				a.alertKind = QStringLiteral("follow");
				r.actions = {a};
				QString saveWhy;
				const bool saved = ae->saveRule(r, &saveWhy);
				const QString id = ruleId(r.name);
				ae->qaProcessLive(liveTwitch(twitchEvent(QStringLiteral("channel.follow"), QStringLiteral("qa-f12-a"),
									  QStringLiteral("QaFollowerA"))));
				after(600, [=]() {
					ae->qaProcessLive(liveTwitch(twitchEvent(QStringLiteral("channel.follow"), QStringLiteral("qa-f12-b"),
										  QStringLiteral("QaFollowerB"))));
					after(600, [=]() {
						QJsonArray notes;
						bool cooling = false, blocked = false;
						for (const AuditEntry &e : ae->audit())
							if (e.ruleId == id) {
								notes.append(e.outcome + QStringLiteral(": ") + e.note);
								cooling |= e.note.startsWith(QStringLiteral("Cooling down"));
								blocked |= e.outcome == QLatin1String("not run") &&
									   e.note.contains(QStringLiteral("Studio alerts are turned off.")) &&
									   e.note.contains(QStringLiteral("(×2)"));
							}
						f12->data[QStringLiteral("preflight")] = QJsonObject{{QStringLiteral("ruleSaved"), saved},
												     {QStringLiteral("entries"), notes}};
						f12->expect(saved, QStringLiteral("the alert rule was not saved: %1").arg(saveWhy));
						f12->expect(blocked && !cooling,
							    QStringLiteral("a run blocked by the preflight spent the cooldown"));
						ae->removeRule(id);
						QString w2;
						if (alertEngine)
							alertEngine->setEnabled(alertsBefore, &w2);
						n();
					});
				});
			});
			// Runs dropped from a full queue spend no cooldown; the table is pruned.
			sub->then([=](std::function<void()> n) {
				Rule r;
				r.name = QStringLiteral("QA follow wait");
				r.enabled = true;
				r.trigger.kind = QStringLiteral("follow");
				r.when.userCooldownSec = 60;
				Action a;
				a.type = kActWait;
				a.durationMs = 1500;
				r.actions = {a};
				QString w;
				ae->saveRule(r, &w);
				const QString id = ruleId(r.name);
				ae->qaClearUserCooldowns();
				for (int i = 1; i <= 5; ++i)
					ae->qaProcessLive(liveTwitch(twitchEvent(QStringLiteral("channel.follow"),
										  QStringLiteral("qa-f12-d%1").arg(i),
										  QStringLiteral("QaDrop%1").arg(i))));
				int dropped = 0;
				for (const AuditEntry &e : ae->audit())
					dropped += e.ruleId == id && e.outcome == QLatin1String("dropped") ? 1 : 0;
				auto key = [id](const QString &who) { return QStringLiteral("l:%1:uid-%2").arg(id, who); };
				const bool queuedCharged = ae->qaHasUserCooldown(key(QStringLiteral("qadrop1"))) &&
							   ae->qaHasUserCooldown(key(QStringLiteral("qadrop3")));
				const bool droppedFree = !ae->qaHasUserCooldown(key(QStringLiteral("qadrop4"))) &&
							 !ae->qaHasUserCooldown(key(QStringLiteral("qadrop5")));
				ae->cancelAll();
				f12->data[QStringLiteral("dropped")] = QJsonObject{{QStringLiteral("droppedRuns"), dropped},
										   {QStringLiteral("queuedRunsCharged"), queuedCharged},
										   {QStringLiteral("droppedRunsFree"), droppedFree}};
				f12->expect(dropped == 2 && queuedCharged && droppedFree,
					    QStringLiteral("dropped runs: %1, queued charged %2, dropped free %3")
						    .arg(dropped)
						    .arg(queuedCharged)
						    .arg(droppedFree));

				// Pruning A: 1000 expired and 4000 live clocks; the expired go first.
				const qint64 now = QDateTime::currentMSecsSinceEpoch();
				ae->qaClearUserCooldowns();
				ae->qaSeedUserCooldowns(id, QStringLiteral("old"), 1000, now - 120000, 1);
				ae->qaSeedUserCooldowns(id, QStringLiteral("live"), 4000, now - 1000, 1);
				const int seededA = ae->qaUserCooldownCount();
				ae->qaProcessLive(liveTwitch(twitchEvent(QStringLiteral("channel.follow"), QStringLiteral("qa-f12-pa"),
									  QStringLiteral("QaPruneA"))));
				const int afterA = ae->qaUserCooldownCount();
				const bool expiredGone = !ae->qaHasUserCooldown(QStringLiteral("l:%1:old-999").arg(id)) &&
							 !ae->qaHasUserCooldown(QStringLiteral("l:%1:old-0").arg(id));
				const bool liveKept = ae->qaHasUserCooldown(QStringLiteral("l:%1:live-0").arg(id)) &&
						      ae->qaHasUserCooldown(key(QStringLiteral("qaprunea")));
				ae->cancelAll();
				// Pruning B: 5000 live clocks; the oldest tenth goes, the newest stays.
				ae->qaClearUserCooldowns();
				ae->qaSeedUserCooldowns(id, QStringLiteral("b"), 5000, now - 1000, 1);
				ae->qaProcessLive(liveTwitch(twitchEvent(QStringLiteral("channel.follow"), QStringLiteral("qa-f12-pb"),
									  QStringLiteral("QaPruneB"))));
				const int afterB = ae->qaUserCooldownCount();
				const bool oldestGone = !ae->qaHasUserCooldown(QStringLiteral("l:%1:b-0").arg(id)) &&
							!ae->qaHasUserCooldown(QStringLiteral("l:%1:b-500").arg(id));
				const bool restKept = ae->qaHasUserCooldown(QStringLiteral("l:%1:b-501").arg(id)) &&
						      ae->qaHasUserCooldown(QStringLiteral("l:%1:b-4999").arg(id)) &&
						      ae->qaHasUserCooldown(key(QStringLiteral("qapruneb")));
				ae->cancelAll();
				ae->qaClearUserCooldowns();
				ae->qaClearUserCooldowns();
				ae->removeRule(id);
				f12->data[QStringLiteral("prune")] =
					QJsonObject{{QStringLiteral("seededExpiredPlusLive"), seededA},
						    {QStringLiteral("afterExpiredPrune"), afterA},
						    {QStringLiteral("expiredGone"), expiredGone},
						    {QStringLiteral("liveKept"), liveKept},
						    {QStringLiteral("afterFullPrune"), afterB},
						    {QStringLiteral("oldest501Gone"), oldestGone},
						    {QStringLiteral("restKept"), restKept}};
				f12->expect(seededA == 5000 && afterA == 4001 && expiredGone && liveKept,
					    QStringLiteral("expired clocks were not pruned first (%1 left)").arg(afterA));
				f12->expect(afterB == AutomationEngine::kUserCooldownCapacity - AutomationEngine::kUserCooldownCapacity / 10 &&
						    oldestGone && restKept,
					    QStringLiteral("the full table was not pruned oldest first (%1 left)").arg(afterB));
				n();
			});
			// AUT-6: runs cancelled while queued spend no cooldown; the run
			// already under way keeps its charge.
			sub->then([=](std::function<void()> n) {
				Rule r;
				r.name = QStringLiteral("QA follow cancel");
				r.enabled = true;
				r.trigger.kind = QStringLiteral("follow");
				r.when.userCooldownSec = 60;
				Action a;
				a.type = kActWait;
				a.durationMs = 3000;
				r.actions = {a};
				QString w;
				ae->saveRule(r, &w);
				const QString id = ruleId(r.name);
				auto key = [id](const QString &who) { return QStringLiteral("l:%1:uid-%2").arg(id, who); };
				ae->qaClearUserCooldowns();
				ae->qaProcessLive(liveTwitch(twitchEvent(QStringLiteral("channel.follow"), QStringLiteral("qa-aut6-1"),
									  QStringLiteral("QaCancel1"))));
				after(400, [=]() { // the first run is under way (its wait), the next two queue
					for (int i = 2; i <= 3; ++i)
						ae->qaProcessLive(liveTwitch(twitchEvent(QStringLiteral("channel.follow"),
											  QStringLiteral("qa-aut6-%1").arg(i),
											  QStringLiteral("QaCancel%1").arg(i))));
					const bool chargedBefore = ae->qaHasUserCooldown(key(QStringLiteral("qacancel1"))) &&
								   ae->qaHasUserCooldown(key(QStringLiteral("qacancel2"))) &&
								   ae->qaHasUserCooldown(key(QStringLiteral("qacancel3")));
					ae->cancelAll();
					const bool currentKept = ae->qaHasUserCooldown(key(QStringLiteral("qacancel1")));
					const bool cancelledFree = !ae->qaHasUserCooldown(key(QStringLiteral("qacancel2"))) &&
								   !ae->qaHasUserCooldown(key(QStringLiteral("qacancel3")));
					f12->data[QStringLiteral("cancelledRefund")] =
						QJsonObject{{QStringLiteral("allChargedBefore"), chargedBefore},
							    {QStringLiteral("runningRunKeepsCharge"), currentKept},
							    {QStringLiteral("cancelledRunsFree"), cancelledFree}};
					f12->expect(chargedBefore && currentKept && cancelledFree,
						    QStringLiteral("cancelled queued runs kept their cooldown (AUT-6)"));
					ae->qaClearUserCooldowns();
					ae->removeRule(id);
					n();
				});
			});
		}

		if (want("F-26")) {
			// A repeat count survives a restart.
			sub->then([=](std::function<void()> n) {
				ae->clearAudit();
				for (int i = 0; i < 3; ++i) {
					AuditEntry e;
					e.at = QDateTime::currentDateTimeUtc();
					e.ruleId = QStringLiteral("qa-f26");
					e.ruleName = QStringLiteral("QA repeat");
					e.mode = QStringLiteral("armed");
					e.outcome = QStringLiteral("not run");
					e.note = QStringLiteral("Cooling down: %1 s left.").arg(30 - i);
					ae->qaRecord(e);
				}
				ae->qaReloadAudit();
				const QVector<AuditEntry> list = ae->audit();
				const QString note = list.isEmpty() ? QString() : list.first().note;
				f26->data[QStringLiteral("repeatAfterReload")] = QJsonObject{{QStringLiteral("entries"), int(list.size())},
											     {QStringLiteral("note"), note}};
				f26->expect(list.size() == 1 && note.endsWith(QStringLiteral("(×3)")),
					    QStringLiteral("the repeat count was not kept over a restart (%1)").arg(note));
				n();
			});
			// Lines a stalled writer dropped are reported after a restart.
			sub->then([=](std::function<void()> n) {
				ae->clearAudit();
				const quint64 droppedBefore = ae->qaAuditEntriesLost();
				ae->qaPauseAuditWriter(true);
				for (int i = 0; i < 2100; ++i) {
					AuditEntry e;
					e.at = QDateTime::currentDateTimeUtc();
					e.ruleId = QStringLiteral("qa-f26-burst");
					e.ruleName = QStringLiteral("QA burst");
					e.mode = QStringLiteral("armed");
					e.outcome = QStringLiteral("done");
					e.note = QStringLiteral("Burst entry %1.").arg(i);
					ae->qaRecord(e);
				}
				const quint64 dropped = ae->qaAuditEntriesLost() - droppedBefore;
				ae->qaPauseAuditWriter(false);
				after(1500, [=]() { // the writer catches up; a report of the loss may follow
					AuditEntry last;
					last.at = QDateTime::currentDateTimeUtc();
					last.ruleId = QStringLiteral("qa-f26-burst");
					last.ruleName = QStringLiteral("QA burst");
					last.mode = QStringLiteral("armed");
					last.outcome = QStringLiteral("done");
					last.note = QStringLiteral("After the burst.");
					ae->qaRecord(last);
					ae->qaReloadAudit();
					int reported = 0;
					QString reportNote;
					for (const AuditEntry &e : ae->audit())
						if (e.outcome == QLatin1String("dropped") && e.note.contains(QStringLiteral("not written"))) {
							++reported;
							reportNote = e.note;
						}
					f26->data[QStringLiteral("stalledWriter")] =
						QJsonObject{{QStringLiteral("recorded"), 2101},
							    {QStringLiteral("droppedLines"), qint64(dropped)},
							    {QStringLiteral("writerDropsAll"), qint64(ae->qaAuditDropped())},
							    {QStringLiteral("entriesAfterReload"), int(ae->audit().size())},
							    {QStringLiteral("lossReported"), reported},
							    {QStringLiteral("lossNote"), reportNote}};
					f26->expect(dropped > 0, QStringLiteral("the paused writer dropped nothing (the check saw no loss)"));
					f26->expect(reported == 1 && reportNote.contains(QString::number(dropped)),
						    QStringLiteral("lost log lines were not reported after the restart"));
					ae->clearAudit();
					n();
				});
			});
		}

		sub->done = [=]() {
			for (const Rule &r : ae->rules())
				ae->removeRule(r.id);
			ae->cancelAll();
			ae->qaClearUserCooldowns();
			ae->disarm();
			if (modeBefore != Mode::Armed)
				ae->setMode(modeBefore);
			ae->qaUseOutlet(nullptr);
			if (alertEngine) {
				QString w;
				alertEngine->setEnabled(alertsBefore, &w);
			}
			QString e;
			if (!previous.isEmpty() && previous != collA)
				m_studio->openCollection(previous, &e);
			QString e2;
			m_studio->removeCollection(collB, &e2);
			if (m_studio->activeCollection() != collA)
				m_studio->removeCollection(collA, &e2);
			if (want("F-11"))
				record("F-11", *f11);
			if (want("F-12"))
				record("F-12", *f12);
			if (want("F-26"))
				record("F-26", *f26);
			next();
		};
		sub->run();
	});

	chain->done = [=]() {
		QStringList failing;
		// Every finding asked for must have been checked (QA4-13).
		for (const QString &id : only)
			if (!report->contains(id))
				failing << QStringLiteral("%1 (asked for, not checked)").arg(id);
		if (report->isEmpty() && failing.isEmpty())
			failing << QStringLiteral("no finding was checked");
		for (auto it = report->begin(); it != report->end(); ++it)
			if (!it.value().toObject().value(QStringLiteral("ok")).toBool())
				failing << QStringLiteral("%1 (%2)").arg(
					it.key(),
					it.value().toObject().value(QStringLiteral("problems")).toArray().at(0).toString());
		QJsonObject data{{QStringLiteral("findings"), *report}};
		if (failing.isEmpty())
			pass(QStringLiteral("%1 findings reproduced and checked; all hold").arg(report->size()), data);
		else
			fail(QStringLiteral("%1 of %2 findings do not hold: %3")
				     .arg(failing.size())
				     .arg(report->size())
				     .arg(failing.join(QStringLiteral("; "))),
			     data);
	};
	chain->run();
}

} // namespace spindle::qa

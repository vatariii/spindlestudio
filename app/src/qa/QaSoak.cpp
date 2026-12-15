// SPDX-License-Identifier: GPL-2.0-or-later
// Creator soak: a bounded, synthetic load through the real broker, event bus and
// creator services (chat, Activity, alerts on the program, dry-run automation)
// while every creator page is shown in turn. It samples the process's memory,
// handles, GDI/USER objects and threads, the engine's frame rate and the size of
// every bounded model, then checks that nothing keeps growing once warm.
//
// Everything injected is TEST-marked. Nothing reaches Twitch or a player: the
// broker has no account in QA, automation stays in dry run, and the alert media
// is the generated sync pack, never the owner's.
#include "qa/QaRunner.hpp"

#include "alerts/AlertEngine.hpp"
#include "app/Studio.hpp"
#include "automation/Automation.hpp"
#include "automation/AutomationEngine.hpp"
#include "chat/ChatModel.hpp"
#include "chat/ChatService.hpp"
#include "core/ProcessStats.hpp"
#include "engine/BroadcastEngine.hpp"
#include "events/EventBus.hpp"
#include "events/TestEvents.hpp"
#include "twitch/TwitchBroker.hpp"
#include "ui/MainWindow.hpp"
#include "ui/chat/ChatView.hpp"
#include "ui/twitch/ActivityPage.hpp"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTimer>

#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace spindle::qa {

using namespace engine;

namespace {

struct Sample {
	double t = 0;             // seconds since the soak started
	quint64 privateBytes = 0; // this process
	quint64 workingSet = 0;
	quint64 familyPrivate = 0; // this process and its helpers (browser pages)
	int family = 0;
	quint32 handles = 0;
	quint32 gdi = 0;
	quint32 user = 0;
	int threads = 0;
	double fps = 0;
	quint32 renderLagged = 0;
	quint32 renderTotal = 0;
	int chatRows = 0;
	int chatCache = 0;
	int activityRows = 0;
	int recent = 0;
	int alertPending = 0;
	int alertHistory = 0;
	int audit = 0;
	int autoQueue = 0;
	quint64 injected = 0;
};

int threadCount()
{
	const DWORD self = GetCurrentProcessId();
	HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snap == INVALID_HANDLE_VALUE)
		return -1;
	PROCESSENTRY32W pe{};
	pe.dwSize = sizeof(pe);
	int n = -1;
	for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
		if (pe.th32ProcessID == self) {
			n = int(pe.cntThreads);
			break;
		}
	CloseHandle(snap);
	return n;
}

QJsonObject toJson(const Sample &s)
{
	const double mb = 1024.0 * 1024.0;
	auto r1 = [](double v) { return std::round(v * 10) / 10; };
	return {{QStringLiteral("t"), r1(s.t)},
		{QStringLiteral("privateMB"), r1(s.privateBytes / mb)},
		{QStringLiteral("workingSetMB"), r1(s.workingSet / mb)},
		{QStringLiteral("familyPrivateMB"), r1(s.familyPrivate / mb)},
		{QStringLiteral("family"), s.family},
		{QStringLiteral("handles"), double(s.handles)},
		{QStringLiteral("gdi"), double(s.gdi)},
		{QStringLiteral("user"), double(s.user)},
		{QStringLiteral("threads"), s.threads},
		{QStringLiteral("fps"), r1(s.fps)},
		{QStringLiteral("chatRows"), s.chatRows},
		{QStringLiteral("chatLayouts"), s.chatCache},
		{QStringLiteral("activityRows"), s.activityRows},
		{QStringLiteral("brokerRecent"), s.recent},
		{QStringLiteral("alertPending"), s.alertPending},
		{QStringLiteral("alertHistory"), s.alertHistory},
		{QStringLiteral("audit"), s.audit},
		{QStringLiteral("automationQueue"), s.autoQueue},
		{QStringLiteral("injected"), double(s.injected)}};
}

double median(std::vector<double> v)
{
	if (v.empty())
		return 0;
	std::sort(v.begin(), v.end());
	const size_t n = v.size();
	return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
}

// Least-squares slope of y over x.
double slope(const std::vector<double> &x, const std::vector<double> &y)
{
	const size_t n = std::min(x.size(), y.size());
	if (n < 2)
		return 0;
	double mx = 0, my = 0;
	for (size_t i = 0; i < n; ++i) {
		mx += x[i];
		my += y[i];
	}
	mx /= double(n);
	my /= double(n);
	double num = 0, den = 0;
	for (size_t i = 0; i < n; ++i) {
		num += (x[i] - mx) * (y[i] - my);
		den += (x[i] - mx) * (x[i] - mx);
	}
	return den > 0 ? num / den : 0;
}

QString compactJson(const QJsonObject &o)
{
	return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

} // namespace

void QaRunner::stepCreatorSoak()
{
	const int seconds = std::clamp(m_script.value(QStringLiteral("soakSeconds")).toInt(600), 30, 7200);
	m_watchdog.start((seconds + 180) * 1000);

	chat::ChatService *chatSvc = chat::ChatService::instance();
	twitch::TwitchBroker *broker = twitch::TwitchBroker::instance();
	alerts::AlertEngine *alertsEng = alerts::AlertEngine::instance();
	automation::AutomationEngine *autoEng = automation::AutomationEngine::instance();
	BroadcastEngine *eng = m_studio->engine();
	auto *activity = qobject_cast<ui::ActivityPage *>(m_window->page(QStringLiteral("activity")));
	QWidget *chatPage = m_window->page(QStringLiteral("chat"));
	ui::ChatView *chatView = chatPage ? chatPage->findChild<ui::ChatView *>() : nullptr;
	if (!chatSvc || !broker || !alertsEng || !autoEng || !eng || !activity || !chatView)
		return fail(QStringLiteral("a creator service or page is missing"));
	if (broker->state() != twitch::ConnectionState::SignedOut && broker->state() != twitch::ConnectionState::NeedsClientId)
		return fail(QStringLiteral("a Twitch account is in use; the soak runs only without one"));
	if (eng->outputsActive()) {
		waitFor([eng]() { return !eng->outputsActive(); }, 20000, [this](bool stopped) {
			if (!stopped)
				return fail(QStringLiteral("an output is still active; the soak collection cannot be opened"));
			stepCreatorSoak();
		});
		return;
	}
	holdFixtureMedia();

	auto problems = std::make_shared<QStringList>();
	auto expect = [problems](bool ok, const QString &what) {
		if (!ok && !problems->contains(what))
			problems->append(what);
		return ok;
	};

	// --- a collection of its own, with alerts on the program -------------------------
	QString err, err2;
	if (!m_studio->createCollection(QStringLiteral("QA Creator Soak"), false, &err) &&
	    !m_studio->openCollection(QStringLiteral("QA Creator Soak"), &err2))
		return fail(QStringLiteral("soak collection not opened: %1 / %2").arg(err, err2));
	const VideoConfig &v = m_studio->settings().profile().video;
	const QString backdrop = eng->createScene(QStringLiteral("QA soak backdrop"), &err);
	if (backdrop.isEmpty())
		return fail(QStringLiteral("soak scene not created: %1").arg(err));
	eng->addSource(backdrop, QStringLiteral("color_source"), QStringLiteral("QA soak colour"),
		       compactJson({{QStringLiteral("color"), double(0xFF2A2230u)},
				    {QStringLiteral("width"), int(v.baseWidth)},
				    {QStringLiteral("height"), int(v.baseHeight)}}),
		       &err);
	eng->setCurrentScene(backdrop);

	const QString pack = m_script.value(QStringLiteral("syncPack")).toString();
	const bool withAlerts = !pack.isEmpty() && QFileInfo(pack).isDir();
	if (withAlerts) {
		QString why;
		expect(alertsEng->usePack(pack, &why), QStringLiteral("sync pack not used: %1").arg(why));
		expect(alertsEng->createAlertScene(&why), QStringLiteral("alerts scene not created: %1").arg(why));
		expect(alertsEng->addAlertsToScene(backdrop, &why), QStringLiteral("alerts not added: %1").arg(why));
		expect(alertsEng->setEnabled(true, &why), QStringLiteral("alerts not turned on: %1").arg(why));
	}

	// --- dry-run automation: a follow rule and a chat command -----------------------
	QStringList ruleIds;
	{
		using namespace automation;
		autoEng->setMode(Mode::DryRun);
		Rule follow;
		follow.name = QStringLiteral("QA soak follow");
		follow.enabled = true;
		follow.trigger.kind = QStringLiteral("follow");
		Action wait;
		wait.type = kActWait;
		wait.durationMs = 200;
		follow.actions << wait;
		Rule command;
		command.name = QStringLiteral("QA soak command");
		command.enabled = true;
		command.trigger.kind = QStringLiteral("command");
		command.trigger.command = QStringLiteral("soak");
		Action reply;
		reply.type = kActReply;
		reply.text = QStringLiteral("Hello {user}");
		command.actions << reply;
		for (const Rule &r : {follow, command}) {
			QString why;
			expect(autoEng->saveRule(r, &why), QStringLiteral("soak rule not saved: %1").arg(why));
		}
		for (const Rule &r : autoEng->rules())
			if (r.name.startsWith(QLatin1String("QA soak ")))
				ruleIds << r.id;
	}

	m_window->showMaximized();
	m_window->showPage(QStringLiteral("chat"));

	// --- the load -------------------------------------------------------------------------
	struct State {
		QTimer tick;
		QElapsedTimer clock;
		QElapsedTimer sinceTick;
		std::vector<double> intervals; // ms between ticks
		std::vector<Sample> samples;
		procstats::Sampler family{10000};
		quint64 n = 0;
		quint64 injected = 0;
		int alertsQueued = 0;
		int pageIndex = 0;
		bool paused = false;
		quint32 lagged0 = 0;
		quint32 total0 = 0;
	};
	auto st = std::make_shared<State>();
	const QStringList pages{QStringLiteral("chat"),       QStringLiteral("alerts"),   QStringLiteral("chat"),
				QStringLiteral("activity"),   QStringLiteral("chat"),     QStringLiteral("automation"),
				QStringLiteral("chat"),       QStringLiteral("insights"), QStringLiteral("chat"),
				QStringLiteral("music"),      QStringLiteral("chat"),     QStringLiteral("broadcast")};
	const QStringList chatKinds{QStringLiteral("chat"), QStringLiteral("chat-emote"), QStringLiteral("chat"),
				    QStringLiteral("chat-reply"), QStringLiteral("chat"), QStringLiteral("chat-long"),
				    QStringLiteral("chat-mod"), QStringLiteral("chat")};
	const QStringList otherKinds{QStringLiteral("follow"), QStringLiteral("sub"),   QStringLiteral("resub"),
				     QStringLiteral("gift"),   QStringLiteral("cheer"), QStringLiteral("raid"),
				     QStringLiteral("redemption"), QStringLiteral("notice")};
	const QString recDir = m_out;

	auto takeSample = [=]() {
		Sample s;
		s.t = st->clock.elapsed() / 1000.0;
		PROCESS_MEMORY_COUNTERS_EX mc{};
		if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&mc), sizeof(mc))) {
			s.privateBytes = mc.PrivateUsage;
			s.workingSet = mc.WorkingSetSize;
		}
		const procstats::Totals tot = st->family.sample();
		s.familyPrivate = tot.privateBytes;
		s.family = tot.processCount;
		DWORD h = 0;
		GetProcessHandleCount(GetCurrentProcess(), &h);
		s.handles = h;
		s.gdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
		s.user = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
		s.threads = threadCount();
		const EngineStats es = eng->stats(recDir);
		s.fps = es.activeFps;
		s.renderLagged = es.renderLagged;
		s.renderTotal = es.renderTotal;
		s.chatRows = chatSvc->model()->rowCount();
		s.chatCache = chatView->chatDelegate()->cachedLayouts();
		s.activityRows = activity->rowCount();
		s.recent = int(broker->recentActivity().size());
		s.alertPending = int(alertsEng->pending().size());
		s.alertHistory = int(alertsEng->history().size());
		s.audit = int(autoEng->audit().size());
		s.autoQueue = autoEng->queuedCount();
		s.injected = st->injected;
		st->samples.push_back(s);
	};

	const int ticksPerSecond = 10;
	const quint64 totalTicks = quint64(seconds) * ticksPerSecond;
	connect(&st->tick, &QTimer::timeout, this, [=]() {
		if (st->sinceTick.isValid())
			st->intervals.push_back(double(st->sinceTick.nsecsElapsed()) / 1e6);
		st->sinceTick.start();
		const quint64 i = st->n++;

		// About ten chat lines a second, with an occasional command for automation.
		twitch::ActivityEvent c = events::makeTestEvent(chatKinds.at(int(i % chatKinds.size())));
		if (i % 50 == 25) {
			c.text = QStringLiteral("!soak hello");
			twitch::ChatFragment f;
			f.kind = twitch::ChatFragment::Kind::Text;
			f.text = c.text;
			c.fragments = {f};
		}
		broker->injectFakeEvent(c);
		++st->injected;
		// Twice a second, one of the other kinds (Activity, the bus, automation), so
		// Activity reaches its size early in the run.
		if (i % 5 == 2) {
			broker->injectFakeEvent(events::makeTestEvent(otherKinds.at(int((i / 5) % otherKinds.size()))));
			++st->injected;
		}
		// Every eight seconds, an alert played on the program from the sync pack.
		if (withAlerts && i % 80 == 40) {
			twitch::ActivityEvent f = events::makeTestEvent(QStringLiteral("follow"));
			f.userId = QStringLiteral("soak-%1").arg(i);
			f.userLogin = QStringLiteral("soak_viewer_%1").arg(i);
			f.userName = QStringLiteral("Soak_Viewer_%1").arg(i);
			events::BusEvent ev;
			ev.origin = events::Origin::Test;
			ev.at = QDateTime::currentDateTimeUtc();
			ev.twitch = f;
			ev.kind = events::kindOf(f);
			alertsEng->qaIntake(ev);
			++st->alertsQueued;
		}
		// Every 20 s, the next page.
		if (i % 200 == 199) {
			st->pageIndex = (st->pageIndex + 1) % pages.size();
			m_window->showPage(pages.at(st->pageIndex));
		}
		// Chat held for a while in the middle (pending lines bounded by the history size).
		if (i == totalTicks * 4 / 10) {
			chatSvc->model()->setPaused(true);
			st->paused = true;
		}
		if (i == totalTicks / 2 && st->paused) {
			chatSvc->model()->setPaused(false);
			st->paused = false;
		}
		if (i % (10 * ticksPerSecond) == 0)
			takeSample();
		if (st->n >= totalTicks)
			st->tick.stop();
	});

	{
		const EngineStats es = eng->stats(recDir);
		st->lagged0 = es.renderLagged;
		st->total0 = es.renderTotal;
	}
	st->clock.start();
	st->tick.setTimerType(Qt::PreciseTimer);
	st->tick.start(1000 / ticksPerSecond);

	waitFor([st]() { return !st->tick.isActive(); }, (seconds + 60) * 1000, [=](bool finished) {
		expect(finished, QStringLiteral("the soak did not finish in time"));
		st->tick.stop();
		takeSample();
		const EngineStats es = eng->stats(recDir);
		// Let the last alert finish before judging alert outcomes.
		waitFor([alertsEng]() { return !alertsEng->hasCurrent() && alertsEng->pending().isEmpty(); }, 20000, [=](bool) {
			m_window->showPage(QStringLiteral("chat"));
			shot(m_window, QStringLiteral("soak-chat"));
			const double mb = 1024.0 * 1024.0;
			const std::vector<Sample> &ss = st->samples;
			// Warm-up covers filling the chat history and Activity (about 100 s) and the
			// first visit of every page (one cycle is 240 s); 40 % of the run, at most 480 s.
			const double warmup = std::clamp(seconds * 0.4, 20.0, 480.0);
			std::vector<double> xs, priv, handles, gdi, user, threads, fps;
			for (const Sample &s : ss)
				if (s.t >= warmup) {
					xs.push_back(s.t / 60.0);
					priv.push_back(s.privateBytes / mb);
					handles.push_back(s.handles);
					gdi.push_back(s.gdi);
					user.push_back(s.user);
					threads.push_back(s.threads);
				}
			for (const Sample &s : ss)
				if (s.t > 5)
					fps.push_back(s.fps);
			// Medians of the first and last thirds of the steady window, so a page's
			// short-lived resources (a visit to Music) do not count as growth.
			auto firstLast = [](const std::vector<double> &y) {
				const size_t k = std::max<size_t>(1, y.size() / 3);
				const std::vector<double> a(y.begin(), y.begin() + std::min(k, y.size()));
				const std::vector<double> b(y.end() - std::min(k, y.size()), y.end());
				return std::make_pair(median(a), median(b));
			};
			QJsonObject d;
			d[QStringLiteral("seconds")] = seconds;
			d[QStringLiteral("injected")] = double(st->injected);
			d[QStringLiteral("warmupSeconds")] = warmup;
			const bool enough = xs.size() >= 4;
			expect(enough, QStringLiteral("too few steady-state samples (%1)").arg(xs.size()));
			if (enough) {
				const auto [p0, p1] = firstLast(priv);
				const auto [h0, h1] = firstLast(handles);
				const auto [g0, g1] = firstLast(gdi);
				const auto [u0, u1] = firstLast(user);
				const auto [t0, t1] = firstLast(threads);
				const double privSlope = slope(xs, priv);
				d[QStringLiteral("steadyPrivateMB")] = QJsonArray{std::round(p0 * 10) / 10, std::round(p1 * 10) / 10};
				d[QStringLiteral("steadyPrivateSlopeMBPerMin")] = std::round(privSlope * 100) / 100;
				d[QStringLiteral("steadyHandles")] = QJsonArray{h0, h1};
				d[QStringLiteral("steadyGdi")] = QJsonArray{g0, g1};
				d[QStringLiteral("steadyUser")] = QJsonArray{u0, u1};
				d[QStringLiteral("steadyThreads")] = QJsonArray{t0, t1};
				expect(p1 - p0 <= 24.0, QStringLiteral("private memory grew %1 MB after warm-up").arg(p1 - p0, 0, 'f', 1));
				expect(privSlope <= 2.0, QStringLiteral("private memory trend %1 MB/min after warm-up").arg(privSlope, 0, 'f', 2));
				expect(h1 - h0 <= 100, QStringLiteral("handles grew by %1").arg(h1 - h0));
				expect(g1 - g0 <= 25, QStringLiteral("GDI objects grew by %1").arg(g1 - g0));
				expect(u1 - u0 <= 25, QStringLiteral("USER objects grew by %1").arg(u1 - u0));
				expect(t1 - t0 <= 6, QStringLiteral("threads grew by %1").arg(t1 - t0));
			}
			// Bounded models, at every sample.
			const int chatCap = chatSvc->model()->capacity();
			const int chatSlack = std::max(10, chatCap / 20);
			int maxChat = 0, maxLayouts = 0, maxActivity = 0, maxRecent = 0, maxPending = 0, maxHistory = 0,
			    maxAudit = 0, maxQueue = 0;
			for (const Sample &s : ss) {
				maxChat = std::max(maxChat, s.chatRows);
				maxLayouts = std::max(maxLayouts, s.chatCache);
				maxActivity = std::max(maxActivity, s.activityRows);
				maxRecent = std::max(maxRecent, s.recent);
				maxPending = std::max(maxPending, s.alertPending);
				maxHistory = std::max(maxHistory, s.alertHistory);
				maxAudit = std::max(maxAudit, s.audit);
				maxQueue = std::max(maxQueue, s.autoQueue);
			}
			d[QStringLiteral("max")] = QJsonObject{{QStringLiteral("chatRows"), maxChat},
							       {QStringLiteral("chatCapacity"), chatCap},
							       {QStringLiteral("chatLayouts"), maxLayouts},
							       {QStringLiteral("activityRows"), maxActivity},
							       {QStringLiteral("brokerRecent"), maxRecent},
							       {QStringLiteral("alertPending"), maxPending},
							       {QStringLiteral("alertHistory"), maxHistory},
							       {QStringLiteral("audit"), maxAudit},
							       {QStringLiteral("automationQueue"), maxQueue}};
			expect(maxChat <= chatCap + chatSlack, QStringLiteral("chat history above its size (%1)").arg(maxChat));
			expect(maxLayouts <= chatCap + chatSlack,
			       QStringLiteral("chat layouts kept beyond the history (%1)").arg(maxLayouts));
			expect(maxActivity <= twitch::TwitchBroker::kRecentCapacity,
			       QStringLiteral("Activity above its size (%1)").arg(maxActivity));
			expect(maxRecent <= twitch::TwitchBroker::kRecentCapacity,
			       QStringLiteral("recent events above their size (%1)").arg(maxRecent));
			expect(maxPending <= alerts::AlertEngine::kMaxPending, QStringLiteral("alert queue above its size"));
			expect(maxHistory <= alerts::AlertEngine::kMaxHistory, QStringLiteral("alert history above its size"));
			expect(maxAudit <= automation::AutomationEngine::kAuditCapacity,
			       QStringLiteral("automation log above its size"));
			expect(maxQueue <= automation::AutomationEngine::kMaxQueue, QStringLiteral("automation queue above its size"));
			expect(maxChat >= std::min<qint64>(chatCap, qint64(st->injected) / 2),
			       QStringLiteral("chat lines did not arrive (%1)").arg(maxChat));
			expect(maxActivity > 0, QStringLiteral("no Activity rows arrived"));

			// Alerts: each one queued on the program played to the end.
			if (withAlerts) {
				int played = 0, failed = 0;
				for (const alerts::AlertItem &h : alertsEng->history()) {
					played += h.status == alerts::AlertStatus::Played;
					failed += h.status == alerts::AlertStatus::Failed;
				}
				const int expected = std::min(st->alertsQueued, alerts::AlertEngine::kMaxHistory);
				d[QStringLiteral("alerts")] = QJsonObject{{QStringLiteral("queued"), st->alertsQueued},
									 {QStringLiteral("playedInHistory"), played},
									 {QStringLiteral("failed"), failed}};
				expect(failed == 0, QStringLiteral("%1 alert(s) failed").arg(failed));
				expect(played >= expected - 1, QStringLiteral("only %1 of %2 alerts played").arg(played).arg(expected));
			}
			// Dry-run automation traced the soak's rules; TEST never wrote to Twitch.
			int dry = 0, armed = 0, sent = 0;
			for (const automation::AuditEntry &a : autoEng->audit()) {
				if (a.mode == QLatin1String("dry run"))
					++dry;
				else
					++armed;
				for (const automation::AuditStep &step : a.steps)
					sent += step.result == QLatin1String("done") || step.result == QLatin1String("uncertain");
			}
			d[QStringLiteral("automation")] = QJsonObject{{QStringLiteral("dryRuns"), dry},
								     {QStringLiteral("armedRuns"), armed},
								     {QStringLiteral("stepsDone"), sent}};
			expect(dry > 0, QStringLiteral("dry-run automation traced nothing"));
			expect(armed == 0, QStringLiteral("automation ran armed during the soak"));

			// Frame rate and responsiveness.
			const double target = es.targetFps > 0 ? es.targetFps : 60.0;
			const double minFps = fps.empty() ? 0 : *std::min_element(fps.begin(), fps.end());
			const quint32 lagged = es.renderLagged - st->lagged0;
			const quint32 frames = es.renderTotal - st->total0;
			std::vector<double> iv = st->intervals;
			std::sort(iv.begin(), iv.end());
			const double p50 = iv.empty() ? 0 : iv[iv.size() / 2];
			const double p99 = iv.empty() ? 0 : iv[std::min(iv.size() - 1, size_t(iv.size() * 0.99))];
			const double worst = iv.empty() ? 0 : iv.back();
			d[QStringLiteral("frames")] = QJsonObject{{QStringLiteral("targetFps"), target},
								 {QStringLiteral("minSampledFps"), std::round(minFps * 10) / 10},
								 {QStringLiteral("rendered"), double(frames)},
								 {QStringLiteral("lagged"), double(lagged)}};
			d[QStringLiteral("tickMs")] = QJsonObject{{QStringLiteral("p50"), std::round(p50 * 10) / 10},
								 {QStringLiteral("p99"), std::round(p99 * 10) / 10},
								 {QStringLiteral("max"), std::round(worst * 10) / 10}};
			expect(minFps >= target * 0.95, QStringLiteral("frame rate fell to %1").arg(minFps, 0, 'f', 1));
			expect(frames > 0 && lagged <= frames / 100,
			       QStringLiteral("%1 of %2 frames rendered late").arg(lagged).arg(frames));
			expect(p99 <= 250, QStringLiteral("UI ticks late: p99 %1 ms").arg(p99, 0, 'f', 1));
			expect(worst <= 1500, QStringLiteral("UI stalled for %1 ms").arg(worst, 0, 'f', 0));

			// The full series, for the closeout.
			QJsonArray series;
			for (const Sample &s : ss)
				series.append(toJson(s));
			QJsonObject file = d;
			file[QStringLiteral("samples")] = series;
			QFile f(QDir(m_out).filePath(QStringLiteral("creator-soak.json")));
			if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
				f.write(QJsonDocument(file).toJson());

			// Put things back.
			QString why;
			if (withAlerts)
				alertsEng->setEnabled(false, &why);
			for (const QString &id : ruleIds)
				autoEng->removeRule(id);
			chatSvc->model()->setPaused(false);
			m_studio->saveCollectionNow();

			if (problems->isEmpty())
				pass(QStringLiteral("Creator soak %1 s: %2 TEST events through the broker, bus, chat, Activity, "
						    "alerts and dry-run automation; memory, handles, GUI objects and threads flat "
						    "after warm-up, every model within its size, frame rate held")
					     .arg(seconds)
					     .arg(st->injected),
				     d);
			else
				fail(problems->join(QStringLiteral("; ")), d);
		});
	});
}

} // namespace spindle::qa

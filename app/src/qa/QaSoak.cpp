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
#include "core/Log.hpp"
#include "automation/Automation.hpp"
#include "automation/AutomationEngine.hpp"
#include "automation/Rewards.hpp"
#include "chat/ChatModel.hpp"
#include "chat/ChatService.hpp"
#include "core/ProcessStats.hpp"
#include "engine/BroadcastEngine.hpp"
#include "events/EventBus.hpp"
#include "events/TestEvents.hpp"
#include "overlay/LiquidGlassOverlay.hpp"
#include "twitch/TwitchBroker.hpp"
#include "ui/MainWindow.hpp"
#include "ui/chat/ChatView.hpp"
#include "ui/twitch/ActivityPage.hpp"
#include "ui/twitch/ActivityFormat.hpp"
#include "ui/Icons.hpp"
#include "ui/Widgets.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QBoxLayout>
#include <QLabel>
#include <QScrollArea>
#include <QSet>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTimer>

#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <util/bmem.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

namespace spindle::qa {

using namespace engine;

namespace {

struct Sample {
	double t = 0;             // seconds since the soak started
	quint64 privateBytes = 0; // this process
	quint64 workingSet = 0;
	quint64 heapAllocated = 0; // bytes allocated in this process's heaps (C runtime, Qt, libobs)
	long libobsAllocs = 0;     // libobs allocations not yet freed (bmalloc)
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

quint64 heapAllocatedBytes()
{
	HANDLE heaps[256];
	const DWORD n = GetProcessHeaps(256, heaps);
	quint64 total = 0;
	for (DWORD i = 0; i < n && i < 256; ++i) {
		HEAP_SUMMARY hs{};
		hs.cb = sizeof(hs);
		if (HeapSummary(heaps[i], 0, &hs))
			total += hs.cbAllocated;
	}
	return total;
}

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
		{QStringLiteral("heapMB"), r1(s.heapAllocated / mb)},
		{QStringLiteral("libobsAllocs"), double(s.libobsAllocs)},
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
	// Load parts, for finding which part of the load a trend comes from. Default: all.
	QStringList parts;
	for (const QString &p : m_script.value(QStringLiteral("soakParts")).toString().split(QLatin1Char(','), Qt::SkipEmptyParts))
		parts << p.trimmed();
	if (parts.isEmpty() && !m_script.contains(QStringLiteral("soakParts")))
		parts = {QStringLiteral("chat"), QStringLiteral("other"), QStringLiteral("alerts"), QStringLiteral("pages"),
			 QStringLiteral("pause")};
	const bool doChat = parts.contains(QLatin1String("chat"));
	const bool doOther = parts.contains(QLatin1String("other"));
	const bool doPages = parts.contains(QLatin1String("pages"));
	const bool doPause = parts.contains(QLatin1String("pause"));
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
	const bool withAlerts = !pack.isEmpty() && QFileInfo(pack).isDir() && parts.contains(QLatin1String("alerts"));
	// Alerts asked for but impossible is a problem, not a soak without alerts.
	if (parts.contains(QLatin1String("alerts")) && !withAlerts)
		expect(false, QStringLiteral("alerts are part of the load, but the script's sync pack is missing or not a folder"));
	if (withAlerts) {
		QString why;
		expect(alertsEng->qaUsePackNow(pack, &why), QStringLiteral("sync pack not used: %1").arg(why));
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
		// Outcomes over the whole run, counted as they happen: the alert history
		// keeps the last kMaxHistory and the automation log the last
		// kAuditCapacity, which a long soak outlives. Ids seen before the load
		// started are not counted.
		QSet<quint64> alertsSeen;
		int alertsPlayed = 0, alertsFailed = 0, alertsOther = 0;
		QSet<quint64> auditSeen;
		int dryRuns = 0, armedRuns = 0, stepsDone = 0;
		QMetaObject::Connection alertsConn, auditConn;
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
		s.heapAllocated = heapAllocatedBytes();
		s.libobsAllocs = bnum_allocs();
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
		if (doChat) {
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
		}
		// Twice a second, one of the other kinds (Activity, the bus, automation), so
		// Activity reaches its size early in the run.
		if (doOther && i % 5 == 2) {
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
		if (doPages && i % 200 == 199) {
			st->pageIndex = (st->pageIndex + 1) % pages.size();
			m_window->showPage(pages.at(st->pageIndex));
		}
		// Chat held for a while in the middle (pending lines bounded by the history size).
		if (doPause && i == totalTicks * 4 / 10) {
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
	auto tallyAlerts = [st, alertsEng]() {
		for (const alerts::AlertItem &h : alertsEng->history()) {
			if (st->alertsSeen.contains(h.id))
				continue;
			st->alertsSeen.insert(h.id);
			if (h.status == alerts::AlertStatus::Played)
				++st->alertsPlayed;
			else if (h.status == alerts::AlertStatus::Failed)
				++st->alertsFailed;
			else
				++st->alertsOther;
		}
	};
	auto tallyAudit = [st, autoEng]() {
		for (const automation::AuditEntry &a : autoEng->audit()) {
			// Entries are recorded when a run ends; one without an outcome yet is
			// counted once it has one.
			if (st->auditSeen.contains(a.id) || a.outcome.isEmpty())
				continue;
			st->auditSeen.insert(a.id);
			if (a.mode == QLatin1String("dry run"))
				++st->dryRuns;
			else
				++st->armedRuns;
			for (const automation::AuditStep &step : a.steps)
				st->stepsDone += step.result == QLatin1String("done") || step.result == QLatin1String("uncertain");
		}
	};
	for (const alerts::AlertItem &h : alertsEng->history())
		st->alertsSeen.insert(h.id);
	for (const automation::AuditEntry &a : autoEng->audit())
		st->auditSeen.insert(a.id);
	st->alertsConn = connect(alertsEng, &alerts::AlertEngine::queueChanged, this, tallyAlerts);
	st->auditConn = connect(autoEng, &automation::AutomationEngine::auditChanged, this, tallyAudit);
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
			// Over a long run, memory outside the process heaps (graphics driver, Qt)
			// keeps settling after the app's own stores are full: about 45 MB, level after
			// roughly 70 minutes in a 2-hour run. So a run of 30 minutes or more is judged
			// on its second half, with tighter limits.
			const bool longRun = seconds >= 1800;
			const double warmup = longRun ? seconds * 0.5 : std::clamp(seconds * 0.4, 20.0, 480.0);
			const double growthLimit = longRun ? 12.0 : 24.0;
			const double slopeLimit = longRun ? 0.5 : 2.0;
			std::vector<double> xs, priv, heap, handles, gdi, user, threads, fps;
			for (const Sample &s : ss)
				if (s.t >= warmup) {
					xs.push_back(s.t / 60.0);
					priv.push_back(s.privateBytes / mb);
					heap.push_back(s.heapAllocated / mb);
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
			d[QStringLiteral("parts")] = parts.join(QLatin1Char(','));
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
				const auto [hp0, hp1] = firstLast(heap);
				d[QStringLiteral("steadyHeapMB")] = QJsonArray{std::round(hp0 * 10) / 10, std::round(hp1 * 10) / 10};
				d[QStringLiteral("steadyHeapSlopeMBPerMin")] = std::round(slope(xs, heap) * 100) / 100;
				d[QStringLiteral("limits")] = QJsonObject{{QStringLiteral("privateGrowthMB"), growthLimit},
									 {QStringLiteral("privateSlopeMBPerMin"), slopeLimit}};
				d[QStringLiteral("steadyHandles")] = QJsonArray{h0, h1};
				d[QStringLiteral("steadyGdi")] = QJsonArray{g0, g1};
				d[QStringLiteral("steadyUser")] = QJsonArray{u0, u1};
				d[QStringLiteral("steadyThreads")] = QJsonArray{t0, t1};
				expect(p1 - p0 <= growthLimit, QStringLiteral("private memory grew %1 MB after warm-up").arg(p1 - p0, 0, 'f', 1));
				expect(privSlope <= slopeLimit, QStringLiteral("private memory trend %1 MB/min after warm-up").arg(privSlope, 0, 'f', 2));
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

			// The last outcomes, then no more counting.
			tallyAlerts();
			tallyAudit();
			disconnect(st->alertsConn);
			disconnect(st->auditConn);
			// Alerts: each one queued on the program played to the end (counted over
			// the whole run, not only what the history still holds).
			if (withAlerts) {
				d[QStringLiteral("alerts")] = QJsonObject{{QStringLiteral("queued"), st->alertsQueued},
									 {QStringLiteral("played"), st->alertsPlayed},
									 {QStringLiteral("failed"), st->alertsFailed},
									 {QStringLiteral("otherOutcome"), st->alertsOther}};
				expect(st->alertsFailed == 0, QStringLiteral("%1 alert(s) failed").arg(st->alertsFailed));
				expect(st->alertsPlayed >= st->alertsQueued - 1,
				       QStringLiteral("only %1 of %2 alerts played").arg(st->alertsPlayed).arg(st->alertsQueued));
			}
			// Dry-run automation traced the soak's rules; TEST never wrote to Twitch.
			d[QStringLiteral("automation")] = QJsonObject{{QStringLiteral("dryRuns"), st->dryRuns},
								     {QStringLiteral("armedRuns"), st->armedRuns},
								     {QStringLiteral("stepsDone"), st->stepsDone}};
			expect(st->dryRuns > 0, QStringLiteral("dry-run automation traced nothing"));
			expect(st->armedRuns == 0, QStringLiteral("automation ran armed during the soak"));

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

// Diagnostic: which consumer of channel events keeps memory per event. Events are injected
// in bursts; after the bounded lists are full, the heap should not grow with more events.
// Consumers are cut off one at a time (cumulative), so the step where growth stops names
// the consumer that keeps memory.
void QaRunner::stepLeakProbe()
{
	m_watchdog.start(900000);
	twitch::TwitchBroker *broker = twitch::TwitchBroker::instance();
	events::EventBus *bus = events::EventBus::instance();
	if (!broker || !bus)
		return fail(QStringLiteral("the broker or the bus is missing"));
	const QStringList kinds{QStringLiteral("follow"), QStringLiteral("sub"),   QStringLiteral("resub"),
				QStringLiteral("gift"),   QStringLiteral("cheer"), QStringLiteral("raid"),
				QStringLiteral("redemption"), QStringLiteral("notice")};
	const QString only = m_script.value(QStringLiteral("probeKinds")).toString();
	const QStringList use = only.isEmpty() ? kinds : only.split(QLatin1Char(','), Qt::SkipEmptyParts);
	QWidget *activityPage = m_window->page(QStringLiteral("activity"));
	quint64 n = 0;
	auto inject = [&](int count) {
		for (int i = 0; i < count; ++i) {
			broker->injectFakeEvent(events::makeTestEvent(use.at(int(n++ % use.size()))));
			if (i % 50 == 49) {
				QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
				QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
			}
		}
		for (int k = 0; k < 20; ++k) {
			QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
			QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		}
	};
	struct Cut {
		QString name;
		std::function<void()> apply;
	};
	auto cutFrom = [](QObject *sender, QObject *receiver) {
		if (sender && receiver)
			QObject::disconnect(sender, nullptr, receiver, nullptr);
	};
	const QList<QObject *> docks = [this]() {
		QList<QObject *> out;
		for (QObject *o : m_window->findChildren<QFrame *>())
			if (QString::fromLatin1(o->metaObject()->className()).endsWith(QLatin1String("ActivityDock")))
				out << o;
		return out;
	}();
	const std::vector<Cut> cuts{
		{QStringLiteral("all connected, round 1"), [] {}},
		{QStringLiteral("all connected, round 2"), [] {}},
		{QStringLiteral("all connected, round 3"), [] {}},
		{QStringLiteral("all connected, round 4"), [] {}},
		{QStringLiteral("without the Activity page"), [=] { cutFrom(broker, activityPage); }},
		{QStringLiteral("without the Activity dock"), [=] { for (QObject *d : docks) cutFrom(broker, d); }},
		{QStringLiteral("without alerts"), [=] { cutFrom(bus, alerts::AlertEngine::instance()); }},
		{QStringLiteral("without automation"), [=] { cutFrom(bus, automation::AutomationEngine::instance()); }},
		{QStringLiteral("without rewards"), [=] { cutFrom(bus, automation::RewardsService::instance()); }},
		{QStringLiteral("without chat"), [=] { cutFrom(bus, chat::ChatService::instance()); }},
		{QStringLiteral("without the overlay"), [=] { cutFrom(bus, overlay::LiquidGlassOverlay::instance()); }},
		{QStringLiteral("without the bus"), [=] { cutFrom(broker, bus); }},
	};
	const int warm = m_script.value(QStringLiteral("probeWarm")).toInt(3000);
	const int measured = m_script.value(QStringLiteral("probeEvents")).toInt(10000);
	QJsonArray rows;

	// Widgets alone: made and deleted, nothing else running.
	auto widgetProbe = [&](const QString &name, QWidget *parent, const std::function<QWidget *(QWidget *)> &make) {
		auto cycle = [&](int count) {
			for (int i = 0; i < count; ++i) {
				QWidget *w = make(parent);
				if (parent && parent->isVisible())
					w->show();
				delete w;
				if (i % 100 == 99) {
					QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
					QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
				}
			}
			QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
			QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		};
		cycle(1000);
		const quint64 before = heapAllocatedBytes();
		cycle(measured);
		const quint64 after = heapAllocatedBytes();
		const double per = (double(after) - double(before)) / measured;
		rows.append(QJsonObject{{QStringLiteral("config"), name}, {QStringLiteral("bytesPerEvent"), per},
					{QStringLiteral("heapDeltaKB"), (double(after) - double(before)) / 1024.0},
					{QStringLiteral("libobsAllocsDelta"), 0}});
		log::info("[qa] leak probe, %s: %.0f bytes per widget", qUtf8Printable(name), per);
	};
	auto *hidden = new QWidget;
	auto *shown = new QWidget(m_window);
	shown->setGeometry(0, 0, 400, 300);
	shown->show();
	const twitch::ActivityEvent sample = events::makeTestEvent(QStringLiteral("cheer"));
	widgetProbe(QStringLiteral("row, hidden parent"), hidden, [&](QWidget *p) { return ui::activityfmt::makeRow(sample, p); });
	widgetProbe(QStringLiteral("row, shown parent"), shown, [&](QWidget *p) { return ui::activityfmt::makeRow(sample, p); });
	widgetProbe(QStringLiteral("plain label, shown"), shown, [](QWidget *p) { return new QLabel(QStringLiteral("x"), p); });
	widgetProbe(QStringLiteral("label with accessible name"), shown, [](QWidget *p) {
		auto *l = new QLabel(QStringLiteral("x"), p);
		l->setAccessibleName(QStringLiteral("Test event. Cheer: someone cheered 100 bits"));
		return l;
	});
	widgetProbe(QStringLiteral("label with tooltip"), shown, [](QWidget *p) {
		auto *l = new QLabel(QStringLiteral("x"), p);
		l->setToolTip(QStringLiteral("A test event added in Spindle Studio."));
		return l;
	});
	widgetProbe(QStringLiteral("label with icon pixmap"), shown, [](QWidget *p) {
		auto *l = new QLabel(p);
		l->setPixmap(ui::icon(QStringLiteral("activity"), QColor(0xf0, 0xc0, 0xa0)).pixmap(QSize(18, 18)));
		return l;
	});
	widgetProbe(QStringLiteral("chip"), shown, [](QWidget *p) { return ui::chip(QStringLiteral("TEST"), QStringLiteral("planned"), p); });
	widgetProbe(QStringLiteral("selectable label"), shown, [](QWidget *p) {
		auto *l = new QLabel(QStringLiteral("x"), p);
		l->setTextInteractionFlags(Qt::TextSelectableByMouse);
		return l;
	});
	// The Activity page's pattern: newest row inserted at the top of a box layout, oldest
	// trimmed beyond 200, first in a container of our own, then in the page's real one.
	auto layoutProbe = [&](const QString &name, QWidget *container,
			       const std::function<twitch::ActivityEvent(int)> &eventFor) {
		auto *lay = qobject_cast<QBoxLayout *>(container->layout());
		if (!lay)
			return;
		const int base = lay->count();
		auto cycle = [&](int count) {
			for (int i = 0; i < count; ++i) {
				lay->insertWidget(0, ui::activityfmt::makeRow(eventFor(i), container));
				while (lay->count() > base + 200) {
					QLayoutItem *item = lay->itemAt(lay->count() - base - 1);
					QWidget *w = item ? item->widget() : nullptr;
					if (!w)
						break;
					lay->removeWidget(w);
					delete w;
				}
				if (i % 50 == 49) {
					QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
					QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
				}
			}
			QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
		};
		cycle(1000);
		const quint64 before = heapAllocatedBytes();
		cycle(measured);
		const quint64 after = heapAllocatedBytes();
		const double per = (double(after) - double(before)) / measured;
		rows.append(QJsonObject{{QStringLiteral("config"), name}, {QStringLiteral("bytesPerEvent"), per},
					{QStringLiteral("heapDeltaKB"), (double(after) - double(before)) / 1024.0},
					{QStringLiteral("libobsAllocsDelta"), 0}});
		log::info("[qa] leak probe, %s: %.0f bytes per row", qUtf8Printable(name), per);
	};
	{
		auto *own = new QWidget;
		auto *lay = new QVBoxLayout(own);
		lay->addStretch(1);
		layoutProbe(QStringLiteral("rows in a layout, own container"), own, [&](int) { return sample; });
		delete own;
	}
	// The page container probe applies to a widget-per-row list. Since Stage 4 the Activity page is a
	// model and view (no row widgets), so it finds no "ActivityRows" area and the probe is skipped.
	if (activityPage) {
		if (auto *scroll = activityPage->findChild<QScrollArea *>(QStringLiteral("ActivityRows")))
			if (scroll->widget())
			{
				layoutProbe(QStringLiteral("page container, same event"), scroll->widget(), [&](int) { return sample; });
				layoutProbe(QStringLiteral("page container, new event each"), scroll->widget(), [&](int i) {
					return events::makeTestEvent(kinds.at(i % kinds.size()));
				});
				layoutProbe(QStringLiteral("page container, new timestamp each"), scroll->widget(), [&](int i) {
					twitch::ActivityEvent e = sample;
					e.timestamp = QDateTime::currentDateTimeUtc().addSecs(i);
					return e;
				});
				layoutProbe(QStringLiteral("page container, new viewer each"), scroll->widget(), [&](int i) {
					twitch::ActivityEvent e = sample;
					e.userName = QStringLiteral("Viewer_%1").arg(i);
					e.userLogin = e.userName.toLower();
					return e;
				});
			}
	}
	delete shown;
	delete hidden;
	// probeCutFirst = k: cut the first k consumers before any event, then measure two rounds,
	// so a store that fills once is seen in a fresh process.
	std::vector<Cut> plan = cuts;
	if (m_script.contains(QStringLiteral("probeChatCut"))) {
		const int k = m_script.value(QStringLiteral("probeChatCut")).toInt();
		QWidget *chatPage = m_window->page(QStringLiteral("chat"));
		auto *view = chatPage ? chatPage->findChild<ui::ChatView *>() : nullptr;
		auto *filter = chatPage ? chatPage->findChild<chat::ChatFilter *>() : nullptr;
		if (k >= 1 && view)
			view->setModel(nullptr);
		if (k >= 2 && filter)
			filter->setSourceModel(nullptr);
		const QString tag = k >= 2 ? QStringLiteral("chat model only") : k >= 1 ? QStringLiteral("chat view detached")
											: QStringLiteral("chat whole");
		plan = {{tag + QStringLiteral(", round 1"), [] {}}, {tag + QStringLiteral(", round 2"), [] {}}};
	}
	if (m_script.contains(QStringLiteral("probeCutFirst"))) {
		const int k = m_script.value(QStringLiteral("probeCutFirst")).toInt();
		QStringList cutNames;
		for (int i = 4; i < int(cuts.size()) && i < 4 + k; ++i) {
			cuts[size_t(i)].apply();
			cutNames << cuts[size_t(i)].name;
		}
		const QString tag = cutNames.isEmpty() ? QStringLiteral("nothing cut") : cutNames.join(QLatin1String(", "));
		plan = {{tag + QStringLiteral(", round 1"), [] {}}, {tag + QStringLiteral(", round 2"), [] {}}};
	}
	for (const Cut &c : plan) {
		c.apply();
		inject(warm);
		const quint64 before = heapAllocatedBytes();
		const long allocsBefore = bnum_allocs();
		inject(measured);
		const quint64 after = heapAllocatedBytes();
		const double perEvent = (double(after) - double(before)) / measured;
		rows.append(QJsonObject{{QStringLiteral("config"), c.name},
					{QStringLiteral("heapDeltaKB"), (double(after) - double(before)) / 1024.0},
					{QStringLiteral("bytesPerEvent"), perEvent},
					{QStringLiteral("libobsAllocsDelta"), double(bnum_allocs() - allocsBefore)}});
		log::info("[qa] leak probe, %s: %.0f bytes per event", qUtf8Printable(c.name), perEvent);
	}
	pass(QStringLiteral("Leak probe: %1 events per configuration").arg(measured), {{QStringLiteral("rows"), rows}});
}

} // namespace spindle::qa

// SPDX-License-Identifier: GPL-2.0-or-later
//
// Stage 2 final-refinement QA steps. They only use fixture media generated in
// the QA output folder; nothing here touches a real device, account, service
// or another application.
#include "qa/QaRunner.hpp"
#include "qa/QaGeneration.hpp"

#include "app/OverloadAnalyzer.hpp"
#include "app/Studio.hpp"
#include "core/TestMedia.hpp"
#include "music/NowPlayingService.hpp"
#include "music/SpindleControl.hpp"
#include "music/SpindleFakeOwner.hpp"
#include "twitch/TwitchAuth.hpp"
#include "ui/AudioPage.hpp"
#include "ui/audio/AudioConsole.hpp"
#include "ui/BroadcastPage.hpp"
#include "ui/MainWindow.hpp"
#include "ui/OutputBar.hpp"
#include "ui/SettingsPage.hpp"
#include "ui/Sidebar.hpp"
#include "ui/music/MusicPage.hpp"
#include "ui/music/TonearmPanel.hpp"

#include <QDateTime>
#include <QDir>
#include <QLinearGradient>
#include <QLineEdit>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QScrollArea>
#include <QScrollBar>
#include <QTcpServer>
#include <QTcpSocket>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPainter>
#include <QRandomGenerator>
#include <QTimer>
#include <QUrlQuery>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>

#include <Windows.h>

namespace spindle::qa {

using namespace engine;
using ui::MusicPage;
using ui::OutputBar;
using ui::SettingsPage;
using ui::TonearmPanel;

namespace {

SceneItemInfo itemNamed(BroadcastEngine *e, const QString &sceneUuid, const QString &name)
{
	for (const SceneItemInfo &it : e->sceneItems(sceneUuid))
		if (it.name == name)
			return it;
	return SceneItemInfo();
}

// A chain of asynchronous checks run one after the other. A stage calls
// next() when it is done, or fails the step through the runner.
struct Chain : std::enable_shared_from_this<Chain> {
	QVector<std::function<void(std::function<void()>)>> stages;
	std::function<void()> finished;
	int index = 0;
	bool stopped = false;
	// The step this chain belongs to; it stops once that step timed out
	// (QaGeneration.hpp).
	const quint64 generation = currentGeneration();
	void run()
	{
		if (stopped || generationAbandoned(generation))
			return;
		auto self = shared_from_this();
		runAsGeneration(generation, [self]() {
			if (self->index >= self->stages.size()) {
				if (self->finished)
					self->finished();
				return;
			}
			auto stage = self->stages.at(self->index++);
			stage([self]() { QTimer::singleShot(0, [self]() { self->run(); }); });
		});
	}
};


// A Twitch identity/Helix stand-in on 127.0.0.1 for the sign-in state
// machine. Every value it hands out is an obvious fake.
class MockTwitch {
public:
	int pendingPolls = 0;    // authorization_pending answers before approval
	int deviceExpiresIn = 1800;
	int pollInterval = 1;
	bool validateAll401 = false; // token revoked on twitch.tv
	bool validate503 = false;    // Twitch unreachable
	bool refreshRefused = false; // refresh token invalid
	int refreshDelayMs = 0;      // a slow answer to a refresh
	QStringList deadTokens;      // access tokens that have expired
	QStringList refreshClients;  // client_id of each refresh request
	QStringList revokeClients;   // client_id of each revocation
	int issued = 0;
	int validateOk = 0;
	bool lastValidateOk = false;
	int revokes = 0;
	QStringList log;

	bool listen() { return m_server.listen(QHostAddress::LocalHost, 0); }
	quint16 port() const { return m_server.serverPort(); }
	void close() { m_server.close(); }
	MockTwitch()
	{
		QObject::connect(&m_server, &QTcpServer::newConnection, &m_server, [this]() {
			while (QTcpSocket *sock = m_server.nextPendingConnection()) {
				auto buf = std::make_shared<QByteArray>();
				QObject::connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
				QObject::connect(sock, &QTcpSocket::readyRead, sock, [this, sock, buf]() {
					buf->append(sock->readAll());
					const int end = buf->indexOf("\r\n\r\n");
					if (end < 0)
						return;
					const QByteArray head = buf->left(end);
					int length = 0;
					for (const QByteArray &line : head.split('\n'))
						if (line.toLower().startsWith("content-length:"))
							length = line.mid(15).trimmed().toInt();
					if (buf->size() < end + 4 + length)
						return;
					const QByteArray body = buf->mid(end + 4, length);
					const QList<QByteArray> first = head.left(head.indexOf('\r')).split(' ');
					QByteArray auth;
					for (const QByteArray &line : head.split('\n'))
						if (line.toLower().startsWith("authorization:"))
							auth = line.mid(14).trimmed();
					const auto [status, json] = route(first.value(0), first.value(1), auth, body);
					const QByteArray out = QJsonDocument(json).toJson(QJsonDocument::Compact);
					QByteArray resp = "HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Type: application/json\r\n"
							  "Connection: close\r\nContent-Length: " +
							  QByteArray::number(out.size()) + "\r\n\r\n" + out;
					buf->clear();
					const int delay = body.contains("grant_type=refresh_token") ? refreshDelayMs : 0;
					QTimer::singleShot(delay, sock, [sock, resp]() {
						sock->write(resp);
						sock->disconnectFromHost();
					});
				});
			}
		});
	}

private:
	static QJsonObject err(int status, const QString &message)
	{
		return {{QStringLiteral("status"), status}, {QStringLiteral("message"), message}};
	}
	QJsonObject tokens()
	{
		++issued;
		return {{QStringLiteral("access_token"), QStringLiteral("FAKEqaaccess%1").arg(issued, 4, 10, QLatin1Char('0'))},
			{QStringLiteral("refresh_token"), QStringLiteral("FAKEqarefresh%1").arg(issued, 4, 10, QLatin1Char('0'))},
			{QStringLiteral("expires_in"), 14400},
			{QStringLiteral("scope"), QJsonArray{QStringLiteral("user:read:chat")}},
			{QStringLiteral("token_type"), QStringLiteral("bearer")}};
	}
	std::pair<int, QJsonObject> route(const QByteArray &method, const QByteArray &path, const QByteArray &auth,
					  const QByteArray &body)
	{
		log << QString::fromLatin1(method + ' ' + path.left(path.indexOf('?') < 0 ? path.size() : path.indexOf('?')));
		if (path == "/oauth2/device")
			return {200,
				{{QStringLiteral("device_code"), QStringLiteral("FAKEqadevice%1").arg(issued + 1)},
				 {QStringLiteral("user_code"), QStringLiteral("FAKECODE")},
				 {QStringLiteral("verification_uri"), QStringLiteral("https://www.twitch.tv/activate?device-code=FAKECODE")},
				 {QStringLiteral("expires_in"), deviceExpiresIn},
				 {QStringLiteral("interval"), pollInterval}}};
		const QString formClient =
			QUrlQuery(QString::fromLatin1(body)).queryItemValue(QStringLiteral("client_id"));
		if (path == "/oauth2/token") {
			if (body.contains("grant_type=refresh_token"))
				refreshClients << formClient;
			if (body.contains("grant_type=refresh_token"))
				return refreshRefused ? std::pair{400, err(400, QStringLiteral("Invalid refresh token"))}
						      : std::pair{200, tokens()};
			if (pendingPolls > 0) {
				--pendingPolls;
				return {400, err(400, QStringLiteral("authorization_pending"))};
			}
			return {200, tokens()};
		}
		if (path == "/oauth2/validate") {
			const QString token = QString::fromLatin1(auth.mid(auth.indexOf(' ') + 1));
			lastValidateOk = false;
			if (validate503)
				return {503, err(503, QStringLiteral("Service Unavailable"))};
			if (validateAll401 || deadTokens.contains(token))
				return {401, err(401, QStringLiteral("invalid access token"))};
			++validateOk;
			lastValidateOk = true;
			return {200,
				{{QStringLiteral("client_id"), QStringLiteral("fakeqaclient0000")},
				 {QStringLiteral("login"), QStringLiteral("fake_streamer")},
				 {QStringLiteral("scopes"), QJsonArray{QStringLiteral("user:read:chat")}},
				 {QStringLiteral("user_id"), QStringLiteral("10001")},
				 {QStringLiteral("expires_in"), 14400}}};
		}
		if (path == "/oauth2/revoke") {
			revokeClients << formClient;
			++revokes;
			return {200, {}};
		}
		if (path.endsWith("/users"))
			return {200,
				{{QStringLiteral("data"),
				  QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("10001")},
							 {QStringLiteral("login"), QStringLiteral("fake_streamer")},
							 {QStringLiteral("display_name"), QStringLiteral("FakeStreamer")},
							 {QStringLiteral("profile_image_url"), QString()}}}}}};
		return {404, err(404, QStringLiteral("Not Found"))};
	}

	QTcpServer m_server;
};

// Waits for the reply to one request (or reports "timeout").
void awaitReply(music::SpindleControl *c, const QString &id, int timeoutMs,
		std::function<void(const music::ControlReply &)> then)
{
	auto done = std::make_shared<bool>(false);
	auto conn = std::make_shared<QMetaObject::Connection>();
	*conn = QObject::connect(c, &music::SpindleControl::replied, c, [=](const music::ControlReply &r) {
		if (*done || r.requestId != id)
			return;
		*done = true;
		QObject::disconnect(*conn);
		then(r);
	});
	QTimer::singleShot(timeoutMs, c, [=]() {
		if (*done)
			return;
		*done = true;
		QObject::disconnect(*conn);
		music::ControlReply r;
		r.requestId = id;
		r.result = QStringLiteral("timeout");
		then(r);
	});
}

const music::ControlItem *itemTitled(const music::SpindleControl *c, const QString &title)
{
	for (const music::ControlItem &i : c->snapshot().items)
		if (i.title == title)
			return &i;
	return nullptr;
}

QString stateOf(const music::SpindleControl *c, const QString &title)
{
	const music::ControlItem *i = itemTitled(c, title);
	return i ? i->state : QString();
}

// Share of pixels inside the overlay's rectangle in an audition grab that
// show the checkerboard behind it, i.e. where the overlay is transparent.
// The audition draws dark #191B23 and light #20222A squares and fits the
// source inside a 10 px (logical) margin.
double checkerShare(const QImage &img, qreal dpr, QSize source)
{
	if (img.isNull() || source.isEmpty())
		return -1.0;
	const double margin = 10.0 * dpr;
	const double aw = std::max(1.0, img.width() - 2 * margin), ah = std::max(1.0, img.height() - 2 * margin);
	const double scale = std::min(aw / source.width(), ah / source.height());
	const QRectF r((img.width() - source.width() * scale) / 2.0, (img.height() - source.height() * scale) / 2.0,
		       source.width() * scale, source.height() * scale);
	const QRect in = r.toAlignedRect().adjusted(2, 2, -2, -2).intersected(img.rect());
	auto isNear = [](QRgb c, int r, int g, int b) {
		return std::abs(qRed(c) - r) <= 3 && std::abs(qGreen(c) - g) <= 3 && std::abs(qBlue(c) - b) <= 3;
	};
	qint64 hits = 0, total = 0;
	for (int y = in.top(); y <= in.bottom(); y += 2)
		for (int x = in.left(); x <= in.right(); x += 2) {
			const QRgb c = img.pixel(x, y);
			hits += (isNear(c, 0x19, 0x1B, 0x23) || isNear(c, 0x20, 0x22, 0x2A)) ? 1 : 0;
			++total;
		}
	return total ? double(hits) / double(total) : -1.0;
}

// Mean absolute difference of two grabs (0-255), for "is it moving".
double frameDelta(const QImage &a, const QImage &b)
{
	if (a.isNull() || b.isNull() || a.size() != b.size())
		return -1.0;
	qint64 sum = 0, n = 0;
	for (int y = 0; y < a.height(); y += 3)
		for (int x = 0; x < a.width(); x += 3) {
			const QRgb p = a.pixel(x, y), q = b.pixel(x, y);
			sum += std::abs(qRed(p) - qRed(q)) + std::abs(qGreen(p) - qGreen(q)) + std::abs(qBlue(p) - qBlue(q));
			n += 3;
		}
	return n ? double(sum) / double(n) : -1.0;
}

// The invented track (QaRunner holds it for the whole run).
music::NowPlaying fixtureTrack()
{
	return qaFixtureTrack();
}

} // namespace

// Populated workspace screenshots: a fixture scene with a test pattern and
// three looping tones on different tracks, a selected source, the Broadcast
// workspace maximised, the Audio console with the same channels, and the
// compact preset in a smaller window.
void QaRunner::stepWorkspace()
{
	BroadcastEngine *e = m_studio->engine();
	m_watchdog.start(90000);
	QString err;
	const QString mediaDir = QDir(m_out).filePath(QStringLiteral("media"));
	const QString scene = e->createScene(QStringLiteral("Gameplay (fixture)"), &err);
	if (scene.isEmpty()) {
		fail(QStringLiteral("Scene not created: ") + err);
		return;
	}
	e->addSource(scene, QStringLiteral("spindle_test_pattern"), QStringLiteral("Game capture (test pattern)"),
		     QString(), &err);
	struct Tone {
		int hz;
		const char *name;
		uint32_t mixers;
	};
	const Tone tones[] = {{440, "Game audio (fixture)", 0x1 | 0x2 | 0x4},
			      {1000, "Music bed (fixture)", 0x1 | 0x4},
			      {2500, "Voice chat (fixture)", 0x1 | 0x8}};
	QString selectUuid;
	int64_t selectId = 0;
	for (const Tone &t : tones) {
		const QString path = testmedia::ensureSteadyTone(mediaDir, t.hz, &err);
		const QString name = QString::fromUtf8(t.name);
		QJsonObject o{{QStringLiteral("local_file"), QDir::toNativeSeparators(path)},
			      {QStringLiteral("is_local_file"), true},
			      {QStringLiteral("looping"), true},
			      {QStringLiteral("restart_on_activate"), true}};
		e->addSource(scene, QStringLiteral("ffmpeg_source"), name,
			     QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)), &err);
		const SceneItemInfo it = itemNamed(e, scene, name);
		e->setMixers(it.sourceUuid, t.mixers);
		e->setMonitoring(it.sourceUuid, false, nullptr);
		if (t.hz == 440) {
			selectUuid = it.sourceUuid;
			selectId = it.id;
		}
	}
	e->setCurrentScene(scene);

	auto files = std::make_shared<QJsonArray>();
	auto data = std::make_shared<QJsonObject>();
	ui::BroadcastPage *bp = m_window->broadcastPage();
	bp->applyPreset(QStringLiteral("focused"));
	m_window->showMaximized();
	m_window->showPage(QStringLiteral("broadcast"));
	after(1500, [this, e, scene, selectId, selectUuid, bp, files, data]() {
		e->selectItem(scene, selectId);
		after(800, [this, selectUuid, bp, files, data]() {
			files->append(shot(m_window, QStringLiteral("ws-broadcast")));
			const QSize size = m_window->size();
			(*data)[QStringLiteral("maximisedSize")] = QStringLiteral("%1x%2").arg(size.width()).arg(size.height());
			(*data)[QStringLiteral("devicePixelRatio")] = m_window->devicePixelRatioF();
			m_window->showPage(QStringLiteral("audio"));
			auto *ap = qobject_cast<ui::AudioPage *>(m_window->page(QStringLiteral("audio")));
			after(900, [this, ap, selectUuid, bp, files, data]() {
				if (ap)
					ap->selectSource(selectUuid);
				after(1200, [this, ap, bp, files, data]() {
					files->append(shot(m_window, QStringLiteral("ws-audio")));
					(*data)[QStringLiteral("audioStrips")] = ap ? ap->stripCount() : -1;
					m_window->showNormal();
					m_window->resize(1280, 760);
					m_window->showPage(QStringLiteral("broadcast"));
					bp->applyPreset(QStringLiteral("compact"));
					after(1200, [this, bp, files, data]() {
						files->append(shot(m_window, QStringLiteral("ws-compact")));
						const QSize size = m_window->size();
						(*data)[QStringLiteral("compactSize")] =
							QStringLiteral("%1x%2").arg(size.width()).arg(size.height());
						bp->applyPreset(QStringLiteral("focused"));
						(*data)[QStringLiteral("screenshots")] = *files;
						const int strips = data->value(QStringLiteral("audioStrips")).toInt();
						strips >= 3 ? pass(QStringLiteral("Workspace captured with %1 audio strips").arg(strips),
								   *data)
							    : fail(QStringLiteral("Audio console shows fewer than 3 strips"), *data);
					});
				});
			});
		});
	});
}


// Spindle control protocol v1 against the in-process test owner, over a real
// named pipe with the same identity checks as production. The production
// pipe is only probed: if a real Spindle answered there, the step stops
// before sending anything. Song titles and requesters are invented.
void QaRunner::stepSpindleControl()
{
	using music::ControlReply;
	using State = music::SpindleControl::State;
	m_watchdog.start(150000);
	music::SpindleControl *c = m_window->spindleControl();
	auto owner = std::make_shared<music::SpindleFakeOwner>();
	auto results = std::make_shared<QJsonArray>();
	auto chain = std::make_shared<Chain>();
	const QString qaPipe = QStringLiteral("Vatari.Spindle.control.v1.qa-%1")
				       .arg(QUuid::createUuid().toString(QUuid::Id128).left(12));
	const void *viewer = this;
	const QString originalPipe = c->pipeName();
	// Set when the production-pipe fallback could not be checked.
	auto fallbackNote = std::make_shared<QString>();

	auto cleanup = [c, owner, viewer, originalPipe]() {
		c->setWanted(viewer, false);
		c->setPipeName(originalPipe);
		owner->close();
	};
	// Records a check; a failed check ends the step.
	auto check = [this, results, chain, cleanup](const QString &name, bool ok, const QJsonObject &detail = {}) {
		QJsonObject o = detail;
		o[QStringLiteral("check")] = name;
		o[QStringLiteral("ok")] = ok;
		results->append(o);
		if (!ok && !chain->stopped) {
			chain->stopped = true;
			cleanup();
			fail(QStringLiteral("Spindle control check failed: %1").arg(name),
			     QJsonObject{{QStringLiteral("checks"), *results}});
		}
		return ok;
	};
	auto replyJson = [](const ControlReply &r) {
		return QJsonObject{{QStringLiteral("result"), r.result},
				   {QStringLiteral("reason"), r.reason},
				   {QStringLiteral("duplicate"), r.duplicate},
				   {QStringLiteral("revision"), double(r.revision)}};
	};
	// Sends a change and checks the result.
	auto expect = [this, c, check, replyJson](const QString &name, const QString &action, const QJsonObject &payload,
						  const QString &key, qint64 revision, const QString &result,
						  std::function<void()> next, std::function<bool(const ControlReply &)> extra = {}) {
		const QString id = c->send(action, payload, key, revision);
		awaitReply(c, id, 8000, [=](const ControlReply &r) {
			const bool ok = r.result == result && (!extra || extra(r));
			if (check(name, ok, replyJson(r)))
				next();
		});
	};
	auto waitState = [this, c, check](const QString &name, std::function<bool()> cond, int ms,
					  std::function<void()> next) {
		waitFor(cond, ms, [=](bool ok) {
			if (check(name, ok,
				  QJsonObject{{QStringLiteral("state"), c->stateText()}, {QStringLiteral("detail"), c->detail()}}))
				next();
		});
	};
	auto add = [](const QString &title, const QString &artist, const QString &requester) {
		return QJsonObject{{QStringLiteral("title"), title},
				   {QStringLiteral("artist"), artist},
				   {QStringLiteral("requester"), requester}};
	};
	auto rev = [c]() { return c->snapshot().revision; };
	auto idOf = [c](const QString &title) {
		const music::ControlItem *i = itemTitled(c, title);
		return i ? i->id : QString();
	};
	const QString keyA = QUuid::createUuid().toString(QUuid::WithoutBraces);
	const QString keySilent = QUuid::createUuid().toString(QUuid::WithoutBraces);

	auto &st = chain->stages;
	// 0. Production pipe: nothing is offered. Whether a real Spindle serves
	// it is asked without connecting (WaitNamedPipe opens no instance), so a
	// running Spindle never receives a session.open from QA (QAX-5).
	st << [=](std::function<void()> next) {
		const QString prodPath = QStringLiteral("\\\\.\\pipe\\") + music::SpindleControl::productionPipeName();
		const bool waited = WaitNamedPipeW(reinterpret_cast<const wchar_t *>(prodPath.utf16()), 1);
		const DWORD waitError = waited ? 0 : GetLastError();
		// Only "no such pipe" proves nothing serves it. A real Spindle (or an
		// answer QA cannot read) leaves the fallback unchecked: the step then
		// reports a skip, never a pass (review of QAX-5).
		if (waited || waitError != ERROR_FILE_NOT_FOUND) {
			*fallbackNote = waited || waitError == ERROR_SEM_TIMEOUT
						? QStringLiteral("A real Spindle offers control; QA did not connect to it.")
						: QStringLiteral("Whether a Spindle offers control could not be told (Windows error %1); "
								 "QA did not connect.")
							  .arg(waitError);
			next();
			return;
		}
		c->setPipeName(music::SpindleControl::productionPipeName());
		c->setWanted(viewer, true);
		waitFor([c]() { return c->state() != State::Connecting && c->state() != State::Off; }, 5000,
			[=](bool) {
				if (c->state() == State::Connected || c->state() == State::ReadOnly) {
					check(QStringLiteral("production pipe not offered"), false,
					      QJsonObject{{QStringLiteral("note"),
							   QStringLiteral("A Spindle started offering control during the check; QA stopped.")}});
					return;
				}
				check(QStringLiteral("production pipe: read-only fallback"), c->state() == State::Unavailable,
				      QJsonObject{{QStringLiteral("state"), c->stateText()}});
				next();
			});
	};
	// 1. The test owner refuses the production name, then listens on a QA name.
	st << [=](std::function<void()> next) {
		QString err;
		const bool refused = !owner->listen(music::SpindleControl::productionPipeName(), &err);
		check(QStringLiteral("test owner refuses production name"), refused);
		if (!check(QStringLiteral("test owner listens"), owner->listen(qaPipe, &err),
			   QJsonObject{{QStringLiteral("error"), err}}))
			return;
		owner->setStepMs(250);
		c->setPipeName(qaPipe);
		waitState(QStringLiteral("connected with lease (identity checked)"),
			  [c]() { return c->state() == State::Connected; }, 6000, next);
	};
	// 2. A second client is read-only.
	st << [=](std::function<void()> next) {
		auto *other = new music::SpindleControl(c);
		other->setPipeName(qaPipe);
		other->setWanted(viewer, true);
		waitFor([other]() { return other->state() == State::ReadOnly || other->state() == State::Connected; }, 6000,
			[=](bool) {
				const bool ro = other->state() == State::ReadOnly;
				const QString id = other->send(QStringLiteral("request.add"),
							       add(QStringLiteral("Should Not Arrive"), QString(), QStringLiteral("x")));
				awaitReply(other, id, 3000, [=](const ControlReply &r) {
					const bool ok = ro && r.result == QLatin1String("unavailable");
					other->setWanted(viewer, false);
					other->deleteLater();
					if (check(QStringLiteral("second client read-only (single lease)"), ok, replyJson(r)))
						next();
				});
			});
	};
	// 3. Request -> queue -> delivery -> confirmed.
	st << [=](std::function<void()> next) {
		expect(QStringLiteral("add accepted"), QStringLiteral("request.add"),
		       add(QStringLiteral("Harbour Lights"), QStringLiteral("The Paper Kites Test"), QStringLiteral("viewer_one")),
		       keyA, -1, QStringLiteral("accepted"), [=]() {
			       waitState(QStringLiteral("delivered and confirmed"),
					 [c]() { return stateOf(c, QStringLiteral("Harbour Lights")) == QLatin1String("in_player"); },
					 5000, next);
		       });
	};
	// 4. Delivery not confirmed -> uncertain -> re-check -> confirmed.
	st << [=](std::function<void()> next) {
		expect(QStringLiteral("add (will be unconfirmed)"), QStringLiteral("request.add"),
		       add(QStringLiteral("Night Drive [uncertain]"), QStringLiteral("Test Artist"), QStringLiteral("viewer_two")),
		       QString(), -1, QStringLiteral("accepted"), [=]() {
			       waitState(QStringLiteral("delivery reported uncertain"),
					 [c]() {
						 return stateOf(c, QStringLiteral("Night Drive [uncertain]")) ==
							QLatin1String("uncertain");
					 },
					 5000, [=]() {
						 expect(QStringLiteral("re-check accepted"), QStringLiteral("request.retry"),
							QJsonObject{{QStringLiteral("id"), idOf(QStringLiteral("Night Drive [uncertain]"))}},
							QString(), rev(), QStringLiteral("accepted"), [=]() {
								waitState(QStringLiteral("re-check confirmed"),
									  [c]() {
										  return stateOf(c, QStringLiteral("Night Drive")) ==
											 QLatin1String("in_player");
									  },
									  5000, next);
							});
					 });
		       });
	};
	// 5. Needs a look -> resolved as not delivered.
	st << [=](std::function<void()> next) {
		expect(QStringLiteral("add (needs a look)"), QStringLiteral("request.add"),
		       add(QStringLiteral("Late Signal [needs-look]"), QStringLiteral("Test Artist"), QStringLiteral("viewer_three")),
		       QString(), -1, QStringLiteral("accepted"), [=]() {
			       waitState(QStringLiteral("needs a look"),
					 [c]() {
						 return stateOf(c, QStringLiteral("Late Signal [needs-look]")) ==
							QLatin1String("needs_look");
					 },
					 5000, [=]() {
						 expect(QStringLiteral("resolved as not delivered"), QStringLiteral("request.resolve"),
							QJsonObject{{QStringLiteral("id"), idOf(QStringLiteral("Late Signal [needs-look]"))},
								    {QStringLiteral("outcome"), QStringLiteral("not_delivered")}},
							QString(), rev(), QStringLiteral("accepted"), next);
					 });
		       });
	};
	// 6. Duplicates: the same idempotency key is answered, not repeated; the
	// same song under a new key is rejected.
	st << [=](std::function<void()> next) {
		const int before = c->snapshot().activeCount();
		const int handled = owner->handledChanges();
		expect(QStringLiteral("repeat of same key answered once"), QStringLiteral("request.add"),
		       add(QStringLiteral("Harbour Lights"), QStringLiteral("The Paper Kites Test"), QStringLiteral("viewer_one")),
		       keyA, -1, QStringLiteral("accepted"),
		       [=]() {
			       expect(QStringLiteral("same song under new key rejected"), QStringLiteral("request.add"),
				      add(QStringLiteral("Harbour Lights"), QStringLiteral("The Paper Kites Test"),
					  QStringLiteral("viewer_four")),
				      QString(), -1, QStringLiteral("rejected"), next);
		       },
		       [=](const ControlReply &r) {
			       return r.duplicate && c->snapshot().activeCount() == before &&
				      owner->handledChanges() == handled;
		       });
	};
	// 7. Stale revision -> conflict, nothing changed.
	st << [=](std::function<void()> next) {
		expect(QStringLiteral("add held request"), QStringLiteral("request.add"),
		       add(QStringLiteral("Held Tune [hold]"), QStringLiteral("Test Artist"), QStringLiteral("viewer_five")),
		       QString(), -1, QStringLiteral("accepted"), [=]() {
			       waitFor([idOf]() { return !idOf(QStringLiteral("Held Tune [hold]")).isEmpty(); }, 2000, [=](bool) {
				       expect(QStringLiteral("stale revision is a conflict"), QStringLiteral("request.cancel"),
					      QJsonObject{{QStringLiteral("id"), idOf(QStringLiteral("Held Tune [hold]"))}}, QString(),
					      rev() - 1, QStringLiteral("conflict"), [=]() {
						      check(QStringLiteral("conflict left it queued"),
							    stateOf(c, QStringLiteral("Held Tune [hold]")) == QLatin1String("queued"));
						      next();
					      });
			       });
		       });
	};
	// 8. Cancel (before delivery) and remove (after delivery needs acknowledgement).
	st << [=](std::function<void()> next) {
		expect(QStringLiteral("cancel queued request"), QStringLiteral("request.cancel"),
		       QJsonObject{{QStringLiteral("id"), idOf(QStringLiteral("Held Tune [hold]"))}}, QString(), rev(),
		       QStringLiteral("accepted"), [=]() {
			       const QString delivered = idOf(QStringLiteral("Harbour Lights"));
			       expect(QStringLiteral("remove delivered without acknowledgement refused"),
				      QStringLiteral("request.remove"), QJsonObject{{QStringLiteral("id"), delivered}}, QString(),
				      rev(), QStringLiteral("rejected"), [=]() {
					      expect(QStringLiteral("remove delivered with acknowledgement"),
						     QStringLiteral("request.remove"),
						     QJsonObject{{QStringLiteral("id"), delivered},
								 {QStringLiteral("acknowledgePlayer"), true}},
						     QString(), rev(), QStringLiteral("accepted"), next);
				      });
		       });
	};
	// 9. Requests off, limits, explicit policy.
	st << [=](std::function<void()> next) {
		expect(QStringLiteral("requests off"), QStringLiteral("requests.setEnabled"),
		       QJsonObject{{QStringLiteral("enabled"), false}}, QString(), -1, QStringLiteral("accepted"), [=]() {
			       expect(QStringLiteral("add refused while requests are off"), QStringLiteral("request.add"),
				      add(QStringLiteral("Quiet Hours"), QStringLiteral("Test Artist"), QStringLiteral("viewer_six")),
				      QString(), -1, QStringLiteral("rejected"), [=]() {
					      expect(QStringLiteral("requests on"), QStringLiteral("requests.setEnabled"),
						     QJsonObject{{QStringLiteral("enabled"), true}}, QString(), -1,
						     QStringLiteral("accepted"), next);
				      });
		       });
	};
	st << [=](std::function<void()> next) {
		expect(QStringLiteral("limit 1 per viewer"), QStringLiteral("limits.set"),
		       QJsonObject{{QStringLiteral("perUser"), 1}, {QStringLiteral("queueMax"), 25}}, QString(), -1,
		       QStringLiteral("accepted"), [=]() {
			       expect(QStringLiteral("second song for the same viewer refused"), QStringLiteral("request.add"),
				      add(QStringLiteral("Second Wish"), QStringLiteral("Test Artist"), QStringLiteral("viewer_two")),
				      QString(), -1, QStringLiteral("rejected"), [=]() {
					      expect(QStringLiteral("block explicit"), QStringLiteral("content.setPolicy"),
						     QJsonObject{{QStringLiteral("policy"), QStringLiteral("block")}}, QString(), -1,
						     QStringLiteral("accepted"), [=]() {
							     QJsonObject e = add(QStringLiteral("Loud Words"), QStringLiteral("Test Artist"),
										 QStringLiteral("viewer_seven"));
							     e[QStringLiteral("explicit")] = true;
							     expect(QStringLiteral("explicit song refused"), QStringLiteral("request.add"), e,
								    QString(), -1, QStringLiteral("rejected"), [=]() {
									    expect(QStringLiteral("limits and policy reset"),
										   QStringLiteral("limits.set"),
										   QJsonObject{{QStringLiteral("perUser"), 3},
											       {QStringLiteral("queueMax"), 25}},
										   QString(), -1, QStringLiteral("accepted"), [=]() {
											   c->send(QStringLiteral("content.setPolicy"),
												   QJsonObject{{QStringLiteral("policy"),
														QStringLiteral("allow")}});
											   next();
										   });
								    });
						     });
				      });
		       });
	};
	// 10. No answer -> uncertain; the same key sent again is safe.
	st << [=](std::function<void()> next) {
		owner->setSilent(true);
		const QString id = c->send(QStringLiteral("request.add"),
					   add(QStringLiteral("Slow Reply"), QStringLiteral("Test Artist"), QStringLiteral("viewer_eight")),
					   keySilent);
		// request.add waits 15 s for the owner before it reports uncertain
		// (kAddReplyTimeoutMs in SpindleControl.cpp), so wait longer than that.
		awaitReply(c, id, 20000, [=](const ControlReply &r) {
			owner->setSilent(false);
			if (!check(QStringLiteral("no answer reported uncertain"), r.result == QLatin1String("uncertain"),
				   replyJson(r)))
				return;
			expect(QStringLiteral("retry with same key does not add twice"), QStringLiteral("request.add"),
			       add(QStringLiteral("Slow Reply"), QStringLiteral("Test Artist"), QStringLiteral("viewer_eight")),
			       keySilent, -1, QStringLiteral("accepted"), next,
			       [](const ControlReply &rr) { return rr.duplicate; });
		});
	};
	// 11. Reconnect after a dropped connection (same owner).
	st << [=](std::function<void()> next) {
		const QString epoch = c->sessionEpoch();
		owner->dropClients();
		waitState(QStringLiteral("reconnected after drop"),
			  [c, epoch]() { return c->state() == State::Connected && c->sessionEpoch() == epoch; }, 8000, [=]() {
				  check(QStringLiteral("drop is not a restart"), c->restartsSeen() == 0);
				  next();
			  });
	};
	// 11b. "unavailable" is asked again less and less often, and the client
	// connects once the owner takes requests again (MUS-3). Asked every 2 s
	// (the bug), 10 s holds five or six opens; with the back-off (2, 4, 8 s)
	// at most three.
	st << [=](std::function<void()> next) {
		const QString epoch = c->sessionEpoch();
		owner->setOpenUnavailable(true);
		const int opensBefore = owner->opensAnswered();
		owner->dropClients();
		after(10000, [=]() {
			const int opens = owner->opensAnswered() - opensBefore;
			const bool unavailable = c->state() == State::Unavailable || c->state() == State::Connecting;
			check(QStringLiteral("unavailable is retried with back-off"), opens >= 1 && opens <= 3 && unavailable,
			      QJsonObject{{QStringLiteral("opensIn10s"), opens},
					  {QStringLiteral("state"), c->stateText()}});
			owner->setOpenUnavailable(false);
			c->reconnectNow();
			waitState(QStringLiteral("connected once the owner takes requests"),
				  [c, epoch]() { return c->state() == State::Connected && c->sessionEpoch() == epoch; }, 8000,
				  [=]() { next(); });
		});
	};
	// 12. A change in flight when the owner restarts is uncertain; after the
	// restart the queue is read again under the new epoch.
	st << [=](std::function<void()> next) {
		const int before = c->snapshot().activeCount();
		owner->setSilent(true);
		const QString id = c->send(QStringLiteral("request.markPlayed"),
					   QJsonObject{{QStringLiteral("id"), idOf(QStringLiteral("Night Drive"))}});
		QTimer::singleShot(300, c, [owner]() {
			owner->setSilent(false);
			owner->restart();
		});
		awaitReply(c, id, 9000, [=](const ControlReply &r) {
			check(QStringLiteral("in-flight change uncertain on restart"), r.result == QLatin1String("uncertain"),
			      replyJson(r));
			if (chain->stopped)
				return;
			waitState(QStringLiteral("owner restart detected"),
				  [c]() { return c->state() == State::Connected && c->restartsSeen() == 1; }, 10000, [=]() {
					  check(QStringLiteral("queue preserved across restart"),
						c->snapshot().activeCount() >= before - 1,
						QJsonObject{{QStringLiteral("active"), c->snapshot().activeCount()}});
					  next();
				  });
		});
	};
	// 13. Populate a readable queue and capture the Music page.
	st << [=](std::function<void()> next) {
		const QStringList titles{QStringLiteral("Paper Lanterns [hold]"), QStringLiteral("Glass Harbour [hold]"),
					 QStringLiteral("Midnight Ferry")};
		for (int i = 0; i < titles.size(); ++i)
			c->send(QStringLiteral("request.add"),
				add(titles.at(i), QStringLiteral("Test Artist %1").arg(i + 1),
				    QStringLiteral("viewer_%1").arg(QChar('a' + i))));
		m_window->showMaximized();
		const music::NowPlaying fixture = fixtureTrack();
		m_window->nowPlaying()->setFixture(&fixture);
		m_window->showPage(QStringLiteral("music"));
		after(2500, [=]() {
			QJsonObject d;
			d[QStringLiteral("screenshot")] = shot(m_window, QStringLiteral("music-control"));
			holdFixtureMedia();
			results->append(d);
			next();
		});
	};
	chain->finished = [=]() {
		QJsonObject d{{QStringLiteral("checks"), *results},
			      {QStringLiteral("ownerChanges"), owner->handledChanges()},
			      {QStringLiteral("duplicatesAnswered"), owner->duplicatesAnswered()},
			      {QStringLiteral("pipe"), QStringLiteral("QA name (not production)")}};
		int passed = 0;
		for (const QJsonValue &v : *results)
			passed += v.toObject().value(QStringLiteral("ok")).toBool() ? 1 : 0;
		m_window->showPage(QStringLiteral("broadcast"));
		cleanup();
		if (!fallbackNote->isEmpty()) {
			d[QStringLiteral("productionFallback")] = *fallbackNote;
			report(QStringLiteral("skip"),
			       QStringLiteral("Spindle control v1: %1 checks passed against the test owner, but the "
					      "production-pipe fallback was not checked: %2")
				       .arg(QString::number(passed), *fallbackNote),
			       d);
			return;
		}
		pass(QStringLiteral("Spindle control v1: %1 checks passed against the test owner").arg(passed), d);
	};
	chain->run();
}


// Tonearm overlay controls and isolated audition. Every look uses Tonearm's
// invented sample tracks (no real player is eligible), static artwork only
// (no network lookups), and nothing reaches the program until it is
// applied. Evidence: a 40-look contact sheet with measured sizes and
// transparency, Arcade variants, Frequency driven by a test tone, the
// hide/show lifecycle, the apply boundary, preview frames and a short
// recording of the program with the overlay in it.
void QaRunner::stepTonearm()
{
	BroadcastEngine *e = m_studio->engine();
	m_watchdog.start(300000);
	MusicPage *mp = m_window->musicPage();
	TonearmPanel *panel = mp ? mp->tonearm() : nullptr;
	if (!panel || !panel->available()) {
		fail(QStringLiteral("Tonearm is not loaded in this build (plugin missing); nothing to test."));
		return;
	}
	const QString dir = QDir(m_out).filePath(QStringLiteral("tonearm"));
	QDir().mkpath(dir);
	QDir().mkpath(QDir(dir).filePath(QStringLiteral("preview")));
	auto results = std::make_shared<QJsonObject>();
	auto matrix = std::make_shared<QJsonArray>();
	auto thumbs = std::make_shared<QVector<QPair<QString, QImage>>>();
	auto chain = std::make_shared<Chain>();
	auto failed = std::make_shared<QStringList>();
	QString err;

	// A fixture scene for the tone (Frequency) and, later, the overlay.
	const QString mediaDir = QDir(m_out).filePath(QStringLiteral("media"));
	const QString previous = e->currentSceneUuid();
	const QString scene = e->createScene(QStringLiteral("Tonearm (fixture)"), &err);
	e->addSource(scene, QStringLiteral("spindle_test_pattern"), QStringLiteral("Backdrop (test pattern)"), QString(), &err);
	const QString tonePath = testmedia::ensureSteadyTone(mediaDir, 220, &err);
	QJsonObject toneSettings{{QStringLiteral("local_file"), QDir::toNativeSeparators(tonePath)},
				 {QStringLiteral("is_local_file"), true},
				 {QStringLiteral("looping"), true},
				 {QStringLiteral("restart_on_activate"), true}};
	e->addSource(scene, QStringLiteral("ffmpeg_source"), QStringLiteral("Tone (fixture)"),
		     QString::fromUtf8(QJsonDocument(toneSettings).toJson(QJsonDocument::Compact)), &err);
	const SceneItemInfo tone = itemNamed(e, scene, QStringLiteral("Tone (fixture)"));
	e->setMonitoring(tone.sourceUuid, false, nullptr);
	e->setCurrentScene(scene);

	auto grab = [this, panel]() { return panel->auditionWidget() ? nativeGrab(panel->auditionWidget()) : QImage(); };
	auto reveal = [panel]() {
		QWidget *w = panel->auditionWidget();
		for (QWidget *p = w ? w->parentWidget() : nullptr; p; p = p->parentWidget())
			if (auto *area = qobject_cast<QScrollArea *>(p)) {
				area->ensureWidgetVisible(w, 0, 24);
				break;
			}
	};
	auto &st = chain->stages;

	// 0. Open the Music page with a deterministic audition.
	st << [=](std::function<void()> next) {
		m_window->showMaximized();
		const music::NowPlaying fixture = fixtureTrack();
		m_window->nowPlaying()->setFixture(&fixture);
		m_window->showPage(QStringLiteral("music"));
		mp->showTab(QStringLiteral("tonearm"));
		panel->setDeterministicAudition(true);
		waitFor([panel]() { return panel->audition() && panel->auditionWidget(); }, 6000, [=](bool ok) {
			if (!ok) {
				failed->append(QStringLiteral("audition not created"));
				chain->stopped = true;
				fail(QStringLiteral("The Tonearm audition did not start."));
				return;
			}
			reveal();
			after(1500, next);
		});
	};
	// 1. Every preset x every layout the loaded Tonearm offers (ten x four in 0.4.2).
	const QStringList presets = panel->presetIds();
	const QStringList layouts = panel->layoutIds();
	{
		// The panel's lists come from the plugin; how they compare with 0.4.2's.
		QJsonObject inv;
		inv[QStringLiteral("fromPlugin")] = panel->inventoryFromPlugin();
		inv[QStringLiteral("presets")] = QJsonArray::fromStringList(presets);
		inv[QStringLiteral("layouts")] = QJsonArray::fromStringList(layouts);
		QStringList labels;
		for (const engine::PropertyChoice &c : panel->presets())
			labels << c.label;
		inv[QStringLiteral("presetLabels")] = QJsonArray::fromStringList(labels);
		QStringList added, missing;
		for (const QString &p : presets)
			if (!TonearmPanel::knownPresetIds().contains(p))
				added << p;
		for (const QString &p : TonearmPanel::knownPresetIds())
			if (!presets.contains(p))
				missing << p;
		for (const QString &l : layouts)
			if (!TonearmPanel::knownLayoutIds().contains(l))
				added << QStringLiteral("layout:") + l;
		for (const QString &l : TonearmPanel::knownLayoutIds())
			if (!layouts.contains(l))
				missing << QStringLiteral("layout:") + l;
		inv[QStringLiteral("newSince042")] = QJsonArray::fromStringList(added);
		inv[QStringLiteral("goneSince042")] = QJsonArray::fromStringList(missing);
		(*results)[QStringLiteral("inventory")] = inv;
		if (!panel->inventoryFromPlugin())
			failed->append(QStringLiteral("preset/layout lists not read from the plugin"));
	}
	auto started = std::make_shared<QElapsedTimer>();
	started->start();
	for (const QString &preset : presets)
		for (const QString &layout : layouts)
			st << [=](std::function<void()> next) {
				panel->change(QJsonObject{{QStringLiteral("preset"), preset}, {QStringLiteral("layout"), layout}});
				after(1300, [=]() {
					reveal();
					const QSize size = panel->audition() ? panel->audition()->sourceSize() : QSize();
					// 0.4.2's table; a preset or layout it did not have is sized by
					// Tonearm alone, and any size it gives is taken.
					const QSize known = TonearmPanel::defaultSize(preset, layout);
					const QSize want = known.isValid() ? known : size;
					const QImage img = grab();
					const QString name = QStringLiteral("matrix-%1-%2.png").arg(preset, layout);
					img.save(QDir(dir).filePath(name));
					const double share = checkerShare(img, panel->auditionWidget()->devicePixelRatioF(), size);
					const bool sizeOk = size.isValid() && size == want;
					if (!sizeOk)
						failed->append(QStringLiteral("%1/%2 size %3x%4, expected %5x%6")
								       .arg(preset, layout)
								       .arg(size.width())
								       .arg(size.height())
								       .arg(want.width())
								       .arg(want.height()));
					matrix->append(QJsonObject{{QStringLiteral("preset"), preset},
								   {QStringLiteral("layout"), layout},
								   {QStringLiteral("size"), QStringLiteral("%1x%2").arg(size.width()).arg(size.height())},
								   {QStringLiteral("expected"), known.isValid() ? QStringLiteral("%1x%2").arg(want.width()).arg(want.height())
															: QStringLiteral("set by Tonearm (new since 0.4.2)")},
								   {QStringLiteral("sizeOk"), sizeOk},
								   {QStringLiteral("transparentShare"), share},
								   {QStringLiteral("seconds"), started->elapsed() / 1000.0},
								   {QStringLiteral("frame"), name}});
					thumbs->append({QStringLiteral("%1 · %2").arg(preset, layout), img});
					next();
				});
			};
	// 2. Contact sheet and a Music page screenshot.
	st << [=](std::function<void()> next) {
		const int cols = layouts.size();
		const int cellW = 300;
		int cellH = 0;
		for (const auto &t : *thumbs)
			if (!t.second.isNull())
				cellH = std::max(cellH, int(t.second.height() * double(cellW) / t.second.width()));
		cellH += 22;
		const int rows = (thumbs->size() + cols - 1) / cols;
		QImage sheet(cols * cellW + (cols + 1) * 8, rows * cellH + (rows + 1) * 8, QImage::Format_RGB32);
		sheet.fill(QColor(0x10, 0x11, 0x17));
		QPainter p(&sheet);
		p.setRenderHint(QPainter::SmoothPixmapTransform);
		p.setPen(QColor(0xB8, 0xB5, 0xC4));
		for (int i = 0; i < thumbs->size(); ++i) {
			const int x = 8 + (i % cols) * (cellW + 8), y = 8 + (i / cols) * (cellH + 8);
			const QImage &img = thumbs->at(i).second;
			if (!img.isNull())
				p.drawImage(QRect(x, y, cellW, cellH - 22), img.scaled(cellW, cellH - 22, Qt::KeepAspectRatio,
											Qt::SmoothTransformation));
			p.drawText(QRect(x, y + cellH - 20, cellW, 20), Qt::AlignLeft | Qt::AlignVCenter, thumbs->at(i).first);
		}
		p.end();
		const QString sheetPath = QDir(m_out).filePath(m_tag + QStringLiteral("-tonearm-matrix.png"));
		sheet.save(sheetPath);
		(*results)[QStringLiteral("contactSheet")] = QFileInfo(sheetPath).fileName();
		panel->change(QJsonObject{{QStringLiteral("preset"), QStringLiteral("glass")},
					  {QStringLiteral("layout"), layouts.value(0)}});
		after(1300, [=]() {
			// Tonearm card at the top of the view, so the queue (which may
			// show the owner's real Spindle history) is out of the picture.
			if (auto *area = qobject_cast<QScrollArea *>(mp)) {
				QWidget *card = panel->parentWidget() ? panel->parentWidget() : panel;
				area->verticalScrollBar()->setValue(card->mapTo(area->widget(), QPoint(0, 0)).y() - 8);
			}
			after(600, [=]() {
			(*results)[QStringLiteral("musicScreenshot")] = shot(m_window, QStringLiteral("music-tonearm"));
			reveal();
			next();
			});
		});
	};
	// 3. Arcade variants.
	const QList<QJsonObject> arcade{
		{{QStringLiteral("arcade_theme"), QStringLiteral("scarlet")}, {QStringLiteral("arcade_art"), QStringLiteral("pixelated")}, {QStringLiteral("arcade_detail"), QStringLiteral("chunky")}},
		{{QStringLiteral("arcade_theme"), QStringLiteral("album")}, {QStringLiteral("arcade_art"), QStringLiteral("palette")}, {QStringLiteral("arcade_dither"), true}, {QStringLiteral("arcade_detail"), QStringLiteral("fine")}},
		{{QStringLiteral("arcade_theme"), QStringLiteral("scarlet")}, {QStringLiteral("arcade_art"), QStringLiteral("original")}, {QStringLiteral("arcade_cadence"), QStringLiteral("12fps")}}};
	auto arcadeOut = std::make_shared<QJsonArray>();
	for (int i = 0; i < arcade.size(); ++i)
		st << [=](std::function<void()> next) {
			QJsonObject patch = arcade.at(i);
			patch[QStringLiteral("preset")] = QStringLiteral("arcade");
			patch[QStringLiteral("layout")] = layouts.value(0);
			panel->change(patch);
			after(1500, [=]() {
				const QImage img = grab();
				const QString name = QStringLiteral("arcade-%1.png").arg(i + 1);
				img.save(QDir(dir).filePath(name));
				QJsonObject o = arcade.at(i);
				o[QStringLiteral("frame")] = name;
				o[QStringLiteral("captured")] = !img.isNull();
				arcadeOut->append(o);
				next();
			});
		};
	// 4. Frequency follows a test tone: frames differ while the tone plays.
	st << [=](std::function<void()> next) {
		panel->change(QJsonObject{{QStringLiteral("preset"), QStringLiteral("frequency")},
					  {QStringLiteral("layout"), layouts.value(0)},
					  {QStringLiteral("freq_source"), tone.sourceUuid},
					  {QStringLiteral("freq_source_name"), QStringLiteral("Tone (fixture)")}});
		after(1800, [=]() {
			const QImage a = grab();
			after(450, [=]() {
				const QImage b = grab();
				a.save(QDir(dir).filePath(QStringLiteral("frequency-1.png")));
				b.save(QDir(dir).filePath(QStringLiteral("frequency-2.png")));
				const double delta = frameDelta(a, b);
				(*results)[QStringLiteral("frequency")] =
					QJsonObject{{QStringLiteral("source"), QStringLiteral("Tone (fixture), 220 Hz")},
						    {QStringLiteral("frameDelta"), delta},
						    {QStringLiteral("note"),
						     QStringLiteral("Frames 450 ms apart; a non-zero delta shows the bars are "
								    "animating. Bar heights for a steady tone are near-constant, "
								    "so this proves rendering and the audio tap, not band accuracy.")}};
				next();
			});
		});
	};
	// 5. Hidden lifecycle: the audition exists only while the page is shown.
	st << [=](std::function<void()> next) {
		panel->setActive(false);
		const bool gone = !panel->audition() && !panel->auditionWidget();
		panel->setActive(true);
		waitFor([panel]() { return panel->audition() && panel->auditionWidget(); }, 5000, [=](bool back) {
			(*results)[QStringLiteral("lifecycle")] =
				QJsonObject{{QStringLiteral("releasedWhenHidden"), gone}, {QStringLiteral("recreatedWhenShown"), back}};
			if (!gone || !back)
				failed->append(QStringLiteral("hide/show lifecycle"));
			panel->setDeterministicAudition(true);
			after(800, next);
		});
	};
	// 6. Apply boundary: add to the fixture scene, then change the look and
	// check the program keeps the old one until Apply.
	auto overlay = std::make_shared<QString>();
	st << [=](std::function<void()> next) {
		panel->change(QJsonObject{{QStringLiteral("preset"), QStringLiteral("glass")},
					  {QStringLiteral("layout"), layouts.value(0)}});
		after(900, [=]() {
			QString addErr;
			*overlay = panel->addToScene(&addErr);
			if (overlay->isEmpty()) {
				failed->append(QStringLiteral("add to scene: ") + addErr);
				next();
				return;
			}
			// The program copy shows the sample too, so no real music appears in evidence.
			QJsonObject det{{QStringLiteral("sample_when_idle"), true},
					{QStringLiteral("source_mode"), QStringLiteral("only")},
					{QStringLiteral("source_list"),
					 QJsonArray{QJsonObject{{QStringLiteral("value"), QStringLiteral("spindle-studio-qa-no-player")}}}},
					{QStringLiteral("artwork_mode"), QStringLiteral("static")}};
			e->updateSourceSettings(*overlay, QString::fromUtf8(QJsonDocument(det).toJson(QJsonDocument::Compact)),
						&addErr);
			panel->discard();
			after(900, next);
		});
	};
	st << [=](std::function<void()> next) {
		auto livePreset = [e, overlay]() {
			return QJsonDocument::fromJson(e->sourceSettingsJson(*overlay).toUtf8())
				.object()
				.value(QStringLiteral("preset"))
				.toString();
		};
		const bool inScene = !itemNamed(e, scene, QStringLiteral("Now Playing")).sourceUuid.isEmpty() ||
				     [&]() {
					     for (const SceneItemInfo &i : e->sceneItems(scene))
						     if (i.sourceUuid == *overlay)
							     return true;
					     return false;
				     }();
		const QString before = livePreset();
		panel->change(QJsonObject{{QStringLiteral("preset"), QStringLiteral("neon")}});
		after(900, [=]() {
			const bool pendingShown = panel->pending();
			const QString during = livePreset();
			QString applyErr;
			const bool applied = panel->applyToLive(&applyErr);
			after(900, [=]() {
				const QString afterApply = livePreset();
				const QJsonObject live = QJsonDocument::fromJson(e->sourceSettingsJson(*overlay).toUtf8()).object();
				const bool keptSample = live.value(QStringLiteral("sample_when_idle")).toBool() &&
							live.value(QStringLiteral("source_mode")).toString() == QLatin1String("only");
				const bool ok = inScene && before == QLatin1String("glass") && pendingShown &&
						during == QLatin1String("glass") && applied && afterApply == QLatin1String("neon") &&
						!panel->pending() && keptSample;
				(*results)[QStringLiteral("applyBoundary")] =
					QJsonObject{{QStringLiteral("overlayInProgramScene"), inScene},
						    {QStringLiteral("liveBefore"), before},
						    {QStringLiteral("pendingShownAfterChange"), pendingShown},
						    {QStringLiteral("liveWhilePending"), during},
						    {QStringLiteral("applied"), applied},
						    {QStringLiteral("applyError"), applyErr},
						    {QStringLiteral("liveAfterApply"), afterApply},
						    {QStringLiteral("liveKeptItsOwnSourceSettings"), keptSample},
						    {QStringLiteral("ok"), ok}};
				if (!ok)
					failed->append(QStringLiteral("apply boundary"));
				next();
			});
		});
	};
	// 7. Preview frames from the audition (2 s at 10 fps).
	st << [=](std::function<void()> next) {
		reveal();
		auto n = std::make_shared<int>(0);
		auto tick = std::make_shared<std::function<void()>>();
		*tick = [=]() {
			grab().save(QDir(dir).filePath(QStringLiteral("preview/frame-%1.png").arg(*n, 3, 10, QLatin1Char('0'))));
			if (++*n < 20) {
				after(100, *tick);
			} else {
				(*results)[QStringLiteral("previewFrames")] = *n;
				*tick = nullptr;
				next();
			}
		};
		(*tick)();
	};
	// 8. Short output capture: record the program (fixture scene + overlay).
	st << [=](std::function<void()> next) {
		m_window->showPage(QStringLiteral("broadcast"));
		after(1200, [=]() {
			(*results)[QStringLiteral("programScreenshot")] = shot(m_window, QStringLiteral("tonearm-program"));
			OutputBar *bar = m_window->broadcastPage()->outputBar();
			bar->toggleRecording();
			after(4500, [=]() {
				const OutputStatus active = e->recordingStatus();
				bar->toggleRecording();
				waitFor([e]() { return e->recordingStatus().phase == OutputPhase::Inactive ||
						       e->recordingStatus().phase == OutputPhase::Failed; },
					30000, [=](bool) {
						const OutputStatus done = e->recordingStatus();
						const QFileInfo fi(done.path);
						const bool ok = active.phase == OutputPhase::Active &&
								done.phase == OutputPhase::Inactive && fi.exists() && fi.size() > 0;
						(*results)[QStringLiteral("outputCapture")] =
							QJsonObject{{QStringLiteral("file"), fi.fileName()},
								    {QStringLiteral("bytes"), fi.exists() ? fi.size() : -1},
								    {QStringLiteral("totalFrames"), int(active.totalFrames)},
								    {QStringLiteral("droppedFrames"), int(active.droppedFrames)},
								    {QStringLiteral("ok"), ok}};
						if (ok)
							QFile::copy(done.path, QDir(dir).filePath(QStringLiteral("tonearm-output.") + fi.suffix()));
						else
							failed->append(QStringLiteral("output capture: ") + done.lastError);
						next();
					});
			});
		});
	};
	chain->finished = [=]() {
		holdFixtureMedia();
		panel->setDeterministicAudition(false);
		e->setCurrentScene(previous);
		QJsonObject d = *results;
		d[QStringLiteral("matrix")] = *matrix;
		d[QStringLiteral("arcade")] = *arcadeOut;
		int sized = 0, transparent = 0;
		for (const QJsonValue &v : *matrix) {
			sized += v.toObject().value(QStringLiteral("sizeOk")).toBool() ? 1 : 0;
			transparent += v.toObject().value(QStringLiteral("transparentShare")).toDouble() > 0.002 ? 1 : 0;
		}
		d[QStringLiteral("looksWithExpectedSize")] = sized;
		d[QStringLiteral("looksShowingTransparency")] = transparent;
		d[QStringLiteral("problems")] = QJsonArray::fromStringList(*failed);
		d[QStringLiteral("network")] = QStringLiteral("artwork_mode static and sample tracks only; no lookups");
		QJsonDocument doc(d);
		QFile f(QDir(dir).filePath(QStringLiteral("tonearm-results.json")));
		if (f.open(QIODevice::WriteOnly))
			f.write(doc.toJson());
		const QString summary = QStringLiteral("Tonearm: %1/%2 looks at the expected size, %3 show transparency, "
						       "apply boundary %4, output capture %5")
						.arg(sized)
						.arg(matrix->size())
						.arg(transparent)
						.arg(d.value(QStringLiteral("applyBoundary")).toObject().value(QStringLiteral("ok")).toBool()
							     ? QStringLiteral("held")
							     : QStringLiteral("FAILED"))
						.arg(d.value(QStringLiteral("outputCapture")).toObject().value(QStringLiteral("ok")).toBool()
							     ? QStringLiteral("recorded")
							     : QStringLiteral("FAILED"));
		failed->isEmpty() ? pass(summary, d) : fail(summary + QStringLiteral(" — ") + failed->join(QStringLiteral("; ")), d);
	};
	chain->run();
}


// Screenshots of the remaining workspaces in the design system: Settings
// (Stream, Output, Video), Assets, Activity and a planned (later-stage) page.
// Nothing is changed or saved.
void QaRunner::stepPages()
{
	m_watchdog.start(60000);
	struct Page {
		QString page;
		QString section;
		QString name;
	};
	const QVector<Page> pages{{QStringLiteral("settings"), QStringLiteral("stream"), QStringLiteral("settings-stream")},
				  {QStringLiteral("settings"), QStringLiteral("output"), QStringLiteral("settings-output")},
				  {QStringLiteral("settings"), QStringLiteral("video"), QStringLiteral("settings-video")},
				  {QStringLiteral("settings"), QStringLiteral("connections"), QStringLiteral("settings-connections")},
				  {QStringLiteral("broadcast"), QString(), QStringLiteral("page-broadcast")},
				  {QStringLiteral("scenes"), QString(), QStringLiteral("page-scenes")},
				  {QStringLiteral("audio"), QString(), QStringLiteral("page-audio")},
				  {QStringLiteral("assets"), QString(), QStringLiteral("assets")},
				  {QStringLiteral("chat"), QString(), QStringLiteral("page-chat")},
				  {QStringLiteral("alerts"), QString(), QStringLiteral("page-alerts")},
				  {QStringLiteral("activity"), QString(), QStringLiteral("activity")},
				  {QStringLiteral("music"), QString(), QStringLiteral("page-music")},
				  {QStringLiteral("automation"), QString(), QStringLiteral("page-automation")},
				  {QStringLiteral("insights"), QString(), QStringLiteral("page-insights")}};
	// Every workspace in the sidebar is a real page (there is no placeholder page type any more).
	QStringList placeholders;
	for (const ui::NavEntry &e : ui::Sidebar::entries())
		if (!m_window->page(e.key))
			placeholders << e.key;
	m_window->showMaximized();
	auto chain = std::make_shared<Chain>();
	auto shots = std::make_shared<QJsonObject>();
	for (const Page &p : pages)
		chain->stages << [=](std::function<void()> next) {
			m_window->showPage(p.page);
			if (!p.section.isEmpty())
				m_window->settingsPage()->showSection(p.section);
			// The QA recording folder lives under the user's profile; the
			// screenshot shows a stand-in path, and the form is reloaded after.
			const bool mask = p.section == QLatin1String("output");
			if (mask)
				m_window->settingsPage()->recordingFolder()->setText(QStringLiteral("D:\\Recordings"));
			after(1200, [=]() {
				(*shots)[p.name] = shot(m_window, p.name);
				if (mask)
					m_window->settingsPage()->loadFromProfile();
				next();
			});
		};
	chain->finished = [=]() {
		m_window->showPage(QStringLiteral("broadcast"));
		QJsonObject d = *shots;
		d[QStringLiteral("placeholders")] = QJsonArray::fromStringList(placeholders);
		placeholders.isEmpty()
			? pass(QStringLiteral("Captured %1 pages; no placeholder pages").arg(shots->size()), d)
			: fail(QStringLiteral("Placeholder pages remain: %1").arg(placeholders.join(QStringLiteral(", "))), d);
	};
	chain->run();
}

// Overload diagnostics against injected counters: no engine, no outputs.
// Each scenario feeds one sample per simulated second into a fresh analyzer
// with the production tuning and checks which causes it names.
void QaRunner::stepOverload()
{
	struct Rates {
		uint32_t frames = 1000; // per second, render and encode
		uint32_t lagged = 0;
		uint32_t skipped = 0;
		uint32_t streamDropped = 0;
		uint32_t recordDropped = 0;
		bool live = false;
		bool reconnecting = false;
		bool recording = false;
		uint64_t diskFree = 0;
		int stalled = 0;
		double fps = 60.0;
	};
	struct Sim {
		OverloadAnalyzer a;
		HealthSample cur;
		QVector<OverloadEvent> events;
		Sim()
		{
			cur.targetFps = 60.0;
			cur.activeFps = 60.0;
			cur.captureSources = 2;
		}
		void run(int seconds, const Rates &r)
		{
			for (int i = 0; i < seconds; ++i) {
				cur.tMs += 1000;
				cur.activeFps = r.fps;
				cur.renderTotal += r.frames;
				cur.renderLagged += r.lagged;
				cur.encodeTotal += r.frames;
				cur.encodeSkipped += r.skipped;
				cur.streaming = r.live || r.reconnecting;
				cur.streamLive = r.live && !r.reconnecting;
				cur.reconnecting = r.reconnecting;
				cur.reconnectAttempts = r.reconnecting ? cur.reconnectAttempts + 1 : 0;
				if (cur.streamLive) {
					cur.streamTotal += r.frames;
					cur.streamDropped += r.streamDropped;
				}
				cur.recording = r.recording;
				if (r.recording) {
					cur.recordTotal += r.frames;
					cur.recordDropped += r.recordDropped;
				}
				cur.diskKnown = r.diskFree > 0;
				cur.diskFreeBytes = r.diskFree;
				cur.captureStalled = r.stalled;
				a.add(cur);
				events += a.takeEvents();
			}
		}
		QStringList active() const
		{
			QStringList ids;
			for (const OverloadIssue &i : a.active())
				ids << OverloadAnalyzer::causeId(i.cause);
			return ids;
		}
		OverloadSeverity severityOf(OverloadCause c) const
		{
			for (const OverloadIssue &i : a.active())
				if (i.cause == c)
					return i.severity;
			return OverloadSeverity::None;
		}
		int count(OverloadEvent::Kind k, bool announced) const
		{
			int n = 0;
			for (const OverloadEvent &e : events)
				n += e.kind == k && e.announce == announced;
			return n;
		}
	};

	QJsonArray checks;
	QStringList failed;
	auto check = [&](const QString &name, bool ok, const QStringList &activeNow) {
		checks.append(QJsonObject{{QStringLiteral("check"), name},
					  {QStringLiteral("ok"), ok},
					  {QStringLiteral("active"), QJsonArray::fromStringList(activeNow)}});
		if (!ok)
			failed << name;
	};
	const uint64_t GiB = 1024ull * 1024ull * 1024ull;
	Rates healthy;
	healthy.diskFree = 500 * GiB;

	{ // Healthy for a minute: nothing raised.
		Sim s;
		s.run(60, healthy);
		check(QStringLiteral("healthy: no findings"), s.active().isEmpty() && s.events.isEmpty(), s.active());
	}
	{ // Warm-up: render lag from the first second is held back.
		Sim s;
		Rates r = healthy;
		r.lagged = 100;
		s.run(4, r);
		const QStringList early = s.active();
		s.run(4, r);
		check(QStringLiteral("warm-up suppresses start-up lag"),
		      early.isEmpty() && s.active() == QStringList{QStringLiteral("render")}, s.active());
	}
	{ // Render: 10 % late, fps low; Unknown must not also fire.
		Sim s;
		s.run(10, healthy);
		Rates r = healthy;
		r.lagged = 100;
		r.fps = 50;
		s.run(6, r);
		check(QStringLiteral("render lag classified, critical, not unknown"),
		      s.active() == QStringList{QStringLiteral("render")} &&
			      s.severityOf(OverloadCause::Render) == OverloadSeverity::Critical,
		      s.active());
	}
	{ // Encode: 2 % skipped is a warning.
		Sim s;
		s.run(10, healthy);
		Rates r = healthy;
		r.skipped = 20;
		s.run(8, r);
		check(QStringLiteral("encode lag classified as warning"),
		      s.active() == QStringList{QStringLiteral("encode")} &&
			      s.severityOf(OverloadCause::Encode) == OverloadSeverity::Warning,
		      s.active());
	}
	{ // Network: drops ignored in the stream's warm-up, then named.
		Sim s;
		s.run(10, healthy);
		Rates r = healthy;
		r.live = true;
		r.streamDropped = 80;
		s.run(4, r);
		const QStringList early = s.active();
		s.run(6, r);
		check(QStringLiteral("network drops after stream warm-up only"),
		      early.isEmpty() && s.active() == QStringList{QStringLiteral("network")}, s.active());
	}
	{ // Reconnect: a one-sample blip is not raised; a real outage is, and not as network.
		Sim s;
		Rates live = healthy;
		live.live = true;
		s.run(15, live);
		Rates rc = live;
		rc.reconnecting = true;
		s.run(1, rc);
		s.run(3, live);
		const QStringList afterBlip = s.active();
		s.run(4, rc);
		check(QStringLiteral("reconnect: blip ignored, outage raised"),
		      afterBlip.isEmpty() && s.active() == QStringList{QStringLiteral("reconnect")} &&
			      s.severityOf(OverloadCause::Reconnect) == OverloadSeverity::Critical,
		      s.active());
	}
	{ // Disk: recording drops with a healthy encoder.
		Sim s;
		Rates r = healthy;
		r.recording = true;
		s.run(10, r);
		r.recordDropped = 20;
		s.run(6, r);
		check(QStringLiteral("slow disk classified"), s.active() == QStringList{QStringLiteral("disk")}, s.active());
	}
	{ // Recording drops while the encoder skips: blamed on the encoder, not the disk.
		Sim s;
		Rates r = healthy;
		r.recording = true;
		s.run(10, r);
		r.recordDropped = 20;
		r.skipped = 20;
		s.run(8, r);
		check(QStringLiteral("encoder bottleneck not blamed on disk"),
		      s.active() == QStringList{QStringLiteral("encode")}, s.active());
	}
	{ // Disk space: 5 GB free is a warning, 1 GB critical.
		Sim s;
		Rates r = healthy;
		r.recording = true;
		r.diskFree = 5 * GiB;
		s.run(10, r);
		const OverloadSeverity warn = s.severityOf(OverloadCause::DiskSpace);
		r.diskFree = 1 * GiB;
		s.run(2, r);
		check(QStringLiteral("disk space warning then critical"),
		      warn == OverloadSeverity::Warning &&
			      s.severityOf(OverloadCause::DiskSpace) == OverloadSeverity::Critical,
		      s.active());
	}
	{ // COR-1: an output-bound issue closes quietly when its output stops; stopping is not a recovery.
		Sim s;
		Rates r = healthy;
		r.recording = true;
		s.run(10, r);
		r.recordDropped = 20;
		s.run(6, r);
		const bool raised = s.active() == QStringList{QStringLiteral("disk")};
		s.run(1, healthy); // recording stopped
		check(QStringLiteral("stopped recording closes the disk issue without a recovery notice"),
		      raised && s.active().isEmpty() && s.count(OverloadEvent::Kind::Recovered, true) == 0 &&
			      s.count(OverloadEvent::Kind::Recovered, false) == 1,
		      s.active());
	}
	{ // Capture stall explains low fps; Unknown stays quiet.
		Sim s;
		s.run(10, healthy);
		Rates r = healthy;
		r.stalled = 1;
		r.fps = 40;
		s.run(6, r);
		check(QStringLiteral("capture stall classified, not unknown"),
		      s.active() == QStringList{QStringLiteral("capture")}, s.active());
	}
	{ // Low fps with every counter clean: unknown.
		Sim s;
		s.run(10, healthy);
		Rates r = healthy;
		r.fps = 40;
		s.run(4, r);
		check(QStringLiteral("unexplained low fps is unknown"), s.active() == QStringList{QStringLiteral("unknown")},
		      s.active());
	}
	{ // Hysteresis, recovery and cooldown on one cause.
		Sim s;
		s.run(10, healthy);
		Rates hot = healthy;
		hot.lagged = 30; // 3 %
		Rates warm = healthy;
		warm.lagged = 8; // 0.8 %: under "on", over "off"
		s.run(1, hot); // one hot second averages out over the window
		s.run(12, healthy);
		const bool spikeIgnored = s.active().isEmpty();
		s.run(6, hot);
		const bool raised = s.active() == QStringList{QStringLiteral("render")};
		s.run(15, warm);
		const bool held = s.active() == QStringList{QStringLiteral("render")};
		s.run(10, healthy); // window flushes, below "off"
		s.run(5, healthy);  // clearAfter evaluations
		const bool recovered = s.active().isEmpty() && s.count(OverloadEvent::Kind::Recovered, true) == 1;
		s.run(6, hot); // back within the 60 s cooldown
		const bool quietRepeat = s.active() == QStringList{QStringLiteral("render")} &&
					 s.count(OverloadEvent::Kind::Raised, true) == 1 &&
					 s.count(OverloadEvent::Kind::Raised, false) == 1;
		s.run(25, healthy);
		s.run(40, healthy);
		s.run(6, hot); // well past the cooldown
		const bool announcedAgain = s.count(OverloadEvent::Kind::Raised, true) == 2;
		QJsonObject h{{QStringLiteral("spikeIgnored"), spikeIgnored}, {QStringLiteral("raised"), raised},
			      {QStringLiteral("heldBetweenThresholds"), held}, {QStringLiteral("recovered"), recovered},
			      {QStringLiteral("cooldownQuiet"), quietRepeat}, {QStringLiteral("announcedAgain"), announcedAgain}};
		const bool ok = spikeIgnored && raised && held && recovered && quietRepeat && announcedAgain;
		checks.append(QJsonObject{{QStringLiteral("check"), QStringLiteral("hysteresis, recovery, cooldown")},
					  {QStringLiteral("ok"), ok},
					  {QStringLiteral("detail"), h}});
		if (!ok)
			failed << QStringLiteral("hysteresis, recovery, cooldown");
	}
	{ // At a real 60 fps, one hitch is not "can't keep up"; hitches that recur are.
		Rates sixty = healthy;
		sixty.frames = 60;
		Rates hitch = sixty;
		hitch.lagged = 6; // a 100 ms stall: 1 % of a 10 s window on its own
		Sim once;
		once.run(10, sixty);
		once.run(1, hitch);
		once.run(12, sixty);
		const bool oneOffQuiet = once.active().isEmpty() && once.events.isEmpty();
		Sim again;
		again.run(10, sixty);
		for (int i = 0; i < 4; ++i) {
			again.run(1, hitch);
			again.run(1, sixty);
		}
		const bool recurringRaised = again.active() == QStringList{QStringLiteral("render")};
		Sim enc; // the same for the encoder
		enc.run(10, sixty);
		Rates skip = sixty;
		skip.skipped = 6;
		enc.run(1, skip);
		enc.run(12, sixty);
		const bool encodeOneOffQuiet = enc.active().isEmpty() && enc.events.isEmpty();
		QJsonObject h{{QStringLiteral("oneOffQuiet"), oneOffQuiet},
			      {QStringLiteral("recurringRaised"), recurringRaised},
			      {QStringLiteral("encodeOneOffQuiet"), encodeOneOffQuiet}};
		const bool ok = oneOffQuiet && recurringRaised && encodeOneOffQuiet;
		checks.append(QJsonObject{{QStringLiteral("check"), QStringLiteral("one-off hitch quiet, recurring raised")},
					  {QStringLiteral("ok"), ok},
					  {QStringLiteral("detail"), h}});
		if (!ok)
			failed << QStringLiteral("one-off hitch quiet, recurring raised");
	}
	{ // A counter reset (outputs restarted) must not produce a wrapped delta.
		Sim s;
		s.run(20, healthy);
		s.cur.renderTotal = 0;
		s.cur.renderLagged = 0;
		s.cur.encodeTotal = 0;
		s.cur.encodeSkipped = 0;
		s.run(20, healthy);
		check(QStringLiteral("counter reset clears the window"), s.active().isEmpty() && s.events.isEmpty(),
		      s.active());
	}
	{ // Advice only: every finding says so.
		Sim s;
		s.run(10, healthy);
		Rates r = healthy;
		r.lagged = 100;
		s.run(6, r);
		bool advice = !s.a.active().isEmpty();
		for (const OverloadIssue &i : s.a.active())
			advice = advice && !i.evidence.isEmpty() &&
				 i.mitigation.contains(QStringLiteral("never changes quality or closes apps"));
		check(QStringLiteral("findings carry evidence and advice only"), advice, s.active());
	}

	const QJsonObject data{{QStringLiteral("checks"), checks}};
	if (failed.isEmpty())
		pass(QStringLiteral("Overload diagnostics: %1 injected-counter scenarios classified correctly").arg(checks.size()),
		     data);
	else
		fail(QStringLiteral("Overload diagnostics failed: %1").arg(failed.join(QStringLiteral("; "))), data);
}

// Twitch sign-in state machine against a loopback mock: "Connected" only
// after a successful validation, expired and revoked tokens, an unreachable
// Twitch, an expired device code and sign-out. Uses its own TwitchAuth with an
// isolated credential slot; the studio's Twitch connection is not touched.
void QaRunner::stepTwitchAuth()
{
	using twitch::ConnectionState;
	using twitch::TwitchAuth;
	m_watchdog.start(120000);
	struct Ctx {
		MockTwitch mock;
		TwitchAuth *auth = nullptr;
		QStringList states;
		int connectedUnvalidated = 0;
		int refreshed = 0;
		QJsonArray checks;
		QStringList failed;
		void check(const QString &name, bool ok, const QString &detail = QString())
		{
			checks.append(QJsonObject{{QStringLiteral("check"), name},
						  {QStringLiteral("ok"), ok},
						  {QStringLiteral("detail"), detail}});
			if (!ok)
				failed << name;
		}
		QStringList since(int mark) const { return states.mid(mark); }
	};
	auto c = std::make_shared<Ctx>();
	if (!c->mock.listen()) {
		fail(QStringLiteral("Could not start the loopback Twitch mock"));
		return;
	}
	c->auth = new TwitchAuth(this);
	connect(c->auth, &TwitchAuth::stateChanged, this, [c](ConnectionState st, const QString &) {
		// Only a change into Connected reports a connection. A repeat while
		// already connected only refreshes the detail (the profile arrived)
		// and can land after the mock has answered a later validation.
		const bool enteredConnected = st == ConnectionState::Connected &&
					      (c->states.isEmpty() || c->states.last() != QLatin1String("connected"));
		c->states << twitch::connectionStateName(st);
		if (enteredConnected && !c->mock.lastValidateOk)
			++c->connectedUnvalidated;
	});
	connect(c->auth, &TwitchAuth::tokenRefreshed, this, [c]() { ++c->refreshed; });
	const QString base = QStringLiteral("http://127.0.0.1:%1").arg(c->mock.port());
	auto chain = std::make_shared<Chain>();
	auto state = [c]() { return c->auth->state(); };

	chain->stages << [=](std::function<void()> next) {
		c->auth->startDeviceFlow({QStringLiteral("user:read:chat")});
		c->check(QStringLiteral("no Client ID: asks for one, starts nothing"),
			 state() == ConnectionState::NeedsClientId && c->mock.log.isEmpty());
		c->check(QStringLiteral("non-loopback http endpoint refused"),
			 !c->auth->setEndpointsForTesting(QUrl(QStringLiteral("http://example.com")),
							  QUrl(QStringLiteral("http://example.com"))));
		c->auth->setClientId(QStringLiteral("fakeqaclient0000"));
		c->check(QStringLiteral("loopback mock endpoints accepted"),
			 c->auth->setEndpointsForTesting(QUrl(base), QUrl(base + QStringLiteral("/helix"))));
		next();
	};
	chain->stages << [=](std::function<void()> next) {
		const int mark = c->states.size();
		c->mock.pendingPolls = 1;
		c->auth->startDeviceFlow({QStringLiteral("user:read:chat")});
		waitFor([=]() { return state() == ConnectionState::Connected || state() == ConnectionState::Error; }, 15000,
			[=](bool) {
				const QStringList seq = c->since(mark);
				const int awaiting = seq.indexOf(QStringLiteral("awaiting-user"));
				const int connected = seq.indexOf(QStringLiteral("connected"));
				c->check(QStringLiteral("device flow: code shown, pending poll, then connected"),
					 awaiting >= 0 && connected > awaiting && c->mock.log.count(QStringLiteral("POST /oauth2/token")) >= 2,
					 seq.join(QStringLiteral(" > ")));
				c->check(QStringLiteral("never connected before validation succeeded"),
					 c->connectedUnvalidated == 0 && c->mock.validateOk >= 1);
				c->check(QStringLiteral("identity from validation"),
					 c->auth->identity().login == QLatin1String("fake_streamer") && c->auth->isValidated());
				next();
			});
	};
	chain->stages << [=](std::function<void()> next) {
		// The access token expired: validation fails, a refresh brings a new one.
		const int mark = c->states.size();
		const QString old = c->auth->accessToken();
		c->mock.deadTokens << old;
		c->auth->validateNow();
		waitFor([=]() { return c->refreshed > 0 && state() == ConnectionState::Connected; }, 10000, [=](bool) {
			const QStringList seq = c->since(mark);
			c->check(QStringLiteral("expired access token: refreshed and revalidated"),
				 seq.contains(QStringLiteral("refreshing")) && state() == ConnectionState::Connected &&
					 c->auth->accessToken() != old && c->connectedUnvalidated == 0,
				 seq.join(QStringLiteral(" > ")));
			next();
		});
	};
	chain->stages << [=](std::function<void()> next) {
		// Access revoked on twitch.tv: validation and refresh both refused.
		const int mark = c->states.size();
		c->mock.validateAll401 = true;
		c->mock.refreshRefused = true;
		c->auth->validateNow();
		waitFor([=]() { return state() == ConnectionState::Expired; }, 10000, [=](bool) {
			const QStringList seq = c->since(mark);
			c->check(QStringLiteral("revoked: sign in again, tokens dropped"),
				 state() == ConnectionState::Expired && !c->auth->hasToken() &&
					 !seq.contains(QStringLiteral("connected")),
				 seq.join(QStringLiteral(" > ")));
			next();
		});
	};
	chain->stages << [=](std::function<void()> next) {
		// Twitch unreachable while checking a new sign-in, then back.
		const int mark = c->states.size();
		c->mock.validateAll401 = false;
		c->mock.refreshRefused = false;
		c->mock.validate503 = true;
		c->auth->startDeviceFlow({QStringLiteral("user:read:chat")});
		waitFor([=]() { return state() == ConnectionState::Error; }, 10000, [=](bool) {
			const QStringList seq = c->since(mark);
			const bool errorNotConnected =
				state() == ConnectionState::Error && !seq.contains(QStringLiteral("connected"));
			c->mock.validate503 = false;
			waitFor([=]() { return state() == ConnectionState::Connected; }, 12000, [=](bool) {
				c->check(QStringLiteral("unreachable Twitch: error, retried, then connected"),
					 errorNotConnected && state() == ConnectionState::Connected && c->connectedUnvalidated == 0,
					 c->since(mark).join(QStringLiteral(" > ")));
				next();
			});
		});
	};
	chain->stages << [=](std::function<void()> next) {
		// TWI-2: a new sign-in ("add permissions") completes while a renewal
		// is still on its way. The stale renewal must be settled, or every
		// later renewal waits for good.
		const int mark = c->states.size();
		c->mock.refreshDelayMs = 4000;
		c->mock.pendingPolls = 0;
		c->mock.deadTokens << c->auth->accessToken();
		c->auth->validateNow(); // 401: a renewal starts and hangs for 4 s
		after(300, [=]() {
			const QString beforeSignIn = c->auth->accessToken();
			c->auth->startDeviceFlow({QStringLiteral("user:read:chat")});
			waitFor([=]() { return state() == ConnectionState::Connected && c->auth->accessToken() != beforeSignIn; },
				8000, [=](bool signedIn) {
					after(4500, [=]() { // the stale renewal has answered by now
						c->mock.refreshDelayMs = 0;
						const int refreshedBefore = c->refreshed;
						c->mock.deadTokens << c->auth->accessToken();
						c->auth->validateNow();
						waitFor([=]() { return c->refreshed > refreshedBefore && state() == ConnectionState::Connected; },
							8000, [=](bool renewed) {
								c->check(QStringLiteral("a renewal overtaken by a new sign-in does not block later "
											"renewals"),
									 signedIn && renewed && c->connectedUnvalidated == 0,
									 QStringLiteral("%1; signed in %2, renewed %3, connected unvalidated %4")
										 .arg(c->since(mark).join(QStringLiteral(" > ")))
										 .arg(signedIn)
										 .arg(renewed)
										 .arg(c->connectedUnvalidated));
								next();
							});
					});
				});
		});
	};
	chain->stages << [=](std::function<void()> next) {
		// The Client ID in Settings changes after sign-in: renewal still uses
		// the Client ID the token was issued to (Stage 4, F-14).
		c->auth->setClientId(QStringLiteral("fakeqaother0000"));
		const int refreshedBefore = c->refreshed;
		const QString old = c->auth->accessToken();
		c->mock.deadTokens << old;
		c->auth->validateNow();
		waitFor([=]() { return c->refreshed > refreshedBefore && state() == ConnectionState::Connected; }, 10000,
			[=](bool) {
				c->check(QStringLiteral("renewal uses the Client ID the token was issued to"),
					 !c->mock.refreshClients.isEmpty() &&
						 c->mock.refreshClients.last() == QLatin1String("fakeqaclient0000") &&
						 c->auth->apiClientId() == QLatin1String("fakeqaclient0000") &&
						 state() == ConnectionState::Connected,
					 c->mock.refreshClients.join(QLatin1Char(',')));
				next();
			});
	};
	chain->stages << [=](std::function<void()> next) {
		c->auth->signOut(true);
		waitFor([=]() { return c->mock.revokes > 0; }, 5000, [=](bool) {
			c->check(QStringLiteral("sign-out revokes the token and forgets it"),
				 c->mock.revokes == 1 && state() == ConnectionState::SignedOut && !c->auth->hasToken());
			c->check(QStringLiteral("revocation uses the Client ID the token was issued to"),
				 c->mock.revokeClients.value(0) == QLatin1String("fakeqaclient0000"),
				 c->mock.revokeClients.join(QLatin1Char(',')));
			c->auth->setClientId(QStringLiteral("fakeqaclient0000"));
			next();
		});
	};
	chain->stages << [=](std::function<void()> next) {
		const int mark = c->states.size();
		c->mock.deviceExpiresIn = 1;
		c->mock.pollInterval = 2;
		c->mock.pendingPolls = 99;
		c->auth->startDeviceFlow({QStringLiteral("user:read:chat")});
		waitFor([=]() { return state() == ConnectionState::Expired; }, 8000, [=](bool) {
			const QStringList seq = c->since(mark);
			c->check(QStringLiteral("device code expired before approval"),
				 state() == ConnectionState::Expired && !c->auth->hasToken() &&
					 !seq.contains(QStringLiteral("connected")),
				 seq.join(QStringLiteral(" > ")));
			next();
		});
	};
	chain->finished = [=]() {
		c->auth->signOut(false);
		c->auth->deleteLater();
		c->mock.close();
		const QJsonObject data{{QStringLiteral("checks"), c->checks},
				       {QStringLiteral("states"), QJsonArray::fromStringList(c->states)}};
		if (c->failed.isEmpty())
			pass(QStringLiteral("Twitch sign-in: %1 mock checks passed").arg(c->checks.size()), data);
		else
			fail(QStringLiteral("Twitch sign-in failed: %1").arg(c->failed.join(QStringLiteral("; "))), data);
	};
	chain->run();
}

// Console meter behaviour with injected levels: peak hold for 1.5 s, the clip
// latch at -0.5 dBFS and its reset. A standalone meter; no engine source.
void QaRunner::stepMeters()
{
	m_watchdog.start(20000);
	auto meter = std::make_shared<ui::VerticalMeter>();
	auto clipSignals = std::make_shared<int>(0);
	connect(meter.get(), &ui::VerticalMeter::clipChanged, this, [clipSignals](bool) { ++*clipSignals; });
	auto feed = [meter](float left, float right) {
		AudioLevels l;
		l.channels = 2;
		l.peakDb[0] = left;
		l.peakDb[1] = right;
		l.magnitudeDb[0] = left - 6.0f;
		l.magnitudeDb[1] = right - 6.0f;
		meter->setLevels(l);
	};
	auto checks = std::make_shared<QJsonObject>();
	auto failed = std::make_shared<QStringList>();
	auto check = [checks, failed](const QString &name, bool ok) {
		(*checks)[name] = ok;
		if (!ok)
			failed->append(name);
	};
	feed(-12.0f, -18.0f);
	feed(-30.0f, -30.0f);
	check(QStringLiteral("held peak is the louder channel and survives a quieter block"),
	      std::abs(meter->heldPeakDb() - -12.0f) < 0.01f);
	check(QStringLiteral("no clip below -0.5 dBFS"), !meter->clipLatched() && *clipSignals == 0);
	feed(-40.0f, -0.2f);
	feed(-40.0f, -40.0f);
	check(QStringLiteral("clip on one channel latches and stays latched"), meter->clipLatched() && *clipSignals == 1);
	after(1700, [=]() {
		feed(-30.0f, -33.0f);
		check(QStringLiteral("held peak released after 1.5 s"), std::abs(meter->heldPeakDb() - -30.0f) < 0.01f);
		check(QStringLiteral("clip latch outlasts the peak hold"), meter->clipLatched());
		meter->reset();
		check(QStringLiteral("clicking the meter clears the latch"), !meter->clipLatched() && *clipSignals == 2);
		const QJsonObject data{{QStringLiteral("checks"), *checks}};
		failed->isEmpty() ? pass(QStringLiteral("Meters: %1 peak-hold and clip-latch checks passed").arg(checks->size()), data)
				  : fail(QStringLiteral("Meters failed: ") + failed->join(QStringLiteral("; ")), data);
	});
}

} // namespace spindle::qa

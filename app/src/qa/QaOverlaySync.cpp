// SPDX-License-Identifier: GPL-2.0-or-later
//
// Stage 4, F-06 and F-07: what the chat overlay's pages show after a reload
// or when a new browser source starts, and moderation that never waits
// behind a message held for its author's picture.
//
// The page is a synthetic probe overlay written into the QA output folder
// (never the owner's overlay). Its window.LiquidGlassChat draws the message
// "probe N" as a green cell on an opaque magenta page, and a picture as a
// blue bar in that cell, so the program preview can be read back exactly.
// It runs through Studio's real copy, guard and bridge. Chat reaches the
// overlay as the bus would hand it over (qaDeliver): nothing is sent
// anywhere, and the one picture is announced by ChatAssets' test hook, never
// fetched (the probe page never loads it either).
//
// F-06: at t = 0 the pages reload, or a new source is added, and the events
// follow in the same moment with no pause for the page. A case passes when
// the preview shows exactly the expected cells within 3 s and keeps showing
// them, and no removed message shows again. A case whose page could not be
// read at the end is reported as uncertain, which fails the step.
// F-07: a message waiting for its author's picture holds the ones after it,
// but a delete, clear-user or clear goes out at once (< 10 ms) and removes
// the waiting messages it matches before they are ever sent. The held
// message goes out without its picture after 1.5 s; the picture follows as a
// patch.
#include "qa/QaRunner.hpp"

#include "qa/QaChain.hpp"

#include "app/Studio.hpp"
#include "chat/ChatAssets.hpp"
#include "engine/BroadcastEngine.hpp"
#include "events/EventBus.hpp"
#include "overlay/LiquidGlassOverlay.hpp"
#include "twitch/TwitchEvents.hpp"
#include "ui/MainWindow.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>

namespace spindle::qa {

namespace {

using Overlay = overlay::LiquidGlassOverlay;
using events::BusEvent;
using events::Kind;

constexpr int kCells = 16;
constexpr double kConvergeMs = 3000; // F-06: the page shows the right messages by then
constexpr int kWatchMs = 5200;       // each case is watched past the 4 s snapshot
constexpr double kModerationMs = 10; // F-07: moderation goes out within this
const char *kAvatarUrl = "https://static-cdn.jtvnw.net/jtv_user_pictures/qa-probe-profile_image-300x300.png";

// --- the probe overlay -----------------------------------------------------------------

const char *kProbeIndex = R"(<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <title>Spindle Studio QA overlay probe</title>
  <link rel="stylesheet" href="styles.css">
</head>
<body>
  <div id="probe"></div>
  <script src="config.js"></script>
  <script src="script.js"></script>
</body>
</html>
)";

const char *kProbeStyles = R"(/* Spindle Studio QA overlay probe: solid colours only, read back from the preview. */
html, body { margin: 0; padding: 0; width: 100%; height: 100%; overflow: hidden; }
#probe { position: fixed; left: 0; top: 0; right: 0; bottom: 0; background: #ff00ff; }
.cell { position: absolute; width: 16vw; height: 16vh; background: #000000; }
.cell.on { background: #00ff00; }
.cell .bar { position: absolute; left: 0; right: 0; bottom: 0; height: 30%; display: none; background: #0000ff; }
.cell.on.pic .bar { display: block; }
)";

const char *kProbeConfig = R"(/* Spindle Studio QA overlay probe: the look settings Studio reads. */
window.LGM_CONFIG = {
  maxVisible: 20,
  fadeAfter: 0,
  avatars: true,
};
)";

const char *kProbeScript = R"(/* Spindle Studio QA overlay probe. Not an overlay: it draws the message
 * "probe N" (N = 1..16) as cell N of a 4 x 4 grid, green while shown, with a
 * blue bar once it has a picture. It loads no images and makes no requests.
 */
(function () {
  'use strict';
  var meta = { name: 'Spindle Studio QA overlay probe', version: '0.0.1' };
  var cfg = window.LGM_CONFIG || {};
  var shown = Object.create(null);
  var cells = [];

  function slot(text) {
    var m = /^probe (\d{1,2})\b/.exec(String(text || ''));
    var n = m ? parseInt(m[1], 10) : 0;
    return n >= 1 && n <= 16 ? n : 0;
  }
  function build() {
    var root = document.getElementById('probe');
    if (!root || cells.length) return;
    for (var i = 0; i < 16; i++) {
      var c = document.createElement('div');
      c.className = 'cell';
      c.style.left = (12 + (i % 4) * 20) + 'vw';
      c.style.top = (12 + Math.floor(i / 4) * 20) + 'vh';
      var bar = document.createElement('div');
      bar.className = 'bar';
      c.appendChild(bar);
      root.appendChild(c);
      cells.push(c);
    }
  }
  function render() {
    build();
    var on = {}, pic = {};
    Object.keys(shown).forEach(function (id) {
      on[shown[id].n] = true;
      if (shown[id].pic) pic[shown[id].n] = true;
    });
    for (var i = 0; i < cells.length; i++) {
      cells[i].classList.toggle('on', !!on[i + 1]);
      cells[i].classList.toggle('pic', !!pic[i + 1]);
    }
  }

  window.LiquidGlassChat = {
    config: cfg,
    meta: meta,
    pushMessage: function (m) {
      if (!m || typeof m !== 'object') return;
      var n = slot(m.text);
      if (!n) return;
      shown[m.id] = { n: n, user: String(m.user || '').toLowerCase(), pic: !!m.avatar };
      render();
    },
    removeMessage: function (id) { delete shown[id]; render(); },
    removeUser: function (user) {
      var u = String(user || '').toLowerCase();
      Object.keys(shown).forEach(function (id) { if (shown[id].user === u) delete shown[id]; });
      render();
    },
    clear: function () { shown = Object.create(null); render(); },
    configure: function () {},
    decorateMessage: function (id, extra) {
      if (shown[id] && extra && extra.avatar) { shown[id].pic = true; render(); }
    },
  };
  render();
})();
)";

bool writeFile(const QString &path, const char *text)
{
	QFile f(path);
	const QByteArray bytes(text);
	return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(bytes) == bytes.size();
}

// --- reading the preview ---------------------------------------------------------------

struct Frame {
	double atMs = 0;   // middle of the capture, from t = 0
	double grabMs = 0; // how long the capture took
	bool page = false; // the probe page is on screen
	quint32 on = 0;    // bit n-1: cell n shows its message
	quint32 pic = 0;   // ... with its picture
	quint32 odd = 0;   // a cell in neither state (unreadable)
};

enum class Tone { Black, Green, Blue, Magenta, Other };

Tone toneOf(QRgb p)
{
	const int r = qRed(p), g = qGreen(p), b = qBlue(p);
	const bool rHi = r > 170, gHi = g > 170, bHi = b > 170, rLo = r < 90, gLo = g < 90, bLo = b < 90;
	if (rLo && gLo && bLo)
		return Tone::Black;
	if (rLo && gHi && bLo)
		return Tone::Green;
	if (rLo && gLo && bHi)
		return Tone::Blue;
	if (rHi && gLo && bHi)
		return Tone::Magenta;
	return Tone::Other;
}

// Mean colour of a 5 x 5 block (clipped to the image).
QRgb blockMean(const QImage &img, int cx, int cy)
{
	int r = 0, g = 0, b = 0, n = 0;
	for (int y = std::max(0, cy - 2); y <= std::min(img.height() - 1, cy + 2); ++y) {
		const QRgb *line = reinterpret_cast<const QRgb *>(img.constScanLine(y));
		for (int x = std::max(0, cx - 2); x <= std::min(img.width() - 1, cx + 2); ++x) {
			r += qRed(line[x]);
			g += qGreen(line[x]);
			b += qBlue(line[x]);
			++n;
		}
	}
	return n ? qRgb(r / n, g / n, b / n) : qRgb(128, 128, 128);
}

// The probe page fills the canvas with magenta except for its cells, so the
// magenta bounds are the canvas as shown in the preview.
Frame readProbe(const QImage &shot)
{
	Frame f;
	if (shot.isNull())
		return f;
	const QImage img = shot.convertToFormat(QImage::Format_RGB32);
	int x0 = img.width(), y0 = img.height(), x1 = -1, y1 = -1, hits = 0, total = 0;
	for (int y = 0; y < img.height(); y += 2) {
		const QRgb *line = reinterpret_cast<const QRgb *>(img.constScanLine(y));
		for (int x = 0; x < img.width(); x += 2) {
			++total;
			if (toneOf(line[x]) != Tone::Magenta)
				continue;
			++hits;
			x0 = std::min(x0, x);
			x1 = std::max(x1, x);
			y0 = std::min(y0, y);
			y1 = std::max(y1, y);
		}
	}
	if (hits < total / 20 || x1 - x0 < 64 || y1 - y0 < 36)
		return f;
	f.page = true;
	const double w = x1 - x0 + 1, h = y1 - y0 + 1;
	for (int i = 0; i < kCells; ++i) {
		const double cx = x0 + w * (0.12 + 0.20 * (i % 4)), cy = y0 + h * (0.12 + 0.20 * (i / 4));
		const double cw = w * 0.16, ch = h * 0.16;
		const Tone top = toneOf(blockMean(img, int(cx + cw * 0.5), int(cy + ch * 0.35)));
		const Tone bottom = toneOf(blockMean(img, int(cx + cw * 0.5), int(cy + ch * 0.85)));
		const quint32 bit = 1u << i;
		if (top == Tone::Green) {
			f.on |= bit;
			if (bottom == Tone::Blue)
				f.pic |= bit;
			else if (bottom != Tone::Green)
				f.odd |= bit;
		} else if (top != Tone::Black || bottom != Tone::Black) {
			f.odd |= bit;
		}
	}
	return f;
}

quint32 cellsOf(std::initializer_list<int> list)
{
	quint32 m = 0;
	for (int n : list)
		m |= 1u << (n - 1);
	return m;
}

quint32 cellRange(int from, int to)
{
	quint32 m = 0;
	for (int n = from; n <= to; ++n)
		m |= 1u << (n - 1);
	return m;
}

QJsonArray cellList(quint32 mask)
{
	QJsonArray a;
	for (int i = 0; i < kCells; ++i)
		if (mask & (1u << i))
			a.append(i + 1);
	return a;
}

double round1(double v)
{
	return std::round(v * 10) / 10;
}

double round3(double v)
{
	return std::round(v * 1000) / 1000;
}

// Reads the preview from t0 until untilMs, as often as the capture allows.
struct Watch : std::enable_shared_from_this<Watch> {
	std::function<Frame()> read;
	QPointer<QObject> context;
	qint64 t0 = 0;
	int untilMs = 0;
	QVector<Frame> frames;
	std::function<void(const QVector<Frame> &)> done;

	void tick()
	{
		const qint64 a = Overlay::qaClockNs();
		Frame f = read();
		const qint64 b = Overlay::qaClockNs();
		f.atMs = double((a + b) / 2 - t0) / 1e6;
		f.grabMs = double(b - a) / 1e6;
		frames.append(f);
		if (b - t0 >= qint64(untilMs) * 1000000) {
			auto finish = std::move(done);
			if (finish)
				finish(frames);
			return;
		}
		auto self = shared_from_this();
		QTimer::singleShot(10, context, [self]() { self->tick(); });
	}
};

// F-06 verdict for one case. expected: the cells the page must end on;
// never: cells that must not show in any frame; stale: cells shown before
// t = 0 that, once gone, must not come back.
QJsonObject judge(const QString &name, const QVector<Frame> &frames, quint32 expected, quint32 never, quint32 stale,
		  QStringList *problems)
{
	QJsonObject o;
	o[QStringLiteral("expected")] = cellList(expected);
	o[QStringLiteral("frames")] = int(frames.size());
	QVector<double> grabs;
	int pages = 0;
	double firstPage = -1;
	for (const Frame &f : frames) {
		grabs << f.grabMs;
		if (f.page) {
			++pages;
			if (firstPage < 0)
				firstPage = f.atMs;
		}
	}
	std::sort(grabs.begin(), grabs.end());
	o[QStringLiteral("medianCaptureMs")] = grabs.isEmpty() ? -1 : round1(grabs.at(grabs.size() / 2));
	o[QStringLiteral("pageFrames")] = pages;
	o[QStringLiteral("firstPageMs")] = round1(firstPage);

	// The case converged at the first frame from which every frame shows exactly
	// the expected cells.
	qsizetype k = frames.size();
	while (k > 0 && frames.at(k - 1).page && !frames.at(k - 1).odd && frames.at(k - 1).on == expected)
		--k;
	const double convergedMs = k < frames.size() ? frames.at(k).atMs : -1;
	o[QStringLiteral("convergedMs")] = round1(convergedMs);

	quint32 neverSeen = 0, staleBack = 0;
	double neverAt = -1, backAt = -1;
	bool gone = false;
	for (const Frame &f : frames) {
		if (!f.page)
			continue;
		if (f.on & never) {
			neverSeen |= f.on & never;
			if (neverAt < 0)
				neverAt = f.atMs;
		}
		if (!(f.on & stale)) {
			gone = true;
		} else if (gone) {
			staleBack |= f.on & stale;
			if (backAt < 0)
				backAt = f.atMs;
		}
	}
	o[QStringLiteral("removedShown")] = cellList(neverSeen);
	o[QStringLiteral("removedShownMs")] = round1(neverAt);
	o[QStringLiteral("cameBack")] = cellList(staleBack);
	o[QStringLiteral("cameBackMs")] = round1(backAt);

	const Frame last = frames.isEmpty() ? Frame{} : frames.last();
	o[QStringLiteral("finalCells")] = cellList(last.on);
	o[QStringLiteral("finalUnreadable")] = cellList(last.odd);
	QString verdict;
	QString why;
	if (neverSeen || staleBack) {
		verdict = QStringLiteral("wrong");
		why = neverSeen ? QStringLiteral("a removed message was shown") : QStringLiteral("a removed message came back");
	} else if (!last.page || last.odd) {
		verdict = QStringLiteral("uncertain");
		why = QStringLiteral("the page could not be read at the end");
	} else if (k == frames.size()) {
		verdict = QStringLiteral("wrong");
		why = QStringLiteral("the page ended on other messages");
	} else if (convergedMs > kConvergeMs) {
		verdict = QStringLiteral("late");
		why = QStringLiteral("the page took %1 ms").arg(qRound(convergedMs));
	} else {
		verdict = QStringLiteral("converged");
	}
	o[QStringLiteral("verdict")] = verdict;
	if (!why.isEmpty())
		problems->append(QStringLiteral("%1: %2 (%3)").arg(name, verdict, why));
	return o;
}

// --- chat as the bus hands it over ------------------------------------------------------

BusEvent chatBase(Kind kind, const char *type)
{
	BusEvent ev;
	ev.kind = kind;
	ev.origin = events::Origin::Live;
	ev.at = QDateTime::currentDateTimeUtc();
	ev.twitch.type = QString::fromLatin1(type);
	ev.twitch.timestamp = ev.at;
	ev.twitch.fake = true;
	return ev;
}

BusEvent probeMessage(const QString &id, int n, const QString &userId = {},
		      const QString &login = QStringLiteral("qa_probe"))
{
	BusEvent ev = chatBase(Kind::ChatMessage, "channel.chat.message");
	ev.twitch.id = QStringLiteral("qa-") + id;
	ev.twitch.messageId = id;
	ev.twitch.userId = userId;
	ev.twitch.userLogin = login;
	ev.twitch.userName = login;
	ev.twitch.text = QStringLiteral("probe %1").arg(n);
	return ev;
}

BusEvent probeDelete(const QString &id)
{
	BusEvent ev = chatBase(Kind::ChatMessageDeleted, "channel.chat.message_delete");
	ev.twitch.messageId = id;
	return ev;
}

BusEvent probeClearUser(const QString &userId, const QString &login)
{
	BusEvent ev = chatBase(Kind::ChatUserCleared, "channel.chat.clear_user_messages");
	ev.twitch.targetUserId = userId;
	ev.twitch.targetLogin = login;
	ev.twitch.targetName = login;
	return ev;
}

BusEvent probeClear()
{
	return chatBase(Kind::ChatCleared, "channel.chat.clear");
}

// When the overlay dispatched an event of this type and id to the on-stream
// pages; -1 when it never did.
qint64 dispatchedAt(const QVector<Overlay::QaDispatch> &list, const QString &type, const QString &id)
{
	for (const Overlay::QaDispatch &d : list)
		if (d.target == Overlay::Program && d.type == type && d.id == id)
			return d.atNs;
	return -1;
}

QJsonObject snapshotItem(Overlay *ov, const QString &id)
{
	const QJsonArray items = ov->qaSyncFrame(Overlay::Program).value(QStringLiteral("items")).toArray();
	for (const QJsonValue &v : items)
		if (v.toObject().value(QStringLiteral("id")).toString() == id)
			return v.toObject();
	return {};
}

} // namespace

bool QaRunner::writeOverlayProbe(const QString &folder)
{
	QDir().mkpath(folder);
	return writeFile(QDir(folder).filePath(QStringLiteral("index.html")), kProbeIndex) &&
	       writeFile(QDir(folder).filePath(QStringLiteral("styles.css")), kProbeStyles) &&
	       writeFile(QDir(folder).filePath(QStringLiteral("config.js")), kProbeConfig) &&
	       writeFile(QDir(folder).filePath(QStringLiteral("script.js")), kProbeScript);
}

void QaRunner::stepStage4OverlaySync()
{
	m_watchdog.start(240000);
	Overlay *ov = Overlay::instance();
	engine::BroadcastEngine *eng = m_studio->engine();
	chat::ChatAssets *assets = chat::ChatAssets::instance();
	if (!ov || !eng || !assets)
		return fail(QStringLiteral("overlay service, engine or chat assets missing"));

	// The probe overlay, in the QA output folder.
	const QString probe = QDir(m_out).filePath(QStringLiteral("overlay-probe"));
	if (!writeOverlayProbe(probe))
		return fail(QStringLiteral("could not write the probe overlay"));

	auto d = std::make_shared<QJsonObject>();
	auto problems = std::make_shared<QStringList>();
	auto expect = [problems](bool ok, const QString &what) {
		if (!ok)
			problems->append(what);
		return ok;
	};
	const QString previousSource = ov->sourceFolder();
	const QJsonObject previousLook = ov->lookOverrides();
	const QString previousScene = eng->editSceneUuid();
	auto scene = std::make_shared<QString>();
	auto instance = std::make_shared<QString>();
	auto ready = std::make_shared<bool>(false); // the probe page is on screen

	auto read = [this]() { return readProbe(previewGrab()); };
	auto watch = [this, read](qint64 t0, int untilMs, std::function<void(const QVector<Frame> &)> done) {
		auto w = std::make_shared<Watch>();
		w->read = read;
		w->context = this;
		w->t0 = t0;
		w->untilMs = untilMs;
		w->done = std::move(done);
		w->tick();
	};

	auto chain = std::make_shared<Chain>();

	// The copy of the probe, a scene of its own and the overlay's browser source.
	chain->then([=](auto next) {
		ov->setUp(probe, this, [=](bool ok, const QString &error) {
			if (!expect(ok, QStringLiteral("probe overlay not set up: %1").arg(error)))
				return next();
			ov->resetLook(); // the probe's own config.js: 20 visible, no fading, pictures on
			QString err;
			*scene = eng->createScene(
				QStringLiteral("QA overlay sync %1").arg(QDateTime::currentMSecsSinceEpoch() % 100000), &err);
			if (!expect(!scene->isEmpty(), QStringLiteral("test scene not created: %1").arg(err)))
				return next();
			eng->selectScene(*scene);
			*instance = ov->addToScene(*scene, &err);
			expect(!instance->isEmpty(), QStringLiteral("overlay not added to the test scene: %1").arg(err));
			(*d)[QStringLiteral("studioMode")] = eng->studioMode();
			m_window->showMaximized();
			m_window->showPage(QStringLiteral("broadcast"));
			next();
		});
	});
	chain->then([=](auto next) {
		if (!problems->isEmpty())
			return next();
		waitFor([read]() { return read().page; }, 15000, [=](bool shown) {
			(*d)[QStringLiteral("probePageShown")] = shown;
			*ready = shown;
			expect(shown, QStringLiteral("uncertain: the probe page never appeared in the preview"));
			// Messages earlier steps sent to the on-stream pages are cleared first.
			ov->qaDeliver(probeClear());
			after(1200, next);
		});
	});

	// --- F-06 ----------------------------------------------------------------------
	// control: a negative control, expected not to converge; it is a problem
	// when it does.
	auto runCase = [=](const QString &name, std::function<void()> atZero, quint32 expectedCells, quint32 never,
			   quint32 stale, bool control, std::function<void()> next) {
		if (!*ready)
			return next();
		const quint64 syncs0 = ov->syncsSent(), delivered0 = ov->delivered(), dispatched0 = ov->dispatched();
		const qint64 t0 = Overlay::qaClockNs();
		atZero();
		const double atZeroMs = double(Overlay::qaClockNs() - t0) / 1e6;
		watch(t0, kWatchMs, [=](const QVector<Frame> &frames) {
			QStringList controlProblems;
			QJsonObject o =
				judge(name, frames, expectedCells, never, stale, control ? &controlProblems : problems.get());
			if (control) {
				o[QStringLiteral("control")] = true;
				if (o.value(QStringLiteral("verdict")).toString() == QLatin1String("converged"))
					problems->append(QStringLiteral(
						"%1: converged with the snapshots held back, so the reload cases do not show "
						"that the resync is what recovers the messages")
								 .arg(name));
			}
			o[QStringLiteral("eventsCallMs")] = round3(atZeroMs);
			o[QStringLiteral("dispatched")] = double(ov->dispatched() - dispatched0);
			o[QStringLiteral("acceptedByPages")] = double(ov->delivered() - delivered0);
			o[QStringLiteral("snapshotsSent")] = double(ov->syncsSent() - syncs0);
			o[QStringLiteral("shot")] = shot(m_window, QStringLiteral("overlay-sync-%1").arg(name));
			(*d)[name] = o;
			next();
		});
	};

	// A: the pages reload; ten messages and a delete follow at once.
	chain->then([=](auto next) {
		runCase(
			QStringLiteral("reload"),
			[=]() {
				ov->qaReloadPages();
				for (int n = 1; n <= 10; ++n)
					ov->qaDeliver(probeMessage(QStringLiteral("s6a-%1").arg(n), n));
				ov->qaDeliver(probeDelete(QStringLiteral("s6a-3")));
			},
			cellRange(1, 10) & ~cellsOf({3}), cellsOf({3}), 0, false, next);
	});
	// B: the pages reload again; a clear and two new messages follow at once.
	chain->then([=](auto next) {
		runCase(
			QStringLiteral("reload-clear"),
			[=]() {
				ov->qaReloadPages();
				ov->qaDeliver(probeClear());
				ov->qaDeliver(probeMessage(QStringLiteral("s6b-11"), 11));
				ov->qaDeliver(probeMessage(QStringLiteral("s6b-12"), 12));
			},
			cellsOf({11, 12}), 0, cellRange(1, 10), false, next);
	});
	// C: a new browser source replaces the shown one (its page starts loading);
	// a clear, ten messages and a delete follow at once. 11 and 12 are stale, not
	// never: the first frame read back can still be one the graphics thread drew
	// with the old source before its removal (runs 356: at 19-22 ms); once gone
	// they must not come back.
	chain->then([=](auto next) {
		runCase(
			QStringLiteral("new-source"),
			[=]() {
				for (const engine::SceneItemInfo &it : eng->sceneItems(*scene))
					if (it.sourceUuid == *instance)
						eng->removeItem(*scene, it.id);
				QString err;
				*instance = ov->addToScene(*scene, &err);
				ov->qaDeliver(probeClear());
				for (int n = 1; n <= 10; ++n)
					ov->qaDeliver(probeMessage(QStringLiteral("s6c-%1").arg(n), n));
				ov->qaDeliver(probeDelete(QStringLiteral("s6c-5")));
			},
			cellRange(1, 10) & ~cellsOf({5}), cellsOf({5}), cellsOf({11, 12}), false, next);
	});
	// D, a negative control: case A again with Studio's snapshots held back.
	// What is sent while the page loads is lost, so the page must not end on the
	// expected messages; if it did, A to C would not show that the resync is
	// what brings them back.
	chain->then([=](auto next) {
		runCase(
			QStringLiteral("reload-no-snapshots"),
			[=]() {
				ov->qaDeliver(probeClear());
				ov->qaHoldSnapshots(true);
				ov->qaReloadPages();
				for (int n = 1; n <= 10; ++n)
					ov->qaDeliver(probeMessage(QStringLiteral("s6d-%1").arg(n), n));
				ov->qaDeliver(probeDelete(QStringLiteral("s6d-3")));
			},
			cellRange(1, 10) & ~cellsOf({3}), 0, 0, true, next);
	});
	chain->then([=](auto next) {
		ov->qaHoldSnapshots(false);
		next();
	});

	// --- F-07 ----------------------------------------------------------------------
	chain->then([=](auto next) {
		if (!*ready)
			return next();
		ov->qaDeliver(probeClear());
		after(1000, next);
	});
	chain->then([=](auto next) {
		if (!*ready)
			return next();
		auto o = std::make_shared<QJsonObject>();
		ov->qaRecordDispatches(true);
		const quint64 purged0 = ov->purged();
		const QString slowOne = QStringLiteral("990001"), slowTwo = QStringLiteral("990002"),
			      slowThree = QStringLiteral("990003");
		// Times a moderation event from the call to its dispatch to the pages.
		auto moderation = [ov](const BusEvent &ev, const QString &type, const QString &id) {
			const qint64 c0 = Overlay::qaClockNs();
			ov->qaDeliver(ev);
			const qint64 at = dispatchedAt(ov->qaDispatches(), type, id);
			return at < 0 ? -1.0 : double(at - c0) / 1e6;
		};
		const qint64 t0 = Overlay::qaClockNs();
		ov->qaDeliver(probeMessage(QStringLiteral("s7-1"), 1));                                     // sent at once
		ov->qaDeliver(probeMessage(QStringLiteral("s7-2"), 2, slowOne, QStringLiteral("qa_slow_one"))); // waits for its picture
		ov->qaDeliver(probeMessage(QStringLiteral("s7-3"), 3));                                     // behind it
		ov->qaDeliver(probeMessage(QStringLiteral("s7-4"), 4, slowTwo, QStringLiteral("qa_slow_two")));
		const int heldAfterMessages = ov->queued();
		const double deleteShownMs = moderation(probeDelete(QStringLiteral("s7-1")), QStringLiteral("delete"),
							QStringLiteral("s7-1"));
		const double deletePendingMs = moderation(probeDelete(QStringLiteral("s7-3")), QStringLiteral("delete"),
							  QStringLiteral("s7-3"));
		const int heldAfterDelete = ov->queued();
		const double clearUserMs =
			moderation(probeClearUser(slowTwo, QStringLiteral("qa_slow_two")), QStringLiteral("clearuser"), QString());
		const int heldAfterClearUser = ov->queued();
		(*o)[QStringLiteral("heldAfterMessages")] = heldAfterMessages;
		(*o)[QStringLiteral("deleteShownMs")] = round3(deleteShownMs);
		(*o)[QStringLiteral("deletePendingMs")] = round3(deletePendingMs);
		(*o)[QStringLiteral("heldAfterDelete")] = heldAfterDelete;
		(*o)[QStringLiteral("clearUserMs")] = round3(clearUserMs);
		(*o)[QStringLiteral("heldAfterClearUser")] = heldAfterClearUser;

		auto avatarAt = std::make_shared<qint64>(-1);
		auto clearMs = std::make_shared<double>(-1);
		// Before its picture: the held message went out without one.
		after(2200, [=]() {
			const QJsonObject item = snapshotItem(ov, QStringLiteral("s7-2"));
			(*o)[QStringLiteral("heldSentWithoutPicture")] =
				!item.isEmpty() && !item.contains(QStringLiteral("avatar"));
			*avatarAt = Overlay::qaClockNs();
			assets->addTestAvatar(slowOne, QString::fromLatin1(kAvatarUrl));
			(*o)[QStringLiteral("snapshotHasPicture")] =
				snapshotItem(ov, QStringLiteral("s7-2")).value(QStringLiteral("avatar")).toString() ==
				QLatin1String(kAvatarUrl);
		});
		// A clear while another message waits for its picture.
		after(3600, [=]() {
			ov->qaDeliver(probeMessage(QStringLiteral("s7-5"), 5, slowThree, QStringLiteral("qa_slow_three")));
			(*o)[QStringLiteral("heldBeforeClear")] = ov->queued();
			*clearMs = moderation(probeClear(), QStringLiteral("clear"), QString());
			(*o)[QStringLiteral("heldAfterClear")] = ov->queued();
		});
		watch(t0, 6800, [=](const QVector<Frame> &frames) {
			const QVector<Overlay::QaDispatch> list = ov->qaDispatches();
			ov->qaRecordDispatches(false);
			auto relMs = [t0](qint64 at) { return at < 0 ? -1.0 : round1(double(at - t0) / 1e6); };
			const double firstSent = relMs(dispatchedAt(list, QStringLiteral("message"), QStringLiteral("s7-1")));
			const double heldSent = relMs(dispatchedAt(list, QStringLiteral("message"), QStringLiteral("s7-2")));
			const qint64 patchAt = dispatchedAt(list, QStringLiteral("avatar"), QStringLiteral("s7-2"));
			const double patchMs = patchAt < 0 || *avatarAt < 0 ? -1 : round3(double(patchAt - *avatarAt) / 1e6);
			QStringList neverSent;
			for (const QString &id : {QStringLiteral("s7-3"), QStringLiteral("s7-4"), QStringLiteral("s7-5")})
				if (dispatchedAt(list, QStringLiteral("message"), id) >= 0)
					neverSent << id;
			(*o)[QStringLiteral("clearMs")] = round3(*clearMs);
			(*o)[QStringLiteral("firstSentMs")] = firstSent;
			(*o)[QStringLiteral("heldSentMs")] = heldSent;
			(*o)[QStringLiteral("picturePatchMs")] = patchMs;
			(*o)[QStringLiteral("purged")] = double(ov->purged() - purged0);
			(*o)[QStringLiteral("removedButSent")] = QJsonArray::fromStringList(neverSent);

			// What the page showed.
			const double avatarRel = *avatarAt < 0 ? -1 : double(*avatarAt - t0) / 1e6;
			double heldShownMs = -1, pictureShownMs = -1;
			quint32 removedShown = 0, cameBack = 0;
			bool firstGone = false, pageAll = true;
			for (const Frame &f : frames) {
				if (!f.page) {
					pageAll = false;
					continue;
				}
				removedShown |= f.on & cellsOf({3, 4, 5});
				if (!(f.on & cellsOf({1})))
					firstGone = true;
				else if (firstGone)
					cameBack |= cellsOf({1});
				if ((f.on & cellsOf({2})) && heldShownMs < 0)
					heldShownMs = f.atMs;
				if ((f.pic & cellsOf({2})) && pictureShownMs < 0 && avatarRel >= 0 && f.atMs >= avatarRel)
					pictureShownMs = f.atMs - avatarRel;
				if ((f.pic & cellsOf({2})) && avatarRel >= 0 && f.atMs < avatarRel - 50)
					removedShown |= 1u << 31; // a picture before it was known: impossible, flagged
			}
			const Frame last = frames.isEmpty() ? Frame{} : frames.last();
			(*o)[QStringLiteral("frames")] = int(frames.size());
			(*o)[QStringLiteral("everyFrameReadable")] = pageAll;
			(*o)[QStringLiteral("heldShownMs")] = round1(heldShownMs);
			(*o)[QStringLiteral("pictureShownAfterMs")] = round1(pictureShownMs);
			(*o)[QStringLiteral("removedShown")] = cellList(removedShown & 0xffff);
			(*o)[QStringLiteral("cameBack")] = cellList(cameBack);
			(*o)[QStringLiteral("finalCells")] = cellList(last.on);
			(*o)[QStringLiteral("shot")] = shot(m_window, QStringLiteral("overlay-sync-moderation"));

			auto fast = [](double ms) { return ms >= 0 && ms < kModerationMs; };
			expect(heldAfterMessages == 3, QStringLiteral("F-07: %1 messages held, expected 3").arg(heldAfterMessages));
			expect(fast(deleteShownMs), QStringLiteral("F-07: delete took %1 ms").arg(deleteShownMs));
			expect(fast(deletePendingMs), QStringLiteral("F-07: delete of a held message took %1 ms").arg(deletePendingMs));
			expect(fast(clearUserMs), QStringLiteral("F-07: clear-user took %1 ms").arg(clearUserMs));
			expect(fast(*clearMs), QStringLiteral("F-07: clear took %1 ms").arg(*clearMs));
			expect(heldAfterDelete == 2 && heldAfterClearUser == 1,
			       QStringLiteral("F-07: held messages not removed by moderation (%1, %2)")
				       .arg(heldAfterDelete)
				       .arg(heldAfterClearUser));
			expect(o->value(QStringLiteral("heldAfterClear")).toInt(-1) == 0,
			       QStringLiteral("F-07: clear left a held message"));
			expect(ov->purged() - purged0 == 3, QStringLiteral("F-07: %1 held messages purged, expected 3")
								    .arg(double(ov->purged() - purged0)));
			expect(neverSent.isEmpty(), QStringLiteral("F-07: removed messages were sent: %1").arg(neverSent.join(QStringLiteral(", "))));
			expect(firstSent >= 0 && firstSent < kModerationMs, QStringLiteral("F-07: first message not sent at once"));
			expect(heldSent >= 1400 && heldSent <= 2100,
			       QStringLiteral("F-07: held message sent at %1 ms, expected about 1500").arg(heldSent));
			expect(o->value(QStringLiteral("heldSentWithoutPicture")).toBool(),
			       QStringLiteral("F-07: held message not sent without its picture"));
			expect(patchMs >= 0 && patchMs < kModerationMs && o->value(QStringLiteral("snapshotHasPicture")).toBool(),
			       QStringLiteral("F-07: picture patch missing or slow (%1 ms)").arg(patchMs));
			expect(pageAll, QStringLiteral("uncertain: F-07 page not readable in every frame"));
			expect(!(removedShown & 0xffff) && !cameBack, QStringLiteral("F-07: a removed message was shown"));
			expect(!(removedShown & (1u << 31)), QStringLiteral("F-07: a picture showed before it was known"));
			expect(heldShownMs >= 1300, QStringLiteral("F-07: held message shown at %1 ms").arg(heldShownMs));
			expect(pictureShownMs >= 0 && pictureShownMs < 1000,
			       QStringLiteral("F-07: picture shown %1 ms after it arrived").arg(pictureShownMs));
			expect(last.page && last.on == 0, QStringLiteral("F-07: page not empty after the clear"));
			(*d)[QStringLiteral("moderation")] = *o;
			next();
		});
	});

	// Leave things as they were: the scene, the look and the overlay copy.
	chain->then([=](auto next) {
		QString err;
		ov->qaHoldSnapshots(false);
		if (!previousScene.isEmpty())
			eng->selectScene(previousScene);
		if (!scene->isEmpty())
			eng->removeScene(*scene, &err);
		ov->resetLook();
		for (auto it = previousLook.begin(); it != previousLook.end(); ++it)
			ov->setLookValue(it.key(), it.value());
		if (previousSource.isEmpty() || QDir(previousSource) == QDir(probe) ||
		    !QFile::exists(QDir(previousSource).filePath(QStringLiteral("script.js"))))
			return next();
		ov->setUp(previousSource, this, [=](bool ok, const QString &error) {
			(*d)[QStringLiteral("previousCopyRestored")] = ok;
			expect(ok, QStringLiteral("previous overlay copy not restored: %1").arg(error));
			next();
		});
	});
	chain->done = [=]() {
		if (problems->isEmpty())
			pass(QStringLiteral("Overlay pages converge after reload and new sources; moderation never waits"), *d);
		else
			fail(problems->join(QStringLiteral("; ")), *d);
	};
	chain->run();
}

} // namespace spindle::qa

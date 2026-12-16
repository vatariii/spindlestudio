// SPDX-License-Identifier: GPL-2.0-or-later
//
// QA: Spindle Studio against Spindle's real control server, end to end.
//
// The script names a Python interpreter and Spindle's tools/studio_control_harness.py. The
// harness runs Spindle's own control server (spindle/control) and request service on a test
// pipe name (Vatari.Spindle.control-test.<uuid>) with a temporary database, Spindle's own
// CommandEngine and a stub catalog; a spy stands in for the delivery worker. Nothing reaches
// Twitch chat, Apple Music, a music player or a real Spindle profile. Every change below is made
// through Studio's Music page (buttons, menus, dialogs) or Studio's control client, and checked
// both in what Studio shows and in Spindle's own store.
#include "qa/QaRunner.hpp"

#include "music/SpindleControl.hpp"
#include "ui/MainWindow.hpp"
#include "ui/music/MusicPage.hpp"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QProcess>
#include <QPushButton>
#include <QSpinBox>
#include <QToolButton>
#include <QUuid>
#include <QScrollArea>

#include <deque>
#include <functional>
#include <memory>

namespace spindle::qa {

namespace {

// Scrolls the nearest scroll area holding the widget (the Music page's tabs scroll, not the page).
void reveal(QWidget *widget, int yMargin)
{
	for (QWidget *p = widget ? widget->parentWidget() : nullptr; p; p = p->parentWidget())
		if (auto *scroll = qobject_cast<QScrollArea *>(p)) {
			scroll->ensureWidgetVisible(widget, 0, yMargin);
			return;
		}
}

struct Steps : std::enable_shared_from_this<Steps> {
	QVector<std::function<void(std::function<void()>)>> list;
	std::function<void()> done;
	int index = 0;
	bool stopped = false;
	void then(std::function<void(std::function<void()>)> s) { list.append(std::move(s)); }
	void run()
	{
		if (stopped || index >= list.size()) {
			if (done) {
				auto d = std::move(done);
				done = nullptr;
				d();
			}
			return;
		}
		auto s = list.at(index++);
		auto self = shared_from_this();
		s([self]() { QTimer::singleShot(0, [self]() { self->run(); }); });
	}
};

// The harness process: the first stdout line names the pipe; every command gets one JSON line.
struct Harness {
	QProcess *proc = nullptr;
	QByteArray buffer;
	QJsonObject hello;
	std::deque<std::function<void(const QJsonObject &)>> waiting;
	QStringList errors;

	void feed()
	{
		buffer += proc->readAllStandardOutput();
		int nl;
		while ((nl = buffer.indexOf('\n')) >= 0) {
			const QByteArray line = buffer.left(nl).trimmed();
			buffer.remove(0, nl + 1);
			if (line.isEmpty())
				continue;
			const QJsonObject o = QJsonDocument::fromJson(line).object();
			if (hello.isEmpty() && o.contains(QStringLiteral("pipe"))) {
				hello = o;
				continue;
			}
			if (!waiting.empty()) {
				auto cb = std::move(waiting.front());
				waiting.pop_front();
				cb(o);
			}
		}
	}
	void ask(const QString &cmd, std::function<void(const QJsonObject &)> then)
	{
		waiting.push_back(std::move(then));
		proc->write(cmd.toUtf8() + '\n');
	}
};

const music::ControlItem *itemWith(const music::SpindleControl *c, const QString &titlePart)
{
	for (const music::ControlItem &i : c->snapshot().items)
		if (i.title.contains(titlePart, Qt::CaseInsensitive))
			return &i;
	return nullptr;
}

QString stateOf(const music::SpindleControl *c, const QString &titlePart)
{
	const music::ControlItem *i = itemWith(c, titlePart);
	return i ? i->state : QString();
}

QJsonObject rowOf(const QJsonObject &rows, const QString &title)
{
	for (const QJsonValue &v : rows.value(QStringLiteral("rows")).toArray())
		if (v.toObject().value(QStringLiteral("title")).toString().contains(title, Qt::CaseInsensitive))
			return v.toObject();
	return {};
}

// The menu entry of one request's row on the Music page (rows are rebuilt on every snapshot).
QAction *rowAction(ui::MusicPage *page, const QString &id, const QString &text)
{
	for (QFrame *row : page->findChildren<QFrame *>(QStringLiteral("SpindleControlRow"))) {
		if (row->property("requestId").toString() != id)
			continue;
		for (QToolButton *b : row->findChildren<QToolButton *>())
			if (QMenu *m = b->menu())
				for (QAction *a : m->actions())
					if (a->text() == text)
						return a;
	}
	return nullptr;
}

QString rowChip(ui::MusicPage *page, const QString &id)
{
	for (QFrame *row : page->findChildren<QFrame *>(QStringLiteral("SpindleControlRow")))
		if (row->property("requestId").toString() == id) {
			QStringList texts;
			for (QLabel *l : row->findChildren<QLabel *>())
				texts << l->text();
			return texts.join(QLatin1Char('|'));
		}
	return {};
}

// Waits for the reply to the next change of one kind, however it was sent (UI or client).
void awaitActionReply(music::SpindleControl *c, const QString &action, int timeoutMs,
		      std::function<void(const music::ControlReply &)> then)
{
	auto done = std::make_shared<bool>(false);
	auto conn = std::make_shared<QMetaObject::Connection>();
	*conn = QObject::connect(c, &music::SpindleControl::replied, c, [=](const music::ControlReply &r) {
		if (*done || r.action != action)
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
		r.action = action;
		r.result = QStringLiteral("timeout");
		then(r);
	});
}

} // namespace

void QaRunner::stepSpindleE2E()
{
	using State = music::SpindleControl::State;
	const QString python = m_script.value(QStringLiteral("spindlePython")).toString();
	const QString harnessPath = m_script.value(QStringLiteral("spindleHarness")).toString();
	if (python.isEmpty() || harnessPath.isEmpty() || !QFile::exists(python) || !QFile::exists(harnessPath))
		return skip(QStringLiteral("No spindlePython/spindleHarness: this check needs a Spindle checkout with its "
					   "control server"));
	m_watchdog.start(200000);
	music::SpindleControl *c = m_window->spindleControl();
	ui::MusicPage *page = m_window->musicPage();
	if (!c || !page)
		return fail(QStringLiteral("Spindle control client or Music page missing"));

	auto d = std::make_shared<QJsonObject>();
	auto problems = std::make_shared<QStringList>();
	auto expect = [problems](bool ok, const QString &what) {
		if (!ok)
			problems->append(what);
		return ok;
	};
	auto steps = std::make_shared<Steps>();
	auto h = std::make_shared<Harness>();
	const QString originalPipe = c->pipeName();
	const void *viewer = this;
	auto ids = std::make_shared<QHash<QString, QString>>(); // title part -> protocol id
	auto revisions = std::make_shared<QJsonArray>();

	h->proc = new QProcess(this);
	h->proc->setProgram(python);
	h->proc->setArguments({QStringLiteral("-I"), harnessPath, QStringLiteral("--seconds"), QStringLiteral("240")});
	h->proc->setProcessChannelMode(QProcess::SeparateChannels);
	connect(h->proc, &QProcess::readyReadStandardOutput, this, [h]() { h->feed(); });

	auto awaitAction = [c](const QString &action, int timeoutMs, std::function<void(const music::ControlReply &)> then) {
		awaitActionReply(c, action, timeoutMs, std::move(then));
	};
	auto replyJson = [](const music::ControlReply &r) {
		return QJsonObject{{QStringLiteral("result"), r.result},
				   {QStringLiteral("reason"), r.reason.left(200)},
				   {QStringLiteral("duplicate"), r.duplicate},
				   {QStringLiteral("revision"), double(r.revision)}};
	};
	// Clicks a confirmation (or any modal dialog) shortly after it opens.
	auto acceptNextDialog = [this](std::function<void(QDialog *)> fill = {}) {
		QTimer::singleShot(450, this, [fill]() {
			auto *dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget());
			if (!dlg)
				return;
			if (fill)
				fill(dlg);
			dlg->accept();
		});
	};
	// Triggers one row's menu entry and waits for Spindle's answer.
	auto viaMenu = [=](const QString &title, const QString &entry, const QString &action, bool confirmFirst,
			   std::function<void(const music::ControlReply &)> then) {
		QAction *a = rowAction(page, ids->value(title), entry);
		if (!expect(a && a->isEnabled(), QStringLiteral("menu entry \"%1\" for %2 missing or disabled").arg(entry, title))) {
			music::ControlReply none;
			none.result = QStringLiteral("not sent");
			return then(none);
		}
		awaitAction(action, 8000, then);
		if (confirmFirst)
			acceptNextDialog();
		a->trigger();
	};
	auto waitState = [=](const QString &title, const QString &state, int ms, std::function<void(bool)> then) {
		waitFor([c, title, state]() { return stateOf(c, title) == state; }, ms, then);
	};

	// --- the harness starts; Studio connects to it ----------------------------------------------
	steps->then([=](auto next) {
		h->proc->start();
		waitFor([h]() { return !h->hello.isEmpty() || h->proc->state() == QProcess::NotRunning; }, 20000, [=](bool) {
			const QString pipe = h->hello.value(QStringLiteral("pipe")).toString();
			if (!expect(pipe.startsWith(QLatin1String("Vatari.Spindle.control-test.")),
				    QStringLiteral("harness did not start on a test pipe name: %1")
					    .arg(QString::fromUtf8(h->proc->readAllStandardError()).left(400)))) {
				steps->stopped = true;
				return next();
			}
			(*d)[QStringLiteral("pipeIsTestName")] = true;
			(*d)[QStringLiteral("productionPipeUntouched")] = pipe != music::SpindleControl::productionPipeName();
			c->setPipeName(pipe);
			c->setWanted(viewer, true);
			m_window->showPage(QStringLiteral("music"));
			waitFor([c]() { return c->state() == State::Connected && c->snapshot().valid; }, 15000, [=](bool ok) {
				const music::ControlSnapshot &s = c->snapshot();
				if (!expect(ok, QStringLiteral("Studio did not connect to Spindle's control server (state %1: %2)")
							.arg(c->stateText(), c->detail()))) {
					steps->stopped = true;
					return next();
				}
				expect(c->isSpindleTestPipe(), QStringLiteral("client does not see a Spindle test pipe"));
				expect(s.provider == QLatin1String("Apple Music"), QStringLiteral("provider is not Apple Music"));
				expect(!s.sessionEpoch.isEmpty() && s.revision >= 1, QStringLiteral("no epoch or revision"));
				expect(!s.contentPolicySupported, QStringLiteral("Spindle claims an explicit-content setting"));
				auto *policy = page->findChild<QComboBox *>(QStringLiteral("SpindlePolicy"));
				expect(policy && !policy->isVisible(),
				       QStringLiteral("explicit-content control shown though Spindle has no such setting"));
				expect(s.perUserMin == 1 && s.perUserMax == 15 && s.queueMin == 1 && s.queueMax == 200,
				       QStringLiteral("limit ranges are not Spindle's (%1-%2, %3-%4)")
					       .arg(s.perUserMin).arg(s.perUserMax).arg(s.queueMin).arg(s.queueMax));
				(*d)[QStringLiteral("connected")] = QJsonObject{{QStringLiteral("revision"), double(s.revision)},
										{QStringLiteral("perUser"), s.perUserLimit},
										{QStringLiteral("queueMax"), s.queueLimit},
										{QStringLiteral("requestsEnabled"), s.requestsEnabled}};
				next();
			});
		});
	});

	// --- viewers' requests appear in Spindle's order --------------------------------------------
	steps->then([=](auto next) {
		h->ask(QStringLiteral("seed"), [=](const QJsonObject &) {
			waitFor([c]() { return c->snapshot().activeCount() == 4; }, 6000, [=](bool ok) {
				expect(ok, QStringLiteral("the four seeded requests did not reach Studio"));
				QStringList order;
				for (const music::ControlItem &i : c->snapshot().items) {
					order << i.title;
					for (const QString &t : {QStringLiteral("Glass Harbor"), QStringLiteral("Paper Satellites"),
								 QStringLiteral("Slow Orbit"), QStringLiteral("Northbound")})
						if (i.title == t)
							ids->insert(t, i.id);
				}
				expect(order.mid(0, 4) == QStringList{QStringLiteral("Glass Harbor"), QStringLiteral("Paper Satellites"),
								     QStringLiteral("Slow Orbit"), QStringLiteral("Northbound")},
				       QStringLiteral("queue order differs from Spindle's: %1").arg(order.join(QStringLiteral(", "))));
				const music::ControlItem *g = itemWith(c, QStringLiteral("Glass Harbor"));
				expect(g && g->requester == QLatin1String("mossbyte") && g->state == QLatin1String("queued") &&
					       g->position == 1,
				       QStringLiteral("first request not shown as mossbyte's, in line, position 1"));
				next();
			});
		});
	});

	// --- the streamer adds a song through the Music page ----------------------------------------
	steps->then([=](auto next) {
		auto *add = page->findChild<QPushButton *>(QStringLiteral("SpindleAdd"));
		if (!expect(add && add->isEnabled(), QStringLiteral("Add a song button missing or disabled")))
			return next();
		awaitAction(QStringLiteral("request.add"), 10000, [=](const music::ControlReply &r) {
			(*d)[QStringLiteral("addReply")] = replyJson(r);
			expect(r.accepted(), QStringLiteral("Spindle did not accept the add: %1 %2").arg(r.result, r.reason));
			waitFor([c]() { return itemWith(c, QStringLiteral("Lighthouse Tape")) != nullptr; }, 4000, [=](bool) {
				const music::ControlItem *i = itemWith(c, QStringLiteral("Lighthouse Tape"));
				expect(i && i->streamer && i->state == QLatin1String("queued") && i->position == 5,
				       QStringLiteral("added song not shown as the streamer's, in line, last"));
				if (i)
					ids->insert(QStringLiteral("Lighthouse Tape"), i->id);
				h->ask(QStringLiteral("rows"), [=](const QJsonObject &rows) {
					const QJsonObject row = rowOf(rows, QStringLiteral("Lighthouse Tape"));
					expect(row.value(QStringLiteral("status")).toString() == QLatin1String("pending"),
					       QStringLiteral("the add is not a pending request in Spindle's store"));
					(*d)[QStringLiteral("storeRowsAfterAdd")] = rows.value(QStringLiteral("rows")).toArray().size();
					next();
				});
			});
		});
		acceptNextDialog([this, d](QDialog *dlg) {
			if (auto *t = dlg->findChild<QLineEdit *>(QStringLiteral("AddSongTitle")))
				t->setText(QStringLiteral("Lighthouse Tape"));
			if (auto *a = dlg->findChild<QLineEdit *>(QStringLiteral("AddSongArtist")))
				a->setText(QStringLiteral("Northern Static"));
			(*d)[QStringLiteral("shotAdd")] = shot(dlg, QStringLiteral("spindle-e2e-add"));
		});
		add->click();
	});

	// --- Spindle's own rules answer: duplicate, and a query that would switch requests ------------
	steps->then([=](auto next) {
		awaitAction(QStringLiteral("request.add"), 8000, [=](const music::ControlReply &r) {
			(*d)[QStringLiteral("duplicateReply")] = replyJson(r);
			expect(r.result == QLatin1String("rejected") && !r.reason.isEmpty(),
			       QStringLiteral("the same song again was not rejected by Spindle's duplicate rule"));
			awaitAction(QStringLiteral("request.add"), 8000, [=](const music::ControlReply &r2) {
				(*d)[QStringLiteral("offQueryReply")] = replyJson(r2);
				expect(r2.result == QLatin1String("rejected"), QStringLiteral("an add of \"off\" was not refused"));
				h->ask(QStringLiteral("settings"), [=](const QJsonObject &s) {
					expect(s.value(QStringLiteral("requestsEnabled")).toBool(),
					       QStringLiteral("an add of \"off\" switched requests off"));
					next();
				});
			});
			c->send(QStringLiteral("request.add"), QJsonObject{{QStringLiteral("title"), QStringLiteral("off")}});
		});
		c->send(QStringLiteral("request.add"), QJsonObject{{QStringLiteral("title"), QStringLiteral("Lighthouse Tape")},
								   {QStringLiteral("artist"), QStringLiteral("Northern Static")}});
	});

	// --- delivery states as Spindle's worker would set them; what each row offers ------------------
	steps->then([=](auto next) {
		const QString r2 = ids->value(QStringLiteral("Paper Satellites")).mid(1);
		const QString r3 = ids->value(QStringLiteral("Slow Orbit")).mid(1);
		const QString r4 = ids->value(QStringLiteral("Northbound")).mid(1);
		h->ask(QStringLiteral("state %1 queued verified").arg(r2), [=](const QJsonObject &) {
			h->ask(QStringLiteral("state %1 verifying add_in_flight uncertain 1").arg(r3), [=](const QJsonObject &) {
				h->ask(QStringLiteral("state %1 pending set_aside").arg(r4), [=](const QJsonObject &) {
					waitFor([c]() {
						return stateOf(c, QStringLiteral("Paper Satellites")) == QLatin1String("in_player") &&
						       stateOf(c, QStringLiteral("Slow Orbit")) == QLatin1String("uncertain") &&
						       stateOf(c, QStringLiteral("Northbound")) == QLatin1String("needs_look");
					},
						5000, [=](bool ok) {
							expect(ok, QStringLiteral("delivery states did not reach Studio (%1, %2, %3)")
									   .arg(stateOf(c, QStringLiteral("Paper Satellites")),
										stateOf(c, QStringLiteral("Slow Orbit")),
										stateOf(c, QStringLiteral("Northbound"))));
							const music::ControlItem *n = itemWith(c, QStringLiteral("Northbound"));
							expect(n && n->notSent, QStringLiteral("set-aside request not marked as not sent"));
							QTimer::singleShot(150, this, [=]() {
								const QString id4 = ids->value(QStringLiteral("Northbound"));
								const QString id3 = ids->value(QStringLiteral("Slow Orbit"));
								const QString id2 = ids->value(QStringLiteral("Paper Satellites"));
								expect(rowChip(page, id4).contains(QStringLiteral("Set aside")),
								       QStringLiteral("set-aside row not labelled Set aside"));
								auto enabled = [&](const QString &id, const QString &text) {
									QAction *a = rowAction(page, id, text);
									return a && a->isEnabled();
								};
								QJsonObject offers{
									{QStringLiteral("setAsideRecheck"), enabled(id4, QStringLiteral("Re-check delivery"))},
									{QStringLiteral("setAsideRemove"), enabled(id4, QStringLiteral("Remove from Spindle's list…"))},
									{QStringLiteral("setAsideResolve"), enabled(id4, QStringLiteral("It is not in the player"))},
									{QStringLiteral("uncertainRecheck"), enabled(id3, QStringLiteral("Re-check delivery"))},
									{QStringLiteral("uncertainResolve"), enabled(id3, QStringLiteral("It is not in the player"))},
									{QStringLiteral("uncertainRemove"), enabled(id3, QStringLiteral("Remove from Spindle's list…"))},
									{QStringLiteral("inPlayerMarkPlayed"), enabled(id2, QStringLiteral("Mark played"))},
									{QStringLiteral("inPlayerCancel"), enabled(id2, QStringLiteral("Cancel request"))}};
								(*d)[QStringLiteral("rowOffers")] = offers;
								expect(!offers.value(QStringLiteral("setAsideRecheck")).toBool() &&
									       offers.value(QStringLiteral("setAsideRemove")).toBool() &&
									       !offers.value(QStringLiteral("setAsideResolve")).toBool() &&
									       offers.value(QStringLiteral("uncertainRecheck")).toBool() &&
									       offers.value(QStringLiteral("uncertainResolve")).toBool() &&
									       !offers.value(QStringLiteral("uncertainRemove")).toBool() &&
									       offers.value(QStringLiteral("inPlayerMarkPlayed")).toBool() &&
									       !offers.value(QStringLiteral("inPlayerCancel")).toBool(),
								       QStringLiteral("row menus offer actions Spindle would refuse"));
								for (QFrame *row : page->findChildren<QFrame *>(QStringLiteral("SpindleControlRow")))
									if (row->property("requestId").toString() == id2) {
										reveal(row, 260);
										break;
									}
								QTimer::singleShot(150, this, [=]() {
									(*d)[QStringLiteral("shotQueue")] =
										shot(m_window, QStringLiteral("spindle-e2e-queue"));
									next();
								});
							});
						});
				});
			});
		});
	});

	// --- mark played, re-check, resolve, remove, cancel: each through the row's menu -----------------
	steps->then([=](auto next) {
		viaMenu(QStringLiteral("Paper Satellites"), QStringLiteral("Mark played"), QStringLiteral("request.markPlayed"),
			false, [=](const music::ControlReply &r) {
				(*d)[QStringLiteral("markPlayed")] = replyJson(r);
				expect(r.accepted(), QStringLiteral("mark played not accepted: %1").arg(r.reason));
				waitState(QStringLiteral("Paper Satellites"), QStringLiteral("played"), 4000, [=](bool ok) {
					expect(ok, QStringLiteral("played request not shown as played"));
					next();
				});
			});
	});
	steps->then([=](auto next) {
		h->ask(QStringLiteral("settings"), [=](const QJsonObject &before) {
			const int wakes = before.value(QStringLiteral("wakes")).toInt();
			viaMenu(QStringLiteral("Slow Orbit"), QStringLiteral("Re-check delivery"), QStringLiteral("request.retry"), false,
				[=](const music::ControlReply &r) {
					(*d)[QStringLiteral("recheck")] = replyJson(r);
					expect(r.accepted(), QStringLiteral("re-check not accepted: %1").arg(r.reason));
					h->ask(QStringLiteral("settings"), [=](const QJsonObject &after) {
						const int woke = after.value(QStringLiteral("wakes")).toInt() - wakes;
						(*d)[QStringLiteral("recheckWorkerWakes")] = woke;
						expect(woke >= 1, QStringLiteral("re-check did not wake Spindle's delivery worker"));
						next();
					});
				});
		});
	});
	steps->then([=](auto next) {
		waitFor([c]() { return stateOf(c, QStringLiteral("Slow Orbit")) == QLatin1String("uncertain") ||
				       stateOf(c, QStringLiteral("Slow Orbit")) == QLatin1String("confirming"); },
			4000, [=](bool) {
				viaMenu(QStringLiteral("Slow Orbit"), QStringLiteral("It is not in the player"),
					QStringLiteral("request.resolve"), false, [=](const music::ControlReply &r) {
						(*d)[QStringLiteral("resolve")] = replyJson(r);
						expect(r.accepted(), QStringLiteral("resolve not accepted: %1").arg(r.reason));
						waitState(QStringLiteral("Slow Orbit"), QStringLiteral("removed"), 4000, [=](bool ok) {
							expect(ok, QStringLiteral("resolved request still on the list"));
							next();
						});
					});
			});
	});
	steps->then([=](auto next) {
		viaMenu(QStringLiteral("Northbound"), QStringLiteral("Remove from Spindle's list…"), QStringLiteral("request.remove"),
			true, [=](const music::ControlReply &r) {
				(*d)[QStringLiteral("removeSetAside")] = replyJson(r);
				expect(r.accepted(), QStringLiteral("removing a set-aside request not accepted: %1").arg(r.reason));
				waitState(QStringLiteral("Northbound"), QStringLiteral("cancelled"), 4000, [=](bool ok) {
					expect(ok, QStringLiteral("removed set-aside request not shown as cancelled"));
					next();
				});
			});
	});
	steps->then([=](auto next) {
		viaMenu(QStringLiteral("Glass Harbor"), QStringLiteral("Cancel request"), QStringLiteral("request.cancel"), true,
			[=](const music::ControlReply &r) {
				(*d)[QStringLiteral("cancel")] = replyJson(r);
				expect(r.accepted(), QStringLiteral("cancel not accepted: %1").arg(r.reason));
				waitState(QStringLiteral("Glass Harbor"), QStringLiteral("cancelled"), 4000, [=](bool ok) {
					expect(ok, QStringLiteral("cancelled request not shown as cancelled"));
					h->ask(QStringLiteral("rows"), [=](const QJsonObject &rows) {
						QJsonObject statuses;
						for (const QString &t : {QStringLiteral("Glass Harbor"), QStringLiteral("Paper Satellites"),
									 QStringLiteral("Slow Orbit"), QStringLiteral("Northbound"),
									 QStringLiteral("Lighthouse Tape")})
							statuses[t] = rowOf(rows, t).value(QStringLiteral("status")).toString();
						(*d)[QStringLiteral("storeStatuses")] = statuses;
						expect(statuses.value(QStringLiteral("Glass Harbor")).toString() == QLatin1String("removed") &&
							       statuses.value(QStringLiteral("Paper Satellites")).toString() == QLatin1String("played") &&
							       statuses.value(QStringLiteral("Slow Orbit")).toString() == QLatin1String("removed") &&
							       statuses.value(QStringLiteral("Northbound")).toString() == QLatin1String("removed") &&
							       statuses.value(QStringLiteral("Lighthouse Tape")).toString() == QLatin1String("pending"),
						       QStringLiteral("Spindle's store does not match the actions taken"));
						next();
					});
				});
			});
	});

	// --- requests on/off and limits through the page ----------------------------------------------
	steps->then([=](auto next) {
		auto *toggle = page->findChild<QPushButton *>(QStringLiteral("SpindleRequestsToggle"));
		if (!expect(toggle && toggle->isEnabled() && toggle->isChecked(), QStringLiteral("requests toggle not usable")))
			return next();
		awaitAction(QStringLiteral("requests.setEnabled"), 8000, [=](const music::ControlReply &r) {
			(*d)[QStringLiteral("requestsOff")] = replyJson(r);
			expect(r.accepted(), QStringLiteral("requests off not accepted: %1").arg(r.reason));
			h->ask(QStringLiteral("settings"), [=](const QJsonObject &s) {
				expect(!s.value(QStringLiteral("requestsEnabled")).toBool(), QStringLiteral("Spindle still takes requests"));
				waitFor([c, toggle]() { return !c->snapshot().requestsEnabled && !toggle->isChecked(); }, 4000, [=](bool ok) {
					expect(ok && toggle->text() == QLatin1String("Requests off"),
					       QStringLiteral("page does not show requests off"));
					awaitAction(QStringLiteral("requests.setEnabled"), 8000, [=](const music::ControlReply &r2) {
						expect(r2.accepted(), QStringLiteral("requests on not accepted"));
						h->ask(QStringLiteral("settings"), [=](const QJsonObject &s2) {
							expect(s2.value(QStringLiteral("requestsEnabled")).toBool(),
							       QStringLiteral("requests did not come back on"));
							next();
						});
					});
					toggle->click();
				});
			});
		});
		toggle->click();
	});
	steps->then([=](auto next) {
		auto *limits = page->findChild<QPushButton *>(QStringLiteral("SpindleLimits"));
		if (!expect(limits && limits->isEnabled(), QStringLiteral("Limits button not usable")))
			return next();
		awaitAction(QStringLiteral("limits.set"), 8000, [=](const music::ControlReply &r) {
			(*d)[QStringLiteral("limits")] = replyJson(r);
			expect(r.accepted(), QStringLiteral("limits not accepted: %1").arg(r.reason));
			h->ask(QStringLiteral("settings"), [=](const QJsonObject &s) {
				expect(s.value(QStringLiteral("perUser")).toInt() == 3 && s.value(QStringLiteral("queueMax")).toInt() == 25,
				       QStringLiteral("Spindle's limits are not 3 and 25"));
				awaitAction(QStringLiteral("limits.set"), 8000, [=](const music::ControlReply &r2) {
					(*d)[QStringLiteral("limitsZero")] = replyJson(r2);
					expect(r2.result == QLatin1String("rejected") && !r2.reason.isEmpty(),
					       QStringLiteral("a limit of 0 was not rejected with Spindle's ranges"));
					awaitAction(QStringLiteral("content.setPolicy"), 8000, [=](const music::ControlReply &r3) {
						(*d)[QStringLiteral("contentPolicy")] = replyJson(r3);
						expect(r3.result == QLatin1String("unavailable"),
						       QStringLiteral("content policy not answered unavailable"));
						next();
					});
					c->send(QStringLiteral("content.setPolicy"), QJsonObject{{QStringLiteral("policy"), QStringLiteral("block")}});
				});
				c->send(QStringLiteral("limits.set"), QJsonObject{{QStringLiteral("perUser"), 0}});
			});
		});
		acceptNextDialog([this, d, expect](QDialog *dlg) {
			auto *per = dlg->findChild<QSpinBox *>(QStringLiteral("LimitsPerUser"));
			auto *queue = dlg->findChild<QSpinBox *>(QStringLiteral("LimitsQueue"));
			expect(per && queue && per->minimum() == 1 && per->maximum() == 15 && per->specialValueText().isEmpty() &&
				       queue->minimum() == 1 && queue->maximum() == 200,
			       QStringLiteral("limits dialog does not use Spindle's ranges"));
			if (per)
				per->setValue(3);
			if (queue)
				queue->setValue(25);
			(*d)[QStringLiteral("shotLimits")] = shot(dlg, QStringLiteral("spindle-e2e-limits"));
		});
		limits->click();
	});

	// --- revision, idempotency and the single lease --------------------------------------------------
	steps->then([=](auto next) {
		const QString id = ids->value(QStringLiteral("Lighthouse Tape"));
		const qint64 stale = c->snapshot().revision - 1;
		awaitAction(QStringLiteral("request.cancel"), 8000, [=](const music::ControlReply &r) {
			(*d)[QStringLiteral("staleRevision")] = replyJson(r);
			expect(r.result == QLatin1String("conflict"), QStringLiteral("a stale revision was not a conflict"));
			const QString key = QStringLiteral("qa-e2e-") + QUuid::createUuid().toString(QUuid::Id128);
			awaitAction(QStringLiteral("request.cancel"), 8000, [=](const music::ControlReply &first) {
				expect(first.accepted() && !first.duplicate, QStringLiteral("cancel with a new key not accepted"));
				awaitAction(QStringLiteral("request.cancel"), 8000, [=](const music::ControlReply &again) {
					(*d)[QStringLiteral("repeatKey")] = replyJson(again);
					expect(again.accepted() && again.duplicate,
					       QStringLiteral("a repeated idempotency key was not answered as a duplicate"));
					next();
				});
				c->send(QStringLiteral("request.cancel"), QJsonObject{{QStringLiteral("id"), id}}, key);
			});
			c->send(QStringLiteral("request.cancel"), QJsonObject{{QStringLiteral("id"), id}}, key);
		});
		c->send(QStringLiteral("request.cancel"), QJsonObject{{QStringLiteral("id"), id}}, QString(), stale);
	});
	steps->then([=](auto next) {
		auto *other = new music::SpindleControl(this);
		other->setPipeName(c->pipeName());
		other->setWanted(viewer, true);
		waitFor([other]() { return other->state() == State::ReadOnly && other->snapshot().valid; }, 8000, [=](bool ok) {
			(*d)[QStringLiteral("secondClient")] = other->stateText();
			expect(ok && !other->canChange(), QStringLiteral("a second client was not kept read-only"));
			expect(c->state() == State::Connected, QStringLiteral("the first client lost its lease"));
			other->setWanted(viewer, false);
			other->deleteLater();
			after(300, [=]() {
				reveal(page->findChild<QPushButton *>(QStringLiteral("SpindleAdd")), 200);
				after(150, [=]() {
					(*d)[QStringLiteral("shotConnected")] = shot(m_window, QStringLiteral("spindle-e2e-connected"));
					next();
				});
			});
		});
	});

	// --- Spindle closes: Studio drops to read-only and sends nothing -------------------------------------
	steps->then([=](auto next) {
		h->ask(QStringLiteral("quit"), [=](const QJsonObject &bye) {
			(*d)[QStringLiteral("harnessBye")] = bye;
			expect(bye.value(QStringLiteral("stopped")).toBool() && bye.value(QStringLiteral("dirRemoved")).toBool(),
			       QStringLiteral("Spindle's control server did not stop cleanly or left its temporary folder"));
			waitFor([c]() { return c->state() != State::Connected; }, 6000, [=](bool ok) {
				auto *add = page->findChild<QPushButton *>(QStringLiteral("SpindleAdd"));
				expect(ok && add && !add->isEnabled() && !c->canChange(),
				       QStringLiteral("Studio still offers changes after Spindle closed"));
				// Spindle's settings are no longer known: the controls that show
				// them are hidden, not left with stale values.
				expect(add && !add->isVisibleTo(page),
				       QStringLiteral("Spindle's controls still show after Spindle closed"));
				(*d)[QStringLiteral("afterClose")] = c->stateText();
				after(200, [=]() {
					(*d)[QStringLiteral("shotClosed")] = shot(m_window, QStringLiteral("spindle-e2e-closed"));
					next();
				});
			});
		});
	});

	steps->done = [=]() {
		c->setWanted(viewer, false);
		c->setPipeName(originalPipe);
		if (h->proc->state() != QProcess::NotRunning) {
			h->proc->closeWriteChannel();
			if (!h->proc->waitForFinished(5000))
				h->proc->kill(); // only the harness this step started
		}
		(*d)[QStringLiteral("problems")] = QJsonArray::fromStringList(*problems);
		(*d)[QStringLiteral("harnessStderr")] = QString::fromUtf8(h->proc->readAllStandardError()).right(600);
		if (problems->isEmpty())
			pass(QStringLiteral("Studio drove Spindle's real control server end to end (temporary database, stub "
					    "catalog): add, duplicate and \"off\" refusals, delivery states, mark played, re-check, "
					    "resolve, remove, cancel, requests on/off, limits, stale revision, repeated key, "
					    "read-only second client, and Spindle closing"),
			     *d);
		else
			fail(problems->first(), *d);
	};
	steps->run();
}

} // namespace spindle::qa

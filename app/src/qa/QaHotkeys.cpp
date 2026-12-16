// SPDX-License-Identifier: GPL-2.0-or-later
//
// Stage 4 QA: global hotkeys. Uses keys no keyboard layout or program is
// likely to need (Ctrl+Alt+Shift+F21..F24) and never synthesises keyboard
// input: a key press is stood in for by the WM_HOTKEY message Windows would
// post to the hotkey window. Registration itself is real, including a real
// conflict (the QA registers a key first, as another program would).

#include "qa/QaRunner.hpp"

#include "alerts/AlertEngine.hpp"
#include "app/Studio.hpp"
#include "core/AppSettings.hpp"
#include "core/GlobalHotkeys.hpp"
#include "core/Paths.hpp"
#include "engine/BroadcastEngine.hpp"
#include "ui/BroadcastPage.hpp"
#include "ui/MainWindow.hpp"
#include "ui/SettingsPage.hpp"

#include <QCheckBox>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QMetaObject>

#include <memory>

#include <Windows.h>

namespace spindle::qa {

using namespace engine;

namespace {

const QString kToggle = QStringLiteral("Ctrl+Alt+Shift+F21");
const QString kTransition = QStringLiteral("Ctrl+Alt+Shift+F22");
const QString kNext = QStringLiteral("Ctrl+Alt+Shift+F23");
const QString kPause = QStringLiteral("Ctrl+Alt+Shift+F24");

QString stateName(GlobalHotkeys::State s)
{
	switch (s) {
	case GlobalHotkeys::State::Unbound: return QStringLiteral("unbound");
	case GlobalHotkeys::State::Off: return QStringLiteral("off");
	case GlobalHotkeys::State::Ready: return QStringLiteral("ready");
	case GlobalHotkeys::State::Paused: return QStringLiteral("paused");
	case GlobalHotkeys::State::Duplicate: return QStringLiteral("duplicate");
	case GlobalHotkeys::State::Refused: return QStringLiteral("refused");
	case GlobalHotkeys::State::InUse: return QStringLiteral("in use");
	case GlobalHotkeys::State::Failed: return QStringLiteral("failed");
	}
	return QString();
}

QKeySequenceEdit *editFor(QWidget *page, const QString &label)
{
	for (QKeySequenceEdit *e : page->findChildren<QKeySequenceEdit *>())
		if (e->accessibleName() == QStringLiteral("%1 hotkey").arg(label))
			return e;
	return nullptr;
}

} // namespace

void QaRunner::stepStage4Hotkeys()
{
	m_watchdog.start(60000);
	BroadcastEngine *eng = m_studio->engine();
	GlobalHotkeys *hk = m_window->hotkeys();
	auto d = std::make_shared<QJsonObject>();
	auto problems = std::make_shared<QStringList>();
	auto expect = [problems](bool ok, const QString &what) {
		if (!ok)
			problems->append(what);
		return ok;
	};
	if (!hk)
		return fail(QStringLiteral("no hotkey service"));
	m_window->broadcastPage()->setStudioMode(false);

	// --- keys that must be refused, and ones that may be used ---------------------------
	QJsonObject refusals;
	const QStringList refused = {QStringLiteral("A"), QStringLiteral("Shift+A"), QStringLiteral("F5"),
				     QStringLiteral("Ctrl+C"), QStringLiteral("Ctrl+R"), QStringLiteral("Ctrl+3"),
				     QStringLiteral("Meta+A"), QStringLiteral("Alt+F4"), QStringLiteral("Ctrl+Alt+Del"),
				     QStringLiteral("Ctrl+Shift+!"), QStringLiteral("Ctrl+Up"), QStringLiteral("Ctrl+Down"),
				     QStringLiteral("Ctrl+Left"), QStringLiteral("Ctrl+Shift+Right"), QStringLiteral("Ctrl+Home"),
				     QStringLiteral("Ctrl+PgDown"), QStringLiteral("Ctrl+Del")};
	for (const QString &k : refused) {
		const QString why = GlobalHotkeys::refusal(QKeySequence::fromString(k, QKeySequence::PortableText));
		refusals[k] = why;
		expect(!why.isEmpty(), QStringLiteral("%1 was not refused").arg(k));
	}
	const QStringList allowed = {QStringLiteral("Ctrl+Alt+F9"), QStringLiteral("F13"), QStringLiteral("Ctrl+Shift+F2"),
				     QStringLiteral("Alt+Num+5"), kToggle};
	for (const QString &k : allowed) {
		const QString why = GlobalHotkeys::refusal(QKeySequence::fromString(k, QKeySequence::PortableText));
		refusals[k] = why.isEmpty() ? QStringLiteral("allowed") : why;
		expect(why.isEmpty(), QStringLiteral("%1 was refused: %2").arg(k, why));
	}
	(*d)[QStringLiteral("refusals")] = refusals;

	// --- off by default: set but nothing registered --------------------------------------
	hk->configure(false, {{QStringLiteral("studio.toggle"), kToggle}});
	expect(hk->registeredCount() == 0 && hk->status(QStringLiteral("studio.toggle")).state == GlobalHotkeys::State::Off,
	       QStringLiteral("a hotkey registered while global hotkeys are off"));

	// --- two actions on one key: neither registers ----------------------------------------
	hk->configure(true, {{QStringLiteral("studio.toggle"), kToggle}, {QStringLiteral("studio.cut"), kToggle}});
	(*d)[QStringLiteral("duplicate")] = stateName(hk->status(QStringLiteral("studio.cut")).state);
	expect(hk->registeredCount() == 0 &&
		       hk->status(QStringLiteral("studio.toggle")).state == GlobalHotkeys::State::Duplicate &&
		       hk->status(QStringLiteral("studio.cut")).state == GlobalHotkeys::State::Duplicate,
	       QStringLiteral("a duplicate key was registered"));

	// --- a key another program holds ----------------------------------------------------------
	const int qaId = 0x5FF0;
	const bool held = RegisterHotKey(nullptr, qaId, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, VK_F22);
	hk->configure(true, {{QStringLiteral("studio.transition"), kTransition}});
	(*d)[QStringLiteral("conflictHeldByQa")] = held;
	(*d)[QStringLiteral("conflict")] = hk->status(QStringLiteral("studio.transition")).text;
	if (held) {
		expect(hk->status(QStringLiteral("studio.transition")).state == GlobalHotkeys::State::InUse,
		       QStringLiteral("a key held by another registration was not reported in use: %1")
			       .arg(hk->status(QStringLiteral("studio.transition")).text));
		UnregisterHotKey(nullptr, qaId);
	}
	hk->configure(false, {});

	// --- through Settings: turn on, set four keys ---------------------------------------------
	m_window->showPage(QStringLiteral("settings"));
	m_window->settingsPage()->showSection(QStringLiteral("hotkeys"));
	ui::SettingsPage *settings = m_window->settingsPage();
	QCheckBox *on = nullptr;
	for (QCheckBox *c : settings->findChildren<QCheckBox *>())
		if (c->text() == QLatin1String("Use global hotkeys"))
			on = c;
	const QList<QPair<QString, QString>> wanted = {{QStringLiteral("studio.toggle"), kToggle},
						      {QStringLiteral("studio.transition"), kTransition},
						      {QStringLiteral("scene.next"), kNext},
						      {QStringLiteral("alerts.pause"), kPause}};
	if (!expect(on != nullptr, QStringLiteral("no \"Use global hotkeys\" switch in Settings")))
		return fail(problems->join(QStringLiteral("; ")), *d);
	for (const auto &w : wanted) {
		QKeySequenceEdit *edit = editFor(settings, GlobalHotkeys::actionLabel(w.first));
		if (!expect(edit != nullptr, QStringLiteral("no key field for %1").arg(w.first)))
			continue;
		edit->setKeySequence(QKeySequence::fromString(w.second, QKeySequence::PortableText));
		QMetaObject::invokeMethod(edit, "editingFinished", Qt::DirectConnection);
	}
	on->setChecked(true);
	QJsonObject states;
	for (const auto &w : wanted)
		states[w.first] = stateName(hk->status(w.first).state);
	(*d)[QStringLiteral("afterSettings")] = states;
	expect(hk->registeredCount() == 4, QStringLiteral("%1 of 4 hotkeys registered").arg(hk->registeredCount()));
	{
		QFile f(paths::settingsFile());
		QJsonObject saved;
		if (f.open(QIODevice::ReadOnly))
			saved = QJsonDocument::fromJson(f.readAll()).object().value(QStringLiteral("hotkeys")).toObject();
		(*d)[QStringLiteral("saved")] = saved;
		expect(saved.value(QStringLiteral("enabled")).toBool() &&
			       saved.value(QStringLiteral("bindings")).toObject().value(QStringLiteral("scene.next")).toString() == kNext,
		       QStringLiteral("settings.json does not keep the hotkeys"));
	}
	QLabel *state = nullptr;
	for (QLabel *l : settings->findChildren<QLabel *>())
		if (l->text() == QLatin1String("Works in every program") && l->isVisibleTo(settings))
			state = l;
	expect(state != nullptr, QStringLiteral("Settings does not show a working hotkey"));
	(*d)[QStringLiteral("screenshot")] = shot(m_window, QStringLiteral("hotkeys"));

	// --- presses (as Windows posts them) act through the normal paths ------------------------
	m_window->showPage(QStringLiteral("broadcast"));
	// The scene hotkeys need somewhere to go: with one scene they would pass
	// without testing anything (QAX-3).
	QString qaScene; // made here, removed again at the end
	if (eng->scenes().size() < 2) {
		QString err;
		qaScene = eng->createScene(QStringLiteral("QA hotkeys second scene"), &err);
	}
	expect(eng->scenes().size() >= 2, QStringLiteral("no second scene for the scene hotkeys"));
	const QString programBefore = eng->currentSceneUuid();
	expect(hk->qaPost(QStringLiteral("studio.toggle")), QStringLiteral("toggle message not posted"));
	after(400, [=]() {
		expect(eng->studioMode(), QStringLiteral("the Studio Mode hotkey did not turn it on"));
		const QString previewBefore = eng->previewSceneUuid();
		expect(hk->qaPost(QStringLiteral("scene.next")), QStringLiteral("next-scene message not posted"));
		after(300, [=]() {
			const QString staged = eng->previewSceneUuid();
			const bool moved = !staged.isEmpty() && staged != previewBefore;
			expect(moved, QStringLiteral("the next-scene hotkey did not change Preview"));
			expect(eng->currentSceneUuid() == programBefore, QStringLiteral("the next-scene hotkey changed Program"));
			expect(hk->qaPost(QStringLiteral("studio.transition")), QStringLiteral("transition message not posted"));
			after(1500, [=]() {
				const bool committed = eng->currentSceneUuid() == staged;
				expect(committed, QStringLiteral("the Transition hotkey did not commit Preview"));
				alerts::AlertEngine *ae = alerts::AlertEngine::instance();
				const bool pausedBefore = ae && ae->paused();
				hk->qaPost(QStringLiteral("alerts.pause"));
				after(200, [=]() {
					if (ae) {
						expect(ae->paused() != pausedBefore, QStringLiteral("the alerts hotkey did not pause"));
						ae->setPaused(pausedBefore);
					}
					// Typing a key in Settings, and quitting, hold every hotkey.
					hk->setSuspended(true);
					const int whileTyping = hk->registeredCount();
					const bool postedWhileTyping = hk->qaPost(QStringLiteral("studio.toggle"));
					hk->setSuspended(false);
					hk->setHeld(true);
					const int whileQuitting = hk->registeredCount();
					hk->setHeld(false);
					const int afterwards = hk->registeredCount();
					QJsonObject h{{QStringLiteral("registeredWhileTyping"), whileTyping},
						      {QStringLiteral("postedWhileTyping"), postedWhileTyping},
						      {QStringLiteral("registeredWhileQuitting"), whileQuitting},
						      {QStringLiteral("registeredAfterwards"), afterwards}};
					(*d)[QStringLiteral("hold")] = h;
					expect(whileTyping == 0 && !postedWhileTyping, QStringLiteral("hotkeys live while typing a key"));
					expect(whileQuitting == 0, QStringLiteral("hotkeys live while quitting"));
					expect(afterwards == 4, QStringLiteral("hotkeys not back after a hold"));
					(*d)[QStringLiteral("programAfter")] = eng->currentSceneUuid() == programBefore
										       ? QStringLiteral("unchanged")
										       : QStringLiteral("the staged scene");
					// Leave everything as it was: off, no keys, Studio Mode off.
					on->setChecked(false);
					for (const auto &w : wanted)
						if (QKeySequenceEdit *edit = editFor(settings, GlobalHotkeys::actionLabel(w.first)))
							edit->clear();
					expect(hk->registeredCount() == 0, QStringLiteral("hotkeys still registered after turning off"));
					m_window->broadcastPage()->setStudioMode(false);
					if (!qaScene.isEmpty()) {
						if (eng->currentSceneUuid() == qaScene)
							eng->setCurrentScene(programBefore);
						QString err;
						expect(eng->removeScene(qaScene, &err),
						       QStringLiteral("the QA scene was not removed: %1").arg(err));
					}
					m_studio->saveSettings();
					if (problems->isEmpty())
						pass(QStringLiteral("Global hotkeys: refused keys, off by default, duplicates held back, a "
								    "key in use reported; set in Settings, saved, act through the "
								    "normal paths; held while typing and quitting; released when off"),
						     *d);
					else
						fail(problems->join(QStringLiteral("; ")), *d);
				});
			});
		});
	});
}

} // namespace spindle::qa

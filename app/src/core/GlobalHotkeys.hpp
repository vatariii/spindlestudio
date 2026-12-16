// SPDX-License-Identifier: GPL-2.0-or-later
//
// Global hotkeys: keys that work while another program (a game) is in front.
//
// Off until the owner turns them on. Only actions on this computer are
// offered (Studio Mode, scenes, recording, mute, alerts pause, disarming
// automation); there is no action that starts a stream, arms automation or
// changes anything on Twitch. Each key is registered with Windows
// (RegisterHotKey, no auto-repeat) on a message-only window of the main
// thread, and everything is unregistered when they are turned off, while a
// key is being typed in Settings, and on exit.
//
// Conflicts are found before and during registration: a key needs Ctrl, Alt
// or the Windows key (F13-F24 alone are fine); common editing and system keys
// and Spindle Studio's own in-window shortcuts are refused; two actions on
// the same key are both held back; a key another program has taken is
// reported as in use.
#pragma once

#include <QHash>
#include <QKeySequence>
#include <QMap>
#include <QObject>
#include <QString>
#include <QVector>

namespace spindle {

struct HotkeyAction {
	QString id;
	QString label;
	QString group;
};

class GlobalHotkeys final : public QObject {
	Q_OBJECT

public:
	enum class State { Unbound, Off, Ready, Paused, Duplicate, Refused, InUse, Failed };
	struct Status {
		State state = State::Unbound;
		QString text; // for the owner, one short sentence
	};

	explicit GlobalHotkeys(QObject *parent = nullptr);
	~GlobalHotkeys() override;

	static const QVector<HotkeyAction> &actions();
	static QString actionLabel(const QString &id);
	// The Windows modifiers (MOD_*) and virtual key for a one-chord sequence;
	// false with a reason for keys that cannot be a global hotkey.
	static bool toNative(const QKeySequence &seq, unsigned *mods, unsigned *vk, QString *why);
	// Why the key must not be a global hotkey ("" when it may).
	static QString refusal(const QKeySequence &seq);
	// How a key is shown ("Ctrl+Alt+F9").
	static QString display(const QKeySequence &seq);

	// Bindings are action id -> QKeySequence::PortableText. Applies at once.
	void configure(bool enabled, const QMap<QString, QString> &bindings);
	bool enabled() const { return m_enabled; }
	QMap<QString, QString> bindings() const { return m_bindings; }
	// While the owner types a key in Settings; nothing fires meanwhile.
	void setSuspended(bool suspended);
	bool suspended() const { return m_suspended; }
	Status status(const QString &id) const { return m_status.value(id); }
	int registeredCount() const { return int(m_registered.size()); }
	// Held while Spindle Studio quits: nothing registered, nothing fires.
	void setHeld(bool held);
	// Unregisters everything for good (exit).
	void releaseAll() { setHeld(true); }

	// Called by the window procedure with the id Windows reports.
	void fire(int hotkeyId);
	// QA: posts the message a key press would, through the same window.
	bool qaPost(const QString &actionId);
	// QA: the native window that receives WM_HOTKEY.
	void *qaWindow() const { return m_hwnd; }

signals:
	void triggered(const QString &actionId);
	void statusChanged();

private:
	void apply();
	void unregisterAll();

	void *m_hwnd = nullptr;
	bool m_enabled = false;
	bool m_suspended = false;
	bool m_held = false;
	QMap<QString, QString> m_bindings;
	QHash<QString, Status> m_status;
	QHash<int, QString> m_registered; // Windows hotkey id -> action id
};

} // namespace spindle

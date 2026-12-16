// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/GlobalHotkeys.hpp"

#include "core/Log.hpp"

#include <QSet>

#include <Windows.h>

namespace spindle {

namespace {

const wchar_t *const kWindowClass = L"SpindleStudioHotkeys";
constexpr int kFirstId = 0x5100; // RegisterHotKey ids for an application: 0x0000-0xBFFF

LRESULT CALLBACK hotkeyProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	if (msg == WM_HOTKEY) {
		if (auto *self = reinterpret_cast<GlobalHotkeys *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA)))
			self->fire(int(wp));
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

bool registerClass()
{
	static bool done = false;
	if (done)
		return true;
	WNDCLASSEXW wc{};
	wc.cbSize = sizeof(wc);
	wc.lpfnWndProc = hotkeyProc;
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.lpszClassName = kWindowClass;
	done = RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
	return done;
}

unsigned virtualKey(Qt::Key k, bool keypad)
{
	if (k >= Qt::Key_A && k <= Qt::Key_Z)
		return 'A' + unsigned(k - Qt::Key_A);
	if (k >= Qt::Key_0 && k <= Qt::Key_9)
		return keypad ? VK_NUMPAD0 + unsigned(k - Qt::Key_0) : '0' + unsigned(k - Qt::Key_0);
	if (k >= Qt::Key_F1 && k <= Qt::Key_F24)
		return VK_F1 + unsigned(k - Qt::Key_F1);
	switch (k) {
	case Qt::Key_Space: return VK_SPACE;
	case Qt::Key_Insert: return VK_INSERT;
	case Qt::Key_Delete: return VK_DELETE;
	case Qt::Key_Home: return VK_HOME;
	case Qt::Key_End: return VK_END;
	case Qt::Key_PageUp: return VK_PRIOR;
	case Qt::Key_PageDown: return VK_NEXT;
	case Qt::Key_Left: return VK_LEFT;
	case Qt::Key_Right: return VK_RIGHT;
	case Qt::Key_Up: return VK_UP;
	case Qt::Key_Down: return VK_DOWN;
	case Qt::Key_Pause: return VK_PAUSE;
	case Qt::Key_ScrollLock: return VK_SCROLL;
	case Qt::Key_Plus: return keypad ? VK_ADD : 0;
	case Qt::Key_Minus: return keypad ? VK_SUBTRACT : 0;
	case Qt::Key_Asterisk: return keypad ? VK_MULTIPLY : 0;
	case Qt::Key_Slash: return keypad ? VK_DIVIDE : 0;
	case Qt::Key_Period: return keypad ? VK_DECIMAL : 0;
	default: return 0;
	}
}

// Spindle Studio's own shortcuts in its window (MainWindow, Broadcast).
QString ownShortcut(const QKeySequence &seq)
{
	const QKeyCombination c = seq[0];
	const Qt::KeyboardModifiers m = c.keyboardModifiers() & ~Qt::KeypadModifier;
	const Qt::Key k = c.key();
	if (m == Qt::ControlModifier) {
		if (k >= Qt::Key_0 && k <= Qt::Key_9)
			return QStringLiteral("switching workspaces");
		if (k == Qt::Key_R)
			return QStringLiteral("starting or stopping the recording");
		if (k == Qt::Key_B)
			return QStringLiteral("the sidebar");
		if (k == Qt::Key_Comma)
			return QStringLiteral("opening Settings");
		if (k == Qt::Key_Up || k == Qt::Key_Down)
			return QStringLiteral("moving a scene or source up or down");
	}
	return QString();
}

} // namespace

const QVector<HotkeyAction> &GlobalHotkeys::actions()
{
	static const QVector<HotkeyAction> list = {
		{QStringLiteral("studio.transition"), QStringLiteral("Transition Preview to Program"), QStringLiteral("Studio Mode")},
		{QStringLiteral("studio.cut"), QStringLiteral("Cut Preview to Program"), QStringLiteral("Studio Mode")},
		{QStringLiteral("studio.toggle"), QStringLiteral("Turn Studio Mode on or off"), QStringLiteral("Studio Mode")},
		{QStringLiteral("scene.next"), QStringLiteral("Next scene"), QStringLiteral("Scenes")},
		{QStringLiteral("scene.previous"), QStringLiteral("Previous scene"), QStringLiteral("Scenes")},
		{QStringLiteral("record.toggle"), QStringLiteral("Start or stop recording"), QStringLiteral("Recording")},
		{QStringLiteral("audio.mic"), QStringLiteral("Mute or unmute the microphone"), QStringLiteral("Audio")},
		{QStringLiteral("audio.desktop"), QStringLiteral("Mute or unmute desktop audio"), QStringLiteral("Audio")},
		{QStringLiteral("alerts.pause"), QStringLiteral("Pause or resume alerts"), QStringLiteral("Creator")},
		{QStringLiteral("automation.disarm"), QStringLiteral("Disarm automation (back to dry run)"), QStringLiteral("Creator")},
	};
	return list;
}

QString GlobalHotkeys::actionLabel(const QString &id)
{
	for (const HotkeyAction &a : actions())
		if (a.id == id)
			return a.label;
	return id;
}

QString GlobalHotkeys::display(const QKeySequence &seq)
{
	return seq.toString(QKeySequence::NativeText);
}

bool GlobalHotkeys::toNative(const QKeySequence &seq, unsigned *mods, unsigned *vk, QString *why)
{
	auto no = [why](const QString &text) {
		if (why)
			*why = text;
		return false;
	};
	if (seq.isEmpty())
		return no(QStringLiteral("No key."));
	if (seq.count() > 1)
		return no(QStringLiteral("Use one key combination, not a sequence."));
	const QKeyCombination c = seq[0];
	const Qt::KeyboardModifiers m = c.keyboardModifiers();
	const unsigned key = virtualKey(c.key(), m.testFlag(Qt::KeypadModifier));
	if (!key)
		return no(QStringLiteral("Choose a letter, a number, a function key, a navigation key or a number-pad key."));
	unsigned out = MOD_NOREPEAT;
	if (m.testFlag(Qt::ControlModifier))
		out |= MOD_CONTROL;
	if (m.testFlag(Qt::AltModifier))
		out |= MOD_ALT;
	if (m.testFlag(Qt::ShiftModifier))
		out |= MOD_SHIFT;
	if (m.testFlag(Qt::MetaModifier))
		out |= MOD_WIN;
	if (mods)
		*mods = out;
	if (vk)
		*vk = key;
	return true;
}

QString GlobalHotkeys::refusal(const QKeySequence &seq)
{
	unsigned mods = 0, vk = 0;
	QString why;
	if (!toNative(seq, &mods, &vk, &why))
		return why;
	const bool ctrl = mods & MOD_CONTROL, alt = mods & MOD_ALT, win = mods & MOD_WIN, shift = mods & MOD_SHIFT;
	const bool extraF = vk >= VK_F13 && vk <= VK_F24;
	if (!ctrl && !alt && !win && !extraF)
		return QStringLiteral("Add Ctrl, Alt or the Windows key: on its own (or with Shift) the key would stop "
				      "working in every other program.");
	if (win && !ctrl && !alt)
		return QStringLiteral("Windows keeps the Windows-key shortcuts for itself; add Ctrl or Alt.");
	if (alt && !ctrl && !win && (vk == VK_F4 || vk == VK_SPACE || vk == VK_TAB || vk == VK_ESCAPE))
		return QStringLiteral("Windows uses this key for windows.");
	if (ctrl && !alt && !win && !shift) {
		static const QSet<unsigned> editing = {'A', 'C', 'V', 'X', 'Z', 'Y', 'S', 'F', 'N', 'O', 'P', 'W', 'T', 'Q'};
		if (editing.contains(vk))
			return QStringLiteral("Most programs use this key (copy, paste, save, …).");
	}
	// Ctrl (and Ctrl+Shift) with the arrows and the editing block move and
	// select by word or paragraph in every text field (UIC-6).
	if (ctrl && !alt && !win) {
		static const QSet<unsigned> navigation = {VK_LEFT,  VK_RIGHT, VK_UP,     VK_DOWN,  VK_HOME,
							   VK_END,   VK_PRIOR, VK_NEXT,   VK_DELETE, VK_INSERT,
							   VK_BACK};
		if (navigation.contains(vk))
			return QStringLiteral("Text fields everywhere use this key to move or select by word.");
	}
	if (ctrl && alt && vk == VK_DELETE)
		return QStringLiteral("Windows keeps Ctrl+Alt+Delete.");
	if (const QString own = ownShortcut(seq); !own.isEmpty())
		return QStringLiteral("Spindle Studio already uses this key for %1 in its window.").arg(own);
	return QString();
}

GlobalHotkeys::GlobalHotkeys(QObject *parent) : QObject(parent)
{
	if (registerClass()) {
		HWND hwnd = CreateWindowExW(0, kWindowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
					    GetModuleHandleW(nullptr), nullptr);
		if (hwnd) {
			SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
			m_hwnd = hwnd;
		} else {
			log::warn("[hotkeys] message window not created (error %lu)", GetLastError());
		}
	}
	for (const HotkeyAction &a : actions())
		m_status.insert(a.id, {State::Unbound, QStringLiteral("Not set")});
}

GlobalHotkeys::~GlobalHotkeys()
{
	releaseAll();
	if (m_hwnd) {
		SetWindowLongPtrW(static_cast<HWND>(m_hwnd), GWLP_USERDATA, 0);
		DestroyWindow(static_cast<HWND>(m_hwnd));
		m_hwnd = nullptr;
	}
}

void GlobalHotkeys::configure(bool enabled, const QMap<QString, QString> &bindings)
{
	m_enabled = enabled;
	m_bindings.clear();
	for (auto it = bindings.begin(); it != bindings.end(); ++it)
		if (!it.value().isEmpty() && !actionLabel(it.key()).isEmpty())
			m_bindings.insert(it.key(), it.value());
	apply();
}

void GlobalHotkeys::setSuspended(bool suspended)
{
	if (m_suspended == suspended)
		return;
	m_suspended = suspended;
	apply();
}

void GlobalHotkeys::setHeld(bool held)
{
	if (m_held == held)
		return;
	m_held = held;
	apply();
}

void GlobalHotkeys::unregisterAll()
{
	const int n = int(m_registered.size());
	for (auto it = m_registered.begin(); it != m_registered.end(); ++it)
		UnregisterHotKey(static_cast<HWND>(m_hwnd), it.key());
	m_registered.clear();
	if (n)
		log::info("[hotkeys] %d global hotkey(s) released", n);
}

void GlobalHotkeys::apply()
{
	unregisterAll();
	// Which actions share a key.
	QHash<QString, QStringList> byKey;
	for (auto it = m_bindings.begin(); it != m_bindings.end(); ++it) {
		const QKeySequence seq = QKeySequence::fromString(it.value(), QKeySequence::PortableText);
		byKey[seq.toString(QKeySequence::PortableText)].append(it.key());
	}
	int nextId = kFirstId;
	for (const HotkeyAction &a : actions()) {
		const QString text = m_bindings.value(a.id);
		if (text.isEmpty()) {
			m_status.insert(a.id, {State::Unbound, QStringLiteral("Not set")});
			continue;
		}
		const QKeySequence seq = QKeySequence::fromString(text, QKeySequence::PortableText);
		if (const QString why = refusal(seq); !why.isEmpty()) {
			m_status.insert(a.id, {State::Refused, why});
			continue;
		}
		const QStringList sharing = byKey.value(seq.toString(QKeySequence::PortableText));
		if (sharing.size() > 1) {
			QStringList others;
			for (const QString &id : sharing)
				if (id != a.id)
					others << actionLabel(id);
			m_status.insert(a.id, {State::Duplicate, QStringLiteral("Also set for %1; neither works until one "
										 "changes.")
								     .arg(others.join(QStringLiteral(", ")))});
			continue;
		}
		if (!m_enabled) {
			m_status.insert(a.id, {State::Off, QStringLiteral("Global hotkeys are off")});
			continue;
		}
		if (m_suspended || m_held) {
			m_status.insert(a.id, {State::Paused, m_held ? QStringLiteral("Held while Spindle Studio quits")
								     : QStringLiteral("Paused while you type a key")});
			continue;
		}
		unsigned mods = 0, vk = 0;
		toNative(seq, &mods, &vk, nullptr);
		const int id = nextId++;
		if (!m_hwnd) {
			m_status.insert(a.id, {State::Failed, QStringLiteral("Windows did not give Spindle Studio a hotkey window")});
			continue;
		}
		if (RegisterHotKey(static_cast<HWND>(m_hwnd), id, mods, vk)) {
			m_registered.insert(id, a.id);
			m_status.insert(a.id, {State::Ready, QStringLiteral("Works in every program")});
		} else {
			const DWORD err = GetLastError();
			if (err == ERROR_HOTKEY_ALREADY_REGISTERED)
				m_status.insert(a.id, {State::InUse, QStringLiteral("Another program already uses this key")});
			else
				m_status.insert(a.id, {State::Failed, QStringLiteral("Windows refused this key (error %1)").arg(err)});
			log::info("[hotkeys] %s: %s not registered (error %lu)", a.id.toUtf8().constData(),
				  seq.toString(QKeySequence::PortableText).toUtf8().constData(), err);
		}
	}
	if (!m_registered.isEmpty())
		log::info("[hotkeys] %d global hotkey(s) registered", int(m_registered.size()));
	emit statusChanged();
}

void GlobalHotkeys::fire(int hotkeyId)
{
	const QString action = m_registered.value(hotkeyId);
	if (action.isEmpty() || !m_enabled || m_suspended || m_held)
		return;
	log::info("[hotkeys] %s", action.toUtf8().constData());
	emit triggered(action);
}

bool GlobalHotkeys::qaPost(const QString &actionId)
{
	for (auto it = m_registered.begin(); it != m_registered.end(); ++it)
		if (it.value() == actionId)
			return PostMessageW(static_cast<HWND>(m_hwnd), WM_HOTKEY, WPARAM(it.key()), 0) != 0;
	return false;
}

} // namespace spindle

// SPDX-License-Identifier: GPL-2.0-or-later
//
// Tells a libobs display widget whether the top-level window it is in is
// minimized. A minimized window shows nothing, so its displays stop drawing
// and presenting, as OBS Studio's preview does (OBSBasic::changeEvent turns
// the preview display off while the main window is minimized). Without this,
// the graphics thread kept presenting the preview every frame, which under
// GPU load (a game running) cost about 3 ms a frame of waiting (S4-30).
#pragma once

#include <QPointer>
#include <QWidget>
#include <QWindow>

#include <functional>

namespace spindle::engine {

class MinimizeWatch final : public QObject {
public:
	MinimizeWatch(QWidget *display, std::function<void(bool minimized)> changed)
		: QObject(display), m_display(display), m_changed(std::move(changed))
	{
	}

	// Binds to the display's current top-level window; call it whenever the
	// widget is shown, as that window may have changed since.
	void attach()
	{
		QWidget *top = m_display->window();
		QWindow *handle = top ? top->windowHandle() : nullptr;
		if (!handle || handle == m_top)
			return;
		if (m_top)
			disconnect(m_top, &QWindow::windowStateChanged, this, nullptr);
		m_top = handle;
		connect(handle, &QWindow::windowStateChanged, this,
			[this](Qt::WindowState state) { set(state == Qt::WindowMinimized); });
		set(handle->windowStates().testFlag(Qt::WindowMinimized));
	}

	bool minimized() const { return m_minimized; }

private:
	void set(bool minimized)
	{
		if (minimized == m_minimized)
			return;
		m_minimized = minimized;
		m_changed(minimized);
	}

	QWidget *m_display;
	std::function<void(bool)> m_changed;
	QPointer<QWindow> m_top;
	bool m_minimized = false;
};

} // namespace spindle::engine

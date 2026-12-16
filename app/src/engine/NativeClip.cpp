// SPDX-License-Identifier: GPL-2.0-or-later
#include "engine/NativeClip.hpp"

#include <QEvent>
#include <QRegion>
#include <QWidget>

#include <utility>

namespace spindle::engine {

NativeClip::NativeClip(QWidget *native) : QObject(native), m_native(native)
{
	native->installEventFilter(this);
	watchAncestors();
}

QRect NativeClip::visibleRect(const QWidget *widget)
{
	QRect r = widget->rect();
	for (const QWidget *p = widget->parentWidget(); p && !r.isEmpty(); p = p->parentWidget()) {
		r &= QRect(widget->mapFrom(p, QPoint(0, 0)), p->size());
		if (p->isWindow())
			break;
	}
	return r;
}

void NativeClip::watchAncestors()
{
	for (const QPointer<QWidget> &w : std::as_const(m_watched))
		if (w)
			w->removeEventFilter(this);
	m_watched.clear();
	for (QWidget *p = m_native->parentWidget(); p && !p->isWindow(); p = p->parentWidget()) {
		p->installEventFilter(this);
		m_watched.append(p);
	}
}

bool NativeClip::eventFilter(QObject *watched, QEvent *event)
{
	switch (event->type()) {
	case QEvent::ParentChange:
		watchAncestors();
		update();
		break;
	case QEvent::Move:
	case QEvent::Resize:
	case QEvent::Show:
		update();
		break;
	default:
		break;
	}
	return QObject::eventFilter(watched, event);
}

void NativeClip::update()
{
	if (!m_native->isVisible())
		return; // the Show event brings it up to date
	const QRect visible = visibleRect(m_native);
	if (visible == m_native->rect()) {
		if (!m_native->mask().isEmpty())
			m_native->clearMask();
		return;
	}
	// When nothing shows, a region outside the window hides all of it (an
	// empty region would remove the mask instead).
	const QRegion region(visible.isEmpty() ? QRect(-1, -1, 1, 1) : visible);
	if (m_native->mask() != region)
		m_native->setMask(region);
}

} // namespace spindle::engine

// SPDX-License-Identifier: GPL-2.0-or-later
//
// Keeps a native child window (a libobs display) inside what its ancestors
// show. Qt clips ordinary widgets to their parents, but a native window whose
// ancestors are not native (Qt::WA_DontCreateNativeAncestors) is a separate
// system window that is drawn over everything it overlaps. Inside a scroll
// area, or in a card squeezed by a short window, it would paint over the tab
// bar or the controls beside it. NativeClip sets the window's region to the
// part its ancestors show, and updates it whenever the widget or one of its
// ancestors moves, is resized or is reparented.
#pragma once

#include <QList>
#include <QObject>
#include <QPointer>
#include <QRect>

class QWidget;

namespace spindle::engine {

class NativeClip final : public QObject {
	Q_OBJECT

public:
	// Owned by native; watches it and its ancestors from now on.
	explicit NativeClip(QWidget *native);

	// The part of widget that its ancestors show, in widget's coordinates.
	static QRect visibleRect(const QWidget *widget);

	// Sets the region the window needs now (also after anything removed it).
	void update();

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	void watchAncestors();

	QWidget *m_native;
	QList<QPointer<QWidget>> m_watched;
};

} // namespace spindle::engine

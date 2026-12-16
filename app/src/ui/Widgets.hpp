// SPDX-License-Identifier: GPL-2.0-or-later
//
// Small shared building blocks for the Spindle Studio workspace.
#pragma once

#include <QFrame>
#include <QLabel>
#include <QScrollArea>
#include <QString>

class QCoreApplication;

class QPushButton;
class QToolButton;
class QWidget;
class QLayout;

namespace spindle::ui {

// Text that may come from outside, made safe for a tooltip: plain text is
// returned as is; anything Qt would read as HTML is escaped.
QString plainToolTip(const QString &text);
// Installs the process-wide guard that keeps every QLabel and tooltip plain
// text (see Widgets.cpp). Called once, right after QApplication exists.
void installPlainTextGuard(QCoreApplication *app);

QLabel *label(const QString &text, const char *objectName = nullptr, QWidget *parent = nullptr);
QLabel *chip(const QString &text, const QString &tone, QWidget *parent = nullptr);
// A label that shortens its text with an ellipsis when space is tight.
QLabel *elidedLabel(const QString &text, QWidget *parent = nullptr);
// Changes an elidedLabel() text (plain setText would be undone on resize).
void setElidedText(QLabel *label, const QString &text);
QFrame *divider(QWidget *parent = nullptr);
QFrame *panel(QWidget *parent = nullptr, const char *objectName = "Panel");
QToolButton *toolButton(const QString &iconName, const QString &tooltip, QWidget *parent = nullptr);
QPushButton *button(const QString &text, const QString &variant = QString(), QWidget *parent = nullptr);

// Re-applies the style sheet after a dynamic property change.
void repolish(QWidget *w);
// A checkable toggle's checked style is bold (Theme), but Qt sizes the button
// for the regular weight, so the checked text is clipped. Keeps the button at
// least as wide as its bold text, again after font or style changes. Call it
// again after changing the text.
void holdCheckedWidth(QPushButton *button);
void setTone(QLabel *label, const QString &tone);

// Modal confirmation with an explicit, specific accept label.
bool confirm(QWidget *parent, const QString &title, const QString &text, const QString &acceptLabel,
	     bool destructive = true);
// Returns an empty string when cancelled.
QString askText(QWidget *parent, const QString &title, const QString &prompt, const QString &initial);
void showError(QWidget *parent, const QString &title, const QString &text);

QString formatBytes(quint64 bytes);
QString formatDuration(qint64 ms);

// Applies the dark title bar to a top-level window (Windows 10 20H1+ / 11).
void applyDarkTitleBar(QWidget *window);

// Display name of a libobs transition id ("fade_transition" -> "Fade").
QString transitionLabel(const QString &id);

// A column that scrolls vertically only. A plain scroll area may be squeezed
// narrower than its content, which is then cut off at the side where no bar can
// reach it; this one is never narrower than its content's minimum width. The
// scroll bar and a gap before it are always counted, so the width does not
// change when the bar comes and goes; the gap goes into the content's right
// margin only while the bar shows. Its width hint is its minimum width: a
// stretch factor gives it the rest.
class ColumnScrollArea : public QScrollArea {
public:
	explicit ColumnScrollArea(int gap = 10, QWidget *parent = nullptr);
	QSize minimumSizeHint() const override;
	QSize sizeHint() const override;

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	void applyGap(bool barShown);
	int m_gap;
	int m_applied = 0; // the part of the content's right margin this area added
};

} // namespace spindle::ui

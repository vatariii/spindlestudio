// SPDX-License-Identifier: GPL-2.0-or-later
//
// Small shared building blocks for the Spindle Studio workspace.
#pragma once

#include <QFrame>
#include <QLabel>
#include <QString>

class QPushButton;
class QToolButton;
class QWidget;
class QLayout;

namespace spindle::ui {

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

} // namespace spindle::ui

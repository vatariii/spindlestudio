// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QFrame>
#include <QHash>

class QButtonGroup;
class QLabel;
class QToolButton;
class QVBoxLayout;

namespace spindle::ui {

struct NavEntry {
	QString key;
	QString label;
	QString iconName;
	bool planned = false;
	QString group; // heading the entry sits under: Studio, Creator, System
};

// Collapsible primary navigation, in three groups: Studio (production),
// Creator (chat, alerts, channel activity, music, automation) and System.
// Headings show when the bar is expanded; thin dividers when collapsed.
class Sidebar final : public QFrame {
	Q_OBJECT

public:
	explicit Sidebar(QWidget *parent = nullptr);

	static const QVector<NavEntry> &entries();

	void setExpanded(bool expanded);
	bool expanded() const { return m_expanded; }
	void setCurrent(const QString &key);

signals:
	void pageRequested(const QString &key);
	void expandedChanged(bool expanded);

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	QToolButton *makeNavButton(const NavEntry &e);

	bool m_expanded = true;
	QButtonGroup *m_group;
	QHash<QString, QToolButton *> m_buttons;
	QLabel *m_brand;
	QLabel *m_mark;
	QList<QLabel *> m_headings;
	QToolButton *m_toggle;
};

} // namespace spindle::ui

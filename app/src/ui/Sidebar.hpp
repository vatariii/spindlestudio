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
};

// Collapsible primary navigation. Stage 1 modules first; planned modules
// are grouped under a clear "Planned" heading and open honest roadmap pages.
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

private:
	QToolButton *makeNavButton(const NavEntry &e);

	bool m_expanded = true;
	QButtonGroup *m_group;
	QHash<QString, QToolButton *> m_buttons;
	QLabel *m_brand;
	QLabel *m_mark;
	QLabel *m_plannedHeading;
	QFrame *m_plannedDivider;
	QToolButton *m_toggle;
};

} // namespace spindle::ui

// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/Sidebar.hpp"

#include "ui/Icons.hpp"
#include "ui/Widgets.hpp"

#include <QButtonGroup>
#include <QHBoxLayout>
#include <QLabel>
#include <QToolButton>
#include <QVBoxLayout>

namespace spindle::ui {

const QVector<NavEntry> &Sidebar::entries()
{
	static const QVector<NavEntry> list = {
		{QStringLiteral("broadcast"), QStringLiteral("Broadcast"), QStringLiteral("broadcast"), false},
		{QStringLiteral("scenes"), QStringLiteral("Scenes"), QStringLiteral("scenes"), false},
		{QStringLiteral("audio"), QStringLiteral("Audio"), QStringLiteral("audio"), false},
		{QStringLiteral("music"), QStringLiteral("Music"), QStringLiteral("music"), false},
		{QStringLiteral("assets"), QStringLiteral("Assets"), QStringLiteral("assets"), false},
		{QStringLiteral("activity"), QStringLiteral("Activity"), QStringLiteral("activity"), false},
		{QStringLiteral("settings"), QStringLiteral("Settings"), QStringLiteral("settings"), false},
		{QStringLiteral("chat"), QStringLiteral("Chat"), QStringLiteral("chat"), true},
		{QStringLiteral("alerts"), QStringLiteral("Alerts"), QStringLiteral("alerts"), true},
		{QStringLiteral("automation"), QStringLiteral("Automation"), QStringLiteral("automation"), true},
		{QStringLiteral("insights"), QStringLiteral("Insights"), QStringLiteral("insights"), true},
	};
	return list;
}

Sidebar::Sidebar(QWidget *parent) : QFrame(parent), m_group(new QButtonGroup(this))
{
	setObjectName(QStringLiteral("Sidebar"));
	m_group->setExclusive(true);

	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(10, 14, 10, 12);
	lay->setSpacing(4);

	auto *brandRow = new QHBoxLayout;
	brandRow->setContentsMargins(6, 0, 0, 10);
	brandRow->setSpacing(10);
	m_mark = new QLabel(this);
	m_mark->setPixmap(QIcon(QStringLiteral(":/res/images/spindle-mark.png")).pixmap(QSize(26, 26)));
	m_mark->setAccessibleName(QStringLiteral("Spindle Studio"));
	m_brand = label(QStringLiteral("Spindle Studio"), "Brand", this);
	brandRow->addWidget(m_mark);
	brandRow->addWidget(m_brand, 1);
	lay->addLayout(brandRow);

	bool plannedStarted = false;
	m_plannedHeading = label(QStringLiteral("Upcoming stages"), "Hint", this);
	m_plannedHeading->setContentsMargins(8, 14, 0, 4);
	m_plannedDivider = divider(this);
	for (const NavEntry &e : entries()) {
		if (e.planned && !plannedStarted) {
			plannedStarted = true;
			lay->addSpacing(6);
			lay->addWidget(m_plannedDivider);
			lay->addWidget(m_plannedHeading);
		}
		lay->addWidget(makeNavButton(e));
	}
	lay->addStretch(1);

	m_toggle = new QToolButton(this);
	m_toggle->setObjectName(QStringLiteral("NavButton"));
	m_toggle->setFocusPolicy(Qt::StrongFocus);
	m_toggle->setIconSize(QSize(18, 18));
	m_toggle->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	connect(m_toggle, &QToolButton::clicked, this, [this]() {
		setExpanded(!m_expanded);
		emit expandedChanged(m_expanded);
	});
	lay->addWidget(m_toggle);

	setExpanded(true);
}

QToolButton *Sidebar::makeNavButton(const NavEntry &e)
{
	auto *b = new QToolButton(this);
	b->setObjectName(QStringLiteral("NavButton"));
	b->setCheckable(true);
	b->setIcon(icon(e.iconName));
	b->setIconSize(QSize(20, 20));
	b->setText(e.label);
	b->setAccessibleName(e.planned ? e.label + QStringLiteral(" (upcoming stage)") : e.label);
	b->setToolTip(e.planned ? e.label + QStringLiteral(" — arrives in a later stage") : e.label);
	b->setFocusPolicy(Qt::StrongFocus);
	b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	m_group->addButton(b);
	m_buttons.insert(e.key, b);
	const QString key = e.key;
	connect(b, &QToolButton::clicked, this, [this, key]() { emit pageRequested(key); });
	return b;
}

void Sidebar::setExpanded(bool expanded)
{
	m_expanded = expanded;
	const Qt::ToolButtonStyle style = expanded ? Qt::ToolButtonTextBesideIcon : Qt::ToolButtonIconOnly;
	for (QToolButton *b : std::as_const(m_buttons))
		b->setToolButtonStyle(style);
	m_toggle->setToolButtonStyle(style);
	m_toggle->setIcon(icon(expanded ? QStringLiteral("chevron-left") : QStringLiteral("chevron-right")));
	m_toggle->setText(expanded ? QStringLiteral("Collapse") : QStringLiteral("Expand"));
	m_toggle->setToolTip(expanded ? QStringLiteral("Collapse navigation") : QStringLiteral("Expand navigation"));
	m_toggle->setAccessibleName(m_toggle->toolTip());
	m_brand->setVisible(expanded);
	m_plannedHeading->setVisible(expanded);
	setFixedWidth(expanded ? 212 : 64);
}

void Sidebar::setCurrent(const QString &key)
{
	if (QToolButton *b = m_buttons.value(key))
		b->setChecked(true);
}

} // namespace spindle::ui

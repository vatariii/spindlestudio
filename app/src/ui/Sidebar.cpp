// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/Sidebar.hpp"

#include "ui/Icons.hpp"
#include "ui/Widgets.hpp"

#include <QButtonGroup>
#include <QHBoxLayout>
#include <QLabel>
#include <QFocusEvent>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>

namespace spindle::ui {

const QVector<NavEntry> &Sidebar::entries()
{
	static const QVector<NavEntry> list = {
		{QStringLiteral("broadcast"), QStringLiteral("Broadcast"), QStringLiteral("broadcast"), false,
		 QStringLiteral("Studio")},
		{QStringLiteral("scenes"), QStringLiteral("Scenes"), QStringLiteral("scenes"), false, QStringLiteral("Studio")},
		{QStringLiteral("audio"), QStringLiteral("Audio"), QStringLiteral("audio"), false, QStringLiteral("Studio")},
		{QStringLiteral("assets"), QStringLiteral("Assets"), QStringLiteral("assets"), false, QStringLiteral("Studio")},
		{QStringLiteral("chat"), QStringLiteral("Chat"), QStringLiteral("chat"), false, QStringLiteral("Creator")},
		{QStringLiteral("alerts"), QStringLiteral("Alerts"), QStringLiteral("alerts"), false, QStringLiteral("Creator")},
		{QStringLiteral("activity"), QStringLiteral("Activity"), QStringLiteral("activity"), false,
		 QStringLiteral("Creator")},
		{QStringLiteral("music"), QStringLiteral("Music"), QStringLiteral("music"), false, QStringLiteral("Creator")},
		{QStringLiteral("automation"), QStringLiteral("Automation"), QStringLiteral("automation"), false,
		 QStringLiteral("Creator")},
		{QStringLiteral("insights"), QStringLiteral("Insights"), QStringLiteral("insights"), false,
		 QStringLiteral("System")},
		{QStringLiteral("settings"), QStringLiteral("Settings"), QStringLiteral("settings"), false,
		 QStringLiteral("System")},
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

	QString group;
	for (const NavEntry &e : entries()) {
		if (e.group != group) {
			if (!group.isEmpty())
				lay->addSpacing(6);
			group = e.group;
			auto *heading = label(group, "NavHeading", this);
			heading->setAccessibleName(group);
			heading->setContentsMargins(10, group == QLatin1String("Studio") ? 0 : 6, 0, 2);
			m_headings << heading;
			lay->addWidget(heading);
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
	// Keyboard focus only: a mouse click should not leave a focus ring on
	// the button the pointer happened to press.
	b->setFocusPolicy(Qt::TabFocus);
	// The ring shows only for keyboard focus (Tab), never for the focus a
	// window hands its first button when it opens.
	b->installEventFilter(this);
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
	for (QLabel *h : std::as_const(m_headings)) {
		// Collapsed, a heading becomes a short rule so the groups stay apart.
		h->setText(expanded ? h->accessibleName() : QString());
		h->setFixedHeight(expanded ? QWIDGETSIZE_MAX : 9);
		h->setProperty("collapsed", !expanded);
		repolish(h);
	}
	setFixedWidth(expanded ? 212 : 64);
}

void Sidebar::setCurrent(const QString &key)
{
	if (QToolButton *b = m_buttons.value(key))
		b->setChecked(true);
}

bool Sidebar::eventFilter(QObject *watched, QEvent *event)
{
	if (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut) {
		if (auto *b = qobject_cast<QToolButton *>(watched); b && m_buttons.values().contains(b)) {
			bool keyboard = false;
			if (event->type() == QEvent::FocusIn) {
				const Qt::FocusReason r = static_cast<QFocusEvent *>(event)->reason();
				keyboard = r == Qt::TabFocusReason || r == Qt::BacktabFocusReason ||
					   r == Qt::ShortcutFocusReason;
			}
			if (b->property("kbdFocus").toBool() != keyboard) {
				b->setProperty("kbdFocus", keyboard);
				b->style()->unpolish(b);
				b->style()->polish(b);
			}
		}
	}
	return QFrame::eventFilter(watched, event);
}

} // namespace spindle::ui

// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/ScenesPanel.hpp"

#include "app/Studio.hpp"
#include "ui/Icons.hpp"
#include "ui/Widgets.hpp"

#include <QHBoxLayout>
#include <QListWidget>
#include <QMenu>
#include <QShortcut>
#include <QToolButton>
#include <QVBoxLayout>

namespace spindle::ui {

using namespace engine;

ScenesPanel::ScenesPanel(Studio *studio, QWidget *parent) : QFrame(parent), m_studio(studio)
{
	setObjectName(QStringLiteral("Panel"));
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(10, 10, 10, 8);
	lay->setSpacing(6);

	auto *header = new QHBoxLayout;
	header->setContentsMargins(4, 0, 0, 0);
	header->setSpacing(2);
	header->addWidget(label(QStringLiteral("Scenes"), "PanelTitle"));
	header->addStretch(1);
	m_add = toolButton(QStringLiteral("plus"), QStringLiteral("Add scene"), this);
	m_duplicate = toolButton(QStringLiteral("duplicate"), QStringLiteral("Duplicate scene"), this);
	m_rename = toolButton(QStringLiteral("rename"), QStringLiteral("Rename scene (F2)"), this);
	m_remove = toolButton(QStringLiteral("trash"), QStringLiteral("Delete scene (Del)"), this);
	m_up = toolButton(QStringLiteral("up"), QStringLiteral("Move scene up (Ctrl+Up)"), this);
	m_down = toolButton(QStringLiteral("down"), QStringLiteral("Move scene down (Ctrl+Down)"), this);
	for (QToolButton *b : {m_add, m_duplicate, m_rename, m_remove, m_up, m_down})
		header->addWidget(b);
	lay->addLayout(header);

	m_list = new QListWidget(this);
	m_list->setAccessibleName(QStringLiteral("Scenes"));
	m_list->setSelectionMode(QAbstractItemView::SingleSelection);
	m_list->setContextMenuPolicy(Qt::CustomContextMenu);
	m_list->setUniformItemSizes(true);
	lay->addWidget(m_list, 1);

	connect(m_add, &QToolButton::clicked, this, &ScenesPanel::addScene);
	connect(m_duplicate, &QToolButton::clicked, this, &ScenesPanel::duplicateScene);
	connect(m_rename, &QToolButton::clicked, this, &ScenesPanel::renameScene);
	connect(m_remove, &QToolButton::clicked, this, &ScenesPanel::removeScene);
	connect(m_up, &QToolButton::clicked, this, [this]() { moveScene(-1); });
	connect(m_down, &QToolButton::clicked, this, [this]() { moveScene(1); });

	auto shortcut = [this](const QKeySequence &seq, auto fn) {
		auto *s = new QShortcut(seq, m_list);
		s->setContext(Qt::WidgetShortcut);
		connect(s, &QShortcut::activated, this, fn);
	};
	shortcut(QKeySequence(Qt::Key_F2), [this]() { renameScene(); });
	shortcut(QKeySequence(Qt::Key_Delete), [this]() { removeScene(); });
	shortcut(QKeySequence(Qt::CTRL | Qt::Key_Up), [this]() { moveScene(-1); });
	shortcut(QKeySequence(Qt::CTRL | Qt::Key_Down), [this]() { moveScene(1); });

	connect(m_list, &QListWidget::currentRowChanged, this, [this](int) {
		if (m_updating)
			return;
		// In Studio Mode choosing a scene prepares it in Preview; otherwise it
		// switches Program.
		const QString uuid = selectedUuid();
		if (!uuid.isEmpty() && uuid != m_studio->engine()->editSceneUuid())
			m_studio->engine()->selectScene(uuid);
		updateActions();
	});
	connect(m_list, &QListWidget::itemDoubleClicked, this, [this]() { renameScene(); });
	connect(m_list, &QListWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
		QMenu menu(this);
		menu.addAction(icon(QStringLiteral("plus")), QStringLiteral("Add scene"), this, &ScenesPanel::addScene);
		if (!selectedUuid().isEmpty()) {
			menu.addAction(icon(QStringLiteral("duplicate")), QStringLiteral("Duplicate"), this,
				       &ScenesPanel::duplicateScene);
			menu.addAction(icon(QStringLiteral("rename")), QStringLiteral("Rename"), this,
				       &ScenesPanel::renameScene);
			menu.addSeparator();
			menu.addAction(icon(QStringLiteral("up")), QStringLiteral("Move up"), this,
				       [this]() { moveScene(-1); });
			menu.addAction(icon(QStringLiteral("down")), QStringLiteral("Move down"), this,
				       [this]() { moveScene(1); });
			menu.addSeparator();
			menu.addAction(icon(QStringLiteral("trash")), QStringLiteral("Delete…"), this,
				       &ScenesPanel::removeScene);
		}
		menu.exec(m_list->viewport()->mapToGlobal(pos));
	});

	BroadcastEngine *engine = m_studio->engine();
	connect(engine, &BroadcastEngine::scenesChanged, this, &ScenesPanel::refresh);
	connect(engine, &BroadcastEngine::collectionLoaded, this, &ScenesPanel::refresh);
	connect(engine, &BroadcastEngine::editSceneChanged, this, &ScenesPanel::syncCurrent);
	connect(engine, &BroadcastEngine::currentSceneChanged, this, &ScenesPanel::updateTally);
	connect(engine, &BroadcastEngine::studioModeChanged, this, &ScenesPanel::updateTally);
	refresh();
}

QString ScenesPanel::selectedUuid() const
{
	const QListWidgetItem *item = m_list->currentItem();
	return item ? item->data(Qt::UserRole).toString() : QString();
}

void ScenesPanel::refresh()
{
	m_updating = true;
	const QString current = m_studio->engine()->editSceneUuid();
	m_list->clear();
	for (const SceneInfo &s : m_studio->engine()->scenes()) {
		auto *item = new QListWidgetItem(icon(QStringLiteral("scenes")), s.name, m_list);
		item->setData(Qt::UserRole, s.uuid);
		if (s.uuid == current)
			m_list->setCurrentItem(item);
	}
	m_updating = false;
	updateTally();
	updateActions();
}

// Studio Mode marks the program scene with the on-air icon and says so in
// text (tooltip and accessible name); the selected row is the preview.
void ScenesPanel::updateTally()
{
	BroadcastEngine *engine = m_studio->engine();
	const bool studio = engine->studioMode();
	const QString program = engine->currentSceneUuid();
	for (int i = 0; i < m_list->count(); ++i) {
		QListWidgetItem *item = m_list->item(i);
		const bool onProgram = studio && item->data(Qt::UserRole).toString() == program;
		item->setIcon(icon(onProgram ? QStringLiteral("live") : QStringLiteral("scenes")));
		item->setToolTip(onProgram ? QStringLiteral("On Program") : QString());
		item->setData(Qt::AccessibleTextRole,
			      onProgram ? QStringLiteral("%1, on Program").arg(item->text()) : item->text());
	}
	m_list->setAccessibleDescription(studio ? QStringLiteral("Studio Mode: choosing a scene prepares it in "
								 "Preview. The scene on Program is marked.")
						: QString());
}

void ScenesPanel::syncCurrent()
{
	m_updating = true;
	const QString current = m_studio->engine()->editSceneUuid();
	for (int i = 0; i < m_list->count(); ++i)
		if (m_list->item(i)->data(Qt::UserRole).toString() == current)
			m_list->setCurrentRow(i);
	m_updating = false;
	updateTally();
	updateActions();
}

void ScenesPanel::updateActions()
{
	const bool has = !selectedUuid().isEmpty();
	const int row = m_list->currentRow();
	m_duplicate->setEnabled(has);
	m_rename->setEnabled(has);
	m_remove->setEnabled(has && m_list->count() > 1);
	m_remove->setToolTip(m_list->count() > 1 ? QStringLiteral("Delete scene (Del)")
						 : QStringLiteral("A collection keeps at least one scene"));
	m_up->setEnabled(has && row > 0);
	m_down->setEnabled(has && row >= 0 && row < m_list->count() - 1);
}

void ScenesPanel::addScene()
{
	BroadcastEngine *engine = m_studio->engine();
	const QString name = askText(this, QStringLiteral("Add scene"), QStringLiteral("Scene name"),
				     engine->uniqueSourceName(QStringLiteral("Scene")));
	if (name.isEmpty())
		return;
	QString error;
	const QString uuid = engine->createScene(name, &error);
	if (uuid.isEmpty()) {
		showError(this, QStringLiteral("Scene not created"), error);
		return;
	}
	engine->selectScene(uuid);
}

void ScenesPanel::duplicateScene()
{
	const QString uuid = selectedUuid();
	if (uuid.isEmpty())
		return;
	BroadcastEngine *engine = m_studio->engine();
	const QString base = m_list->currentItem()->text();
	const QString name = askText(this, QStringLiteral("Duplicate scene"), QStringLiteral("Name for the copy"),
				     engine->uniqueSourceName(base + QStringLiteral(" copy")));
	if (name.isEmpty())
		return;
	QString error;
	const QString copy = engine->duplicateScene(uuid, name, &error);
	if (copy.isEmpty()) {
		showError(this, QStringLiteral("Scene not duplicated"), error);
		return;
	}
	engine->selectScene(copy);
}

void ScenesPanel::renameScene()
{
	const QString uuid = selectedUuid();
	if (uuid.isEmpty())
		return;
	const QString old = m_list->currentItem()->text();
	const QString name = askText(this, QStringLiteral("Rename scene"), QStringLiteral("Scene name"), old);
	if (name.isEmpty() || name == old)
		return;
	QString error;
	if (!m_studio->engine()->renameSource(uuid, name, &error))
		showError(this, QStringLiteral("Scene not renamed"), error);
}

void ScenesPanel::removeScene()
{
	const QString uuid = selectedUuid();
	if (uuid.isEmpty() || m_list->count() <= 1)
		return;
	const QString name = m_list->currentItem()->text();
	if (!confirm(this, QStringLiteral("Delete scene"),
		     QStringLiteral("Delete “%1” and its items from this collection? The previous collection file "
				    "is kept as a .bak backup next to it.")
			     .arg(name),
		     QStringLiteral("Delete scene")))
		return;
	QString error;
	if (!m_studio->engine()->removeScene(uuid, &error))
		showError(this, QStringLiteral("Scene not deleted"), error);
}

void ScenesPanel::moveScene(int delta)
{
	const QString uuid = selectedUuid();
	if (!uuid.isEmpty())
		m_studio->engine()->moveScene(uuid, delta);
}

} // namespace spindle::ui

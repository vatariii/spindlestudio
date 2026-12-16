// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/SourcesPanel.hpp"

#include "app/Studio.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QShortcut>
#include <QToolButton>
#include <QVBoxLayout>

namespace spindle::ui {

using namespace engine;

SourcesPanel::SourcesPanel(Studio *studio, QWidget *parent) : QFrame(parent), m_studio(studio)
{
	setObjectName(QStringLiteral("Panel"));
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(10, 10, 10, 8);
	lay->setSpacing(6);

	auto *header = new QHBoxLayout;
	header->setContentsMargins(4, 0, 0, 0);
	header->setSpacing(2);
	header->addWidget(label(QStringLiteral("Sources"), "PanelTitle"));
	header->addStretch(1);
	m_add = toolButton(QStringLiteral("plus"), QStringLiteral("Add source"), this);
	m_addMenu = new QMenu(this);
	m_addMenu->setToolTipsVisible(true);
	m_add->setMenu(m_addMenu);
	m_add->setPopupMode(QToolButton::InstantPopup);
	m_props = toolButton(QStringLiteral("properties"), QStringLiteral("Properties (Enter)"), this);
	m_remove = toolButton(QStringLiteral("trash"), QStringLiteral("Remove from scene (Del)"), this);
	m_up = toolButton(QStringLiteral("up"), QStringLiteral("Move up (Ctrl+Up)"), this);
	m_down = toolButton(QStringLiteral("down"), QStringLiteral("Move down (Ctrl+Down)"), this);
	for (QToolButton *b : {m_add, m_props, m_remove, m_up, m_down})
		header->addWidget(b);
	lay->addLayout(header);

	// Studio Mode: whether edits here reach Program now.
	m_editNote = label(QString(), "Hint", this);
	m_editNote->setWordWrap(true);
	m_editNote->setTextFormat(Qt::PlainText);
	m_editNote->setVisible(false);
	lay->addWidget(m_editNote);

	m_list = new QListWidget(this);
	m_list->setAccessibleName(QStringLiteral("Sources in the current scene"));
	m_list->setSelectionMode(QAbstractItemView::SingleSelection);
	m_list->setContextMenuPolicy(Qt::CustomContextMenu);
	lay->addWidget(m_list, 1);
	m_kept = label(QString(), "Hint", this);
	m_kept->setWordWrap(true);
	m_kept->setVisible(false);
	lay->addWidget(m_kept);

	connect(m_addMenu, &QMenu::aboutToShow, this, &SourcesPanel::populateAddMenu);
	connect(m_props, &QToolButton::clicked, this, &SourcesPanel::openProperties);
	connect(m_remove, &QToolButton::clicked, this, &SourcesPanel::removeSelected);
	connect(m_up, &QToolButton::clicked, this, [this]() { moveSelected(1); });
	connect(m_down, &QToolButton::clicked, this, [this]() { moveSelected(-1); });

	auto shortcut = [this](const QKeySequence &seq, auto fn) {
		auto *s = new QShortcut(seq, m_list);
		s->setContext(Qt::WidgetShortcut);
		connect(s, &QShortcut::activated, this, fn);
	};
	shortcut(QKeySequence(Qt::Key_F2), [this]() { renameSelected(); });
	shortcut(QKeySequence(Qt::Key_Delete), [this]() { removeSelected(); });
	shortcut(QKeySequence(Qt::Key_Return), [this]() { openProperties(); });
	shortcut(QKeySequence(Qt::Key_Enter), [this]() { openProperties(); });
	shortcut(QKeySequence(Qt::Key_Space), [this]() { toggleVisible(); });
	shortcut(QKeySequence(Qt::CTRL | Qt::Key_Up), [this]() { moveSelected(1); });
	shortcut(QKeySequence(Qt::CTRL | Qt::Key_Down), [this]() { moveSelected(-1); });

	connect(m_list, &QListWidget::currentRowChanged, this, [this](int) {
		if (!m_updating)
			m_studio->engine()->selectItem(m_scene, selectedItem());
		updateActions();
	});
	connect(m_list, &QListWidget::itemDoubleClicked, this, [this]() { openProperties(); });
	connect(m_list, &QListWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
		QMenu menu(this);
		const SceneItemInfo *info = infoFor(selectedItem());
		if (info) {
			menu.addAction(icon(QStringLiteral("properties")), QStringLiteral("Properties…"), this,
				       &SourcesPanel::openProperties);
			menu.addAction(icon(QStringLiteral("rename")), QStringLiteral("Rename…"), this,
				       &SourcesPanel::renameSelected);
			menu.addAction(icon(info->visible ? QStringLiteral("eye-off") : QStringLiteral("eye")),
				       info->visible ? QStringLiteral("Hide") : QStringLiteral("Show"), this,
				       &SourcesPanel::toggleVisible);
			menu.addSeparator();
			menu.addAction(icon(QStringLiteral("trash")), QStringLiteral("Remove from scene…"), this,
				       &SourcesPanel::removeSelected);
		} else {
			populateAddMenu();
			menu.addActions(m_addMenu->actions());
		}
		menu.exec(m_list->viewport()->mapToGlobal(pos));
	});

	BroadcastEngine *engine = m_studio->engine();
	connect(engine, &BroadcastEngine::editSceneChanged, this, &SourcesPanel::refresh);
	connect(engine, &BroadcastEngine::currentSceneChanged, this, &SourcesPanel::updateEditNote);
	connect(engine, &BroadcastEngine::studioModeChanged, this, &SourcesPanel::updateEditNote);
	connect(engine, &BroadcastEngine::programTransitionFinished, this, &SourcesPanel::updateEditNote);
	connect(engine, &BroadcastEngine::collectionLoaded, this, &SourcesPanel::refresh);
	connect(engine, &BroadcastEngine::missingAssetsChanged, this, &SourcesPanel::refresh);
	connect(engine, &BroadcastEngine::sceneItemsChanged, this, [this](const QString &scene) {
		if (scene == m_scene || scene.isEmpty())
			refresh();
	});
	connect(engine, &BroadcastEngine::selectionChanged, this, [this](const QString &, qint64) { syncSelection(); });
	refresh();
}

const SceneItemInfo *SourcesPanel::infoFor(int64_t id) const
{
	for (const SceneItemInfo &i : m_items)
		if (i.id == id)
			return &i;
	return nullptr;
}

int64_t SourcesPanel::selectedItem() const
{
	const QListWidgetItem *item = m_list->currentItem();
	return item ? item->data(Qt::UserRole).toLongLong() : 0;
}

QWidget *SourcesPanel::rowWidget(const SceneItemInfo &info)
{
	auto *row = new QWidget(m_list);
	auto *lay = new QHBoxLayout(row);
	lay->setContentsMargins(6, 2, 4, 2);
	lay->setSpacing(6);

	auto *typeIcon = new QLabel(row);
	typeIcon->setPixmap(icon(iconForSourceType(info.typeId)).pixmap(QSize(16, 16)));
	typeIcon->setToolTip(info.typeName);
	lay->addWidget(typeIcon);

	auto *name = elidedLabel(info.name, row);
	name->setTextFormat(Qt::PlainText);
	name->setMinimumWidth(40);
	name->setToolTip(info.name + QStringLiteral(" · ") + info.typeName);
	if (!info.visible)
		name->setObjectName(QStringLiteral("Muted"));
	lay->addWidget(name, 1);

	if (info.unavailableType) {
		auto *c = chip(QStringLiteral("unavailable"), QStringLiteral("warn"), row);
		c->setToolTip(QStringLiteral("This source type is not available in this build. Its settings are kept "
					     "unchanged in the collection."));
		lay->addWidget(c);
	}
	if (info.missingFiles > 0) {
		auto *warn = new QLabel(row);
		warn->setPixmap(icon(QStringLiteral("warning"), theme::warn).pixmap(QSize(16, 16)));
		warn->setToolTip(info.missingFiles == 1 ? QStringLiteral("1 file used by this source is missing.")
							       : QStringLiteral("%1 files used by this source are missing.").arg(info.missingFiles));
		lay->addWidget(warn);
	}

	const int64_t id = info.id;
	auto *eye = new QToolButton(row);
	eye->setCheckable(true);
	eye->setChecked(info.visible);
	eye->setIcon(icon(info.visible ? QStringLiteral("eye") : QStringLiteral("eye-off")));
	eye->setIconSize(QSize(16, 16));
	eye->setToolTip(info.visible ? QStringLiteral("Visible — click to hide") : QStringLiteral("Hidden — click to show"));
	eye->setAccessibleName(QStringLiteral("Visibility of %1").arg(info.name));
	eye->setFocusPolicy(Qt::TabFocus);
	connect(eye, &QToolButton::toggled, this,
		[this, id](bool on) { m_studio->engine()->setItemVisible(m_scene, id, on); });
	lay->addWidget(eye);

	auto *lock = new QToolButton(row);
	lock->setCheckable(true);
	lock->setChecked(info.locked);
	lock->setIcon(icon(info.locked ? QStringLiteral("lock") : QStringLiteral("unlock")));
	lock->setIconSize(QSize(16, 16));
	lock->setToolTip(info.locked ? QStringLiteral("Locked — click to unlock") : QStringLiteral("Unlocked — click to lock"));
	lock->setAccessibleName(QStringLiteral("Lock of %1").arg(info.name));
	lock->setFocusPolicy(Qt::TabFocus);
	connect(lock, &QToolButton::toggled, this,
		[this, id](bool on) { m_studio->engine()->setItemLocked(m_scene, id, on); });
	lay->addWidget(lock);
	return row;
}

void SourcesPanel::refresh()
{
	BroadcastEngine *engine = m_studio->engine();
	m_scene = engine->editSceneUuid();
	m_items = m_scene.isEmpty() ? QVector<SceneItemInfo>() : engine->sceneItems(m_scene);
	updateEditNote();
	const int64_t selected = engine->selectedItem();

	m_updating = true;
	m_list->clear();
	for (const SceneItemInfo &info : m_items) {
		auto *item = new QListWidgetItem(m_list);
		item->setData(Qt::UserRole, qlonglong(info.id));
		item->setData(Qt::AccessibleTextRole,
			      QStringLiteral("%1, %2%3%4")
				      .arg(info.name, info.typeName, info.visible ? QString() : QStringLiteral(", hidden"),
					   info.locked ? QStringLiteral(", locked") : QString()));
		item->setSizeHint(QSize(0, 34));
		m_list->setItemWidget(item, rowWidget(info));
		if (info.id == selected)
			m_list->setCurrentItem(item);
	}
	m_updating = false;

	QStringList kept;
	for (const PreservedData &k : engine->preservedData())
		if (k.kind == PreservedData::Kind::SceneItem && k.ownerUuid == m_scene)
			kept << QStringLiteral("%1 (%2)").arg(k.name, k.typeId);
	m_kept->setText(kept.isEmpty() ? QString()
				       : QStringLiteral("Also in this scene, kept unchanged but not loaded (plugin not "
							"available): %1")
						 .arg(kept.join(QStringLiteral(", "))));
	m_kept->setVisible(!kept.isEmpty());
	updateActions();
}

void SourcesPanel::syncSelection()
{
	const int64_t selected = m_studio->engine()->selectedItem();
	m_updating = true;
	if (selected == 0) {
		m_list->setCurrentRow(-1);
		m_list->clearSelection();
	}
	for (int i = 0; i < m_list->count(); ++i)
		if (m_list->item(i)->data(Qt::UserRole).toLongLong() == selected)
			m_list->setCurrentRow(i);
	m_updating = false;
	updateActions();
}

void SourcesPanel::updateActions()
{
	const bool has = selectedItem() != 0;
	const int row = m_list->currentRow();
	m_add->setEnabled(!m_scene.isEmpty());
	m_props->setEnabled(has);
	m_remove->setEnabled(has);
	m_up->setEnabled(has && row > 0);
	m_down->setEnabled(has && row >= 0 && row < m_list->count() - 1);
}

void SourcesPanel::populateAddMenu()
{
	m_addMenu->clear();
	BroadcastEngine *engine = m_studio->engine();
	const QVector<SourceTypeInfo> types = engine->sourceTypes();
	for (const SourceTypeInfo &t : types) {
		QAction *a = m_addMenu->addAction(icon(iconForSourceType(t.id)), t.displayName);
		if (!t.available) {
			a->setEnabled(false);
			a->setText(t.displayName + QStringLiteral(" — unavailable"));
			a->setToolTip(t.reason);
			continue;
		}
		connect(a, &QAction::triggered, this, [this, t]() { addSourceOfType(t); });
	}
	QMenu *nested = m_addMenu->addMenu(icon(QStringLiteral("scenes")), QStringLiteral("Existing scene"));
	int count = 0;
	for (const SceneInfo &s : engine->scenes()) {
		if (s.uuid == m_scene)
			continue;
		++count;
		const QString uuid = s.uuid;
		nested->addAction(s.name, this, [this, uuid]() {
			QString error;
			if (!m_studio->engine()->addExistingScene(m_scene, uuid, &error))
				showError(this, QStringLiteral("Scene not added"), error);
		});
	}
	nested->setEnabled(count > 0);
}

void SourcesPanel::addSourceOfType(const SourceTypeInfo &type)
{
	if (m_scene.isEmpty())
		return;
	BroadcastEngine *engine = m_studio->engine();
	const QString name = askText(this, QStringLiteral("Add %1").arg(type.displayName),
				     QStringLiteral("Source name"), engine->uniqueSourceName(type.displayName));
	if (name.isEmpty())
		return;
	QString error;
	const int64_t id = engine->addSource(m_scene, type.id, name, QStringLiteral("{}"), &error);
	if (!id) {
		showError(this, QStringLiteral("Source not added"), error);
		return;
	}
	engine->selectItem(m_scene, id);
	engine->openItemProperties(window(), m_scene, id);
}

void SourcesPanel::removeSelected()
{
	const SceneItemInfo *info = infoFor(selectedItem());
	if (!info)
		return;
	if (!confirm(this, QStringLiteral("Remove source"),
		     QStringLiteral("Remove “%1” from this scene? Other scenes that use the same source keep it.")
			     .arg(info->name),
		     QStringLiteral("Remove source")))
		return;
	m_studio->engine()->removeItem(m_scene, info->id);
}

void SourcesPanel::renameSelected()
{
	const SceneItemInfo *info = infoFor(selectedItem());
	if (!info)
		return;
	const QString old = info->name;
	const QString sourceUuid = info->sourceUuid;
	const QString name = askText(this, QStringLiteral("Rename source"), QStringLiteral("Source name"), old);
	if (name.isEmpty() || name == old)
		return;
	QString error;
	if (!m_studio->engine()->renameSource(sourceUuid, name, &error))
		showError(this, QStringLiteral("Source not renamed"), error);
}

void SourcesPanel::openProperties()
{
	const int64_t id = selectedItem();
	if (id)
		m_studio->engine()->openItemProperties(window(), m_scene, id);
}

void SourcesPanel::moveSelected(int delta)
{
	const int64_t id = selectedItem();
	if (id)
		m_studio->engine()->moveItem(m_scene, id, delta);
}

void SourcesPanel::toggleVisible()
{
	const SceneItemInfo *info = infoFor(selectedItem());
	if (info)
		m_studio->engine()->setItemVisible(m_scene, info->id, !info->visible);
}

void SourcesPanel::showAddMenu()
{
	if (m_add->isEnabled())
		m_add->showMenu();
}

// Studio Mode: says whether edits here reach Program now. A preview scene
// that is not on Program keeps layout changes off the stream until the
// transition; a source's own settings, filters and audio are shared by every
// scene that shows it, so they change on Program at once wherever it is.
void SourcesPanel::updateEditNote()
{
	BroadcastEngine *engine = m_studio->engine();
	const bool studio = engine->studioMode();
	m_list->setAccessibleName(studio ? QStringLiteral("Sources in the preview scene")
					 : QStringLiteral("Sources in the current scene"));
	if (!studio || m_scene.isEmpty()) {
		m_editNote->setVisible(false);
		return;
	}
	const bool live = engine->sourceOnProgram(m_scene);
	m_editNote->setText(live ? QStringLiteral("This scene is on Program: changes show on the stream and the recording now.")
				 : QStringLiteral("Preview: changes here reach Program when you transition. A source's "
						  "settings, filters and audio change at once wherever it is on Program."));
	setTone(m_editNote, live ? QStringLiteral("warn") : QString());
	m_editNote->setVisible(true);
}

} // namespace spindle::ui

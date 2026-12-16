// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/TransitionsManager.hpp"

#include "app/Studio.hpp"
#include "core/Paths.hpp"
#include "engine/BroadcastEngine.hpp"
#include "migration/TransitionReconcile.hpp"
#include "ui/Icons.hpp"
#include "ui/Widgets.hpp"

#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace spindle::ui {

using namespace engine;

namespace {

constexpr int kNameRole = Qt::UserRole;
constexpr int kAvailableRole = Qt::UserRole + 1;

QFrame *card(QWidget *parent, const QString &title, const QString &hint, QVBoxLayout **body)
{
	auto *c = panel(parent, "Card");
	auto *lay = new QVBoxLayout(c);
	lay->setContentsMargins(20, 18, 20, 18);
	lay->setSpacing(12);
	if (!title.isEmpty())
		lay->addWidget(label(title, "SectionTitle", c));
	if (!hint.isEmpty()) {
		auto *h = label(hint, "Muted", c);
		h->setWordWrap(true);
		lay->addWidget(h);
	}
	*body = lay;
	return c;
}

TransitionInfo infoFor(BroadcastEngine *engine, const QString &name, bool *found = nullptr)
{
	for (const TransitionInfo &t : engine->transitions())
		if (t.name == name) {
			if (found)
				*found = true;
			return t;
		}
	if (found)
		*found = false;
	return {};
}

QString videoFilter()
{
	return QStringLiteral("Video (*.webm *.mov *.mp4 *.mkv)");
}

} // namespace

TransitionsManager::TransitionsManager(Studio *studio, QWidget *parent) : QWidget(parent), m_studio(studio)
{
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(0, 0, 0, 0);
	lay->setSpacing(16);

	// --- the collection's transitions ---
	QVBoxLayout *tLay = nullptr;
	auto *tCard = card(this, QStringLiteral("Transitions in this collection"),
			   QStringLiteral("Saved with the scene collection. The one marked “Switches” is used when you "
					  "change scenes, unless the scene you switch to has its own."),
			   &tLay);
	auto *row = new QHBoxLayout;
	row->setSpacing(14);
	m_list = new QListWidget(tCard);
	m_list->setObjectName(QStringLiteral("TransitionList"));
	m_list->setAccessibleName(QStringLiteral("Transitions"));
	m_list->setMinimumHeight(176);
	m_list->setUniformItemSizes(true);
	row->addWidget(m_list, 3);

	auto *actions = new QVBoxLayout;
	actions->setSpacing(8);
	m_add = new QToolButton(tCard);
	m_add->setText(QStringLiteral("Add transition"));
	m_add->setIcon(icon(QStringLiteral("add")));
	m_add->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
	m_add->setPopupMode(QToolButton::InstantPopup);
	m_add->setProperty("variant", QStringLiteral("secondary"));
	m_add->setAccessibleName(QStringLiteral("Add transition"));
	auto *addMenu = new QMenu(m_add);
	for (const QString &id : studio->engine()->transitionTypes()) {
		if (id == QLatin1String("cut_transition"))
			continue; // one Cut is enough and it has nothing to set
		QAction *a = addMenu->addAction(transitionLabel(id));
		connect(a, &QAction::triggered, this, [this, id]() { addTransition(id); });
	}
	m_add->setMenu(addMenu);
	m_use = button(QStringLiteral("Use for switches"), QStringLiteral("primary"), tCard);
	m_props = button(QStringLiteral("Properties…"), QString(), tCard);
	m_rename = button(QStringLiteral("Rename…"), QString(), tCard);
	m_remove = button(QStringLiteral("Remove"), QStringLiteral("danger"), tCard);
	actions->addWidget(m_add);
	actions->addWidget(m_use);
	actions->addWidget(m_props);
	actions->addWidget(m_rename);
	actions->addWidget(m_remove);
	actions->addStretch(1);
	row->addLayout(actions, 0);
	tLay->addLayout(row);

	auto *detail = new QFormLayout;
	detail->setHorizontalSpacing(18);
	detail->setVerticalSpacing(8);
	m_detailType = label(QString(), nullptr, tCard);
	m_detailState = label(QString(), "Muted", tCard);
	m_detailState->setWordWrap(true);
	detail->addRow(label(QStringLiteral("Kind"), "Muted", tCard), m_detailType);
	m_mediaRow = new QWidget(tCard);
	auto *mediaLay = new QHBoxLayout(m_mediaRow);
	mediaLay->setContentsMargins(0, 0, 0, 0);
	m_detailMedia = elidedLabel(QString(), m_mediaRow);
	m_detailMedia->setMinimumWidth(120);
	m_relink = button(QStringLiteral("Relink…"), QString(), m_mediaRow);
	m_relink->setToolTip(QStringLiteral("Choose the stinger video file"));
	mediaLay->addWidget(m_detailMedia, 1);
	mediaLay->addWidget(m_relink);
	detail->addRow(label(QStringLiteral("Media"), "Muted", tCard), m_mediaRow);
	detail->addRow(label(QStringLiteral("State"), "Muted", tCard), m_detailState);
	m_duration = new QSpinBox(tCard);
	m_duration->setRange(50, 20000);
	m_duration->setSingleStep(50);
	m_duration->setSuffix(QStringLiteral(" ms"));
	m_duration->setKeyboardTracking(false);
	m_duration->setAccessibleName(QStringLiteral("Transition duration"));
	m_duration->setToolTip(QStringLiteral("Length of transitions that can be timed (Fade, Swipe, Slide, …). Cut and "
					      "stingers set their own."));
	m_duration->setMaximumWidth(140);
	detail->addRow(label(QStringLiteral("Duration"), "Muted", tCard), m_duration);
	tLay->addLayout(detail);
	lay->addWidget(tCard);

	// --- per-scene overrides ---
	QVBoxLayout *oLay = nullptr;
	auto *oCard = card(this, QStringLiteral("Scene overrides"),
			   QStringLiteral("A scene can switch in with its own transition, for example a stinger into "
					  "“Be right back”."),
			   &oLay);
	m_overridesBox = new QWidget(oCard);
	oLay->addWidget(m_overridesBox);
	lay->addWidget(oCard);

	// --- from OBS ---
	QVBoxLayout *bLay = nullptr;
	auto *bCard = card(this, QStringLiteral("Bring over from OBS"),
			   QStringLiteral("Compares an OBS scene collection with this one and lists what differs. The OBS "
					  "file is only read. Nothing changes until you confirm, and the collection is "
					  "backed up first."),
			   &bLay);
	m_obsHint = label(QString(), "Muted", bCard);
	m_obsHint->setWordWrap(true);
	bLay->addWidget(m_obsHint);
	auto *bRow = new QHBoxLayout;
	bRow->setSpacing(8);
	m_compareImport = button(QStringLiteral("Compare with the imported OBS copy…"), QString(), bCard);
	auto *compareFile = button(QStringLiteral("Choose an OBS collection…"), QString(), bCard);
	bRow->addWidget(m_compareImport);
	bRow->addWidget(compareFile);
	bRow->addStretch(1);
	bLay->addLayout(bRow);
	lay->addWidget(bCard);
	lay->addStretch(1);

	connect(m_list, &QListWidget::currentRowChanged, this, &TransitionsManager::updateDetail);
	connect(m_list, &QListWidget::itemDoubleClicked, this, [this]() {
		if (m_use->isEnabled())
			m_use->click();
	});
	connect(m_use, &QPushButton::clicked, this, [this]() {
		QString err;
		if (!m_studio->engine()->setCurrentTransition(selectedName(), &err))
			showError(this, QStringLiteral("Transition"), err);
	});
	connect(m_props, &QPushButton::clicked, this,
		[this]() { m_studio->engine()->openTransitionProperties(window(), selectedName()); });
	connect(m_rename, &QPushButton::clicked, this, &TransitionsManager::renameSelected);
	connect(m_remove, &QPushButton::clicked, this, &TransitionsManager::removeSelected);
	connect(m_relink, &QPushButton::clicked, this, &TransitionsManager::relinkSelected);
	connect(m_duration, &QSpinBox::valueChanged, this, [this](int ms) {
		if (!m_reloading)
			m_studio->engine()->setTransitionDurationMs(ms);
	});
	connect(m_compareImport, &QPushButton::clicked, this,
		[this]() { compareWithObs(m_studio->obsTransitionSource()); });
	connect(compareFile, &QPushButton::clicked, this, [this]() {
		QString start = QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation))
					.filePath(QStringLiteral("obs-studio/basic/scenes"));
		if (!QFileInfo::exists(start))
			start = QDir::homePath();
		const QString f = QFileDialog::getOpenFileName(this, QStringLiteral("OBS scene collection (read only)"), start,
							       QStringLiteral("Scene collection (*.json)"), nullptr,
							       QFileDialog::ReadOnly);
		if (!f.isEmpty())
			compareWithObs(f);
	});

	// The engine signals from inside the calls above; reload on the next turn
	// of the event loop so no widget is rebuilt under its own signal.
	auto later = [this]() { QTimer::singleShot(0, this, &TransitionsManager::reload); };
	connect(studio->engine(), &BroadcastEngine::transitionsChanged, this, later);
	connect(studio->engine(), &BroadcastEngine::scenesChanged, this, later);
	connect(studio, &Studio::activeCollectionChanged, this, later);
	reload();
}

QString TransitionsManager::selectedName() const
{
	const QListWidgetItem *item = m_list->currentItem();
	return item ? item->data(kNameRole).toString() : QString();
}

void TransitionsManager::reload()
{
	m_reloading = true;
	BroadcastEngine *engine = m_studio->engine();
	const QString keep = selectedName();
	const QString current = engine->currentTransition();
	{
		const QSignalBlocker block(m_list);
		m_list->clear();
		for (const TransitionInfo &t : engine->transitions()) {
			QString text = t.name;
			if (t.name == current)
				text += QStringLiteral("   ·  Switches");
			auto *item = new QListWidgetItem(text, m_list);
			item->setData(kNameRole, t.name);
			item->setData(kAvailableRole, t.available);
			QString tip = t.typeName;
			if (!t.available) {
				item->setIcon(icon(QStringLiteral("warning")));
				tip = QStringLiteral("Its plugin is not loaded. Kept unchanged in the collection.");
				item->setForeground(palette().color(QPalette::Disabled, QPalette::Text));
			} else if (t.mediaMissing) {
				item->setIcon(icon(QStringLiteral("warning")));
				tip += QStringLiteral(" · media file not found");
			} else {
				item->setIcon(icon(QStringLiteral("transition")));
			}
			if (t.name == current) {
				QFont f = item->font();
				f.setBold(true);
				item->setFont(f);
			}
			item->setToolTip(tip);
		}
		int row = 0;
		for (int i = 0; i < m_list->count(); ++i)
			if (m_list->item(i)->data(kNameRole).toString() == (keep.isEmpty() ? current : keep))
				row = i;
		m_list->setCurrentRow(row);
	}
	{
		const QSignalBlocker block(m_duration);
		m_duration->setValue(engine->transitionDurationMs());
	}
	const QString source = m_studio->obsTransitionSource();
	m_compareImport->setEnabled(!source.isEmpty());
	m_obsHint->setText(source.isEmpty()
				   ? QStringLiteral("This collection was not imported from OBS, so there is no import copy. "
						    "You can still choose an OBS collection file.")
				   : QStringLiteral("This collection was imported from OBS (%1). Studio kept a read-only copy "
						    "of that file.")
					     .arg(QFileInfo(source).fileName()));
	updateDetail();
	reloadOverrides();
	m_reloading = false;
}

QString TransitionsManager::overrideSignature() const
{
	BroadcastEngine *engine = m_studio->engine();
	QStringList parts;
	for (const TransitionInfo &t : engine->transitions())
		parts << t.name + (t.available ? QStringLiteral("+") : QStringLiteral("-")) +
				 (t.fixedDuration ? QStringLiteral("f") : QString());
	parts << QStringLiteral("|");
	for (const SceneInfo &s : engine->scenes()) {
		int ms = 0;
		const QString over = engine->sceneTransitionOverride(s.uuid, &ms);
		parts << s.uuid + QLatin1Char('=') + s.name + QLatin1Char('>') + over + QLatin1Char('@') + QString::number(ms);
	}
	return parts.join(QChar(0x1f));
}

void TransitionsManager::reloadOverrides()
{
	BroadcastEngine *engine = m_studio->engine();
	const QString sig = overrideSignature();
	if (m_overridesForm && sig == m_overrideSignature)
		return; // nothing the rows show has changed (keeps keyboard focus in place)
	m_overrideSignature = sig;
	delete m_overridesBox->layout();
	for (QWidget *w : m_overridesBox->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly))
		w->deleteLater();
	m_overridesForm = new QFormLayout(m_overridesBox);
	m_overridesForm->setContentsMargins(0, 0, 0, 0);
	m_overridesForm->setHorizontalSpacing(18);
	m_overridesForm->setVerticalSpacing(8);
	const QVector<SceneInfo> scenes = engine->scenes();
	if (scenes.isEmpty()) {
		m_overridesForm->addRow(label(QStringLiteral("No scenes in this collection."), "Muted", m_overridesBox));
		return;
	}
	QVector<TransitionInfo> list = engine->transitions();
	for (const SceneInfo &scene : scenes) {
		auto *rowW = new QWidget(m_overridesBox);
		auto *rowLay = new QHBoxLayout(rowW);
		rowLay->setContentsMargins(0, 0, 0, 0);
		rowLay->setSpacing(8);
		auto *combo = new QComboBox(rowW);
		combo->setAccessibleName(QStringLiteral("Transition into %1").arg(scene.name));
		combo->addItem(QStringLiteral("Use the switching transition"), QString());
		for (const TransitionInfo &t : list)
			if (t.available)
				combo->addItem(t.name, t.name);
		auto *ms = new QSpinBox(rowW);
		ms->setRange(0, 20000);
		ms->setSingleStep(50);
		ms->setSuffix(QStringLiteral(" ms"));
		ms->setSpecialValueText(QStringLiteral("Default length"));
		ms->setKeyboardTracking(false);
		ms->setAccessibleName(QStringLiteral("Override duration for %1").arg(scene.name));
		ms->setMaximumWidth(150);
		int overrideMs = 0;
		const QString over = engine->sceneTransitionOverride(scene.uuid, &overrideMs);
		const int idx = combo->findData(over);
		combo->setCurrentIndex(idx < 0 ? 0 : idx);
		if (!over.isEmpty() && idx < 0) {
			// The override names a transition that is gone; show it rather than hide it.
			combo->addItem(icon(QStringLiteral("warning")), QStringLiteral("%1 (missing)").arg(over), over);
			combo->setCurrentIndex(combo->count() - 1);
		}
		ms->setValue(overrideMs);
		auto syncMs = [this, combo, ms]() {
			bool found = false;
			const TransitionInfo t = infoFor(m_studio->engine(), combo->currentData().toString(), &found);
			ms->setEnabled(found && !t.fixedDuration);
		};
		syncMs();
		const QString uuid = scene.uuid;
		auto commit = [this, uuid, combo, ms, syncMs]() {
			if (m_reloading)
				return;
			syncMs();
			m_studio->engine()->setSceneTransitionOverride(uuid, combo->currentData().toString(),
								       ms->isEnabled() ? ms->value() : 0);
			m_overrideSignature = overrideSignature(); // these rows already show it
		};
		connect(combo, &QComboBox::activated, this, commit);
		connect(ms, &QSpinBox::valueChanged, this, commit);
		rowLay->addWidget(combo, 1);
		rowLay->addWidget(ms);
		auto *name = elidedLabel(scene.name, m_overridesBox);
		name->setObjectName(QStringLiteral("Muted"));
		name->setMinimumWidth(90);
		name->setMaximumWidth(220);
		name->setToolTip(scene.name);
		m_overridesForm->addRow(name, rowW);
	}
}

void TransitionsManager::updateDetail()
{
	BroadcastEngine *engine = m_studio->engine();
	const QString name = selectedName();
	bool found = false;
	const TransitionInfo t = infoFor(engine, name, &found);
	const bool usable = found && t.available;
	m_use->setEnabled(usable && name != engine->currentTransition());
	m_props->setEnabled(usable && t.configurable);
	m_rename->setEnabled(usable && !t.builtin);
	m_remove->setEnabled(found && !t.builtin);
	m_remove->setToolTip(t.builtin ? QStringLiteral("Fade and Cut are always available") : QString());
	m_detailType->setText(found ? t.typeName : QStringLiteral("—"));
	const bool stinger = t.typeId == QLatin1String("obs_stinger_transition");
	m_mediaRow->setVisible(stinger);
	m_relink->setEnabled(usable);
	if (stinger) {
		setElidedText(m_detailMedia, t.mediaPath.isEmpty() ? QStringLiteral("No file chosen")
								   : QFileInfo(t.mediaPath).fileName());
		m_detailMedia->setToolTip(t.mediaPath.isEmpty() ? QString() : paths::forDisplay(t.mediaPath));
	}
	QString state;
	QString tone = QStringLiteral("muted");
	if (!found) {
		state = QStringLiteral("Select a transition.");
	} else if (!t.available) {
		state = QStringLiteral("Its plugin is not loaded here. It stays in the collection unchanged and can be "
				       "removed.");
		tone = QStringLiteral("warn");
	} else if (t.mediaMissing) {
		state = QStringLiteral("The media file is not on this computer. Switches with it fall back to a cut until "
				       "you relink it.");
		tone = QStringLiteral("warn");
	} else if (name == engine->currentTransition()) {
		state = t.fixedDuration ? QStringLiteral("Used for scene switches. It sets its own length.")
					: QStringLiteral("Used for scene switches.");
		tone = QStringLiteral("ok");
	} else {
		state = QStringLiteral("Available. Choose “Use for switches” or pick it for a scene below.");
	}
	m_detailState->setText(state);
	setTone(m_detailState, tone);
	bool curFound = false;
	const TransitionInfo cur = infoFor(engine, engine->currentTransition(), &curFound);
	m_duration->setEnabled(!(curFound && cur.fixedDuration));
}

void TransitionsManager::addTransition(const QString &typeId)
{
	BroadcastEngine *engine = m_studio->engine();
	QJsonObject settings;
	if (typeId == QLatin1String("obs_stinger_transition")) {
		const QString f = QFileDialog::getOpenFileName(this, QStringLiteral("Stinger video"), QDir::homePath(),
							       videoFilter());
		if (f.isEmpty())
			return;
		settings.insert(QStringLiteral("path"), QDir::toNativeSeparators(f));
		settings.insert(QStringLiteral("tp_type"), 0);
		settings.insert(QStringLiteral("transition_point"), 500);
	}
	QString base = transitionLabel(typeId);
	QString name = base;
	for (int n = 2; infoFor(engine, name).name == name && !name.isEmpty(); ++n)
		name = QStringLiteral("%1 %2").arg(base, QString::number(n));
	name = askText(this, QStringLiteral("Add transition"), QStringLiteral("Name"), name);
	if (name.isEmpty())
		return;
	QString err;
	const QString json =
		settings.isEmpty() ? QString() : QString::fromUtf8(QJsonDocument(settings).toJson(QJsonDocument::Compact));
	if (!engine->addTransition(typeId, name, json, &err)) {
		showError(this, QStringLiteral("Add transition"), err);
		return;
	}
	reload();
	for (int i = 0; i < m_list->count(); ++i)
		if (m_list->item(i)->data(kNameRole).toString() == name)
			m_list->setCurrentRow(i);
	if (infoFor(engine, name).configurable)
		engine->openTransitionProperties(window(), name);
}

void TransitionsManager::renameSelected()
{
	const QString from = selectedName();
	const QString to = askText(this, QStringLiteral("Rename transition"), QStringLiteral("New name"), from);
	if (to.isEmpty() || to == from)
		return;
	QString err;
	if (!m_studio->engine()->renameTransition(from, to, &err))
		showError(this, QStringLiteral("Rename transition"), err);
}

void TransitionsManager::removeSelected()
{
	const QString name = selectedName();
	if (name.isEmpty())
		return;
	const bool current = name == m_studio->engine()->currentTransition();
	if (!confirm(this, QStringLiteral("Remove transition"),
		     current ? QStringLiteral("Remove “%1”? It is used for scene switches; Fade takes over. Scenes that "
					      "override with it switch with Fade too.")
				       .arg(name)
			     : QStringLiteral("Remove “%1”? Scenes that override with it use the switching transition "
					      "instead. The media file itself is not touched.")
				       .arg(name),
		     QStringLiteral("Remove")))
		return;
	QString err;
	if (!m_studio->engine()->removeTransition(name, &err))
		showError(this, QStringLiteral("Remove transition"), err);
}

void TransitionsManager::relinkSelected()
{
	const QString name = selectedName();
	const TransitionInfo t = infoFor(m_studio->engine(), name);
	QString start = t.mediaPath.isEmpty() ? QDir::homePath() : QFileInfo(t.mediaPath).absolutePath();
	if (!QFileInfo::exists(start))
		start = QDir::homePath();
	const QString f = QFileDialog::getOpenFileName(this, QStringLiteral("Stinger video for %1").arg(name), start,
						       videoFilter());
	if (f.isEmpty())
		return;
	QJsonObject s{{QStringLiteral("path"), QDir::toNativeSeparators(f)}};
	QString err;
	if (!m_studio->engine()->updateTransitionSettings(
		    name, QString::fromUtf8(QJsonDocument(s).toJson(QJsonDocument::Compact)), &err))
		showError(this, QStringLiteral("Relink"), err);
	else
		emit m_studio->notify(QStringLiteral("info"),
				      QStringLiteral("%1 now plays %2.").arg(name, QFileInfo(f).fileName()));
}

void TransitionsManager::compareWithObs(const QString &file)
{
	if (file.isEmpty())
		return;
	QString err;
	const migration::TransitionPlan plan =
		migration::planTransitionReconcileFromFile(file, m_studio->engine(), &err);
	if (!err.isEmpty()) {
		showError(this, QStringLiteral("Compare with OBS"), err);
		return;
	}
	if (plan.isEmpty()) {
		QString text = QStringLiteral("The transitions already match %1.").arg(plan.sourceLabel);
		if (!plan.notes.isEmpty())
			text += QStringLiteral("\n\n") + plan.toText();
		confirm(this, QStringLiteral("Compare with OBS"), text, QStringLiteral("OK"), false);
		return;
	}
	const QString text =
		QStringLiteral("%1 differs from this collection:\n\n%2\n\nApply these changes? The collection is backed "
			       "up first; the OBS file is not changed.")
			.arg(plan.sourceLabel, plan.toText());
	if (!confirm(this, QStringLiteral("Bring transitions over from OBS"), text,
		     QStringLiteral("Apply %1 change%2").arg(plan.changes.size()).arg(plan.changes.size() == 1 ? "" : "s"),
		     false))
		return;
	QStringList applied;
	QString backup;
	if (!m_studio->applyTransitionReconcile(plan, &applied, &backup, &err)) {
		showError(this, QStringLiteral("Bring transitions over from OBS"),
			  applied.isEmpty() ? err
					    : QStringLiteral("%1\n\nApplied before it stopped:\n%2\n\nBackup: %3")
						      .arg(err, applied.join(QLatin1Char('\n')), paths::forDisplay(backup)));
		return;
	}
	emit m_studio->notify(QStringLiteral("info"),
			      QStringLiteral("Transitions brought over from OBS (%1 change%2). Backup saved.")
				      .arg(applied.size())
				      .arg(applied.size() == 1 ? "" : "s"));
}

} // namespace spindle::ui

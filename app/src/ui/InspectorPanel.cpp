// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/InspectorPanel.hpp"

#include "app/Studio.hpp"
#include "ui/Widgets.hpp"

#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <cmath>

namespace spindle::ui {

using namespace engine;

namespace {

QDoubleSpinBox *dspin(double min, double max, int decimals, const QString &suffix, QWidget *parent)
{
	auto *s = new QDoubleSpinBox(parent);
	s->setRange(min, max);
	s->setDecimals(decimals);
	s->setSuffix(suffix);
	s->setKeyboardTracking(false);
	s->setAccelerated(true);
	s->setMinimumWidth(80);
	return s;
}

QSpinBox *ispin(QWidget *parent)
{
	auto *s = new QSpinBox(parent);
	s->setRange(0, 16384);
	s->setSuffix(QStringLiteral(" px"));
	s->setKeyboardTracking(false);
	s->setAccelerated(true);
	s->setMinimumWidth(80);
	return s;
}

} // namespace

InspectorPanel::InspectorPanel(Studio *studio, QWidget *parent) : QFrame(parent), m_studio(studio)
{
	setObjectName(QStringLiteral("Panel"));
	auto *outer = new QVBoxLayout(this);
	outer->setContentsMargins(14, 12, 14, 12);
	outer->setSpacing(8);
	outer->addWidget(label(QStringLiteral("Inspector"), "PanelTitle"));

	m_stack = new QStackedWidget(this);
	outer->addWidget(m_stack, 1);

	// Empty state.
	auto *empty = new QWidget(m_stack);
	auto *emptyLay = new QVBoxLayout(empty);
	emptyLay->setContentsMargins(0, 8, 0, 0);
	m_emptyHint = label(QStringLiteral("Select a source in the list, or click it in the preview, to edit its "
					   "position, scale, rotation and crop."),
			    "Muted", empty);
	m_emptyHint->setWordWrap(true);
	emptyLay->addWidget(m_emptyHint);
	emptyLay->addStretch(1);
	m_stack->addWidget(empty);

	// Item editor.
	auto *scroll = new QScrollArea(m_stack);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	auto *editor = new QWidget(scroll);
	auto *lay = new QVBoxLayout(editor);
	lay->setContentsMargins(0, 4, 4, 0);
	lay->setSpacing(8);
	m_name = label(QString(), "SectionTitle", editor);
	m_name->setWordWrap(true);
	m_name->setTextFormat(Qt::PlainText);
	m_type = label(QString(), "Muted", editor);
	m_state = label(QString(), "Hint", editor);
	m_state->setWordWrap(true);
	lay->addWidget(m_name);
	lay->addWidget(m_type);
	lay->addWidget(m_state);

	// Imported web page waiting for review (never loaded automatically).
	m_review = panel(editor, "Card");
	auto *reviewLay = new QVBoxLayout(m_review);
	reviewLay->setContentsMargins(12, 10, 12, 10);
	reviewLay->setSpacing(6);
	auto *reviewTitle = label(QStringLiteral("Web page held for review"), "PanelTitle", m_review);
	setTone(reviewTitle, QStringLiteral("warn"));
	m_reviewText = label(QString(), "Hint", m_review);
	m_reviewText->setWordWrap(true);
	m_reviewText->setTextFormat(Qt::PlainText);
	m_allowPage = button(QStringLiteral("Load this page…"), QString(), m_review);
	reviewLay->addWidget(reviewTitle);
	reviewLay->addWidget(m_reviewText);
	reviewLay->addWidget(m_allowPage, 0, Qt::AlignLeft);
	m_review->hide();
	lay->addWidget(m_review);
	lay->addWidget(divider(editor));

	auto *grid = new QGridLayout;
	grid->setHorizontalSpacing(8);
	grid->setVerticalSpacing(6);
	int r = 0;
	auto row2 = [&](const QString &title, QWidget *a, QWidget *b) {
		auto *l = label(title, "Muted", editor);
		l->setBuddy(a);
		grid->addWidget(l, r, 0);
		grid->addWidget(a, r, 1);
		if (b)
			grid->addWidget(b, r, 2);
		++r;
	};
	m_posX = dspin(-100000, 100000, 1, QStringLiteral(" px"), editor);
	m_posY = dspin(-100000, 100000, 1, QStringLiteral(" px"), editor);
	m_posX->setAccessibleName(QStringLiteral("Position X"));
	m_posY->setAccessibleName(QStringLiteral("Position Y"));
	row2(QStringLiteral("&Position"), m_posX, m_posY);
	m_scaleX = dspin(-10000, 10000, 2, QStringLiteral(" %"), editor);
	m_scaleY = dspin(-10000, 10000, 2, QStringLiteral(" %"), editor);
	m_scaleX->setAccessibleName(QStringLiteral("Scale X"));
	m_scaleY->setAccessibleName(QStringLiteral("Scale Y"));
	row2(QStringLiteral("&Scale"), m_scaleX, m_scaleY);
	m_rotation = dspin(-360, 360, 1, QStringLiteral(" °"), editor);
	m_rotation->setAccessibleName(QStringLiteral("Rotation"));
	m_rotation->setWrapping(true);
	row2(QStringLiteral("&Rotation"), m_rotation, nullptr);
	m_cropL = ispin(editor);
	m_cropR = ispin(editor);
	m_cropT = ispin(editor);
	m_cropB = ispin(editor);
	m_cropL->setAccessibleName(QStringLiteral("Crop left"));
	m_cropR->setAccessibleName(QStringLiteral("Crop right"));
	m_cropT->setAccessibleName(QStringLiteral("Crop top"));
	m_cropB->setAccessibleName(QStringLiteral("Crop bottom"));
	row2(QStringLiteral("Crop &L / R"), m_cropL, m_cropR);
	row2(QStringLiteral("Crop &T / B"), m_cropT, m_cropB);
	grid->setColumnStretch(1, 1);
	grid->setColumnStretch(2, 1);
	lay->addLayout(grid);

	m_size = label(QString(), "Hint", editor);
	m_size->setWordWrap(true);
	lay->addWidget(m_size);
	m_lockedNote = label(QStringLiteral("Locked: unlock it in the source list to edit the transform."), "Hint", editor);
	m_lockedNote->setWordWrap(true);
	setTone(m_lockedNote, QStringLiteral("warn"));
	lay->addWidget(m_lockedNote);

	auto *buttons = new QGridLayout;
	buttons->setSpacing(6);
	m_fit = button(QStringLiteral("Fit to canvas"), QString(), editor);
	m_reset = button(QStringLiteral("Reset transform"), QString(), editor);
	m_props = button(QStringLiteral("Properties…"), QString(), editor);
	buttons->addWidget(m_fit, 0, 0);
	buttons->addWidget(m_reset, 0, 1);
	buttons->addWidget(m_props, 1, 0, 1, 2);
	lay->addLayout(buttons);
	lay->addStretch(1);
	scroll->setWidget(editor);
	m_stack->addWidget(scroll);

	for (QDoubleSpinBox *s : {m_posX, m_posY, m_scaleX, m_scaleY, m_rotation})
		connect(s, &QDoubleSpinBox::valueChanged, this, [this]() { apply(); });
	for (QSpinBox *s : {m_cropL, m_cropT, m_cropR, m_cropB})
		connect(s, &QSpinBox::valueChanged, this, [this]() { apply(); });
	connect(m_fit, &QPushButton::clicked, this, [this]() { m_studio->engine()->fitItemToScreen(m_scene, m_item); });
	connect(m_reset, &QPushButton::clicked, this,
		[this]() { m_studio->engine()->resetItemTransform(m_scene, m_item); });
	connect(m_allowPage, &QPushButton::clicked, this, [this]() {
		QString host;
		if (m_sourceUuid.isEmpty() || !m_studio->isHeldWebPage(m_sourceUuid, &host))
			return;
		if (!confirm(window(), QStringLiteral("Load imported web page"),
			     QStringLiteral("This browser source came from an OBS import. Its page on %1 has not been "
					    "opened yet.\n\nLoading it lets the page run scripts and play audio inside your "
					    "scenes, as it did in OBS. Load it now?")
				     .arg(host),
			     QStringLiteral("Load page"), false))
			return;
		QString err;
		if (!m_studio->allowHeldWebPage(m_sourceUuid, &err))
			showError(window(), QStringLiteral("Page not loaded"), err);
		reload();
	});
	connect(m_props, &QPushButton::clicked, this,
		[this]() { m_studio->engine()->openItemProperties(window(), m_scene, m_item); });

	BroadcastEngine *engine = m_studio->engine();
	connect(engine, &BroadcastEngine::selectionChanged, this, &InspectorPanel::onSelection);
	connect(engine, &BroadcastEngine::currentSceneChanged, this, [this](const QString &uuid) { onSelection(uuid, 0); });
	connect(engine, &BroadcastEngine::itemTransformChanged, this, [this](const QString &scene, qint64 id) {
		if (scene == m_scene && id == m_item)
			reload();
	});
	connect(engine, &BroadcastEngine::sceneItemsChanged, this, [this](const QString &scene) {
		if (scene == m_scene)
			reload();
	});
	onSelection(engine->currentSceneUuid(), engine->selectedItem());
}

void InspectorPanel::onSelection(const QString &scene, qint64 itemId)
{
	m_scene = scene;
	m_item = itemId;
	reload();
}

void InspectorPanel::reload()
{
	BroadcastEngine *engine = m_studio->engine();
	ItemTransform t;
	if (m_item == 0 || !engine->itemTransform(m_scene, m_item, &t)) {
		m_item = 0;
		m_stack->setCurrentIndex(0);
		return;
	}
	SceneItemInfo info;
	for (const SceneItemInfo &i : engine->sceneItems(m_scene))
		if (i.id == m_item)
			info = i;

	m_updating = true;
	m_last = t;
	m_stack->setCurrentIndex(1);
	m_name->setText(info.name);
	m_type->setText(info.typeName);
	QStringList state;
	state << (info.visible ? QStringLiteral("Visible") : QStringLiteral("Hidden"));
	if (info.locked)
		state << QStringLiteral("Locked");
	if (info.missingFiles)
		state << QStringLiteral("%1 missing file(s)").arg(info.missingFiles);
	if (info.unavailableType)
		state << QStringLiteral("Type unavailable in this build");
	m_state->setText(state.join(QStringLiteral(" · ")));
	m_sourceUuid = info.sourceUuid;
	QString heldHost;
	const bool held = info.typeId.startsWith(QLatin1String("browser_source")) &&
			  m_studio->isHeldWebPage(info.sourceUuid, &heldHost);
	if (held)
		m_reviewText->setText(QStringLiteral("Imported from OBS. The page on %1 stays blank until you choose to "
						     "load it.")
					      .arg(heldHost));
	m_review->setVisible(held);

	m_posX->setValue(t.posX);
	m_posY->setValue(t.posY);
	m_scaleX->setValue(t.scaleX * 100.0);
	m_scaleY->setValue(t.scaleY * 100.0);
	m_rotation->setValue(t.rotation);
	m_cropL->setValue(t.cropLeft);
	m_cropT->setValue(t.cropTop);
	m_cropR->setValue(t.cropRight);
	m_cropB->setValue(t.cropBottom);

	const int w = int(std::lround(std::max(0, int(t.sourceWidth) - t.cropLeft - t.cropRight) * std::abs(t.scaleX)));
	const int h = int(std::lround(std::max(0, int(t.sourceHeight) - t.cropTop - t.cropBottom) * std::abs(t.scaleY)));
	if (t.boundsType != 0)
		m_size->setText(QStringLiteral("Source %1 × %2 px · bounding box %3 × %4 px")
					.arg(t.sourceWidth)
					.arg(t.sourceHeight)
					.arg(t.boundsWidth, 0, 'f', 0)
					.arg(t.boundsHeight, 0, 'f', 0));
	else
		m_size->setText(QStringLiteral("Source %1 × %2 px · on canvas %3 × %4 px")
					.arg(t.sourceWidth)
					.arg(t.sourceHeight)
					.arg(w)
					.arg(h));

	const bool editable = !info.locked;
	for (QWidget *w2 : std::initializer_list<QWidget *>{m_posX, m_posY, m_scaleX, m_scaleY, m_rotation, m_cropL,
							      m_cropT, m_cropR, m_cropB, m_fit, m_reset})
		w2->setEnabled(editable);
	m_lockedNote->setVisible(!editable);
	m_props->setEnabled(true);
	m_updating = false;
}

void InspectorPanel::apply()
{
	if (m_updating || m_item == 0)
		return;
	ItemTransform t = m_last;
	t.posX = m_posX->value();
	t.posY = m_posY->value();
	t.scaleX = m_scaleX->value() / 100.0;
	t.scaleY = m_scaleY->value() / 100.0;
	t.rotation = m_rotation->value();
	t.cropLeft = m_cropL->value();
	t.cropTop = m_cropT->value();
	t.cropRight = m_cropR->value();
	t.cropBottom = m_cropB->value();
	if (m_studio->engine()->setItemTransform(m_scene, m_item, t))
		m_last = t;
}

} // namespace spindle::ui

// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/music/TonearmPanel.hpp"

#include "app/Studio.hpp"
#include "engine/BroadcastEngine.hpp"
#include "music/NowPlayingService.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QPointer>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>
#include <iterator>

namespace spindle::ui {

namespace {

struct Choice {
	const char *id;
	const char *label;
};

// Tonearm 0.4.2's ids (src/core/style.cpp presetList, layouts): what the panel
// offers when Tonearm is not loaded, and the labels used when its own are not
// translated. The panel otherwise takes the lists from the plugin.
const Choice kPresets[] = {
	{"glass", "Glass"},         {"minimal", "Minimal"}, {"neon", "Neon"},           {"editorial", "Editorial"},
	{"turntable", "Turntable"}, {"apex", "Apex"},       {"halo", "Halo"},           {"frequency", "Frequency"},
	{"chromatic", "Chromatic"}, {"arcade", "Arcade"},
};
const Choice kLayouts[] = {{"compact", "Compact"}, {"expanded", "Expanded"}, {"square", "Square"}, {"vertical", "Vertical"}};

// style.cpp defaultSize: compact, expanded, square, vertical.
struct SizeRow {
	const char *preset;
	int w[4];
	int h[4];
};
const SizeRow kSizes[] = {
	{"glass", {460, 600, 360, 300}, {100, 196, 360, 460}},
	{"minimal", {420, 600, 360, 300}, {88, 164, 360, 460}},
	{"neon", {460, 600, 360, 300}, {100, 196, 360, 460}},
	{"editorial", {480, 600, 360, 300}, {108, 212, 360, 500}},
	{"turntable", {540, 650, 400, 340}, {132, 220, 400, 540}},
	{"apex", {500, 640, 380, 320}, {104, 184, 380, 480}},
	{"halo", {500, 640, 380, 320}, {100, 180, 380, 500}},
	{"frequency", {520, 680, 380, 320}, {100, 188, 380, 500}},
	{"chromatic", {520, 640, 380, 320}, {116, 200, 380, 500}},
	{"arcade", {500, 640, 380, 320}, {112, 196, 380, 500}},
};

// Keys the audition always overrides (see the header).
const char *const kSample = "sample_when_idle";
const char *const kArtworkMode = "artwork_mode";
const char *const kMotionFolder = "motion_folder";
const char *const kSourceMode = "source_mode";
const char *const kSourceList = "source_list";
// A player keyword no real app matches: with source_mode "only" no session is
// eligible and Tonearm shows its invented sample tracks.
const char *const kNoPlayer = "spindle-studio-qa-no-player";

QJsonObject parse(const QString &json)
{
	return QJsonDocument::fromJson(json.toUtf8()).object();
}

QString compact(const QJsonObject &o)
{
	return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

QLabel *wrapped(const QString &text, const char *objectName, QWidget *parent)
{
	auto *l = label(text, objectName, parent);
	l->setWordWrap(true);
	return l;
}

QComboBox *combo(QWidget *parent, const QString &accessible, std::initializer_list<Choice> items)
{
	auto *c = new QComboBox(parent);
	c->setAccessibleName(accessible);
	for (const Choice &i : items)
		c->addItem(QString::fromUtf8(i.label), QString::fromLatin1(i.id));
	return c;
}

void selectData(QComboBox *c, const QString &id)
{
	const QSignalBlocker block(c);
	const int i = c->findData(id);
	c->setCurrentIndex(i >= 0 ? i : 0);
}

} // namespace

const char *TonearmPanel::typeId()
{
	return "tonearm_now_playing";
}

QStringList TonearmPanel::knownPresetIds()
{
	QStringList ids;
	for (const Choice &c : kPresets)
		ids << QString::fromLatin1(c.id);
	return ids;
}

QStringList TonearmPanel::knownLayoutIds()
{
	QStringList ids;
	for (const Choice &c : kLayouts)
		ids << QString::fromLatin1(c.id);
	return ids;
}

QStringList TonearmPanel::presetIds() const
{
	QStringList ids;
	for (const engine::PropertyChoice &c : m_presetChoices)
		ids << c.value;
	return ids;
}

QStringList TonearmPanel::layoutIds() const
{
	QStringList ids;
	for (const engine::PropertyChoice &c : m_layoutChoices)
		ids << c.value;
	return ids;
}

void TonearmPanel::loadInventory()
{
	// A label Tonearm could not translate comes back as its key
	// ("Preset.glass"): the built-in word, or the id, reads better.
	auto read = [this](const char *key, const Choice *known, size_t knownCount, const char *keyPrefix) {
		QVector<engine::PropertyChoice> out;
		const QVector<engine::PropertyChoice> live =
			m_studio && m_studio->engine()
				? m_studio->engine()->sourceTypeChoices(QString::fromLatin1(typeId()), QString::fromLatin1(key))
				: QVector<engine::PropertyChoice>();
		for (engine::PropertyChoice c : live) {
			if (c.label.isEmpty() || c.label.startsWith(QLatin1String(keyPrefix))) {
				c.label = c.value.left(1).toUpper() + c.value.mid(1);
				for (size_t i = 0; i < knownCount; i++)
					if (c.value == QLatin1String(known[i].id))
						c.label = QString::fromUtf8(known[i].label);
			}
			out.append(c);
		}
		return out;
	};
	m_presetChoices = read("preset", kPresets, std::size(kPresets), "Preset.");
	m_layoutChoices = read("layout", kLayouts, std::size(kLayouts), "Layout.");
	m_inventoryLive = !m_presetChoices.isEmpty() && !m_layoutChoices.isEmpty();
	if (!m_inventoryLive) {
		m_presetChoices.clear();
		m_layoutChoices.clear();
		for (const Choice &c : kPresets)
			m_presetChoices.append({QString::fromLatin1(c.id), QString::fromUtf8(c.label)});
		for (const Choice &c : kLayouts)
			m_layoutChoices.append({QString::fromLatin1(c.id), QString::fromUtf8(c.label)});
	}
}

QSize TonearmPanel::defaultSize(const QString &preset, const QString &layout)
{
	const int li = knownLayoutIds().indexOf(layout);
	for (const SizeRow &r : kSizes)
		if (preset == QLatin1String(r.preset) && li >= 0)
			return QSize(r.w[li], r.h[li]);
	return QSize();
}

TonearmPanel::TonearmPanel(Studio *studio, music::NowPlayingService *nowPlaying, QWidget *parent)
	: QWidget(parent),
	  m_studio(studio),
	  m_nowPlaying(nowPlaying)
{
	loadInventory();
	auto *lay = new QHBoxLayout(this);
	lay->setContentsMargins(0, 0, 0, 0);
	lay->setSpacing(20);

	// Left: target, audition, status and the two explicit actions.
	auto *left = new QVBoxLayout;
	left->setSpacing(10);
	auto *targetRow = new QHBoxLayout;
	targetRow->setSpacing(8);
	m_targetLabel = label(QStringLiteral("Overlay"), "PanelTitle", this);
	targetRow->addWidget(m_targetLabel);
	m_targetCombo = new QComboBox(this);
	m_targetCombo->setAccessibleName(QStringLiteral("Tonearm overlay to edit"));
	m_targetCombo->setMinimumWidth(220);
	targetRow->addWidget(m_targetCombo, 1);
	m_statusChip = chip(QString(), QString(), this);
	targetRow->addWidget(m_statusChip);
	left->addLayout(targetRow);

	auto *frame = panel(this, "Elevated");
	m_auditionHost = new QVBoxLayout(frame);
	m_auditionHost->setContentsMargins(0, 0, 0, 0);
	m_auditionEmpty = wrapped(QString(), "Muted", frame);
	m_auditionEmpty->setAlignment(Qt::AlignCenter);
	m_auditionHost->addWidget(m_auditionEmpty, 1);
	frame->setMinimumSize(440, 248);
	frame->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	frame->setFixedHeight(268);
	left->addWidget(frame);

	m_status = wrapped(QString(), "Hint", this);
	left->addWidget(m_status);
	m_metadata = wrapped(QString(), "Muted", this);
	left->addWidget(m_metadata);

	auto *buttons = new QHBoxLayout;
	buttons->setSpacing(8);
	m_apply = button(QStringLiteral("Apply to overlay"), QStringLiteral("primary"), this);
	m_add = button(QStringLiteral("Add to scene"), QString(), this);
	m_add->setIcon(icon(QStringLiteral("plus")));
	m_discard = button(QStringLiteral("Discard changes"), QStringLiteral("ghost"), this);
	m_more = button(QStringLiteral("All settings…"), QStringLiteral("ghost"), this);
	m_more->setToolTip(QStringLiteral("Tonearm's full properties for the live overlay (colours, fonts, motion, "
					  "music sources). These change the live overlay directly."));
	buttons->addWidget(m_apply);
	buttons->addWidget(m_add);
	buttons->addWidget(m_discard);
	buttons->addStretch(1);
	buttons->addWidget(m_more);
	left->addLayout(buttons);
	m_error = wrapped(QString(), "Hint", this);
	setTone(m_error, QStringLiteral("error"));
	m_error->hide();
	left->addWidget(m_error);
	left->addStretch(1);
	m_leftColumn = left;
	lay->addLayout(left, 5);

	m_controls = buildControls(this);
	lay->addWidget(m_controls, 4);

	m_resync.setSingleShot(true);
	// Tonearm rewrites the look keys on its next video tick after a preset
	// or layout change; read them back once that has happened.
	m_resync.setInterval(250);
	connect(&m_resync, &QTimer::timeout, this, &TonearmPanel::syncControls);

	connect(m_targetCombo, &QComboBox::activated, this, [this](int index) {
		const QString uuid = m_targetCombo->itemData(index).toString();
		if (uuid == m_target)
			return;
		if (m_dirty && !confirm(this, QStringLiteral("Discard overlay changes?"),
					QStringLiteral("The changes in the audition have not been applied. Switching "
						       "overlays discards them."),
					QStringLiteral("Discard and switch"))) {
			selectData(m_targetCombo, m_target);
			return;
		}
		selectTarget(uuid);
	});
	connect(m_apply, &QPushButton::clicked, this, [this]() {
		QString error;
		if (!applyToLive(&error)) {
			m_error->setText(QStringLiteral("Not applied: %1").arg(error));
			m_error->show();
		}
	});
	connect(m_add, &QPushButton::clicked, this, [this]() {
		QString error;
		if (addToScene(&error).isEmpty()) {
			m_error->setText(QStringLiteral("Not added: %1").arg(error));
			m_error->show();
		}
	});
	connect(m_discard, &QPushButton::clicked, this, &TonearmPanel::discard);
	connect(m_more, &QPushButton::clicked, this, [this]() {
		engine::BroadcastEngine *e = m_studio->engine();
		if (m_target.isEmpty() || !e)
			return;
		// The dialog does not block: reload what it changed once it is
		// closed, or a later Apply would write the old settings back (UIB-2).
		const QPointer<TonearmPanel> self(this);
		const QString target = m_target;
		e->openSourcePropertiesByUuid(window(), target, [self, target]() {
			if (self && self->m_target == target)
				self->selectTarget(target);
		});
	});
	if (m_nowPlaying)
		connect(m_nowPlaying, &music::NowPlayingService::changed, this, [this]() {
			if (isVisible())
				updateStatus();
		});
	if (engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr) {
		auto refresh = [this]() {
			if (m_active)
				refreshTargets();
		};
		connect(e, &engine::BroadcastEngine::currentSceneChanged, this, refresh);
		connect(e, &engine::BroadcastEngine::scenesChanged, this, refresh);
		connect(e, &engine::BroadcastEngine::collectionLoaded, this, refresh);
	}
}

TonearmPanel::~TonearmPanel() = default;

bool TonearmPanel::available() const
{
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	return e && e->isSourceTypeAvailable(QString::fromLatin1(typeId()));
}

QWidget *TonearmPanel::auditionWidget() const
{
	return m_audition ? m_audition->widget() : nullptr;
}

void TonearmPanel::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	updateStatus();
}

// --- controls ------------------------------------------------------------------------

QSize TonearmPanel::minimumSizeHint() const
{
	QSize size = QWidget::minimumSizeHint();
	if (m_leftColumn && m_controls)
		size.setWidth(std::max(m_leftColumn->minimumSize().width(), m_controls->minimumSizeHint().width()));
	return size;
}

void TonearmPanel::resizeEvent(QResizeEvent *event)
{
	QWidget::resizeEvent(event);
	fitColumns();
}

// The audition and the controls sit side by side when both fit. On a narrower
// window the controls move under the audition (the tab scrolls), instead of
// running past the edge where the tab cannot scroll sideways.
void TonearmPanel::fitColumns()
{
	auto *box = qobject_cast<QBoxLayout *>(layout());
	if (!box || !m_leftColumn || !m_controls)
		return;
	const int need = m_leftColumn->minimumSize().width() + box->spacing() + m_controls->minimumSizeHint().width();
	const bool sideBySide = width() >= need;
	const QBoxLayout::Direction direction = sideBySide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom;
	if (box->direction() == direction)
		return;
	box->setDirection(direction);
	box->setStretch(0, sideBySide ? 5 : 0);
	box->setStretch(1, sideBySide ? 4 : 1);
	updateGeometry();
}

QWidget *TonearmPanel::buildControls(QWidget *parent)
{
	auto *w = new QWidget(parent);
	auto *v = new QVBoxLayout(w);
	v->setContentsMargins(0, 0, 0, 0);
	v->setSpacing(12);

	v->addWidget(label(QStringLiteral("Preset"), "PanelTitle", w));
	auto *grid = new QGridLayout;
	grid->setHorizontalSpacing(6);
	grid->setVerticalSpacing(6);
	m_presets = new QButtonGroup(w);
	m_presets->setExclusive(true);
	int i = 0;
	for (const engine::PropertyChoice &p : m_presetChoices) {
		auto *b = new QPushButton(p.label, w);
		b->setCheckable(true);
		b->setProperty("toggle", true);
		holdCheckedWidth(b);
		b->setProperty("id", p.value);
		b->setAccessibleName(QStringLiteral("Preset %1").arg(p.label));
		m_presets->addButton(b, i);
		grid->addWidget(b, i / 5, i % 5);
		++i;
	}
	v->addLayout(grid);

	v->addWidget(label(QStringLiteral("Layout"), "PanelTitle", w));
	auto *layouts = new QHBoxLayout;
	layouts->setSpacing(6);
	m_layouts = new QButtonGroup(w);
	m_layouts->setExclusive(true);
	i = 0;
	for (const engine::PropertyChoice &l : m_layoutChoices) {
		auto *b = new QPushButton(l.label, w);
		b->setCheckable(true);
		b->setProperty("toggle", true);
		holdCheckedWidth(b);
		b->setProperty("id", l.value);
		b->setAccessibleName(QStringLiteral("Layout %1").arg(l.label));
		m_layouts->addButton(b, i++);
		layouts->addWidget(b);
	}
	layouts->addStretch(1);
	v->addLayout(layouts);
	m_sizeNote = wrapped(QString(), "Hint", w);
	v->addWidget(m_sizeNote);

	connect(m_presets, &QButtonGroup::idClicked, this, [this](int id) {
		if (id >= 0 && id < m_presetChoices.size())
			change(QJsonObject{{QStringLiteral("preset"), m_presetChoices.at(id).value}});
	});
	connect(m_layouts, &QButtonGroup::idClicked, this, [this](int id) {
		if (id >= 0 && id < m_layoutChoices.size())
			change(QJsonObject{{QStringLiteral("layout"), m_layoutChoices.at(id).value}});
	});

	// Content.
	v->addWidget(label(QStringLiteral("Content"), "PanelTitle", w));
	auto *content = new QGridLayout;
	content->setHorizontalSpacing(16);
	content->setVerticalSpacing(4);
	auto check = [this, w](const QString &text, const char *key) {
		auto *c = new QCheckBox(text, w);
		connect(c, &QCheckBox::toggled, this, [this, key](bool on) {
			if (!m_syncing)
				change(QJsonObject{{QString::fromLatin1(key), on}});
		});
		return c;
	};
	m_showArtwork = check(QStringLiteral("Artwork"), "show_artwork");
	m_showAlbum = check(QStringLiteral("Album"), "show_album");
	m_showProgress = check(QStringLiteral("Progress"), "show_progress");
	m_showApp = check(QStringLiteral("Player name"), "show_source_app");
	content->addWidget(m_showArtwork, 0, 0);
	content->addWidget(m_showAlbum, 0, 1);
	content->addWidget(m_showProgress, 1, 0);
	content->addWidget(m_showApp, 1, 1);
	v->addLayout(content);

	auto *form = new QFormLayout;
	form->setHorizontalSpacing(12);
	form->setVerticalSpacing(8);
	form->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);
	m_time = combo(w, QStringLiteral("Time display"),
		       {{"both", "Elapsed and remaining"}, {"elapsed", "Elapsed"}, {"remaining", "Remaining"}, {"hidden", "Hidden"}});
	form->addRow(label(QStringLiteral("Time"), "Muted", w), m_time);

	// Playback states.
	m_paused = combo(w, QStringLiteral("When paused"), {{"dim", "Dim the card"}, {"keep", "Keep it as is"}, {"hide", "Hide it"}});
	form->addRow(label(QStringLiteral("When paused"), "Muted", w), m_paused);
	m_idle = combo(w, QStringLiteral("When nothing plays"), {{"hide", "Hide the card"}, {"message", "Show a message"}});
	form->addRow(label(QStringLiteral("Nothing playing"), "Muted", w), m_idle);
	m_idleText = new QLineEdit(w);
	m_idleText->setAccessibleName(QStringLiteral("Message when nothing plays"));
	m_idleText->setMaxLength(80);
	form->addRow(label(QStringLiteral("Message"), "Muted", w), m_idleText);
	v->addLayout(form);
	m_sample = new QCheckBox(QStringLiteral("Show sample tracks on stream when nothing plays"), w);
	v->addWidget(m_sample);
	m_sampleWarning = wrapped(QStringLiteral("Sample tracks are invented songs. Viewers would see them as if they "
						 "were playing."),
				  "Hint", w);
	setTone(m_sampleWarning, QStringLiteral("warn"));
	v->addWidget(m_sampleWarning);

	connect(m_time, &QComboBox::activated, this, [this]() {
		change(QJsonObject{{QStringLiteral("time_display"), m_time->currentData().toString()}});
	});
	connect(m_paused, &QComboBox::activated, this, [this]() {
		change(QJsonObject{{QStringLiteral("paused_behavior"), m_paused->currentData().toString()}});
	});
	connect(m_idle, &QComboBox::activated, this, [this]() {
		change(QJsonObject{{QStringLiteral("idle_behavior"), m_idle->currentData().toString()}});
	});
	connect(m_idleText, &QLineEdit::editingFinished, this, [this]() {
		if (!m_syncing)
			change(QJsonObject{{QStringLiteral("idle_text"), m_idleText->text().trimmed()}});
	});
	connect(m_sample, &QCheckBox::toggled, this, [this](bool on) {
		if (!m_syncing)
			change(QJsonObject{{QString::fromLatin1(kSample), on}});
	});

	// Motion and artwork.
	v->addWidget(label(QStringLiteral("Motion and artwork"), "PanelTitle", w));
	m_reducedMotion = check(QStringLiteral("Reduce motion (short fades, no scrolling text, no animated artwork)"),
				"reduced_motion");
	v->addWidget(m_reducedMotion);
	auto *artRow = new QHBoxLayout;
	artRow->setSpacing(10);
	artRow->addWidget(label(QStringLiteral("Artwork"), "Muted", w));
	m_artworkMode = combo(w, QStringLiteral("Artwork mode"),
			      {{"static", "Still cover from the player"},
			       {"local", "Animated, from a folder on this PC"},
			       {"online", "Animated, looked up online…"}});
	artRow->addWidget(m_artworkMode);
	artRow->addStretch(1);
	v->addLayout(artRow);
	m_artworkNote = wrapped(QString(), "Hint", w);
	v->addWidget(m_artworkNote);
	connect(m_artworkMode, &QComboBox::activated, this, &TonearmPanel::chooseArtworkMode);

	// Frequency (frequency preset only).
	m_frequencyBox = new QWidget(w);
	auto *fv = new QVBoxLayout(m_frequencyBox);
	fv->setContentsMargins(0, 0, 0, 0);
	fv->setSpacing(6);
	fv->addWidget(label(QStringLiteral("Frequency meter"), "PanelTitle", m_frequencyBox));
	auto *fr = new QHBoxLayout;
	fr->addWidget(label(QStringLiteral("Listens to"), "Muted", m_frequencyBox));
	m_freqSource = new QComboBox(m_frequencyBox);
	m_freqSource->setAccessibleName(QStringLiteral("Audio source for the frequency meter"));
	m_freqSource->setMinimumWidth(200);
	fr->addWidget(m_freqSource);
	fr->addStretch(1);
	fv->addLayout(fr);
	fv->addWidget(wrapped(QStringLiteral("Tonearm reads this source's sound on this PC to draw the bars. It does not "
					     "change its volume, routing or tracks."),
			      "Hint", m_frequencyBox));
	v->addWidget(m_frequencyBox);
	connect(m_freqSource, &QComboBox::activated, this, [this]() {
		change(QJsonObject{{QStringLiteral("freq_source"), m_freqSource->currentData().toString()},
				   {QStringLiteral("freq_source_name"),
				    m_freqSource->currentData().toString().isEmpty() ? QString() : m_freqSource->currentText()}});
	});

	// Arcade (arcade preset only).
	m_arcadeBox = new QWidget(w);
	auto *af = new QFormLayout(m_arcadeBox);
	af->setContentsMargins(0, 0, 0, 0);
	af->setHorizontalSpacing(12);
	af->setVerticalSpacing(8);
	af->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);
	af->addRow(label(QStringLiteral("Arcade"), "PanelTitle", m_arcadeBox));
	m_arcadeTheme = combo(m_arcadeBox, QStringLiteral("Arcade theme"),
			      {{"scarlet", "Scarlet"}, {"album", "From the album"}, {"custom", "Custom accent"}});
	m_arcadeArt = combo(m_arcadeBox, QStringLiteral("Arcade cover"),
			    {{"pixelated", "Pixelated"}, {"palette", "Palette"}, {"original", "Original"}});
	m_arcadeDetail = combo(m_arcadeBox, QStringLiteral("Arcade detail"),
			       {{"fine", "Fine"}, {"classic", "Classic"}, {"chunky", "Chunky"}});
	m_arcadeCadence = combo(m_arcadeBox, QStringLiteral("Arcade cadence"),
				{{"native", "Smooth"}, {"12fps", "12 fps"}});
	m_arcadeDither = check(QStringLiteral("Dither the palette"), "arcade_dither");
	af->addRow(label(QStringLiteral("Theme"), "Muted", m_arcadeBox), m_arcadeTheme);
	af->addRow(label(QStringLiteral("Cover"), "Muted", m_arcadeBox), m_arcadeArt);
	af->addRow(label(QStringLiteral("Detail"), "Muted", m_arcadeBox), m_arcadeDetail);
	af->addRow(label(QStringLiteral("Cadence"), "Muted", m_arcadeBox), m_arcadeCadence);
	af->addRow(QString(), m_arcadeDither);
	v->addWidget(m_arcadeBox);
	auto arcadeKey = [this](QComboBox *c, const char *key) {
		connect(c, &QComboBox::activated, this,
			[this, c, key]() { change(QJsonObject{{QString::fromLatin1(key), c->currentData().toString()}}); });
	};
	arcadeKey(m_arcadeTheme, "arcade_theme");
	arcadeKey(m_arcadeArt, "arcade_art");
	arcadeKey(m_arcadeDetail, "arcade_detail");
	arcadeKey(m_arcadeCadence, "arcade_cadence");

	v->addStretch(1);
	return w;
}

// --- targets and audition ----------------------------------------------------------

void TonearmPanel::setActive(bool active)
{
	if (active == m_active)
		return;
	m_active = active;
	if (!active) {
		// Leaving the page keeps unapplied changes only as long as the copy
		// lives; it is destroyed here, so say so the next time.
		m_audition.reset();
		m_resync.stop();
		return;
	}
	refreshTargets();
}

void TonearmPanel::setDeterministicAudition(bool on)
{
	m_deterministic = on;
	if (m_active)
		recreateAudition();
}

void TonearmPanel::refreshTargets()
{
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	const bool ok = available();
	m_targetCombo->setEnabled(ok);
	if (!ok) {
		m_audition.reset();
		m_auditionEmpty->setText(QStringLiteral("The Tonearm source is not loaded in this build."));
		m_auditionEmpty->show();
		updateStatus();
		return;
	}
	const QString sceneUuid = e->currentSceneUuid();
	QString sceneName;
	for (const engine::SceneInfo &s : e->scenes())
		if (s.uuid == sceneUuid)
			sceneName = s.name;
	{
		const QSignalBlocker block(m_targetCombo);
		m_targetCombo->clear();
		for (const engine::SceneItemInfo &item : e->sceneItems(sceneUuid))
			if (item.typeId == QLatin1String(typeId()))
				m_targetCombo->addItem(QStringLiteral("%1 · in %2").arg(item.name, sceneName), item.sourceUuid);
		m_targetCombo->addItem(QStringLiteral("New overlay (not in a scene yet)"), QString());
	}
	QString keep = m_target;
	if (m_targetCombo->findData(keep) < 0)
		keep = m_targetCombo->itemData(0).toString();
	if (keep != m_target || !m_audition) {
		selectTarget(keep);
	} else {
		selectData(m_targetCombo, m_target);
		updateStatus();
	}
}

void TonearmPanel::selectTarget(const QString &uuid)
{
	engine::BroadcastEngine *e = m_studio->engine();
	m_target = uuid;
	m_live = uuid.isEmpty() ? QJsonObject() : parse(e->sourceSettingsJson(uuid));
	m_held = QJsonObject();
	selectData(m_targetCombo, uuid);
	m_error->hide();
	setDirty(false);
	recreateAudition();
}

QJsonObject TonearmPanel::auditionOverrides() const
{
	QJsonObject o{{QString::fromLatin1(kSample), true}, {QString::fromLatin1(kArtworkMode), QStringLiteral("static")}};
	if (m_deterministic) {
		o[QString::fromLatin1(kSourceMode)] = QStringLiteral("only");
		o[QString::fromLatin1(kSourceList)] =
			QJsonArray{QJsonObject{{QStringLiteral("value"), QString::fromLatin1(kNoPlayer)}}};
	}
	return o;
}

void TonearmPanel::recreateAudition()
{
	m_audition.reset();
	m_resync.stop();
	if (!m_active || !available()) {
		updateStatus();
		return;
	}
	QJsonObject settings = m_live;
	const QJsonObject overrides = auditionOverrides();
	for (auto it = overrides.begin(); it != overrides.end(); ++it)
		settings[it.key()] = it.value();
	// A new overlay starts from Tonearm's defaults (Glass, Expanded); never
	// create a copy with another preset in its initial settings, which would
	// give a mix of two presets.
	QString error;
	m_audition.reset(m_studio->engine()->createAudition(QString::fromLatin1(typeId()), compact(settings), this, &error));
	if (!m_audition) {
		m_auditionEmpty->setText(QStringLiteral("The audition could not be created: %1").arg(error));
		m_auditionEmpty->show();
		updateStatus();
		return;
	}
	m_auditionEmpty->hide();
	m_auditionHost->addWidget(m_audition->widget(), 1);
	m_audition->widget()->show();
	syncControls();
	refreshFrequencySources();
}

QJsonObject TonearmPanel::auditionSettings() const
{
	return m_audition ? parse(m_audition->settingsJson()) : QJsonObject();
}

QString TonearmPanel::value(const QString &key, const QString &fallback) const
{
	if (m_held.contains(key))
		return m_held.value(key).toString(fallback);
	const QJsonObject a = auditionSettings();
	if (a.contains(key) && !auditionOverrides().contains(key))
		return a.value(key).toString(fallback);
	return m_live.value(key).toString(fallback);
}

bool TonearmPanel::flag(const QString &key, bool fallback) const
{
	if (m_held.contains(key))
		return m_held.value(key).toBool(fallback);
	const QJsonObject a = auditionSettings();
	if (a.contains(key) && !auditionOverrides().contains(key))
		return a.value(key).toBool(fallback);
	return m_live.value(key).toBool(fallback);
}

void TonearmPanel::change(const QJsonObject &patch)
{
	if (!m_audition)
		return;
	const QJsonObject overrides = auditionOverrides();
	QJsonObject toAudition;
	for (auto it = patch.begin(); it != patch.end(); ++it) {
		if (overrides.contains(it.key()) || it.key() == QLatin1String(kMotionFolder))
			m_held[it.key()] = it.value();
		else
			toAudition[it.key()] = it.value();
	}
	if (!toAudition.isEmpty()) {
		QString error;
		if (!m_audition->updateSettings(compact(toAudition), &error)) {
			m_error->setText(error);
			m_error->show();
			return;
		}
	}
	m_error->hide();
	setDirty(true);
	syncControls();
	if (patch.contains(QStringLiteral("preset")) || patch.contains(QStringLiteral("layout")))
		m_resync.start();
}

QJsonObject TonearmPanel::settingsToApply() const
{
	QJsonObject out = auditionSettings();
	const QJsonObject overrides = auditionOverrides();
	const QJsonObject defaults{{QString::fromLatin1(kSample), false},
				   {QString::fromLatin1(kArtworkMode), QStringLiteral("static")},
				   {QString::fromLatin1(kSourceMode), QStringLiteral("auto")},
				   {QString::fromLatin1(kSourceList), QJsonArray()}};
	for (auto it = overrides.begin(); it != overrides.end(); ++it) {
		const QString &k = it.key();
		if (m_held.contains(k))
			out[k] = m_held.value(k);
		else if (m_live.contains(k))
			out[k] = m_live.value(k);
		else
			out[k] = defaults.value(k);
	}
	if (m_held.contains(QString::fromLatin1(kMotionFolder)))
		out[QString::fromLatin1(kMotionFolder)] = m_held.value(QString::fromLatin1(kMotionFolder));
	return out;
}

bool TonearmPanel::applyToLive(QString *error)
{
	engine::BroadcastEngine *e = m_studio->engine();
	if (m_target.isEmpty()) {
		if (error)
			*error = QStringLiteral("No overlay is selected; use Add to scene.");
		return false;
	}
	const QJsonObject settings = settingsToApply();
	if (!e->updateSourceSettings(m_target, compact(settings), error))
		return false;
	m_live = parse(e->sourceSettingsJson(m_target));
	m_held = QJsonObject();
	m_studio->markDirty();
	setDirty(false);
	m_error->hide();
	return true;
}

QString TonearmPanel::addToScene(QString *error)
{
	engine::BroadcastEngine *e = m_studio->engine();
	const QString sceneUuid = e->currentSceneUuid();
	if (sceneUuid.isEmpty() || !m_audition) {
		if (error)
			*error = QStringLiteral("No scene is open.");
		return QString();
	}
	const QJsonObject settings = settingsToApply();
	const QString name = e->uniqueSourceName(QStringLiteral("Now Playing"));
	// Created with Tonearm's defaults, then given the audition's settings
	// (applied_preset/applied_layout included, so nothing is re-applied).
	const int64_t itemId = e->addSource(sceneUuid, QString::fromLatin1(typeId()), name, QStringLiteral("{}"), error);
	if (itemId == 0)
		return QString();
	QString uuid;
	for (const engine::SceneItemInfo &item : e->sceneItems(sceneUuid))
		if (item.id == itemId)
			uuid = item.sourceUuid;
	if (uuid.isEmpty() || !e->updateSourceSettings(uuid, compact(settings), error))
		return QString();
	e->selectItem(sceneUuid, itemId);
	m_studio->markDirty();
	m_target = uuid;
	m_live = parse(e->sourceSettingsJson(uuid));
	m_held = QJsonObject();
	setDirty(false);
	refreshTargets();
	return uuid;
}

void TonearmPanel::discard()
{
	selectTarget(m_target);
}

void TonearmPanel::setDirty(bool dirty)
{
	const bool changed = dirty != m_dirty;
	m_dirty = dirty;
	updateStatus();
	if (changed)
		emit pendingChanged(dirty);
}

// --- reading back ------------------------------------------------------------------

void TonearmPanel::syncControls()
{
	if (!m_audition)
		return;
	m_syncing = true;
	const QString preset = value(QStringLiteral("preset"), QStringLiteral("glass"));
	const QString layout = value(QStringLiteral("layout"), QStringLiteral("expanded"));
	for (QAbstractButton *b : m_presets->buttons())
		b->setChecked(b->property("id").toString() == preset);
	for (QAbstractButton *b : m_layouts->buttons())
		b->setChecked(b->property("id").toString() == layout);
	auto setCheck = [](QCheckBox *c, bool on) {
		const QSignalBlocker block(c);
		c->setChecked(on);
	};
	setCheck(m_showArtwork, flag(QStringLiteral("show_artwork"), true));
	setCheck(m_showAlbum, flag(QStringLiteral("show_album"), true));
	setCheck(m_showProgress, flag(QStringLiteral("show_progress"), true));
	setCheck(m_showApp, flag(QStringLiteral("show_source_app"), false));
	setCheck(m_reducedMotion, flag(QStringLiteral("reduced_motion"), false));
	setCheck(m_sample, flag(QString::fromLatin1(kSample), false));
	setCheck(m_arcadeDither, flag(QStringLiteral("arcade_dither"), false));
	selectData(m_time, value(QStringLiteral("time_display"), QStringLiteral("both")));
	selectData(m_paused, value(QStringLiteral("paused_behavior"), QStringLiteral("dim")));
	selectData(m_idle, value(QStringLiteral("idle_behavior"), QStringLiteral("hide")));
	if (!m_idleText->hasFocus())
		m_idleText->setText(value(QStringLiteral("idle_text"), QStringLiteral("Nothing playing")));
	selectData(m_arcadeTheme, value(QStringLiteral("arcade_theme"), QStringLiteral("scarlet")));
	selectData(m_arcadeArt, value(QStringLiteral("arcade_art"), QStringLiteral("pixelated")));
	selectData(m_arcadeDetail, value(QStringLiteral("arcade_detail"), QStringLiteral("classic")));
	selectData(m_arcadeCadence, value(QStringLiteral("arcade_cadence"), QStringLiteral("native")));
	const bool animated = value(QString::fromLatin1(kArtworkMode), QStringLiteral("static")) == QLatin1String("animated");
	const QString folder = value(QString::fromLatin1(kMotionFolder), QString());
	selectData(m_artworkMode, !animated ? QStringLiteral("static")
				  : folder.isEmpty() ? QStringLiteral("online")
						     : QStringLiteral("local"));
	const int fi = m_freqSource->findData(value(QStringLiteral("freq_source"), QString()));
	if (fi >= 0) {
		const QSignalBlocker block(m_freqSource);
		m_freqSource->setCurrentIndex(fi);
	}
	const QSize size = defaultSize(preset, layout);
	const QString compactNote =
		layout == QLatin1String("compact") ? QStringLiteral(" and hides album and time") : QString();
	m_sizeNote->setText(size.isValid()
				    ? QStringLiteral("Default size for this preset and layout: %1 × %2 px. A new preset "
						     "rewrites colours, fonts and text size; a new layout also resets the size%3.")
					      .arg(size.width())
					      .arg(size.height())
					      .arg(compactNote)
				    : QStringLiteral("Tonearm sets the default size for this preset and layout. A new preset "
						     "rewrites colours, fonts and text size; a new layout also resets the size%1.")
					      .arg(compactNote));
	m_syncing = false;
	updateVisibility();
	updateStatus();
}

void TonearmPanel::updateVisibility()
{
	const QString preset = value(QStringLiteral("preset"), QStringLiteral("glass"));
	m_frequencyBox->setVisible(preset == QLatin1String("frequency"));
	m_arcadeBox->setVisible(preset == QLatin1String("arcade"));
	m_arcadeDither->setVisible(m_arcadeArt->currentData().toString() == QLatin1String("palette"));
	const bool message = m_idle->currentData().toString() == QLatin1String("message");
	m_idleText->setEnabled(message);
	m_sampleWarning->setVisible(m_sample->isChecked());
	const QString mode = m_artworkMode->currentData().toString();
	QString note;
	if (mode == QLatin1String("online"))
		note = QStringLiteral("On stream, Tonearm sends the artist and album to artwork.m8tec.top (an unofficial "
				      "third-party service), itunes.apple.com and Apple's servers to find a video, and keeps "
				      "up to 1 GiB in %1. The audition here always shows the still cover.")
			       .arg(QStringLiteral("%LOCALAPPDATA%\\Tonearm\\MotionCache"));
	else if (mode == QLatin1String("local"))
		note = QStringLiteral("Videos named \"Artist - Album.mp4\" from the chosen folder. Nothing is looked up "
				      "online. The audition here shows the still cover.");
	else
		note = QStringLiteral("The cover the player reports to Windows, read on this PC. No network use.");
	if (mode != QLatin1String("static") && flag(QStringLiteral("reduced_motion"), false))
		note += QStringLiteral(" Reduce motion is on, so the cover stays still anyway.");
	m_artworkNote->setText(note);
}

void TonearmPanel::refreshFrequencySources()
{
	engine::BroadcastEngine *e = m_studio->engine();
	const QString current = value(QStringLiteral("freq_source"), QString());
	const QSignalBlocker block(m_freqSource);
	m_freqSource->clear();
	m_freqSource->addItem(QStringLiteral("None (bars rest)"), QString());
	bool found = current.isEmpty();
	for (const engine::AudioChannelInfo &c : e->audioChannels()) {
		m_freqSource->addItem(c.name, c.sourceUuid);
		found = found || c.sourceUuid == current;
	}
	if (!found)
		m_freqSource->addItem(QStringLiteral("Missing source: %1")
					      .arg(value(QStringLiteral("freq_source_name"), QStringLiteral("unknown"))),
				      current);
	const int i = m_freqSource->findData(current);
	m_freqSource->setCurrentIndex(i >= 0 ? i : 0);
}

void TonearmPanel::chooseArtworkMode(int index)
{
	const QString mode = m_artworkMode->itemData(index).toString();
	if (mode == QLatin1String("static")) {
		change(QJsonObject{{QString::fromLatin1(kArtworkMode), QStringLiteral("static")}});
		return;
	}
	if (mode == QLatin1String("local")) {
		const QString dir = QFileDialog::getExistingDirectory(window(), QStringLiteral("Folder with artwork videos"));
		if (dir.isEmpty()) {
			syncControls();
			return;
		}
		change(QJsonObject{{QString::fromLatin1(kArtworkMode), QStringLiteral("animated")},
				   {QString::fromLatin1(kMotionFolder), QDir::toNativeSeparators(dir)}});
		return;
	}
	// Online lookup: explicit consent every time it is switched on.
	const bool ok = confirm(
		window(), QStringLiteral("Look up animated artwork online?"),
		QStringLiteral("While this overlay is on screen and a song plays, Tonearm sends the song's artist and album "
			       "name to artwork.m8tec.top, an unofficial third-party service, and to itunes.apple.com, then "
			       "downloads the video from Apple's servers.\n\nVideos are cached in "
			       "%LOCALAPPDATA%\\Tonearm\\MotionCache (up to 1 GiB, shared with Tonearm in OBS Studio).\n\n"
			       "No account or token is sent. Turn it off at any time here, with Reduce motion, or by hiding "
			       "the artwork. To avoid the network entirely, choose a local folder instead."),
		QStringLiteral("Allow online lookup"), false);
	if (!ok) {
		syncControls();
		return;
	}
	change(QJsonObject{{QString::fromLatin1(kArtworkMode), QStringLiteral("animated")},
			   {QString::fromLatin1(kMotionFolder), QString()}});
}

void TonearmPanel::updateStatus()
{
	const bool ok = available();
	m_apply->setVisible(ok && !m_target.isEmpty());
	m_apply->setEnabled(m_dirty);
	m_discard->setVisible(ok);
	m_discard->setEnabled(m_dirty);
	m_more->setVisible(ok && !m_target.isEmpty());
	m_more->setEnabled(!m_dirty);
	m_add->setVisible(ok);
	m_add->setText(m_target.isEmpty() ? QStringLiteral("Add to scene") : QStringLiteral("Add another to scene"));
	const QString addVariant = m_target.isEmpty() ? QStringLiteral("primary") : QString();
	if (m_add->property("variant").toString() != addVariant) {
		m_add->setProperty("variant", addVariant);
		repolish(m_add);
	}
	if (!ok) {
		m_statusChip->setText(QStringLiteral("Not loaded"));
		setTone(m_statusChip, QStringLiteral("warn"));
		m_status->setText(QStringLiteral("Build the Tonearm plugin into Spindle Studio to use the overlay: "
						 "powershell -File scripts\\build-tonearm.ps1 -TonearmSource <path to your "
						 "Tonearm checkout>, then restart Spindle Studio."));
		m_metadata->clear();
		return;
	}
	if (m_target.isEmpty()) {
		m_statusChip->setText(QStringLiteral("New"));
		setTone(m_statusChip, QStringLiteral("accent"));
		m_status->setText(QStringLiteral("Audition only. Nothing is on stream until you add the overlay to the "
						 "current scene."));
	} else if (m_dirty) {
		m_statusChip->setText(QStringLiteral("Not applied"));
		setTone(m_statusChip, QStringLiteral("warn"));
		m_status->setText(QStringLiteral("The audition shows your changes. The live overlay is unchanged until "
						 "you apply them."));
	} else {
		m_statusChip->setText(QStringLiteral("Applied"));
		setTone(m_statusChip, QStringLiteral("live"));
		m_status->setText(QStringLiteral("The audition is a private copy, never on stream. It matches the live "
						 "overlay."));
	}
	if (!m_active)
		m_status->setText(m_status->text() + QStringLiteral(" Unapplied changes are dropped when you leave this page."));

	// What the live overlay is showing, from the same Windows media controls
	// Tonearm reads (Tonearm keeps its own reader; it may pick another player
	// when several play).
	QString meta;
	const QString idle = value(QStringLiteral("idle_behavior"), QStringLiteral("hide"));
	const bool sample = flag(QString::fromLatin1(kSample), false);
	if (m_nowPlaying && m_nowPlaying->current().hasTrack()) {
		const music::NowPlaying &np = m_nowPlaying->current();
		const QString paused = value(QStringLiteral("paused_behavior"), QStringLiteral("dim"));
		if (np.status == music::NowPlaying::Paused)
			meta = paused == QLatin1String("hide") ? QStringLiteral("Paused: the overlay hides after a few seconds.")
			       : paused == QLatin1String("keep") ? QStringLiteral("Paused: the overlay stays as it is.")
								 : QStringLiteral("Paused: the overlay is dimmed.");
		else
			meta = QStringLiteral("Playing: %1%2. The overlay shows it.")
				       .arg(np.title, np.artist.isEmpty() ? QString() : QStringLiteral(" — ") + np.artist);
	} else if (sample) {
		meta = QStringLiteral("Nothing is playing: the live overlay shows invented sample tracks.");
	} else if (idle == QLatin1String("message")) {
		meta = QStringLiteral("Nothing is playing: the live overlay shows “%1”.")
			       .arg(value(QStringLiteral("idle_text"), QStringLiteral("Nothing playing")));
	} else {
		meta = QStringLiteral("Nothing is playing: the live overlay is hidden until music plays. The audition shows "
				      "a sample track.");
	}
	m_metadata->setText(meta);
}

} // namespace spindle::ui

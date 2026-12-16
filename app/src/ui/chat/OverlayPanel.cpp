// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/chat/OverlayPanel.hpp"

#include "app/Studio.hpp"
#include "engine/BroadcastEngine.hpp"
#include "overlay/LiquidGlassOverlay.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QResizeEvent>
#include <QSpinBox>
#include <QStandardPaths>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace spindle::ui {

using overlay::LiquidGlassOverlay;

namespace {

QString folderName(const QString &path)
{
	// Only the folder's own name is shown; the full path stays in a tooltip.
	return QFileInfo(QDir::cleanPath(path)).fileName();
}

QString joinNames(const QStringList &names)
{
	QStringList unique;
	for (const QString &n : names)
		if (!unique.contains(n))
			unique << n;
	if (unique.size() > 3)
		return QStringLiteral("%1 and %2 more").arg(unique.mid(0, 2).join(QStringLiteral(", "))).arg(unique.size() - 2);
	return unique.join(QStringLiteral(", "));
}

QFrame *banner(QWidget *parent, QLabel **text, QPushButton **action)
{
	auto *f = new QFrame(parent);
	f->setObjectName(QStringLiteral("Panel"));
	auto *v = new QVBoxLayout(f);
	v->setContentsMargins(12, 10, 12, 10);
	v->setSpacing(8);
	*text = label(QString(), "Muted", f);
	(*text)->setTextFormat(Qt::PlainText);
	(*text)->setWordWrap(true);
	v->addWidget(*text);
	*action = button(QString(), QString(), f);
	v->addWidget(*action, 0, Qt::AlignLeft);
	return f;
}

} // namespace

OverlayPanel::OverlayPanel(LiquidGlassOverlay *overlay, QWidget *parent) : QFrame(parent), m_overlay(overlay)
{
	setObjectName(QStringLiteral("Card"));
	setFixedWidth(392);
	setAccessibleName(QStringLiteral("On-stream chat overlay"));
	auto *lay = new QVBoxLayout(this);
	m_layout = lay;
	lay->setContentsMargins(18, 16, 18, 16);
	lay->setSpacing(10);

	auto *titleRow = new QHBoxLayout;
	titleRow->setSpacing(8);
	titleRow->addWidget(label(QStringLiteral("On-stream chat"), "SectionTitle", this));
	titleRow->addStretch(1);
	m_chip = chip(QString(), QString(), this);
	titleRow->addWidget(m_chip);
	// In the header, so the preview's own row keeps room for its two menus.
	m_look = button(QStringLiteral("Look…"), QStringLiteral("ghost"), this);
	m_look->setAccessibleName(QStringLiteral("Overlay look and behaviour"));
	connect(m_look, &QPushButton::clicked, this, &OverlayPanel::openLook);
	titleRow->addWidget(m_look);
	lay->addLayout(titleRow);
	m_subtitle = label(QString(), "Hint", this);
	m_subtitle->setTextFormat(Qt::PlainText);
	lay->addWidget(m_subtitle);

	// --- not set up -------------------------------------------------------------
	m_setup = new QWidget(this);
	{
		auto *v = new QVBoxLayout(m_setup);
		v->setContentsMargins(0, 4, 0, 0);
		v->setSpacing(10);
		m_setupText = label(QStringLiteral("Show chat on stream with your own Liquid Glass overlay. Studio makes "
						   "a private copy that receives chat from Studio's Twitch connection. "
						   "The copy never connects to Twitch itself, and your overlay folder "
						   "is not changed."),
				    "Muted", m_setup);
		m_setupText->setWordWrap(true);
		v->addWidget(m_setupText);
		m_setupSuggested = button(QString(), QStringLiteral("primary"), m_setup);
		connect(m_setupSuggested, &QPushButton::clicked, this, [this]() { setUpFrom(m_suggested); });
		v->addWidget(m_setupSuggested, 0, Qt::AlignLeft);
		m_setupChoose = button(QStringLiteral("Choose overlay folder…"), QString(), m_setup);
		connect(m_setupChoose, &QPushButton::clicked, this, &OverlayPanel::chooseFolder);
		v->addWidget(m_setupChoose, 0, Qt::AlignLeft);
	}
	lay->addWidget(m_setup);

	// --- ready ------------------------------------------------------------------
	m_ready = new QWidget(this);
	{
		auto *v = new QVBoxLayout(m_ready);
		v->setContentsMargins(0, 4, 0, 0);
		v->setSpacing(8);
		m_previewHost = new QFrame(m_ready);
		m_previewHost->setObjectName(QStringLiteral("PreviewFrame"));
		m_previewHost->setFixedHeight(204); // fitted to the card by fitPreviewHost()
		m_previewLayout = new QVBoxLayout(m_previewHost);
		m_previewLayout->setContentsMargins(1, 1, 1, 1);
		v->addWidget(m_previewHost);
		m_previewNote = label(QStringLiteral("Private preview of the message area. Not part of your stream or recording."),
				      "Hint", m_ready);
		m_previewNote->setWordWrap(true);
		v->addWidget(m_previewNote);

		auto *row = new QHBoxLayout;
		row->setSpacing(6);
		m_test = new QToolButton(m_ready);
		m_test->setText(QStringLiteral("Test message"));
		m_test->setPopupMode(QToolButton::InstantPopup);
		m_test->setProperty("menuButton", true);
		m_test->setAccessibleName(QStringLiteral("Send a test message to the overlay preview"));
		m_test->setToolTip(QStringLiteral("Marked test messages for the private preview only."));
		auto *testMenu = new QMenu(m_test);
		const struct {
			const char *kind;
			const char *text;
		} kinds[] = {{"chat", "Viewer message"},
			     {"chat-mod", "Moderator message"},
			     {"chat-emote", "Message with an emote"},
			     {"chat-long", "Long message with markup"},
			     {"notice", "Resubscription notice"},
			     {"delete-last", "Delete the last test message"},
			     {"clear", "Clear the preview"}};
		for (const auto &k : kinds) {
			const QString kind = QString::fromLatin1(k.kind);
			if (kind == QLatin1String("delete-last"))
				testMenu->addSeparator();
			connect(testMenu->addAction(QString::fromLatin1(k.text)), &QAction::triggered, this,
				[this, kind]() { m_overlay->sendPreviewTest(kind); });
		}
		m_test->setMenu(testMenu);
		row->addWidget(m_test);

		m_add = new QToolButton(m_ready);
		m_add->setText(QStringLiteral("Add to scene"));
		m_add->setPopupMode(QToolButton::InstantPopup);
		m_add->setProperty("menuButton", true);
		m_add->setAccessibleName(QStringLiteral("Add the chat overlay to a scene"));
		auto *addMenu = new QMenu(m_add);
		connect(addMenu, &QMenu::aboutToShow, this, [this, addMenu]() {
			addMenu->clear();
			engine::BroadcastEngine *e = m_overlay->studio() ? m_overlay->studio()->engine() : nullptr;
			if (!e)
				return;
			const QString current = e->currentSceneUuid();
			for (const engine::SceneInfo &s : e->scenes()) {
				const QString text = s.uuid == current ? QStringLiteral("%1 (on program)").arg(s.name) : s.name;
				const QString uuid = s.uuid;
				connect(addMenu->addAction(text), &QAction::triggered, this,
					[this, uuid]() { addToScene(uuid); });
			}
		});
		m_add->setMenu(addMenu);
		row->addWidget(m_add);
		row->addStretch(1);
		v->addLayout(row);

		m_scenes = label(QString(), "Hint", m_ready);
		m_scenes->setTextFormat(Qt::PlainText);
		m_scenes->setWordWrap(true);
		v->addWidget(m_scenes);
	}
	lay->addWidget(m_ready);

	m_update = banner(this, &m_updateText, &m_updateAction);
	connect(m_updateAction, &QPushButton::clicked, this, [this]() {
		if (m_overlay->state() == LiquidGlassOverlay::State::SourceMissing) {
			chooseFolder();
			return;
		}
		m_overlay->updateCopy(this, [this](bool ok, const QString &error) {
			if (!ok)
				showError(this, QStringLiteral("Overlay not updated"), error);
		});
	});
	lay->addWidget(m_update);

	m_legacy = banner(this, &m_legacyText, &m_legacyAction);
	connect(m_legacyAction, &QPushButton::clicked, this, [this]() {
		QString error;
		bool ok;
		if (m_overlay->legacyHiddenByStudio()) {
			ok = m_overlay->restoreLegacy(&error);
		} else {
			if (!confirm(this, QStringLiteral("Hide the imported overlay?"),
				     QStringLiteral("Studio hides its items in your scenes and sets it to unload while "
						    "hidden, so it stops reading chat. Its settings and your overlay "
						    "folder stay as they are, and Restore brings it back."),
				     QStringLiteral("Hide imported overlay"), false))
				return;
			ok = m_overlay->hideLegacy(&error);
		}
		if (!ok)
			showError(this, QStringLiteral("Imported overlay"), error);
	});
	lay->addWidget(m_legacy);
	lay->addStretch(1);

	connect(m_overlay, &LiquidGlassOverlay::changed, this, &OverlayPanel::refresh);
	refresh();
}

OverlayPanel::~OverlayPanel()
{
	stopPreview();
}

void OverlayPanel::fitPreviewHost()
{
	// The preview keeps the message area's shape (the page is drawn to fit,
	// letterboxed). At most the panel's width decides its height (about half
	// size for the default 620 x 820 area); in a short window it takes only
	// the height the card has left, because the preview is a native surface:
	// squeezed by its layout it would draw over the controls below it.
	const QSize size = m_previewSize.isValid() ? m_previewSize : QSize(732, 924);
	const int inner = width() - 36 - 2;
	const int byWidth = qBound(160, int(double(inner) * size.height() / qMax(1, size.width())) + 2, 520);
	const int current = m_previewHost->isVisible() ? m_previewHost->height() : 0;
	const int total = m_layout->hasHeightForWidth() ? m_layout->totalHeightForWidth(width())
							: m_layout->totalSizeHint().height();
	const int others = total - current;
	const int room = height() - others - (m_previewHost->isVisible() ? 0 : 8);
	constexpr int kMinUseful = 96;
	const bool fits = room >= kMinUseful;
	const int h = fits ? std::min(byWidth, room) : byWidth;
	if (m_previewHost->height() != h || m_previewHost->minimumHeight() != h)
		m_previewHost->setFixedHeight(h);
	if (fits != m_previewFits) {
		m_previewFits = fits;
		m_previewHost->setVisible(fits);
		if (m_preview)
			m_previewNote->setText(fits ? QStringLiteral("Private preview of the message area. Not part of "
								     "your stream or recording.")
						    : QStringLiteral("Make the window taller to see the private preview."));
	}
}

void OverlayPanel::resizeEvent(QResizeEvent *event)
{
	QFrame::resizeEvent(event);
	if (m_ready->isVisible())
		fitPreviewHost();
}

QWidget *OverlayPanel::previewWidget() const
{
	return m_preview ? m_preview->widget() : nullptr;
}

void OverlayPanel::showEvent(QShowEvent *event)
{
	QFrame::showEvent(event);
	refresh();
}

void OverlayPanel::hideEvent(QHideEvent *event)
{
	// The preview is a live browser page: stop it whenever it cannot be seen.
	stopPreview();
	QFrame::hideEvent(event);
}

void OverlayPanel::startPreview()
{
	if (m_preview || !isVisible())
		return;
	engine::BroadcastEngine *e = m_overlay->studio() ? m_overlay->studio()->engine() : nullptr;
	if (!e)
		return;
	QString error;
	m_previewSize = m_overlay->previewSize();
	fitPreviewHost();
	const QString settings =
		QString::fromUtf8(QJsonDocument(m_overlay->previewSettings()).toJson(QJsonDocument::Compact));
	m_preview.reset(e->createAudition(QStringLiteral("browser_source"), settings, m_previewHost, &error));
	if (!m_preview) {
		m_previewNote->setText(QStringLiteral("The preview could not start: %1").arg(error));
		return;
	}
	m_preview->widget()->setAccessibleName(QStringLiteral("Private overlay preview"));
	m_previewLayout->addWidget(m_preview->widget());
	m_preview->widget()->show();
	m_overlay->attachPreview(m_preview.get());
	m_previewNote->setText(m_previewFits ? QStringLiteral("Private preview of the message area. Not part of your "
							      "stream or recording.")
					     : QStringLiteral("Make the window taller to see the private preview."));
}

void OverlayPanel::stopPreview()
{
	if (!m_preview)
		return;
	m_overlay->detachPreview(m_preview.get());
	m_preview.reset();
}

void OverlayPanel::refresh()
{
	using State = LiquidGlassOverlay::State;
	const State st = m_overlay->state();
	const bool copying = m_overlay->copying();
	m_chip->setText(m_overlay->stateText());
	setTone(m_chip, copying                      ? QStringLiteral("planned")
			: st == State::Ready         ? QStringLiteral("ok")
			: st == State::SourceChanged ? QStringLiteral("accent")
			: st == State::SourceMissing ? QStringLiteral("warn")
						     : QStringLiteral("planned"));
	// One copy at a time: the folder is read and copied in the background.
	m_setupSuggested->setEnabled(!copying);
	m_setupChoose->setEnabled(!copying);
	m_updateAction->setEnabled(!copying);
	if (st == State::NotSetUp) {
		m_subtitle->setText(QStringLiteral("Liquid Glass Messages"));
	} else {
		const QDateTime at = m_overlay->installedAt().toLocalTime();
		m_subtitle->setText(QStringLiteral("Liquid Glass %1 · copied %2")
					    .arg(m_overlay->installedVersion(),
						 QLocale().toString(at.date(), QLocale::ShortFormat)));
	}
	m_subtitle->setToolTip(QDir::toNativeSeparators(m_overlay->sourceFolder()));

	m_setup->setVisible(st == State::NotSetUp);
	m_ready->setVisible(st != State::NotSetUp);
	m_look->setVisible(st != State::NotSetUp);
	if (st == State::NotSetUp) {
		stopPreview();
		m_suggested = m_overlay->suggestedFolders().value(0);
		m_setupSuggested->setVisible(!m_suggested.isEmpty());
		m_setupSuggested->setText(QStringLiteral("Use %1").arg(folderName(m_suggested)));
		m_setupSuggested->setToolTip(QStringLiteral("The overlay folder used by a browser source in your scenes:\n%1")
						     .arg(QDir::toNativeSeparators(m_suggested)));
		m_setupChoose->setProperty("variant", m_suggested.isEmpty() ? QStringLiteral("primary") : QString());
		repolish(m_setupChoose);
	} else {
		startPreview();
		const QSize size = m_overlay->previewSize();
		if (m_preview && size != m_previewSize) {
			m_previewSize = size;
			QString error;
			m_preview->updateSettings(QString::fromUtf8(QJsonDocument(QJsonObject{
				{QStringLiteral("width"), size.width()}, {QStringLiteral("height"), size.height()}})
									    .toJson(QJsonDocument::Compact)),
						  &error);
			fitPreviewHost();
		}
	}
	m_test->setEnabled(bool(m_preview));

	const QVector<overlay::LgInstance> inst = m_overlay->instances();
	QStringList visible, hidden;
	for (const overlay::LgInstance &i : inst) {
		visible << i.visibleScenes;
		for (const QString &s : i.scenes)
			if (!i.visibleScenes.contains(s))
				hidden << s;
	}
	// An overlay source can exist in no scene at all (its scene items removed).
	if (visible.isEmpty() && hidden.isEmpty())
		m_scenes->setText(QStringLiteral("Not in a scene yet."));
	else if (!visible.isEmpty())
		m_scenes->setText(QStringLiteral("Shown in %1.").arg(joinNames(visible)) +
				  (hidden.isEmpty() ? QString()
						    : QStringLiteral(" Hidden in %1.").arg(joinNames(hidden))));
	else
		m_scenes->setText(QStringLiteral("In %1, hidden.").arg(joinNames(hidden)));
	m_add->setText(visible.isEmpty() && hidden.isEmpty() ? QStringLiteral("Add to scene")
							     : QStringLiteral("Add to another scene"));

	m_update->setVisible(st == State::SourceChanged || st == State::SourceMissing);
	if (st == State::SourceChanged) {
		m_updateText->setText(QStringLiteral("Your overlay folder changed after the copy was made. Update the "
						     "copy to use the new version."));
		m_updateAction->setText(QStringLiteral("Update copy"));
	} else if (st == State::SourceMissing) {
		m_updateText->setText(QStringLiteral("Studio cannot read your overlay folder. The copy keeps working; "
						     "choose the folder again to update it."));
		m_updateAction->setText(QStringLiteral("Choose folder…"));
	}

	const QVector<overlay::LgLegacy> legacy = m_overlay->legacyOverlays();
	const bool hiddenByStudio = m_overlay->legacyHiddenByStudio();
	QStringList names, shownIn;
	for (const overlay::LgLegacy &l : legacy) {
		names << l.name;
		shownIn << l.visibleScenes;
	}
	if (hiddenByStudio) {
		m_legacy->show();
		m_legacyText->setText(QStringLiteral("Studio hid the imported overlay (%1). It unloads while hidden, so "
						     "it does not read chat.")
					      .arg(joinNames(names)));
		m_legacyAction->setText(QStringLiteral("Restore imported overlay"));
	} else if (!shownIn.isEmpty()) {
		m_legacy->show();
		m_legacyText->setText(QStringLiteral("%1 in %2 loads your overlay folder directly and reads chat on its "
						     "own. With Studio's copy also on stream, viewers would see each "
						     "message twice.")
					      .arg(joinNames(names), joinNames(shownIn)));
		m_legacyAction->setText(QStringLiteral("Hide imported overlay"));
	} else {
		m_legacy->hide();
	}
	// The texts and banners above change the room left for the preview.
	if (m_ready->isVisible())
		fitPreviewHost();
}

void OverlayPanel::chooseFolder()
{
	QString start = m_overlay->sourceFolder();
	if (start.isEmpty())
		start = m_overlay->suggestedFolders().value(0);
	if (start.isEmpty())
		start = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
	const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Your Liquid Glass overlay folder"),
							      start);
	if (!dir.isEmpty())
		setUpFrom(dir);
}

void OverlayPanel::setUpFrom(const QString &folder)
{
	if (folder.isEmpty())
		return;
	// Checked and copied on a worker thread; a folder that cannot be used is
	// reported here with the reason.
	m_overlay->setUp(folder, this, [this](bool ok, const QString &error) {
		if (!ok)
			showError(this, QStringLiteral("This folder cannot be used"), error);
	});
}

void OverlayPanel::addToScene(const QString &sceneUuid)
{
	bool hideLegacy = false;
	bool legacyShown = false;
	for (const overlay::LgLegacy &l : m_overlay->legacyOverlays())
		legacyShown = legacyShown || !l.visibleScenes.isEmpty();
	if (legacyShown && !m_overlay->legacyHiddenByStudio()) {
		QMessageBox box(this);
		box.setWindowTitle(QStringLiteral("Imported overlay is on"));
		box.setIcon(QMessageBox::Question);
		box.setText(QStringLiteral("Your imported scenes already show this overlay, and it reads chat on its "
					   "own. Hide it so viewers see each message once?"));
		box.setInformativeText(QStringLiteral("Studio only hides it and sets it to unload while hidden. "
						      "Restore brings it back."));
		QPushButton *hide = box.addButton(QStringLiteral("Hide imported and add"), QMessageBox::AcceptRole);
		QPushButton *keep = box.addButton(QStringLiteral("Add without hiding"), QMessageBox::ActionRole);
		box.addButton(QMessageBox::Cancel);
		box.setDefaultButton(hide);
		applyDarkTitleBar(&box);
		box.exec();
		if (box.clickedButton() == hide)
			hideLegacy = true;
		else if (box.clickedButton() != keep)
			return;
	}
	QString error;
	if (m_overlay->addToScene(sceneUuid, &error).isEmpty()) {
		showError(this, QStringLiteral("Overlay not added"), error);
		return;
	}
	if (hideLegacy && !m_overlay->hideLegacy(&error))
		showError(this, QStringLiteral("Imported overlay"), error);
}

void OverlayPanel::openLook()
{
	OverlayLookDialog dialog(m_overlay, this);
	dialog.exec();
}

// --- look dialog --------------------------------------------------------------------------

OverlayLookDialog::OverlayLookDialog(LiquidGlassOverlay *overlay, QWidget *parent) : QDialog(parent), m_overlay(overlay)
{
	setWindowTitle(QStringLiteral("Chat overlay look"));
	setMinimumWidth(500);
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(22, 20, 22, 18);
	lay->setSpacing(14);
	auto *intro = label(QStringLiteral("Changes show at once in the preview and in your scenes. They are kept by "
					   "Studio; your overlay folder and its config.js are not changed."),
			    "Muted", this);
	intro->setWordWrap(true);
	lay->addWidget(intro);

	// One label column width for every section, so the fields line up.
	auto rowLabel = [this](const QString &text) {
		QLabel *l = label(text, nullptr, this);
		l->setFixedWidth(128);
		return l;
	};
	auto addSection = [this, lay](const QString &title) {
		lay->addWidget(label(title, "SectionTitle", this));
		auto *form = new QFormLayout;
		form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
		form->setHorizontalSpacing(16);
		form->setVerticalSpacing(8);
		form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
		lay->addLayout(form);
		return form;
	};
	auto combo = [this](std::initializer_list<std::pair<const char *, const char *>> items) {
		auto *c = new QComboBox(this);
		for (const auto &it : items)
			c->addItem(QString::fromUtf8(it.first), QString::fromLatin1(it.second));
		return c;
	};
	auto spin = [this](int lo, int hi, const QString &suffix) {
		auto *s = new QSpinBox(this);
		s->setRange(lo, hi);
		s->setSuffix(suffix);
		s->setKeyboardTracking(false);
		return s;
	};

	QFormLayout *look = addSection(QStringLiteral("Look"));
	m_variant = combo({{"A · Glass", "a"}, {"B · Smoked", "b"}, {"C · Enamel", "c"}});
	look->addRow(rowLabel(QStringLiteral("Style")), m_variant);
	m_alignment = combo({{"Conversation: viewers left, you right", "conversational"},
			     {"Everyone on the left", "left"},
			     {"Everyone on the right", "right"}});
	look->addRow(rowLabel(QStringLiteral("Layout")), m_alignment);
	m_anchor = combo({{"Bottom left", "bottom-left"},
			  {"Bottom centre", "bottom-center"},
			  {"Bottom right", "bottom-right"},
			  {"Top left", "top-left"},
			  {"Top centre", "top-center"},
			  {"Top right", "top-right"}});
	look->addRow(rowLabel(QStringLiteral("Position")), m_anchor);
	m_names = combo({{"Above the bubble", "outside"}, {"Inside the bubble", "inside"}});
	look->addRow(rowLabel(QStringLiteral("Names")), m_names);
	m_avatars = combo({{"Auto (on for Enamel)", "auto"}, {"On", "on"}, {"Off", "off"}});
	look->addRow(rowLabel(QStringLiteral("Profile pictures")), m_avatars);
	m_roleTints = new QCheckBox(QStringLiteral("Tint moderator, VIP and subscriber bubbles"), this);
	look->addRow(rowLabel(QString()), m_roleTints);
	m_timestamps = new QCheckBox(QStringLiteral("Show times"), this);
	look->addRow(rowLabel(QString()), m_timestamps);

	QFormLayout *messages = addSection(QStringLiteral("Messages"));
	m_maxVisible = spin(1, 40, QString());
	messages->addRow(rowLabel(QStringLiteral("Messages shown")), m_maxVisible);
	m_fadeAfter = spin(0, 3600, QStringLiteral(" s"));
	m_fadeAfter->setSpecialValueText(QStringLiteral("Never"));
	messages->addRow(rowLabel(QStringLiteral("Fade after")), m_fadeAfter);
	m_scale = spin(40, 300, QStringLiteral(" %"));
	messages->addRow(rowLabel(QStringLiteral("Message size")), m_scale);
	m_width = spin(200, 3840, QStringLiteral(" px"));
	messages->addRow(rowLabel(QStringLiteral("Area width")), m_width);
	m_height = spin(200, 2160, QStringLiteral(" px"));
	messages->addRow(rowLabel(QStringLiteral("Area height")), m_height);
	m_notices = new QCheckBox(QStringLiteral("Show subscription, gift and raid notices"), this);
	messages->addRow(rowLabel(QString()), m_notices);
	m_testOnStream = new QCheckBox(QStringLiteral("Show test messages on stream (until Studio closes)"), this);
	m_testOnStream->setToolTip(QStringLiteral("Off: test messages reach only the private preview."));
	messages->addRow(rowLabel(QString()), m_testOnStream);

	QFormLayout *source = addSection(QStringLiteral("Source"));
	m_source = label(QString(), "Muted", this);
	m_source->setTextFormat(Qt::PlainText);
	m_source->setWordWrap(true);
	source->addRow(rowLabel(QStringLiteral("Overlay folder")), m_source);

	auto *buttons = new QHBoxLayout;
	auto *reset = button(QStringLiteral("Use my config.js values"), QStringLiteral("ghost"), this);
	reset->setToolTip(QStringLiteral("Forgets the changes made in Studio."));
	connect(reset, &QPushButton::clicked, this, [this]() {
		m_overlay->resetLook();
		load();
	});
	buttons->addWidget(reset);
	auto *update = button(QStringLiteral("Update copy"), QStringLiteral("ghost"), this);
	update->setToolTip(QStringLiteral("Copies your overlay folder again."));
	connect(update, &QPushButton::clicked, this, [this, update]() {
		update->setEnabled(false);
		m_overlay->updateCopy(this, [this, update](bool ok, const QString &error) {
			update->setEnabled(true);
			if (!ok)
				showError(this, QStringLiteral("Overlay not updated"), error);
			load();
		});
		load(); // shows "Copying…"
	});
	buttons->addWidget(update);
	buttons->addStretch(1);
	auto *close = button(QStringLiteral("Done"), QStringLiteral("primary"), this);
	close->setDefault(true);
	connect(close, &QPushButton::clicked, this, &QDialog::accept);
	buttons->addWidget(close);
	lay->addLayout(buttons);

	auto onCombo = [this](QComboBox *c, const QString &key) {
		connect(c, &QComboBox::currentIndexChanged, this, [this, c, key]() {
			const QString v = c->currentData().toString();
			if (key == QLatin1String("avatars"))
				apply(key, v == QLatin1String("auto") ? QJsonValue(v) : QJsonValue(v == QLatin1String("on")));
			else
				apply(key, v);
		});
	};
	onCombo(m_variant, QStringLiteral("variant"));
	onCombo(m_alignment, QStringLiteral("alignment"));
	onCombo(m_anchor, QStringLiteral("anchor"));
	onCombo(m_names, QStringLiteral("nameLabels"));
	onCombo(m_avatars, QStringLiteral("avatars"));
	connect(m_roleTints, &QCheckBox::toggled, this, [this](bool on) { apply(QStringLiteral("roleTints"), on); });
	connect(m_timestamps, &QCheckBox::toggled, this,
		[this](bool on) { apply(QStringLiteral("showTimestamps"), on); });
	connect(m_maxVisible, &QSpinBox::valueChanged, this, [this](int v) { apply(QStringLiteral("maxVisible"), v); });
	connect(m_fadeAfter, &QSpinBox::valueChanged, this,
		[this](int v) { apply(QStringLiteral("fadeAfter"), v * 1000); });
	connect(m_scale, &QSpinBox::valueChanged, this,
		[this](int v) { apply(QStringLiteral("bubbleScale"), v / 100.0); });
	connect(m_width, &QSpinBox::valueChanged, this, [this](int v) { apply(QStringLiteral("width"), v); });
	connect(m_height, &QSpinBox::valueChanged, this, [this](int v) { apply(QStringLiteral("height"), v); });
	connect(m_notices, &QCheckBox::toggled, this, [this](bool on) {
		if (!m_loading)
			m_overlay->setShowNotices(on);
	});
	connect(m_testOnStream, &QCheckBox::toggled, this, [this](bool on) {
		if (m_loading)
			return;
		if (on && !confirm(this, QStringLiteral("Show test messages on stream?"),
				   QStringLiteral("Test messages from Studio will also appear in the overlay in your "
						  "scenes, so viewers see them while you are live. This stays on until "
						  "you turn it off or close Studio."),
				   QStringLiteral("Show on stream"), true)) {
			m_loading = true;
			m_testOnStream->setChecked(false);
			m_loading = false;
			return;
		}
		m_overlay->setTestOnProgram(on);
	});
	load();
	applyDarkTitleBar(this);
}

void OverlayLookDialog::load()
{
	m_loading = true;
	const QJsonObject l = m_overlay->look();
	auto pick = [](QComboBox *c, const QString &v) {
		const int i = c->findData(v);
		if (i >= 0)
			c->setCurrentIndex(i);
	};
	pick(m_variant, l.value(QStringLiteral("variant")).toString(QStringLiteral("a")));
	pick(m_alignment, l.value(QStringLiteral("alignment")).toString(QStringLiteral("conversational")));
	pick(m_anchor, l.value(QStringLiteral("anchor")).toString(QStringLiteral("bottom-left")));
	pick(m_names, l.value(QStringLiteral("nameLabels")).toString(QStringLiteral("outside")));
	const QJsonValue av = l.value(QStringLiteral("avatars"));
	pick(m_avatars, av.isBool() ? (av.toBool() ? QStringLiteral("on") : QStringLiteral("off")) : QStringLiteral("auto"));
	m_roleTints->setChecked(l.value(QStringLiteral("roleTints")).toBool(true));
	m_timestamps->setChecked(l.value(QStringLiteral("showTimestamps")).toBool(false));
	m_maxVisible->setValue(l.value(QStringLiteral("maxVisible")).toInt(8));
	m_fadeAfter->setValue(l.value(QStringLiteral("fadeAfter")).toInt(60000) / 1000);
	m_scale->setValue(qRound(l.value(QStringLiteral("bubbleScale")).toDouble(1.0) * 100));
	m_width->setValue(l.value(QStringLiteral("width")).toInt(620));
	m_height->setValue(l.value(QStringLiteral("height")).toInt(820));
	m_notices->setChecked(m_overlay->showNotices());
	m_testOnStream->setChecked(m_overlay->testOnProgram());
	const QString folder = m_overlay->sourceFolder();
	m_source->setText(folder.isEmpty() ? QStringLiteral("Not chosen")
					   : QStringLiteral("%1 · Liquid Glass %2 · %3")
						     .arg(QFileInfo(folder).fileName(), m_overlay->installedVersion(),
							  m_overlay->stateText()));
	m_source->setToolTip(QDir::toNativeSeparators(folder));
	m_loading = false;
}

void OverlayLookDialog::apply(const QString &key, const QJsonValue &value)
{
	if (m_loading)
		return;
	m_overlay->setLookValue(key, value);
}

} // namespace spindle::ui

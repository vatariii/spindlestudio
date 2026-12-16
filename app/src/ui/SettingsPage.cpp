// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/SettingsPage.hpp"

#include "BuildInfo.hpp"
#include "app/Diagnostics.hpp"
#include "app/Studio.hpp"
#include "core/GlobalHotkeys.hpp"
#include "core/Log.hpp"
#include "core/Paths.hpp"
#include "ui/Icons.hpp"
#include "ui/MainWindow.hpp"
#include "ui/Theme.hpp"
#include "ui/TransitionsManager.hpp"
#include "ui/Widgets.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScrollArea>
#include <QTimer>
#include <QSpinBox>
#include <QStackedWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <memory>

namespace spindle::ui {

using namespace engine;

namespace {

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

// Calls back when the watched widget gains or loses the keyboard focus.
class FocusWatcher final : public QObject {
public:
	FocusWatcher(QObject *parent, std::function<void(bool)> changed) : QObject(parent), m_changed(std::move(changed)) {}

protected:
	bool eventFilter(QObject *watched, QEvent *event) override
	{
		if (event->type() == QEvent::FocusIn)
			m_changed(true);
		else if (event->type() == QEvent::FocusOut || event->type() == QEvent::Hide)
			m_changed(false);
		return QObject::eventFilter(watched, event);
	}

private:
	std::function<void(bool)> m_changed;
};

QFormLayout *form()
{
	auto *f = new QFormLayout;
	f->setHorizontalSpacing(18);
	f->setVerticalSpacing(10);
	f->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
	f->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	return f;
}

QComboBox *resolutionCombo(QWidget *parent)
{
	auto *c = new QComboBox(parent);
	c->setEditable(true);
	for (const char *r : {"1280x720", "1600x900", "1920x1080", "2560x1440", "3840x2160"})
		c->addItem(QLatin1String(r));
	c->setInsertPolicy(QComboBox::NoInsert);
	return c;
}

bool parseResolution(const QString &text, uint32_t *w, uint32_t *h)
{
	static const QRegularExpression re(QStringLiteral(R"(^\s*(\d{2,5})\s*[xX×]\s*(\d{2,5})\s*$)"));
	const auto m = re.match(text);
	if (!m.hasMatch())
		return false;
	*w = m.captured(1).toUInt();
	*h = m.captured(2).toUInt();
	return *w >= 32 && *h >= 32 && *w <= 16384 && *h <= 16384 && (*w % 2 == 0) && (*h % 2 == 0);
}

void selectData(QComboBox *c, const QVariant &value)
{
	const int i = c->findData(value);
	if (i >= 0)
		c->setCurrentIndex(i);
}

QLabel *formLabel(const QString &text, QWidget *buddy, QWidget *parent)
{
	auto *l = label(text, "Muted", parent);
	l->setBuddy(buddy);
	return l;
}

// The encoder's own display name ("NVIDIA NVENC H.264"), not its internal id.
QString encoderName(BroadcastEngine *engine, const QString &id)
{
	for (const EncoderTypeInfo &e : engine->videoEncoders())
		if (e.id == id && !e.displayName.isEmpty())
			return e.displayName;
	return id;
}

QString encoderSummary(BroadcastEngine *engine, const QString &chosen, const QString &json, const QString &autoLabel)
{
	int overrides = 0;
	if (!json.isEmpty())
		overrides = QJsonDocument::fromJson(json.toUtf8()).object().size();
	QString which;
	if (chosen.isEmpty())
		which = autoLabel;
	else
		which = engine->resolveVideoEncoder(chosen).isEmpty() ? QStringLiteral("%1 is not available").arg(chosen)
								     : encoderName(engine, chosen);
	return overrides ? QStringLiteral("%1 · %2 changed option(s)").arg(which).arg(overrides)
			 : QStringLiteral("%1 · encoder defaults").arg(which);
}

// The explanation panel's text: when a section's changes take effect.
QString sectionNotes(const QString &id)
{
	static const QHash<QString, QString> notes{
		{QStringLiteral("general"), QStringLiteral("Applies as you change it and is remembered for next time.")},
		{QStringLiteral("stream"),
		 QStringLiteral("Used for the next stream after you press Save. A stream that is running is never "
				"changed.\n\nThe stream key is kept in Windows Credential Manager, never in settings files.")},
		{QStringLiteral("output"),
		 QStringLiteral("Used for the next recording after you press Save. A recording in progress is never "
				"changed.\n\nThe studio preset changes video and recording together, only when you press its "
				"button.")},
		{QStringLiteral("audio"),
		 QStringLiteral("Saved as you choose. The audio engine uses it the next time Spindle Studio starts.\n\n"
				"Devices, filters and track routing are in the Audio workspace.")},
		{QStringLiteral("video"),
		 QStringLiteral("Applied when you press Apply. The engine resets video to do it, so it is locked while "
				"recording or streaming.")},
		{QStringLiteral("transitions"),
		 QStringLiteral("Applied as you change it and saved with the scene collection, like in OBS. Bringing "
				"transitions over from OBS asks first and backs the collection up.")},
		{QStringLiteral("hotkeys"),
		 QStringLiteral("Global hotkeys apply and are saved as you change them. A key another program already "
				"uses is reported, never taken from it. Every global hotkey is released when Spindle Studio "
				"quits.\n\nThere is no hotkey for Go Live, on purpose.")},
		{QStringLiteral("connections"),
		 QStringLiteral("Signing in happens in your browser. Tokens are kept in Windows Credential Manager. An "
				"account shows as connected only after sign-in succeeds.")},
		{QStringLiteral("advanced"),
		 QStringLiteral("Browser-source hardware acceleration takes effect the next time Spindle Studio "
				"starts.")},
		{QStringLiteral("about"), QStringLiteral("Version, licences and the OBS components in this build.")}};
	return notes.value(id);
}

const char *const kPresetAv1 = "obs_nvenc_av1_tex";
const char *const kPresetH264 = "obs_nvenc_h264_tex";


} // namespace

SettingsPage::SettingsPage(Studio *studio, MainWindow *window, QWidget *parent)
	: QWidget(parent),
	  m_studio(studio),
	  m_window(window)
{
	auto *root = new QHBoxLayout(this);
	root->setContentsMargins(0, 0, 0, 0);
	root->setSpacing(0);

	auto *navPanel = new QFrame(this);
	navPanel->setObjectName(QStringLiteral("SettingsNav"));
	navPanel->setFixedWidth(232);
	auto *navLay = new QVBoxLayout(navPanel);
	navLay->setContentsMargins(16, 22, 12, 16);
	navLay->setSpacing(10);
	navLay->addWidget(label(QStringLiteral("Settings"), "PageTitle", navPanel));
	m_profileChip = chip(QString(), QStringLiteral("accent"), navPanel);
	navLay->addWidget(m_profileChip, 0, Qt::AlignLeft);
	m_nav = new QListWidget(navPanel);
	m_nav->setObjectName(QStringLiteral("SettingsNavList"));
	m_nav->setAccessibleName(QStringLiteral("Settings sections"));
	m_nav->setFrameShape(QFrame::NoFrame);
	m_nav->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	navLay->addWidget(m_nav, 1);
	root->addWidget(navPanel);

	m_stack = new QStackedWidget(this);
	root->addWidget(m_stack, 1);

	buildGeneral();
	buildStream();
	buildOutput();
	buildAudio();
	buildVideo();
	buildTransitions();
	buildHotkeys();
	buildConnections();
	buildAdvanced();
	buildAbout();

	connect(m_nav, &QListWidget::currentRowChanged, m_stack, &QStackedWidget::setCurrentIndex);
	m_nav->setCurrentRow(1); // Stream

	connect(studio->engine(), &BroadcastEngine::recordingStatusChanged, this, &SettingsPage::updateOutputLock);
	connect(studio->engine(), &BroadcastEngine::streamingStatusChanged, this, &SettingsPage::updateOutputLock);
	connect(studio->engine(), &BroadcastEngine::videoConfigChanged, this, &SettingsPage::refreshStatus);
	connect(studio, &Studio::streamKeyChanged, this, &SettingsPage::updateStreamKeyState);
	connect(studio, &Studio::profileChanged, this, [this]() {
		if (m_selfUpdate)
			refreshStatus();
		else
			loadFromProfile(true); // profile changed elsewhere (onboarding, Audio page)
	});
	loadFromProfile();
	const ProfileConfig &start = m_studio->settings().profile();
	m_startSampleRate = start.audio.sampleRate;
	m_startChannels = start.audio.channelSetup;
	m_startBufferFloor = start.audio.bufferFloorMs;
	m_startBrowserHw = m_studio->settings().browserHwAccel;
	capFieldWidths();
	for (const QString &id : {QStringLiteral("stream"), QStringLiteral("output"), QStringLiteral("video")})
		trackPending(id);
	connect(m_sampleRate, &QComboBox::activated, this, &SettingsPage::updateSide);
	connect(m_channels, &QComboBox::activated, this, &SettingsPage::updateSide);
	connect(m_bufferFloor, &QComboBox::activated, this, &SettingsPage::updateSide);
	connect(m_browserHw, &QCheckBox::toggled, this, &SettingsPage::updateSide);
	updateSide();
}

void SettingsPage::resizeEvent(QResizeEvent *event)
{
	QWidget::resizeEvent(event);
	// After the layouts have given the scroll areas their new size.
	QTimer::singleShot(0, this, &SettingsPage::placeSides);
}

// The card goes beside the section only when both fit without clipping (the
// section at its minimum width, at least 600 px); a little hysteresis keeps
// a vertical scroll bar that comes and goes from flipping it.
void SettingsPage::placeSides()
{
	constexpr int kSideWidth = 300, kSideMargin = 32, kMinContent = 600, kHysteresis = 24;
	for (auto it = m_side.begin(); it != m_side.end(); ++it) {
		Side &side = it.value();
		if (!side.scroll || !side.card)
			continue;
		const int avail = side.scroll->viewport()->width();
		const int contentMin = side.beside ? side.content->minimumSizeHint().width() : kMinContent;
		const int need = std::max(contentMin, kMinContent) + kSideWidth + kSideMargin;
		const bool beside = side.beside ? avail >= need : avail >= need + kHysteresis;
		if (beside == side.beside)
			continue;
		side.beside = beside;
		if (beside) {
			side.contentLayout->removeWidget(side.card);
			side.card->setFixedWidth(kSideWidth);
			side.columnLayout->insertWidget(0, side.card);
			side.column->show();
		} else {
			side.columnLayout->removeWidget(side.card);
			side.card->setMinimumWidth(0);
			side.card->setMaximumWidth(QWIDGETSIZE_MAX);
			side.contentLayout->insertWidget(side.bannerIndex, side.card);
			side.column->hide();
		}
		side.card->show();
	}
}

// Form fields keep a readable width instead of stretching across the page.
void SettingsPage::capFieldWidths()
{
	for (QFormLayout *f : m_stack->findChildren<QFormLayout *>())
		for (int row = 0; row < f->rowCount(); ++row) {
			QLayoutItem *item = f->itemAt(row, QFormLayout::FieldRole);
			QWidget *w = item ? item->widget() : nullptr;
			if (qobject_cast<QComboBox *>(w) || qobject_cast<QLineEdit *>(w) || qobject_cast<QAbstractSpinBox *>(w))
				w->setMaximumWidth(560);
		}
}

// Any edit in a section with a Save/Apply button marks it unsaved until it
// is saved, applied or reloaded.
void SettingsPage::trackPending(const QString &id)
{
	QWidget *content = m_sectionContent.value(id);
	if (!content)
		return;
	auto mark = [this, id]() {
		if (!m_loading && !m_selfUpdate)
			setPending(id, true);
	};
	for (QComboBox *c : content->findChildren<QComboBox *>()) {
		connect(c, &QComboBox::activated, this, mark);
		if (c->isEditable())
			connect(c, &QComboBox::editTextChanged, this, mark);
	}
	for (QLineEdit *e : content->findChildren<QLineEdit *>())
		if (!qobject_cast<QComboBox *>(e->parentWidget()))
			connect(e, &QLineEdit::textEdited, this, mark);
	for (QSpinBox *b : content->findChildren<QSpinBox *>())
		connect(b, &QSpinBox::valueChanged, this, mark);
	for (QCheckBox *b : content->findChildren<QCheckBox *>())
		connect(b, &QCheckBox::clicked, this, mark);
}

void SettingsPage::setPending(const QString &id, bool pending)
{
	const bool changed = pending ? !m_pending.contains(id) : m_pending.remove(id);
	if (pending)
		m_pending.insert(id);
	if (changed)
		updateSide();
}

void SettingsPage::updateSide()
{
	BroadcastEngine *engine = m_studio->engine();
	const bool active = engine->outputsActive();
	const StreamPhase sp = engine->streamingStatus().phase;
	const bool streamBusy = sp != StreamPhase::Idle && sp != StreamPhase::Failed;
	auto set = [this](const QString &id, const QString &text, const QString &tone) {
		QLabel *l = m_side.value(id).state;
		if (!l)
			return;
		l->setText(text);
		l->setVisible(!text.isEmpty());
		setTone(l, tone);
	};
	auto pendingText = [](const QString &, const QString &action) {
		return QStringLiteral("Unsaved changes. %1 to use them.").arg(action);
	};
	set(QStringLiteral("stream"),
	    streamBusy ? QStringLiteral("Locked: a stream is running. Changes wait until it ends.")
	    : m_pending.contains(QStringLiteral("stream"))
		    ? pendingText(QStringLiteral("stream"), QStringLiteral("Press Save stream settings"))
		    : QStringLiteral("Saved. These settings are used for the next stream."),
	    streamBusy ? QStringLiteral("warn") : m_pending.contains(QStringLiteral("stream")) ? QStringLiteral("accent") : QStringLiteral("ok"));
	set(QStringLiteral("output"),
	    active ? QStringLiteral("Locked: recording or streaming is running.")
	    : m_pending.contains(QStringLiteral("output"))
		    ? pendingText(QStringLiteral("output"), QStringLiteral("Press Save output settings"))
		    : QStringLiteral("Saved. These settings are used for the next recording."),
	    active ? QStringLiteral("warn") : m_pending.contains(QStringLiteral("output")) ? QStringLiteral("accent") : QStringLiteral("ok"));
	set(QStringLiteral("video"),
	    active ? QStringLiteral("Locked: stop recording and streaming to change video.")
	    : m_pending.contains(QStringLiteral("video"))
		    ? QStringLiteral("Not applied yet. Press Apply video settings; the preview resets briefly.")
		    : QStringLiteral("Applied. The engine is running these settings."),
	    active ? QStringLiteral("warn") : m_pending.contains(QStringLiteral("video")) ? QStringLiteral("accent") : QStringLiteral("ok"));
	set(QStringLiteral("transitions"), QStringLiteral("Applied. Saved with the scene collection."),
	    QStringLiteral("ok"));
	const ProfileConfig &p = m_studio->settings().profile();
	const bool formatRestart = p.audio.sampleRate != m_startSampleRate || p.audio.channelSetup != m_startChannels;
	const bool audioRestart = formatRestart || p.audio.bufferFloorMs != m_startBufferFloor;
	set(QStringLiteral("audio"),
	    formatRestart ? QStringLiteral("Restart needed: saved, but the engine keeps running %1 kHz %2 until Spindle "
					   "Studio restarts.")
				    .arg(m_startSampleRate / 1000.0, 0, 'g', 3)
				    .arg(m_startChannels.toLower())
	    : audioRestart ? QStringLiteral("Restart needed: the new minimum buffering is saved and applies when Spindle "
					    "Studio next starts.")
			   : QStringLiteral("Saved and in use."),
	    audioRestart ? QStringLiteral("warn") : QStringLiteral("ok"));
	const bool hwRestart = m_studio->settings().browserHwAccel != m_startBrowserHw;
	set(QStringLiteral("advanced"),
	    hwRestart ? QStringLiteral("Restart needed for browser-source hardware acceleration.") : QString(),
	    QStringLiteral("warn"));
}

QWidget *SettingsPage::addSection(const QString &id, const QString &title, const QString &subtitle,
				  QVBoxLayout **body)
{
	auto *scroll = new QScrollArea(m_stack);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	auto *content = new QWidget(scroll);
	auto *lay = new QVBoxLayout(content);
	lay->setContentsMargins(32, 26, 32, 28);
	lay->setSpacing(16);
	lay->addWidget(label(title, "PageTitle", content));
	if (!subtitle.isEmpty()) {
		auto *s = label(subtitle, "Muted", content);
		s->setWordWrap(true);
		lay->addWidget(s);
	}
	content->setMaximumWidth(920);
	auto *outer = new QWidget(scroll);
	auto *outerLay = new QHBoxLayout(outer);
	outerLay->setContentsMargins(0, 0, 0, 0);
	outerLay->setSpacing(0);
	outerLay->addWidget(content, 1);

	// Explanation panel; hidden when the window is too narrow for it.
	auto *column = new QWidget(outer);
	auto *colLay = new QVBoxLayout(column);
	colLay->setContentsMargins(0, 26, 32, 28);
	auto *side = panel(column, "Card");
	side->setFixedWidth(300);
	auto *sideLay = new QVBoxLayout(side);
	sideLay->setContentsMargins(18, 16, 18, 18);
	sideLay->setSpacing(8);
	sideLay->addWidget(label(QStringLiteral("When changes apply"), "SectionTitle", side));
	auto *notes = label(sectionNotes(id), "Muted", side);
	notes->setWordWrap(true);
	sideLay->addWidget(notes);
	auto *state = label(QString(), nullptr, side);
	state->setWordWrap(true);
	state->setObjectName(QStringLiteral("SettingsState"));
	sideLay->addSpacing(4);
	sideLay->addWidget(state);
	state->hide();
	colLay->addWidget(side);
	colLay->addStretch(1);
	outerLay->addWidget(column, 0, Qt::AlignTop);
	outerLay->addStretch(0);
	Side entry;
	entry.column = column;
	entry.state = state;
	entry.card = side;
	entry.columnLayout = colLay;
	entry.contentLayout = lay;
	entry.bannerIndex = lay->count(); // under the title and subtitle
	entry.content = content;
	entry.scroll = scroll;
	m_side.insert(id, entry);
	m_sectionContent.insert(id, content);
	scroll->setWidget(outer);
	m_stack->addWidget(scroll);
	m_nav->addItem(title);
	m_sectionIds.append(id);
	*body = lay;
	return content;
}

void SettingsPage::showSection(const QString &id)
{
	const int i = m_sectionIds.indexOf(id);
	if (i >= 0)
		m_nav->setCurrentRow(i);
}

// --- General ----------------------------------------------------------------

void SettingsPage::buildGeneral()
{
	QVBoxLayout *lay = nullptr;
	QWidget *content = addSection(QStringLiteral("general"), QStringLiteral("General"),
				      QStringLiteral("Workspace behaviour and appearance."), &lay);
	QVBoxLayout *wsLay = nullptr;
	auto *wsCard = card(content, QStringLiteral("Workspace"), QString(), &wsLay);
	m_lowImpact = new QCheckBox(QStringLiteral("Low-impact mode — refresh meters at 10 Hz and statistics every 2 s. "
						   "Never changes stream or recording quality."),
				    wsCard);
	wsLay->addWidget(m_lowImpact);
	auto *resetLayout = button(QStringLiteral("Reset window layout"), QString(), wsCard);
	resetLayout->setToolTip(QStringLiteral("Restores the default panel sizes and window size the next time Spindle "
					       "Studio starts"));
	wsLay->addWidget(resetLayout, 0, Qt::AlignLeft);
	lay->addWidget(wsCard);

	QVBoxLayout *apLay = nullptr;
	auto *apCard = card(content, QStringLiteral("Appearance"), QString(), &apLay);
	auto *motion = label(QStringLiteral("Spindle Studio uses one dark theme with the Segoe UI Variable system font. "
					    "Motion is limited to short state changes; there is no decorative "
					    "animation, so the Windows reduced-motion preference is always respected. "
					    "Interface scaling follows the Windows display scale (100–200%)."),
			     "Hint", apCard);
	motion->setWordWrap(true);
	apLay->addWidget(motion);
	lay->addWidget(apCard);
	lay->addStretch(1);

	connect(m_lowImpact, &QCheckBox::toggled, this, [this](bool on) {
		m_studio->settings().workspace.lowImpactMode = on;
		m_window->applyLowImpact(on);
		m_studio->saveSettings();
	});
	connect(resetLayout, &QPushButton::clicked, this, [this]() {
		auto &ws = m_studio->settings().workspace;
		ws.splitters.clear();
		ws.windowGeometry.clear();
		ws.windowState.clear();
		m_studio->saveSettings();
		emit m_studio->notify(QStringLiteral("info"),
				      QStringLiteral("The default layout is used the next time Spindle Studio starts."));
	});
}

// --- Stream -----------------------------------------------------------------

void SettingsPage::buildStream()
{
	QVBoxLayout *lay = nullptr;
	QWidget *content =
		addSection(QStringLiteral("stream"), QStringLiteral("Stream"),
			   QStringLiteral("Where and how the program is broadcast. Saved settings are used for the next "
					  "stream; a running stream is never changed. Going live always asks first."),
			   &lay);
	BroadcastEngine *engine = m_studio->engine();

	if (!engine->streamingAvailable()) {
		QVBoxLayout *naLay = nullptr;
		auto *na = card(content, QStringLiteral("Streaming unavailable"), engine->streamingUnavailableReason(),
				&naLay);
		lay->addWidget(na);
	}

	// Destination ------------------------------------------------------------
	QVBoxLayout *dLay = nullptr;
	auto *dest = card(content, QStringLiteral("Destination"), QString(), &dLay);
	auto *df = form();
	m_service = new QComboBox(dest);
	m_service->setAccessibleName(QStringLiteral("Streaming service"));
	m_service->addItem(QStringLiteral("Twitch"), QStringLiteral("twitch"));
	m_service->addItem(QStringLiteral("Custom RTMP / RTMPS server"), QStringLiteral("custom"));
	m_twitchServer = new QComboBox(dest);
	m_twitchServer->setAccessibleName(QStringLiteral("Twitch ingest server"));
	for (const IngestServer &s : engine->ingestServers(QStringLiteral("twitch")))
		m_twitchServer->addItem(s.name, s.url);
	m_customServer = new QLineEdit(dest);
	m_customServer->setAccessibleName(QStringLiteral("Custom server address"));
	m_customServer->setPlaceholderText(QStringLiteral("rtmp://host/app  or  rtmps://host:443/app"));
	df->addRow(formLabel(QStringLiteral("Service"), m_service, dest), m_service);
	auto *twitchLabel = formLabel(QStringLiteral("Ingest server"), m_twitchServer, dest);
	df->addRow(twitchLabel, m_twitchServer);
	auto *customLabel = formLabel(QStringLiteral("Server"), m_customServer, dest);
	df->addRow(customLabel, m_customServer);
	m_twitchRows[0] = twitchLabel;
	m_twitchRows[1] = m_twitchServer;
	m_customRows[0] = customLabel;
	m_customRows[1] = m_customServer;

	auto *keyRow = new QHBoxLayout;
	m_keyState = label(QString(), "Value", dest);
	m_setKey = button(QStringLiteral("Set stream key…"), QString(), dest);
	m_setKey->setIcon(icon(QStringLiteral("key")));
	m_removeKey = button(QStringLiteral("Remove"), QStringLiteral("ghost"), dest);
	keyRow->addWidget(m_keyState, 1);
	keyRow->addWidget(m_setKey);
	keyRow->addWidget(m_removeKey);
	df->addRow(label(QStringLiteral("Stream key"), "Muted", dest), keyRow);
	dLay->addLayout(df);
	auto *keyHint = label(QStringLiteral("Stream keys are stored only in Windows Credential Manager for your Windows "
					     "account — never in settings files, scene collections, logs or exports. With "
					     "a connected Twitch account you can fetch the key in Connections."),
			      "Hint", dest);
	keyHint->setWordWrap(true);
	dLay->addWidget(keyHint);
	lay->addWidget(dest);

	// Video ------------------------------------------------------------------
	QVBoxLayout *vLay = nullptr;
	auto *video = card(content, QStringLiteral("Stream video"),
			   QStringLiteral("Twitch accepts H.264 for ordinary RTMP streams. CBR with a 2-second keyframe "
					  "interval is Twitch's guidance; 1080p60 at 6000 kbps is its recommended maximum "
					  "for most channels."),
			   &vLay);
	auto *vf = form();
	m_streamEncoder = new QComboBox(video);
	m_streamEncoder->setAccessibleName(QStringLiteral("Stream video encoder"));
	m_streamEncoder->addItem(QStringLiteral("Automatic — hardware H.264 first"), QString());
	for (const EncoderTypeInfo &e : engine->videoEncoders())
		m_streamEncoder->addItem(QStringLiteral("%1 · %2%3%4")
						 .arg(e.displayName, e.codec.toUpper(),
						      e.hardware ? QStringLiteral(" · hardware") : QString(),
						      e.codec == QLatin1String("h264") ? QString()
										: QStringLiteral(" · not for Twitch")),
					 e.id);
	auto *encRow = new QHBoxLayout;
	m_streamEncoderSummary = label(QString(), "Hint", video);
	m_streamEncoderOptions = button(QStringLiteral("Encoder options…"), QString(), video);
	encRow->addWidget(m_streamEncoderSummary, 1);
	encRow->addWidget(m_streamEncoderOptions);
	m_videoBitrate = new QSpinBox(video);
	m_videoBitrate->setRange(500, 100000);
	m_videoBitrate->setSingleStep(250);
	m_videoBitrate->setSuffix(QStringLiteral(" kbps"));
	m_videoBitrate->setAccessibleName(QStringLiteral("Video bitrate"));
	m_keyframe = new QSpinBox(video);
	m_keyframe->setRange(1, 10);
	m_keyframe->setSuffix(QStringLiteral(" s"));
	m_keyframe->setAccessibleName(QStringLiteral("Keyframe interval"));
	m_streamSize = new QComboBox(video);
	m_streamSize->setAccessibleName(QStringLiteral("Stream resolution"));
	m_streamSize->addItem(QStringLiteral("Same as the canvas output"), QStringLiteral("0x0"));
	for (const char *r : {"1920x1080", "1600x900", "1280x720", "852x480"})
		m_streamSize->addItem(QStringLiteral("%1 (GPU scaled)").arg(QLatin1String(r)), QLatin1String(r));
	m_serviceLimits = new QCheckBox(QStringLiteral("Let the service apply its published limits (bitrate cap, keyframe "
						       "interval) — changes are shown, never silent"),
					video);
	vf->addRow(formLabel(QStringLiteral("Encoder"), m_streamEncoder, video), m_streamEncoder);
	vf->addRow(label(QString(), nullptr, video), encRow);
	vf->addRow(formLabel(QStringLiteral("Bitrate"), m_videoBitrate, video), m_videoBitrate);
	vf->addRow(formLabel(QStringLiteral("Keyframe interval"), m_keyframe, video), m_keyframe);
	vf->addRow(formLabel(QStringLiteral("Resolution"), m_streamSize, video), m_streamSize);
	vf->addRow(label(QString(), nullptr, video), m_serviceLimits);
	vLay->addLayout(vf);
	lay->addWidget(video);

	// Audio ------------------------------------------------------------------
	QVBoxLayout *aLay = nullptr;
	auto *audio = card(content, QStringLiteral("Stream audio"),
			   QStringLiteral("Mixer tracks are assigned per source in the Audio workspace. The Twitch VOD "
					  "track sends a second audio track that Twitch uses for VODs and clips instead "
					  "of the live mix — for example the live mix without music. Excluding music from "
					  "VODs does not grant any right to stream that music."),
			   &aLay);
	auto *af = form();
	m_liveTrack = new QComboBox(audio);
	m_liveTrack->setAccessibleName(QStringLiteral("Live audio track"));
	m_vodTrackIndex = new QComboBox(audio);
	m_vodTrackIndex->setAccessibleName(QStringLiteral("Twitch VOD audio track"));
	for (int t = 0; t < 6; ++t) {
		m_liveTrack->addItem(QStringLiteral("Track %1").arg(t + 1), t);
		m_vodTrackIndex->addItem(QStringLiteral("Track %1").arg(t + 1), t);
	}
	m_vodTrack = new QCheckBox(QStringLiteral("Send a Twitch VOD track"), audio);
	auto *vodRow = new QHBoxLayout;
	vodRow->addWidget(m_vodTrack);
	vodRow->addWidget(m_vodTrackIndex);
	vodRow->addStretch(1);
	m_streamAudioBitrate = new QComboBox(audio);
	for (int kbps : {96, 128, 160, 192, 256, 320})
		m_streamAudioBitrate->addItem(QStringLiteral("%1 kbps AAC").arg(kbps), kbps);
	af->addRow(formLabel(QStringLiteral("Live mix"), m_liveTrack, audio), m_liveTrack);
	af->addRow(label(QStringLiteral("VOD track"), "Muted", audio), vodRow);
	af->addRow(formLabel(QStringLiteral("Audio bitrate"), m_streamAudioBitrate, audio), m_streamAudioBitrate);
	aLay->addLayout(af);
	lay->addWidget(audio);

	// Connection -------------------------------------------------------------
	QVBoxLayout *cLay = nullptr;
	auto *conn = card(content, QStringLiteral("Connection"),
			  QStringLiteral("When the connection drops, Spindle Studio retries with a growing delay. "
					 "End stream stops retrying at once."),
			  &cLay);
	auto *cf = form();
	m_retries = new QSpinBox(conn);
	m_retries->setRange(0, 100);
	m_retries->setSpecialValueText(QStringLiteral("Do not reconnect"));
	m_retryDelay = new QSpinBox(conn);
	m_retryDelay->setRange(1, 60);
	m_retryDelay->setSuffix(QStringLiteral(" s first delay"));
	cf->addRow(formLabel(QStringLiteral("Reconnect attempts"), m_retries, conn), m_retries);
	cf->addRow(formLabel(QStringLiteral("Retry delay"), m_retryDelay, conn), m_retryDelay);
	cLay->addLayout(cf);
	lay->addWidget(conn);

	// Enhanced Broadcasting disclosure ---------------------------------------
	QVBoxLayout *eLay = nullptr;
	auto *eb = card(content, QStringLiteral("Twitch Enhanced Broadcasting"),
			QStringLiteral("Not available in Spindle Studio, because Twitch has not published a way for "
				       "independent apps to use it. Spindle Studio sends one video quality using the "
				       "settings above; extra quality options for viewers depend on Twitch's own "
				       "transcoding of your channel. Spindle Studio does not imitate another "
				       "application to get it."),
			&eLay);
	eLay->addWidget(chip(QStringLiteral("One video quality"), QString(), eb), 0, Qt::AlignLeft);
	lay->addWidget(eb);

	auto *buttons = new QHBoxLayout;
	m_streamState = label(QString(), "Hint", content);
	m_streamState->setWordWrap(true);
	m_saveStream = button(QStringLiteral("Save stream settings"), QStringLiteral("primary"), content);
	buttons->addWidget(m_streamState, 1);
	buttons->addWidget(m_saveStream);
	lay->addLayout(buttons);
	lay->addStretch(1);

	connect(m_service, &QComboBox::currentIndexChanged, this, &SettingsPage::updateStreamForm);
	connect(m_vodTrack, &QCheckBox::toggled, this, &SettingsPage::updateStreamForm);
	connect(m_streamEncoder, &QComboBox::currentIndexChanged, this, [this]() {
		if (m_streamEncoder->currentData().toString() != m_studio->settings().profile().stream.videoEncoderId)
			m_streamEncoderJson.clear();
		else
			m_streamEncoderJson = m_studio->settings().profile().stream.videoEncoderSettingsJson;
		updateStreamForm();
	});
	connect(m_streamEncoderOptions, &QPushButton::clicked, this, [this]() {
		const QString before = m_streamEncoderJson;
		editEncoderOptions(m_streamEncoder, &m_streamEncoderJson, QStringLiteral("Stream encoder options"));
		// The options dialog is outside the section's own widgets (UIC-3).
		if (m_streamEncoderJson != before)
			setPending(QStringLiteral("stream"), true);
		updateStreamForm();
	});
	connect(m_saveStream, &QPushButton::clicked, this, [this]() {
		QString error;
		if (!saveStreamFromForm(&error))
			showError(this, QStringLiteral("Stream settings not saved"), error);
	});
	connect(m_setKey, &QPushButton::clicked, this, [this]() {
		const QString service = m_service->currentData().toString();
		bool ok = false;
		const QString key = QInputDialog::getText(this, QStringLiteral("Stream key"),
							  service == QLatin1String("twitch")
								  ? QStringLiteral("Paste your Twitch stream key (Creator "
										   "Dashboard › Settings › Stream). It is "
										   "saved to Windows Credential Manager.")
								  : QStringLiteral("Paste the stream key for the custom server. "
										   "It is saved to Windows Credential "
										   "Manager."),
							  QLineEdit::Password, QString(), &ok);
		if (!ok || key.trimmed().isEmpty())
			return;
		QString error;
		if (!m_studio->setStreamKey(service, key, &error))
			showError(this, QStringLiteral("Stream key not saved"), error);
	});
	connect(m_removeKey, &QPushButton::clicked, this, [this]() {
		const QString service = m_service->currentData().toString();
		if (!confirm(this, QStringLiteral("Remove the stream key?"),
			     QStringLiteral("The key is deleted from Windows Credential Manager. You can add it again at "
					    "any time."),
			     QStringLiteral("Remove key")))
			return;
		QString error;
		if (!m_studio->removeStreamKey(service, &error))
			showError(this, QStringLiteral("Stream key not removed"), error);
	});
}

void SettingsPage::updateStreamForm()
{
	const bool twitch = m_service->currentData().toString() == QLatin1String("twitch");
	for (QWidget *w : m_twitchRows)
		if (w)
			w->setVisible(twitch);
	for (QWidget *w : m_customRows)
		if (w)
			w->setVisible(!twitch);
	m_vodTrack->setEnabled(twitch);
	m_vodTrack->setToolTip(twitch ? QString()
				      : QStringLiteral("The VOD track is a Twitch feature; it is not sent to custom servers."));
	m_vodTrackIndex->setEnabled(twitch && m_vodTrack->isChecked());
	m_streamEncoderSummary->setText(encoderSummary(m_studio->engine(), m_streamEncoder->currentData().toString(),
						       m_streamEncoderJson,
						       QStringLiteral("Automatic chooses NVENC H.264 when present")));
	m_streamEncoderOptions->setEnabled(!m_streamEncoder->currentData().toString().isEmpty());
	updateStreamKeyState();
}

void SettingsPage::updateStreamKeyState()
{
	const QString service = m_service->currentData().toString();
	const bool has = m_studio->hasStreamKey(service);
	m_keyState->setText(has ? QStringLiteral("Saved in Windows Credential Manager") : QStringLiteral("Not set"));
	setTone(m_keyState, has ? QStringLiteral("ok") : QStringLiteral("warn"));
	m_setKey->setText(has ? QStringLiteral("Replace…") : QStringLiteral("Set stream key…"));
	m_removeKey->setEnabled(has);
}

bool SettingsPage::saveStreamFromForm(QString *error)
{
	ProfileConfig p = m_studio->settings().profile();
	StreamConfig s = p.stream;
	s.service = m_service->currentData().toString();
	if (s.service == QLatin1String("twitch")) {
		s.server = m_twitchServer->currentData().toString();
		if (s.server.isEmpty())
			s.server = QStringLiteral("auto");
	} else {
		const QString server = m_customServer->text().trimmed();
		const QUrl url(server);
		const QString scheme = url.scheme().toLower();
		if (!url.isValid() || url.host().isEmpty() ||
		    (scheme != QLatin1String("rtmp") && scheme != QLatin1String("rtmps"))) {
			if (error)
				*error = QStringLiteral("Enter a server address that starts with rtmp:// or rtmps:// and "
							"names a host.");
			return false;
		}
		if (!url.userInfo().isEmpty() || url.hasQuery()) {
			if (error)
				*error = QStringLiteral("Put credentials in the stream key, not in the server address "
							"(the address is shown on screen and in logs).");
			return false;
		}
		s.server = server;
	}
	s.videoEncoderId = m_streamEncoder->currentData().toString();
	s.videoEncoderSettingsJson = s.videoEncoderId.isEmpty() ? QString() : m_streamEncoderJson;
	s.videoBitrateKbps = m_videoBitrate->value();
	s.keyframeSec = m_keyframe->value();
	s.audioBitrateKbps = m_streamAudioBitrate->currentData().toInt();
	const QStringList size = m_streamSize->currentData().toString().split(QLatin1Char('x'));
	s.scaledWidth = size.value(0).toUInt();
	s.scaledHeight = size.value(1).toUInt();
	if (s.scaledWidth && (s.scaledWidth > p.video.outputWidth || s.scaledHeight > p.video.outputHeight)) {
		if (error)
			*error = QStringLiteral("The stream resolution cannot be larger than the canvas output (%1×%2).")
					 .arg(p.video.outputWidth)
					 .arg(p.video.outputHeight);
		return false;
	}
	s.liveTrack = m_liveTrack->currentData().toInt();
	s.vodTrack = s.service == QLatin1String("twitch") && m_vodTrack->isChecked();
	s.vodTrackIndex = m_vodTrackIndex->currentData().toInt();
	if (s.vodTrack && s.vodTrackIndex == s.liveTrack) {
		if (error)
			*error = QStringLiteral("The VOD track must be a different mixer track than the live mix.");
		return false;
	}
	s.reconnectRetries = m_retries->value();
	s.reconnectDelaySec = m_retryDelay->value();
	s.applyServiceLimits = m_serviceLimits->isChecked();
	m_selfUpdate = true;
	m_studio->updateStreamConfig(s);
	m_selfUpdate = false;
	log::info("[settings] stream saved: service=%s encoder=%s %d kbps keyint=%ds size=%ux%u live=%d vod=%s",
		  s.service.toUtf8().constData(), s.videoEncoderId.isEmpty() ? "auto" : s.videoEncoderId.toUtf8().constData(),
		  s.videoBitrateKbps, s.keyframeSec, s.scaledWidth, s.scaledHeight, s.liveTrack + 1,
		  s.vodTrack ? QByteArray::number(s.vodTrackIndex + 1).constData() : "off");
	emit m_studio->notify(QStringLiteral("info"), QStringLiteral("Stream settings saved. They apply to the next stream."));
	setPending(QStringLiteral("stream"), false);
	return true;
}

// --- Output -----------------------------------------------------------------

void SettingsPage::buildOutput()
{
	QVBoxLayout *lay = nullptr;
	QWidget *content = addSection(QStringLiteral("output"), QStringLiteral("Output"),
				      QStringLiteral("Local recording. Encoder options use the encoder's own defaults unless "
						     "you change them; only the options you change are stored."),
				      &lay);

	QVBoxLayout *pLay = nullptr;
	auto *preset = card(content, QStringLiteral("Studio preset"),
			    QStringLiteral("2560×1440 at 60 fps (NV12, Rec. 709 limited, SDR). Recording: NVENC AV1, CQP "
					   "18, preset P5, quarter-resolution multipass, look-ahead off, adaptive "
					   "quantisation on, Hybrid MP4, tracks 1–3. Stream: NVENC H.264 CBR 6000 kbps, "
					   "keyframe 2 s, GPU-scaled to 1920×1080, live mix on track 1 and the Twitch VOD "
					   "track on track 2. Applied only when you press the button, and only if this "
					   "computer has the encoders."),
			    &pLay);
	auto *presetRow = new QHBoxLayout;
	m_presetState = label(QString(), "Hint", preset);
	m_presetState->setWordWrap(true);
	m_presetButton = button(QStringLiteral("Apply studio preset…"), QStringLiteral("primary"), preset);
	presetRow->addWidget(m_presetState, 1);
	presetRow->addWidget(m_presetButton);
	pLay->addLayout(presetRow);
	lay->addWidget(preset);

	QVBoxLayout *outLay = nullptr;
	auto *outCard = card(content, QStringLiteral("Recording"), QString(), &outLay);
	auto *of = form();
	auto *folderRow = new QHBoxLayout;
	m_folder = new QLineEdit(outCard);
	m_folder->setAccessibleName(QStringLiteral("Recording folder"));
	auto *browse = button(QStringLiteral("Browse…"), QString(), outCard);
	folderRow->addWidget(m_folder, 1);
	folderRow->addWidget(browse);
	m_format = new QComboBox(outCard);
	m_format->setAccessibleName(QStringLiteral("Recording format"));
	m_format->addItem(QStringLiteral("Hybrid MP4 — playable even after a crash"), QStringLiteral("hybrid_mp4"));
	m_format->addItem(QStringLiteral("Hybrid MOV"), QStringLiteral("hybrid_mov"));
	m_format->addItem(QStringLiteral("Matroska (MKV)"), QStringLiteral("mkv"));
	m_format->addItem(QStringLiteral("MPEG-4 (MP4)"), QStringLiteral("mp4"));
	m_format->addItem(QStringLiteral("QuickTime (MOV)"), QStringLiteral("mov"));
	m_format->addItem(QStringLiteral("Flash Video (FLV)"), QStringLiteral("flv"));
	m_filename = new QLineEdit(outCard);
	m_filename->setAccessibleName(QStringLiteral("File name format"));
	m_encoder = new QComboBox(outCard);
	m_encoder->setAccessibleName(QStringLiteral("Video encoder"));
	m_encoder->addItem(QStringLiteral("Automatic — hardware first"), QString());
	for (const EncoderTypeInfo &e : m_studio->engine()->videoEncoders())
		m_encoder->addItem(QStringLiteral("%1 · %2%3")
					   .arg(e.displayName, e.codec.toUpper(),
						e.hardware ? QStringLiteral(" · hardware") : QString()),
				   e.id);
	auto *encRow = new QHBoxLayout;
	m_encoderSummary = label(QString(), "Hint", outCard);
	m_encoderOptions = button(QStringLiteral("Encoder options…"), QString(), outCard);
	m_encoderReset = button(QStringLiteral("Use defaults"), QStringLiteral("ghost"), outCard);
	encRow->addWidget(m_encoderSummary, 1);
	encRow->addWidget(m_encoderReset);
	encRow->addWidget(m_encoderOptions);
	m_audioBitrate = new QComboBox(outCard);
	m_audioBitrate->setAccessibleName(QStringLiteral("Audio bitrate"));
	for (int kbps : {96, 128, 160, 192, 256, 320})
		m_audioBitrate->addItem(QStringLiteral("%1 kbps AAC").arg(kbps), kbps);
	auto *tracksRow = new QHBoxLayout;
	tracksRow->setSpacing(12);
	for (int t = 0; t < 6; ++t) {
		m_tracks[t] = new QCheckBox(QString::number(t + 1), outCard);
		m_tracks[t]->setAccessibleName(QStringLiteral("Record audio track %1").arg(t + 1));
		tracksRow->addWidget(m_tracks[t]);
	}
	tracksRow->addStretch(1);
	of->addRow(formLabel(QStringLiteral("Folder"), m_folder, outCard), folderRow);
	of->addRow(formLabel(QStringLiteral("Format"), m_format, outCard), m_format);
	of->addRow(formLabel(QStringLiteral("File name"), m_filename, outCard), m_filename);
	of->addRow(formLabel(QStringLiteral("Video encoder"), m_encoder, outCard), m_encoder);
	of->addRow(label(QString(), nullptr, outCard), encRow);
	of->addRow(formLabel(QStringLiteral("Audio"), m_audioBitrate, outCard), m_audioBitrate);
	of->addRow(label(QStringLiteral("Recorded tracks"), "Muted", outCard), tracksRow);
	outLay->addLayout(of);
	auto *trackHint = label(QStringLiteral("Each checked mixer track becomes a separate audio track in the file. "
					       "Suggested routing: track 1 live mix, track 2 Twitch VOD (no music), "
					       "track 3 local recording."),
				"Hint", outCard);
	trackHint->setWordWrap(true);
	outLay->addWidget(trackHint);
	auto *outButtons = new QHBoxLayout;
	m_outputState = label(QString(), "Hint", outCard);
	m_outputState->setWordWrap(true);
	m_saveOutput = button(QStringLiteral("Save output settings"), QStringLiteral("primary"), outCard);
	outButtons->addWidget(m_outputState, 1);
	outButtons->addWidget(m_saveOutput);
	outLay->addLayout(outButtons);
	lay->addWidget(outCard);
	lay->addStretch(1);

	connect(m_presetButton, &QPushButton::clicked, this, [this]() {
		QString error;
		if (!applyStudioPreset(&error) && !error.isEmpty())
			showError(this, QStringLiteral("Studio preset not applied"), error);
	});
	connect(m_saveOutput, &QPushButton::clicked, this, [this]() {
		QString error;
		if (!saveOutputFromForm(&error))
			showError(this, QStringLiteral("Output settings not saved"), error);
	});
	connect(browse, &QPushButton::clicked, this, [this]() {
		const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Recording folder"), m_folder->text());
		if (!dir.isEmpty())
			m_folder->setText(QDir::toNativeSeparators(dir));
	});
	connect(m_encoder, &QComboBox::currentIndexChanged, this, [this]() {
		// Options belong to one encoder; switching encoders starts from its defaults.
		if (m_encoder->currentData().toString() != m_studio->settings().profile().recording.videoEncoderId)
			m_encoderJson.clear();
		else
			m_encoderJson = m_studio->settings().profile().recording.videoEncoderSettingsJson;
		updateEncoderSummary();
	});
	connect(m_encoderOptions, &QPushButton::clicked, this, [this]() {
		const QString before = m_encoderJson;
		editEncoderOptions(m_encoder, &m_encoderJson, QStringLiteral("Recording encoder options"));
		// The options dialog is outside the section's own widgets (UIC-3).
		if (m_encoderJson != before)
			setPending(QStringLiteral("output"), true);
		updateEncoderSummary();
	});
	connect(m_encoderReset, &QPushButton::clicked, this, [this]() {
		if (!m_encoderJson.isEmpty())
			setPending(QStringLiteral("output"), true);
		m_encoderJson.clear();
		updateEncoderSummary();
	});
}

bool SettingsPage::applyStudioPreset(QString *error, bool askFirst)
{
	BroadcastEngine *engine = m_studio->engine();
	if (engine->outputsActive()) {
		if (error)
			*error = QStringLiteral("Stop recording and streaming before changing the video setup.");
		return false;
	}
	const QVector<EncoderTypeInfo> encoders = engine->videoEncoders();
	auto has = [&encoders](const char *id) {
		return std::any_of(encoders.begin(), encoders.end(),
				   [id](const EncoderTypeInfo &e) { return e.id == QLatin1String(id); });
	};
	QStringList missing;
	if (!has(kPresetAv1))
		missing << QStringLiteral("NVENC AV1 (needs an NVIDIA RTX 40-series or newer GPU and driver)");
	if (!has(kPresetH264))
		missing << QStringLiteral("NVENC H.264");
	if (!missing.isEmpty()) {
		if (error)
			*error = QStringLiteral("This computer does not provide: %1. Nothing was changed; choose "
						"encoders manually below.")
					 .arg(missing.join(QStringLiteral("; ")));
		return false;
	}
	if (askFirst && !confirm(this, QStringLiteral("Apply the studio preset?"),
		     QStringLiteral("Video becomes 2560×1440 at 60 fps. Recording uses NVENC AV1 CQP 18 in Hybrid MP4 "
				    "with tracks 1–3. The stream uses NVENC H.264 at 6000 kbps scaled to 1080p, with "
				    "the Twitch VOD track on track 2. Your recording folder, file names and stream "
				    "key are kept."),
		     QStringLiteral("Apply preset"), false))
		return false;

	ProfileConfig p = m_studio->settings().profile();
	VideoConfig v = p.video;
	v.baseWidth = v.outputWidth = 2560;
	v.baseHeight = v.outputHeight = 1440;
	v.fpsNum = 60;
	v.fpsDen = 1;
	v.colorFormat = QStringLiteral("NV12");
	v.colorSpace = QStringLiteral("709");
	v.colorRange = QStringLiteral("Partial");
	m_selfUpdate = true;
	const bool videoOk = m_studio->applyVideo(v, error);
	m_selfUpdate = false;
	if (!videoOk)
		return false;

	p = m_studio->settings().profile();
	p.recording.format = QStringLiteral("hybrid_mp4");
	p.recording.videoEncoderId = QLatin1String(kPresetAv1);
	p.recording.videoEncoderSettingsJson =
		QStringLiteral(R"({"rate_control":"CQP","cqp":18,"preset":"p5","multipass":"qres","lookahead":false,"adaptive_quantization":true})");
	p.recording.tracks = 0x7;
	p.stream.videoEncoderId = QLatin1String(kPresetH264);
	p.stream.videoEncoderSettingsJson =
		QStringLiteral(R"({"preset":"p5","multipass":"qres","lookahead":false,"adaptive_quantization":true})");
	p.stream.videoBitrateKbps = 6000;
	p.stream.keyframeSec = 2;
	p.stream.scaledWidth = 1920;
	p.stream.scaledHeight = 1080;
	p.stream.liveTrack = 0;
	p.stream.vodTrack = p.stream.service == QLatin1String("twitch");
	p.stream.vodTrackIndex = 1;
	commitProfile(p);
	loadFromProfile();
	log::info("[settings] studio preset applied (1440p60, AV1 CQP18 hybrid MP4 tracks 1-3, stream H.264 1080p)");
	emit m_studio->notify(QStringLiteral("info"), QStringLiteral("Studio preset applied."));
	setPending(QStringLiteral("output"), false);
	setPending(QStringLiteral("video"), false);
	return true;
}

// --- Audio ------------------------------------------------------------------

void SettingsPage::buildAudio()
{
	QVBoxLayout *lay = nullptr;
	QWidget *content = addSection(QStringLiteral("audio"), QStringLiteral("Audio"),
				      QStringLiteral("Engine audio format. Devices, monitoring, filters and track routing "
						     "are in the Audio workspace."),
				      &lay);
	QVBoxLayout *audioLay = nullptr;
	auto *audioCard = card(content, QStringLiteral("Audio engine"),
			       QStringLiteral("Takes effect the next time Spindle Studio starts."), &audioLay);
	auto *af = form();
	m_sampleRate = new QComboBox(audioCard);
	m_sampleRate->addItem(QStringLiteral("48 kHz"), 48000);
	m_sampleRate->addItem(QStringLiteral("44.1 kHz"), 44100);
	m_channels = new QComboBox(audioCard);
	m_channels->addItem(QStringLiteral("Stereo"), QStringLiteral("Stereo"));
	m_channels->addItem(QStringLiteral("Mono"), QStringLiteral("Mono"));
	af->addRow(formLabel(QStringLiteral("Sample rate"), m_sampleRate, audioCard), m_sampleRate);
	af->addRow(formLabel(QStringLiteral("Channels"), m_channels, audioCard), m_channels);
	m_bufferFloor = new QComboBox(audioCard);
	m_bufferFloor->setObjectName(QStringLiteral("AudioBufferFloor"));
	m_bufferFloor->addItem(QStringLiteral("None (as OBS Studio)"), 0);
	m_bufferFloor->addItem(QStringLiteral("21 ms"), 21);
	m_bufferFloor->addItem(QStringLiteral("43 ms"), 43);
	m_bufferFloor->addItem(QStringLiteral("64 ms (recommended)"), 64);
	m_bufferFloor->addItem(QStringLiteral("85 ms"), 85);
	m_bufferFloor->addItem(QStringLiteral("107 ms"), 107);
	m_bufferFloor->setAccessibleName(QStringLiteral("Minimum audio buffering"));
	af->addRow(formLabel(QStringLiteral("Minimum buffering"), m_bufferFloor, audioCard), m_bufferFloor);
	audioLay->addLayout(af);
	auto *floorHint = label(QStringLiteral("Sound kept in reserve from the start, so an alert or media sound never "
					       "skips when the computer is briefly busy. The stream and recording are "
					       "delayed by the same amount and stay in sync. More is added automatically "
					       "if a device needs it."),
				"Hint", audioCard);
	floorHint->setWordWrap(true);
	m_bufferFloor->setAccessibleDescription(floorHint->text());
	audioLay->addWidget(floorHint);
	lay->addWidget(audioCard);
	auto *open = button(QStringLiteral("Open the Audio workspace"), QString(), content);
	open->setIcon(icon(QStringLiteral("audio")));
	lay->addWidget(open, 0, Qt::AlignLeft);
	lay->addStretch(1);

	auto saveEngineAudio = [this]() {
		ProfileConfig p = m_studio->settings().profile();
		p.audio.sampleRate = m_sampleRate->currentData().toUInt();
		p.audio.channelSetup = m_channels->currentData().toString();
		p.audio.bufferFloorMs = m_bufferFloor->currentData().toInt();
		commitProfile(p);
	};
	connect(m_sampleRate, &QComboBox::activated, this, saveEngineAudio);
	connect(m_channels, &QComboBox::activated, this, saveEngineAudio);
	connect(m_bufferFloor, &QComboBox::activated, this, saveEngineAudio);
	connect(open, &QPushButton::clicked, this, [this]() { m_window->showPage(QStringLiteral("audio")); });
}

// --- Video ------------------------------------------------------------------

void SettingsPage::buildVideo()
{
	QVBoxLayout *lay = nullptr;
	QWidget *content = addSection(QStringLiteral("video"), QStringLiteral("Video"),
				      QStringLiteral("Canvas and output format. Changes apply when you press Apply; the engine "
						     "cannot reset video while recording or streaming."),
				      &lay);
	QVBoxLayout *videoLay = nullptr;
	auto *videoCard = card(content, QString(), QString(), &videoLay);
	auto *vf = form();
	m_base = resolutionCombo(videoCard);
	m_base->setAccessibleName(QStringLiteral("Base canvas resolution"));
	m_output = resolutionCombo(videoCard);
	m_output->setAccessibleName(QStringLiteral("Scaled output resolution"));
	m_fps = new QComboBox(videoCard);
	m_fps->setAccessibleName(QStringLiteral("Frame rate"));
	const struct {
		const char *label;
		uint32_t num, den;
	} rates[] = {{"24", 24, 1},           {"25", 25, 1}, {"29.97", 30000, 1001}, {"30", 30, 1},
		     {"48", 48, 1},           {"50", 50, 1}, {"59.94", 60000, 1001}, {"60", 60, 1}};
	for (const auto &r : rates)
		m_fps->addItem(QLatin1String(r.label) + QStringLiteral(" fps"),
			       QStringLiteral("%1/%2").arg(r.num).arg(r.den));
	m_colorFormat = new QComboBox(videoCard);
	m_colorFormat->addItem(QStringLiteral("NV12 (8-bit, 4:2:0)"), QStringLiteral("NV12"));
	m_colorFormat->addItem(QStringLiteral("I420 (8-bit, 4:2:0)"), QStringLiteral("I420"));
	m_colorFormat->addItem(QStringLiteral("I444 (8-bit, 4:4:4)"), QStringLiteral("I444"));
	m_colorFormat->addItem(QStringLiteral("P010 (10-bit, 4:2:0)"), QStringLiteral("P010"));
	m_colorFormat->addItem(QStringLiteral("BGRA (8-bit RGB)"), QStringLiteral("BGRA"));
	m_colorSpace = new QComboBox(videoCard);
	m_colorSpace->addItem(QStringLiteral("Rec. 709"), QStringLiteral("709"));
	m_colorSpace->addItem(QStringLiteral("Rec. 601"), QStringLiteral("601"));
	m_colorSpace->addItem(QStringLiteral("sRGB"), QStringLiteral("sRGB"));
	m_colorSpace->addItem(QStringLiteral("Rec. 2100 (PQ)"), QStringLiteral("2100PQ"));
	m_colorSpace->addItem(QStringLiteral("Rec. 2100 (HLG)"), QStringLiteral("2100HLG"));
	m_colorRange = new QComboBox(videoCard);
	m_colorRange->addItem(QStringLiteral("Limited"), QStringLiteral("Partial"));
	m_colorRange->addItem(QStringLiteral("Full"), QStringLiteral("Full"));
	m_scaleFilter = new QComboBox(videoCard);
	m_scaleFilter->addItem(QStringLiteral("Bicubic"), QStringLiteral("bicubic"));
	m_scaleFilter->addItem(QStringLiteral("Lanczos"), QStringLiteral("lanczos"));
	m_scaleFilter->addItem(QStringLiteral("Bilinear"), QStringLiteral("bilinear"));
	m_scaleFilter->addItem(QStringLiteral("Area"), QStringLiteral("area"));
	vf->addRow(formLabel(QStringLiteral("&Base canvas"), m_base, videoCard), m_base);
	vf->addRow(formLabel(QStringLiteral("&Output (scaled)"), m_output, videoCard), m_output);
	vf->addRow(formLabel(QStringLiteral("&Frame rate"), m_fps, videoCard), m_fps);
	vf->addRow(formLabel(QStringLiteral("Colour &format"), m_colorFormat, videoCard), m_colorFormat);
	vf->addRow(formLabel(QStringLiteral("Colour &space"), m_colorSpace, videoCard), m_colorSpace);
	vf->addRow(formLabel(QStringLiteral("Colour &range"), m_colorRange, videoCard), m_colorRange);
	vf->addRow(formLabel(QStringLiteral("Scale &filter"), m_scaleFilter, videoCard), m_scaleFilter);
	videoLay->addLayout(vf);
	auto *videoButtons = new QHBoxLayout;
	m_videoState = label(QString(), "Hint", videoCard);
	m_videoState->setWordWrap(true);
	m_applyVideo = button(QStringLiteral("Apply video settings"), QStringLiteral("primary"), videoCard);
	videoButtons->addWidget(m_videoState, 1);
	videoButtons->addWidget(m_applyVideo);
	videoLay->addLayout(videoButtons);
	lay->addWidget(videoCard);
	lay->addStretch(1);

	connect(m_applyVideo, &QPushButton::clicked, this, [this]() {
		QString error;
		if (!applyVideoFromForm(&error))
			showError(this, QStringLiteral("Video settings not applied"), error);
	});
}

// --- Transitions ------------------------------------------------------------

void SettingsPage::buildTransitions()
{
	QVBoxLayout *lay = nullptr;
	QWidget *content =
		addSection(QStringLiteral("transitions"), QStringLiteral("Transitions"),
			   QStringLiteral("Named transitions of the open scene collection, which one switches scenes, and "
					  "per-scene overrides. Changes apply immediately."),
			   &lay);
	m_transitions = new TransitionsManager(m_studio, content);
	lay->addWidget(m_transitions);
}

// --- Hotkeys ----------------------------------------------------------------

void SettingsPage::buildHotkeys()
{
	QVBoxLayout *lay = nullptr;
	QWidget *content = addSection(
		QStringLiteral("hotkeys"), QStringLiteral("Hotkeys"),
		QStringLiteral("Global hotkeys work while another program, such as a game, is in front. They act only on "
			       "this computer: no hotkey starts a stream, arms automation or changes your Twitch channel."),
		&lay);
	GlobalHotkeys *hk = m_window->hotkeys();

	QVBoxLayout *gLay = nullptr;
	auto *gCard = card(content, QStringLiteral("Global hotkeys"),
			   QStringLiteral("Off until you turn them on. A key needs Ctrl, Alt or the Windows key (F13 to F24 "
					  "can be used alone). Typing in a key field pauses every hotkey until you leave it."),
			   &gLay);
	m_hotkeysOn = new QCheckBox(QStringLiteral("Use global hotkeys"), gCard);
	m_hotkeysOn->setChecked(m_studio->settings().globalHotkeys);
	gLay->addWidget(m_hotkeysOn);

	auto *grid = new QGridLayout;
	grid->setHorizontalSpacing(16);
	grid->setVerticalSpacing(2);
	grid->setColumnStretch(0, 3);
	grid->setColumnStretch(1, 2);
	int row = 0;
	QString group;
	for (const HotkeyAction &a : GlobalHotkeys::actions()) {
		if (a.group != group) {
			group = a.group;
			auto *g = label(group, "PanelTitle", gCard);
			g->setContentsMargins(0, 0, 0, 4);
			if (row)
				grid->setRowMinimumHeight(row++, 10);
			grid->addWidget(g, row++, 0, 1, 2);
		}
		auto *name = label(a.label, nullptr, gCard);
		name->setWordWrap(true);
		auto *edit = new QKeySequenceEdit(gCard);
		edit->setMaximumSequenceLength(1);
		edit->setClearButtonEnabled(true);
		edit->setMinimumWidth(170);
		edit->setMaximumWidth(280);
		edit->setAccessibleName(QStringLiteral("%1 hotkey").arg(a.label));
		edit->setKeySequence(QKeySequence::fromString(m_studio->settings().hotkeyBindings.value(a.id),
							      QKeySequence::PortableText));
		name->setBuddy(edit);
		auto *state = label(QString(), "Hint", gCard);
		state->setWordWrap(true);
		grid->addWidget(name, row, 0, Qt::AlignVCenter);
		grid->addWidget(edit, row, 1);
		grid->addWidget(state, row + 1, 1);
		row += 2;
		m_hotkeyEdits.insert(a.id, edit);
		m_hotkeyStates.insert(a.id, state);
		// Windows would take a registered key before the field sees it, so
		// every hotkey pauses while a field has the focus.
		auto *watch = new FocusWatcher(edit, [hk](bool in) { hk->setSuspended(in); });
		edit->installEventFilter(watch);
		connect(edit, &QKeySequenceEdit::editingFinished, this, &SettingsPage::saveHotkeys);
		connect(edit, &QKeySequenceEdit::keySequenceChanged, this, [this](const QKeySequence &seq) {
			if (seq.isEmpty()) // the clear button
				saveHotkeys();
		});
	}
	gLay->addLayout(grid);
	lay->addWidget(gCard);

	QVBoxLayout *hLay = nullptr;
	auto *hCard = card(content, QStringLiteral("In the Spindle Studio window"),
			   QStringLiteral("Fixed shortcuts that work while Spindle Studio is the active window. There is "
					  "deliberately no shortcut for Go Live."),
			   &hLay);
	auto *hf = form();
	const QList<QPair<QString, QString>> keys = {
		{QStringLiteral("Ctrl+1 … Ctrl+0"), QStringLiteral("Switch workspace (Broadcast, Scenes, Audio, …)")},
		{QStringLiteral("Ctrl+R"), QStringLiteral("Start or stop recording")},
		{QStringLiteral("Ctrl+B"), QStringLiteral("Collapse or expand the sidebar")},
		{QStringLiteral("Ctrl+,"), QStringLiteral("Open Settings")},
		{QStringLiteral("Delete"), QStringLiteral("Remove the selected source (asks first)")},
		{QStringLiteral("Ctrl+Z / Ctrl+Y"), QStringLiteral("Undo or redo in the automation Flow")},
		{QStringLiteral("Ctrl+S"), QStringLiteral("Save the rule open in the automation Flow")},
		{QStringLiteral("Ctrl+Up / Ctrl+Down"), QStringLiteral("Move the focused action in the automation Flow")},
	};
	for (const auto &k : keys)
		hf->addRow(label(k.first, "Value", hCard), label(k.second, "Muted", hCard));
	hLay->addLayout(hf);
	lay->addWidget(hCard);
	lay->addStretch(1);

	connect(m_hotkeysOn, &QCheckBox::toggled, this, &SettingsPage::saveHotkeys);
	connect(hk, &GlobalHotkeys::statusChanged, this, &SettingsPage::refreshHotkeys);
	refreshHotkeys();
}

void SettingsPage::saveHotkeys()
{
	AppSettings &s = m_studio->settings();
	s.globalHotkeys = m_hotkeysOn->isChecked();
	s.hotkeyBindings.clear();
	for (auto it = m_hotkeyEdits.begin(); it != m_hotkeyEdits.end(); ++it) {
		const QKeySequence seq = it.value()->keySequence();
		if (!seq.isEmpty())
			s.hotkeyBindings.insert(it.key(), seq.toString(QKeySequence::PortableText));
	}
	m_studio->saveSettings();
	m_window->hotkeys()->configure(s.globalHotkeys, s.hotkeyBindings);
}

void SettingsPage::refreshHotkeys()
{
	GlobalHotkeys *hk = m_window->hotkeys();
	int ready = 0, problems = 0;
	for (auto it = m_hotkeyStates.begin(); it != m_hotkeyStates.end(); ++it) {
		const GlobalHotkeys::Status st = hk->status(it.key());
		QString tone;
		switch (st.state) {
		case GlobalHotkeys::State::Ready:
			tone = QStringLiteral("ok");
			++ready;
			break;
		case GlobalHotkeys::State::Duplicate:
		case GlobalHotkeys::State::Refused:
		case GlobalHotkeys::State::InUse:
		case GlobalHotkeys::State::Failed:
			tone = QStringLiteral("warn");
			++problems;
			break;
		default:
			break;
		}
		it.value()->setText(st.text);
		setTone(it.value(), tone);
		if (QKeySequenceEdit *edit = m_hotkeyEdits.value(it.key()))
			edit->setAccessibleDescription(st.text);
	}
	QString summary;
	if (!m_studio->settings().globalHotkeys)
		summary = QStringLiteral("Global hotkeys are off.");
	else if (hk->suspended())
		summary = QStringLiteral("Paused while you type a key.");
	else
		summary = QStringLiteral("%1 global hotkey%2 working%3.")
				  .arg(ready)
				  .arg(ready == 1 ? QString() : QStringLiteral("s"))
				  .arg(problems ? QStringLiteral("; %1 need%2 a different key").arg(problems).arg(problems == 1 ? QStringLiteral("s") : QString())
						: QString());
	if (QLabel *l = m_side.value(QStringLiteral("hotkeys")).state) {
		l->setText(summary);
		l->setVisible(true);
		setTone(l, problems ? QStringLiteral("warn") : ready ? QStringLiteral("ok") : QString());
	}
}

// --- Connections ------------------------------------------------------------

void SettingsPage::buildConnections()
{
	QVBoxLayout *lay = nullptr;
	addSection(QStringLiteral("connections"), QStringLiteral("Connections"),
		   QStringLiteral("Accounts Spindle Studio signs in to. Tokens are stored only in Windows Credential "
				  "Manager."),
		   &lay);
	m_connectionsLay = lay;
}

void SettingsPage::setConnectionsWidget(QWidget *widget)
{
	if (!m_connectionsLay || !widget)
		return;
	m_connectionsLay->addWidget(widget);
	m_connectionsLay->addStretch(1);
}

// --- Advanced ---------------------------------------------------------------

void SettingsPage::buildAdvanced()
{
	QVBoxLayout *lay = nullptr;
	QWidget *content = addSection(QStringLiteral("advanced"), QStringLiteral("Advanced"), QString(), &lay);
	QVBoxLayout *bLay = nullptr;
	auto *bCard = card(content, QStringLiteral("Browser sources"),
			   QStringLiteral("Browser sources run Chromium (CEF) in a helper process. Its cache and "
					  "cookies are kept in Spindle Studio's own folder, separate from OBS Studio. "
					  "Pages can read whether Spindle Studio is streaming or recording, but cannot "
					  "control it."),
			   &bLay);
	m_browserHw = new QCheckBox(QStringLiteral("Hardware acceleration for browser sources (restart to apply)"), bCard);
	bLay->addWidget(m_browserHw);
	lay->addWidget(bCard);

	QVBoxLayout *dLay = nullptr;
	auto *dCard = card(content, QStringLiteral("Diagnostics"),
			   QStringLiteral("Exports a text report for troubleshooting: versions, loaded modules, encoders, "
					  "video/output settings and the recent log. Stream keys, tokens, private URLs and "
					  "your user folder are removed. Nothing is uploaded."),
			   &dLay);
	auto *dRow = new QHBoxLayout;
	auto *exportBtn = button(QStringLiteral("Export diagnostics…"), QString(), dCard);
	auto *logs = button(QStringLiteral("Open logs folder"), QStringLiteral("ghost"), dCard);
	auto *config = button(QStringLiteral("Open settings folder"), QStringLiteral("ghost"), dCard);
	dRow->addWidget(exportBtn);
	dRow->addWidget(logs);
	dRow->addWidget(config);
	dRow->addStretch(1);
	dLay->addLayout(dRow);
	lay->addWidget(dCard);
	lay->addStretch(1);

	connect(m_browserHw, &QCheckBox::toggled, this, [this](bool on) {
		m_studio->settings().browserHwAccel = on;
		m_studio->saveSettings();
	});
	connect(exportBtn, &QPushButton::clicked, this, [this]() {
		const QString file = QFileDialog::getSaveFileName(
			this, QStringLiteral("Export diagnostics"),
			QDir(QDir::homePath()).filePath(QStringLiteral("spindle-studio-diagnostics.txt")),
			QStringLiteral("Text (*.txt)"));
		if (file.isEmpty())
			return;
		QString error;
		if (!diagnostics::exportReport(m_studio, file, &error))
			showError(this, QStringLiteral("Diagnostics not exported"), error);
		else
			emit m_studio->notify(QStringLiteral("info"), QStringLiteral("Diagnostics saved to %1")
									      .arg(QDir::toNativeSeparators(file)));
	});
	connect(logs, &QPushButton::clicked, this, []() { QDesktopServices::openUrl(QUrl::fromLocalFile(paths::logsDir())); });
	connect(config, &QPushButton::clicked, this,
		[]() { QDesktopServices::openUrl(QUrl::fromLocalFile(paths::configDir())); });
}

// --- About ------------------------------------------------------------------

void SettingsPage::buildAbout()
{
	QVBoxLayout *lay = nullptr;
	QWidget *content = addSection(QStringLiteral("about"), QStringLiteral("About"), QString(), &lay);
	QVBoxLayout *aboutLay = nullptr;
	auto *aboutCard = card(content, QString(), QString(), &aboutLay);
	m_about = label(QString(), nullptr, aboutCard);
	m_about->setWordWrap(true);
	m_about->setTextFormat(Qt::PlainText);
	m_about->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
	aboutLay->addWidget(m_about);
	lay->addWidget(aboutCard);
	lay->addStretch(1);
}

// --- shared -----------------------------------------------------------------

void SettingsPage::commitProfile(const ProfileConfig &profile)
{
	m_selfUpdate = true;
	m_studio->updateProfile(profile);
	m_selfUpdate = false;
}

void SettingsPage::refreshStatus()
{
	m_profileChip->setText(QStringLiteral("Profile · ") + m_studio->settings().activeProfile);
	updateEncoderSummary();
	updateOutputLock();
	updateStreamForm();
	refreshAbout();
}

void SettingsPage::loadFromProfile(bool keepPending)
{
	m_loading = true;
	const QSet<QString> kept = keepPending ? m_pending : QSet<QString>();
	struct Done {
		SettingsPage *page;
		QSet<QString> kept;
		~Done()
		{
			page->m_loading = false;
			page->m_pending = kept;
			if (!page->m_side.isEmpty())
				page->updateSide();
		}
	} done{this, kept};
	const ProfileConfig &p = m_studio->settings().profile();
	const bool loadVideo = !kept.contains(QStringLiteral("video"));
	const bool loadOutput = !kept.contains(QStringLiteral("output"));
	const bool loadStream = !kept.contains(QStringLiteral("stream"));
	if (loadVideo) {
		m_base->setCurrentText(QStringLiteral("%1x%2").arg(p.video.baseWidth).arg(p.video.baseHeight));
		m_output->setCurrentText(QStringLiteral("%1x%2").arg(p.video.outputWidth).arg(p.video.outputHeight));
		selectData(m_fps, QStringLiteral("%1/%2").arg(p.video.fpsNum).arg(p.video.fpsDen));
		selectData(m_colorFormat, p.video.colorFormat);
		selectData(m_colorSpace, p.video.colorSpace);
		selectData(m_colorRange, p.video.colorRange);
		selectData(m_scaleFilter, p.video.scaleFilter);
	}

	if (loadOutput) {
		m_folder->setText(QDir::toNativeSeparators(p.recording.directory));
		selectData(m_format, p.recording.format);
		m_filename->setText(p.recording.filenameFormat);
		{
			const QSignalBlocker b2(m_encoder);
			selectData(m_encoder, p.recording.videoEncoderId);
		}
		m_encoderJson = p.recording.videoEncoderSettingsJson;
		selectData(m_audioBitrate, p.recording.audioBitrateKbps);
		for (int t = 0; t < 6; ++t)
			m_tracks[t]->setChecked(p.recording.tracks & (1u << t));
	}

	if (loadStream) {
		const QSignalBlocker b4(m_service);
		const QSignalBlocker b5(m_streamEncoder);
		const QSignalBlocker b6(m_vodTrack);
		selectData(m_service, p.stream.service);
		if (p.stream.service == QLatin1String("twitch")) {
			const int i = m_twitchServer->findData(p.stream.server);
			if (i >= 0) {
				m_twitchServer->setCurrentIndex(i);
			} else if (!p.stream.server.isEmpty() && p.stream.server != QLatin1String("auto")) {
				m_twitchServer->addItem(p.stream.server, p.stream.server);
				m_twitchServer->setCurrentIndex(m_twitchServer->count() - 1);
			}
		} else {
			m_customServer->setText(p.stream.server);
		}
		selectData(m_streamEncoder, p.stream.videoEncoderId);
		m_streamEncoderJson = p.stream.videoEncoderSettingsJson;
		m_videoBitrate->setValue(p.stream.videoBitrateKbps);
		m_keyframe->setValue(p.stream.keyframeSec);
		selectData(m_streamAudioBitrate, p.stream.audioBitrateKbps);
		const QString size = QStringLiteral("%1x%2").arg(p.stream.scaledWidth).arg(p.stream.scaledHeight);
		if (m_streamSize->findData(size) < 0)
			m_streamSize->addItem(QStringLiteral("%1 (GPU scaled)").arg(size), size);
		selectData(m_streamSize, size);
		selectData(m_liveTrack, p.stream.liveTrack);
		m_vodTrack->setChecked(p.stream.vodTrack);
		selectData(m_vodTrackIndex, p.stream.vodTrackIndex);
		m_retries->setValue(p.stream.reconnectRetries);
		m_retryDelay->setValue(p.stream.reconnectDelaySec);
		m_serviceLimits->setChecked(p.stream.applyServiceLimits);
	}

	selectData(m_sampleRate, int(p.audio.sampleRate));
	selectData(m_channels, p.audio.channelSetup);
	if (m_bufferFloor->findData(p.audio.bufferFloorMs) < 0)
		m_bufferFloor->addItem(QStringLiteral("%1 ms").arg(p.audio.bufferFloorMs), p.audio.bufferFloorMs);
	selectData(m_bufferFloor, p.audio.bufferFloorMs);
	{
		const QSignalBlocker b3(m_lowImpact);
		m_lowImpact->setChecked(m_studio->settings().workspace.lowImpactMode);
		const QSignalBlocker b7(m_browserHw);
		m_browserHw->setChecked(m_studio->settings().browserHwAccel);
	}
	refreshStatus();
}

void SettingsPage::updateOutputLock()
{
	BroadcastEngine *engine = m_studio->engine();
	const bool active = engine->outputsActive();
	const StreamPhase sp = engine->streamingStatus().phase;
	const bool streamBusy = sp != StreamPhase::Idle && sp != StreamPhase::Failed;
	m_applyVideo->setEnabled(!active);
	m_saveOutput->setEnabled(!active);
	m_encoderOptions->setEnabled(!active && !m_encoder->currentData().toString().isEmpty());
	m_presetButton->setEnabled(!active);
	m_saveStream->setEnabled(!streamBusy);
	m_streamState->setText(streamBusy ? QStringLiteral("A stream is running. End it to change stream settings.")
					  : QStringLiteral("Saved settings apply to the next stream."));
	const VideoConfig &v = m_studio->settings().profile().video;
	m_videoState->setText(active ? QStringLiteral("Stop recording and streaming to change video settings.")
				     : QStringLiteral("Running: %1×%2 → %3×%4 at %5 fps · %6 · %7 · %8 range")
					       .arg(v.baseWidth)
					       .arg(v.baseHeight)
					       .arg(v.outputWidth)
					       .arg(v.outputHeight)
					       .arg(double(v.fpsNum) / double(std::max<uint32_t>(1, v.fpsDen)), 0, 'f', 2)
					       .arg(v.colorFormat, v.colorSpace,
						    v.colorRange == QLatin1String("Full") ? QStringLiteral("full")
											   : QStringLiteral("limited")));
	m_outputState->setText(active ? QStringLiteral("Stop recording and streaming to change output settings.")
				      : QStringLiteral("Saved settings are used for the next recording."));
	const ProfileConfig &p = m_studio->settings().profile();
	const bool presetActive = p.video.baseWidth == 2560 && p.video.baseHeight == 1440 && p.video.fpsNum == 60 &&
				  p.video.fpsDen == 1 && p.recording.videoEncoderId == QLatin1String(kPresetAv1) &&
				  p.recording.format == QLatin1String("hybrid_mp4");
	m_presetState->setText(presetActive ? QStringLiteral("The studio preset is active.")
					    : QStringLiteral("Not applied. Your current settings are kept until you apply "
							     "it."));
	setTone(m_presetState, presetActive ? QStringLiteral("ok") : QString());
	if (!m_side.isEmpty())
		updateSide();
}

void SettingsPage::updateEncoderSummary()
{
	const QString chosen = m_encoder->currentData().toString();
	const QString autoId = m_studio->engine()->resolveVideoEncoder(QString());
	m_encoderSummary->setText(encoderSummary(m_studio->engine(), chosen, m_encoderJson,
						 autoId.isEmpty() ? QStringLiteral("No encoder available")
								  : QStringLiteral("Automatic uses %1")
										    .arg(encoderName(m_studio->engine(), autoId))));
	int overrides = m_encoderJson.isEmpty() ? 0 : QJsonDocument::fromJson(m_encoderJson.toUtf8()).object().size();
	m_encoderReset->setEnabled(overrides > 0);
	m_encoderOptions->setEnabled(!chosen.isEmpty() && !m_studio->engine()->outputsActive());
	m_encoderOptions->setToolTip(chosen.isEmpty() ? QStringLiteral("Choose a specific encoder to edit its options")
						      : QStringLiteral("Edit options with the encoder's own property view"));
}

void SettingsPage::editEncoderOptions(QComboBox *combo, QString *json, const QString &title)
{
	const QString id = combo->currentData().toString();
	if (id.isEmpty())
		return;
	QDialog dlg(this);
	dlg.setWindowTitle(title);
	dlg.resize(600, 560);
	auto *lay = new QVBoxLayout(&dlg);
	lay->setContentsMargins(16, 14, 16, 12);
	lay->addWidget(label(combo->currentText(), "SectionTitle", &dlg));
	std::unique_ptr<SettingsEditor> editor(m_studio->engine()->createEncoderEditor(&dlg, id, *json));
	if (!editor) {
		showError(this, title, QStringLiteral("This encoder has no editable options."));
		return;
	}
	lay->addWidget(editor->widget(), 1);
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Keep these options"));
	buttons->button(QDialogButtonBox::Ok)->setProperty("variant", QStringLiteral("primary"));
	connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	lay->addWidget(buttons);
	applyDarkTitleBar(&dlg);
	if (dlg.exec() == QDialog::Accepted) {
		*json = editor->settingsJson();
		if (QJsonDocument::fromJson(json->toUtf8()).object().isEmpty())
			json->clear();
	}
}

bool SettingsPage::applyVideoFromForm(QString *error)
{
	VideoConfig v = m_studio->settings().profile().video;
	if (!parseResolution(m_base->currentText(), &v.baseWidth, &v.baseHeight) ||
	    !parseResolution(m_output->currentText(), &v.outputWidth, &v.outputHeight)) {
		if (error)
			*error = QStringLiteral("Enter resolutions as WIDTHxHEIGHT with even numbers, for example 1920x1080.");
		return false;
	}
	const QStringList fps = m_fps->currentData().toString().split(QLatin1Char('/'));
	v.fpsNum = fps.value(0).toUInt();
	v.fpsDen = std::max(1u, fps.value(1).toUInt());
	v.colorFormat = m_colorFormat->currentData().toString();
	v.colorSpace = m_colorSpace->currentData().toString();
	v.colorRange = m_colorRange->currentData().toString();
	v.scaleFilter = m_scaleFilter->currentData().toString();
	m_selfUpdate = true;
	const bool ok = m_studio->applyVideo(v, error);
	m_selfUpdate = false;
	if (!ok)
		return false;
	log::info("[settings] video applied: %ux%u -> %ux%u @ %u/%u %s %s %s", v.baseWidth, v.baseHeight,
		  v.outputWidth, v.outputHeight, v.fpsNum, v.fpsDen, v.colorFormat.toUtf8().constData(),
		  v.colorSpace.toUtf8().constData(), v.colorRange.toUtf8().constData());
	updateOutputLock();
	emit m_studio->notify(QStringLiteral("info"), QStringLiteral("Video settings applied."));
	setPending(QStringLiteral("video"), false);
	return true;
}

bool SettingsPage::saveOutputFromForm(QString *error)
{
	ProfileConfig p = m_studio->settings().profile();
	const QString folder = QDir::fromNativeSeparators(m_folder->text().trimmed());
	if (folder.isEmpty() || QFileInfo(folder).isRelative()) {
		if (error)
			*error = QStringLiteral("Choose an absolute recording folder.");
		return false;
	}
	uint32_t tracks = 0;
	for (int t = 0; t < 6; ++t)
		if (m_tracks[t]->isChecked())
			tracks |= 1u << t;
	if (!tracks) {
		if (error)
			*error = QStringLiteral("Select at least one audio track.");
		return false;
	}
	if (m_filename->text().trimmed().isEmpty()) {
		if (error)
			*error = QStringLiteral("Enter a file name format.");
		return false;
	}
	p.recording.directory = folder;
	p.recording.format = m_format->currentData().toString();
	p.recording.filenameFormat = m_filename->text().trimmed();
	p.recording.videoEncoderId = m_encoder->currentData().toString();
	p.recording.videoEncoderSettingsJson = p.recording.videoEncoderId.isEmpty() ? QString() : m_encoderJson;
	p.recording.audioBitrateKbps = m_audioBitrate->currentData().toInt();
	p.recording.tracks = tracks;
	commitProfile(p);
	log::info("[settings] output saved: format=%s encoder=%s overrides=%d tracks=0x%x",
		  p.recording.format.toUtf8().constData(),
		  p.recording.videoEncoderId.isEmpty() ? "auto" : p.recording.videoEncoderId.toUtf8().constData(),
		  int(QJsonDocument::fromJson(p.recording.videoEncoderSettingsJson.toUtf8()).object().size()), tracks);
	emit m_studio->notify(QStringLiteral("info"), QStringLiteral("Output settings saved."));
	setPending(QStringLiteral("output"), false);
	return true;
}

void SettingsPage::refreshAbout()
{
	BroadcastEngine *engine = m_studio->engine();
	QStringList lines;
	lines << QStringLiteral("%1 %2 · %3 · build %4")
			 .arg(QLatin1String(build::kAppName), QLatin1String(build::kVersion), QLatin1String(build::kStage),
			      QLatin1String(build::kGitHash));
	lines << QStringLiteral("Engine: %1 · contract %2.%3")
			 .arg(engine->description())
			 .arg(engine->contractMajor())
			 .arg(engine->contractMinor());
	lines << QStringLiteral("Upstream: OBS Studio %1 (commit %2), unmodified libobs and core modules")
			 .arg(QLatin1String(build::kUpstreamVersion), QLatin1String(build::kUpstreamCommit).left(12));
	lines << QStringLiteral("Modules loaded: %1").arg(engine->loadedModules().join(QStringLiteral(", ")));
	lines << QStringLiteral("Settings and logs: %1").arg(QDir::toNativeSeparators(paths::configDir()));
	lines << QStringLiteral("Current log: %1").arg(QDir::toNativeSeparators(log::currentLogFile()));
	lines << QString();
	lines << QStringLiteral("Spindle Studio is free software under the GNU General Public License, version 2 or "
				"later. It is built on libobs and core modules from OBS Studio by the OBS Project "
				"contributors (GPL-2.0-or-later), Qt (LGPL-3.0) and the Chromium Embedded Framework "
				"(BSD-3-Clause) for browser sources. Source code and licences: see the LICENSES folder "
				"of the source tree. Spindle Studio is not affiliated with or endorsed by the OBS "
				"Project, Twitch or Apple.");
	m_about->setText(lines.join(QLatin1Char('\n')));
}

} // namespace spindle::ui

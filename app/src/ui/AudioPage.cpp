// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/AudioPage.hpp"

#include "app/Studio.hpp"
#include "ui/FilterChain.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"
#include "ui/audio/AudioConsole.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLayoutItem>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace spindle::ui {

using namespace engine;

namespace {

struct TrackPlan {
	const char *name;
	const char *purpose;
	const char *detail;
};

// Suggested names for the studio setup. What each track actually feeds comes
// from the profile (Settings › Stream and Output), never from these names:
// track 3, for example, is whatever the owner routes to it.
const TrackPlan kTrackPlan[6] = {
	{"Track 1", "Live", "Everything the live audience hears"},
	{"Track 2", "Twitch VOD", "The live mix without licensed music, sent as the Twitch VOD track"},
	{"Track 3", "Recording", "The mix for local recordings"},
	{"Track 4", "Mic", "Microphone only, for editing"},
	{"Track 5", "Game", "Game and desktop audio only"},
	{"Track 6", "Music", "Music only"},
};

QString dbfs(float db)
{
	if (!std::isfinite(db) || db <= VerticalMeter::kMinDb)
		return QStringLiteral("−∞ dBFS");
	return QStringLiteral("%1 dBFS").arg(double(db), 0, 'f', 1).replace(QLatin1Char('-'), QChar(0x2212));
}

QFrame *section(QWidget *parent, const QString &title, QVBoxLayout **body, const char *object = "Panel")
{
	auto *c = panel(parent, object);
	auto *lay = new QVBoxLayout(c);
	lay->setContentsMargins(14, 12, 14, 12);
	lay->setSpacing(8);
	if (!title.isEmpty())
		lay->addWidget(label(title, "PanelTitle", c));
	*body = lay;
	return c;
}

} // namespace

AudioPage::AudioPage(Studio *studio, QWidget *parent) : QWidget(parent), m_studio(studio)
{
	auto *root = new QVBoxLayout(this);
	root->setContentsMargins(16, 14, 16, 12);
	root->setSpacing(10);

	// --- Title and device bar -----------------------------------------------------
	auto *titleRow = new QHBoxLayout;
	titleRow->setSpacing(12);
	titleRow->addWidget(label(QStringLiteral("Audio"), "PageTitle", this));
	auto *legend = label(QStringLiteral("Meters: dBFS after the fader · Faders: gain in dB · Routes 1–6: tracks"),
			     "Hint", this);
	titleRow->addWidget(legend, 1, Qt::AlignBottom);
	root->addLayout(titleRow);

	auto *devices = new QFrame(this);
	devices->setObjectName(QStringLiteral("Toolbar"));
	auto *devLay = new QHBoxLayout(devices);
	devLay->setContentsMargins(12, 8, 12, 8);
	devLay->setSpacing(10);
	auto devicePicker = [&](const QString &title, QComboBox **combo, QLabel **state, const QString &accessible) {
		auto *col = new QVBoxLayout;
		col->setSpacing(2);
		auto *top = new QHBoxLayout;
		top->setSpacing(6);
		top->addWidget(label(title, "PanelTitle", devices));
		*state = chip(QString(), QString(), devices);
		top->addWidget(*state);
		top->addStretch(1);
		col->addLayout(top);
		*combo = new QComboBox(devices);
		(*combo)->setAccessibleName(accessible);
		(*combo)->setMinimumWidth(180);
		(*combo)->setMaximumWidth(360);
		(*combo)->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
		col->addWidget(*combo);
		devLay->addLayout(col, 1);
	};
	devicePicker(QStringLiteral("Desktop audio"), &m_desktop, &m_desktopState, QStringLiteral("Desktop audio device"));
	devicePicker(QStringLiteral("Mic / Aux"), &m_mic, &m_micState, QStringLiteral("Microphone device"));
	auto *monCol = new QVBoxLayout;
	monCol->setSpacing(2);
	auto *monTop = new QHBoxLayout;
	monTop->setSpacing(6);
	monTop->addWidget(label(QStringLiteral("Monitoring device"), "PanelTitle", devices));
	m_risk = chip(QString(), QString(), devices);
	monTop->addWidget(m_risk);
	monTop->addStretch(1);
	monCol->addLayout(monTop);
	m_monitor = new QComboBox(devices);
	m_monitor->setAccessibleName(QStringLiteral("Monitoring device"));
	m_monitor->setMinimumWidth(180);
	m_monitor->setMaximumWidth(360);
	m_monitor->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	m_monitor->setToolTip(QStringLiteral("Where monitored sources play. Desktop and application captures are never "
					     "monitored, because that would feed the sound back into the capture."));
	monCol->addWidget(m_monitor);
	devLay->addLayout(monCol, 1);
	root->addWidget(devices);

	// --- Console + channel inspector over the track matrix -------------------------
	m_vsplit = new QSplitter(Qt::Vertical, this);
	m_vsplit->setChildrenCollapsible(false);
	auto *hsplit = new QSplitter(Qt::Horizontal, m_vsplit);
	hsplit->setChildrenCollapsible(false);

	QVBoxLayout *consoleLay = nullptr;
	auto *console = section(hsplit, QString(), &consoleLay);
	consoleLay->setContentsMargins(10, 10, 10, 10);
	auto *consoleTitle = new QHBoxLayout;
	consoleTitle->addWidget(label(QStringLiteral("Console"), "PanelTitle", console));
	consoleTitle->addStretch(1);
	consoleTitle->addWidget(label(QStringLiteral("Global devices first, then the sources of the current scene"),
				      "Hint", console));
	consoleLay->addLayout(consoleTitle);
	auto *stripScroll = new QScrollArea(console);
	m_stripScroll = stripScroll;
	stripScroll->setWidgetResizable(true);
	stripScroll->setFrameShape(QFrame::NoFrame);
	// Strips scroll sideways. Upright only on a window too short for a whole
	// strip (balanceSplit avoids it where it can): with the bar off, the
	// route buttons at the bottom were cut off and out of reach.
	stripScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
	m_stripHost = new QWidget(stripScroll);
	m_stripLay = new QHBoxLayout(m_stripHost);
	m_stripLay->setContentsMargins(0, 0, 0, 4);
	m_stripLay->setSpacing(8);
	m_consoleEmpty = label(QStringLiteral("No audio sources yet. Pick a desktop or microphone device above, or add an "
					      "audio source to the current scene."),
			       "Muted", m_stripHost);
	m_consoleEmpty->setWordWrap(true);
	m_stripLay->addWidget(m_consoleEmpty);
	m_stripLay->addStretch(1);
	stripScroll->setWidget(m_stripHost);
	consoleLay->addWidget(stripScroll, 1);
	hsplit->addWidget(console);

	// Channel inspector.
	QVBoxLayout *inspLay = nullptr;
	auto *insp = section(hsplit, QString(), &inspLay);
	insp->setMinimumWidth(360);
	m_inspectorStack = new QStackedWidget(insp);
	auto *inspEmpty = label(QStringLiteral("Select a channel strip to see its levels, routing and filter chain."),
				"Muted", m_inspectorStack);
	inspEmpty->setWordWrap(true);
	inspEmpty->setAlignment(Qt::AlignTop | Qt::AlignLeft);
	m_inspectorStack->addWidget(inspEmpty);
	auto *inspScroll = new QScrollArea(m_inspectorStack);
	inspScroll->setWidgetResizable(true);
	inspScroll->setFrameShape(QFrame::NoFrame);
	inspScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	auto *inspBody = new QWidget(inspScroll);
	auto *ib = new QVBoxLayout(inspBody);
	ib->setContentsMargins(0, 0, 6, 0);
	ib->setSpacing(10);
	m_selName = elidedLabel(QString(), inspBody);
	m_selName->setObjectName(QStringLiteral("SectionTitle"));
	m_selMeta = label(QString(), "Hint", inspBody);
	m_selMeta->setWordWrap(true);
	ib->addWidget(m_selName);
	ib->addWidget(m_selMeta);

	auto *levels = new QFrame(inspBody);
	levels->setObjectName(QStringLiteral("Elevated"));
	auto *lg = new QGridLayout(levels);
	lg->setContentsMargins(10, 8, 10, 8);
	lg->setHorizontalSpacing(12);
	lg->setVerticalSpacing(4);
	auto readout = [&](int row, const QString &title, const QString &tip) {
		auto *t = label(title, "Hint", levels);
		t->setToolTip(tip);
		lg->addWidget(t, row, 0);
		auto *v = label(QStringLiteral("—"), "Readout", levels);
		v->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
		v->setToolTip(tip);
		lg->addWidget(v, row, 1);
		return v;
	};
	m_inputPeak = readout(0, QStringLiteral("Input peak (before fader)"),
			      QStringLiteral("What the source delivers, before its gain. Use it to set the device or "
					     "app level."));
	m_gain = readout(1, QStringLiteral("Fader gain"), QStringLiteral("Gain applied by the fader, in dB. 0 dB leaves "
									 "the level unchanged."));
	m_outPeak = readout(2, QStringLiteral("Peak (after fader)"), QStringLiteral("Highest sample after the fader, in dBFS"));
	m_outAvg = readout(3, QStringLiteral("Average (after fader)"),
			   QStringLiteral("RMS level after the fader, in dBFS; what the bright meter bar shows"));
	m_clip = label(QString(), "Hint", levels);
	m_clip->setWordWrap(true);
	lg->addWidget(m_clip, 4, 0, 1, 2);
	lg->setColumnStretch(1, 1);
	ib->addWidget(levels);

	ib->addWidget(label(QStringLiteral("Routing"), "PanelTitle", inspBody));
	auto *routes = new QGridLayout;
	routes->setHorizontalSpacing(12);
	routes->setVerticalSpacing(4);
	for (int t = 0; t < 6; ++t) {
		auto *box = new QCheckBox(inspBody);
		m_selRoutes.append(box);
		routes->addWidget(box, t / 2, t % 2);
		connect(box, &QCheckBox::toggled, this, [this, t](bool on) {
			if (m_updating || m_selected.isEmpty())
				return;
			for (const AudioChannelInfo &cur : m_studio->engine()->audioChannels())
				if (cur.sourceUuid == m_selected)
					m_studio->engine()->setMixers(m_selected, on ? (cur.mixers | (1u << t))
										     : (cur.mixers & ~(1u << t)));
		});
	}
	ib->addLayout(routes);

	// Timing and channels: libobs' per-source sync offset, mono downmix and
	// balance, saved with the collection.
	ib->addWidget(label(QStringLiteral("Timing and channels"), "PanelTitle", inspBody));
	auto *tc = new QGridLayout;
	tc->setHorizontalSpacing(12);
	tc->setVerticalSpacing(6);
	auto *syncLabel = label(QStringLiteral("Sync offset"), "Hint", inspBody);
	m_syncOffset = new QSpinBox(inspBody);
	m_syncOffset->setObjectName(QStringLiteral("AudioSyncOffset"));
	m_syncOffset->setRange(engine::kSyncOffsetMinMs, engine::kSyncOffsetMaxMs);
	m_syncOffset->setSingleStep(10);
	m_syncOffset->setSuffix(QStringLiteral(" ms"));
	m_syncOffset->setKeyboardTracking(false); // applied on Enter, arrows or leaving the field
	m_syncOffset->setAccelerated(true);
	const QString syncTip = QStringLiteral("Delays this source's sound to line it up with video (positive), or plays "
					       "it earlier (negative, at most 950 ms). Affects the stream, recordings and "
					       "monitoring.");
	m_syncOffset->setToolTip(syncTip);
	syncLabel->setToolTip(syncTip);
	syncLabel->setBuddy(m_syncOffset);
	tc->addWidget(syncLabel, 0, 0);
	tc->addWidget(m_syncOffset, 0, 1, 1, 2);
	connect(m_syncOffset, &QSpinBox::valueChanged, this, [this](int ms) {
		if (!m_updating && !m_selected.isEmpty())
			m_studio->engine()->setSyncOffsetMs(m_selected, ms);
	});
	m_mono = new QCheckBox(QStringLiteral("Mono (mix left and right into both)"), inspBody);
	m_mono->setObjectName(QStringLiteral("AudioMono"));
	m_mono->setToolTip(QStringLiteral("Downmixes this source to mono before it is mixed, for a microphone or a "
					  "device that only fills one side."));
	tc->addWidget(m_mono, 1, 0, 1, 3);
	connect(m_mono, &QCheckBox::toggled, this, [this](bool on) {
		if (!m_updating && !m_selected.isEmpty()) {
			m_studio->engine()->setForceMono(m_selected, on);
			// Balance does not act on mono. The inspector follows the source at
			// once: with the strip's cached state it would tick Mono off again and
			// leave Balance enabled until the queued change signal arrived.
			reloadSelected();
		}
	});
	auto *balLabel = label(QStringLiteral("Balance"), "Hint", inspBody);
	m_balance = new QSlider(Qt::Horizontal, inspBody);
	m_balance->setObjectName(QStringLiteral("AudioBalance"));
	m_balance->setRange(0, 100);
	m_balance->setPageStep(10);
	m_balance->setTickPosition(QSlider::TicksBelow);
	m_balance->setTickInterval(50);
	balLabel->setBuddy(m_balance);
	m_balanceValue = label(QString(), "Readout", inspBody);
	m_balanceValue->setMinimumWidth(m_balanceValue->fontMetrics().horizontalAdvance(QStringLiteral("Centre")) + 4);
	m_balanceValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	m_balanceCentre = button(QStringLiteral("Centre"), QStringLiteral("ghost"), inspBody);
	m_balanceCentre->setToolTip(QStringLiteral("Return the balance to the centre"));
	tc->addWidget(balLabel, 2, 0);
	tc->addWidget(m_balance, 2, 1);
	tc->addWidget(m_balanceValue, 2, 2);
	tc->addWidget(m_balanceCentre, 3, 2, Qt::AlignRight);
	m_balanceHint = label(QString(), "Hint", inspBody);
	m_balanceHint->setWordWrap(true);
	tc->addWidget(m_balanceHint, 3, 0, 1, 2);
	tc->setColumnStretch(1, 1);
	ib->addLayout(tc);
	auto showBalance = [this](int v) {
		m_balanceValue->setText(v == 50  ? QStringLiteral("Centre")
					: v < 50 ? QStringLiteral("L %1").arg((50 - v) * 2)
						 : QStringLiteral("R %1").arg((v - 50) * 2));
		m_balance->setAccessibleDescription(m_balanceValue->text());
		m_balanceCentre->setEnabled(m_balance->isEnabled() && v != 50);
	};
	connect(m_balance, &QSlider::valueChanged, this, [this, showBalance](int v) {
		showBalance(v);
		if (!m_updating && !m_selected.isEmpty())
			m_studio->engine()->setBalance(m_selected, float(v) / 100.0f);
	});
	connect(m_balanceCentre, &QPushButton::clicked, this, [this]() { m_balance->setValue(50); });

	m_preserved = label(QString(), "Hint", inspBody);
	m_preserved->setWordWrap(true);
	setTone(m_preserved, QStringLiteral("warn"));
	ib->addWidget(m_preserved);
	m_filterChain = new FilterChainWidget(studio, true, inspBody);
	ib->addWidget(m_filterChain);
	ib->addStretch(1);
	inspScroll->setWidget(inspBody);
	m_inspectorStack->addWidget(inspScroll);
	inspLay->addWidget(m_inspectorStack, 1);
	// The inspector never scrolls sideways, so it is at least as wide as its
	// widest row (the filter toolbar, the level readouts) at this scale, plus
	// room for its vertical scroll bar.
	inspBody->ensurePolished();
	{
		const QMargins m = inspLay->contentsMargins();
		const int need = inspBody->minimumSizeHint().width() + inspScroll->verticalScrollBar()->sizeHint().width() +
				 m.left() + m.right() + insp->contentsMargins().left() + insp->contentsMargins().right() + 2;
		insp->setMinimumWidth(std::max(360, need));
	}
	hsplit->addWidget(insp);
	hsplit->setStretchFactor(0, 1);
	hsplit->setStretchFactor(1, 0);
	hsplit->setSizes({900, 420});
	m_vsplit->addWidget(hsplit);

	// Track matrix.
	QVBoxLayout *trackLay = nullptr;
	auto *trackCard = section(m_vsplit, QString(), &trackLay);
	m_trackCard = trackCard;
	auto *trackTitle = new QHBoxLayout;
	trackTitle->addWidget(label(QStringLiteral("Track matrix"), "PanelTitle", trackCard));
	trackTitle->addStretch(1);
	m_recordTracks = label(QString(), "Hint", trackCard);
	trackTitle->addWidget(m_recordTracks);
	trackLay->addLayout(trackTitle);
	auto *trackScroll = new QScrollArea(trackCard);
	trackScroll->setWidgetResizable(true);
	trackScroll->setFrameShape(QFrame::NoFrame);
	m_trackHost = new QWidget(trackScroll);
	m_trackGrid = new QGridLayout(m_trackHost);
	m_trackGrid->setContentsMargins(0, 0, 6, 0);
	m_trackGrid->setHorizontalSpacing(10);
	m_trackGrid->setVerticalSpacing(4);
	trackScroll->setWidget(m_trackHost);
	trackLay->addWidget(trackScroll, 1);
	auto *trackHint = label(QStringLiteral("Click a track name to rename it. Which tracks feed the stream, the Twitch "
					       "VOD track and recordings is set in Settings › Stream and Output. Keeping "
					       "music off the VOD track does not grant any right to stream the music."),
				"Hint", trackCard);
	trackHint->setWordWrap(true);
	trackLay->addWidget(trackHint);
	m_vsplit->addWidget(trackCard);
	m_vsplit->setStretchFactor(0, 3);
	m_vsplit->setStretchFactor(1, 1);
	m_vsplit->setSizes({520, 300});
	connect(m_vsplit, &QSplitter::splitterMoved, this, [this]() { m_splitByUser = true; });
	root->addWidget(m_vsplit, 1);

	// --- Behaviour ---------------------------------------------------------------
	auto deviceChanged = [this](QComboBox *combo, const QString &role) {
		if (m_updating)
			return;
		QString error;
		// Only the chosen role changes; picking a device never enables the
		// other capture.
		if (!m_studio->engine()->setGlobalAudioDevice(role, combo->currentData().toString(), &error)) {
			showError(this, QStringLiteral("Audio device not changed"), error);
			refreshDevices();
		}
		m_studio->markDirty();
	};
	connect(m_desktop, &QComboBox::currentIndexChanged, this,
		[this, deviceChanged]() { deviceChanged(m_desktop, QStringLiteral("desktop")); });
	connect(m_mic, &QComboBox::currentIndexChanged, this,
		[this, deviceChanged]() { deviceChanged(m_mic, QStringLiteral("mic")); });
	connect(m_monitor, &QComboBox::currentIndexChanged, this, [this]() {
		if (m_updating)
			return;
		ProfileConfig p = m_studio->settings().profile();
		p.audio.monitoringDeviceId = m_monitor->currentData().toString();
		p.audio.monitoringDeviceName = m_monitor->currentText();
		QString error;
		if (!m_studio->engine()->applyMonitoringDevice(p.audio, &error)) {
			showError(this, QStringLiteral("Monitoring device not changed"), error);
			refreshDevices();
			return;
		}
		m_studio->updateProfile(p);
		refreshRisk();
	});

	m_poll.setInterval(50); // 20 Hz meters; each strip repaints only its meter
	m_poll.setTimerType(Qt::CoarseTimer);
	connect(&m_poll, &QTimer::timeout, this, &AudioPage::pollLevels);

	BroadcastEngine *engine = studio->engine();
	connect(engine, &BroadcastEngine::audioChannelsChanged, this, [this]() {
		refreshDevices();
		rebuildConsole();
		refreshTracks();
	});
	connect(engine, &BroadcastEngine::audioStateChanged, this, [this](const QString &uuid) {
		for (const AudioChannelInfo &c : m_studio->engine()->audioChannels())
			if (ConsoleStrip *s = m_strips.value(c.sourceUuid); s && (uuid.isEmpty() || uuid == c.sourceUuid))
				s->updateState(c);
		syncTrackStates();
		refreshRisk();
		refreshInspector();
	});
	connect(engine, &BroadcastEngine::currentSceneChanged, this, [this]() {
		rebuildConsole();
		refreshTracks();
	});
	connect(studio, &Studio::profileChanged, this, [this]() {
		refreshTracks();
		refreshInspector();
	});
	refreshDevices();
	rebuildConsole();
	refreshTracks();
}

void AudioPage::setLowImpact(bool on)
{
	m_poll.setInterval(on ? 100 : 50);
}

void AudioPage::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	m_poll.start();
	balanceSplit();
}

void AudioPage::resizeEvent(QResizeEvent *event)
{
	QWidget::resizeEvent(event); // the layouts below are already at the new size
	balanceSplit();
}

void AudioPage::balanceSplit()
{
	if (m_splitByUser || m_vsplit->count() != 2 || !isVisible())
		return;
	const QList<int> sizes = m_vsplit->sizes();
	const int total = sizes.value(0) + sizes.value(1);
	QWidget *top = m_vsplit->widget(0);
	if (total <= 0 || top->height() <= 0)
		return;
	// The console's own rows (title, margins, a sideways bar when strips
	// overflow) plus the tallest strip at its minimum.
	const int above = m_stripScroll->mapTo(top, QPoint(0, 0)).y();
	const int below = top->height() - above - m_stripScroll->height();
	QScrollBar *across = m_stripScroll->horizontalScrollBar();
	const int need = above + below + 2 * m_stripScroll->frameWidth() + m_stripHost->minimumSizeHint().height() +
			 (across->isVisible() ? across->height() : 0);
	const int trackMin = m_trackCard->minimumSizeHint().height();
	const int console = std::clamp(std::max(need, total * 5 / 8), 0, std::max(0, total - trackMin));
	if (std::abs(console - sizes.value(0)) > 1)
		m_vsplit->setSizes({console, total - console});
}

void AudioPage::hideEvent(QHideEvent *event)
{
	QWidget::hideEvent(event);
	m_poll.stop(); // meters are not polled while the page is hidden; audio keeps running
}

QStringList AudioPage::trackNames() const
{
	QStringList out;
	for (int t = 0; t < 6; ++t)
		out << trackName(t);
	return out;
}

QString AudioPage::trackName(int t) const
{
	const QJsonArray names = m_studio->settings().mixerPrefs.value(QStringLiteral("trackNames")).toArray();
	const QString custom = names.at(t).toString().trimmed();
	return custom.isEmpty() ? QLatin1String(kTrackPlan[t].purpose) : custom;
}

QString AudioPage::trackUse(int t) const
{
	const ProfileConfig &prof = m_studio->settings().profile();
	QStringList uses;
	if (prof.stream.liveTrack == t)
		uses << QStringLiteral("Live");
	if (prof.stream.vodTrack && prof.stream.vodTrackIndex == t)
		uses << QStringLiteral("VOD");
	if (prof.recording.tracks & (1u << t))
		uses << QStringLiteral("Rec");
	return uses.join(QStringLiteral(" + "));
}

void AudioPage::renameTrack(int t)
{
	const QString name = askText(this, QStringLiteral("Track %1 name").arg(t + 1),
				     QStringLiteral("A short name for what track %1 carries. Leave empty for the "
						    "suggested name (%2).")
					     .arg(t + 1)
					     .arg(QLatin1String(kTrackPlan[t].purpose)),
				     trackName(t));
	if (name.isNull())
		return;
	QJsonArray names = m_studio->settings().mixerPrefs.value(QStringLiteral("trackNames")).toArray();
	while (names.size() < 6)
		names.append(QString());
	names[t] = name.trimmed().left(24);
	m_studio->settings().mixerPrefs.insert(QStringLiteral("trackNames"), names);
	m_studio->saveSettings();
	refreshTracks();
	refreshInspector();
}

void AudioPage::refreshDevices()
{
	m_updating = true;
	BroadcastEngine *engine = m_studio->engine();
	auto fill = [](QComboBox *combo, QLabel *state, const QVector<DeviceInfo> &devices, const QString &current) {
		combo->clear();
		combo->addItem(QStringLiteral("Off (no capture)"), QStringLiteral("disabled"));
		for (const DeviceInfo &d : devices)
			combo->addItem(d.name, d.id);
		const bool off = current.isEmpty() || current == QLatin1String("disabled");
		int idx = combo->findData(off ? QStringLiteral("disabled") : current);
		if (idx < 0 && !off) {
			combo->addItem(QStringLiteral("Unavailable device (%1)").arg(current), current);
			idx = combo->count() - 1;
		}
		combo->setCurrentIndex(std::max(0, idx));
		state->setText(off ? QStringLiteral("Off") : QStringLiteral("Active"));
		setTone(state, off ? QString() : QStringLiteral("live"));
		state->setToolTip(off ? QStringLiteral("Not captured. Nothing is recorded or streamed from this device.")
				      : QStringLiteral("Captured into every scene, recording and stream"));
	};
	fill(m_desktop, m_desktopState, engine->audioDevices(false), engine->globalAudioDevice(QStringLiteral("desktop")));
	fill(m_mic, m_micState, engine->audioDevices(true), engine->globalAudioDevice(QStringLiteral("mic")));

	m_monitor->clear();
	for (const DeviceInfo &d : engine->monitoringDevices())
		m_monitor->addItem(d.name, d.id);
	const int idx = m_monitor->findData(m_studio->settings().profile().audio.monitoringDeviceId);
	m_monitor->setCurrentIndex(std::max(0, idx));
	m_updating = false;
	refreshRisk();
}

void AudioPage::refreshRisk()
{
	const QString risk = m_studio->engine()->monitoringFeedbackRisk();
	m_risk->setText(risk.isEmpty() ? QStringLiteral("No feedback risk") : QStringLiteral("Feedback risk"));
	setTone(m_risk, risk.isEmpty() ? QStringLiteral("live") : QStringLiteral("warn"));
	m_risk->setToolTip(risk.isEmpty() ? QStringLiteral("No monitored source plays into a device that is captured.")
					  : risk);
}

void AudioPage::rebuildConsole()
{
	const QVector<AudioChannelInfo> channels = m_studio->engine()->audioChannels();
	QHash<QString, ConsoleStrip *> keep;
	// Remove strips of sources that left the console.
	for (auto it = m_strips.begin(); it != m_strips.end(); ++it) {
		bool present = false;
		for (const AudioChannelInfo &c : channels)
			present = present || c.sourceUuid == it.key();
		if (!present) {
			it.value()->hide();
			it.value()->deleteLater();
		}
	}
	// Rebuild order: take everything out, re-add in the engine's order.
	while (m_stripLay->count() > 0) {
		QLayoutItem *item = m_stripLay->takeAt(0);
		delete item;
	}
	const QStringList names = trackNames();
	for (const AudioChannelInfo &c : channels) {
		ConsoleStrip *s = m_strips.value(c.sourceUuid);
		if (!s) {
			s = new ConsoleStrip(m_studio, c, m_stripHost);
			connect(s, &ConsoleStrip::selected, this, &AudioPage::selectSource);
		} else {
			s->updateState(c);
		}
		s->setTrackNames(names);
		keep.insert(c.sourceUuid, s);
		m_stripLay->addWidget(s);
	}
	m_strips = keep;
	m_stripLay->addWidget(m_consoleEmpty);
	m_consoleEmpty->setVisible(channels.isEmpty());
	m_stripLay->addStretch(1);
	if (!m_strips.contains(m_selected))
		m_selected = channels.isEmpty() ? QString() : channels.first().sourceUuid;
	for (auto it = m_strips.begin(); it != m_strips.end(); ++it)
		it.value()->setSelected(it.key() == m_selected);
	m_filterChain->setSource(QString(), QString()); // force a reload for the selection below
	refreshInspector();
}

void AudioPage::selectSource(const QString &uuid)
{
	if (!m_strips.contains(uuid))
		return;
	const bool changed = uuid != m_selected;
	m_selected = uuid;
	for (auto it = m_strips.begin(); it != m_strips.end(); ++it)
		it.value()->setSelected(it.key() == m_selected);
	if (changed)
		refreshInspector();
}

void AudioPage::reloadSelected()
{
	if (ConsoleStrip *s = m_strips.value(m_selected))
		for (const AudioChannelInfo &c : m_studio->engine()->audioChannels())
			if (c.sourceUuid == m_selected) {
				s->updateState(c);
				break;
			}
	refreshInspector();
}

void AudioPage::refreshInspector()
{
	ConsoleStrip *s = m_strips.value(m_selected);
	if (!s) {
		m_inspectorStack->setCurrentIndex(0);
		return;
	}
	m_inspectorStack->setCurrentIndex(1);
	m_selChannels = -1; // the next meter poll checks the layout once more
	const AudioChannelInfo &c = s->info();
	setElidedText(m_selName, c.name);
	m_selName->setToolTip(c.name);
	QStringList meta;
	meta << (c.global ? QStringLiteral("Global device, in every scene") : QStringLiteral("Source in the current scene"));
	if (c.muted)
		meta << QStringLiteral("muted");
	if (c.monitoring)
		meta << QStringLiteral("monitored");
	m_selMeta->setText(meta.join(QStringLiteral(" · ")));
	m_gain->setText(std::isfinite(c.volumeDb) && c.volumeDb > -100.0f
				? QStringLiteral("%1 dB").arg(double(c.volumeDb), 0, 'f', 1).replace(QLatin1Char('-'), QChar(0x2212))
				: QStringLiteral("−∞ dB"));
	m_updating = true;
	for (int t = 0; t < m_selRoutes.size(); ++t) {
		const QString use = trackUse(t);
		m_selRoutes[t]->setText(use.isEmpty() ? QStringLiteral("%1 · %2").arg(t + 1).arg(trackName(t))
						      : QStringLiteral("%1 · %2 (%3)").arg(t + 1).arg(trackName(t), use));
		m_selRoutes[t]->setChecked(c.mixers & (1u << t));
		m_selRoutes[t]->setAccessibleName(QStringLiteral("%1 on track %2").arg(c.name, QString::number(t + 1)));
	}
	m_syncOffset->setValue(c.syncOffsetMs);
	m_syncOffset->setAccessibleName(QStringLiteral("%1 sync offset").arg(c.name));
	m_mono->setChecked(c.forceMono);
	m_mono->setAccessibleName(QStringLiteral("%1 mono").arg(c.name));
	// libobs balances stereo input only, and not once it is downmixed.
	const bool balances = c.stereoInput && !c.forceMono;
	m_balance->setEnabled(balances);
	m_balance->setAccessibleName(QStringLiteral("%1 balance").arg(c.name));
	m_balance->setValue(qRound(std::clamp(double(c.balance), 0.0, 1.0) * 100.0));
	m_balanceValue->setText(m_balance->value() == 50 ? QStringLiteral("Centre")
				: m_balance->value() < 50 ? QStringLiteral("L %1").arg((50 - m_balance->value()) * 2)
							  : QStringLiteral("R %1").arg((m_balance->value() - 50) * 2));
	m_balanceCentre->setEnabled(balances && m_balance->value() != 50);
	m_balanceHint->setText(balances ? QString()
				 : c.forceMono ? QStringLiteral("Balance does not apply while the source is mono.")
					       : QStringLiteral("Balance applies to stereo sound; this source delivers mono "
								"or has not played yet."));
	m_balanceHint->setVisible(!balances);
	m_updating = false;
	int unavailable = 0;
	for (const FilterInfo &f : m_studio->engine()->filters(c.sourceUuid))
		unavailable += f.typeName.isEmpty() ? 1 : 0;
	m_preserved->setVisible(unavailable > 0);
	m_preserved->setText(QStringLiteral("%1 imported filter(s) use an effect this build does not have. They are kept "
					    "unchanged and saved with the collection, but do not process audio here.")
				     .arg(unavailable));
	if (m_filterChain->source() != c.sourceUuid)
		m_filterChain->setSource(c.sourceUuid, c.name);
}

void AudioPage::pollLevels()
{
	if (!isVisible())
		return;
	for (ConsoleStrip *s : std::as_const(m_strips))
		s->poll();
	// The numeric readouts change a few times a second.
	if (++m_pollCount % 5 != 0)
		return;
	ConsoleStrip *s = m_strips.value(m_selected);
	if (!s)
		return;
	const AudioLevels &l = s->levels();
	// A media source's speaker layout is known only once it has decoded audio, and libobs
	// sends no signal for it. Its meter's channel count changes when it does, so the
	// layout is read again then; until now Balance stayed disabled with "has not played
	// yet" on a stereo file that was playing.
	if (l.channels != m_selChannels) {
		m_selChannels = l.channels;
		for (const AudioChannelInfo &c : m_studio->engine()->audioChannels())
			if (c.sourceUuid == m_selected && c.stereoInput != s->info().stereoInput) {
				reloadSelected();
				return;
			}
	}
	m_inputPeak->setText(dbfs(std::max(l.inputPeakDb[0], l.inputPeakDb[1])));
	m_outPeak->setText(dbfs(s->heldPeakDb()));
	m_outAvg->setText(dbfs(std::max(l.magnitudeDb[0], l.magnitudeDb[1])));
	const bool clip = s->clipLatched();
	m_clip->setText(clip ? QStringLiteral("Clipped: the signal reached 0 dBFS. Lower the gain or the source level; "
					      "click the meter to clear.")
			     : QStringLiteral("No clipping since the meter was last cleared."));
	setTone(m_clip, clip ? QStringLiteral("error") : QString());
	setTone(m_outPeak, clip ? QStringLiteral("error") : QString());
}

void AudioPage::syncTrackStates()
{
	for (const AudioChannelInfo &c : m_studio->engine()->audioChannels()) {
		const QVector<QPushButton *> boxes = m_trackBoxes.value(c.sourceUuid);
		for (int t = 0; t < boxes.size(); ++t) {
			const QSignalBlocker block(boxes[t]);
			const bool on = c.mixers & (1u << t);
			boxes[t]->setChecked(on);
			// The toggled handler that sets the text is blocked here (UIC-4).
			boxes[t]->setText(on ? QStringLiteral("On") : QStringLiteral("—"));
		}
	}
}

void AudioPage::refreshTracks()
{
	m_trackBoxes.clear();
	while (QLayoutItem *item = m_trackGrid->takeAt(0)) {
		if (QWidget *w = item->widget()) {
			w->hide();
			w->deleteLater();
		}
		delete item;
	}
	m_trackGrid->addWidget(label(QStringLiteral("Source"), "Hint", m_trackHost), 0, 0);
	for (int t = 0; t < 6; ++t) {
		auto *head = new QPushButton(QStringLiteral("%1 · %2").arg(t + 1).arg(trackName(t)), m_trackHost);
		head->setProperty("variant", QStringLiteral("ghost"));
		head->setToolTip(QStringLiteral("Track %1 — %2. Click to rename.").arg(t + 1).arg(QLatin1String(kTrackPlan[t].detail)));
		head->setAccessibleName(QStringLiteral("Track %1, %2. Rename").arg(t + 1).arg(trackName(t)));
		connect(head, &QPushButton::clicked, this, [this, t]() { renameTrack(t); });
		m_trackGrid->addWidget(head, 0, t + 1, Qt::AlignHCenter);
		const QString use = trackUse(t);
		auto *useChip = chip(use.isEmpty() ? QStringLiteral("Not used") : use,
				     use.isEmpty() ? QString() : QStringLiteral("accent"), m_trackHost);
		useChip->setToolTip(QStringLiteral("Where track %1 goes: Live = stream mix, VOD = Twitch VOD track, Rec = "
						   "recordings (Settings › Stream and Output)")
					    .arg(t + 1));
		m_trackGrid->addWidget(useChip, 1, t + 1, Qt::AlignHCenter | Qt::AlignTop);
	}
	const QVector<AudioChannelInfo> channels = m_studio->engine()->audioChannels();
	int r = 2;
	for (const AudioChannelInfo &c : channels) {
		auto *name = elidedLabel(c.name, m_trackHost);
		name->setToolTip(c.name);
		name->setMinimumWidth(120);
		m_trackGrid->addWidget(name, r, 0);
		QVector<QPushButton *> &boxes = m_trackBoxes[c.sourceUuid];
		for (int t = 0; t < 6; ++t) {
			auto *box = new QPushButton(m_trackHost);
			box->setProperty("toggle", true);
			box->setCheckable(true);
			box->setFixedWidth(56);
			boxes.append(box);
			box->setChecked(c.mixers & (1u << t));
			box->setText(box->isChecked() ? QStringLiteral("On") : QStringLiteral("—"));
			box->setAccessibleName(QStringLiteral("%1 on track %2 (%3)").arg(c.name, QString::number(t + 1), trackName(t)));
			const QString uuid = c.sourceUuid;
			connect(box, &QPushButton::toggled, this, [this, box, uuid, t](bool on) {
				box->setText(on ? QStringLiteral("On") : QStringLiteral("—"));
				for (const AudioChannelInfo &cur : m_studio->engine()->audioChannels()) {
					if (cur.sourceUuid != uuid)
						continue;
					const uint32_t mixers = on ? (cur.mixers | (1u << t)) : (cur.mixers & ~(1u << t));
					m_studio->engine()->setMixers(uuid, mixers);
				}
			});
			m_trackGrid->addWidget(box, r, t + 1, Qt::AlignHCenter);
		}
		++r;
	}
	if (channels.isEmpty())
		m_trackGrid->addWidget(label(QStringLiteral("No audio sources yet."), "Muted", m_trackHost), r, 0, 1, 7);
	m_trackGrid->setColumnStretch(0, 2);
	for (int t = 1; t <= 6; ++t)
		m_trackGrid->setColumnStretch(t, 1);
	m_trackGrid->setRowStretch(r + 1, 1);

	const uint32_t tracks = m_studio->settings().profile().recording.tracks;
	QStringList recorded;
	for (int t = 0; t < 6; ++t)
		if (tracks & (1u << t))
			recorded << QString::number(t + 1);
	m_recordTracks->setText(QStringLiteral("Recordings write track(s) %1").arg(recorded.join(QStringLiteral(", "))));
	const QStringList names = trackNames();
	for (ConsoleStrip *s : std::as_const(m_strips))
		s->setTrackNames(names);
}

} // namespace spindle::ui

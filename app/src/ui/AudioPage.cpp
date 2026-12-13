// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/AudioPage.hpp"

#include "app/Studio.hpp"
#include "ui/FilterChain.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace spindle::ui {

using namespace engine;

namespace {

struct TrackPlan {
	const char *name;
	const char *purpose;
	const char *detail;
};

// Suggested routing for the studio setup. Track 1 feeds the live stream,
// track 2 the Twitch VOD track and track 3 local recordings; tracks 4-6 are
// stems for editing. The names can be changed (double-click a header); the
// checkboxes are the engine's real mixer flags.
const TrackPlan kTrackPlan[6] = {
	{"Track 1", "Live", "Everything the live audience hears"},
	{"Track 2", "Twitch VOD", "The live mix without licensed music, sent as the Twitch VOD track"},
	{"Track 3", "Recording", "The mix for local recordings"},
	{"Track 4", "Mic", "Microphone only, for editing"},
	{"Track 5", "Game", "Game and desktop audio only"},
	{"Track 6", "Music", "Music only"},
};

QFrame *card(QWidget *parent, const QString &title, QVBoxLayout **body)
{
	auto *c = panel(parent, "Card");
	auto *lay = new QVBoxLayout(c);
	lay->setContentsMargins(16, 14, 16, 14);
	lay->setSpacing(10);
	lay->addWidget(label(title, "SectionTitle", c));
	*body = lay;
	return c;
}

} // namespace

AudioPage::AudioPage(Studio *studio, QWidget *parent) : QScrollArea(parent), m_studio(studio)
{
	setWidgetResizable(true);
	setFrameShape(QFrame::NoFrame);
	auto *content = new QWidget(this);
	auto *lay = new QVBoxLayout(content);
	lay->setContentsMargins(28, 24, 28, 24);
	lay->setSpacing(16);
	lay->addWidget(label(QStringLiteral("Audio"), "PageTitle", content));

	auto *row = new QHBoxLayout;
	row->setSpacing(14);

	QVBoxLayout *devLay = nullptr;
	auto *devCard = card(content, QStringLiteral("Global devices"), &devLay);
	auto *devHint = label(QStringLiteral("Off by default. When enabled, the device is captured into every scene and "
					     "every recording. Microphone filters you use in OBS Studio are not copied; "
					     "add them to the device in a later stage or via imported collections."),
			      "Muted", devCard);
	devHint->setWordWrap(true);
	devLay->addWidget(devHint);
	auto *form = new QFormLayout;
	form->setSpacing(8);
	m_desktop = new QComboBox(devCard);
	m_desktop->setAccessibleName(QStringLiteral("Desktop audio device"));
	m_mic = new QComboBox(devCard);
	m_mic->setAccessibleName(QStringLiteral("Microphone device"));
	form->addRow(label(QStringLiteral("Desktop audio"), "Muted", devCard), m_desktop);
	form->addRow(label(QStringLiteral("Mic / Aux"), "Muted", devCard), m_mic);
	devLay->addLayout(form);
	devLay->addStretch(1);
	row->addWidget(devCard, 1);

	QVBoxLayout *monLay = nullptr;
	auto *monCard = card(content, QStringLiteral("Monitoring"), &monLay);
	auto *monHint = label(QStringLiteral("Monitoring plays a source to the device below so you can hear it. It is "
					     "never enabled for desktop or application audio captures, because that "
					     "would feed the sound back into the capture."),
			      "Muted", monCard);
	monHint->setWordWrap(true);
	monLay->addWidget(monHint);
	auto *monForm = new QFormLayout;
	m_monitor = new QComboBox(monCard);
	m_monitor->setAccessibleName(QStringLiteral("Monitoring device"));
	monForm->addRow(label(QStringLiteral("Device"), "Muted", monCard), m_monitor);
	monLay->addLayout(monForm);
	m_risk = label(QString(), "Hint", monCard);
	m_risk->setWordWrap(true);
	monLay->addWidget(m_risk);
	monLay->addStretch(1);
	row->addWidget(monCard, 1);
	lay->addLayout(row);

	QVBoxLayout *trackLay = nullptr;
	auto *trackCard = card(content, QStringLiteral("Track routing"), &trackLay);
	auto *trackHint = label(QStringLiteral("Tick the tracks each source is mixed into. These are the engine's real "
					       "mixer assignments and are saved with the collection. Track 1 feeds the "
					       "stream, track 2 the Twitch VOD track and track 3 recordings by default; "
					       "change that in Settings › Stream and Output. Leave music off track 2 to "
					       "keep it out of VODs — that does not grant any right to stream the music."),
				"Muted", trackCard);
	trackHint->setWordWrap(true);
	trackLay->addWidget(trackHint);
	m_trackHost = new QWidget(trackCard);
	m_trackGrid = new QGridLayout(m_trackHost);
	m_trackGrid->setContentsMargins(0, 4, 0, 0);
	m_trackGrid->setHorizontalSpacing(14);
	m_trackGrid->setVerticalSpacing(8);
	trackLay->addWidget(m_trackHost);
	m_recordTracks = label(QString(), "Hint", trackCard);
	trackLay->addWidget(m_recordTracks);
	lay->addWidget(trackCard);

	QVBoxLayout *filterLay = nullptr;
	auto *filterCard = card(content, QStringLiteral("Filters"), &filterLay);
	auto *filterHint = label(QStringLiteral("Filters run inside the engine on the source, before its volume and "
						"track routing, so every track the source feeds is filtered. The "
						"filter button on each mixer strip opens the same chain."),
				 "Muted", filterCard);
	filterHint->setWordWrap(true);
	filterLay->addWidget(filterHint);
	auto *pick = new QHBoxLayout;
	m_filterSource = new QComboBox(filterCard);
	m_filterSource->setAccessibleName(QStringLiteral("Source whose filters are shown"));
	pick->addWidget(label(QStringLiteral("Source"), "Muted", filterCard));
	pick->addWidget(m_filterSource, 1);
	filterLay->addLayout(pick);
	m_filterChain = new FilterChainWidget(studio, true, filterCard);
	filterLay->addWidget(m_filterChain);
	lay->addWidget(filterCard);
	lay->addStretch(1);
	setWidget(content);
	connect(m_filterSource, &QComboBox::currentIndexChanged, this, [this]() {
		m_filterChain->setSource(m_filterSource->currentData().toString(), m_filterSource->currentText());
	});

	auto deviceChanged = [this](QComboBox *combo, const QString &role) {
		if (m_updating)
			return;
		QString error;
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

	BroadcastEngine *engine = studio->engine();
	connect(engine, &BroadcastEngine::audioChannelsChanged, this, [this]() {
		refreshDevices();
		refreshTracks();
		refreshFilterSources();
	});
	connect(engine, &BroadcastEngine::audioStateChanged, this, [this]() {
		syncTrackStates();
		refreshRisk();
	});
	connect(engine, &BroadcastEngine::currentSceneChanged, this, &AudioPage::refreshTracks);
	connect(engine, &BroadcastEngine::currentSceneChanged, this, &AudioPage::refreshFilterSources);
	connect(studio, &Studio::profileChanged, this, &AudioPage::refreshTracks);
	refreshDevices();
	refreshTracks();
	refreshFilterSources();
}

void AudioPage::refreshFilterSources()
{
	const QString keep = m_filterSource->currentData().toString();
	const QSignalBlocker block(m_filterSource);
	m_filterSource->clear();
	for (const AudioChannelInfo &c : m_studio->engine()->audioChannels())
		m_filterSource->addItem(c.name, c.sourceUuid);
	const int i = m_filterSource->findData(keep);
	m_filterSource->setCurrentIndex(i >= 0 ? i : (m_filterSource->count() ? 0 : -1));
	m_filterChain->setSource(m_filterSource->currentData().toString(), m_filterSource->currentText());
}

QString AudioPage::trackName(int t) const
{
	const QJsonArray names = m_studio->settings().mixerPrefs.value(QStringLiteral("trackNames")).toArray();
	const QString custom = names.at(t).toString().trimmed();
	return custom.isEmpty() ? QLatin1String(kTrackPlan[t].purpose) : custom;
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
}

void AudioPage::refreshDevices()
{
	m_updating = true;
	BroadcastEngine *engine = m_studio->engine();
	auto fill = [](QComboBox *combo, const QVector<DeviceInfo> &devices, const QString &current) {
		combo->clear();
		combo->addItem(QStringLiteral("Disabled"), QStringLiteral("disabled"));
		for (const DeviceInfo &d : devices)
			combo->addItem(d.name, d.id);
		int idx = combo->findData(current.isEmpty() ? QStringLiteral("disabled") : current);
		if (idx < 0 && !current.isEmpty()) {
			combo->addItem(QStringLiteral("Unavailable device (%1)").arg(current), current);
			idx = combo->count() - 1;
		}
		combo->setCurrentIndex(std::max(0, idx));
	};
	fill(m_desktop, engine->audioDevices(false), engine->globalAudioDevice(QStringLiteral("desktop")));
	fill(m_mic, engine->audioDevices(true), engine->globalAudioDevice(QStringLiteral("mic")));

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
	m_risk->setText(risk.isEmpty() ? QStringLiteral("No feedback risk detected.") : risk);
	setTone(m_risk, risk.isEmpty() ? QStringLiteral("ok") : QStringLiteral("warn"));
}

void AudioPage::syncTrackStates()
{
	for (const AudioChannelInfo &c : m_studio->engine()->audioChannels()) {
		const QVector<QCheckBox *> boxes = m_trackBoxes.value(c.sourceUuid);
		for (int t = 0; t < boxes.size(); ++t) {
			const QSignalBlocker block(boxes[t]);
			boxes[t]->setChecked(c.mixers & (1u << t));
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
	m_trackGrid->addWidget(label(QStringLiteral("Source"), "Muted", m_trackHost), 0, 0);
	const ProfileConfig &prof = m_studio->settings().profile();
	for (int t = 0; t < 6; ++t) {
		auto *head = new QPushButton(trackName(t), m_trackHost);
		head->setProperty("variant", QStringLiteral("ghost"));
		head->setToolTip(QStringLiteral("Track %1 — %2. Click to rename.").arg(t + 1).arg(QLatin1String(kTrackPlan[t].detail)));
		head->setAccessibleName(QStringLiteral("Track %1, %2. Rename").arg(t + 1).arg(trackName(t)));
		connect(head, &QPushButton::clicked, this, [this, t]() { renameTrack(t); });
		m_trackGrid->addWidget(head, 0, t + 1, Qt::AlignHCenter);
		QStringList uses;
		if (prof.stream.liveTrack == t)
			uses << QStringLiteral("Stream");
		if (prof.stream.vodTrack && prof.stream.vodTrackIndex == t)
			uses << QStringLiteral("VOD");
		if (prof.recording.tracks & (1u << t))
			uses << QStringLiteral("Rec");
		auto *use = chip(uses.isEmpty() ? QStringLiteral("Track %1").arg(t + 1)
						: QStringLiteral("%1 · %2").arg(t + 1).arg(uses.join(QStringLiteral(" + "))),
				 uses.isEmpty() ? QStringLiteral("planned") : QStringLiteral("accent"), m_trackHost);
		use->setToolTip(QStringLiteral("Where track %1 goes: stream live mix, Twitch VOD track and/or recordings "
					       "(Settings › Stream and Output)")
					.arg(t + 1));
		m_trackGrid->addWidget(use, 1, t + 1, Qt::AlignHCenter | Qt::AlignTop);
	}
	const QVector<AudioChannelInfo> channels = m_studio->engine()->audioChannels();
	int r = 2;
	for (const AudioChannelInfo &c : channels) {
		auto *name = label(c.name, nullptr, m_trackHost);
		name->setTextFormat(Qt::PlainText);
		m_trackGrid->addWidget(name, r, 0);
		QVector<QCheckBox *> &boxes = m_trackBoxes[c.sourceUuid];
		for (int t = 0; t < 6; ++t) {
			auto *box = new QCheckBox(m_trackHost);
			boxes.append(box);
			box->setChecked(c.mixers & (1u << t));
			box->setAccessibleName(QStringLiteral("%1 on track %2 (%3)").arg(c.name).arg(t + 1).arg(trackName(t)));
			const QString uuid = c.sourceUuid;
			connect(box, &QCheckBox::toggled, this, [this, uuid, t](bool on) {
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
		m_trackGrid->addWidget(label(QStringLiteral("No audio sources in the current scene."), "Muted", m_trackHost),
				       r, 0, 1, 7);
	m_trackGrid->setColumnStretch(0, 2);

	const uint32_t tracks = m_studio->settings().profile().recording.tracks;
	QStringList recorded;
	for (int t = 0; t < 6; ++t)
		if (tracks & (1u << t))
			recorded << QString::number(t + 1);
	m_recordTracks->setText(QStringLiteral("Recordings currently write track(s): %1").arg(recorded.join(QStringLiteral(", "))));
}

} // namespace spindle::ui

// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/AudioPage.hpp"

#include "app/Studio.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QVBoxLayout>

namespace spindle::ui {

using namespace engine;

namespace {

struct TrackPlan {
	const char *name;
	const char *purpose;
	const char *detail;
};

// Planned track layout for the target setup (live, VOD-safe and local
// tracks). The names are a plan; the checkboxes below are real mixer flags.
const TrackPlan kTrackPlan[6] = {
	{"Track 1", "Live mix", "Everything the live audience hears"},
	{"Track 2", "VOD-safe", "The live mix without licensed music, for VODs and clips"},
	{"Track 3", "Mic", "Microphone only, for editing"},
	{"Track 4", "Game", "Game and desktop audio only"},
	{"Track 5", "Music", "Music only"},
	{"Track 6", "Alerts", "Alerts and other extras"},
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
	auto *trackCard = card(content, QStringLiteral("Track assignment"), &trackLay);
	auto *planRow = new QHBoxLayout;
	planRow->addWidget(chip(QStringLiteral("Track names are a plan"), QStringLiteral("planned"), trackCard));
	planRow->addStretch(1);
	trackLay->addLayout(planRow);
	auto *trackHint = label(QStringLiteral("Tick the tracks each source is mixed into. These are the engine's real "
					       "mixer assignments and are saved with the collection. Which tracks a "
					       "recording writes is set in Settings › Output."),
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
	lay->addStretch(1);
	setWidget(content);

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
	});
	connect(engine, &BroadcastEngine::audioStateChanged, this, [this]() {
		syncTrackStates();
		refreshRisk();
	});
	connect(engine, &BroadcastEngine::currentSceneChanged, this, &AudioPage::refreshTracks);
	connect(studio, &Studio::profileChanged, this, &AudioPage::refreshTracks);
	refreshDevices();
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
	for (int t = 0; t < 6; ++t) {
		auto *head = label(QLatin1String(kTrackPlan[t].name), "PanelTitle", m_trackHost);
		head->setToolTip(QLatin1String(kTrackPlan[t].detail));
		m_trackGrid->addWidget(head, 0, t + 1, Qt::AlignHCenter);
		auto *purpose = label(QLatin1String(kTrackPlan[t].purpose), "Hint", m_trackHost);
		purpose->setToolTip(QLatin1String(kTrackPlan[t].detail));
		purpose->setAlignment(Qt::AlignHCenter);
		purpose->setMaximumWidth(130);
		m_trackGrid->addWidget(purpose, 1, t + 1, Qt::AlignHCenter | Qt::AlignTop);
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
			box->setAccessibleName(QStringLiteral("%1 on %2").arg(c.name, QLatin1String(kTrackPlan[t].name)));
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

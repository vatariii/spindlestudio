// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/SettingsPage.hpp"

#include "BuildInfo.hpp"
#include "app/Studio.hpp"
#include "core/Log.hpp"
#include "core/Paths.hpp"
#include "ui/Icons.hpp"
#include "ui/MainWindow.hpp"
#include "ui/Widgets.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSpinBox>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>

namespace spindle::ui {

using namespace engine;

namespace {

QFrame *card(QWidget *parent, const QString &title, const QString &hint, QVBoxLayout **body)
{
	auto *c = panel(parent, "Card");
	auto *lay = new QVBoxLayout(c);
	lay->setContentsMargins(18, 16, 18, 16);
	lay->setSpacing(10);
	lay->addWidget(label(title, "SectionTitle", c));
	if (!hint.isEmpty()) {
		auto *h = label(hint, "Muted", c);
		h->setWordWrap(true);
		lay->addWidget(h);
	}
	*body = lay;
	return c;
}

QFormLayout *form()
{
	auto *f = new QFormLayout;
	f->setHorizontalSpacing(14);
	f->setVerticalSpacing(8);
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

} // namespace

SettingsPage::SettingsPage(Studio *studio, MainWindow *window, QWidget *parent)
	: QScrollArea(parent),
	  m_studio(studio),
	  m_window(window)
{
	setWidgetResizable(true);
	setFrameShape(QFrame::NoFrame);
	auto *content = new QWidget(this);
	auto *lay = new QVBoxLayout(content);
	lay->setContentsMargins(28, 24, 28, 24);
	lay->setSpacing(16);
	auto *titleRow = new QHBoxLayout;
	titleRow->addWidget(label(QStringLiteral("Settings"), "PageTitle", content));
	m_profileChip = chip(QString(), QStringLiteral("accent"), content);
	titleRow->addWidget(m_profileChip);
	titleRow->addStretch(1);
	lay->addLayout(titleRow);

	// --- Video -------------------------------------------------------------
	QVBoxLayout *videoLay = nullptr;
	auto *videoCard = card(content, QStringLiteral("Video"),
			       QStringLiteral("Changes apply when you press Apply. The engine cannot reset video while "
					      "recording."),
			       &videoLay);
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

	// --- Output ------------------------------------------------------------
	QVBoxLayout *outLay = nullptr;
	auto *outCard = card(content, QStringLiteral("Output · local recording"),
			     QStringLiteral("Stage 1 records locally only. Encoder options use the encoder's own defaults "
					    "unless you change them; only the options you change are stored."),
			     &outLay);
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
	for (const EncoderTypeInfo &e : studio->engine()->videoEncoders())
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
	tracksRow->setSpacing(10);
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
	of->addRow(label(QStringLiteral("Audio tracks"), "Muted", outCard), tracksRow);
	outLay->addLayout(of);
	auto *outButtons = new QHBoxLayout;
	m_outputState = label(QString(), "Hint", outCard);
	m_outputState->setWordWrap(true);
	m_saveOutput = button(QStringLiteral("Save output settings"), QStringLiteral("primary"), outCard);
	outButtons->addWidget(m_outputState, 1);
	outButtons->addWidget(m_saveOutput);
	outLay->addLayout(outButtons);

	// --- Audio engine & transition -----------------------------------------
	auto *row = new QHBoxLayout;
	row->setSpacing(14);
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
	audioLay->addLayout(af);
	audioLay->addStretch(1);
	row->addWidget(audioCard, 1);

	QVBoxLayout *transLay = nullptr;
	auto *transCard = card(content, QStringLiteral("Scene transition"),
			       QStringLiteral("Applies immediately to scene switches."), &transLay);
	auto *tf = form();
	m_transition = new QComboBox(transCard);
	m_transition->addItem(QStringLiteral("Fade"), QStringLiteral("fade_transition"));
	m_transition->addItem(QStringLiteral("Cut"), QStringLiteral("cut_transition"));
	m_transitionMs = new QSpinBox(transCard);
	m_transitionMs->setRange(50, 5000);
	m_transitionMs->setSingleStep(50);
	m_transitionMs->setSuffix(QStringLiteral(" ms"));
	m_transitionMs->setKeyboardTracking(false);
	tf->addRow(formLabel(QStringLiteral("Type"), m_transition, transCard), m_transition);
	tf->addRow(formLabel(QStringLiteral("Duration"), m_transitionMs, transCard), m_transitionMs);
	transLay->addLayout(tf);
	transLay->addStretch(1);
	row->addWidget(transCard, 1);
	lay->addWidget(videoCard);
	lay->addWidget(outCard);
	lay->addLayout(row);

	// --- Workspace ---------------------------------------------------------
	QVBoxLayout *wsLay = nullptr;
	auto *wsCard = card(content, QStringLiteral("Workspace"), QString(), &wsLay);
	m_lowImpact = new QCheckBox(QStringLiteral("Low-impact mode — refresh meters at 10 Hz and statistics every 2 s"),
				    wsCard);
	wsLay->addWidget(m_lowImpact);
	auto *motion = label(QStringLiteral("Motion: the interface uses no decorative animation, so the Windows "
					    "reduced-motion preference is always respected."),
			     "Hint", wsCard);
	motion->setWordWrap(true);
	wsLay->addWidget(motion);
	auto *resetLayout = button(QStringLiteral("Reset window layout"), QString(), wsCard);
	resetLayout->setToolTip(QStringLiteral("Restores the default panel sizes and window size the next time Spindle "
					       "Studio starts"));
	wsLay->addWidget(resetLayout, 0, Qt::AlignLeft);
	lay->addWidget(wsCard);

	// --- About -------------------------------------------------------------
	QVBoxLayout *aboutLay = nullptr;
	auto *aboutCard = card(content, QStringLiteral("About"), QString(), &aboutLay);
	m_about = label(QString(), nullptr, aboutCard);
	m_about->setWordWrap(true);
	m_about->setTextFormat(Qt::PlainText);
	m_about->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
	aboutLay->addWidget(m_about);
	auto *aboutButtons = new QHBoxLayout;
	auto *logs = button(QStringLiteral("Open logs folder"), QString(), aboutCard);
	auto *config = button(QStringLiteral("Open settings folder"), QString(), aboutCard);
	aboutButtons->addWidget(logs);
	aboutButtons->addWidget(config);
	aboutButtons->addStretch(1);
	aboutLay->addLayout(aboutButtons);
	lay->addWidget(aboutCard);
	lay->addStretch(1);
	content->setMaximumWidth(1100);
	setWidget(content);

	connect(m_applyVideo, &QPushButton::clicked, this, [this]() {
		QString error;
		if (!applyVideoFromForm(&error))
			showError(this, QStringLiteral("Video settings not applied"), error);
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
	connect(m_encoderOptions, &QPushButton::clicked, this, &SettingsPage::editEncoderOptions);
	connect(m_encoderReset, &QPushButton::clicked, this, [this]() {
		m_encoderJson.clear();
		updateEncoderSummary();
	});
	auto saveEngineAudio = [this]() {
		ProfileConfig p = m_studio->settings().profile();
		p.audio.sampleRate = m_sampleRate->currentData().toUInt();
		p.audio.channelSetup = m_channels->currentData().toString();
		commitProfile(p);
	};
	connect(m_sampleRate, &QComboBox::activated, this, saveEngineAudio);
	connect(m_channels, &QComboBox::activated, this, saveEngineAudio);
	auto saveTransition = [this]() {
		ProfileConfig p = m_studio->settings().profile();
		p.transition.type = m_transition->currentData().toString();
		p.transition.durationMs = m_transitionMs->value();
		commitProfile(p);
	};
	connect(m_transition, &QComboBox::activated, this, saveTransition);
	connect(m_transitionMs, &QSpinBox::valueChanged, this, saveTransition);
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
	connect(logs, &QPushButton::clicked, this, []() { QDesktopServices::openUrl(QUrl::fromLocalFile(paths::logsDir())); });
	connect(config, &QPushButton::clicked, this,
		[]() { QDesktopServices::openUrl(QUrl::fromLocalFile(paths::configDir())); });

	connect(studio->engine(), &BroadcastEngine::recordingStatusChanged, this, &SettingsPage::updateOutputLock);
	connect(studio->engine(), &BroadcastEngine::videoConfigChanged, this, &SettingsPage::refreshStatus);
	connect(studio, &Studio::profileChanged, this, [this]() {
		if (m_selfUpdate)
			refreshStatus();
		else
			loadFromProfile(); // profile replaced elsewhere (onboarding, Audio page)
	});
	loadFromProfile();
}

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
	refreshAbout();
}

void SettingsPage::loadFromProfile()
{
	const ProfileConfig &p = m_studio->settings().profile();
	const QSignalBlocker b1(m_transitionMs);
	m_base->setCurrentText(QStringLiteral("%1x%2").arg(p.video.baseWidth).arg(p.video.baseHeight));
	m_output->setCurrentText(QStringLiteral("%1x%2").arg(p.video.outputWidth).arg(p.video.outputHeight));
	selectData(m_fps, QStringLiteral("%1/%2").arg(p.video.fpsNum).arg(p.video.fpsDen));
	selectData(m_colorFormat, p.video.colorFormat);
	selectData(m_colorSpace, p.video.colorSpace);
	selectData(m_colorRange, p.video.colorRange);
	selectData(m_scaleFilter, p.video.scaleFilter);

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

	selectData(m_sampleRate, int(p.audio.sampleRate));
	selectData(m_channels, p.audio.channelSetup);
	selectData(m_transition, p.transition.type);
	m_transitionMs->setValue(p.transition.durationMs);
	{
		const QSignalBlocker b3(m_lowImpact);
		m_lowImpact->setChecked(m_studio->settings().workspace.lowImpactMode);
	}
	refreshStatus();
}

void SettingsPage::updateOutputLock()
{
	const bool active = m_studio->engine()->outputsActive();
	m_applyVideo->setEnabled(!active);
	m_saveOutput->setEnabled(!active);
	m_encoderOptions->setEnabled(!active);
	const VideoConfig &v = m_studio->settings().profile().video;
	m_videoState->setText(active ? QStringLiteral("Stop recording to change video settings.")
				     : QStringLiteral("Running: %1×%2 → %3×%4 at %5 fps · %6 · %7 · %8 range")
					       .arg(v.baseWidth)
					       .arg(v.baseHeight)
					       .arg(v.outputWidth)
					       .arg(v.outputHeight)
					       .arg(double(v.fpsNum) / double(std::max<uint32_t>(1, v.fpsDen)), 0, 'f', 2)
					       .arg(v.colorFormat, v.colorSpace,
						    v.colorRange == QLatin1String("Full") ? QStringLiteral("full")
											   : QStringLiteral("limited")));
	m_outputState->setText(active ? QStringLiteral("Stop recording to change output settings.")
				      : QStringLiteral("Saved settings are used for the next recording."));
}

void SettingsPage::updateEncoderSummary()
{
	const QString id = m_studio->engine()->resolveVideoEncoder(m_encoder->currentData().toString());
	int overrides = 0;
	if (!m_encoderJson.isEmpty())
		overrides = QJsonDocument::fromJson(m_encoderJson.toUtf8()).object().size();
	QString which = id.isEmpty() ? QStringLiteral("No encoder available") : id;
	if (m_encoder->currentData().toString().isEmpty() && !id.isEmpty())
		which = QStringLiteral("Automatic uses %1").arg(id);
	m_encoderSummary->setText(overrides ? QStringLiteral("%1 · %2 changed option(s)").arg(which).arg(overrides)
					    : QStringLiteral("%1 · encoder defaults").arg(which));
	m_encoderReset->setEnabled(overrides > 0);
	m_encoderOptions->setEnabled(!m_encoder->currentData().toString().isEmpty());
	m_encoderOptions->setToolTip(m_encoder->currentData().toString().isEmpty()
					     ? QStringLiteral("Choose a specific encoder to edit its options")
					     : QStringLiteral("Edit options with the encoder's own property view"));
}

void SettingsPage::editEncoderOptions()
{
	const QString id = m_encoder->currentData().toString();
	if (id.isEmpty())
		return;
	QDialog dlg(this);
	dlg.setWindowTitle(QStringLiteral("Encoder options"));
	dlg.resize(560, 520);
	auto *lay = new QVBoxLayout(&dlg);
	lay->setContentsMargins(16, 14, 16, 12);
	lay->addWidget(label(m_encoder->currentText(), "SectionTitle", &dlg));
	std::unique_ptr<SettingsEditor> editor(m_studio->engine()->createEncoderEditor(&dlg, id, m_encoderJson));
	if (!editor) {
		showError(this, QStringLiteral("Encoder options"), QStringLiteral("This encoder has no editable options."));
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
		m_encoderJson = editor->settingsJson();
		if (QJsonDocument::fromJson(m_encoderJson.toUtf8()).object().isEmpty())
			m_encoderJson.clear();
		updateEncoderSummary();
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
				"contributors (GPL-2.0-or-later). Source code and licences: see the LICENSES folder "
				"of the source tree. Spindle Studio is not affiliated with or endorsed by the OBS "
				"Project, Twitch or Apple.");
	m_about->setText(lines.join(QLatin1Char('\n')));
}

} // namespace spindle::ui

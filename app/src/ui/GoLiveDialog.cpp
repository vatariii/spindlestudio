// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/GoLiveDialog.hpp"

#include "app/Studio.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace spindle::ui {

using namespace engine;

namespace {

// Same automatic choice as ObsEngine::startStreaming.
QString streamEncoderName(BroadcastEngine *engine, const StreamConfig &cfg)
{
	const QVector<EncoderTypeInfo> encoders = engine->videoEncoders();
	auto find = [&encoders](const QString &id) -> const EncoderTypeInfo * {
		for (const auto &e : encoders)
			if (e.id == id)
				return &e;
		return nullptr;
	};
	if (!cfg.videoEncoderId.isEmpty()) {
		const EncoderTypeInfo *e = find(cfg.videoEncoderId);
		return e ? QStringLiteral("%1 (%2)").arg(e->displayName, e->codec.toUpper())
			 : QStringLiteral("%1 — not available").arg(cfg.videoEncoderId);
	}
	for (const char *pref : {"obs_nvenc_h264_tex", "obs_nvenc_h264_soft", "obs_qsv11_v2", "h264_texture_amf", "obs_x264"})
		if (const EncoderTypeInfo *e = find(QLatin1String(pref)))
			return QStringLiteral("%1 (H.264, automatic)").arg(e->displayName);
	return QStringLiteral("No H.264 encoder available");
}

QLabel *value(const QString &text, QWidget *parent)
{
	auto *l = label(text, "Value", parent);
	l->setWordWrap(true);
	l->setTextInteractionFlags(Qt::TextSelectableByMouse);
	return l;
}

} // namespace

bool GoLiveDialog::canOffer(Studio *studio, QString *reason)
{
	BroadcastEngine *engine = studio->engine();
	if (!engine->streamingAvailable()) {
		if (reason)
			*reason = engine->streamingUnavailableReason();
		return false;
	}
	const StreamConfig &cfg = studio->settings().profile().stream;
	if (!studio->hasStreamKey(cfg.service)) {
		if (reason)
			*reason = cfg.service == QLatin1String("twitch")
					  ? QStringLiteral("No Twitch stream key is saved. Add it in Settings › Stream, or "
							   "connect your Twitch account in Settings › Connections.")
					  : QStringLiteral("No stream key is saved for the custom server (Settings › Stream).");
		return false;
	}
	if (cfg.service == QLatin1String("custom") && cfg.server.trimmed().isEmpty()) {
		if (reason)
			*reason = QStringLiteral("Enter the custom server address in Settings › Stream.");
		return false;
	}
	return true;
}

GoLiveDialog::GoLiveDialog(Studio *studio, const QString &channelName, QWidget *parent) : QDialog(parent)
{
	setWindowTitle(QStringLiteral("Go live"));
	setMinimumWidth(520);
	BroadcastEngine *engine = studio->engine();
	const ProfileConfig &p = studio->settings().profile();
	const StreamConfig &cfg = p.stream;
	const bool twitch = cfg.service == QLatin1String("twitch");
	const QString server = twitch && (cfg.server.isEmpty() || cfg.server == QLatin1String("auto"))
				       ? QStringLiteral("Automatic (Twitch global ingest)")
				       : cfg.server;
	const QString host = QUrl(cfg.server).host().toLower();
	const bool loopback = !twitch && (host == QLatin1String("127.0.0.1") || host == QLatin1String("localhost") ||
					  host == QLatin1String("::1"));

	QString sceneName = QStringLiteral("(none)");
	const QString current = engine->currentSceneUuid();
	for (const SceneInfo &s : engine->scenes())
		if (s.uuid == current)
			sceneName = s.name;

	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(22, 20, 22, 16);
	lay->setSpacing(12);
	QString heading;
	if (loopback)
		heading = QStringLiteral("Start a local test stream?");
	else if (twitch)
		heading = channelName.isEmpty() ? QStringLiteral("Go live on Twitch?")
						: QStringLiteral("Go live on Twitch as %1?").arg(channelName);
	else
		heading = QStringLiteral("Go live on a custom server?");
	lay->addWidget(label(heading, "SectionTitle", this));

	auto *warn = label(loopback ? QStringLiteral("This sends the program to a server on this computer only. Nothing is "
						     "published.")
				    : QStringLiteral("This is a public broadcast. Everything in the program output and "
						     "the selected audio tracks will be sent."),
			   "Muted", this);
	warn->setWordWrap(true);
	lay->addWidget(warn);

	auto *form = new QFormLayout;
	form->setHorizontalSpacing(16);
	form->setVerticalSpacing(7);
	auto row = [&](const QString &k, const QString &v) { form->addRow(label(k, "Muted", this), value(v, this)); };
	if (twitch)
		row(QStringLiteral("Channel"), channelName.isEmpty()
						       ? QStringLiteral("The channel the saved stream key belongs to "
									"(no Twitch account connected)")
						       : channelName);
	row(QStringLiteral("Service"), twitch ? QStringLiteral("Twitch · RTMP") : QStringLiteral("Custom RTMP server"));
	row(QStringLiteral("Server"), server);
	row(QStringLiteral("Scene on air"), sceneName);
	const uint32_t w = cfg.scaledWidth ? cfg.scaledWidth : p.video.outputWidth;
	const uint32_t h = cfg.scaledHeight ? cfg.scaledHeight : p.video.outputHeight;
	row(QStringLiteral("Video"), QStringLiteral("%1×%2 at %3 fps · %4 · %5 kbps CBR · keyframe %6 s")
					     .arg(w)
					     .arg(h)
					     .arg(double(p.video.fpsNum) / double(std::max<uint32_t>(1, p.video.fpsDen)), 0,
						  'f', 2)
					     .arg(streamEncoderName(engine, cfg))
					     .arg(cfg.videoBitrateKbps)
					     .arg(cfg.keyframeSec));
	row(QStringLiteral("Audio"), QStringLiteral("Track %1 (live mix) · AAC %2 kbps").arg(cfg.liveTrack + 1).arg(cfg.audioBitrateKbps));
	if (twitch)
		row(QStringLiteral("VOD track"),
		    cfg.vodTrack ? QStringLiteral("Track %1 sent as the Twitch VOD audio track").arg(cfg.vodTrackIndex + 1)
				 : QStringLiteral("Off — VODs use the live mix"));
	row(QStringLiteral("Stream key"), QStringLiteral("Saved in Windows Credential Manager (not shown)"));
	if (twitch)
		row(QStringLiteral("Enhanced Broadcasting"),
		    QStringLiteral("Not used — single rendition (see Settings › Stream)"));
	if (cfg.applyServiceLimits)
		row(QStringLiteral("Service limits"),
		    QStringLiteral("The service may lower bitrate or set the keyframe interval; any change is "
				   "shown in the status bar"));
	lay->addLayout(form);
	// Word-wrapped labels make the first size estimate too tall; keep the
	// spare height below the form instead of between the rows.
	lay->addStretch(1);

	auto *buttons = new QDialogButtonBox(this);
	auto *cancel = buttons->addButton(QStringLiteral("Not now"), QDialogButtonBox::RejectRole);
	auto *go = buttons->addButton(loopback ? QStringLiteral("Start local test") : QStringLiteral("Go live now"),
				      QDialogButtonBox::AcceptRole);
	go->setProperty("variant", QStringLiteral("record"));
	go->setAutoDefault(false);
	go->setDefault(false);
	cancel->setDefault(true);
	cancel->setFocus();
	connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
	lay->addWidget(buttons);
	applyDarkTitleBar(this);
}

} // namespace spindle::ui

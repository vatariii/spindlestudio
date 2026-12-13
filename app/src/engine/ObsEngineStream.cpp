// SPDX-License-Identifier: GPL-2.0-or-later
//
// Streaming output for ObsEngine (contract 1.3): an upstream rtmp_common
// (Twitch) or rtmp_custom service, the service's preferred output
// (rtmp_output), one video and one or two audio encoders.
//
// State is driven only by libobs output signals: Live is set by the output's
// "start" signal, which fires after the connection is established and data
// capture has begun, never before.
#include "engine/ObsEngine.hpp"

#include "core/Log.hpp"

#include <util/platform.h>

#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QUrl>

#include <algorithm>
#include <thread>

namespace spindle::engine {

namespace {

// Twitch's global automatic ingest. This is the default ingest the pinned
// upstream rtmp-services compiles in (plugins/rtmp-services/service-specific/
// twitch.c, load_twitch_data). It is used for "Automatic" so starting a stream
// does not depend on a live ingest lookup.
const char *const kTwitchAutoIngest = "rtmp://ingest.global-contribute.live-video.net/app";

QString str(const char *s)
{
	return s ? QString::fromUtf8(s) : QString();
}

QString streamStopError(int code, const QString &detail)
{
	QString base;
	switch (code) {
	case OBS_OUTPUT_BAD_PATH:
		base = QStringLiteral("The server address is not valid.");
		break;
	case OBS_OUTPUT_CONNECT_FAILED:
		base = QStringLiteral("Could not connect to the server. Check the server address, your network and any "
				      "firewall.");
		break;
	case OBS_OUTPUT_INVALID_STREAM:
		base = QStringLiteral("The server refused the stream. The stream key or server path may be wrong.");
		break;
	case OBS_OUTPUT_DISCONNECTED:
		base = QStringLiteral("The connection was lost and every reconnect attempt failed.");
		break;
	case OBS_OUTPUT_UNSUPPORTED:
		base = QStringLiteral("The server or output does not support this encoder or format.");
		break;
	case OBS_OUTPUT_ENCODE_ERROR:
		base = QStringLiteral("The encoder reported an error.");
		break;
	case OBS_OUTPUT_HDR_DISABLED:
		base = QStringLiteral("HDR output is not supported for this stream.");
		break;
	default:
		base = QStringLiteral("The stream stopped unexpectedly (code %1).").arg(code);
		break;
	}
	return detail.isEmpty() ? base : base + QStringLiteral(" ") + log::redact(detail);
}

bool isLoopbackHost(const QString &url)
{
	const QString host = QUrl(url).host().toLower();
	return host == QLatin1String("127.0.0.1") || host == QLatin1String("localhost") || host == QLatin1String("::1") ||
	       host == QLatin1String("[::1]");
}

bool codecAccepted(obs_service_t *service, const char *codec)
{
	const char **codecs = obs_service_get_supported_video_codecs(service);
	if (!codecs)
		return true; // the service publishes no restriction
	for (size_t i = 0; codecs[i]; i++)
		if (strcmp(codecs[i], codec) == 0)
			return true;
	return false;
}

} // namespace

bool ObsEngine::streamingAvailable() const
{
	return streamingUnavailableReason().isEmpty();
}

QString ObsEngine::streamingUnavailableReason() const
{
	if (!m_started)
		return QStringLiteral("The broadcast engine is not running.");
	const char *id = nullptr;
	bool common = false, custom = false;
	for (size_t i = 0; obs_enum_service_types(i, &id); i++) {
		common |= strcmp(id, "rtmp_common") == 0;
		custom |= strcmp(id, "rtmp_custom") == 0;
	}
	bool rtmp = false;
	for (size_t i = 0; obs_enum_output_types(i, &id); i++)
		rtmp |= strcmp(id, "rtmp_output") == 0;
	if (!rtmp)
		return QStringLiteral("The RTMP output (obs-outputs) is not loaded in this build.");
	if (!common || !custom)
		return QStringLiteral("The streaming services module (rtmp-services) is not loaded in this build.");
	return QString();
}

QVector<IngestServer> ObsEngine::ingestServers(const QString &service) const
{
	QVector<IngestServer> out;
	if (service != QLatin1String("twitch"))
		return out;
	out.append({QStringLiteral("Automatic (Twitch global ingest)"), QStringLiteral("auto")});
	// The list rtmp-services already holds (from its cache, or from an
	// explicit refresh the user asked for). No network request here.
	OBSDataAutoRelease settings = obs_data_create();
	obs_data_set_string(settings, "service", "Twitch");
	OBSServiceAutoRelease probe = obs_service_create_private("rtmp_common", "spindle_ingest_probe", settings);
	if (!probe)
		return out;
	obs_properties_t *props = obs_service_properties(probe);
	if (!props)
		return out;
	obs_property_t *server = obs_properties_get(props, "server");
	// The list is filled by the "service" modified callback.
	if (obs_property_t *svc = obs_properties_get(props, "service"))
		obs_property_modified(svc, settings);
	if (server) {
		for (size_t i = 0; i < obs_property_list_item_count(server); i++) {
			const QString url = str(obs_property_list_item_string(server, i));
			if (url.isEmpty() || url.startsWith(QLatin1String("auto")))
				continue;
			out.append({str(obs_property_list_item_name(server, i)), url});
		}
	}
	obs_properties_destroy(props);
	return out;
}

void ObsEngine::setStreamPhase(StreamPhase phase, const QString &error)
{
	m_streamStatus.phase = phase;
	if (phase == StreamPhase::Failed)
		m_streamStatus.lastError = error;
	else if (phase == StreamPhase::Validating)
		m_streamStatus.lastError.clear();
	emit streamingStatusChanged(streamingStatus());
}

void ObsEngine::releaseStream()
{
	m_streamSignals.clear();
	m_streamOutput = nullptr;
	m_streamService = nullptr; // drops the only copy of the key held by the engine
	m_streamVideoEncoder = nullptr;
	m_streamAudioEncoder = nullptr;
	m_streamVodEncoder = nullptr;
	m_streamTimer.invalidate();
}

bool ObsEngine::startStreaming(const StreamConfig &config, const QString &streamKey, QString *error)
{
	auto fail = [this, error](const QString &message) {
		if (error)
			*error = message;
		log::error("[stream] could not start: %s", log::redact(message).toUtf8().constData());
		releaseStream();
		setStreamPhase(StreamPhase::Failed, message);
		return false;
	};

	switch (m_streamStatus.phase) {
	case StreamPhase::Validating:
	case StreamPhase::Connecting:
	case StreamPhase::Live:
	case StreamPhase::Reconnecting:
	case StreamPhase::Stopping:
		if (error)
			*error = QStringLiteral("A stream is already running or stopping.");
		return false;
	default:
		break;
	}
	releaseStream();
	m_streamStatus = StreamStatus();
	setStreamPhase(StreamPhase::Validating);

	const QString unavailable = streamingUnavailableReason();
	if (!unavailable.isEmpty())
		return fail(unavailable);

	const bool twitch = config.service == QLatin1String("twitch");
	if (!twitch && config.service != QLatin1String("custom"))
		return fail(QStringLiteral("Unknown streaming service “%1”.").arg(config.service));

	QString server = config.server.trimmed();
	if (twitch && (server.isEmpty() || server == QLatin1String("auto")))
		server = QLatin1String(kTwitchAutoIngest);
	const QUrl url(server);
	const QString scheme = url.scheme().toLower();
	if (!url.isValid() || url.host().isEmpty() || (scheme != QLatin1String("rtmp") && scheme != QLatin1String("rtmps")))
		return fail(QStringLiteral("The server address must start with rtmp:// or rtmps:// and name a host."));
	if (streamKey.trimmed().isEmpty())
		return fail(twitch ? QStringLiteral("No Twitch stream key is set. Add it in Settings › Stream.")
				   : QStringLiteral("No stream key is set for the custom server."));
	if (!url.userInfo().isEmpty())
		return fail(QStringLiteral("Put credentials in the stream key field, not in the server address."));

	// Service ---------------------------------------------------------------
	OBSDataAutoRelease sset = obs_data_create();
	if (twitch) {
		obs_data_set_string(sset, "service", "Twitch");
		obs_data_set_string(sset, "server", server.toUtf8().constData());
	} else {
		obs_data_set_string(sset, "server", server.toUtf8().constData());
		obs_data_set_bool(sset, "use_auth", false);
	}
	obs_data_set_string(sset, "key", streamKey.toUtf8().constData());
	m_streamService = obs_service_create(twitch ? "rtmp_common" : "rtmp_custom", "spindle_stream_service", sset,
					     nullptr);
	if (!m_streamService)
		return fail(QStringLiteral("The streaming service could not be created."));

	// Video encoder ---------------------------------------------------------
	QString encoderId = config.videoEncoderId;
	if (encoderId.isEmpty()) {
		const QVector<EncoderTypeInfo> encoders = videoEncoders();
		for (const char *pref : {"obs_nvenc_h264_tex", "obs_nvenc_h264_soft", "obs_qsv11_v2", "h264_texture_amf", "obs_x264"}) {
			if (std::any_of(encoders.begin(), encoders.end(),
					[pref](const EncoderTypeInfo &e) { return e.id == QLatin1String(pref); })) {
				encoderId = QLatin1String(pref);
				break;
			}
		}
	} else {
		encoderId = resolveVideoEncoder(encoderId);
	}
	if (encoderId.isEmpty())
		return fail(config.videoEncoderId.isEmpty()
				    ? QStringLiteral("No H.264 video encoder is available.")
				    : QStringLiteral("The selected encoder “%1” is not available on this system.")
					      .arg(config.videoEncoderId));
	const QByteArray encoderUtf8 = encoderId.toUtf8();
	const char *codec = obs_get_encoder_codec(encoderUtf8.constData());
	if (!codec || !codecAccepted(m_streamService, codec))
		return fail(QStringLiteral("%1 does not accept %2 video on this output. Choose an H.264 encoder in "
					   "Settings › Stream.")
				    .arg(twitch ? QStringLiteral("Twitch") : QStringLiteral("The server"),
					 str(codec).toUpper()));

	OBSDataAutoRelease vset = config.videoEncoderSettingsJson.isEmpty()
					  ? obs_data_create()
					  : obs_data_create_from_json(config.videoEncoderSettingsJson.toUtf8().constData());
	if (!vset)
		return fail(QStringLiteral("The saved stream encoder settings are not valid JSON."));
	if (!obs_data_has_user_value(vset, "rate_control"))
		obs_data_set_string(vset, "rate_control", "CBR");
	if (!obs_data_has_user_value(vset, "bitrate"))
		obs_data_set_int(vset, "bitrate", std::clamp(config.videoBitrateKbps, 500, 100000));
	if (!obs_data_has_user_value(vset, "keyint_sec"))
		obs_data_set_int(vset, "keyint_sec", std::clamp(config.keyframeSec, 1, 10));

	OBSDataAutoRelease aset = obs_data_create();
	obs_data_set_int(aset, "bitrate", std::clamp(config.audioBitrateKbps, 64, 320));

	const int bitrateBefore = int(obs_data_get_int(vset, "bitrate"));
	const int keyintBefore = int(obs_data_get_int(vset, "keyint_sec"));
	const int audioBefore = int(obs_data_get_int(aset, "bitrate"));
	if (config.applyServiceLimits)
		obs_service_apply_encoder_settings(m_streamService, vset, aset);
	QStringList adjustments;
	if (int(obs_data_get_int(vset, "bitrate")) != bitrateBefore)
		adjustments << QStringLiteral("Video bitrate %1 → %2 kbps (service maximum)")
				       .arg(bitrateBefore)
				       .arg(obs_data_get_int(vset, "bitrate"));
	if (int(obs_data_get_int(vset, "keyint_sec")) != keyintBefore)
		adjustments << QStringLiteral("Keyframe interval %1 → %2 s (service requirement)")
				       .arg(keyintBefore)
				       .arg(obs_data_get_int(vset, "keyint_sec"));
	if (int(obs_data_get_int(aset, "bitrate")) != audioBefore)
		adjustments << QStringLiteral("Audio bitrate %1 → %2 kbps (service maximum)")
				       .arg(audioBefore)
				       .arg(obs_data_get_int(aset, "bitrate"));

	m_streamVideoEncoder = obs_video_encoder_create(encoderUtf8.constData(), "spindle_stream_video", vset, nullptr);
	if (!m_streamVideoEncoder)
		return fail(QStringLiteral("The video encoder “%1” could not be created.").arg(encoderId));
	obs_video_info ovi = {};
	obs_get_video_info(&ovi);
	uint32_t encW = ovi.output_width, encH = ovi.output_height;
	if (config.scaledWidth && config.scaledHeight &&
	    (config.scaledWidth != ovi.output_width || config.scaledHeight != ovi.output_height)) {
		if (config.scaledWidth > ovi.output_width || config.scaledHeight > ovi.output_height)
			return fail(QStringLiteral("The stream size %1×%2 is larger than the canvas output %3×%4.")
					    .arg(config.scaledWidth)
					    .arg(config.scaledHeight)
					    .arg(ovi.output_width)
					    .arg(ovi.output_height));
		if ((config.scaledWidth & 1) || (config.scaledHeight & 1))
			return fail(QStringLiteral("The stream width and height must be even numbers."));
		obs_encoder_set_scaled_size(m_streamVideoEncoder, config.scaledWidth, config.scaledHeight);
		obs_encoder_set_gpu_scale_type(m_streamVideoEncoder, OBS_SCALE_LANCZOS);
		encW = config.scaledWidth;
		encH = config.scaledHeight;
	}
	obs_encoder_set_video(m_streamVideoEncoder, obs_get_video());

	// Audio encoders ----------------------------------------------------------
	const int liveTrack = std::clamp(config.liveTrack, 0, 5);
	const QByteArray audioId = config.audioEncoderId.toUtf8();
	m_streamAudioEncoder = obs_audio_encoder_create(audioId.constData(), "spindle_stream_audio", aset, size_t(liveTrack), nullptr);
	if (!m_streamAudioEncoder)
		return fail(QStringLiteral("The audio encoder “%1” could not be created.").arg(config.audioEncoderId));
	obs_encoder_set_audio(m_streamAudioEncoder, obs_get_audio());

	bool vod = false;
	if (config.vodTrack) {
		const int vodTrack = std::clamp(config.vodTrackIndex, 0, 5);
		if (!twitch)
			adjustments << QStringLiteral("VOD track skipped: only offered for Twitch");
		else if (vodTrack == liveTrack)
			return fail(QStringLiteral("The Twitch VOD track must use a different mixer track than the live mix."));
		else {
			m_streamVodEncoder = obs_audio_encoder_create(audioId.constData(), "spindle_stream_vod_audio", aset,
								      size_t(vodTrack), nullptr);
			if (!m_streamVodEncoder)
				return fail(QStringLiteral("The VOD track audio encoder could not be created."));
			obs_encoder_set_audio(m_streamVodEncoder, obs_get_audio());
			vod = true;
		}
	}

	// Output ------------------------------------------------------------------
	const char *outputType = obs_service_get_preferred_output_type(m_streamService);
	if (!outputType || !*outputType)
		outputType = "rtmp_output";
	m_streamOutput = obs_output_create(outputType, "spindle_stream", nullptr, nullptr);
	if (!m_streamOutput)
		return fail(QStringLiteral("The streaming output “%1” could not be created.").arg(str(outputType)));
	obs_output_set_service(m_streamOutput, m_streamService);
	obs_output_set_video_encoder(m_streamOutput, m_streamVideoEncoder);
	obs_output_set_audio_encoder(m_streamOutput, m_streamAudioEncoder, 0);
	if (vod)
		obs_output_set_audio_encoder(m_streamOutput, m_streamVodEncoder, 1);
	// libobs backs off between attempts (the delay grows with each retry).
	obs_output_set_reconnect_settings(m_streamOutput, std::clamp(config.reconnectRetries, 0, 100),
					  std::clamp(config.reconnectDelaySec, 1, 60));

	signal_handler_t *sh = obs_output_get_signal_handler(m_streamOutput);
	m_streamSignals.emplace_back(sh, "start", &ObsEngine::onStreamStart, this);
	m_streamSignals.emplace_back(sh, "stopping", &ObsEngine::onStreamStopping, this);
	m_streamSignals.emplace_back(sh, "stop", &ObsEngine::onStreamStop, this);
	m_streamSignals.emplace_back(sh, "reconnect", &ObsEngine::onStreamReconnect, this);
	m_streamSignals.emplace_back(sh, "reconnect_success", &ObsEngine::onStreamReconnectSuccess, this);

	m_streamStatus.serviceName = twitch ? QStringLiteral("Twitch") : QStringLiteral("Custom RTMP");
	m_streamStatus.serverDisplay = server;
	m_streamStatus.loopbackTest = isLoopbackHost(server);
	m_streamStatus.encoderName = str(obs_encoder_get_display_name(encoderUtf8.constData()));
	m_streamStatus.videoCodec = str(codec);
	m_streamStatus.videoBitrateKbps = int(obs_data_get_int(vset, "bitrate"));
	m_streamStatus.keyframeSec = int(obs_data_get_int(vset, "keyint_sec"));
	m_streamStatus.width = encW;
	m_streamStatus.height = encH;
	m_streamStatus.vodTrackActive = vod;
	m_streamStatus.adjustments = adjustments;
	m_streamLastBytes = 0;
	m_streamLastBytesMs = 0;
	m_streamKbps = 0.0;
	m_streamClock.start();

	setStreamPhase(StreamPhase::Connecting);
	if (!obs_output_start(m_streamOutput)) {
		const QString detail = str(obs_output_get_last_error(m_streamOutput));
		return fail(detail.isEmpty() ? QStringLiteral("The stream could not start (encoder or output error).")
					     : log::redact(detail));
	}
	log::info("[stream] connecting: service=%s server=%s encoder=%s %ux%u %d kbps keyint=%ds live-track=%d vod=%s%s",
		  m_streamStatus.serviceName.toUtf8().constData(), server.toUtf8().constData(), encoderUtf8.constData(),
		  encW, encH,
		  m_streamStatus.videoBitrateKbps, m_streamStatus.keyframeSec, liveTrack + 1,
		  vod ? QString::number(config.vodTrackIndex + 1).toUtf8().constData() : "off",
		  m_streamStatus.loopbackTest ? " (loopback test endpoint)" : "");
	return true;
}

void ObsEngine::stopStreaming()
{
	if (!m_streamOutput)
		return;
	switch (m_streamStatus.phase) {
	case StreamPhase::Connecting:
	case StreamPhase::Reconnecting:
		// Nothing useful is buffered yet: stop at once.
		cancelStreaming();
		return;
	case StreamPhase::Live:
		setStreamPhase(StreamPhase::Stopping);
		obs_output_stop(m_streamOutput);
		return;
	default:
		return;
	}
}

void ObsEngine::cancelStreaming()
{
	if (!m_streamOutput)
		return;
	if (m_streamStatus.phase == StreamPhase::Idle || m_streamStatus.phase == StreamPhase::Failed)
		return;
	log::info("[stream] cancel requested");
	setStreamPhase(StreamPhase::Stopping);
	obs_output_force_stop(m_streamOutput);
	// Some outputs do not emit "stop" for a force stop before they connected.
	QMetaObject::invokeMethod(
		this,
		[this]() {
			if (m_streamOutput && m_streamStatus.phase == StreamPhase::Stopping &&
			    !obs_output_active(m_streamOutput) && !obs_output_reconnecting(m_streamOutput)) {
				releaseStream();
				setStreamPhase(StreamPhase::Idle);
				log::info("[stream] stopped (cancelled)");
			}
		},
		Qt::QueuedConnection);
}

StreamStatus ObsEngine::streamingStatus() const
{
	StreamStatus s = m_streamStatus;
	if (!m_streamOutput)
		return s;
	if (s.phase == StreamPhase::Live || s.phase == StreamPhase::Reconnecting || s.phase == StreamPhase::Stopping) {
		s.droppedFrames = uint32_t(std::max(0, obs_output_get_frames_dropped(m_streamOutput)));
		s.totalFrames = uint32_t(std::max(0, obs_output_get_total_frames(m_streamOutput)));
		s.bytesSent = obs_output_get_total_bytes(m_streamOutput);
		s.congestion = obs_output_get_congestion(m_streamOutput);
		s.connectTimeMs = obs_output_get_connect_time_ms(m_streamOutput);
		if (m_streamTimer.isValid())
			s.elapsedMs = m_streamTimer.elapsed();
		// Throughput over the last ≥1 s window.
		const qint64 now = m_streamClock.isValid() ? m_streamClock.elapsed() : 0;
		if (m_streamLastBytesMs == 0 || now - m_streamLastBytesMs >= 1000) {
			if (m_streamLastBytesMs > 0 && s.bytesSent >= m_streamLastBytes)
				m_streamKbps = double(s.bytesSent - m_streamLastBytes) * 8.0 / double(now - m_streamLastBytesMs);
			m_streamLastBytes = s.bytesSent;
			m_streamLastBytesMs = now;
		}
		s.kbps = m_streamKbps;
	}
	return s;
}

void ObsEngine::stopStreamForShutdown()
{
	if (!m_streamOutput)
		return;
	if (obs_output_active(m_streamOutput) && m_streamStatus.phase == StreamPhase::Live) {
		obs_output_stop(m_streamOutput);
		QElapsedTimer t;
		t.start();
		while (obs_output_active(m_streamOutput) && t.elapsed() < 5000)
			os_sleep_ms(50);
	}
	if (obs_output_active(m_streamOutput) || obs_output_reconnecting(m_streamOutput))
		obs_output_force_stop(m_streamOutput);
	m_streamSignals.clear();
}

// --- signal trampolines (libobs threads → Qt main thread) -----------------

void ObsEngine::onStreamStart(void *data, calldata_t *)
{
	auto *self = static_cast<ObsEngine *>(data);
	QMetaObject::invokeMethod(
		self,
		[self]() {
			if (!self->m_streamOutput)
				return;
			if (!self->m_streamTimer.isValid())
				self->m_streamTimer.start();
			self->setStreamPhase(StreamPhase::Live);
			log::info("[stream] live: output confirmed (connect %d ms)",
				  obs_output_get_connect_time_ms(self->m_streamOutput));
		},
		Qt::QueuedConnection);
}

void ObsEngine::onStreamStopping(void *data, calldata_t *)
{
	auto *self = static_cast<ObsEngine *>(data);
	QMetaObject::invokeMethod(
		self,
		[self]() {
			if (self->m_streamOutput && self->m_streamStatus.phase != StreamPhase::Idle)
				self->setStreamPhase(StreamPhase::Stopping);
		},
		Qt::QueuedConnection);
}

void ObsEngine::onStreamReconnect(void *data, calldata_t *)
{
	auto *self = static_cast<ObsEngine *>(data);
	QMetaObject::invokeMethod(
		self,
		[self]() {
			if (!self->m_streamOutput || self->m_streamStatus.phase == StreamPhase::Stopping)
				return;
			self->m_streamStatus.reconnectAttempts++;
			log::warn("[stream] connection lost, reconnecting (attempt %d)", self->m_streamStatus.reconnectAttempts);
			self->setStreamPhase(StreamPhase::Reconnecting);
		},
		Qt::QueuedConnection);
}

void ObsEngine::onStreamReconnectSuccess(void *data, calldata_t *)
{
	auto *self = static_cast<ObsEngine *>(data);
	QMetaObject::invokeMethod(
		self,
		[self]() {
			if (!self->m_streamOutput)
				return;
			log::info("[stream] reconnected after %d attempt(s)", self->m_streamStatus.reconnectAttempts);
			self->setStreamPhase(StreamPhase::Live);
		},
		Qt::QueuedConnection);
}

void ObsEngine::onStreamStop(void *data, calldata_t *cd)
{
	auto *self = static_cast<ObsEngine *>(data);
	const int code = int(calldata_int(cd, "code"));
	obs_output_t *output = static_cast<obs_output_t *>(calldata_ptr(cd, "output"));
	const QString detail = str(output ? obs_output_get_last_error(output) : nullptr);
	QMetaObject::invokeMethod(
		self,
		[self, code, detail]() {
			if (!self->m_streamOutput)
				return;
			StreamStatus last = self->streamingStatus();
			self->m_streamStatus.droppedFrames = last.droppedFrames;
			self->m_streamStatus.totalFrames = last.totalFrames;
			self->m_streamStatus.bytesSent = last.bytesSent;
			self->m_streamStatus.elapsedMs = last.elapsedMs;
			const bool requested = self->m_streamStatus.phase == StreamPhase::Stopping;
			self->releaseStream();
			if (code == OBS_OUTPUT_SUCCESS || (requested && code != OBS_OUTPUT_ENCODE_ERROR)) {
				log::info("[stream] stopped: %u frames sent, %u dropped, %.1f MB", last.totalFrames,
					  last.droppedFrames, double(last.bytesSent) / (1024.0 * 1024.0));
				self->setStreamPhase(StreamPhase::Idle);
			} else {
				const QString err = streamStopError(code, detail);
				log::error("[stream] failed: %s", err.toUtf8().constData());
				self->setStreamPhase(StreamPhase::Failed, err);
			}
		},
		Qt::QueuedConnection);
}

} // namespace spindle::engine

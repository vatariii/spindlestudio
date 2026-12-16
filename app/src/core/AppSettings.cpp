// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/AppSettings.hpp"
#include "core/Paths.hpp"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>

#include <algorithm>

#include <Windows.h>

namespace spindle {

using namespace engine;

namespace {

QString b64(const QByteArray &a)
{
	return QString::fromLatin1(a.toBase64());
}
QByteArray unb64(const QJsonValue &v)
{
	return QByteArray::fromBase64(v.toString().toLatin1());
}

} // namespace

QJsonObject AppSettings::profileToJson(const ProfileConfig &p)
{
	QJsonObject video{{"base_width", int(p.video.baseWidth)},
			  {"base_height", int(p.video.baseHeight)},
			  {"output_width", int(p.video.outputWidth)},
			  {"output_height", int(p.video.outputHeight)},
			  {"fps_num", int(p.video.fpsNum)},
			  {"fps_den", int(p.video.fpsDen)},
			  {"color_format", p.video.colorFormat},
			  {"color_space", p.video.colorSpace},
			  {"color_range", p.video.colorRange},
			  {"scale_filter", p.video.scaleFilter}};
	QJsonObject audio{{"sample_rate", int(p.audio.sampleRate)},
			  {"channel_setup", p.audio.channelSetup},
			  {"monitoring_device_id", p.audio.monitoringDeviceId},
			  {"monitoring_device_name", p.audio.monitoringDeviceName},
			  {"buffer_floor_ms", p.audio.bufferFloorMs}};
	QJsonObject rec{{"directory", p.recording.directory},
			{"format", p.recording.format},
			{"filename_format", p.recording.filenameFormat},
			{"video_encoder", p.recording.videoEncoderId},
			{"video_encoder_settings", p.recording.videoEncoderSettingsJson},
			{"audio_encoder", p.recording.audioEncoderId},
			{"audio_bitrate_kbps", p.recording.audioBitrateKbps},
			{"tracks", int(p.recording.tracks)}};
	QJsonObject transition{{"type", p.transition.type},
			       {"duration_ms", p.transition.durationMs},
			       {"settings", p.transition.settingsJson}};
	// The stream key is never part of the profile (SecretStore "stream/<service>").
	QJsonObject stream{{"service", p.stream.service},
			   {"server", p.stream.server},
			   {"video_encoder", p.stream.videoEncoderId},
			   {"video_encoder_settings", p.stream.videoEncoderSettingsJson},
			   {"video_bitrate_kbps", p.stream.videoBitrateKbps},
			   {"keyframe_sec", p.stream.keyframeSec},
			   {"audio_encoder", p.stream.audioEncoderId},
			   {"audio_bitrate_kbps", p.stream.audioBitrateKbps},
			   {"live_track", p.stream.liveTrack},
			   {"vod_track", p.stream.vodTrack},
			   {"vod_track_index", p.stream.vodTrackIndex},
			   {"reconnect_retries", p.stream.reconnectRetries},
			   {"reconnect_delay_sec", p.stream.reconnectDelaySec},
			   {"scaled_width", int(p.stream.scaledWidth)},
			   {"scaled_height", int(p.stream.scaledHeight)},
			   {"apply_service_limits", p.stream.applyServiceLimits}};
	return QJsonObject{{"name", p.name},	       {"video", video},   {"audio", audio}, {"recording", rec},
			   {"transition", transition}, {"stream", stream}};
}

ProfileConfig AppSettings::profileFromJson(const QJsonObject &o)
{
	ProfileConfig p;
	p.name = o.value("name").toString(p.name);
	const QJsonObject v = o.value("video").toObject();
	p.video.baseWidth = uint32_t(v.value("base_width").toInt(int(p.video.baseWidth)));
	p.video.baseHeight = uint32_t(v.value("base_height").toInt(int(p.video.baseHeight)));
	p.video.outputWidth = uint32_t(v.value("output_width").toInt(int(p.video.outputWidth)));
	p.video.outputHeight = uint32_t(v.value("output_height").toInt(int(p.video.outputHeight)));
	p.video.fpsNum = uint32_t(v.value("fps_num").toInt(int(p.video.fpsNum)));
	p.video.fpsDen = uint32_t(qMax(1, v.value("fps_den").toInt(int(p.video.fpsDen))));
	p.video.colorFormat = v.value("color_format").toString(p.video.colorFormat);
	p.video.colorSpace = v.value("color_space").toString(p.video.colorSpace);
	p.video.colorRange = v.value("color_range").toString(p.video.colorRange);
	p.video.scaleFilter = v.value("scale_filter").toString(p.video.scaleFilter);

	const QJsonObject a = o.value("audio").toObject();
	p.audio.sampleRate = uint32_t(a.value("sample_rate").toInt(int(p.audio.sampleRate)));
	p.audio.channelSetup = a.value("channel_setup").toString(p.audio.channelSetup);
	p.audio.monitoringDeviceId = a.value("monitoring_device_id").toString(p.audio.monitoringDeviceId);
	p.audio.monitoringDeviceName = a.value("monitoring_device_name").toString(p.audio.monitoringDeviceName);
	p.audio.bufferFloorMs = std::clamp(a.value("buffer_floor_ms").toInt(p.audio.bufferFloorMs), 0, 200);

	const QJsonObject r = o.value("recording").toObject();
	p.recording.directory = r.value("directory").toString(paths::defaultRecordingDir());
	p.recording.format = r.value("format").toString(p.recording.format);
	p.recording.filenameFormat = r.value("filename_format").toString(p.recording.filenameFormat);
	p.recording.videoEncoderId = r.value("video_encoder").toString();
	p.recording.videoEncoderSettingsJson = r.value("video_encoder_settings").toString();
	p.recording.audioEncoderId = r.value("audio_encoder").toString(p.recording.audioEncoderId);
	p.recording.audioBitrateKbps = r.value("audio_bitrate_kbps").toInt(p.recording.audioBitrateKbps);
	p.recording.tracks = uint32_t(r.value("tracks").toInt(int(p.recording.tracks))) & 0x3F;
	if (p.recording.tracks == 0)
		p.recording.tracks = 0x1;

	const QJsonObject t = o.value("transition").toObject();
	p.transition.type = t.value("type").toString(p.transition.type);
	p.transition.durationMs = t.value("duration_ms").toInt(p.transition.durationMs);
	p.transition.settingsJson = t.value("settings").toString();

	const QJsonObject s = o.value("stream").toObject();
	p.stream.service = s.value("service").toString(p.stream.service);
	if (p.stream.service != QLatin1String("twitch") && p.stream.service != QLatin1String("custom"))
		p.stream.service = QStringLiteral("twitch");
	p.stream.server = s.value("server").toString(p.stream.server);
	p.stream.videoEncoderId = s.value("video_encoder").toString();
	p.stream.videoEncoderSettingsJson = s.value("video_encoder_settings").toString();
	p.stream.videoBitrateKbps = qBound(500, s.value("video_bitrate_kbps").toInt(p.stream.videoBitrateKbps), 100000);
	p.stream.keyframeSec = qBound(1, s.value("keyframe_sec").toInt(p.stream.keyframeSec), 10);
	p.stream.audioEncoderId = s.value("audio_encoder").toString(p.stream.audioEncoderId);
	p.stream.audioBitrateKbps = qBound(64, s.value("audio_bitrate_kbps").toInt(p.stream.audioBitrateKbps), 320);
	p.stream.liveTrack = qBound(0, s.value("live_track").toInt(p.stream.liveTrack), 5);
	p.stream.vodTrack = s.value("vod_track").toBool(p.stream.vodTrack);
	p.stream.vodTrackIndex = qBound(0, s.value("vod_track_index").toInt(p.stream.vodTrackIndex), 5);
	p.stream.reconnectRetries = qBound(0, s.value("reconnect_retries").toInt(p.stream.reconnectRetries), 100);
	p.stream.reconnectDelaySec = qBound(1, s.value("reconnect_delay_sec").toInt(p.stream.reconnectDelaySec), 60);
	p.stream.scaledWidth = uint32_t(qMax(0, s.value("scaled_width").toInt(0)));
	p.stream.scaledHeight = uint32_t(qMax(0, s.value("scaled_height").toInt(0)));
	p.stream.applyServiceLimits = s.value("apply_service_limits").toBool(true);
	return p;
}

ProfileConfig AppSettings::defaultProfile()
{
	ProfileConfig p;
	p.name = QStringLiteral("Default");
	p.recording.directory = paths::defaultRecordingDir();
	return p;
}

ProfileConfig &AppSettings::profile()
{
	if (!profiles.contains(activeProfile)) {
		ProfileConfig p = defaultProfile();
		activeProfile = p.name;
		profiles.insert(p.name, p);
	}
	return profiles[activeProfile];
}

const ProfileConfig &AppSettings::profile() const
{
	return const_cast<AppSettings *>(this)->profile();
}

bool AppSettings::load(const QString &file, QString *error)
{
	m_file = file;
	QFile f(file);
	m_existed = f.exists();
	if (!m_existed) {
		profile();
		return true;
	}
	if (!f.open(QIODevice::ReadOnly)) {
		if (error)
			*error = QStringLiteral("Cannot open settings: %1").arg(f.errorString());
		return false;
	}
	QJsonParseError pe;
	const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
	if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
		if (error)
			*error = QStringLiteral("Settings file is not valid JSON (%1); defaults will be used and the "
						"damaged file kept as settings.json.damaged")
					 .arg(pe.errorString());
		f.close();
		QFile::remove(file + QStringLiteral(".damaged"));
		QFile::copy(file, file + QStringLiteral(".damaged"));
		m_existed = false;
		profile();
		return false;
	}
	const QJsonObject root = doc.object();

	const QJsonObject ws = root.value("workspace").toObject();
	workspace.sidebarExpanded = ws.value("sidebar_expanded").toBool(true);
	workspace.page = ws.value("page").toString(workspace.page);
	workspace.windowGeometry = unb64(ws.value("geometry"));
	workspace.windowState = unb64(ws.value("state"));
	const QJsonObject sp = ws.value("splitters").toObject();
	for (auto it = sp.begin(); it != sp.end(); ++it)
		workspace.splitters.insert(it.key(), unb64(it.value()));
	const QJsonObject panels = ws.value("panels").toObject();
	for (auto it = panels.begin(); it != panels.end(); ++it)
		workspace.panels.insert(it.key(), it.value().toBool(true));
	workspace.broadcastPreset = ws.value("broadcast_preset").toString(workspace.broadcastPreset);
	workspace.broadcastSideTab = ws.value("broadcast_side_tab").toString(workspace.broadcastSideTab);
	workspace.reducedMotion = ws.value("reduced_motion").toString(workspace.reducedMotion);
	workspace.lowImpactMode = ws.value("low_impact_mode").toBool(false);
	workspace.previewEnabled = ws.value("preview_enabled").toBool(true);
	workspace.safeAreas = ws.value("safe_areas").toBool(false);
	workspace.previewZoom = ws.value("preview_zoom").toString(workspace.previewZoom);
	workspace.studioMode = ws.value("studio_mode").toBool(false);
	workspace.sceneView = ws.value("scene_view").toString() == QLatin1String("list") ? QStringLiteral("list")
										: QStringLiteral("cards");
	workspace.automationView = ws.value("automation_view").toString() == QLatin1String("list") ? QStringLiteral("list")
												      : QStringLiteral("flow");

	const QJsonObject profs = root.value("profiles").toObject();
	for (auto it = profs.begin(); it != profs.end(); ++it)
		profiles.insert(it.key(), profileFromJson(it.value().toObject()));
	activeProfile = root.value("active_profile").toString();
	activeCollection = root.value("active_collection").toString();
	onboardingComplete = root.value("onboarding_complete").toBool(false);
	const QJsonObject conn = root.value("connections").toObject();
	twitchClientId = conn.value("twitch_client_id").toString().trimmed();
	twitchScopeGroups.clear();
	for (const QJsonValue &v : conn.value("twitch_scope_groups").toArray())
		twitchScopeGroups.append(v.toString());
	const QJsonObject adv = root.value("advanced").toObject();
	browserHwAccel = adv.value("browser_hw_accel").toBool(true);
	spindleDbPath = root.value("music").toObject().value("spindle_db_path").toString();
	mixerPrefs = root.value("mixer").toObject();
	const QJsonObject hk = root.value("hotkeys").toObject();
	globalHotkeys = hk.value("enabled").toBool(false);
	hotkeyBindings.clear();
	const QJsonObject keys = hk.value("bindings").toObject();
	for (auto it = keys.begin(); it != keys.end(); ++it)
		if (!it.value().toString().isEmpty())
			hotkeyBindings.insert(it.key(), it.value().toString());
	profile();
	return true;
}

bool AppSettings::save(QString *error) const
{
	QJsonObject sp;
	for (auto it = workspace.splitters.begin(); it != workspace.splitters.end(); ++it)
		sp.insert(it.key(), b64(it.value()));
	QJsonObject panelsJson;
	for (auto it = workspace.panels.begin(); it != workspace.panels.end(); ++it)
		panelsJson.insert(it.key(), it.value());
	QJsonObject ws{{"sidebar_expanded", workspace.sidebarExpanded},
		       {"page", workspace.page},
		       {"geometry", b64(workspace.windowGeometry)},
		       {"state", b64(workspace.windowState)},
		       {"splitters", sp},
		       {"reduced_motion", workspace.reducedMotion},
		       {"low_impact_mode", workspace.lowImpactMode},
		       {"preview_enabled", workspace.previewEnabled},
		       {"safe_areas", workspace.safeAreas},
		       {"preview_zoom", workspace.previewZoom},
		       {"studio_mode", workspace.studioMode},
		       {"scene_view", workspace.sceneView},
		       {"automation_view", workspace.automationView},
		       {"panels", panelsJson},
		       {"broadcast_preset", workspace.broadcastPreset},
		       {"broadcast_side_tab", workspace.broadcastSideTab}};
	QJsonObject profs;
	for (auto it = profiles.begin(); it != profiles.end(); ++it)
		profs.insert(it.key(), profileToJson(it.value()));
	QJsonObject hotkeyJson;
	for (auto it = hotkeyBindings.begin(); it != hotkeyBindings.end(); ++it)
		hotkeyJson.insert(it.key(), it.value());
	QJsonObject root{{"schema", kSchemaVersion},
			 {"app", "Spindle Studio"},
			 {"workspace", ws},
			 {"profiles", profs},
			 {"active_profile", activeProfile},
			 {"active_collection", activeCollection},
			 {"onboarding_complete", onboardingComplete},
			 {"connections", QJsonObject{{"twitch_client_id", twitchClientId},
						     {"twitch_scope_groups", QJsonArray::fromStringList(twitchScopeGroups)}}},
			 {"advanced", QJsonObject{{"browser_hw_accel", browserHwAccel}}},
			 {"music", QJsonObject{{"spindle_db_path", spindleDbPath}}},
			 {"mixer", mixerPrefs},
			 {"hotkeys", QJsonObject{{"enabled", globalHotkeys}, {"bindings", hotkeyJson}}}};

	QSaveFile f(m_file.isEmpty() ? paths::settingsFile() : m_file);
	if (!f.open(QIODevice::WriteOnly)) {
		if (error)
			*error = f.errorString();
		return false;
	}
	f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
	if (!f.commit()) {
		if (error)
			*error = f.errorString();
		return false;
	}
	return true;
}

bool reducedMotionActive(const WorkspacePrefs &prefs)
{
	if (prefs.reducedMotion == QLatin1String("on"))
		return true;
	if (prefs.reducedMotion == QLatin1String("off"))
		return false;
	BOOL animations = TRUE;
	if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0))
		return !animations;
	return false;
}

} // namespace spindle

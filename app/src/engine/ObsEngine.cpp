// SPDX-License-Identifier: GPL-2.0-or-later
//
// libobs adapter. Collection save/load mirrors the upstream OBS Studio
// frontend format (frontend/widgets/OBSBasic_SceneCollections.cpp, GPL-2.0+)
// so collections round-trip with OBS Studio 33.
//
// Portions follow OBS Studio code: the collection format above and the
// scene-data teardown sequence of OBSBasic::ClearSceneData.
// OBS Studio: Copyright (C) 2023 by Lain Bailey <lain@obsproject.com> and
// the OBS Studio contributors, GPL-2.0-or-later. See NOTICE.
#include "engine/ObsEngine.hpp"

#include "core/Log.hpp"
#include "engine/ObsAudioMeter.hpp"
#include "engine/ObsPreview.hpp"
#include "engine/ObsPropertiesDialog.hpp"
#include "engine/ObsBrowserEvents.hpp"

#include <obs-audio-controls.h>
#include <obs-missing-files.h>
#include <graphics/vec2.h>
#include <media-io/video-io.h>
#include <util/platform.h>
#include <util/profiler.h>

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>

#include <windows.h>

namespace spindle::engine {

QString BroadcastEngine::stopOutputsFirstText() const
{
	const StreamPhase sp = streamingStatus().phase;
	const bool streaming = sp != StreamPhase::Idle && sp != StreamPhase::Failed;
	const OutputPhase rp = recordingStatus().phase;
	const bool recording = rp != OutputPhase::Inactive && rp != OutputPhase::Failed;
	if (streaming && recording)
		return QStringLiteral("Stop streaming and recording");
	if (streaming)
		return QStringLiteral("Stop streaming");
	if (recording)
		return QStringLiteral("Stop recording");
	return outputsActive() ? QStringLiteral("Stop streaming and recording") : QString();
}

namespace {

// Recording needs at least this much free space to start.
constexpr qint64 kMinRecordFreeBytes = 512LL * 1024 * 1024;

std::atomic<bool> g_qaFreeSpaceOn{false};
std::atomic<qint64> g_qaFreeSpace{0};

// Bytes this user may still write on the drive holding path; -1 when Windows
// cannot tell. (libobs' os_get_free_disk_space answers 0 for both a full
// drive and an error, so a full drive used to pass the check.)
qint64 freeBytesFor(const QString &path)
{
	if (g_qaFreeSpaceOn.load())
		return g_qaFreeSpace.load();
	ULARGE_INTEGER avail{};
	const QString native = QDir::toNativeSeparators(path);
	if (!GetDiskFreeSpaceExW(reinterpret_cast<const wchar_t *>(native.utf16()), &avail, nullptr, nullptr))
		return -1;
	return qint64(std::min<quint64>(avail.QuadPart, quint64(std::numeric_limits<qint64>::max())));
}
} // namespace

void ObsEngine::qaOverrideFreeSpace(bool enabled, qint64 bytes)
{
	g_qaFreeSpace.store(bytes);
	g_qaFreeSpaceOn.store(enabled);
}

namespace {

// A saved scene or group with each held item's visibility set to the state
// its temporary change is to end on (holdSavedVisibility).
void applyVisibilityHolds(obs_data_t *sceneData, const char *uuid, const QHash<QString, bool> &holds)
{
	OBSDataAutoRelease settings = obs_data_get_obj(sceneData, "settings");
	if (!settings)
		return;
	OBSDataArrayAutoRelease items = obs_data_get_array(settings, "items");
	if (!items)
		return;
	const QString prefix = QString::fromUtf8(uuid ? uuid : "") + QLatin1Char('#');
	const size_t count = obs_data_array_count(items);
	for (size_t i = 0; i < count; ++i) {
		OBSDataAutoRelease item = obs_data_array_item(items, i);
		const auto held = holds.constFind(prefix + QString::number(obs_data_get_int(item, "id")));
		if (held != holds.constEnd())
			obs_data_set_bool(item, "visible", held.value());
	}
}

// Core modules Spindle Studio loads. Everything else that ships in the
// upstream build (frontend-tools, obs-websocket, obs-vst, decklink/aja output
// UIs, vlc-video, obs-webrtc, ...) is skipped: those either need the OBS
// frontend, open network listeners, or are not reviewed for Spindle Studio.
// rtmp-services (Stage 2) provides the Twitch and custom RTMP services; the
// build turns its startup services.json update check off
// (ENABLE_SERVICE_UPDATES=OFF), so loading it makes no network request.
// obs-browser (Stage 2) provides browser sources (CEF). Its cache and profile
// live in Spindle Studio's own module config folder, never OBS Studio's.
// Without OBS Studio's frontend its page-control API is reduced to the
// read-only level (see clampBrowserControl). libobs does not create sources of unregistered
// types, so stripUnavailable()/restoreUnavailable() carry them (and their
// scene items and filters) through load and save as opaque JSON.
const char *const kAllowedModules[] = {
	"image-source", "obs-ffmpeg",  "obs-nvenc",   "obs-x264",   "obs-outputs",    "obs-filters",
	"obs-transitions", "win-dshow", "win-wasapi", "obs-text", "text-freetype2", "nv-filters",
	"rtmp-services", "obs-browser",
};
const char *const kWinCaptureModule = "win-capture";

// Optional modules Spindle Studio builds itself (scripts/build-tonearm.ps1)
// and loads only from its own spindle-plugins folder next to bin/ - never from
// OBS Studio's plugin folders. Only these names are accepted there.
const char *const kSpindlePlugins[] = {"tonearm"};

// Source types offered in "Add source". Unversioned ids; resolved to the
// newest registered version at runtime.
struct OfferedType {
	const char *id;
	bool capture; // provided by win-capture
};
const OfferedType kOfferedTypes[] = {
	{"color_source", false},         {"image_source", false},          {"slideshow", false},
	{"ffmpeg_source", false},        {"text_gdiplus", false},          {"monitor_capture", true},
	{"window_capture", true},        {"game_capture", true},           {"dshow_input", false},
	{"wasapi_input_capture", false}, {"wasapi_output_capture", false}, {"wasapi_process_output_capture", false},
	{"browser_source", false},       {"spindle_test_pattern", false},  {"tonearm_now_playing", false},
};

const char *const kGlobalAudioKeys[6] = {"DesktopAudioDevice1", "DesktopAudioDevice2", "AuxAudioDevice1",
					  "AuxAudioDevice2",     "AuxAudioDevice3",     "AuxAudioDevice4"};

// Top-level collection keys Spindle writes itself; everything else is
// preserved verbatim.
const char *const kOwnedCollectionKeys[] = {
	"name",          "sources",          "groups",          "scene_order",     "current_scene",
	"current_program_scene", "current_transition", "transition_duration", "transitions", "version", "resolution",
	"spindle",       "DesktopAudioDevice1", "DesktopAudioDevice2", "AuxAudioDevice1", "AuxAudioDevice2",
	"AuxAudioDevice3", "AuxAudioDevice4",
};

QString qstr(const char *s)
{
	return s ? QString::fromUtf8(s) : QString();
}

// The type id libobs uses to instantiate a saved source or filter.
QString savedTypeOf(obs_data_t *obj)
{
	const QString v = qstr(obs_data_get_string(obj, "versioned_id"));
	return v.isEmpty() ? qstr(obs_data_get_string(obj, "id")) : v;
}

video_format toVideoFormat(const QString &s)
{
	if (s == QLatin1String("I420"))
		return VIDEO_FORMAT_I420;
	if (s == QLatin1String("I444"))
		return VIDEO_FORMAT_I444;
	if (s == QLatin1String("P010"))
		return VIDEO_FORMAT_P010;
	if (s == QLatin1String("BGRA"))
		return VIDEO_FORMAT_BGRA;
	return VIDEO_FORMAT_NV12;
}

video_colorspace toColorspace(const QString &s)
{
	if (s == QLatin1String("601"))
		return VIDEO_CS_601;
	if (s == QLatin1String("sRGB"))
		return VIDEO_CS_SRGB;
	if (s == QLatin1String("2100PQ"))
		return VIDEO_CS_2100_PQ;
	if (s == QLatin1String("2100HLG"))
		return VIDEO_CS_2100_HLG;
	return VIDEO_CS_709;
}

obs_scale_type toScaleType(const QString &s)
{
	if (s == QLatin1String("bilinear"))
		return OBS_SCALE_BILINEAR;
	if (s == QLatin1String("lanczos"))
		return OBS_SCALE_LANCZOS;
	if (s == QLatin1String("area"))
		return OBS_SCALE_AREA;
	return OBS_SCALE_BICUBIC;
}

QString videoResetError(int code)
{
	switch (code) {
	case OBS_VIDEO_NOT_SUPPORTED:
		return QStringLiteral("The graphics adapter or driver does not support Direct3D 11 for this configuration.");
	case OBS_VIDEO_INVALID_PARAM:
		return QStringLiteral("The video settings are invalid (check resolution and frame rate).");
	case OBS_VIDEO_CURRENTLY_ACTIVE:
		return QStringLiteral("Video settings cannot change while an output is active.");
	case OBS_VIDEO_MODULE_NOT_FOUND:
		return QStringLiteral("The Direct3D 11 renderer module could not be found next to the executable.");
	default:
		return QStringLiteral("Video initialisation failed (code %1).").arg(code);
	}
}

QString outputStopError(int code, const char *lastError)
{
	QString detail = qstr(lastError);
	QString base;
	switch (code) {
	case OBS_OUTPUT_BAD_PATH:
		base = QStringLiteral("The recording path is invalid or not writable.");
		break;
	case OBS_OUTPUT_NO_SPACE:
		base = QStringLiteral("The disk is full.");
		break;
	case OBS_OUTPUT_ENCODE_ERROR:
		base = QStringLiteral("The encoder reported an error.");
		break;
	case OBS_OUTPUT_UNSUPPORTED:
		base = QStringLiteral("The selected format or encoder combination is not supported.");
		break;
	default:
		base = QStringLiteral("Recording stopped unexpectedly (code %1).").arg(code);
		break;
	}
	return detail.isEmpty() ? base : base + QStringLiteral(" ") + detail;
}

// --- Win32 helpers for the game-capture hook guard ------------------------

bool fileVersion(const std::wstring &path, uint64_t *out)
{
	DWORD handle = 0;
	DWORD size = GetFileVersionInfoSizeW(path.c_str(), &handle);
	if (!size)
		return false;
	std::vector<BYTE> buf(size);
	if (!GetFileVersionInfoW(path.c_str(), 0, size, buf.data()))
		return false;
	VS_FIXEDFILEINFO *info = nullptr;
	UINT len = 0;
	if (!VerQueryValueW(buf.data(), L"\\", reinterpret_cast<void **>(&info), &len) || !info)
		return false;
	*out = (uint64_t(info->dwFileVersionMS) << 32) | info->dwFileVersionLS;
	return true;
}

bool fileExists(const std::wstring &path)
{
	DWORD attr = GetFileAttributesW(path.c_str());
	return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool vulkanLayerRegistered(const std::wstring &jsonPath, bool b64)
{
	const wchar_t *key = L"SOFTWARE\\Khronos\\Vulkan\\ImplicitLayers";
	DWORD flags = RRF_RT_REG_DWORD | (b64 ? RRF_SUBKEY_WOW6464KEY : RRF_SUBKEY_WOW6432KEY);
	DWORD value = 0;
	DWORD size = sizeof(value);
	if (RegGetValueW(HKEY_LOCAL_MACHINE, key, jsonPath.c_str(), flags, nullptr, &value, &size) == ERROR_SUCCESS)
		return true;
	size = sizeof(value);
	return RegGetValueW(HKEY_CURRENT_USER, key, jsonPath.c_str(), flags, nullptr, &value, &size) == ERROR_SUCCESS;
}

bool processElevated()
{
	HANDLE token = nullptr;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
		return false;
	TOKEN_ELEVATION elevation = {};
	DWORD size = 0;
	bool elevated = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) &&
			elevation.TokenIsElevated;
	CloseHandle(token);
	return elevated;
}

struct ItemCollector {
	QVector<obs_sceneitem_t *> items;
};

} // namespace

// ---------------------------------------------------------------------------

ObsEngine::ObsEngine(const QString &moduleConfigDir, QObject *parent)
	: BroadcastEngine(parent),
	  m_moduleConfigDir(moduleConfigDir)
{
	qRegisterMetaType<spindle::engine::OutputStatus>();
	// Anything that can add, remove or repoint a file is followed by a
	// (fenced, coalesced) missing-media scan.
	auto scan = [this]() { requestMissingScan(); };
	connect(this, &BroadcastEngine::sceneItemsChanged, this, scan);
	connect(this, &BroadcastEngine::filtersChanged, this, scan);
	connect(this, &BroadcastEngine::transitionsChanged, this, scan);
	auto pacing = [this]() { updateFramePacing(); };
	connect(this, &BroadcastEngine::recordingStatusChanged, this, pacing);
	connect(this, &BroadcastEngine::streamingStatusChanged, this, pacing);
}

ObsEngine::~ObsEngine()
{
	shutdown();
}

bool ObsEngine::onMainThread() const
{
	return QThread::currentThread() == thread();
}

QString ObsEngine::description() const
{
	return QStringLiteral("libobs %1 · Direct3D 11").arg(qstr(obs_get_version_string()));
}

bool ObsEngine::start(const ProfileConfig &profile, QString *error)
{
	if (m_started)
		return true;

	m_health = EngineHealth::Starting;

	// The same timings OBS Studio records (and prints at exit), so the two
	// can be compared from their logs.
	profiler_start();
	m_profilerNames = profiler_name_store_create();
	if (!obs_startup("en-US", QDir::toNativeSeparators(m_moduleConfigDir).toUtf8().constData(), m_profilerNames)) {
		profiler_stop();
		profiler_free();
		profiler_name_store_free(m_profilerNames);
		m_profilerNames = nullptr;
		m_health = EngineHealth::Failed;
		if (error)
			*error = QStringLiteral("libobs failed to start.");
		return false;
	}
	m_started = true;

	obs_audio_info2 ai = {};
	ai.samples_per_sec = profile.audio.sampleRate;
	ai.speakers = profile.audio.channelSetup == QLatin1String("Mono") ? SPEAKERS_MONO : SPEAKERS_STEREO;
	if (!obs_reset_audio2(&ai)) {
		m_health = EngineHealth::Failed;
		if (error)
			*error = QStringLiteral("Audio subsystem failed to initialise.");
		return false;
	}
	// A minimum of audio buffering from the start, so a media sound is never
	// mixed a tick late (S4-04; ObsAudioFloor.cpp).
	m_audioFloor = ObsAudioFloor::start(profile.audio.bufferFloorMs, ai.samples_per_sec, int(ai.speakers));
	if (m_audioFloor)
		settleAudioFloor(0);
	else
		log::info("[engine] no audio buffering floor: libobs adds buffering only when a source runs late");

	int rc = resetVideo(profile.video);
	if (rc != OBS_VIDEO_SUCCESS) {
		m_health = EngineHealth::Failed;
		if (error)
			*error = videoResetError(rc);
		return false;
	}

	QString monitorError;
	applyMonitoringDevice(profile.audio, &monitorError);

	QString moduleError;
	if (!loadModules(&moduleError)) {
		m_health = EngineHealth::Failed;
		if (error)
			*error = moduleError;
		return false;
	}

	// Map unversioned source ids to the newest non-deprecated registered id.
	const char *id = nullptr;
	const char *unversioned = nullptr;
	for (size_t i = 0; obs_enum_input_types2(i, &id, &unversioned); i++) {
		const QString key = qstr(unversioned ? unversioned : id);
		const bool deprecated = obs_get_source_output_flags(id) & OBS_SOURCE_DEPRECATED;
		if (!m_typeIdByUnversioned.contains(key) || !deprecated)
			m_typeIdByUnversioned.insert(key, qstr(id));
	}

	m_transitionConfig = profile.transition;
	initBuiltinTransitions();
	applyTransition(profile.transition);

	signal_handler_t *sh = obs_get_signal_handler();
	m_globalSignals.emplace_back(sh, "source_create", &ObsEngine::onSourceCreate, this);
	m_globalSignals.emplace_back(sh, "source_remove", &ObsEngine::onSourceRemove, this);
	m_globalSignals.emplace_back(sh, "source_rename", &ObsEngine::onSourceRename, this);

	m_cpuInfo = os_cpu_usage_info_start();
	m_health = m_failedModules.isEmpty() ? EngineHealth::Ready : EngineHealth::Degraded;
	log::info("[engine] started: %s, modules: %s", description().toUtf8().constData(),
		  m_loadedModules.join(QStringLiteral(", ")).toUtf8().constData());
	return true;
}

bool ObsEngine::hookGuardAllowsWinCapture(QString *reason) const
{
	// win-capture's init_hook_files() copies graphics-hook DLLs into
	// %ProgramData%\obs-studio-hook when the bundled hook is newer (or the
	// files are missing) and registers Vulkan layer keys when absent. Those
	// files belong to the user's OBS Studio install, so win-capture is only
	// loaded when that code path is a guaranteed no-op.
	if (processElevated()) {
		*reason = QStringLiteral("Spindle Studio is running elevated; capture modules stay off so the shared "
					 "OBS hook folder permissions are not modified.");
		return false;
	}

	const QString programData = qEnvironmentVariable("ProgramData", QStringLiteral("C:\\ProgramData"));
	const std::wstring hookDir = QDir::toNativeSeparators(programData + QStringLiteral("/obs-studio-hook/")).toStdWString();
	const std::wstring srcDir = QDir::toNativeSeparators(QDir::cleanPath(QDir::currentPath() +
									  QStringLiteral("/../../core/win-capture/data/")) +
							      QStringLiteral("/"))
					    .toStdWString();

	for (int bits : {64, 32}) {
		const std::wstring suffix = std::to_wstring(bits);
		const std::wstring srcDll = srcDir + L"graphics-hook" + suffix + L".dll";
		const std::wstring srcJson = srcDir + L"obs-vulkan" + suffix + L".json";
		const std::wstring dstDll = hookDir + L"graphics-hook" + suffix + L".dll";
		const std::wstring dstJson = hookDir + L"obs-vulkan" + suffix + L".json";

		if (!fileExists(srcDll) || !fileExists(srcJson))
			continue; // win-capture bails out before touching anything

		if (!fileExists(dstDll) || !fileExists(dstJson)) {
			*reason = QStringLiteral("OBS Studio's shared game-capture hook (%1-bit) is not installed in "
						 "%ProgramData%\\obs-studio-hook; loading capture would install it.")
					  .arg(bits);
			return false;
		}

		uint64_t srcVer = 0, dstVer = 0;
		if (!fileVersion(srcDll, &srcVer) || !fileVersion(dstDll, &dstVer))
			continue; // version unreadable: win-capture returns without copying
		if (dstVer < srcVer) {
			*reason = QStringLiteral("This build's game-capture hook is newer than the one OBS Studio "
						 "installed; loading capture would replace OBS Studio's files.");
			return false;
		}
		if ((dstVer >> 48) > (srcVer >> 48))
			continue; // hook not used, nothing written

		if (!vulkanLayerRegistered(dstJson, bits == 64)) {
			*reason = QStringLiteral("The OBS Vulkan capture layer is not registered; loading capture "
						 "would add registry keys.");
			return false;
		}
	}
	return true;
}

bool ObsEngine::loadModules(QString *error)
{
	for (const char *name : kAllowedModules)
		obs_add_safe_module(name);

	// Read by obs-browser in obs_module_load (shared-texture rendering).
	OBSDataAutoRelease priv = obs_data_create();
	obs_data_set_bool(priv, "BrowserHWAccel", m_browserHwAccel);
	obs_apply_private_data(priv);

	registerSpindleSources();

	QString reason;
	m_winCaptureAllowed = hookGuardAllowsWinCapture(&reason);
	if (m_winCaptureAllowed) {
		obs_add_safe_module(kWinCaptureModule);
	} else {
		m_winCaptureNote = reason;
		log::warn("[engine] win-capture not loaded: %s", reason.toUtf8().constData());
	}

	const bool allOk = obs_load_core_modules();
	loadSpindlePlugins();
	obs_log_loaded_modules();
	obs_post_load_modules();

	QStringList loaded;
	obs_enum_modules(
		[](void *param, obs_module_t *module) {
			auto *list = static_cast<QStringList *>(param);
			list->append(qstr(obs_get_module_file_name(module)));
		},
		&loaded);
	loaded.sort();
	m_loadedModules = loaded;

	for (const char *name : kAllowedModules) {
		bool found = false;
		for (const QString &m : loaded)
			if (m.startsWith(QLatin1String(name) + QLatin1Char('.')) || m == QLatin1String(name))
				found = true;
		if (!found && QLatin1String(name) != QLatin1String("nv-filters"))
			m_failedModules.append(QLatin1String(name));
	}
	if (!allOk)
		log::warn("[engine] one or more core modules failed to load");

	if (loaded.isEmpty()) {
		if (error)
			*error = QStringLiteral("No engine modules could be loaded. Is the working directory the "
						"executable folder?");
		return false;
	}
	return true;
}

void ObsEngine::loadSpindlePlugins()
{
	const QDir root(QDir::current().absoluteFilePath(QStringLiteral("../../spindle-plugins")));
	const QString bin = root.absoluteFilePath(QStringLiteral("64bit"));
	bool any = false;
	for (const char *name : kSpindlePlugins)
		if (QFileInfo::exists(QDir(bin).filePath(QLatin1String(name) + QStringLiteral(".dll")))) {
			obs_add_safe_module(name);
			any = true;
		}
	if (!any) {
		log::info("[engine] no optional Spindle plugins installed (run scripts/build-tonearm.ps1 for Tonearm)");
		return;
	}
	const QByteArray binPath = QDir::cleanPath(bin).toUtf8();
	const QByteArray dataPath = (QDir::cleanPath(root.absoluteFilePath(QStringLiteral("data"))) +
				     QStringLiteral("/%module%"))
					    .toUtf8();
	obs_runtime_module_info info = {};
	info.path_info.binary = binPath.constData();
	info.path_info.data = dataPath.constData();
	info.type = OBS_MODULE_TYPE_PLUGIN;
	info.name = "spindle-plugins";
	obs_module_failure_info failures = {};
	obs_load_plugins(&info, &failures);
	for (size_t i = 0; i < failures.count; ++i) {
		log::warn("[engine] optional plugin failed to load: %s", failures.failed_modules[i]);
		m_failedModules.append(QString::fromUtf8(failures.failed_modules[i]));
	}
	obs_module_failure_info_free(&failures);
}

int ObsEngine::resetVideo(const VideoConfig &video)
{
	obs_video_info ovi = {};
	ovi.graphics_module = SPINDLE_DL_D3D11;
	ovi.fps_num = video.fpsNum ? video.fpsNum : 60;
	ovi.fps_den = video.fpsDen ? video.fpsDen : 1;
	ovi.base_width = video.baseWidth;
	ovi.base_height = video.baseHeight;
	ovi.output_width = video.outputWidth;
	ovi.output_height = video.outputHeight;
	ovi.output_format = toVideoFormat(video.colorFormat);
	ovi.colorspace = toColorspace(video.colorSpace);
	ovi.range = video.colorRange == QLatin1String("Full") ? VIDEO_RANGE_FULL : VIDEO_RANGE_PARTIAL;
	ovi.adapter = 0;
	ovi.gpu_conversion = true;
	ovi.scale_type = toScaleType(video.scaleFilter);
	return obs_reset_video(&ovi);
}

bool ObsEngine::applyVideo(const VideoConfig &video, QString *error)
{
	if (outputsActive()) {
		if (error)
			*error = videoResetError(OBS_VIDEO_CURRENTLY_ACTIVE);
		return false;
	}
	for (const auto &p : m_previews)
		if (p)
			p->destroyDisplay();
	const int rc = resetVideo(video);
	for (const auto &p : m_previews)
		if (p)
			p->createDisplay();
	if (rc != OBS_VIDEO_SUCCESS) {
		if (error)
			*error = videoResetError(rc);
		return false;
	}
	for (const auto &t : m_transitions)
		if (t.source)
			obs_transition_set_size(t.source, video.baseWidth, video.baseHeight);
	emit videoConfigChanged();
	return true;
}

bool ObsEngine::applyMonitoringDevice(const AudioConfig &audio, QString *error)
{
	const QByteArray name = audio.monitoringDeviceName.toUtf8();
	const QByteArray id = audio.monitoringDeviceId.toUtf8();
	if (!obs_set_audio_monitoring_device(name.constData(), id.constData())) {
		if (error)
			*error = QStringLiteral("The monitoring device could not be selected.");
		return false;
	}
	return true;
}

// Profile transition (contracts before 1.7). Maps onto the named list: Fade
// and Cut select the built-ins; any other type becomes (or updates) a named
// transition called after its type.
void ObsEngine::applyTransition(const TransitionConfig &transition)
{
	m_transitionConfig = transition;
	if (!m_started && m_transitions.empty())
		return;
	if (transition.durationMs > 0)
		m_transitionDurationMs = std::clamp(transition.durationMs, 50, 20000);
	QString name;
	if (transition.type == QLatin1String("cut_transition")) {
		name = QStringLiteral("Cut");
	} else if (transition.type.isEmpty() || transition.type == QLatin1String("fade_transition")) {
		name = QStringLiteral("Fade");
	} else {
		name = qstr(obs_source_get_display_name(transition.type.toUtf8().constData()));
		if (name.isEmpty())
			name = transition.type;
		NamedTransition *existing = findTransition(name);
		if (existing && existing->source &&
		    qstr(obs_source_get_id(existing->source)) == transition.type) {
			if (!transition.settingsJson.isEmpty())
				updateTransitionSettings(name, transition.settingsJson, nullptr);
		} else {
			name = uniqueTransitionName(name);
			if (!addTransition(transition.type, name, transition.settingsJson, nullptr))
				name = QStringLiteral("Fade");
		}
	}
	setCurrentTransition(name, nullptr);
	emit transitionsChanged();
}

// libobs asks Windows for a 1 ms timer (timeBeginPeriod in its DllMain) and
// paces the video thread with Sleep. Windows 11 ignores that request while
// none of the process's windows is visible (minimized, fully covered, on
// another virtual desktop), so every Sleep then lasts a whole 15.6 ms tick:
// frame intervals scatter (8 % within 2 % of 16.7 ms at 60 fps, against
// 99 % with the timer) and a preview present that waits in the driver can
// hold the graphics thread for 14 ms. A broadcast must not depend on whether
// its window is on screen, so while an output starts, runs or stops the
// process opts out of that throttling; otherwise Windows decides again, which
// saves power when Spindle sits hidden with nothing going out. Before
// Windows 11 the flag is unknown and the call fails harmlessly (the request
// was always honoured there).
void ObsEngine::updateFramePacing()
{
	const OutputPhase rec = m_recStatus.phase;
	const StreamPhase stream = m_streamStatus.phase;
	const bool busy = rec == OutputPhase::Starting || rec == OutputPhase::Active || rec == OutputPhase::Stopping ||
			  stream == StreamPhase::Connecting || stream == StreamPhase::Live ||
			  stream == StreamPhase::Reconnecting || stream == StreamPhase::Stopping;
	if (busy == m_preciseTimerHeld)
		return;
	PROCESS_POWER_THROTTLING_STATE state = {};
	state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
	// Held: the mechanism is controlled (ControlMask) and off (StateMask 0).
	// Released: neither bit, so the system manages it again.
	state.ControlMask = busy ? PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION : 0;
	state.StateMask = 0;
	if (!SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state))) {
		static bool reported = false;
		if (!reported) {
			reported = true;
			log::info("[engine] frame pacing: this Windows does not offer the timer-resolution opt-out "
				  "(error %lu); the 1 ms timer stays under Windows' control",
				  GetLastError());
		}
		return;
	}
	m_preciseTimerHeld = busy;
	log::info("[engine] frame pacing: %s", busy ? "1 ms timer kept while outputs run, even with the window hidden"
						     : "timer resolution back under Windows' control");
}

bool ObsEngine::outputsActive() const
{
	return (m_recOutput && obs_output_active(m_recOutput)) ||
	       (m_streamOutput && (obs_output_active(m_streamOutput) || obs_output_reconnecting(m_streamOutput)));
}

void ObsEngine::settleAudioFloor(int attempt)
{
	// The floor is given on the audio thread right after a mix; libobs takes it
	// in the next one, 21 ms later. The private source is kept a moment longer
	// than that, then released.
	QTimer::singleShot(attempt < 0 ? 500 : 50, this, [this, attempt]() {
		if (!m_audioFloor)
			return;
		if (attempt >= 0 && !m_audioFloor->settled() && attempt < 60) {
			settleAudioFloor(attempt + 1);
			return;
		}
		if (attempt >= 0) {
			settleAudioFloor(-1);
			return;
		}
		log::info("[engine] %s", qPrintable(m_audioFloor->summary()));
		m_audioFloor.reset();
	});
}

void ObsEngine::shutdown()
{
	if (!m_started || m_shuttingDown)
		return;
	m_shuttingDown = true;
	m_audioFloor.reset();

	stopStreamForShutdown();
	if (m_recOutput && obs_output_active(m_recOutput)) {
		obs_output_stop(m_recOutput);
		QElapsedTimer t;
		t.start();
		while (obs_output_active(m_recOutput) && t.elapsed() < 10000)
			os_sleep_ms(50);
		if (obs_output_active(m_recOutput))
			obs_output_force_stop(m_recOutput);
	}

	for (const auto &p : m_previews)
		if (p)
			p->destroyDisplay();
	m_previews.clear();

	m_globalSignals.clear();
	m_sceneSignals.clear();
	m_audioSignals.clear();
	m_meters.clear();
	releaseRecording();
	releaseStream();

	if (m_transition)
		obs_transition_set(m_transition, nullptr);
	for (const auto &t : m_transitions)
		if (t.source)
			obs_transition_set(t.source, nullptr);
	for (uint32_t ch = 0; ch < MAX_CHANNELS; ch++)
		obs_set_output_source(ch, nullptr);
	m_transitionStopSignal.Disconnect();
	m_transition = nullptr;
	m_transitions.clear();
	m_opaqueTransitions.clear();

	setPreviewSource(nullptr);
	m_studioMode = false;
	m_sceneOrder.clear();
	m_currentScene = nullptr;
	m_collectionExtras = nullptr;

	m_opaqueSources.clear();
	m_opaqueItems.clear();
	m_opaqueFilters.clear();
	m_opaqueGlobal.clear();

	auto removeAll = [](void *, obs_source_t *source) {
		obs_source_remove(source);
		return true;
	};
	obs_enum_scenes(removeAll, nullptr);
	obs_enum_sources(removeAll, nullptr);
	// Sources are destroyed asynchronously. Loading the next collection
	// before they are gone makes libobs rename the new ones ("Name 2").
	obs_wait_for_destroy_queue();
	int leftovers = 0;
	obs_enum_sources(
		[](void *param, obs_source_t *source) {
			++*static_cast<int *>(param);
			log::warn("[collection] source still alive after clear: '%s'", obs_source_get_name(source));
			return true;
		},
		&leftovers);

	m_transitionStopSignal.Disconnect();
	m_transition = nullptr;

	if (m_cpuInfo) {
		os_cpu_usage_info_destroy(m_cpuInfo);
		m_cpuInfo = nullptr;
	}

	obs_shutdown();
	m_started = false;
	m_health = EngineHealth::Stopped;
	if (m_profilerNames) {
		// Printed after libobs is gone, while the names still exist.
		profiler_stop();
		profiler_snapshot_t *snap = profile_snapshot_create();
		profiler_print(snap);
		profiler_print_time_between_calls(snap);
		profile_snapshot_free(snap);
		profiler_free();
		profiler_name_store_free(m_profilerNames);
		m_profilerNames = nullptr;
	}
	log::info("[engine] shut down");
}

// --- signal trampolines ---------------------------------------------------

namespace {
// Shared by collection load, addSource and live updates: see clampBrowserControl.
bool clampBrowserLevel(obs_data_t *settings, const char *name)
{
	return browser::clampControlLevel(settings, name);
}

bool isBrowserSource(obs_source_t *source)
{
	return browser::isBrowserSource(source);
}
} // namespace

// A properties dialog or settings merge can raise the level after creation;
// lower it again straight away, in the same call, so the page never runs a
// script with the higher level. The update this makes signals "update"
// again on this thread; that nested call is ignored, so the handler never
// recurses into itself whatever the settings say.
void ObsEngine::onBrowserUpdate(void *, calldata_t *cd)
{
	static thread_local bool inside = false;
	if (inside)
		return;
	obs_source_t *source = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	if (!source)
		return;
	OBSDataAutoRelease settings = obs_source_get_settings(source);
	if (clampBrowserLevel(settings, obs_source_get_name(source))) {
		inside = true;
		obs_source_update(source, nullptr);
		inside = false;
	}
}

void ObsEngine::onSourceCreate(void *data, calldata_t *cd)
{
	auto *self = static_cast<ObsEngine *>(data);
	obs_source_t *source = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	if (source && isBrowserSource(source)) {
		signal_handler_connect(obs_source_get_signal_handler(source), "update", &ObsEngine::onBrowserUpdate,
				       self);
		OBSDataAutoRelease settings = obs_source_get_settings(source);
		if (clampBrowserLevel(settings, obs_source_get_name(source)))
			obs_source_update(source, nullptr);
		return;
	}
	if (!source || !obs_source_is_scene(source) || obs_source_is_group(source))
		return;
	// Take the strong reference synchronously, before libobs' creator drops
	// its own. A scene made on another thread is handed over with that
	// reference inside a queued call: never a blocking one, which would
	// deadlock against a UI thread that is waiting for libobs (a shutdown
	// or a collection unload waiting on the destroy queue).
	OBSSource ref(source);
	if (self->onMainThread()) {
		self->addSceneRef(ref);
	} else {
		QMetaObject::invokeMethod(
			self,
			[self, ref]() {
				// Removed again before the queue reached it: nothing to keep.
				if (self->m_started && !self->m_shuttingDown && !obs_source_removed(ref))
					self->addSceneRef(ref);
			},
			Qt::QueuedConnection);
	}
}

void ObsEngine::onSourceRemove(void *data, calldata_t *cd)
{
	auto *self = static_cast<ObsEngine *>(data);
	obs_source_t *source = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	if (!source || !obs_source_is_scene(source) || obs_source_is_group(source))
		return;
	// On the UI thread, drop the reference now. A queued call would hold a
	// strong reference until the event loop turns, keeping the removed scene
	// (and every source in it) alive while the next collection loads, so its
	// sources would collide by name with half-removed ones.
	if (self->onMainThread()) {
		self->dropSceneRef(source);
		return;
	}
	OBSSource ref(source);
	QMetaObject::invokeMethod(self, [self, ref]() { self->dropSceneRef(ref); }, Qt::QueuedConnection);
}

void ObsEngine::onSourceRename(void *data, calldata_t *)
{
	auto *self = static_cast<ObsEngine *>(data);
	QMetaObject::invokeMethod(
		self,
		[self]() {
			emit self->scenesChanged();
			emit self->sceneItemsChanged(self->currentSceneUuid());
			emit self->audioChannelsChanged();
		},
		Qt::QueuedConnection);
}

void ObsEngine::onSceneItemSignal(void *data, calldata_t *cd)
{
	auto *self = static_cast<ObsEngine *>(data);
	obs_scene_t *scene = static_cast<obs_scene_t *>(calldata_ptr(cd, "scene"));
	if (!scene)
		return;
	const QString uuid = qstr(obs_source_get_uuid(obs_scene_get_source(scene)));
	QMetaObject::invokeMethod(self, [self, uuid]() { self->queueSceneItemsChanged(uuid); },
				  Qt::QueuedConnection);
}

void ObsEngine::onSceneItemTransform(void *data, calldata_t *cd)
{
	auto *self = static_cast<ObsEngine *>(data);
	obs_scene_t *scene = static_cast<obs_scene_t *>(calldata_ptr(cd, "scene"));
	obs_sceneitem_t *item = static_cast<obs_sceneitem_t *>(calldata_ptr(cd, "item"));
	if (!scene || !item)
		return;
	const QString uuid = qstr(obs_source_get_uuid(obs_scene_get_source(scene)));
	const int64_t id = obs_sceneitem_get_id(item);
	QMetaObject::invokeMethod(self, [self, uuid, id]() { self->queueTransformChanged(uuid, id); },
				  Qt::QueuedConnection);
}

void ObsEngine::onSourceAudioChanged(void *data, calldata_t *cd)
{
	auto *self = static_cast<ObsEngine *>(data);
	obs_source_t *source = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	if (!source)
		return;
	const QString uuid = qstr(obs_source_get_uuid(source));
	QMetaObject::invokeMethod(self, [self, uuid]() { self->queueAudioState(uuid); }, Qt::QueuedConnection);
}

void ObsEngine::onRecordingStart(void *data, calldata_t *)
{
	auto *self = static_cast<ObsEngine *>(data);
	QMetaObject::invokeMethod(
		self,
		[self]() {
			if (!self->m_started)
				return; // libobs has shut down
			self->m_recTimer.start();
			self->setRecordingPhase(OutputPhase::Active);
			log::info("[recording] started: %s", self->m_recStatus.path.toUtf8().constData());
		},
		Qt::QueuedConnection);
}

void ObsEngine::onRecordingStopping(void *data, calldata_t *)
{
	auto *self = static_cast<ObsEngine *>(data);
	QMetaObject::invokeMethod(self, [self]() { self->setRecordingPhase(OutputPhase::Stopping); },
				  Qt::QueuedConnection);
}

void ObsEngine::onRecordingStop(void *data, calldata_t *cd)
{
	auto *self = static_cast<ObsEngine *>(data);
	const int code = static_cast<int>(calldata_int(cd, "code"));
	const QString lastError = qstr(calldata_string(cd, "last_error"));
	QMetaObject::invokeMethod(
		self,
		[self, code, lastError]() {
			if (!self->m_started)
				return; // libobs has shut down: the output and its counters are gone
			if (self->m_recOutput) {
				self->m_recStatus.droppedFrames =
					uint32_t(std::max(0, obs_output_get_frames_dropped(self->m_recOutput)));
				self->m_recStatus.totalFrames =
					uint32_t(std::max(0, obs_output_get_total_frames(self->m_recOutput)));
			}
			if (self->m_recTimer.isValid())
				self->m_recStatus.elapsedMs = self->m_recTimer.elapsed();
			self->m_recTimer.invalidate();
			// libobs sends "stop" before its end-capture thread clears the
			// output's active flag, so the output is released first: its last
			// reference waits for that thread, and anyone reading
			// outputsActive() on the status change below sees it stopped
			// (S4-29; streaming already did this).
			self->releaseRecording();
			if (code == OBS_OUTPUT_SUCCESS) {
				log::info("[recording] stopped cleanly: %s (%u frames, %u dropped)",
					  self->m_recStatus.path.toUtf8().constData(), self->m_recStatus.totalFrames,
					  self->m_recStatus.droppedFrames);
				self->setRecordingPhase(OutputPhase::Inactive);
			} else {
				const QString err =
					outputStopError(code, lastError.isEmpty() ? nullptr : lastError.toUtf8().constData());
				log::error("[recording] failed: %s", err.toUtf8().constData());
				self->setRecordingPhase(OutputPhase::Failed, err);
			}
		},
		Qt::QueuedConnection);
}

void ObsEngine::queueSceneItemsChanged(const QString &sceneUuid)
{
	if (m_pendingItemRefresh.contains(sceneUuid))
		return;
	m_pendingItemRefresh.insert(sceneUuid);
	QTimer::singleShot(0, this, [this, sceneUuid]() {
		m_pendingItemRefresh.remove(sceneUuid);
		emit sceneItemsChanged(sceneUuid);
		if (sceneUuid == currentSceneUuid())
			rebuildAudioMeters();
	});
}

void ObsEngine::queueTransformChanged(const QString &sceneUuid, int64_t itemId)
{
	const QString key = sceneUuid + QLatin1Char('#') + QString::number(itemId);
	if (m_pendingTransform.contains(key))
		return;
	m_pendingTransform.insert(key);
	QTimer::singleShot(0, this, [this, key, sceneUuid, itemId]() {
		m_pendingTransform.remove(key);
		emit itemTransformChanged(sceneUuid, itemId);
	});
}

void ObsEngine::queueAudioState(const QString &sourceUuid)
{
	if (m_pendingAudio.contains(sourceUuid))
		return;
	m_pendingAudio.insert(sourceUuid);
	QTimer::singleShot(0, this, [this, sourceUuid]() {
		m_pendingAudio.remove(sourceUuid);
		emit audioStateChanged(sourceUuid);
	});
}

// --- scenes ---------------------------------------------------------------

void ObsEngine::addSceneRef(obs_source_t *scene)
{
	for (const auto &s : m_sceneOrder)
		if (s.Get() == scene)
			return;
	m_sceneOrder.emplace_back(scene);
	connectSceneSignals(scene);
	if (!m_loadingCollection)
		emit scenesChanged();
}

void ObsEngine::dropSceneRef(obs_source_t *scene)
{
	const QString uuid = qstr(obs_source_get_uuid(scene));
	disconnectSceneSignals(uuid);
	auto it = std::find_if(m_sceneOrder.begin(), m_sceneOrder.end(),
			       [scene](const OBSSource &s) { return s.Get() == scene; });
	if (it == m_sceneOrder.end())
		return;
	m_sceneOrder.erase(it);
	ensureCurrentSceneValid();
	emit scenesChanged();
}

void ObsEngine::connectSceneSignals(obs_source_t *sceneSource)
{
	const QString uuid = qstr(obs_source_get_uuid(sceneSource));
	auto sigs = std::make_shared<SceneSignals>();
	signal_handler_t *sh = obs_source_get_signal_handler(sceneSource);
	for (const char *name : {"item_add", "item_remove", "reorder", "refresh", "item_visible", "item_locked"})
		sigs->connections.emplace_back(sh, name, &ObsEngine::onSceneItemSignal, this);
	sigs->connections.emplace_back(sh, "item_transform", &ObsEngine::onSceneItemTransform, this);
	m_sceneSignals.insert(uuid, sigs);
}

void ObsEngine::disconnectSceneSignals(const QString &uuid)
{
	m_sceneSignals.remove(uuid);
}

void ObsEngine::ensureCurrentSceneValid()
{
	OBSSource cur = OBSGetStrongRef(m_currentScene);
	bool valid = false;
	if (cur) {
		for (const auto &s : m_sceneOrder)
			if (s.Get() == cur.Get())
				valid = true;
	}
	if (!valid) {
		if (!m_sceneOrder.empty())
			setCurrentScene(qstr(obs_source_get_uuid(m_sceneOrder.front())));
		else {
			m_currentScene = nullptr;
			if (m_transition)
				obs_transition_set(m_transition, nullptr);
			emit currentSceneChanged(QString());
			if (!m_studioMode)
				emit editSceneChanged(QString());
		}
	}
	ensurePreviewSceneValid();
}

QVector<SceneInfo> ObsEngine::scenes() const
{
	QVector<SceneInfo> out;
	out.reserve(int(m_sceneOrder.size()));
	for (const auto &s : m_sceneOrder)
		out.append({qstr(obs_source_get_uuid(s)), qstr(obs_source_get_name(s))});
	return out;
}

QString ObsEngine::currentSceneUuid() const
{
	OBSSource cur = OBSGetStrongRef(m_currentScene);
	return cur ? qstr(obs_source_get_uuid(cur)) : QString();
}

OBSScene ObsEngine::currentSceneRef() const
{
	OBSSource cur = OBSGetStrongRef(m_currentScene);
	return cur ? OBSScene(obs_scene_from_source(cur)) : OBSScene();
}

bool ObsEngine::setCurrentScene(const QString &uuid)
{
	OBSSource target;
	for (const auto &s : m_sceneOrder)
		if (qstr(obs_source_get_uuid(s)) == uuid)
			target = s;
	if (!target)
		return false;

	OBSSource cur = OBSGetStrongRef(m_currentScene);
	if (cur.Get() == target.Get())
		return true;

	const bool hadScene = cur.Get() != nullptr;
	m_currentScene = OBSGetWeakRef(target);
	// The target scene's override (OBS Studio's "Transition override") wins
	// over the current transition for this switch.
	NamedTransition *effective = findTransition(m_currentTransition);
	int durationMs = m_transitionDurationMs;
	{
		OBSDataAutoRelease priv = obs_source_get_private_settings(target);
		const QString overrideName = qstr(obs_data_get_string(priv, "transition"));
		if (!overrideName.isEmpty()) {
			if (NamedTransition *o = findTransition(overrideName); o && o->source) {
				effective = o;
				const int d = int(obs_data_get_int(priv, "transition_duration"));
				if (d > 0)
					durationMs = d;
			}
		}
	}
	if (effective && effective->source)
		setOutputTransition(effective->source);
	if (m_transition) {
		const QString used = effective ? effective->name : QString();
		const bool cut = qstr(obs_source_get_id(m_transition)) == QLatin1String("cut_transition");
		// A stinger without its video would show nothing; cut instead, as the
		// transition manager tells the owner.
		const bool noMedia = effective && describeTransition(*effective).mediaMissing;
		if (noMedia)
			log::warn("[transition] \"%s\" has no media file; cutting instead", used.toUtf8().constData());
		// Studio Mode's Cut commits Preview without the transition's animation.
		const bool forceCut = m_forceCut;
		if (!hadScene || cut || noMedia || forceCut) {
			obs_transition_set(m_transition, target);
		} else if (!obs_transition_start(m_transition, OBS_TRANSITION_MODE_AUTO, uint32_t(std::max(0, durationMs)),
						 target)) {
			// A transition that cannot start (e.g. a stinger whose video is
			// missing) must never leave the program on the old scene.
			log::warn("[transition] \"%s\" could not start; cutting instead", used.toUtf8().constData());
			obs_transition_set(m_transition, target);
		}
		m_lastSwitchTransition = forceCut ? QStringLiteral("Cut") : used;
	}
	emit currentSceneChanged(uuid);
	if (m_studioMode) {
		// Program changed; Preview and its selection did not. A first scene
		// (an empty collection gaining one) becomes the preview too.
		if (!m_previewScene) {
			setPreviewSource(target);
			clearSelectionFlags(target);
			m_selectedItem = 0;
			emit previewSceneChanged(uuid);
			emit editSceneChanged(uuid);
			emit selectionChanged(uuid, 0);
		}
	} else {
		// The outline is drawn from libobs' per-item flag: clear it in the
		// scene leaving the editor and in the one arriving, so nothing stays
		// outlined while the panels show no selection (ENG-1).
		clearSelectionFlags(cur);
		clearSelectionFlags(target);
		m_selectedItem = 0;
		emit editSceneChanged(uuid);
		emit selectionChanged(uuid, 0);
	}
	rebuildAudioMeters();
	return true;
}

QString ObsEngine::uniqueSourceName(const QString &base) const
{
	QString trimmed = base.trimmed();
	if (trimmed.isEmpty())
		trimmed = QStringLiteral("Source");
	QString candidate = trimmed;
	for (int n = 2;; n++) {
		OBSSourceAutoRelease existing = obs_get_source_by_name(candidate.toUtf8().constData());
		if (!existing)
			return candidate;
		candidate = QStringLiteral("%1 %2").arg(trimmed).arg(n);
	}
}

QString ObsEngine::createScene(const QString &name, QString *error)
{
	const QString trimmed = name.trimmed();
	if (trimmed.isEmpty()) {
		if (error)
			*error = QStringLiteral("Scene names cannot be empty.");
		return QString();
	}
	OBSSourceAutoRelease existing = obs_get_source_by_name(trimmed.toUtf8().constData());
	if (existing) {
		if (error)
			*error = QStringLiteral("A source or scene named “%1” already exists.").arg(trimmed);
		return QString();
	}
	OBSSceneAutoRelease scene = obs_scene_create(trimmed.toUtf8().constData());
	if (!scene) {
		if (error)
			*error = QStringLiteral("The scene could not be created.");
		return QString();
	}
	obs_source_t *source = obs_scene_get_source(scene);
	addSceneRef(source); // no-op if source_create already added it
	const QString uuid = qstr(obs_source_get_uuid(source));
	if (!currentSceneRef())
		setCurrentScene(uuid);
	return uuid;
}

QString ObsEngine::duplicateScene(const QString &uuid, const QString &name, QString *error)
{
	OBSScene scene = sceneByUuid(uuid);
	if (!scene) {
		if (error)
			*error = QStringLiteral("Scene not found.");
		return QString();
	}
	const QString trimmed = name.trimmed();
	OBSSourceAutoRelease existing = obs_get_source_by_name(trimmed.toUtf8().constData());
	if (trimmed.isEmpty() || existing) {
		if (error)
			*error = trimmed.isEmpty() ? QStringLiteral("Scene names cannot be empty.")
						   : QStringLiteral("A source or scene named “%1” already exists.").arg(trimmed);
		return QString();
	}
	OBSSceneAutoRelease copy = obs_scene_duplicate(scene, trimmed.toUtf8().constData(), OBS_SCENE_DUP_REFS);
	if (!copy) {
		if (error)
			*error = QStringLiteral("The scene could not be duplicated.");
		return QString();
	}
	obs_source_t *copySource = obs_scene_get_source(copy);
	addSceneRef(copySource);

	// Place the copy right after the original.
	auto findIt = [this](obs_source_t *s) {
		return std::find_if(m_sceneOrder.begin(), m_sceneOrder.end(),
				    [s](const OBSSource &o) { return o.Get() == s; });
	};
	auto copyIt = findIt(copySource);
	if (copyIt != m_sceneOrder.end()) {
		OBSSource keep = *copyIt;
		m_sceneOrder.erase(copyIt);
		auto origIt = findIt(obs_scene_get_source(scene));
		m_sceneOrder.insert(origIt == m_sceneOrder.end() ? m_sceneOrder.end() : origIt + 1, keep);
	}
	emit scenesChanged();
	return qstr(obs_source_get_uuid(copySource));
}

bool ObsEngine::renameSource(const QString &uuid, const QString &name, QString *error)
{
	OBSSource source = sourceByUuid(uuid);
	if (!source) {
		if (error)
			*error = QStringLiteral("Not found.");
		return false;
	}
	const QString trimmed = name.trimmed();
	if (trimmed.isEmpty()) {
		if (error)
			*error = QStringLiteral("Names cannot be empty.");
		return false;
	}
	if (trimmed == qstr(obs_source_get_name(source)))
		return true;
	OBSSourceAutoRelease existing = obs_get_source_by_name(trimmed.toUtf8().constData());
	if (existing) {
		if (error)
			*error = QStringLiteral("A source or scene named “%1” already exists.").arg(trimmed);
		return false;
	}
	obs_source_set_name(source, trimmed.toUtf8().constData());
	return true;
}

bool ObsEngine::removeScene(const QString &uuid, QString *error)
{
	if (m_sceneOrder.size() <= 1) {
		if (error)
			*error = QStringLiteral("A collection needs at least one scene.");
		return false;
	}
	OBSSource target;
	size_t index = 0;
	for (size_t i = 0; i < m_sceneOrder.size(); i++)
		if (qstr(obs_source_get_uuid(m_sceneOrder[i])) == uuid) {
			target = m_sceneOrder[i];
			index = i;
		}
	if (!target) {
		if (error)
			*error = QStringLiteral("Scene not found.");
		return false;
	}
	if (currentSceneUuid() == uuid) {
		const size_t next = index + 1 < m_sceneOrder.size() ? index + 1 : index - 1;
		setCurrentScene(qstr(obs_source_get_uuid(m_sceneOrder[next])));
	}
	obs_source_remove(target);
	dropSceneRef(target); // also handled by source_remove; dropSceneRef is idempotent
	return true;
}

bool ObsEngine::moveScene(const QString &uuid, int delta)
{
	for (size_t i = 0; i < m_sceneOrder.size(); i++) {
		if (qstr(obs_source_get_uuid(m_sceneOrder[i])) != uuid)
			continue;
		const long target = long(i) + delta;
		if (target < 0 || target >= long(m_sceneOrder.size()))
			return false;
		std::swap(m_sceneOrder[i], m_sceneOrder[size_t(target)]);
		emit scenesChanged();
		return true;
	}
	return false;
}

OBSScene ObsEngine::sceneByUuid(const QString &uuid) const
{
	for (const auto &s : m_sceneOrder)
		if (qstr(obs_source_get_uuid(s)) == uuid)
			return OBSScene(obs_scene_from_source(s));
	// Groups and nested scenes are reachable by uuid too.
	OBSSourceAutoRelease src = obs_get_source_by_uuid(uuid.toUtf8().constData());
	if (src && obs_source_is_scene(src))
		return OBSScene(obs_scene_from_source(src));
	if (src && obs_source_is_group(src))
		return OBSScene(obs_group_from_source(src));
	return OBSScene();
}

OBSSceneItem ObsEngine::itemById(const QString &sceneUuid, int64_t id) const
{
	OBSScene scene = sceneByUuid(sceneUuid);
	if (!scene)
		return OBSSceneItem();
	return OBSSceneItem(obs_scene_find_sceneitem_by_id(scene, id));
}

OBSSource ObsEngine::sourceByUuid(const QString &uuid) const
{
	OBSSourceAutoRelease src = obs_get_source_by_uuid(uuid.toUtf8().constData());
	return OBSSource(src.Get());
}

// --- scene items ----------------------------------------------------------

QVector<SceneItemInfo> ObsEngine::sceneItems(const QString &sceneUuid) const
{
	QVector<SceneItemInfo> out;
	OBSScene scene = sceneByUuid(sceneUuid);
	if (!scene)
		return out;

	ItemCollector collector;
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
			static_cast<ItemCollector *>(param)->items.append(item);
			return true;
		},
		&collector);

	// libobs enumerates bottom-to-top; the UI lists the top-most item first.
	for (auto it = collector.items.rbegin(); it != collector.items.rend(); ++it) {
		obs_sceneitem_t *item = *it;
		obs_source_t *source = obs_sceneitem_get_source(item);
		SceneItemInfo info;
		info.id = obs_sceneitem_get_id(item);
		info.sourceUuid = qstr(obs_source_get_uuid(source));
		info.name = qstr(obs_source_get_name(source));
		const char *unversioned = obs_source_get_unversioned_id(source);
		info.typeId = qstr(unversioned ? unversioned : obs_source_get_id(source));
		const char *display = obs_source_get_display_name(obs_source_get_id(source));
		info.unavailableType = display == nullptr;
		info.typeName = display ? qstr(display)
					: QStringLiteral("Unavailable type (%1)").arg(qstr(obs_source_get_id(source)));
		const uint32_t flags = obs_source_get_output_flags(source);
		info.hasVideo = flags & OBS_SOURCE_VIDEO;
		info.hasAudio = flags & OBS_SOURCE_AUDIO;
		info.visible = obs_sceneitem_visible(item);
		info.locked = obs_sceneitem_locked(item);
		info.selected = obs_sceneitem_selected(item);
		info.isGroup = obs_sceneitem_is_group(item);
		info.isScene = obs_source_is_scene(source) && !info.isGroup;
		// From the last fenced scan, never a live plugin query (see
		// afterGraphicsFrames); filters' files count for their source.
		for (const MissingAsset &m : m_missing)
			if (m.owner != MissingAsset::Owner::Transition && m.sourceUuid == info.sourceUuid)
				info.missingFiles++;
		out.append(info);
	}
	return out;
}

QString ObsEngine::resolveTypeId(const QString &typeId) const
{
	return m_typeIdByUnversioned.value(typeId);
}

QVector<SourceTypeInfo> ObsEngine::sourceTypes() const
{
	QVector<SourceTypeInfo> out;
	for (const auto &t : kOfferedTypes) {
		SourceTypeInfo info;
		info.id = QLatin1String(t.id);
		const QString resolved = resolveTypeId(info.id);
		info.available = !resolved.isEmpty();
		if (info.available) {
			const QByteArray rid = resolved.toUtf8();
			info.displayName = qstr(obs_source_get_display_name(rid.constData()));
			const uint32_t flags = obs_get_source_output_flags(rid.constData());
			info.video = flags & OBS_SOURCE_VIDEO;
			info.audio = flags & OBS_SOURCE_AUDIO;
		} else {
			info.displayName = info.id;
			info.reason = t.capture && !m_winCaptureAllowed
					      ? m_winCaptureNote
					      : QStringLiteral("Not provided by the modules in this build.");
		}
		out.append(info);
	}
	return out;
}

bool ObsEngine::isSourceTypeAvailable(const QString &typeId) const
{
	return !resolveTypeId(typeId).isEmpty();
}

QVector<PropertyChoice> ObsEngine::sourceTypeChoices(const QString &typeId, const QString &key) const
{
	QVector<PropertyChoice> out;
	const QString resolved = resolveTypeId(typeId);
	if (resolved.isEmpty() || key.isEmpty())
		return out;
	const QByteArray id = resolved.toUtf8();
	// The type's properties without an instance, as OBS Studio builds them for
	// a source's defaults. obs_properties_get also searches groups.
	obs_properties_t *props = obs_get_source_properties(id.constData());
	if (!props)
		return out;
	obs_property_t *p = obs_properties_get(props, key.toUtf8().constData());
	if (p && obs_property_get_type(p) == OBS_PROPERTY_LIST &&
	    obs_property_list_format(p) == OBS_COMBO_FORMAT_STRING) {
		const size_t n = obs_property_list_item_count(p);
		for (size_t i = 0; i < n && out.size() < 200; i++) {
			if (obs_property_list_item_disabled(p, i))
				continue;
			const QString value = qstr(obs_property_list_item_string(p, i)).left(200);
			if (value.isEmpty())
				continue;
			out.append({value, qstr(obs_property_list_item_name(p, i)).left(200)});
		}
	}
	obs_properties_destroy(props);
	return out;
}

QStringList ObsEngine::registeredTypeIds() const
{
	QSet<QString> ids{QStringLiteral("scene"), QStringLiteral("group")};
	const char *id = nullptr;
	const char *unversioned = nullptr;
	for (size_t i = 0; obs_enum_input_types2(i, &id, &unversioned); i++) {
		ids.insert(qstr(id));
		if (unversioned)
			ids.insert(qstr(unversioned));
	}
	for (size_t i = 0; obs_enum_filter_types(i, &id); i++)
		ids.insert(qstr(id));
	for (size_t i = 0; obs_enum_transition_types(i, &id); i++)
		ids.insert(qstr(id));
	QStringList out(ids.begin(), ids.end());
	out.sort();
	return out;
}

int64_t ObsEngine::addSource(const QString &sceneUuid, const QString &typeId, const QString &name,
			     const QString &settingsJson, QString *error)
{
	OBSScene scene = sceneByUuid(sceneUuid);
	const QString resolved = resolveTypeId(typeId);
	if (!scene || resolved.isEmpty()) {
		if (error)
			*error = scene ? QStringLiteral("This source type is not available in this build.")
				       : QStringLiteral("Scene not found.");
		return 0;
	}
	const QString uniqueName = uniqueSourceName(name);
	OBSDataAutoRelease settings = settingsJson.isEmpty() ? obs_data_create()
							     : obs_data_create_from_json(settingsJson.toUtf8().constData());
	if (!settings)
		settings = obs_data_create();
	if (resolved.startsWith(QLatin1String("browser_source")))
		clampBrowserLevel(settings, uniqueName.toUtf8().constData());
	OBSSourceAutoRelease source = obs_source_create(resolved.toUtf8().constData(), uniqueName.toUtf8().constData(),
							settings, nullptr);
	if (!source) {
		if (error)
			*error = QStringLiteral("The source could not be created.");
		return 0;
	}
	obs_sceneitem_t *item = obs_scene_add(scene, source);
	if (!item) {
		obs_source_remove(source);
		if (error)
			*error = QStringLiteral("The source could not be added to the scene.");
		return 0;
	}
	return obs_sceneitem_get_id(item);
}

int64_t ObsEngine::addExistingScene(const QString &sceneUuid, const QString &nestedSceneUuid, QString *error)
{
	OBSScene scene = sceneByUuid(sceneUuid);
	OBSScene nested = sceneByUuid(nestedSceneUuid);
	if (!scene || !nested || scene.Get() == nested.Get()) {
		if (error)
			*error = QStringLiteral("A scene cannot be nested in itself.");
		return 0;
	}
	obs_sceneitem_t *item = obs_scene_add(scene, obs_scene_get_source(nested));
	if (!item) {
		if (error)
			*error = QStringLiteral("That scene cannot be nested here (it would create a loop).");
		return 0;
	}
	return obs_sceneitem_get_id(item);
}

bool ObsEngine::removeItem(const QString &sceneUuid, int64_t itemId)
{
	OBSSceneItem item = itemById(sceneUuid, itemId);
	if (!item)
		return false;
	obs_sceneitem_remove(item);
	if (m_selectedItem == itemId) {
		m_selectedItem = 0;
		emit selectionChanged(sceneUuid, 0);
	}
	return true;
}

bool ObsEngine::setItemVisible(const QString &sceneUuid, int64_t itemId, bool visible)
{
	OBSSceneItem item = itemById(sceneUuid, itemId);
	return item && obs_sceneitem_set_visible(item, visible);
}

void ObsEngine::holdSavedVisibility(const QString &sceneUuid, int64_t itemId, std::optional<bool> visible)
{
	const QString key = sceneUuid + QLatin1Char('#') + QString::number(itemId);
	if (visible)
		m_visibilityHolds.insert(key, *visible);
	else
		m_visibilityHolds.remove(key);
}

bool ObsEngine::setItemLocked(const QString &sceneUuid, int64_t itemId, bool locked)
{
	OBSSceneItem item = itemById(sceneUuid, itemId);
	if (!item)
		return false;
	obs_sceneitem_set_locked(item, locked);
	return true;
}

bool ObsEngine::moveItem(const QString &sceneUuid, int64_t itemId, int delta)
{
	OBSSceneItem item = itemById(sceneUuid, itemId);
	if (!item || delta == 0)
		return false;
	obs_sceneitem_set_order(item, delta > 0 ? OBS_ORDER_MOVE_UP : OBS_ORDER_MOVE_DOWN);
	return true;
}

bool ObsEngine::itemTransform(const QString &sceneUuid, int64_t itemId, ItemTransform *out) const
{
	OBSSceneItem item = itemById(sceneUuid, itemId);
	if (!item || !out)
		return false;
	obs_transform_info info = {};
	obs_sceneitem_get_info2(item, &info);
	obs_sceneitem_crop crop = {};
	obs_sceneitem_get_crop(item, &crop);
	obs_source_t *source = obs_sceneitem_get_source(item);
	out->posX = info.pos.x;
	out->posY = info.pos.y;
	out->rotation = info.rot;
	out->scaleX = info.scale.x;
	out->scaleY = info.scale.y;
	out->alignment = info.alignment;
	out->boundsType = int(info.bounds_type);
	out->boundsWidth = info.bounds.x;
	out->boundsHeight = info.bounds.y;
	out->cropLeft = crop.left;
	out->cropTop = crop.top;
	out->cropRight = crop.right;
	out->cropBottom = crop.bottom;
	out->sourceWidth = obs_source_get_width(source);
	out->sourceHeight = obs_source_get_height(source);
	return true;
}

bool ObsEngine::setItemTransform(const QString &sceneUuid, int64_t itemId, const ItemTransform &t)
{
	OBSSceneItem item = itemById(sceneUuid, itemId);
	if (!item || obs_sceneitem_locked(item))
		return false;
	auto finite = [](double v) { return std::isfinite(v); };
	if (!finite(t.posX) || !finite(t.posY) || !finite(t.rotation) || !finite(t.scaleX) || !finite(t.scaleY) ||
	    !finite(t.boundsWidth) || !finite(t.boundsHeight))
		return false;

	obs_transform_info info = {};
	obs_sceneitem_get_info2(item, &info);
	vec2_set(&info.pos, float(t.posX), float(t.posY));
	info.rot = float(t.rotation);
	vec2_set(&info.scale, float(t.scaleX), float(t.scaleY));
	info.alignment = t.alignment;
	info.bounds_type = static_cast<obs_bounds_type>(std::clamp(t.boundsType, 0, int(OBS_BOUNDS_MAX_ONLY)));
	vec2_set(&info.bounds, float(std::max(0.0, t.boundsWidth)), float(std::max(0.0, t.boundsHeight)));

	obs_sceneitem_crop crop = {std::max(0, t.cropLeft), std::max(0, t.cropTop), std::max(0, t.cropRight),
				   std::max(0, t.cropBottom)};
	obs_sceneitem_defer_update_begin(item);
	obs_sceneitem_set_info2(item, &info);
	obs_sceneitem_set_crop(item, &crop);
	obs_sceneitem_defer_update_end(item);
	return true;
}

bool ObsEngine::resetItemTransform(const QString &sceneUuid, int64_t itemId)
{
	OBSSceneItem item = itemById(sceneUuid, itemId);
	if (!item || obs_sceneitem_locked(item))
		return false;
	obs_transform_info info = {};
	vec2_set(&info.pos, 0.0f, 0.0f);
	vec2_set(&info.scale, 1.0f, 1.0f);
	info.rot = 0.0f;
	info.alignment = OBS_ALIGN_TOP | OBS_ALIGN_LEFT;
	info.bounds_type = OBS_BOUNDS_NONE;
	info.bounds_alignment = OBS_ALIGN_CENTER;
	info.crop_to_bounds = false;
	vec2_set(&info.bounds, 0.0f, 0.0f);
	obs_sceneitem_crop crop = {};
	obs_sceneitem_defer_update_begin(item);
	obs_sceneitem_set_info2(item, &info);
	obs_sceneitem_set_crop(item, &crop);
	obs_sceneitem_defer_update_end(item);
	return true;
}

bool ObsEngine::fitItemToScreen(const QString &sceneUuid, int64_t itemId)
{
	OBSSceneItem item = itemById(sceneUuid, itemId);
	obs_video_info ovi;
	if (!item || obs_sceneitem_locked(item) || !obs_get_video_info(&ovi))
		return false;
	obs_transform_info info = {};
	vec2_set(&info.pos, 0.0f, 0.0f);
	vec2_set(&info.scale, 1.0f, 1.0f);
	info.alignment = OBS_ALIGN_LEFT | OBS_ALIGN_TOP;
	info.rot = 0.0f;
	vec2_set(&info.bounds, float(ovi.base_width), float(ovi.base_height));
	info.bounds_type = OBS_BOUNDS_SCALE_INNER;
	info.bounds_alignment = OBS_ALIGN_CENTER;
	info.crop_to_bounds = obs_sceneitem_get_bounds_crop(item);
	obs_sceneitem_set_info2(item, &info);
	return true;
}

void ObsEngine::selectItem(const QString &sceneUuid, int64_t itemId)
{
	OBSScene scene = sceneByUuid(sceneUuid);
	if (!scene)
		return;
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
			const int64_t wanted = *static_cast<int64_t *>(param);
			obs_sceneitem_select(item, obs_sceneitem_get_id(item) == wanted);
			return true;
		},
		&itemId);
	if (m_selectedItem != itemId) {
		m_selectedItem = itemId;
		emit selectionChanged(sceneUuid, itemId);
	}
}

void ObsEngine::clearSelectionFlags(obs_source_t *sceneSource)
{
	obs_scene_t *scene = sceneSource ? obs_scene_from_source(sceneSource) : nullptr;
	if (!scene)
		return;
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *) {
			if (obs_sceneitem_selected(item))
				obs_sceneitem_select(item, false);
			return true;
		},
		nullptr);
}

void ObsEngine::notifySelectionFromPreview(const QString &sceneUuid, int64_t itemId)
{
	selectItem(sceneUuid, itemId);
}

void ObsEngine::notifyItemTransformChanged(int64_t itemId)
{
	queueTransformChanged(currentSceneUuid(), itemId);
}

bool ObsEngine::openItemProperties(QWidget *parent, const QString &sceneUuid, int64_t itemId)
{
	OBSSceneItem item = itemById(sceneUuid, itemId);
	if (!item)
		return false;
	obs_source_t *source = obs_sceneitem_get_source(item);
	if (!obs_source_configurable(source))
		return false;
	openSourceProperties(parent, source);
	return true;
}

QString ObsEngine::sourceSettingsJson(const QString &sourceUuid) const
{
	OBSSource source = sourceByUuid(sourceUuid);
	if (!source)
		return QString();
	OBSDataAutoRelease settings = obs_source_get_settings(source);
	return qstr(obs_data_get_json(settings));
}

// --- collections ----------------------------------------------------------

void ObsEngine::clearCollection()
{
	m_visibilityHolds.clear();
	m_meters.clear();
	m_audioSignals.clear();
	if (m_transition) {
		obs_transition_force_stop(m_transition);
		obs_transition_set(m_transition, nullptr);
	}
	// The collection's own transitions (a stinger holds a media source) go
	// with it; Fade and Cut stay.
	releaseCustomTransitions();
	emit transitionsChanged();
	for (uint32_t ch = 1; ch < MAX_CHANNELS; ch++)
		obs_set_output_source(ch, nullptr);

	m_sceneSignals.clear();
	setPreviewSource(nullptr);
	m_sceneOrder.clear();
	m_currentScene = nullptr;
	m_selectedItem = 0;
	m_collectionExtras = nullptr;
	const bool hadMissing = !m_missing.isEmpty();
	m_missing.clear();
	m_relinkPending.clear();
	m_missingScanQueued = false;
	++m_missingScanGeneration; // a scan still waiting for its fence is dropped

	auto removeAll = [](void *, obs_source_t *source) {
		obs_source_remove(source);
		return true;
	};
	obs_enum_scenes(removeAll, nullptr);
	obs_enum_sources(removeAll, nullptr);

	emit scenesChanged();
	emit currentSceneChanged(QString());
	if (m_studioMode)
		emit previewSceneChanged(QString());
	emit editSceneChanged(QString());
	emit selectionChanged(QString(), 0);
	emit audioChannelsChanged();
	if (hadMissing)
		emit missingAssetsChanged();

	// Same sequence as OBSBasic::ClearSceneData: let queued work and the
	// libobs destroy queue release every reference before anything new loads.
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	do {
		QCoreApplication::sendPostedEvents(nullptr);
	} while (obs_wait_for_destroy_queue());
	QCoreApplication::sendPostedEvents(nullptr);

	// Anything still alive now is held by something else (a plugin or a bug).
	// Loading on top of it would rename the new sources and attach scene items
	// to the old ones, so lock loading and saving until restart instead.
	// Private sources other than filters (the transitions, the private alert
	// audition stage) belong to no collection and cannot collide with what
	// loads next; a filter left alive still counts, it belonged to a source.
	struct Leftovers {
		QSet<obs_source_t *> keep;
		QStringList names;
	} leftovers;
	for (const auto &t : m_transitions)
		leftovers.keep.insert(t.source.Get());
	obs_enum_all_sources(
		[](void *param, obs_source_t *source) {
			auto *l = static_cast<Leftovers *>(param);
			const bool ownPrivate = obs_obj_is_private(source) &&
						obs_source_get_type(source) != OBS_SOURCE_TYPE_FILTER;
			if (!l->keep.contains(source) && !ownPrivate)
				l->names << QStringLiteral("%1 (%2)").arg(qstr(obs_source_get_name(source)),
									qstr(obs_source_get_id(source)));
			return true;
		},
		&leftovers);
	if (!leftovers.names.isEmpty()) {
		m_unloadFailed = true;
		m_unloadFailure = leftovers.names;
		for (const QString &n : leftovers.names)
			log::error("[collection] still alive after clear: %s", n.toUtf8().constData());
	}
}

QString ObsEngine::unloadFailureMessage() const
{
	return QStringLiteral("Spindle Studio could not fully unload the previous scene collection "
			      "(%1 source(s) still in use). To protect your collection files, nothing will be "
			      "loaded or saved until Spindle Studio restarts.")
		.arg(m_unloadFailure.size());
}

bool ObsEngine::loadCollection(const QString &file, QString *error)
{
	if (outputsActive()) {
		if (error)
			*error = QStringLiteral("%1 before switching scene collections.").arg(stopOutputsFirstText());
		return false;
	}
	const QByteArray path = QDir::toNativeSeparators(file).toUtf8();
	OBSDataAutoRelease data = obs_data_create_from_json_file_safe(path.constData(), "bak");
	if (!data) {
		if (error)
			*error = QStringLiteral("The scene collection could not be read: %1").arg(file);
		return false;
	}

	clearCollection();
	if (m_unloadFailed) {
		if (error)
			*error = unloadFailureMessage();
		return false;
	}
	m_loadingCollection = true;
	stripUnavailable(data);

	for (int i = 0; i < 6; i++) {
		OBSDataAutoRelease dev = obs_data_get_obj(data, kGlobalAudioKeys[i]);
		if (!dev)
			continue;
		OBSSourceAutoRelease source = obs_load_source(dev);
		if (source)
			obs_set_output_source(uint32_t(i + 1), source);
	}

	OBSDataArrayAutoRelease sources = obs_data_get_array(data, "sources");
	OBSDataArrayAutoRelease groups = obs_data_get_array(data, "groups");
	if (!sources)
		sources = std::move(groups);
	else if (groups)
		obs_data_array_push_back_array(sources, groups);
	if (sources)
		obs_load_sources(sources, nullptr, nullptr);

	// Apply the saved scene order; scenes not listed keep creation order.
	OBSDataArrayAutoRelease order = obs_data_get_array(data, "scene_order");
	if (order) {
		std::vector<OBSSource> ordered;
		const size_t count = obs_data_array_count(order);
		for (size_t i = 0; i < count; i++) {
			OBSDataAutoRelease entry = obs_data_array_item(order, i);
			const QString name = qstr(obs_data_get_string(entry, "name"));
			auto it = std::find_if(m_sceneOrder.begin(), m_sceneOrder.end(), [&name](const OBSSource &s) {
				return qstr(obs_source_get_name(s)) == name;
			});
			if (it != m_sceneOrder.end()) {
				ordered.push_back(*it);
				m_sceneOrder.erase(it);
			}
		}
		for (auto &rest : m_sceneOrder)
			ordered.push_back(rest);
		m_sceneOrder = std::move(ordered);
	}

	// Everything Spindle does not own is preserved verbatim.
	m_collectionExtras = obs_data_create_from_json(obs_data_get_json(data));
	for (const char *key : kOwnedCollectionKeys)
		obs_data_erase(m_collectionExtras, key);

	m_loadingCollection = false;
	loadTransitions(data);

	QString current = qstr(obs_data_get_string(data, "current_program_scene"));
	if (current.isEmpty())
		current = qstr(obs_data_get_string(data, "current_scene"));
	QString currentUuid;
	for (const auto &s : m_sceneOrder)
		if (qstr(obs_source_get_name(s)) == current)
			currentUuid = qstr(obs_source_get_uuid(s));
	if (currentUuid.isEmpty() && !m_sceneOrder.empty())
		currentUuid = qstr(obs_source_get_uuid(m_sceneOrder.front()));

	// Sources created by the load apply their settings on the next video
	// tick; the scan waits for that.
	requestMissingScan();
	emit scenesChanged();
	if (!currentUuid.isEmpty())
		setCurrentScene(currentUuid);
	if (m_studioMode) {
		// In Studio Mode OBS Studio saves the preview scene as current_scene.
		const QString previewName = qstr(obs_data_get_string(data, "current_scene"));
		for (const auto &s : m_sceneOrder)
			if (qstr(obs_source_get_name(s)) == previewName)
				setPreviewScene(qstr(obs_source_get_uuid(s)));
	}
	emit audioChannelsChanged();
	emit collectionLoaded();
	log::info("[collection] loaded %d scene(s), %d missing file(s)", int(m_sceneOrder.size()),
		  int(m_missing.size()));
	return true;
}

bool ObsEngine::saveCollection(const QString &file, const QString &name, QString *error)
{
	if (m_unloadFailed) {
		if (error)
			*error = unloadFailureMessage();
		return false;
	}
	OBSDataAutoRelease save = m_collectionExtras ? obs_data_create_from_json(obs_data_get_json(m_collectionExtras))
						     : obs_data_create();

	obs_data_set_string(save, "name", name.toUtf8().constData());

	std::vector<obs_source_t *> globalAudio;
	for (int i = 0; i < 6; i++) {
		OBSSourceAutoRelease source = obs_get_output_source(uint32_t(i + 1));
		if (!source)
			continue;
		globalAudio.push_back(source.Get());
		OBSDataAutoRelease dev = obs_save_source(source);
		obs_data_set_obj(save, kGlobalAudioKeys[i], dev);
	}

	struct FilterCtx {
		std::vector<obs_source_t *> *exclude;
	} ctx{&globalAudio};
	OBSDataArrayAutoRelease sourcesArray = obs_save_sources_filtered(
		[](void *param, obs_source_t *source) {
			auto *c = static_cast<FilterCtx *>(param);
			if (obs_source_is_group(source) || obs_source_is_scene(source))
				return false;
			return std::find(c->exclude->begin(), c->exclude->end(), source) == c->exclude->end();
		},
		&ctx);

	OBSDataArrayAutoRelease groupsArray = obs_data_array_create();
	struct SceneCtx {
		obs_data_array_t *scenes;
		obs_data_array_t *groups;
		const QHash<QString, bool> *holds;
	} sceneCtx{sourcesArray.Get(), groupsArray.Get(), &m_visibilityHolds};
	obs_enum_scenes(
		[](void *param, obs_source_t *source) {
			auto *p = static_cast<SceneCtx *>(param);
			OBSDataAutoRelease sd = obs_save_source(source);
			if (!p->holds->isEmpty())
				applyVisibilityHolds(sd, obs_source_get_uuid(source), *p->holds);
			obs_data_array_push_back(obs_source_is_scene(source) ? p->scenes : p->groups, sd);
			return true;
		},
		&sceneCtx);

	restoreUnavailable(save, sourcesArray, groupsArray);
	obs_data_set_array(save, "sources", sourcesArray);
	obs_data_set_array(save, "groups", groupsArray);

	OBSDataArrayAutoRelease order = obs_data_array_create();
	for (const auto &s : m_sceneOrder) {
		OBSDataAutoRelease entry = obs_data_create();
		obs_data_set_string(entry, "name", obs_source_get_name(s));
		obs_data_array_push_back(order, entry);
	}
	obs_data_set_array(save, "scene_order", order);

	OBSSource cur = OBSGetStrongRef(m_currentScene);
	const char *curName = cur ? obs_source_get_name(cur) : "";
	// current_scene is the scene being edited: the preview in Studio Mode
	// (as OBS Studio saves it), otherwise the program scene.
	const char *editName = m_studioMode && m_previewScene ? obs_source_get_name(m_previewScene) : curName;
	obs_data_set_string(save, "current_scene", editName);
	obs_data_set_string(save, "current_program_scene", curName);
	saveTransitions(save);
	obs_data_set_int(save, "version", 2);

	obs_video_info ovi;
	if (obs_get_video_info(&ovi)) {
		OBSDataAutoRelease res = obs_data_create();
		obs_data_set_int(res, "x", ovi.base_width);
		obs_data_set_int(res, "y", ovi.base_height);
		obs_data_set_obj(save, "resolution", res);
	}

	OBSDataAutoRelease meta = obs_data_create();
	obs_data_set_string(meta, "app", "Spindle Studio");
	obs_data_set_string(meta, "contract", QStringLiteral("%1.%2").arg(kContractMajor).arg(kContractMinor).toUtf8());
	obs_data_set_obj(save, "spindle", meta);

	QDir().mkpath(QFileInfo(file).absolutePath());
	const QByteArray path = QDir::toNativeSeparators(file).toUtf8();

	// Device and source signals that arrive after a load (an audio device
	// retrying, for one) mark the collection dirty without changing it. If
	// everything but the save time matches the file, leave the file and its
	// .bak alone.
	if (OBSDataAutoRelease onDisk = obs_data_create_from_json_file(path.constData())) {
		OBSDataAutoRelease diskMeta = obs_data_get_obj(onDisk, "spindle");
		obs_data_set_string(meta, "saved_utc", diskMeta ? obs_data_get_string(diskMeta, "saved_utc") : "");
		const char *a = obs_data_get_json(save);
		const char *b = obs_data_get_json(onDisk);
		if (a && b && strcmp(a, b) == 0)
			return true;
	}
	obs_data_set_string(meta, "saved_utc", QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toUtf8());

	// A virus scanner or indexer can briefly hold a file that was just
	// written; retry a few times before reporting a failure.
	for (int attempt = 1;; ++attempt) {
		SetLastError(ERROR_SUCCESS);
		if (obs_data_save_json_safe(save, path.constData(), "tmp", "bak"))
			break;
		const DWORD code = GetLastError();
		log::warn("[collection] save attempt %d failed (Windows error %lu): %s", attempt, code,
			  QFileInfo(file).fileName().toUtf8().constData());
		if (attempt == 4) {
			if (error)
				*error = QStringLiteral("The scene collection could not be written to %1 (Windows error %2).")
						 .arg(QDir::toNativeSeparators(file), QString::number(code));
			return false;
		}
		Sleep(DWORD(60 * attempt));
	}
	QFile::remove(file + QStringLiteral(".tmp"));
	return true;
}

void ObsEngine::stripUnavailable(obs_data_t *collection)
{
	m_opaqueSources.clear();
	m_opaqueItems.clear();
	m_opaqueFilters.clear();
	m_opaqueGlobal.clear();
	const QStringList ids = registeredTypeIds();
	const QSet<QString> known(ids.begin(), ids.end());

	auto stripFilters = [this, &known](obs_data_t *owner) {
		OBSDataArrayAutoRelease filters = obs_data_get_array(owner, "filters");
		if (!filters)
			return;
		OBSDataArrayAutoRelease kept = obs_data_array_create();
		bool changed = false;
		const size_t count = obs_data_array_count(filters);
		for (size_t i = 0; i < count; i++) {
			OBSDataAutoRelease f = obs_data_array_item(filters, i);
			const QString type = savedTypeOf(f);
			if (known.contains(type)) {
				obs_data_array_push_back(kept, f);
				continue;
			}
			m_opaqueFilters.push_back({qstr(obs_data_get_string(owner, "uuid")), qstr(obs_data_get_string(owner, "name")),
						   int(i), QByteArray(obs_data_get_json(f)), qstr(obs_data_get_string(f, "name")),
						   type});
			changed = true;
		}
		if (changed)
			obs_data_set_array(owner, "filters", kept);
	};

	for (const char *key : kGlobalAudioKeys) {
		OBSDataAutoRelease dev = obs_data_get_obj(collection, key);
		if (!dev)
			continue;
		if (!known.contains(savedTypeOf(dev))) {
			m_opaqueGlobal.insert(QLatin1String(key), QByteArray(obs_data_get_json(dev)));
			obs_data_erase(collection, key);
			continue;
		}
		stripFilters(dev);
	}

	QHash<QString, QString> opaqueType; // uuid or name -> type
	for (const char *arrayKey : {"sources", "groups"}) {
		OBSDataArrayAutoRelease arr = obs_data_get_array(collection, arrayKey);
		if (!arr)
			continue;
		OBSDataArrayAutoRelease kept = obs_data_array_create();
		bool changed = false;
		const size_t count = obs_data_array_count(arr);
		for (size_t i = 0; i < count; i++) {
			OBSDataAutoRelease src = obs_data_array_item(arr, i);
			const QString type = savedTypeOf(src);
			if (!known.contains(type)) {
				const QString name = qstr(obs_data_get_string(src, "name"));
				const QString uuid = qstr(obs_data_get_string(src, "uuid"));
				m_opaqueSources.push_back({QByteArray(obs_data_get_json(src)), name, type});
				if (!uuid.isEmpty())
					opaqueType.insert(QStringLiteral("uuid:") + uuid, type);
				opaqueType.insert(QStringLiteral("name:") + name, type);
				changed = true;
				continue;
			}
			stripFilters(src);
			if (type == QLatin1String("browser_source"))
				clampBrowserControl(src);
			obs_data_array_push_back(kept, src);
		}
		if (changed)
			obs_data_set_array(collection, arrayKey, kept);
	}

	if (!opaqueType.isEmpty()) {
		for (const char *arrayKey : {"sources", "groups"}) {
			OBSDataArrayAutoRelease arr = obs_data_get_array(collection, arrayKey);
			const size_t count = arr ? obs_data_array_count(arr) : 0;
			for (size_t i = 0; i < count; i++) {
				OBSDataAutoRelease src = obs_data_array_item(arr, i);
				const QString type = savedTypeOf(src);
				if (type != QLatin1String("scene") && type != QLatin1String("group"))
					continue;
				OBSDataAutoRelease settings = obs_data_get_obj(src, "settings");
				OBSDataArrayAutoRelease items = settings ? obs_data_get_array(settings, "items") : nullptr;
				if (!items)
					continue;
				OBSDataArrayAutoRelease kept = obs_data_array_create();
				bool changed = false;
				const size_t n = obs_data_array_count(items);
				for (size_t j = 0; j < n; j++) {
					OBSDataAutoRelease item = obs_data_array_item(items, j);
					const QString uuid = qstr(obs_data_get_string(item, "source_uuid"));
					const QString name = qstr(obs_data_get_string(item, "name"));
					const QString key = uuid.isEmpty() ? QStringLiteral("name:") + name : QStringLiteral("uuid:") + uuid;
					if (!opaqueType.contains(key)) {
						obs_data_array_push_back(kept, item);
						continue;
					}
					m_opaqueItems.push_back({qstr(obs_data_get_string(src, "uuid")),
								 qstr(obs_data_get_string(src, "name")), int(j),
								 QByteArray(obs_data_get_json(item)), name, opaqueType.value(key)});
					changed = true;
				}
				if (changed)
					obs_data_set_array(settings, "items", kept);
			}
		}
	}
	if (!m_opaqueSources.empty() || !m_opaqueFilters.empty() || !m_opaqueGlobal.isEmpty())
		log::info("[collection] kept unchanged (type not loaded): %d source(s), %d scene item(s), %d filter(s), "
			  "%d global device(s)",
			  int(m_opaqueSources.size()), int(m_opaqueItems.size()), int(m_opaqueFilters.size()),
			  int(m_opaqueGlobal.size()));
}

// obs-browser lets a page call OBS Studio frontend functions when its
// webpage_control_level allows it. Spindle Studio does not provide those
// frontend callbacks; above "read OBS status" (1) some calls dereference a
// missing frontend object. Run such pages at level 1 and keep the original
// value next to it, so the setting round-trips and can be restored.
void ObsEngine::clampBrowserControl(obs_data_t *src)
{
	OBSDataAutoRelease settings = obs_data_get_obj(src, "settings");
	clampBrowserLevel(settings, obs_data_get_string(src, "name"));
}

void ObsEngine::restoreUnavailable(obs_data_t *save, obs_data_array_t *sources, obs_data_array_t *groups)
{
	auto insertChildren = [](obs_data_array_t *array, std::vector<const OpaqueChild *> children) {
		std::sort(children.begin(), children.end(),
			  [](const OpaqueChild *a, const OpaqueChild *b) { return a->index < b->index; });
		for (const OpaqueChild *c : children) {
			OBSDataAutoRelease obj = obs_data_create_from_json(c->json.constData());
			if (!obj)
				continue;
			const size_t at = std::min(size_t(std::max(0, c->index)), obs_data_array_count(array));
			obs_data_array_insert(array, at, obj);
		}
	};
	auto matches = [](const OpaqueChild &c, obs_data_t *owner) {
		const QString uuid = qstr(obs_data_get_string(owner, "uuid"));
		if (!c.ownerUuid.isEmpty() && !uuid.isEmpty())
			return c.ownerUuid == uuid;
		return c.ownerName == qstr(obs_data_get_string(owner, "name"));
	};
	std::vector<bool> itemPlaced(m_opaqueItems.size(), false);
	std::vector<bool> filterPlaced(m_opaqueFilters.size(), false);
	auto restoreFilters = [&](obs_data_t *owner) {
		std::vector<const OpaqueChild *> mine;
		for (size_t k = 0; k < m_opaqueFilters.size(); k++)
			if (!filterPlaced[k] && matches(m_opaqueFilters[k], owner)) {
				mine.push_back(&m_opaqueFilters[k]);
				filterPlaced[k] = true;
			}
		if (mine.empty())
			return;
		OBSDataArrayAutoRelease filters = obs_data_get_array(owner, "filters");
		if (!filters) {
			filters = obs_data_array_create();
			obs_data_set_array(owner, "filters", filters);
		}
		insertChildren(filters, mine);
	};

	for (obs_data_array_t *arr : {sources, groups}) {
		const size_t count = obs_data_array_count(arr);
		for (size_t i = 0; i < count; i++) {
			OBSDataAutoRelease src = obs_data_array_item(arr, i);
			restoreFilters(src);
			const QString type = savedTypeOf(src);
			if (type != QLatin1String("scene") && type != QLatin1String("group"))
				continue;
			std::vector<const OpaqueChild *> mine;
			for (size_t k = 0; k < m_opaqueItems.size(); k++)
				if (!itemPlaced[k] && matches(m_opaqueItems[k], src)) {
					mine.push_back(&m_opaqueItems[k]);
					itemPlaced[k] = true;
				}
			if (mine.empty())
				continue;
			OBSDataAutoRelease settings = obs_data_get_obj(src, "settings");
			if (!settings)
				continue;
			OBSDataArrayAutoRelease items = obs_data_get_array(settings, "items");
			if (!items) {
				items = obs_data_array_create();
				obs_data_set_array(settings, "items", items);
			}
			insertChildren(items, mine);
		}
	}
	for (const char *key : kGlobalAudioKeys) {
		OBSDataAutoRelease dev = obs_data_get_obj(save, key);
		if (dev) {
			restoreFilters(dev);
		} else if (m_opaqueGlobal.contains(QLatin1String(key))) {
			OBSDataAutoRelease raw = obs_data_create_from_json(m_opaqueGlobal.value(QLatin1String(key)).constData());
			if (raw)
				obs_data_set_obj(save, key, raw);
		}
	}
	for (const OpaqueSource &o : m_opaqueSources) {
		OBSDataAutoRelease obj = obs_data_create_from_json(o.json.constData());
		if (obj)
			obs_data_array_push_back(sources, obj);
	}
	for (size_t k = 0; k < m_opaqueItems.size(); k++)
		if (!itemPlaced[k])
			log::info("[collection] dropped kept item '%s': its scene '%s' was deleted",
				  m_opaqueItems[k].name.toUtf8().constData(), m_opaqueItems[k].ownerName.toUtf8().constData());
	for (size_t k = 0; k < m_opaqueFilters.size(); k++)
		if (!filterPlaced[k])
			log::info("[collection] dropped kept filter '%s': its source '%s' was deleted",
				  m_opaqueFilters[k].name.toUtf8().constData(), m_opaqueFilters[k].ownerName.toUtf8().constData());
}

QVector<PreservedData> ObsEngine::preservedData() const
{
	auto currentName = [](const QString &uuid, const QString &fallback) {
		if (uuid.isEmpty())
			return fallback;
		OBSSourceAutoRelease s = obs_get_source_by_uuid(uuid.toUtf8().constData());
		return s ? qstr(obs_source_get_name(s)) : fallback;
	};
	QVector<PreservedData> out;
	for (const OpaqueSource &o : m_opaqueSources)
		out.append({PreservedData::Kind::Source, o.name, o.typeId, QString(), QString()});
	for (const OpaqueChild &c : m_opaqueItems)
		out.append({PreservedData::Kind::SceneItem, c.name, c.typeId, currentName(c.ownerUuid, c.ownerName),
			    c.ownerUuid});
	for (const OpaqueChild &c : m_opaqueFilters)
		out.append({PreservedData::Kind::Filter, c.name, c.typeId, currentName(c.ownerUuid, c.ownerName),
			    c.ownerUuid});
	for (auto it = m_opaqueGlobal.cbegin(); it != m_opaqueGlobal.cend(); ++it) {
		OBSDataAutoRelease raw = obs_data_create_from_json(it.value().constData());
		out.append({PreservedData::Kind::GlobalDevice, raw ? qstr(obs_data_get_string(raw, "name")) : it.key(),
			    raw ? savedTypeOf(raw) : QString(), it.key(), QString()});
	}
	return out;
}

namespace {

void appendMissing(QVector<MissingAsset> &list, obs_source_t *target, MissingAsset::Owner owner,
		   const QString &ownerName, const QString &ownerUuid, const QString &filterName)
{
	obs_missing_files_t *files = obs_source_get_missing_files(target);
	if (!files)
		return;
	const size_t count = obs_missing_files_count(files);
	for (size_t i = 0; i < count; i++) {
		obs_missing_file_t *f = obs_missing_files_get_file(files, int(i));
		MissingAsset m;
		m.sourceName = ownerName;
		m.path = qstr(obs_missing_file_get_path(f));
		m.owner = owner;
		m.sourceUuid = ownerUuid;
		m.filterName = filterName;
		list.append(m);
	}
	obs_missing_files_destroy(files);
}

// A source (or scene) and the filters on it.
bool collectMissing(void *param, obs_source_t *source)
{
	auto *list = static_cast<QVector<MissingAsset> *>(param);
	const QString name = qstr(obs_source_get_name(source));
	const QString uuid = qstr(obs_source_get_uuid(source));
	appendMissing(*list, source, MissingAsset::Owner::Source, name, uuid, QString());
	struct Owner {
		QVector<MissingAsset> *list;
		QString name;
		QString uuid;
	} owner{list, name, uuid};
	obs_source_enum_filters(
		source,
		[](obs_source_t *, obs_source_t *filter, void *p) {
			auto *o = static_cast<Owner *>(p);
			appendMissing(*o->list, filter, MissingAsset::Owner::Filter, o->name, o->uuid,
				      qstr(obs_source_get_name(filter)));
		},
		&owner);
	return true;
}

bool sameMissingList(const QVector<MissingAsset> &a, const QVector<MissingAsset> &b)
{
	if (a.size() != b.size())
		return false;
	for (int i = 0; i < a.size(); i++)
		if (!a.at(i).sameFile(b.at(i)))
			return false;
	return true;
}

} // namespace

// Missing-file queries call into the plugins, which answer from state their
// deferred update writes on the graphics thread (obs_source_update on a video
// source only queues the update for the next video tick). Querying while an
// update is pending gives stale answers and reads memory the update may be
// freeing. So scans run here, on the UI thread that issues the updates, and
// only after the graphics thread has completed whole frames since the request.
void ObsEngine::afterGraphicsFrames(int frames, std::function<void()> fn)
{
	struct Fence {
		QPointer<ObsEngine> engine;
		int left;
		std::function<void()> fn;
		std::shared_ptr<bool> done;
	};
	auto done = std::make_shared<bool>(false);
	auto finish = [done](std::function<void()> &f) {
		if (*done)
			return;
		*done = true;
		auto run = std::move(f);
		run();
	};
	// Fallback: video stopped or being reset; nothing is pending then.
	auto fallback = std::make_shared<std::function<void()>>(fn);
	QTimer::singleShot(1500, this, [fallback, finish]() mutable { finish(*fallback); });
	if (!obs_initialized() || !obs_get_video())
		return;
	struct Queue {
		static void post(Fence *f)
		{
			obs_queue_task(
				OBS_TASK_GRAPHICS,
				[](void *param) {
					auto *fence = static_cast<Fence *>(param);
					QMetaObject::invokeMethod(
						QCoreApplication::instance(),
						[fence]() {
							std::unique_ptr<Fence> owned(fence);
							if (!owned->engine || *owned->done)
								return;
							if (--owned->left > 0 && obs_initialized() && obs_get_video()) {
								post(owned.release());
								return;
							}
							*owned->done = true;
							auto run = std::move(owned->fn);
							run();
						},
						Qt::QueuedConnection);
				},
				f, false);
		}
	};
	Queue::post(new Fence{this, std::max(1, frames), std::move(fn), done});
}

void ObsEngine::requestMissingScan()
{
	if (m_missingScanQueued)
		return;
	m_missingScanQueued = true;
	const quint64 generation = ++m_missingScanGeneration;
	afterGraphicsFrames(2, [this, generation]() {
		if (generation == m_missingScanGeneration)
			finishMissingScan();
	});
}

void ObsEngine::finishMissingScan()
{
	m_missingScanQueued = false;
	const bool changed = refreshMissingAssets();
	// Relinked files the sources have applied are no longer listed.
	m_relinkPending.removeIf([this](const MissingAsset &p) {
		return std::none_of(m_missing.cbegin(), m_missing.cend(), [&p](const MissingAsset &m) { return m.sameFile(p); });
	});
	if (!m_relinkPending.isEmpty() && ++m_relinkRescanTries < 10) {
		requestMissingScan(); // a plugin that applies the new path later than its update
	} else {
		m_relinkPending.clear();
		m_relinkRescanTries = 0;
	}
	if (changed)
		emit missingAssetsChanged();
}

bool ObsEngine::refreshMissingAssets()
{
	QVector<MissingAsset> found;
	obs_enum_sources(collectMissing, &found);
	obs_enum_scenes(collectMissing, &found); // filters on scenes (LUTs, masks)
	for (const NamedTransition &t : m_transitions)
		if (t.source)
			appendMissing(found, t.source, MissingAsset::Owner::Transition, t.name, QString(), QString());
	if (sameMissingList(found, m_missing))
		return false;
	m_missing = found;
	return true;
}

void ObsEngine::rescanMissingAssets()
{
	requestMissingScan();
}

bool ObsEngine::relinkMissingFile(const MissingAsset &asset, const QString &newPath, QString *error)
{
	auto fail = [error](const QString &why) {
		if (error)
			*error = why;
		return false;
	};
	const QFileInfo info(newPath);
	if (!info.isFile())
		return fail(QStringLiteral("The chosen file does not exist."));
	const QString target = QDir::fromNativeSeparators(info.absoluteFilePath());

	OBSSource owner;
	OBSSourceAutoRelease filter;
	obs_source_t *holder = nullptr;
	switch (asset.owner) {
	case MissingAsset::Owner::Source:
		owner = sourceByUuid(asset.sourceUuid);
		holder = owner;
		break;
	case MissingAsset::Owner::Filter:
		owner = sourceByUuid(asset.sourceUuid);
		if (owner)
			filter = obs_source_get_filter_by_name(owner, asset.filterName.toUtf8().constData());
		holder = filter;
		break;
	case MissingAsset::Owner::Transition:
		if (const NamedTransition *t = findTransition(asset.sourceName))
			holder = t->source;
		break;
	}
	if (!holder)
		return fail(QStringLiteral("“%1” is no longer in this collection.").arg(asset.sourceName));

	bool relinked = false;
	obs_missing_files_t *files = obs_source_get_missing_files(holder);
	const size_t count = files ? obs_missing_files_count(files) : 0;
	for (size_t i = 0; i < count && !relinked; i++) {
		obs_missing_file_t *f = obs_missing_files_get_file(files, int(i));
		if (QDir::cleanPath(qstr(obs_missing_file_get_path(f))) != QDir::cleanPath(asset.path))
			continue;
		obs_missing_file_issue_callback(f, target.toUtf8().constData());
		relinked = true;
	}
	if (files)
		obs_missing_files_destroy(files);
	if (!relinked)
		return fail(QStringLiteral("This file is no longer missing from “%1”.").arg(asset.sourceName));

	m_relinkPending.append(asset);
	m_relinkRescanTries = 0;
	requestMissingScan();
	if (asset.owner == MissingAsset::Owner::Transition)
		emit transitionsChanged();
	else
		emit sceneItemsChanged(currentSceneUuid()); // the collection changed: saved like any edit
	return true;
}

// --- audio ----------------------------------------------------------------

void ObsEngine::collectAudioSources(obs_scene_t *scene, std::vector<OBSSource> &out, QSet<QString> &seen,
				    int depth) const
{
	if (!scene || depth > 8)
		return;
	struct Ctx {
		const ObsEngine *self;
		std::vector<OBSSource> *out;
		QSet<QString> *seen;
		int depth;
	} ctx{this, &out, &seen, depth};
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
			auto *c = static_cast<Ctx *>(param);
			obs_source_t *source = obs_sceneitem_get_source(item);
			if (obs_sceneitem_is_group(item)) {
				c->self->collectAudioSources(obs_sceneitem_group_get_scene(item), *c->out, *c->seen,
							     c->depth + 1);
				return true;
			}
			if (obs_source_is_scene(source)) {
				c->self->collectAudioSources(obs_scene_from_source(source), *c->out, *c->seen,
							     c->depth + 1);
				return true;
			}
			if (!(obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO))
				return true;
			// Layers that never make a sound (the alerts scene's silent picture).
			OBSDataAutoRelease priv = obs_source_get_private_settings(source);
			if (obs_data_get_bool(priv, kMixerHiddenKey))
				return true;
			const QString uuid = qstr(obs_source_get_uuid(source));
			if (c->seen->contains(uuid))
				return true;
			c->seen->insert(uuid);
			c->out->emplace_back(source);
			return true;
		},
		&ctx);
}

QVector<AudioChannelInfo> ObsEngine::audioChannels() const
{
	QVector<AudioChannelInfo> out;
	QSet<QString> seen;
	auto describe = [](obs_source_t *source, const QString &role, bool global) {
		AudioChannelInfo info;
		info.sourceUuid = qstr(obs_source_get_uuid(source));
		info.name = qstr(obs_source_get_name(source));
		const char *unversioned = obs_source_get_unversioned_id(source);
		info.typeId = qstr(unversioned ? unversioned : obs_source_get_id(source));
		info.role = role;
		info.muted = obs_source_muted(source);
		info.volumeDb = obs_mul_to_db(obs_source_get_volume(source));
		info.monitoring = obs_source_get_monitoring_enabled(source);
		info.mixers = obs_source_get_audio_mixers(source);
		info.syncOffsetMs = int(obs_source_get_sync_offset(source) / 1000000);
		info.forceMono = (obs_source_get_flags(source) & OBS_SOURCE_FLAG_FORCE_MONO) != 0;
		info.balance = obs_source_get_balance_value(source);
		info.stereoInput = obs_source_get_speaker_layout(source) == SPEAKERS_STEREO;
		info.global = global;
		return info;
	};
	for (uint32_t ch = 1; ch <= 6; ch++) {
		OBSSourceAutoRelease source = obs_get_output_source(ch);
		if (!source || !(obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO))
			continue;
		seen.insert(qstr(obs_source_get_uuid(source)));
		out.append(describe(source, ch <= 2 ? QStringLiteral("desktop") : QStringLiteral("mic"), true));
	}
	std::vector<OBSSource> sceneSources;
	collectAudioSources(currentSceneRef(), sceneSources, seen, 0);
	for (const auto &s : sceneSources)
		out.append(describe(s, QStringLiteral("scene"), false));
	return out;
}

void ObsEngine::rebuildAudioMeters()
{
	if (m_shuttingDown)
		return;
	const QVector<AudioChannelInfo> channels = audioChannels();
	QSet<QString> wanted;
	for (const auto &c : channels)
		wanted.insert(c.sourceUuid);

	bool changed = false;
	for (auto it = m_meters.begin(); it != m_meters.end();) {
		if (!wanted.contains(it.key())) {
			m_audioSignals.remove(it.key());
			it = m_meters.erase(it);
			changed = true;
		} else {
			++it;
		}
	}
	for (const auto &c : channels) {
		if (m_meters.contains(c.sourceUuid))
			continue;
		OBSSource source = sourceByUuid(c.sourceUuid);
		if (!source)
			continue;
		m_meters.insert(c.sourceUuid, std::make_shared<ObsAudioMeter>(source));
		auto sigs = std::make_shared<std::vector<OBSSignal>>();
		signal_handler_t *sh = obs_source_get_signal_handler(source);
		for (const char *name : {"mute", "volume", "audio_mixers", "monitor"})
			sigs->emplace_back(sh, name, &ObsEngine::onSourceAudioChanged, this);
		m_audioSignals.insert(c.sourceUuid, sigs);
		changed = true;
	}
	if (changed)
		emit audioChannelsChanged();
}

AudioLevels ObsEngine::audioLevels(const QString &sourceUuid) const
{
	auto it = m_meters.constFind(sourceUuid);
	return it == m_meters.constEnd() ? AudioLevels() : (*it)->levels();
}

bool ObsEngine::setMuted(const QString &sourceUuid, bool muted)
{
	OBSSource source = sourceByUuid(sourceUuid);
	if (!source)
		return false;
	obs_source_set_muted(source, muted);
	return true;
}

bool ObsEngine::setVolumeDb(const QString &sourceUuid, float db)
{
	OBSSource source = sourceByUuid(sourceUuid);
	if (!source || std::isnan(db))
		return false;
	const float clamped = std::min(db, 26.0f); // OBS' own fader ceiling
	obs_source_set_volume(source, clamped <= -100.0f ? 0.0f : obs_db_to_mul(clamped));
	return true;
}

bool ObsEngine::setMonitoring(const QString &sourceUuid, bool enabled, QString *reason)
{
	OBSSource source = sourceByUuid(sourceUuid);
	if (!source)
		return false;
	if (enabled) {
		const QString id = qstr(obs_source_get_unversioned_id(source));
		if (id == QLatin1String("wasapi_output_capture") || id == QLatin1String("wasapi_process_output_capture")) {
			if (reason)
				*reason = QStringLiteral("Monitoring a desktop or application audio capture plays the "
							 "captured sound back into the same output, creating a feedback "
							 "loop. Spindle Studio does not allow it.");
			return false;
		}
	}
	obs_source_set_monitoring_enabled(source, enabled);
	return true;
}

bool ObsEngine::setMixers(const QString &sourceUuid, uint32_t mixers)
{
	OBSSource source = sourceByUuid(sourceUuid);
	if (!source)
		return false;
	obs_source_set_audio_mixers(source, mixers & 0x3F);
	return true;
}

bool ObsEngine::setSyncOffsetMs(const QString &sourceUuid, int ms)
{
	OBSSource source = sourceByUuid(sourceUuid);
	if (!source)
		return false;
	obs_source_set_sync_offset(source, int64_t(std::clamp(ms, kSyncOffsetMinMs, kSyncOffsetMaxMs)) * 1000000);
	return true;
}

bool ObsEngine::setForceMono(const QString &sourceUuid, bool mono)
{
	OBSSource source = sourceByUuid(sourceUuid);
	if (!source)
		return false;
	const uint32_t flags = obs_source_get_flags(source);
	obs_source_set_flags(source, mono ? (flags | OBS_SOURCE_FLAG_FORCE_MONO) : (flags & ~OBS_SOURCE_FLAG_FORCE_MONO));
	return true;
}

bool ObsEngine::setBalance(const QString &sourceUuid, float balance)
{
	OBSSource source = sourceByUuid(sourceUuid);
	if (!source || !std::isfinite(balance))
		return false;
	obs_source_set_balance_value(source, std::clamp(balance, 0.0f, 1.0f));
	return true;
}

QVector<DeviceInfo> ObsEngine::audioDevices(bool input) const
{
	QVector<DeviceInfo> out;
	const QString resolved = resolveTypeId(input ? QStringLiteral("wasapi_input_capture")
						     : QStringLiteral("wasapi_output_capture"));
	if (resolved.isEmpty())
		return out;
	obs_properties_t *props = obs_get_source_properties(resolved.toUtf8().constData());
	if (!props)
		return out;
	if (obs_property_t *p = obs_properties_get(props, "device_id")) {
		const size_t count = obs_property_list_item_count(p);
		for (size_t i = 0; i < count; i++)
			out.append({qstr(obs_property_list_item_string(p, i)), qstr(obs_property_list_item_name(p, i))});
	}
	obs_properties_destroy(props);
	return out;
}

QVector<DeviceInfo> ObsEngine::monitoringDevices() const
{
	QVector<DeviceInfo> out;
	out.append({QStringLiteral("default"), QStringLiteral("Default")});
	obs_enum_audio_monitoring_devices(
		[](void *param, const char *name, const char *id) {
			static_cast<QVector<DeviceInfo> *>(param)->append({qstr(id), qstr(name)});
			return true;
		},
		&out);
	return out;
}

QString ObsEngine::globalAudioDevice(const QString &role) const
{
	const uint32_t channel = role == QLatin1String("mic") ? 3 : 1;
	OBSSourceAutoRelease source = obs_get_output_source(channel);
	if (!source)
		return QString();
	OBSDataAutoRelease settings = obs_source_get_settings(source);
	return qstr(obs_data_get_string(settings, "device_id"));
}

bool ObsEngine::setGlobalAudioDevice(const QString &role, const QString &deviceId, QString *error)
{
	const bool mic = role == QLatin1String("mic");
	const uint32_t channel = mic ? 3 : 1;
	if (deviceId.isEmpty() || deviceId == QLatin1String("disabled")) {
		obs_set_output_source(channel, nullptr);
		rebuildAudioMeters();
		emit audioChannelsChanged();
		return true;
	}
	const QString typeId = resolveTypeId(mic ? QStringLiteral("wasapi_input_capture")
						 : QStringLiteral("wasapi_output_capture"));
	if (typeId.isEmpty()) {
		if (error)
			*error = QStringLiteral("Audio capture is not available in this build.");
		return false;
	}
	OBSSourceAutoRelease existing = obs_get_output_source(channel);
	if (existing && qstr(obs_source_get_id(existing)) == typeId) {
		OBSDataAutoRelease settings = obs_data_create();
		obs_data_set_string(settings, "device_id", deviceId.toUtf8().constData());
		obs_source_update(existing, settings);
	} else {
		OBSDataAutoRelease settings = obs_data_create();
		obs_data_set_string(settings, "device_id", deviceId.toUtf8().constData());
		const QString name = uniqueSourceName(mic ? QStringLiteral("Mic/Aux") : QStringLiteral("Desktop Audio"));
		OBSSourceAutoRelease source = obs_source_create(typeId.toUtf8().constData(), name.toUtf8().constData(),
								settings, nullptr);
		if (!source) {
			if (error)
				*error = QStringLiteral("The audio device could not be opened.");
			return false;
		}
		obs_set_output_source(channel, source);
	}
	rebuildAudioMeters();
	emit audioChannelsChanged();
	return true;
}

QString ObsEngine::monitoringFeedbackRisk() const
{
	int monitoredInputs = 0;
	for (const auto &c : audioChannels())
		if (c.monitoring && (c.typeId == QLatin1String("wasapi_input_capture") ||
				     c.typeId == QLatin1String("dshow_input")))
			monitoredInputs++;
	if (monitoredInputs == 0)
		return QString();
	return QStringLiteral("%1 microphone source(s) are monitored. Use headphones: monitoring a microphone "
			      "through speakers feeds it back into the microphone.")
		.arg(monitoredInputs);
}

// --- recording ------------------------------------------------------------

QVector<EncoderTypeInfo> ObsEngine::videoEncoders() const
{
	QVector<EncoderTypeInfo> out;
	const char *id = nullptr;
	for (size_t i = 0; obs_enum_encoder_types(i, &id); i++) {
		if (obs_get_encoder_type(id) != OBS_ENCODER_VIDEO)
			continue;
		const uint32_t caps = obs_get_encoder_caps(id);
		if (caps & (OBS_ENCODER_CAP_DEPRECATED | OBS_ENCODER_CAP_INTERNAL))
			continue;
		EncoderTypeInfo info;
		info.id = qstr(id);
		info.displayName = qstr(obs_encoder_get_display_name(id));
		info.codec = qstr(obs_get_encoder_codec(id));
		info.hardware = (caps & OBS_ENCODER_CAP_PASS_TEXTURE) || info.id.contains(QLatin1String("nvenc")) ||
				info.id.contains(QLatin1String("qsv")) || info.id.contains(QLatin1String("amf"));
		out.append(info);
	}
	return out;
}

QString ObsEngine::resolveVideoEncoder(const QString &requested) const
{
	const QVector<EncoderTypeInfo> encoders = videoEncoders();
	auto has = [&encoders](const QString &id) {
		return std::any_of(encoders.begin(), encoders.end(), [&id](const EncoderTypeInfo &e) { return e.id == id; });
	};
	if (!requested.isEmpty())
		return has(requested) ? requested : QString();
	for (const char *pref : {"obs_nvenc_h264_tex", "obs_qsv11_v2", "h264_texture_amf", "obs_x264"})
		if (has(QLatin1String(pref)))
			return QLatin1String(pref);
	return encoders.isEmpty() ? QString() : encoders.front().id;
}

SettingsEditor *ObsEngine::createEncoderEditor(QWidget *parent, const QString &encoderId, const QString &settingsJson)
{
	if (encoderId.isEmpty())
		return nullptr;
	return createEncoderSettingsEditor(parent, encoderId, settingsJson);
}

void ObsEngine::setRecordingPhase(OutputPhase phase, const QString &error)
{
	m_recStatus.phase = phase;
	if (phase == OutputPhase::Failed)
		m_recStatus.lastError = error;
	else if (phase == OutputPhase::Starting)
		m_recStatus.lastError.clear();
	emit recordingStatusChanged(m_recStatus);
}

void ObsEngine::releaseRecording()
{
	m_recSignals.clear();
	m_recOutput = nullptr;
	m_recVideoEncoder = nullptr;
	m_recAudioEncoders.clear();
}

bool ObsEngine::startRecording(const RecordingConfig &config, QString *error)
{
	auto fail = [this, error](const QString &message) {
		if (error)
			*error = message;
		log::error("[recording] could not start: %s", message.toUtf8().constData());
		releaseRecording();
		setRecordingPhase(OutputPhase::Failed, message);
		return false;
	};

	if (m_recStatus.phase == OutputPhase::Starting || m_recStatus.phase == OutputPhase::Active ||
	    m_recStatus.phase == OutputPhase::Stopping) {
		if (error)
			*error = QStringLiteral("A recording is already in progress.");
		return false;
	}
	releaseRecording();

	if (config.directory.trimmed().isEmpty())
		return fail(QStringLiteral("Choose a recording folder in Settings › Output."));
	QDir dir(config.directory);
	if (!dir.exists() && !QDir().mkpath(config.directory))
		return fail(QStringLiteral("The recording folder “%1” does not exist and could not be created.")
				    .arg(QDir::toNativeSeparators(config.directory)));
	const QFileInfo dirInfo(dir.absolutePath());
	if (!dirInfo.isDir() || !dirInfo.isWritable())
		return fail(QStringLiteral("The recording folder “%1” is not writable.")
				    .arg(QDir::toNativeSeparators(dir.absolutePath())));
	const qint64 freeBytes = freeBytesFor(dir.absolutePath());
	if (freeBytes == 0)
		return fail(QStringLiteral("The recording drive is full."));
	if (freeBytes > 0 && freeBytes < kMinRecordFreeBytes)
		return fail(QStringLiteral("Less than 512 MB is free on the recording drive (%1 MB).")
				    .arg(freeBytes / (1024 * 1024)));
	if (freeBytes < 0)
		log::warn("[recording] Windows could not report the free space on the recording drive; recording "
			  "anyway");

	const QString encoderId = resolveVideoEncoder(config.videoEncoderId);
	if (encoderId.isEmpty())
		return fail(config.videoEncoderId.isEmpty()
				    ? QStringLiteral("No video encoder is available.")
				    : QStringLiteral("The selected encoder “%1” is not available on this system.")
					      .arg(config.videoEncoderId));

	if (!(config.tracks & 0x3F))
		return fail(QStringLiteral("Select at least one audio track to record."));

	QString format = config.format;
	const char *outputId = "ffmpeg_muxer";
	QString ext = format;
	if (format == QLatin1String("hybrid_mp4")) {
		outputId = "mp4_output";
		ext = QStringLiteral("mp4");
	} else if (format == QLatin1String("hybrid_mov")) {
		outputId = "mov_output";
		ext = QStringLiteral("mov");
	} else if (!(format == QLatin1String("mkv") || format == QLatin1String("mp4") ||
		     format == QLatin1String("mov") || format == QLatin1String("flv"))) {
		return fail(QStringLiteral("Unsupported recording format “%1”.").arg(format));
	}

	char *generated = os_generate_formatted_filename(ext.toUtf8().constData(), true,
							 config.filenameFormat.toUtf8().constData());
	QString fileName = qstr(generated);
	bfree(generated);
	fileName = fileName.replace(QLatin1Char('/'), QLatin1Char('-')).replace(QLatin1Char('\\'), QLatin1Char('-'));
	QString path = dir.absoluteFilePath(fileName);
	for (int n = 2; QFileInfo::exists(path) && n < 1000; n++)
		path = dir.absoluteFilePath(QStringLiteral("%1 (%2).%3").arg(QFileInfo(fileName).completeBaseName(), QString::number(n), ext));

	OBSDataAutoRelease vset = config.videoEncoderSettingsJson.isEmpty()
					  ? obs_data_create()
					  : obs_data_create_from_json(config.videoEncoderSettingsJson.toUtf8().constData());
	if (!vset)
		return fail(QStringLiteral("The saved encoder settings are not valid JSON."));
	m_recVideoEncoder = obs_video_encoder_create(encoderId.toUtf8().constData(), "spindle_record_video", vset,
						     nullptr);
	if (!m_recVideoEncoder)
		return fail(QStringLiteral("The video encoder “%1” could not be created.").arg(encoderId));
	obs_encoder_set_video(m_recVideoEncoder, obs_get_video());

	for (size_t track = 0; track < 6; track++) {
		if (!(config.tracks & (1u << track)))
			continue;
		OBSDataAutoRelease aset = obs_data_create();
		obs_data_set_int(aset, "bitrate", std::clamp(config.audioBitrateKbps, 32, 512));
		const QByteArray name = QStringLiteral("spindle_record_audio_%1").arg(track + 1).toUtf8();
		OBSEncoderAutoRelease enc = obs_audio_encoder_create(config.audioEncoderId.toUtf8().constData(),
								     name.constData(), aset, track, nullptr);
		if (!enc)
			return fail(QStringLiteral("The audio encoder “%1” could not be created.").arg(config.audioEncoderId));
		obs_encoder_set_audio(enc, obs_get_audio());
		m_recAudioEncoders.push_back(std::move(enc));
	}

	OBSDataAutoRelease oset = obs_data_create();
	obs_data_set_string(oset, "path", QDir::toNativeSeparators(path).toUtf8().constData());
	m_recOutput = obs_output_create(outputId, "spindle_record", oset, nullptr);
	if (!m_recOutput)
		return fail(QStringLiteral("The recording output could not be created."));
	obs_output_set_video_encoder(m_recOutput, m_recVideoEncoder);
	for (size_t i = 0; i < m_recAudioEncoders.size(); i++)
		obs_output_set_audio_encoder(m_recOutput, m_recAudioEncoders[i], i);

	signal_handler_t *sh = obs_output_get_signal_handler(m_recOutput);
	m_recSignals.emplace_back(sh, "start", &ObsEngine::onRecordingStart, this);
	m_recSignals.emplace_back(sh, "stopping", &ObsEngine::onRecordingStopping, this);
	m_recSignals.emplace_back(sh, "stop", &ObsEngine::onRecordingStop, this);

	m_recStatus = OutputStatus();
	m_recStatus.path = path;
	m_recStatus.encoderName = qstr(obs_encoder_get_display_name(encoderId.toUtf8().constData()));
	setRecordingPhase(OutputPhase::Starting);

	if (!obs_output_start(m_recOutput)) {
		const QString detail = qstr(obs_output_get_last_error(m_recOutput));
		return fail(detail.isEmpty() ? QStringLiteral("The recording could not start (encoder or output error).")
					     : detail);
	}
	log::info("[recording] starting: encoder=%s format=%s tracks=0x%x", encoderId.toUtf8().constData(),
		  format.toUtf8().constData(), config.tracks);
	return true;
}

void ObsEngine::stopRecording()
{
	if (!m_recOutput)
		return;
	if (m_recStatus.phase == OutputPhase::Starting || m_recStatus.phase == OutputPhase::Active) {
		setRecordingPhase(OutputPhase::Stopping);
		obs_output_stop(m_recOutput);
	}
}

OutputStatus ObsEngine::recordingStatus() const
{
	OutputStatus status = m_recStatus;
	if (m_recOutput && status.phase == OutputPhase::Active) {
		status.droppedFrames = uint32_t(std::max(0, obs_output_get_frames_dropped(m_recOutput)));
		status.totalFrames = uint32_t(std::max(0, obs_output_get_total_frames(m_recOutput)));
		if (m_recTimer.isValid())
			status.elapsedMs = m_recTimer.elapsed();
	}
	return status;
}

// --- diagnostics ----------------------------------------------------------

EngineStats ObsEngine::stats(const QString &recordingDirectory)
{
	EngineStats s;
	if (!m_started)
		return s;
	s.activeFps = obs_get_active_fps();
	obs_video_info ovi;
	if (obs_get_video_info(&ovi)) {
		s.targetFps = ovi.fps_den ? double(ovi.fps_num) / double(ovi.fps_den) : 0.0;
		s.baseWidth = ovi.base_width;
		s.baseHeight = ovi.base_height;
		s.outputWidth = ovi.output_width;
		s.outputHeight = ovi.output_height;
	}
	s.avgRenderMs = double(obs_get_average_frame_time_ns()) / 1000000.0;
	s.renderLagged = obs_get_lagged_frames();
	s.renderTotal = obs_get_total_frames();
	if (video_t *video = obs_get_video()) {
		s.encodeSkipped = video_output_get_skipped_frames(video);
		s.encodeTotal = video_output_get_total_frames(video);
	}
	// os_cpu_usage_info_query measures since its previous call, so a second
	// caller (a diagnostics export) would shorten the health monitor's next
	// interval. Queries closer than 900 ms apart reuse the last reading.
	if (!m_cpuInfo) {
		s.cpuPercent = -1.0;
	} else if (!m_cpuTimer.isValid() || m_cpuTimer.elapsed() >= 900) {
		m_cpuPercent = os_cpu_usage_info_query(m_cpuInfo);
		m_cpuTimer.start();
		s.cpuPercent = m_cpuPercent;
	} else {
		s.cpuPercent = m_cpuPercent;
	}
	s.residentBytes = os_get_proc_resident_size();

	// Disk space is polled at most every 5 s (a syscall, but not free).
	if (!recordingDirectory.isEmpty() &&
	    (recordingDirectory != m_diskDir || !m_diskTimer.isValid() || m_diskTimer.elapsed() > 5000)) {
		m_diskDir = recordingDirectory;
		m_diskTimer.start();
		QString probe = recordingDirectory;
		while (!probe.isEmpty() && !QFileInfo::exists(probe)) {
			const QString parent = QFileInfo(probe).absolutePath();
			if (parent == probe)
				break;
			probe = parent;
		}
		const qint64 free = freeBytesFor(probe);
		m_diskKnown = free >= 0;
		m_diskFree = m_diskKnown ? uint64_t(free) : 0;
	}
	s.diskKnown = m_diskKnown;
	s.diskFreeBytes = m_diskFree;

	// Capture sources in the program scene that show nothing: an unhooked
	// game capture, a closed window, an unplugged camera report zero size.
	if (OBSScene scene = currentSceneRef()) {
		struct Count {
			int sources = 0;
			int stalled = 0;
		} count;
		obs_scene_enum_items(
			scene,
			[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
				auto *c = static_cast<Count *>(param);
				if (!obs_sceneitem_visible(item))
					return true;
				obs_source_t *src = obs_sceneitem_get_source(item);
				const char *id = src ? obs_source_get_unversioned_id(src) : nullptr;
				if (id && (!strcmp(id, "game_capture") || !strcmp(id, "window_capture") ||
					   !strcmp(id, "dshow_input"))) {
					++c->sources;
					if (obs_source_get_width(src) == 0 || obs_source_get_height(src) == 0)
						++c->stalled;
				}
				return true;
			},
			&count);
		s.captureSources = count.sources;
		s.captureStalled = count.stalled;
	}
	return s;
}

PreviewView *ObsEngine::createProgramPreview(QWidget *parent)
{
	auto *preview = new ObsPreview(this, parent);
	m_previews.append(preview);
	return preview;
}

} // namespace spindle::engine

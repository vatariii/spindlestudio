// SPDX-License-Identifier: GPL-2.0-or-later
//
// Spindle Studio engine contract, version 1.2.
//
// These plain value types are the ONLY data that crosses the boundary between
// the UI / creator services and a broadcast engine adapter. They intentionally
// contain no libobs types so a future engine (or an out-of-process engine
// host) can implement the same contract. Additive changes bump the minor
// version; any removal or semantic change bumps the major version.
#pragma once

#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cmath>
#include <cstdint>

namespace spindle::engine {

inline constexpr int kContractMajor = 1;
inline constexpr int kContractMinor = 2; // 1.1: registeredTypeIds(); 1.2: preservedData()

enum class EngineHealth { Stopped, Starting, Ready, Degraded, Failed };

struct VideoConfig {
	uint32_t baseWidth = 1920;
	uint32_t baseHeight = 1080;
	uint32_t outputWidth = 1920;
	uint32_t outputHeight = 1080;
	uint32_t fpsNum = 60;
	uint32_t fpsDen = 1;
	QString colorFormat = QStringLiteral("NV12");   // NV12 | I420 | I444 | P010 | BGRA
	QString colorSpace = QStringLiteral("709");     // 601 | 709 | sRGB | 2100PQ | 2100HLG
	QString colorRange = QStringLiteral("Partial"); // Partial (limited) | Full
	QString scaleFilter = QStringLiteral("bicubic"); // bilinear | bicubic | lanczos | area
};

struct AudioConfig {
	uint32_t sampleRate = 48000;
	QString channelSetup = QStringLiteral("Stereo"); // Mono | Stereo
	QString monitoringDeviceId = QStringLiteral("default");
	QString monitoringDeviceName = QStringLiteral("Default");
};

struct RecordingConfig {
	QString directory;
	QString format = QStringLiteral("hybrid_mp4"); // hybrid_mp4 | hybrid_mov | mkv | mp4 | mov | flv
	QString filenameFormat = QStringLiteral("Spindle %CCYY-%MM-%DD %hh-%mm-%ss");
	QString videoEncoderId;           // empty = automatic (hardware first)
	QString videoEncoderSettingsJson; // explicit overrides only; empty = encoder defaults
	QString audioEncoderId = QStringLiteral("ffmpeg_aac");
	int audioBitrateKbps = 160;
	uint32_t tracks = 0x1; // bit i => mixer track i + 1
};

struct TransitionConfig {
	QString type = QStringLiteral("fade_transition"); // fade_transition | cut_transition
	int durationMs = 300;
};

struct ProfileConfig {
	QString name = QStringLiteral("Spindle Test");
	VideoConfig video;
	AudioConfig audio;
	RecordingConfig recording;
	TransitionConfig transition;
};

enum class OutputPhase { Inactive, Starting, Active, Stopping, Failed };

struct OutputStatus {
	OutputPhase phase = OutputPhase::Inactive;
	QString lastError;
	QString path;
	qint64 elapsedMs = 0;
	uint32_t droppedFrames = 0;
	uint32_t totalFrames = 0;
	QString encoderName;
};

struct EngineStats {
	double activeFps = 0.0;
	double targetFps = 0.0;
	double avgRenderMs = 0.0;
	uint32_t renderLagged = 0;
	uint32_t renderTotal = 0;
	uint32_t encodeSkipped = 0;
	uint32_t encodeTotal = 0;
	double cpuPercent = -1.0; // < 0 means unavailable
	uint64_t residentBytes = 0;
	bool diskKnown = false;
	uint64_t diskFreeBytes = 0;
	uint32_t baseWidth = 0;
	uint32_t baseHeight = 0;
	uint32_t outputWidth = 0;
	uint32_t outputHeight = 0;
};

struct SceneInfo {
	QString uuid;
	QString name;
};

struct SceneItemInfo {
	int64_t id = 0;
	QString sourceUuid;
	QString name;
	QString typeId;
	QString typeName;
	bool visible = true;
	bool locked = false;
	bool hasVideo = false;
	bool hasAudio = false;
	bool isScene = false;
	bool isGroup = false;
	bool unavailableType = false; // type not provided by this build: kept as opaque data
	int missingFiles = 0;
};

struct ItemTransform {
	double posX = 0.0;
	double posY = 0.0;
	double rotation = 0.0;
	double scaleX = 1.0;
	double scaleY = 1.0;
	uint32_t alignment = 5; // OBS_ALIGN_TOP | OBS_ALIGN_LEFT
	int boundsType = 0;     // 0 = none
	double boundsWidth = 0.0;
	double boundsHeight = 0.0;
	int cropLeft = 0;
	int cropTop = 0;
	int cropRight = 0;
	int cropBottom = 0;
	uint32_t sourceWidth = 0;
	uint32_t sourceHeight = 0;
};

struct AudioChannelInfo {
	QString sourceUuid;
	QString name;
	QString typeId;
	QString role; // "desktop", "mic", "scene"
	bool muted = false;
	float volumeDb = 0.0f;
	bool monitoring = false;
	uint32_t mixers = 0x1;
	bool global = false;
};

struct AudioLevels {
	int channels = 0;
	float peakDb[2] = {-INFINITY, -INFINITY};
	float magnitudeDb[2] = {-INFINITY, -INFINITY};
};

struct DeviceInfo {
	QString id;
	QString name;
};

struct SourceTypeInfo {
	QString id;
	QString displayName;
	bool video = false;
	bool audio = false;
	bool available = true;
	QString reason; // why unavailable
};

struct EncoderTypeInfo {
	QString id;
	QString displayName;
	QString codec;
	bool hardware = false;
};

struct MissingAsset {
	QString sourceName;
	QString path;
};

// Collection data whose type this build cannot load (a plugin that is not
// installed or not loaded). libobs refuses to instantiate such sources and
// filters, so the engine sets the raw data aside on load and writes it back
// unchanged, in place, on save. (Contract 1.2)
struct PreservedData {
	enum class Kind { Source, SceneItem, Filter, GlobalDevice };
	Kind kind = Kind::Source;
	QString name;      // source, item or filter name
	QString typeId;    // unavailable type id
	QString owner;     // scene (items) or source (filters) name; empty otherwise
	QString ownerUuid; // scene or source uuid, when known
};

} // namespace spindle::engine

Q_DECLARE_METATYPE(spindle::engine::OutputStatus)

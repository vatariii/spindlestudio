// SPDX-License-Identifier: GPL-2.0-or-later
//
// Spindle Studio engine contract; the version is kContractMajor.kContractMinor below.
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
inline constexpr int kContractMinor = 15; // 1.1: registeredTypeIds(); 1.2: preservedData(); 1.3: streaming;
                                          // 1.4: filters, source settings, shared sources, stream scaling;
                                          // 1.5: AudioLevels::inputPeakDb; 1.6: createAudition();
                                          // 1.7: named transitions, per-scene transition overrides;
                                          // 1.8: browser events and reload (dispatchBrowserEvent);
                                          // 1.9: alert stages (media cue playback), sourceOnProgram();
                                          // 1.10: AlertStage::ready() (bounded readiness before play)
                                          // 1.11: per-source sync offset, mono downmix and balance
                                          // 1.12: sourceTypeChoices() (a type's own list choices)
                                          // 1.13: Studio Mode (preview scene, transitionToProgram,
                                          //       createStudioPreview, editSceneUuid)
                                          // 1.14: missing media owners (MissingAsset::owner, sourceUuid,
                                          //       filterName), relinkMissingFile, rescanMissingAssets
                                          // 1.15: holdSavedVisibility (a save keeps the state a
                                          //       temporary visibility change is to end on)

// One choice a source type offers for a list setting: the value stored in the
// settings and the type's own (translated) label for it.
struct PropertyChoice {
	QString value;
	QString label;
};

// Sync offset range accepted by setSyncOffsetMs (the range OBS Studio's
// Advanced Audio Properties offer).
inline constexpr int kSyncOffsetMinMs = -950;
inline constexpr int kSyncOffsetMaxMs = 20000;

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
	// Audio libobs keeps in reserve from the start, in milliseconds (rounded to
	// whole mix ticks; 0: none, as in OBS Studio). See ObsAudioFloor.cpp.
	int bufferFloorMs = 64;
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
	// Any registered transition id: fade_transition, cut_transition,
	// swipe_transition, slide_transition, fade_to_color_transition,
	// wipe_transition, obs_stinger_transition.
	QString type = QStringLiteral("fade_transition");
	int durationMs = 300;
	QString settingsJson; // type-specific settings (stinger path, direction, ...); empty = defaults
};


// Streaming (contract 1.3). The stream key is never part of StreamConfig: it
// is passed to startStreaming() at the moment of use and is not retained by
// the engine beyond the libobs service object of the running stream.
struct StreamConfig {
	QString service = QStringLiteral("twitch"); // twitch | custom
	QString server = QStringLiteral("auto");    // twitch: "auto" or an ingest URL; custom: rtmp(s)://host/app
	QString videoEncoderId;                      // empty = automatic (hardware first)
	QString videoEncoderSettingsJson;            // explicit overrides only
	int videoBitrateKbps = 6000;
	int keyframeSec = 2;
	QString audioEncoderId = QStringLiteral("ffmpeg_aac");
	int audioBitrateKbps = 160;
	int liveTrack = 0;     // mixer index of the live mix (0 = track 1)
	bool vodTrack = false; // Twitch VOD track: a second audio track on the stream
	int vodTrackIndex = 1; // mixer index of the VOD-safe mix (1 = track 2)
	int reconnectRetries = 20;
	int reconnectDelaySec = 2;
	// Encoded size of the stream. 0 = the canvas output size. Smaller values
	// scale on the GPU for this encoder only (e.g. a 1440p canvas recorded at
	// 1440p and streamed at 1080p).
	uint32_t scaledWidth = 0;
	uint32_t scaledHeight = 0;
	// Let the service clamp bitrate and keyframe interval to its published
	// limits. When it changes a value, the change is reported, never silent.
	bool applyServiceLimits = true;
};

struct ProfileConfig {
	QString name = QStringLiteral("Default");
	VideoConfig video;
	AudioConfig audio;
	RecordingConfig recording;
	TransitionConfig transition;
	StreamConfig stream; // never contains the stream key
};

enum class StreamPhase { Idle, Validating, Connecting, Live, Reconnecting, Stopping, Failed };

struct StreamStatus {
	StreamPhase phase = StreamPhase::Idle;
	QString lastError;
	QString serviceName;   // "Twitch", "Custom RTMP"
	QString serverDisplay; // ingest URL, never the key
	bool loopbackTest = false; // custom endpoint on this computer (local test, not public)
	qint64 elapsedMs = 0;      // time since the output confirmed it was live
	int reconnectAttempts = 0;
	uint32_t droppedFrames = 0;
	uint32_t totalFrames = 0;
	uint64_t bytesSent = 0;
	double kbps = 0.0;
	float congestion = 0.0f;
	int connectTimeMs = 0;
	QString encoderName;
	QString videoCodec;
	int videoBitrateKbps = 0; // after service limits
	uint32_t width = 0;       // encoded size
	uint32_t height = 0;
	int keyframeSec = 0;
	bool vodTrackActive = false;
	QStringList adjustments; // values the service changed, for the UI
};

struct IngestServer {
	QString name;
	QString url;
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
	// Capture sources (game, window, video device) visible in the program
	// scene, and how many of them currently deliver no picture (unhooked,
	// closed or unplugged: zero size while shown).
	int captureSources = 0;
	int captureStalled = 0;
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
	bool selected = false; // libobs' per-item flag the editor outline is drawn from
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
	// Contract 1.11. Saved with the collection as libobs saves them.
	int syncOffsetMs = 0;   // added delay; negative plays the sound earlier
	bool forceMono = false; // downmixed to mono before mixing
	float balance = 0.5f;   // 0 left, 0.5 centre, 1 right; acts on stereo input only
	bool stereoInput = false; // the source currently delivers stereo
};

// Levels in dBFS from the libobs volume meter. peak and magnitude are after
// the source's fader (gain), as libobs reports them, and are still measured
// while the source is muted; inputPeak is before the fader, to check the
// input gain. (Contract 1.5: inputPeakDb added.)
struct AudioLevels {
	int channels = 0;
	float peakDb[2] = {-INFINITY, -INFINITY};
	float magnitudeDb[2] = {-INFINITY, -INFINITY};
	float inputPeakDb[2] = {-INFINITY, -INFINITY};
};

// Filters (contract 1.4). Filter names are unique per source, as in libobs.
struct FilterInfo {
	QString name;
	QString typeId;   // unversioned id
	QString typeName; // display name; empty when the type is unavailable
	bool enabled = true;
	bool configurable = true;
};

struct FilterTypeInfo {
	QString id; // id to create (newest registered version)
	QString displayName;
	bool audio = false;
	bool video = false;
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

// Named transitions (contract 1.7). Like OBS Studio's Scene Transitions dock,
// the open collection owns a list of transitions: the two built-ins (Fade and
// Cut, always present) plus any number of configured ones (stingers, swipes,
// ...), each with its own name and settings. One of them is the current
// transition; a scene may override it for switches to that scene.
struct TransitionInfo {
	QString name;
	QString typeId;
	QString typeName;
	bool builtin = false;       // Fade and Cut: cannot be removed or renamed
	bool fixedDuration = false; // the transition decides its own length (Cut, Stinger)
	bool configurable = false;  // has a properties view
	bool available = true;      // false: type not loaded; the data is kept unchanged
	QString mediaPath;          // stinger video (and track matte), for display and relink
	bool mediaMissing = false;
};

// A media file a source, filter or transition of the open collection refers
// to but that is not on disk. (Owner fields: contract 1.14.)
struct MissingAsset {
	enum class Owner { Source, Filter, Transition };
	QString sourceName; // the source (or scene) the file belongs to; the transition's name for a transition
	QString path;
	Owner owner = Owner::Source;
	QString sourceUuid; // that source or scene; empty for a transition
	QString filterName; // the filter on that source that needs the file; empty otherwise

	bool sameFile(const MissingAsset &o) const
	{
		return owner == o.owner && sourceUuid == o.sourceUuid && filterName == o.filterName &&
		       sourceName == o.sourceName && path == o.path;
	}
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

// --- alert stages (contract 1.9) ---------------------------------------------------

enum class MediaState { None, Playing, Opening, Buffering, Paused, Stopped, Ended, Error };

// One alert to play: a picture (usually a transparent video), an optional
// separate sound and an optional caption, placed on the canvas. Files are
// played as they are (never re-encoded); the caption is plain text.
struct AlertCue {
	QString videoFile;              // local file; required
	QString audioFile;              // local file; empty = the video's own sound, if it has one
	double volume = 1.0;            // linear 0..1, applied to the sound that plays
	QString caption;                // plain text; empty = no caption
	QString captionSettingsJson;    // text source settings (font, colours, outline) as a JSON object
	ItemTransform videoTransform;   // position, alignment and scale on the canvas
	ItemTransform captionTransform;
};

struct AlertPlayback {
	bool loaded = false;   // a cue is set
	bool playing = false;  // play() was called and stop() has not been
	MediaState video = MediaState::None;
	MediaState audio = MediaState::None;
	int64_t videoMs = -1;  // position; -1 when unknown
	int64_t videoDurationMs = -1;
	int64_t audioMs = -1;
	int64_t audioDurationMs = -1;
	bool onProgram = false; // program stage: the alert scene is part of the output now
};

} // namespace spindle::engine

Q_DECLARE_METATYPE(spindle::engine::OutputStatus)
Q_DECLARE_METATYPE(spindle::engine::StreamStatus)

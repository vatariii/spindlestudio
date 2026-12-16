// SPDX-License-Identifier: GPL-2.0-or-later
//
// BroadcastEngine: the typed, versioned boundary between the Spindle Studio
// workspace (UI + creator services) and a broadcast engine adapter.
//
// Rules for implementations:
//  * All methods are called on the Qt main thread.
//  * Signals are always emitted on the Qt main thread (adapters must marshal
//    engine-thread callbacks with queued invocations).
//  * Nothing here may block on network, disk-heavy work or the render/audio
//    threads; long operations report progress through signals.
//  * The only concrete adapter is ObsEngine (libobs in-process).
#pragma once

#include "engine/EngineTypes.hpp"

#include <QObject>
#include <QSize>

#include <functional>
#include <optional>

class QWidget;

namespace spindle::engine {

// Editor widget for engine-specific option sets (e.g. encoder settings).
class SettingsEditor {
public:
	virtual ~SettingsEditor() = default;
	virtual QString settingsJson() const = 0;
	virtual QWidget *widget() = 0;
};

// Program preview surface created by an adapter. Guides (selection, safe
// areas) are drawn only into the preview, never into the program output.
class PreviewView {
public:
	virtual ~PreviewView() = default;
	virtual QWidget *widget() = 0;
	virtual void setZoom(float zoom) = 0; // 0 = fit; 1.0 = 100 %
	virtual float zoom() const = 0;
	virtual void setSafeAreas(bool on) = 0;
	virtual bool safeAreas() const = 0;
	virtual void setRenderingEnabled(bool enabled) = 0;
	virtual bool renderingEnabled() const = 0;
};

// Isolated audition of a source (contract 1.6): a private copy of the source,
// rendered only in its own view over a checkerboard. The copy is never added
// to a scene, never reaches the program output or a recording, and changing
// it never changes the live source. The caller copies settingsJson() to the
// live source when the user applies the change.
class SourceAudition {
public:
	virtual ~SourceAudition() = default;
	virtual QWidget *widget() = 0;
	// Settings set on the copy (not defaults), as a JSON object.
	virtual QString settingsJson() const = 0;
	// Merges the JSON object into the copy's settings.
	virtual bool updateSettings(const QString &patchJson, QString *error) = 0;
	// The copy's current size in canvas pixels (0x0 while it draws nothing).
	virtual QSize sourceSize() const = 0;
	virtual void setRenderingEnabled(bool enabled) = 0;
	// Contract 1.8: for a browser-source copy, dispatches a DOM CustomEvent
	// named eventName on the page's window, with detail = the JSON object.
	// eventName must match [a-z][a-z0-9-]{0,31}; jsonObject must parse as a
	// JSON object (max 256 KiB). False for other source types.
	virtual bool dispatchBrowserEvent(const QString &eventName, const QString &jsonObject)
	{
		Q_UNUSED(eventName)
		Q_UNUSED(jsonObject)
		return false;
	}
	// Contract 1.8: reloads a browser-source copy's page (no cache).
	virtual bool reloadBrowserPage() { return false; }
};

// Plays alert cues (contract 1.9, ready() 1.10). Two kinds:
//  - A private stage owns a private scene the size of the canvas that is never
//    part of the output: its picture shows only in widget(), its sound plays
//    only on the monitoring device (and not at all while muted).
//  - A program stage drives three items of a scene in the collection (video,
//    sound, caption). The items stay hidden while idle; play() shows them
//    together, so both media start in the same video frame. Nothing plays
//    unless the scene is part of the output (onProgram).
// load() opens the files while hidden; ready() says when both are open and
// their first frames decoded, so play() starts without delay. The caller
// bounds the wait and reports a clip that never gets ready as an error.
class AlertStage {
public:
	virtual ~AlertStage() = default;
	virtual QWidget *widget() = 0; // private stage: its view; program stage: nullptr
	virtual bool isPrivate() const = 0;
	// Program stage: its scene and items still exist.
	virtual bool valid() const = 0;
	virtual bool load(const AlertCue &cue, QString *error) = 0;
	virtual bool ready() const = 0;
	virtual bool play(QString *error) = 0;
	virtual void stop() = 0;
	virtual AlertPlayback playback() const = 0;
	// Private stage: mutes or unmutes its sound (the picture is unaffected).
	virtual void setAudible(bool audible) = 0;
	// Private stage: draw the view or not (hidden pages stop drawing).
	virtual void setRenderingEnabled(bool enabled) = 0;
};

class BroadcastEngine : public QObject {
	Q_OBJECT

public:
	using QObject::QObject;
	~BroadcastEngine() override = default;

	int contractMajor() const { return kContractMajor; }
	int contractMinor() const { return kContractMinor; }

	// Lifecycle ----------------------------------------------------------
	virtual bool start(const ProfileConfig &profile, QString *error) = 0;
	virtual void shutdown() = 0;
	virtual EngineHealth health() const = 0;
	virtual QString description() const = 0;
	virtual QStringList loadedModules() const = 0;

	// Configuration ------------------------------------------------------
	virtual bool applyVideo(const VideoConfig &video, QString *error) = 0;
	virtual bool applyMonitoringDevice(const AudioConfig &audio, QString *error) = 0;
	virtual void applyTransition(const TransitionConfig &transition) = 0;
	virtual bool outputsActive() const = 0;
	// "Stop streaming", "Stop recording" or "Stop streaming and recording",
	// whichever outputs are running (for messages that refuse a change
	// while outputs run). Empty when none is.
	QString stopOutputsFirstText() const;

	// Scene collections --------------------------------------------------
	virtual bool loadCollection(const QString &file, QString *error) = 0;
	virtual bool saveCollection(const QString &file, const QString &name, QString *error) = 0;
	virtual void clearCollection() = 0;
	// The open collection's missing media as of the last scan. Scans run a
	// couple of frames after a load or any change to items, filters or
	// transitions, once the sources have applied their settings.
	virtual QVector<MissingAsset> missingAssets() const = 0;
	// Asks for a scan (same timing); emits missingAssetsChanged() when the
	// list differs. (1.14)
	virtual void rescanMissingAssets() = 0;
	// Points one missing file at newPath (an existing file) through the owning
	// source's own replace-file callback, the mechanism OBS Studio's Missing
	// Files dialog uses. The source applies it on its next video tick; the
	// list is rescanned after that and missingAssetsChanged() emitted. (1.14)
	virtual bool relinkMissingFile(const MissingAsset &asset, const QString &newPath, QString *error) = 0;
	// Unavailable-type data kept unchanged in the open collection. (1.2)
	virtual QVector<PreservedData> preservedData() const = 0;

	// Scenes -------------------------------------------------------------
	virtual QVector<SceneInfo> scenes() const = 0;
	virtual QString currentSceneUuid() const = 0;
	virtual bool setCurrentScene(const QString &uuid) = 0;
	virtual QString createScene(const QString &name, QString *error) = 0;
	virtual QString duplicateScene(const QString &uuid, const QString &name, QString *error) = 0;
	virtual bool renameSource(const QString &uuid, const QString &name, QString *error) = 0;
	virtual bool removeScene(const QString &uuid, QString *error) = 0;
	virtual bool moveScene(const QString &uuid, int delta) = 0;
	virtual QString uniqueSourceName(const QString &base) const = 0;

	// Scene items --------------------------------------------------------
	virtual QVector<SceneItemInfo> sceneItems(const QString &sceneUuid) const = 0;
	virtual QVector<SourceTypeInfo> sourceTypes() const = 0;
	virtual bool isSourceTypeAvailable(const QString &typeId) const = 0;
	// Every input, filter and transition type id registered by the loaded
	// modules (versioned and unversioned), plus "scene" and "group". Used to
	// report unsupported data before an import. (Contract 1.1)
	virtual QStringList registeredTypeIds() const = 0;
	// The choices a loaded source type offers for one of its list settings, in
	// the type's own order and words, disabled entries left out; empty when the
	// type is not loaded or has no such list. Lets a panel follow the plugin
	// actually installed instead of a copy of its lists. Main thread. (1.12)
	virtual QVector<PropertyChoice> sourceTypeChoices(const QString &typeId, const QString &key) const = 0;
	virtual int64_t addSource(const QString &sceneUuid, const QString &typeId, const QString &name,
				  const QString &settingsJson, QString *error) = 0;
	virtual int64_t addExistingScene(const QString &sceneUuid, const QString &nestedSceneUuid, QString *error) = 0;
	virtual bool removeItem(const QString &sceneUuid, int64_t itemId) = 0;
	virtual bool setItemVisible(const QString &sceneUuid, int64_t itemId, bool visible) = 0;
	// What a save writes as one item's visibility while a temporary change is
	// on program (an automation "for N seconds"): the state it is to end on,
	// so a save made meanwhile (an autosave, say) never keeps what was meant
	// to pass. nullopt ends the hold; loading or clearing a collection ends
	// every hold. (1.15)
	virtual void holdSavedVisibility(const QString &sceneUuid, int64_t itemId, std::optional<bool> visible) = 0;
	virtual bool setItemLocked(const QString &sceneUuid, int64_t itemId, bool locked) = 0;
	virtual bool moveItem(const QString &sceneUuid, int64_t itemId, int delta) = 0;
	virtual bool itemTransform(const QString &sceneUuid, int64_t itemId, ItemTransform *out) const = 0;
	virtual bool setItemTransform(const QString &sceneUuid, int64_t itemId, const ItemTransform &t) = 0;
	virtual bool resetItemTransform(const QString &sceneUuid, int64_t itemId) = 0;
	virtual bool fitItemToScreen(const QString &sceneUuid, int64_t itemId) = 0;
	virtual void selectItem(const QString &sceneUuid, int64_t itemId) = 0;
	virtual int64_t selectedItem() const = 0;
	virtual bool openItemProperties(QWidget *parent, const QString &sceneUuid, int64_t itemId) = 0;
	virtual QString sourceSettingsJson(const QString &sourceUuid) const = 0;
	// Contract 1.4 -------------------------------------------------------
	// Merges the JSON object into the source settings and applies it.
	virtual bool updateSourceSettings(const QString &sourceUuid, const QString &settingsJson, QString *error) = 0;
	// onClosed runs when the (non-blocking) dialog is closed, however it ends.
	virtual bool openSourcePropertiesByUuid(QWidget *parent, const QString &sourceUuid,
						std::function<void()> onClosed = {}) = 0;
	// Adds a reference to an existing source (same identity, no second
	// instance: a browser overlay or media file plays once).
	virtual int64_t addExistingSource(const QString &sceneUuid, const QString &sourceUuid, QString *error) = 0;
	// Every input source in the collection, for "add existing".
	virtual QVector<SceneItemInfo> allSources() const = 0;

	// Filters (contract 1.4) ---------------------------------------------
	virtual QVector<FilterTypeInfo> filterTypes(bool audio) const = 0;
	virtual QVector<FilterInfo> filters(const QString &sourceUuid) const = 0;
	virtual bool addFilter(const QString &sourceUuid, const QString &typeId, const QString &name,
			       const QString &settingsJson, QString *error) = 0;
	virtual bool removeFilter(const QString &sourceUuid, const QString &filterName) = 0;
	virtual bool moveFilter(const QString &sourceUuid, const QString &filterName, int delta) = 0;
	virtual bool setFilterEnabled(const QString &sourceUuid, const QString &filterName, bool enabled) = 0;
	virtual bool openFilterProperties(QWidget *parent, const QString &sourceUuid, const QString &filterName) = 0;
	virtual QVector<QString> transitionTypes() const = 0;

	// Named transitions (contract 1.7) ------------------------------------
	// Saved in the scene collection exactly like OBS Studio does
	// ("transitions", "current_transition", "transition_duration", and a
	// scene's private "transition" / "transition_duration" override).
	virtual QVector<TransitionInfo> transitions() const = 0;
	virtual QString currentTransition() const = 0;
	virtual bool setCurrentTransition(const QString &name, QString *error) = 0;
	// Duration for transitions whose length is not fixed (Fade, Swipe, ...).
	virtual int transitionDurationMs() const = 0;
	virtual void setTransitionDurationMs(int ms) = 0;
	virtual bool addTransition(const QString &typeId, const QString &name, const QString &settingsJson,
				   QString *error) = 0;
	virtual bool removeTransition(const QString &name, QString *error) = 0;
	virtual bool renameTransition(const QString &from, const QString &to, QString *error) = 0;
	virtual QString transitionSettingsJson(const QString &name) const = 0;
	// Merges the JSON object into the transition's settings.
	virtual bool updateTransitionSettings(const QString &name, const QString &settingsJson, QString *error) = 0;
	virtual bool openTransitionProperties(QWidget *parent, const QString &name) = 0;
	// Empty name = no override. durationMs 0 = the transition's default.
	virtual QString sceneTransitionOverride(const QString &sceneUuid, int *durationMs = nullptr) const = 0;
	virtual bool setSceneTransitionOverride(const QString &sceneUuid, const QString &name, int durationMs) = 0;
	// The transition the last scene switch actually used (QA, diagnostics).
	virtual QString lastSwitchTransition() const = 0;

	// Audio --------------------------------------------------------------
	virtual QVector<AudioChannelInfo> audioChannels() const = 0;
	virtual AudioLevels audioLevels(const QString &sourceUuid) const = 0;
	virtual bool setMuted(const QString &sourceUuid, bool muted) = 0;
	virtual bool setVolumeDb(const QString &sourceUuid, float db) = 0;
	virtual bool setMonitoring(const QString &sourceUuid, bool enabled, QString *reason) = 0;
	virtual bool setMixers(const QString &sourceUuid, uint32_t mixers) = 0;
	// Contract 1.11. Values are clamped to their ranges (sync offset
	// kSyncOffsetMinMs..kSyncOffsetMaxMs, balance 0..1).
	virtual bool setSyncOffsetMs(const QString &sourceUuid, int ms) = 0;
	virtual bool setForceMono(const QString &sourceUuid, bool mono) = 0;
	virtual bool setBalance(const QString &sourceUuid, float balance) = 0;
	virtual QVector<DeviceInfo> audioDevices(bool input) const = 0;
	virtual QVector<DeviceInfo> monitoringDevices() const = 0;
	virtual QString globalAudioDevice(const QString &role) const = 0;
	virtual bool setGlobalAudioDevice(const QString &role, const QString &deviceId, QString *error) = 0;
	virtual QString monitoringFeedbackRisk() const = 0;

	// Outputs ------------------------------------------------------------
	virtual bool startRecording(const RecordingConfig &config, QString *error) = 0;
	virtual void stopRecording() = 0;
	virtual OutputStatus recordingStatus() const = 0;
	// Streaming (contract 1.3) --------------------------------------------
	// False when the build lacks the RTMP output or services; the UI then
	// explains why instead of offering Go Live.
	virtual bool streamingAvailable() const = 0;
	virtual QString streamingUnavailableReason() const = 0;
	virtual QVector<IngestServer> ingestServers(const QString &service) const = 0;
	// Starts only after explicit user confirmation in the UI. The key is used
	// for this stream only and is not stored by the engine.
	virtual bool startStreaming(const StreamConfig &config, const QString &streamKey, QString *error) = 0;
	// Graceful stop: sends the remaining buffered data, then disconnects.
	virtual void stopStreaming() = 0;
	// Immediate stop, also cancels connecting and reconnect attempts.
	virtual void cancelStreaming() = 0;
	virtual StreamStatus streamingStatus() const = 0;

	// Encoders -----------------------------------------------------------
	virtual QVector<EncoderTypeInfo> videoEncoders() const = 0;
	virtual QString resolveVideoEncoder(const QString &requested) const = 0;
	virtual SettingsEditor *createEncoderEditor(QWidget *parent, const QString &encoderId,
						    const QString &settingsJson) = 0;

	// Diagnostics --------------------------------------------------------
	virtual EngineStats stats(const QString &recordingDirectory) = 0;

	// Preview ------------------------------------------------------------
	virtual PreviewView *createProgramPreview(QWidget *parent) = 0;
	// Contract 1.6: a private copy of a source of typeId with the given
	// settings (a JSON object; empty for the type's defaults). Returns null
	// when the type is not loaded. The caller owns the result.
	virtual SourceAudition *createAudition(const QString &typeId, const QString &settingsJson, QWidget *parent,
					       QString *error) = 0;

	// Browser pages (contract 1.8) -----------------------------------------
	// Dispatches a DOM CustomEvent on the window of a browser source's page
	// (obs-browser's javascript_event). The page receives the JSON object as
	// event.detail; obs-browser re-serializes it, so it cannot become script.
	// Same rules as SourceAudition::dispatchBrowserEvent. Fire-and-forget: a
	// page that has not finished loading does not receive the event.
	virtual bool dispatchBrowserEvent(const QString &sourceUuid, const QString &eventName,
					  const QString &jsonObject) = 0;
	// Reloads a browser source's page without cache.
	virtual bool reloadBrowserSource(const QString &sourceUuid) = 0;

	// Alert stages (contract 1.9) -------------------------------------------
	// A private stage with its own view. The caller owns the result.
	virtual AlertStage *createPrivateAlertStage(QWidget *parent, QString *error) = 0;
	// A program stage driving existing items of a scene: a media source for
	// the video, one for the sound and a text source for the caption.
	virtual AlertStage *bindAlertStage(const QString &sceneUuid, int64_t videoItem, int64_t audioItem,
					   int64_t captionItem, QString *error) = 0;
	// Whether a source is part of the program output right now.
	virtual bool sourceOnProgram(const QString &sourceUuid) const = 0;

	// Studio Mode (1.13) ---------------------------------------------------
	// Off (the default): one scene, the program, edited where it plays. On:
	// the owner edits a Preview scene and commits it to Program with an
	// explicit transition. Program is always output channel 0 (stream,
	// recording, audio mix); Preview is drawn only in its own display and
	// never reaches an output or the mix. Layout edits to the preview scene
	// (position, visibility, order, items added) stay off Program unless that
	// scene is on Program too (the same scene, or nested in it). A source's
	// settings, filters and audio belong to the source and change everywhere
	// it is shown: the UI says so instead of claiming an isolation that libobs
	// does not give. Automation and the control services act on Program.
	virtual bool studioMode() const = 0;
	virtual void setStudioMode(bool on) = 0;
	// Studio Mode: the preview scene; otherwise the program scene.
	virtual QString previewSceneUuid() const = 0;
	// Studio Mode only; false when it is off or the scene is unknown.
	virtual bool setPreviewScene(const QString &uuid) = 0;
	// The scene the editing panels follow: Preview in Studio Mode, otherwise
	// Program.
	QString editSceneUuid() const { return studioMode() ? previewSceneUuid() : currentSceneUuid(); }
	// Selecting a scene from the scene list: the preview in Studio Mode,
	// otherwise the program.
	bool selectScene(const QString &uuid) { return studioMode() ? setPreviewScene(uuid) : setCurrentScene(uuid); }
	// Commits Preview to Program with the transition a scene switch would use
	// (the preview scene's override wins), or as a cut. Preview keeps its
	// scene. Studio Mode only; false with a reason when Preview and Program
	// already show the same scene.
	virtual bool transitionToProgram(bool cut, QString *error) = 0;
	// A display of the preview scene, editable like the program preview. The
	// program preview turns read-only while Studio Mode is on.
	virtual PreviewView *createStudioPreview(QWidget *parent) = 0;

signals:
	void scenesChanged();
	void currentSceneChanged(const QString &uuid);
	// A timed transition on the output has ended: the scene it left is no
	// longer active on Program (UIC-8).
	void programTransitionFinished();
	void sceneItemsChanged(const QString &sceneUuid);
	void itemTransformChanged(const QString &sceneUuid, qint64 itemId);
	void selectionChanged(const QString &sceneUuid, qint64 itemId);
	void audioChannelsChanged();
	void audioStateChanged(const QString &sourceUuid);
	void filtersChanged(const QString &sourceUuid);
	void recordingStatusChanged(const spindle::engine::OutputStatus &status);
	void streamingStatusChanged(const spindle::engine::StreamStatus &status);
	void videoConfigChanged();
	void collectionLoaded();
	void transitionsChanged(); // list, current transition, duration or a scene override (1.7)
	void engineMessage(const QString &level, const QString &text);
	// Studio Mode (1.13).
	void studioModeChanged(bool on);
	void previewSceneChanged(const QString &uuid);
	// The scene the editing panels follow changed (editSceneUuid()).
	void editSceneChanged(const QString &uuid);
	// missingAssets() changed (1.14).
	void missingAssetsChanged();
};

} // namespace spindle::engine

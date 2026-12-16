// SPDX-License-Identifier: GPL-2.0-or-later
//
// ObsEngine: in-process libobs adapter implementing the BroadcastEngine
// contract. Uses upstream OBS core modules (capture, encoders, outputs,
// filters) unchanged; only an allowlisted set of non-frontend modules is
// loaded (see kAllowedModules in ObsEngine.cpp).
#pragma once

#include "engine/BroadcastEngine.hpp"
#include "engine/ObsAudioFloor.hpp"

#include <obs.hpp>

#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QPointer>
#include <QSet>

#include <functional>
#include <memory>
#include <vector>

struct os_cpu_usage_info;
struct profiler_name_store;

namespace spindle::engine {

// Private source setting (the OBS convention) that keeps a source out of the
// audio mixer.
inline constexpr const char *kMixerHiddenKey = "mixer_hidden";
// Private setting on a filter Studio manages itself (the per-event alert
// level); such filters stay out of the filter list and last in the chain.
inline constexpr const char *kManagedFilterKey = "spindle_managed";
bool isManagedFilter(obs_source_t *filter);
void keepManagedFiltersLast(obs_source_t *source);

class ObsAudioMeter;
class ObsPreview;

class ObsEngine final : public BroadcastEngine {
	Q_OBJECT

public:
	explicit ObsEngine(const QString &moduleConfigDir, QObject *parent = nullptr);
	~ObsEngine() override;

	// QA only: the free space recording checks and Insights see, in bytes
	// (-1: Windows could not tell). enabled=false returns to the real drive.
	static void qaOverrideFreeSpace(bool enabled, qint64 bytes = 0);

	// Before start(): obs-browser reads this when its module loads.
	void setBrowserHardwareAcceleration(bool enabled) { m_browserHwAccel = enabled; }

	bool start(const ProfileConfig &profile, QString *error) override;
	void shutdown() override;
	EngineHealth health() const override { return m_health; }
	QString description() const override;
	QStringList loadedModules() const override { return m_loadedModules; }

	bool applyVideo(const VideoConfig &video, QString *error) override;
	bool applyMonitoringDevice(const AudioConfig &audio, QString *error) override;
	void applyTransition(const TransitionConfig &transition) override;
	bool outputsActive() const override;

	bool loadCollection(const QString &file, QString *error) override;
	bool saveCollection(const QString &file, const QString &name, QString *error) override;
	void clearCollection() override;
	QVector<MissingAsset> missingAssets() const override { return m_missing; }
	void rescanMissingAssets() override;
	bool relinkMissingFile(const MissingAsset &asset, const QString &newPath, QString *error) override;
	QVector<PreservedData> preservedData() const override;

	QVector<SceneInfo> scenes() const override;
	QString currentSceneUuid() const override;
	bool setCurrentScene(const QString &uuid) override;
	QString createScene(const QString &name, QString *error) override;
	QString duplicateScene(const QString &uuid, const QString &name, QString *error) override;
	bool renameSource(const QString &uuid, const QString &name, QString *error) override;
	bool removeScene(const QString &uuid, QString *error) override;
	bool moveScene(const QString &uuid, int delta) override;
	QString uniqueSourceName(const QString &base) const override;

	QVector<SceneItemInfo> sceneItems(const QString &sceneUuid) const override;
	QVector<SourceTypeInfo> sourceTypes() const override;
	bool isSourceTypeAvailable(const QString &typeId) const override;
	QStringList registeredTypeIds() const override;
	QVector<PropertyChoice> sourceTypeChoices(const QString &typeId, const QString &key) const override;
	int64_t addSource(const QString &sceneUuid, const QString &typeId, const QString &name,
			  const QString &settingsJson, QString *error) override;
	int64_t addExistingScene(const QString &sceneUuid, const QString &nestedSceneUuid, QString *error) override;
	bool removeItem(const QString &sceneUuid, int64_t itemId) override;
	bool setItemVisible(const QString &sceneUuid, int64_t itemId, bool visible) override;
	void holdSavedVisibility(const QString &sceneUuid, int64_t itemId, std::optional<bool> visible) override;
	bool setItemLocked(const QString &sceneUuid, int64_t itemId, bool locked) override;
	bool moveItem(const QString &sceneUuid, int64_t itemId, int delta) override;
	bool itemTransform(const QString &sceneUuid, int64_t itemId, ItemTransform *out) const override;
	bool setItemTransform(const QString &sceneUuid, int64_t itemId, const ItemTransform &t) override;
	bool resetItemTransform(const QString &sceneUuid, int64_t itemId) override;
	bool fitItemToScreen(const QString &sceneUuid, int64_t itemId) override;
	void selectItem(const QString &sceneUuid, int64_t itemId) override;
	int64_t selectedItem() const override { return m_selectedItem; }
	bool openItemProperties(QWidget *parent, const QString &sceneUuid, int64_t itemId) override;
	QString sourceSettingsJson(const QString &sourceUuid) const override;
	bool updateSourceSettings(const QString &sourceUuid, const QString &settingsJson, QString *error) override;
	bool openSourcePropertiesByUuid(QWidget *parent, const QString &sourceUuid,
					std::function<void()> onClosed = {}) override;
	int64_t addExistingSource(const QString &sceneUuid, const QString &sourceUuid, QString *error) override;
	QVector<SceneItemInfo> allSources() const override;

	QVector<FilterTypeInfo> filterTypes(bool audio) const override;
	QVector<FilterInfo> filters(const QString &sourceUuid) const override;
	bool addFilter(const QString &sourceUuid, const QString &typeId, const QString &name, const QString &settingsJson,
		       QString *error) override;
	bool removeFilter(const QString &sourceUuid, const QString &filterName) override;
	bool moveFilter(const QString &sourceUuid, const QString &filterName, int delta) override;
	bool setFilterEnabled(const QString &sourceUuid, const QString &filterName, bool enabled) override;
	bool openFilterProperties(QWidget *parent, const QString &sourceUuid, const QString &filterName) override;
	QVector<QString> transitionTypes() const override;

	QVector<TransitionInfo> transitions() const override;
	QString currentTransition() const override { return m_currentTransition; }
	bool setCurrentTransition(const QString &name, QString *error) override;
	int transitionDurationMs() const override { return m_transitionDurationMs; }
	void setTransitionDurationMs(int ms) override;
	bool addTransition(const QString &typeId, const QString &name, const QString &settingsJson,
			   QString *error) override;
	bool removeTransition(const QString &name, QString *error) override;
	bool renameTransition(const QString &from, const QString &to, QString *error) override;
	QString transitionSettingsJson(const QString &name) const override;
	bool updateTransitionSettings(const QString &name, const QString &settingsJson, QString *error) override;
	bool openTransitionProperties(QWidget *parent, const QString &name) override;
	QString sceneTransitionOverride(const QString &sceneUuid, int *durationMs = nullptr) const override;
	bool setSceneTransitionOverride(const QString &sceneUuid, const QString &name, int durationMs) override;
	QString lastSwitchTransition() const override { return m_lastSwitchTransition; }

	QVector<AudioChannelInfo> audioChannels() const override;
	AudioLevels audioLevels(const QString &sourceUuid) const override;
	bool setMuted(const QString &sourceUuid, bool muted) override;
	bool setVolumeDb(const QString &sourceUuid, float db) override;
	bool setMonitoring(const QString &sourceUuid, bool enabled, QString *reason) override;
	bool setMixers(const QString &sourceUuid, uint32_t mixers) override;
	bool setSyncOffsetMs(const QString &sourceUuid, int ms) override;
	bool setForceMono(const QString &sourceUuid, bool mono) override;
	bool setBalance(const QString &sourceUuid, float balance) override;
	QVector<DeviceInfo> audioDevices(bool input) const override;
	QVector<DeviceInfo> monitoringDevices() const override;
	QString globalAudioDevice(const QString &role) const override;
	bool setGlobalAudioDevice(const QString &role, const QString &deviceId, QString *error) override;
	QString monitoringFeedbackRisk() const override;

	bool startRecording(const RecordingConfig &config, QString *error) override;
	void stopRecording() override;
	OutputStatus recordingStatus() const override;

	bool streamingAvailable() const override;
	QString streamingUnavailableReason() const override;
	QVector<IngestServer> ingestServers(const QString &service) const override;
	bool startStreaming(const StreamConfig &config, const QString &streamKey, QString *error) override;
	void stopStreaming() override;
	void cancelStreaming() override;
	StreamStatus streamingStatus() const override;

	QVector<EncoderTypeInfo> videoEncoders() const override;
	QString resolveVideoEncoder(const QString &requested) const override;
	SettingsEditor *createEncoderEditor(QWidget *parent, const QString &encoderId,
					    const QString &settingsJson) override;

	EngineStats stats(const QString &recordingDirectory) override;

	PreviewView *createProgramPreview(QWidget *parent) override;
	SourceAudition *createAudition(const QString &typeId, const QString &settingsJson, QWidget *parent,
				       QString *error) override;
	bool dispatchBrowserEvent(const QString &sourceUuid, const QString &eventName,
				  const QString &jsonObject) override;
	bool reloadBrowserSource(const QString &sourceUuid) override;
	AlertStage *createPrivateAlertStage(QWidget *parent, QString *error) override;
	AlertStage *bindAlertStage(const QString &sceneUuid, int64_t videoItem, int64_t audioItem, int64_t captionItem,
				   QString *error) override;
	bool sourceOnProgram(const QString &sourceUuid) const override;

	bool studioMode() const override { return m_studioMode; }
	void setStudioMode(bool on) override;
	QString previewSceneUuid() const override;
	bool setPreviewScene(const QString &uuid) override;
	bool transitionToProgram(bool cut, QString *error) override;
	PreviewView *createStudioPreview(QWidget *parent) override;

	// Adapter-internal helpers used by ObsPreview (main thread only).
	OBSScene currentSceneRef() const;
	void notifyItemTransformChanged(int64_t itemId);
	void notifySelectionFromPreview(const QString &sceneUuid, int64_t itemId);

private:
	bool loadModules(QString *error);
	void loadSpindlePlugins();
	bool hookGuardAllowsWinCapture(QString *reason) const;
	int resetVideo(const VideoConfig &video);
	// Named transitions (ObsTransitions.cpp).
	struct NamedTransition {
		QString name;
		OBSSourceAutoRelease source; // private transition source
		bool builtin = false;
	};
	void initBuiltinTransitions();
	NamedTransition *findTransition(const QString &name);
	const NamedTransition *findTransition(const QString &name) const;
	obs_source_t *createTransitionSource(const QString &typeId, const QString &name, obs_data_t *settings);
	void setOutputTransition(obs_source_t *transition);
	void releaseCustomTransitions();
	void loadTransitions(obs_data_t *collection);
	void saveTransitions(obs_data_t *save) const;
	QString uniqueTransitionName(const QString &base) const;
	TransitionInfo describeTransition(const NamedTransition &t) const;
	void connectSceneSignals(obs_source_t *sceneSource);
	void disconnectSceneSignals(const QString &uuid);
	void rebuildAudioMeters();
	void releaseRecording();
	void setRecordingPhase(OutputPhase phase, const QString &error = QString());
	bool refreshMissingAssets(); // true when the list changed; UI thread, after a graphics fence only
	void requestMissingScan();
	void finishMissingScan();
	// Keeps libobs' 1 ms timer while an output runs, hidden window or not.
	void updateFramePacing();
	// Runs fn on this thread once the graphics thread has completed `frames`
	// task round trips (so source updates requested before the call have
	// been applied), or after a fallback delay when no frames are rendering.
	void afterGraphicsFrames(int frames, std::function<void()> fn);
	void ensureCurrentSceneValid();
	void addSceneRef(obs_source_t *scene);
	void dropSceneRef(obs_source_t *scene);
	void collectAudioSources(obs_scene_t *scene, std::vector<OBSSource> &out, QSet<QString> &seen,
				 int depth) const;
	QString resolveTypeId(const QString &typeId) const;

	OBSScene sceneByUuid(const QString &uuid) const;
	OBSSceneItem itemById(const QString &sceneUuid, int64_t id) const;
	OBSSource sourceByUuid(const QString &uuid) const;
	QString unloadFailureMessage() const;

	// libobs signal trampolines (any thread) -> queued main-thread work.
	static void onSourceCreate(void *data, calldata_t *cd);
	static void onTransitionStop(void *data, calldata_t *cd);
	static void onBrowserUpdate(void *data, calldata_t *cd);
	static void onSourceRemove(void *data, calldata_t *cd);
	static void onSourceRename(void *data, calldata_t *cd);
	static void onSceneItemSignal(void *data, calldata_t *cd);
	static void onSceneItemTransform(void *data, calldata_t *cd);
	static void onSourceAudioChanged(void *data, calldata_t *cd);
	static void onRecordingStart(void *data, calldata_t *cd);
	static void onRecordingStopping(void *data, calldata_t *cd);
	static void onRecordingStop(void *data, calldata_t *cd);
	static void onStreamStart(void *data, calldata_t *cd);
	static void onStreamStopping(void *data, calldata_t *cd);
	static void onStreamStop(void *data, calldata_t *cd);
	static void onStreamReconnect(void *data, calldata_t *cd);
	static void onStreamReconnectSuccess(void *data, calldata_t *cd);
	void setStreamPhase(StreamPhase phase, const QString &error = QString());
	void releaseStream();
	void stopStreamForShutdown();

	void queueSceneItemsChanged(const QString &sceneUuid);
	void queueTransformChanged(const QString &sceneUuid, int64_t itemId);
	void queueAudioState(const QString &sourceUuid);
	bool onMainThread() const;

	QString m_moduleConfigDir;
	EngineHealth m_health = EngineHealth::Stopped;
	bool m_started = false;
	bool m_shuttingDown = false;
	bool m_loadingCollection = false;
	bool m_unloadFailed = false; // sticky: a clear left sources alive
	QStringList m_unloadFailure;
	QStringList m_loadedModules;
	QStringList m_failedModules;
	bool m_browserHwAccel = true;
	void clampBrowserControl(obs_data_t *src);
	void registerSpindleSources();
	bool m_winCaptureAllowed = false;
	QString m_winCaptureNote;

	// The transition set as program output (one of m_transitions, or an
	// override used for the last switch).
	OBSSource m_transition;
	TransitionConfig m_transitionConfig; // profile transition (legacy, contract < 1.7)
	std::vector<NamedTransition> m_transitions; // Fade, Cut, then the collection's own
	QString m_currentTransition = QStringLiteral("Fade");
	int m_transitionDurationMs = 300;
	QString m_lastSwitchTransition;
	QVector<QByteArray> m_opaqueTransitions; // entries whose type this build lacks, kept verbatim

	// Scenes are owned here (strong refs, UI order). libobs destroys a scene
	// as soon as nothing references it, exactly like the upstream frontend.
	std::vector<OBSSource> m_sceneOrder;
	OBSWeakSource m_currentScene;
	int64_t m_selectedItem = 0;

	// Studio Mode (ObsStudioMode.cpp). The preview scene is held strongly and
	// counted as showing (obs_source_inc_showing), as the OBS Studio frontend
	// does, so its sources render while previewed; it is never active.
	bool m_studioMode = false;
	OBSSource m_previewScene;
	bool m_forceCut = false; // the next program switch cuts (transitionToProgram)
	void setPreviewSource(obs_source_t *scene);
	// Clears libobs' selected flag on every item of a scene (ENG-1).
	void clearSelectionFlags(obs_source_t *sceneSource);
	void ensurePreviewSceneValid();
	OBSSource sceneSourceByUuid(const QString &uuid) const;

	// Collection keys Spindle does not interpret (modules, transitions,
	// projectors, canvases, ...) are carried through unchanged on save.
	OBSDataAutoRelease m_collectionExtras;
	// Saved visibility of items under a temporary change: scene or group
	// uuid + "#" + item id -> the state to save (holdSavedVisibility).
	QHash<QString, bool> m_visibilityHolds;

	struct SceneSignals {
		std::vector<OBSSignal> connections;
	};
	QHash<QString, std::shared_ptr<SceneSignals>> m_sceneSignals;
	std::vector<OBSSignal> m_globalSignals;
	OBSSignal m_transitionStopSignal; // on m_transition (UIC-8)
	QSet<QString> m_pendingItemRefresh;
	QSet<QString> m_pendingTransform;
	QSet<QString> m_pendingAudio;

	QHash<QString, std::shared_ptr<ObsAudioMeter>> m_meters;
	QHash<QString, std::shared_ptr<std::vector<OBSSignal>>> m_audioSignals;

	QVector<MissingAsset> m_missing;
	// Files relinked whose source has not applied the new path yet (it does
	// so on its next video tick); the list is rescanned until they are gone.
	QVector<MissingAsset> m_relinkPending;
	int m_relinkRescanTries = 0;
	bool m_missingScanQueued = false;
	bool m_preciseTimerHeld = false; // updateFramePacing()
	quint64 m_missingScanGeneration = 0;

	// Opaque carry-through of data libobs cannot instantiate (see
	// PreservedData). Raw JSON is kept exactly as loaded.
	struct OpaqueSource {
		QByteArray json;
		QString name;
		QString typeId;
	};
	struct OpaqueChild { // scene item (in a scene/group) or filter (on a source)
		QString ownerUuid;
		QString ownerName;
		int index = 0;
		QByteArray json;
		QString name;
		QString typeId;
	};
	std::vector<OpaqueSource> m_opaqueSources;
	std::vector<OpaqueChild> m_opaqueItems;
	std::vector<OpaqueChild> m_opaqueFilters;
	QHash<QString, QByteArray> m_opaqueGlobal; // global audio key -> device of an unavailable type
	void stripUnavailable(obs_data_t *collection);
	void restoreUnavailable(obs_data_t *save, obs_data_array_t *sources, obs_data_array_t *groups);
	QHash<QString, QString> m_typeIdByUnversioned;

	QList<QPointer<ObsPreview>> m_previews;

	// Recording output
	OBSOutputAutoRelease m_recOutput;
	OBSEncoderAutoRelease m_recVideoEncoder;
	std::vector<OBSEncoderAutoRelease> m_recAudioEncoders;
	std::vector<OBSSignal> m_recSignals;
	OutputStatus m_recStatus;
	QElapsedTimer m_recTimer;

	OBSServiceAutoRelease m_streamService;
	OBSOutputAutoRelease m_streamOutput;
	OBSEncoderAutoRelease m_streamVideoEncoder;
	OBSEncoderAutoRelease m_streamAudioEncoder;
	OBSEncoderAutoRelease m_streamVodEncoder;
	std::vector<OBSSignal> m_streamSignals;
	StreamStatus m_streamStatus;
	QElapsedTimer m_streamTimer;
	mutable uint64_t m_streamLastBytes = 0;
	mutable qint64 m_streamLastBytesMs = 0;
	mutable double m_streamKbps = 0.0;
	QElapsedTimer m_streamClock;

	os_cpu_usage_info *m_cpuInfo = nullptr;
	// libobs's frame timings, kept as OBS Studio keeps them and written to
	// the log at shutdown (render time and time between frames of the
	// graphics thread, the video and audio threads).
	profiler_name_store *m_profilerNames = nullptr;
	QElapsedTimer m_cpuTimer;
	double m_cpuPercent = -1.0;

	// Held from start until libobs has taken the floor (S4-04).
	std::unique_ptr<ObsAudioFloor> m_audioFloor;
	void settleAudioFloor(int attempt);
	QElapsedTimer m_diskTimer;
	uint64_t m_diskFree = 0;
	bool m_diskKnown = false;
	QString m_diskDir;
};

} // namespace spindle::engine

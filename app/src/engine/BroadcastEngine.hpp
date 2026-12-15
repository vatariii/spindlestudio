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

	// Scene collections --------------------------------------------------
	virtual bool loadCollection(const QString &file, QString *error) = 0;
	virtual bool saveCollection(const QString &file, const QString &name, QString *error) = 0;
	virtual void clearCollection() = 0;
	virtual QVector<MissingAsset> missingAssets() const = 0;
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
	virtual int64_t addSource(const QString &sceneUuid, const QString &typeId, const QString &name,
				  const QString &settingsJson, QString *error) = 0;
	virtual int64_t addExistingScene(const QString &sceneUuid, const QString &nestedSceneUuid, QString *error) = 0;
	virtual bool removeItem(const QString &sceneUuid, int64_t itemId) = 0;
	virtual bool setItemVisible(const QString &sceneUuid, int64_t itemId, bool visible) = 0;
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
	virtual bool openSourcePropertiesByUuid(QWidget *parent, const QString &sourceUuid) = 0;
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

	// Audio --------------------------------------------------------------
	virtual QVector<AudioChannelInfo> audioChannels() const = 0;
	virtual AudioLevels audioLevels(const QString &sourceUuid) const = 0;
	virtual bool setMuted(const QString &sourceUuid, bool muted) = 0;
	virtual bool setVolumeDb(const QString &sourceUuid, float db) = 0;
	virtual bool setMonitoring(const QString &sourceUuid, bool enabled, QString *reason) = 0;
	virtual bool setMixers(const QString &sourceUuid, uint32_t mixers) = 0;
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

signals:
	void scenesChanged();
	void currentSceneChanged(const QString &uuid);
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
	void engineMessage(const QString &level, const QString &text);
};

} // namespace spindle::engine

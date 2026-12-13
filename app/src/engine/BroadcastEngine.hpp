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
//  * The only concrete adapter in Stage 1 is ObsEngine (libobs in-process).
#pragma once

#include "engine/EngineTypes.hpp"

#include <QObject>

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
	// Stage 1 has no streaming implementation: adapters must return false.
	virtual bool streamingAvailable() const { return false; }

	// Encoders -----------------------------------------------------------
	virtual QVector<EncoderTypeInfo> videoEncoders() const = 0;
	virtual QString resolveVideoEncoder(const QString &requested) const = 0;
	virtual SettingsEditor *createEncoderEditor(QWidget *parent, const QString &encoderId,
						    const QString &settingsJson) = 0;

	// Diagnostics --------------------------------------------------------
	virtual EngineStats stats(const QString &recordingDirectory) = 0;

	// Preview ------------------------------------------------------------
	virtual PreviewView *createProgramPreview(QWidget *parent) = 0;

signals:
	void scenesChanged();
	void currentSceneChanged(const QString &uuid);
	void sceneItemsChanged(const QString &sceneUuid);
	void itemTransformChanged(const QString &sceneUuid, qint64 itemId);
	void selectionChanged(const QString &sceneUuid, qint64 itemId);
	void audioChannelsChanged();
	void audioStateChanged(const QString &sourceUuid);
	void recordingStatusChanged(const spindle::engine::OutputStatus &status);
	void videoConfigChanged();
	void collectionLoaded();
	void engineMessage(const QString &level, const QString &text);
};

} // namespace spindle::engine

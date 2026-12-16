// SPDX-License-Identifier: GPL-2.0-or-later
//
// Studio: application controller between the workspace UI, persisted
// settings and the broadcast engine. Owns scene-collection files (debounced
// autosave), profile application and the recording workflow.
#pragma once

#include "core/AppSettings.hpp"
#include "engine/BroadcastEngine.hpp"

#include <QObject>
#include "migration/TransitionReconcile.hpp"

#include <QStringList>
#include <QTimer>
#include <QVector>

namespace spindle {

class Studio final : public QObject {
	Q_OBJECT

public:
	Studio(engine::BroadcastEngine *engine, AppSettings *settings, QObject *parent = nullptr);

	engine::BroadcastEngine *engine() const { return m_engine; }
	AppSettings &settings() { return *m_settings; }
	const AppSettings &settings() const { return *m_settings; }

	// Collections ---------------------------------------------------------
	QStringList collections() const;
	QString collectionPath(const QString &name) const;
	QString activeCollection() const { return m_settings->activeCollection; }
	bool openCollection(const QString &name, QString *error);
	bool createCollection(const QString &name, bool withTestScenes, QString *error);
	bool duplicateCollection(const QString &from, const QString &to, QString *error);
	bool renameCollection(const QString &from, const QString &to, QString *error);
	// Moves the file to collections/.removed/<timestamp>/ (recoverable).
	bool removeCollection(const QString &name, QString *error);
	bool saveCollectionNow(QString *error = nullptr);
	void markDirty();

	// Builds the Stage 1 test scenes (generated test card, pulsed tone,
	// colour background, captions) in the current collection.
	bool buildTestScenes(QString *error);

	// Profiles --------------------------------------------------------------
	bool applyVideo(const engine::VideoConfig &video, QString *error);
	void updateProfile(const engine::ProfileConfig &profile);
	bool saveSettings(QString *error = nullptr);

	// Recording -------------------------------------------------------------
	bool startRecording(QString *error);
	void stopRecording();
	QString lastRecordingPath() const { return m_lastRecording; }

	// Streaming ---------------------------------------------------------------
	// Keys live only in the Windows Credential Manager ("stream/<service>").
	static QString streamKeyName(const QString &service);
	bool hasStreamKey(const QString &service) const;
	bool setStreamKey(const QString &service, const QString &key, QString *error);
	bool removeStreamKey(const QString &service, QString *error);
	void updateStreamConfig(const engine::StreamConfig &config);
	// Only ever called from an explicit, confirmed user action.
	bool startStreaming(QString *error);
	void stopStreaming();
	void cancelStreaming();

	// Imported web pages held for review --------------------------------------
	// Browser sources imported from OBS keep their remote URL aside until the
	// user allows it (see migration::holdRemoteBrowserUrl).
	struct HeldWebPage {
		QString uuid;
		QString name;
		QString host;
	};
	QVector<HeldWebPage> heldWebPages() const;
	bool isHeldWebPage(const QString &sourceUuid, QString *host = nullptr) const;
	// Explicit user action only: restores the URL, which loads the page.
	bool allowHeldWebPage(const QString &sourceUuid, QString *error);

	// Transitions from OBS (contract 1.7) ---------------------------------
	// The untouched OBS file copied when the open collection was imported,
	// or empty when it was not imported (the owner can pick a file instead).
	QString obsTransitionSource() const;
	// Copies the open collection to collections/.backups/<timestamp>/.
	bool backupActiveCollection(QString *backupPath, QString *error);
	// Owner-confirmed only: saves, backs up, applies, saves again.
	bool applyTransitionReconcile(const migration::TransitionPlan &plan, QStringList *applied, QString *backupPath,
				      QString *error);

	// Called once on shutdown.
	void finalSave();

signals:
	// Emitted (directly) before the open collection is saved for a switch or
	// for shutdown, so temporary changes can be put back first.
	void collectionAboutToChange();
	void aboutToFinalSave();
	void collectionsChanged();
	void activeCollectionChanged(const QString &name);
	void profileChanged();
	void streamKeyChanged(const QString &service);
	void notify(const QString &level, const QString &text);

private:
	bool validCollectionName(const QString &name, QString *error) const;

	engine::BroadcastEngine *m_engine;
	AppSettings *m_settings;
	QTimer m_saveTimer;
	bool m_dirty = false;
	bool m_loading = false;
	QString m_lastRecording;
};

} // namespace spindle

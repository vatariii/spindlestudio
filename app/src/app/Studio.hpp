// SPDX-License-Identifier: GPL-2.0-or-later
//
// Studio: application controller between the workspace UI, persisted
// settings and the broadcast engine. Owns scene-collection files (debounced
// autosave), profile application and the recording workflow.
#pragma once

#include "core/AppSettings.hpp"
#include "engine/BroadcastEngine.hpp"

#include <QObject>
#include <QStringList>
#include <QTimer>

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

	// Called once on shutdown.
	void finalSave();

signals:
	void collectionsChanged();
	void activeCollectionChanged(const QString &name);
	void profileChanged();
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

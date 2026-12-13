// SPDX-License-Identifier: GPL-2.0-or-later
//
// Spindle Studio application settings: workspace preferences, profiles and
// the active scene collection. Stored as JSON in configDir()/settings.json,
// written atomically (QSaveFile). Never contains secrets: stream keys,
// passwords and OAuth tokens belong in the OS credential store (Stage 2+).
#pragma once

#include "engine/EngineTypes.hpp"

#include <QByteArray>
#include <QJsonObject>
#include <QMap>
#include <QString>

namespace spindle {

struct WorkspacePrefs {
	bool sidebarExpanded = true;
	QString page = QStringLiteral("broadcast");
	QByteArray windowGeometry;
	QByteArray windowState;
	QMap<QString, QByteArray> splitters;
	QString reducedMotion = QStringLiteral("system"); // system | on | off
	bool lowImpactMode = false;
	bool previewEnabled = true;
	bool safeAreas = false;
	QString previewZoom = QStringLiteral("fit"); // fit | 50 | 100 | 200
};

class AppSettings {
public:
	static constexpr int kSchemaVersion = 1;

	bool load(const QString &file, QString *error);
	bool save(QString *error) const;
	bool exists() const { return m_existed; }

	WorkspacePrefs workspace;
	QMap<QString, engine::ProfileConfig> profiles;
	QString activeProfile;
	QString activeCollection;
	bool onboardingComplete = false;

	engine::ProfileConfig &profile();
	const engine::ProfileConfig &profile() const;

	static QJsonObject profileToJson(const engine::ProfileConfig &p);
	static engine::ProfileConfig profileFromJson(const QJsonObject &o);
	static engine::ProfileConfig defaultTestProfile();

private:
	QString m_file;
	bool m_existed = false;
};

bool reducedMotionActive(const WorkspacePrefs &prefs);

} // namespace spindle

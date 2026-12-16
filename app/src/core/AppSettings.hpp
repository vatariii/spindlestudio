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
#include <QStringList>

namespace spindle {

struct WorkspacePrefs {
	bool sidebarExpanded = true;
	QString page = QStringLiteral("broadcast");
	QByteArray windowGeometry;
	QByteArray windowState;
	QMap<QString, QByteArray> splitters;
	// Panel visibility per workspace ("broadcast.left", "broadcast.side",
	// "broadcast.mixer", ...); absent = shown.
	QMap<QString, bool> panels;
	QString broadcastPreset = QStringLiteral("focused"); // focused | compact | custom
	QString broadcastSideTab = QStringLiteral("inspector");
	QString reducedMotion = QStringLiteral("system"); // system | on | off
	bool lowImpactMode = false;
	bool previewEnabled = true;
	bool safeAreas = false;
	QString previewZoom = QStringLiteral("fit"); // fit | 50 | 100 | 200
	bool studioMode = false; // Broadcast: Preview/Program (off by default)
	QString sceneView = QStringLiteral("cards"); // Scenes page stage manager: cards | list
	QString automationView = QStringLiteral("flow"); // Automation rules: flow | list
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

	// Stage 2. None of these is secret: the Twitch Client ID of a public
	// app is not a credential (tokens and stream keys live in SecretStore).
	QString twitchClientId;
	QStringList twitchScopeGroups;  // empty = defaults
	bool browserHwAccel = true;     // obs-browser shared-texture rendering
	QString spindleDbPath;          // empty = %LOCALAPPDATA%/Spindle/requests.db
	QJsonObject mixerPrefs;         // meter mode, strip widths, hidden channels
	// Global hotkeys (Stage 4): off until the owner turns them on; action id
	// -> key as QKeySequence portable text.
	bool globalHotkeys = false;
	QMap<QString, QString> hotkeyBindings;

	engine::ProfileConfig &profile();
	const engine::ProfileConfig &profile() const;

	static QJsonObject profileToJson(const engine::ProfileConfig &p);
	static engine::ProfileConfig profileFromJson(const QJsonObject &o);
	// The first profile's settings. Profiles saved under other names (the
	// "Spindle Test" of earlier versions included) are kept as they are.
	static engine::ProfileConfig defaultProfile();

private:
	QString m_file;
	bool m_existed = false;
};

bool reducedMotionActive(const WorkspacePrefs &prefs);

} // namespace spindle

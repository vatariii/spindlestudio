// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QString>

namespace spindle::paths {

// Must be called once, after QApplication exists. An empty override uses
// %APPDATA%/Vatari/Spindle Studio. Spindle Studio never writes to the
// OBS Studio configuration directory.
// The owner's own configuration folder (%APPDATA%/Vatari/Spindle Studio).
QString defaultConfigDir();
bool initialize(const QString &overrideConfigDir, QString *error);

QString configDir();
QString collectionsDir();
QString logsDir();
QString crashDir();
QString pluginConfigDir();
QString mediaDir();
QString importsDir();
QString settingsFile();
QString defaultRecordingDir();
// A path for on-screen text: the home folder shown as "~" so messages stay
// short and screenshots do not carry the account name.
QString forDisplay(const QString &path);
QString exeDir();
QString obsConfigDir(); // read-only discovery target (%APPDATA%/obs-studio)

QString sanitizeFileName(const QString &name);

} // namespace spindle::paths

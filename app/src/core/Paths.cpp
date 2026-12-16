// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/Paths.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

namespace spindle::paths {

namespace {
QString g_configDir;

QString sub(const QString &name)
{
	return QDir(g_configDir).filePath(name);
}
} // namespace

QString defaultConfigDir()
{
	// GenericConfigLocation is %LOCALAPPDATA% on Windows; prefer roaming %APPDATA%.
	QString appData = qEnvironmentVariable("APPDATA");
	if (appData.isEmpty())
		appData = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
	return QDir::cleanPath(appData + QStringLiteral("/Vatari/Spindle Studio"));
}

bool initialize(const QString &overrideConfigDir, QString *error)
{
	if (!overrideConfigDir.isEmpty())
		g_configDir = QDir::cleanPath(QDir(overrideConfigDir).absolutePath());
	else
		g_configDir = defaultConfigDir();

	const QString obsDir = QDir::cleanPath(obsConfigDir());
	if (!obsDir.isEmpty() && g_configDir.startsWith(obsDir, Qt::CaseInsensitive)) {
		if (error)
			*error = QStringLiteral("Refusing to use a configuration directory inside the OBS Studio "
						"configuration folder (%1).")
					 .arg(obsDir);
		return false;
	}

	const QStringList dirs = {g_configDir,  collectionsDir(), logsDir(),   crashDir(),
				  pluginConfigDir(), mediaDir(),       importsDir()};
	for (const QString &d : dirs) {
		if (!QDir().mkpath(d)) {
			if (error)
				*error = QStringLiteral("Could not create %1").arg(QDir::toNativeSeparators(d));
			return false;
		}
	}
	return true;
}

QString configDir()
{
	return g_configDir;
}
QString collectionsDir()
{
	return sub(QStringLiteral("collections"));
}
QString logsDir()
{
	return sub(QStringLiteral("logs"));
}
QString crashDir()
{
	return sub(QStringLiteral("crashes"));
}
QString pluginConfigDir()
{
	return sub(QStringLiteral("plugin_config"));
}
QString mediaDir()
{
	return sub(QStringLiteral("media"));
}
QString importsDir()
{
	return sub(QStringLiteral("imports"));
}
QString settingsFile()
{
	return sub(QStringLiteral("settings.json"));
}

QString forDisplay(const QString &path)
{
	const QString home = QDir::cleanPath(QDir::homePath());
	const QString clean = QDir::cleanPath(path);
	if (clean.startsWith(home + QLatin1Char('/'), Qt::CaseInsensitive))
		return QDir::toNativeSeparators(QStringLiteral("~") + clean.mid(home.size()));
	return QDir::toNativeSeparators(clean);
}

QString defaultRecordingDir()
{
	QString videos = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
	if (videos.isEmpty())
		videos = QDir::homePath();
	return QDir::cleanPath(videos + QStringLiteral("/Spindle Studio"));
}

QString exeDir()
{
	return QCoreApplication::applicationDirPath();
}

QString obsConfigDir()
{
	const QString appData = qEnvironmentVariable("APPDATA");
	if (appData.isEmpty())
		return QString();
	return QDir::cleanPath(appData + QStringLiteral("/obs-studio"));
}

QString sanitizeFileName(const QString &name)
{
	QString out;
	out.reserve(name.size());
	for (const QChar c : name) {
		if (c.isLetterOrNumber() || c == QLatin1Char(' ') || c == QLatin1Char('-') || c == QLatin1Char('_') ||
		    c == QLatin1Char('.') || c == QLatin1Char('(') || c == QLatin1Char(')'))
			out.append(c);
		else
			out.append(QLatin1Char('_'));
	}
	out = out.trimmed();
	while (out.endsWith(QLatin1Char('.')))
		out.chop(1);
	if (out.isEmpty())
		out = QStringLiteral("Untitled");
	return out.left(120);
}

} // namespace spindle::paths

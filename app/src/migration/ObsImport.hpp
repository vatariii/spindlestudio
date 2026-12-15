// SPDX-License-Identifier: GPL-2.0-or-later
//
// Non-destructive OBS Studio migration.
//
// Discovery opens OBS Studio's configuration strictly read-only and reports
// scene collections, profiles and media paths. Profiles are read through a
// whitelist of non-secret keys; service.json (stream service, server and key)
// is only checked for existence and is never opened. Values of keys that look
// sensitive (key, token, password, secret, auth, url) never appear in a
// report.
//
// Import copies one collection into Spindle Studio's own collections folder
// under a new name. Unknown data is preserved byte-for-byte as JSON (sources,
// filters, transitions and plugin settings Spindle does not understand are
// carried through untouched). Every import writes a manifest with SHA-256
// hashes so it can be rolled back; rollback moves the imported file to a
// recoverable folder instead of deleting it.
#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

namespace spindle::migration {

struct CollectionReport {
	QString name;
	QString file;
	qint64 bytes = 0;
	QDateTime modified;
	bool parsed = false;
	QString parseError;
	int scenes = 0;
	int sources = 0;
	int groups = 0;
	QMap<QString, int> sourceTypes;   // type id -> count
	QStringList unsupportedTypes;     // ids this build cannot load (kept opaque)
	QStringList filters;              // filter ids in use
	QStringList unsupportedFilters;   // filter ids this build cannot load
	QStringList missingFiles;         // local media paths that do not exist
	QStringList presentFiles;         // local media paths that exist
	QStringList deviceSources;        // "name (type)" of device-bound sources
	QStringList pluginHints;          // human-readable plugin notes
};

struct ProfileReport {
	QString name;
	QString dir;
	QMap<QString, QString> settings; // whitelisted "Section/Key" -> value
	QMap<QString, QString> recordEncoder;
	QMap<QString, QString> streamEncoder;
	bool streamServiceConfigured = false; // service.json exists (never opened)
};

struct DiscoveryReport {
	QString configDir;
	bool found = false;
	QDateTime generated;
	QVector<CollectionReport> collections;
	QVector<ProfileReport> profiles;
	QStringList notes;

	QString toText() const;
	QJsonObject toJson() const;
};

struct ImportRecord {
	QString id;
	QDateTime when;
	QString sourceFile;
	QString sourceSha256;
	QString collectionName;
	QString destFile;
	QString destSha256;
	bool rolledBack = false;
	QString manifestPath;
	QString originalCopy; // the untouched copy of the OBS file taken at import time
	int heldWebPages = 0; // remote browser-source URLs held for review
};

// Imported browser sources never open a remote page before the user has
// reviewed it: the URL moves to kReviewUrlKey (with the host alone in
// kReviewHostKey for display) and the source shows about:blank until
// Studio::allowHeldWebPage puts it back. Local files are not held.
inline constexpr const char *kReviewUrlKey = "spindle_review_url";
inline constexpr const char *kReviewHostKey = "spindle_review_host";
bool holdRemoteBrowserUrl(QJsonObject &source);

// availableTypeIds: everything the running engine can load (see
// BroadcastEngine::registeredTypeIds).
DiscoveryReport discover(const QString &obsConfigDir, const QSet<QString> &availableTypeIds);

// Copies `source` into collectionsDir()/<targetName>.json. Fails without
// touching anything if the target exists. The OBS file is re-hashed after the
// copy to prove it was not modified.
bool importCollection(const CollectionReport &source, const QString &targetName, ImportRecord *record,
		      QString *error);

QVector<ImportRecord> importHistory();

// Moves the imported collection to collections/.removed/<timestamp>/ and
// marks the manifest rolled back. Refuses while it is the active collection.
bool rollbackImport(const QString &manifestPath, const QString &activeCollection, QString *error);

QString sha256File(const QString &path, QString *error = nullptr);
bool isSensitiveKey(const QString &key);

} // namespace spindle::migration

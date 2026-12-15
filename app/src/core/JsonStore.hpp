// SPDX-License-Identifier: GPL-2.0-or-later
//
// Small, safe JSON documents for the creator features (chat, alerts, overlay,
// bot, automation), each in its own file under <config>/creator/.
//
//  - Schema versioned: a file written by a newer Spindle Studio is never
//    overwritten (load reports it and save refuses), so going back a version
//    cannot destroy settings.
//  - Atomic: saved through QSaveFile (write to a temporary file, then rename).
//  - Backed up: before replacing a good file, the previous version is kept as
//    <name>.json.bak; a damaged main file falls back to the backup on load and
//    is left in place for inspection (renamed .damaged-<time>).
#pragma once

#include <QJsonObject>
#include <QString>

namespace spindle::jsonstore {

struct LoadResult {
	QJsonObject data;        // the "data" object of the document
	bool existed = false;    // a file (or backup) was found
	bool fromBackup = false; // the main file was damaged; data came from the backup
	bool tooNew = false;     // written by a newer schema: data is empty, saving is refused
	QString error;           // why the main file was not used (empty when fine)
};

QString pathFor(const QString &name); // <config>/creator/<name>.json
LoadResult load(const QString &name, int schemaVersion);
// Refuses (returns false) when the file on disk has a newer schema.
bool save(const QString &name, int schemaVersion, const QJsonObject &data, QString *error);

} // namespace spindle::jsonstore

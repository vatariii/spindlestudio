// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/JsonStore.hpp"

#include "core/Log.hpp"
#include "core/Paths.hpp"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSaveFile>

namespace spindle::jsonstore {

namespace {
constexpr qint64 kMaxBytes = 4 * 1024 * 1024;

struct Parsed {
	bool ok = false;
	int schema = 0;
	QJsonObject data;
	QString error;
};

Parsed parseFile(const QString &file)
{
	Parsed p;
	QFile f(file);
	if (!f.open(QIODevice::ReadOnly)) {
		p.error = f.errorString();
		return p;
	}
	if (f.size() > kMaxBytes) {
		p.error = QStringLiteral("file is larger than 4 MB");
		return p;
	}
	QJsonParseError err{};
	const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
	if (err.error != QJsonParseError::NoError || !doc.isObject()) {
		p.error = err.error != QJsonParseError::NoError ? err.errorString() : QStringLiteral("not a JSON object");
		return p;
	}
	const QJsonObject root = doc.object();
	p.schema = root.value(QStringLiteral("schema")).toInt(0);
	if (p.schema <= 0 || !root.value(QStringLiteral("data")).isObject()) {
		p.error = QStringLiteral("missing schema or data");
		return p;
	}
	p.data = root.value(QStringLiteral("data")).toObject();
	p.ok = true;
	return p;
}
} // namespace

QString pathFor(const QString &name)
{
	return QDir(paths::configDir()).filePath(QStringLiteral("creator/%1.json").arg(name));
}

LoadResult load(const QString &name, int schemaVersion)
{
	LoadResult r;
	const QString file = pathFor(name);
	const QString backup = file + QStringLiteral(".bak");
	const bool mainExists = QFile::exists(file);
	if (!mainExists && !QFile::exists(backup))
		return r;
	r.existed = true;
	if (mainExists) {
		const Parsed p = parseFile(file);
		if (p.ok) {
			if (p.schema > schemaVersion) {
				r.tooNew = true;
				r.error = QStringLiteral("written by a newer Spindle Studio (schema %1)").arg(p.schema);
				log::warn("[settings] %s.json has a newer schema (%d > %d); it is left unchanged",
					  name.toUtf8().constData(), p.schema, schemaVersion);
				return r;
			}
			r.data = p.data;
			return r;
		}
		r.error = p.error;
		// Keep the damaged file for inspection; never delete it.
		const QString damaged =
			file + QStringLiteral(".damaged-") +
			QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
		QFile::rename(file, damaged);
		log::warn("[settings] %s.json could not be read (%s); kept as %s", name.toUtf8().constData(),
			  p.error.toUtf8().constData(), QFileInfo(damaged).fileName().toUtf8().constData());
	}
	const Parsed b = parseFile(backup);
	if (b.ok && b.schema <= schemaVersion) {
		r.data = b.data;
		r.fromBackup = true;
		log::info("[settings] %s.json restored from its backup", name.toUtf8().constData());
	}
	return r;
}

bool save(const QString &name, int schemaVersion, const QJsonObject &data, QString *error)
{
	const QString file = pathFor(name);
	QDir().mkpath(QFileInfo(file).absolutePath());
	if (QFile::exists(file)) {
		const Parsed current = parseFile(file);
		if (current.ok && current.schema > schemaVersion) {
			if (error)
				*error = QStringLiteral("The file was written by a newer Spindle Studio and is left unchanged.");
			return false;
		}
		if (current.ok) {
			// The last good version becomes the backup.
			const QString backup = file + QStringLiteral(".bak");
			QFile::remove(backup + QStringLiteral(".tmp"));
			if (QFile::copy(file, backup + QStringLiteral(".tmp"))) {
				QFile::remove(backup);
				QFile::rename(backup + QStringLiteral(".tmp"), backup);
			}
		}
	}
	const QJsonObject root{{QStringLiteral("schema"), schemaVersion},
			       {QStringLiteral("saved_at"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
			       {QStringLiteral("data"), data}};
	QSaveFile f(file);
	if (!f.open(QIODevice::WriteOnly)) {
		if (error)
			*error = f.errorString();
		return false;
	}
	f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
	if (!f.commit()) {
		if (error)
			*error = f.errorString();
		return false;
	}
	return true;
}

} // namespace spindle::jsonstore

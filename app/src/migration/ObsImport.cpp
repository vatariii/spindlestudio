// SPDX-License-Identifier: GPL-2.0-or-later
#include "migration/ObsImport.hpp"

#include "core/Log.hpp"
#include "core/Paths.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUrl>

namespace spindle::migration {

namespace {

constexpr qint64 kMaxCollectionBytes = 64ll * 1024 * 1024;

// Keys read from a profile's basic.ini. Nothing from [Stream1] or any key
// that could carry a secret is ever read.
const char *const kIniWhitelist[] = {
	"Video/BaseCX",          "Video/BaseCY",           "Video/OutputCX",      "Video/OutputCY",
	"Video/FPSType",         "Video/FPSCommon",        "Video/FPSInt",        "Video/FPSNum",
	"Video/FPSDen",          "Video/ScaleType",        "Video/ColorFormat",   "Video/ColorSpace",
	"Video/ColorRange",      "Video/SdrWhiteLevel",    "Video/HdrNominalPeakLevel",
	"Audio/SampleRate",      "Audio/ChannelSetup",     "Output/Mode",         "AdvOut/RecType",
	"AdvOut/RecFormat2",     "AdvOut/RecEncoder",      "AdvOut/RecTracks",    "AdvOut/RecFilePath",
	"AdvOut/Encoder",        "AdvOut/TrackIndex",      "AdvOut/VodTrackIndex", "AdvOut/VodTrackEnabled",
	"AdvOut/RecSplitFile",   "AdvOut/Track1Bitrate",   "AdvOut/Track2Bitrate", "AdvOut/Track3Bitrate",
	"AdvOut/Track4Bitrate",  "AdvOut/Track5Bitrate",   "AdvOut/Track6Bitrate", "SimpleOutput/RecFormat2",
	"SimpleOutput/RecEncoder", "SimpleOutput/RecQuality", "SimpleOutput/FilePath",
	"SimpleOutput/StreamEncoder", "SimpleOutput/VBitrate", "SimpleOutput/ABitrate",
};

// Encoder option keys that are safe and useful to report.
const char *const kEncoderWhitelist[] = {"rate_control", "cqp", "crf", "cq", "bitrate", "max_bitrate",
					 "keyint_sec", "preset", "preset2", "profile", "tune", "multipass",
					 "bf", "lookahead", "psycho_aq", "gpu", "rc"};

const QHash<QString, QString> &knownModuleHints()
{
	static const QHash<QString, QString> hints = {
		{QStringLiteral("browser_source"), QStringLiteral("obs-browser")},
		{QStringLiteral("vlc_source"), QStringLiteral("vlc-video (not loaded by Spindle Studio)")},
		{QStringLiteral("decklink-input"), QStringLiteral("decklink (not loaded by Spindle Studio)")},
		{QStringLiteral("aja_source"), QStringLiteral("aja (not loaded by Spindle Studio)")},
		{QStringLiteral("text_ft2_source"), QStringLiteral("text-freetype2")},
	};
	return hints;
}

QString toHex(const QByteArray &a)
{
	return QString::fromLatin1(a.toHex());
}

bool looksLikeLocalPath(const QString &v)
{
	if (v.isEmpty() || v.contains(QStringLiteral("://")))
		return false;
	static const QRegularExpression drive(QStringLiteral(R"(^[A-Za-z]:[\\/])"));
	return drive.match(v).hasMatch() || v.startsWith(QStringLiteral("\\\\")) || v.startsWith(QLatin1Char('/'));
}

QJsonObject readJson(const QString &path, QString *error)
{
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly)) {
		if (error)
			*error = f.errorString();
		return {};
	}
	if (f.size() > kMaxCollectionBytes) {
		if (error)
			*error = QStringLiteral("file is larger than 64 MB");
		return {};
	}
	QJsonParseError pe;
	const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
	if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
		if (error)
			*error = pe.errorString();
		return {};
	}
	return doc.object();
}

// Minimal read-only INI reader (no QSettings, which could write back).
QMap<QString, QString> readIniWhitelisted(const QString &path)
{
	QMap<QString, QString> out;
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
		return out;
	QSet<QString> allowed;
	for (const char *k : kIniWhitelist)
		allowed.insert(QLatin1String(k));
	QString section;
	while (!f.atEnd()) {
		QString line = QString::fromUtf8(f.readLine()).trimmed();
		if (line.startsWith(QChar(0xFEFF)))
			line.remove(0, 1);
		if (line.isEmpty() || line.startsWith(QLatin1Char(';')) || line.startsWith(QLatin1Char('#')))
			continue;
		if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
			section = line.mid(1, line.size() - 2);
			continue;
		}
		const int eq = line.indexOf(QLatin1Char('='));
		if (eq <= 0)
			continue;
		const QString key = section + QLatin1Char('/') + line.left(eq).trimmed();
		if (allowed.contains(key) && !isSensitiveKey(line.left(eq)))
			out.insert(key, line.mid(eq + 1).trimmed());
	}
	return out;
}

QMap<QString, QString> readEncoderWhitelisted(const QString &path)
{
	QMap<QString, QString> out;
	if (!QFileInfo::exists(path))
		return out;
	const QJsonObject o = readJson(path, nullptr);
	for (const char *k : kEncoderWhitelist) {
		const QJsonValue v = o.value(QLatin1String(k));
		if (v.isUndefined() || v.isNull())
			continue;
		QString text;
		if (v.isString())
			text = v.toString();
		else if (v.isBool())
			text = v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
		else
			text = QString::number(v.toDouble());
		out.insert(QLatin1String(k), text);
	}
	return out;
}

void collectPaths(const QJsonObject &settings, QStringList &paths)
{
	for (const char *key : {"file", "local_file"}) {
		const QString v = settings.value(QLatin1String(key)).toString();
		if (looksLikeLocalPath(v))
			paths.append(v);
	}
	for (const char *key : {"files", "playlist"}) {
		for (const QJsonValue &entry : settings.value(QLatin1String(key)).toArray()) {
			const QString v = entry.toObject().value(QStringLiteral("value")).toString();
			if (looksLikeLocalPath(v))
				paths.append(v);
		}
	}
}

CollectionReport analyseCollection(const QString &file, const QSet<QString> &available)
{
	CollectionReport r;
	const QFileInfo fi(file);
	r.file = fi.absoluteFilePath();
	r.bytes = fi.size();
	r.modified = fi.lastModified();
	r.name = fi.completeBaseName();
	QString err;
	const QJsonObject root = readJson(file, &err);
	if (root.isEmpty()) {
		r.parseError = err.isEmpty() ? QStringLiteral("empty or not a JSON object") : err;
		return r;
	}
	r.parsed = true;
	r.name = root.value(QStringLiteral("name")).toString(r.name);

	QJsonArray all = root.value(QStringLiteral("sources")).toArray();
	for (const QJsonValue &g : root.value(QStringLiteral("groups")).toArray())
		all.append(g);
	QSet<QString> unsupported, filters, unsupportedFilters, plugins;
	QStringList paths;
	for (const QJsonValue &v : all) {
		const QJsonObject s = v.toObject();
		const QString id = s.value(QStringLiteral("id")).toString();
		const QString vid = s.value(QStringLiteral("versioned_id")).toString(id);
		const QString name = s.value(QStringLiteral("name")).toString();
		if (id == QLatin1String("scene"))
			r.scenes++;
		else if (id == QLatin1String("group"))
			r.groups++;
		else
			r.sources++;
		r.sourceTypes[id]++;
		if (!available.contains(id) && !available.contains(vid)) {
			unsupported.insert(id);
			plugins.insert(knownModuleHints().value(id, QStringLiteral("a third-party plugin providing “%1”").arg(id)));
		}
		const QJsonObject settings = s.value(QStringLiteral("settings")).toObject();
		collectPaths(settings, paths);
		if (id == QLatin1String("dshow_input") || id.startsWith(QLatin1String("wasapi_")) ||
		    id == QLatin1String("window_capture") || id == QLatin1String("game_capture") ||
		    id == QLatin1String("monitor_capture") || id == QLatin1String("decklink-input"))
			r.deviceSources.append(QStringLiteral("%1 (%2)").arg(name, id));
		for (const QJsonValue &fv : s.value(QStringLiteral("filters")).toArray()) {
			const QJsonObject f = fv.toObject();
			const QString fid = f.value(QStringLiteral("versioned_id")).toString(f.value(QStringLiteral("id")).toString());
			filters.insert(fid);
			if (!available.contains(fid) && !available.contains(f.value(QStringLiteral("id")).toString())) {
				unsupportedFilters.insert(fid);
				plugins.insert(QStringLiteral("a plugin providing the filter “%1”").arg(fid));
			}
		}
	}
	// Global audio devices live outside "sources".
	for (const char *key : {"DesktopAudioDevice1", "DesktopAudioDevice2", "AuxAudioDevice1", "AuxAudioDevice2",
				"AuxAudioDevice3", "AuxAudioDevice4"}) {
		const QJsonObject s = root.value(QLatin1String(key)).toObject();
		if (!s.isEmpty())
			r.deviceSources.append(QStringLiteral("%1 (%2, global)").arg(s.value(QStringLiteral("name")).toString(),
										   s.value(QStringLiteral("id")).toString()));
	}
	paths.removeDuplicates();
	for (const QString &p : paths)
		(QFileInfo::exists(p) ? r.presentFiles : r.missingFiles).append(QDir::toNativeSeparators(p));
	r.unsupportedTypes = QStringList(unsupported.begin(), unsupported.end());
	r.filters = QStringList(filters.begin(), filters.end());
	r.unsupportedFilters = QStringList(unsupportedFilters.begin(), unsupportedFilters.end());
	r.pluginHints = QStringList(plugins.begin(), plugins.end());
	r.unsupportedTypes.sort();
	r.filters.sort();
	r.unsupportedFilters.sort();
	r.pluginHints.sort();
	return r;
}

QString recordToText(const ImportRecord &r)
{
	return QStringLiteral("%1 → %2").arg(QFileInfo(r.sourceFile).fileName(), r.collectionName);
}

} // namespace

bool holdRemoteBrowserUrl(QJsonObject &source)
{
	const QString type = source.value(QStringLiteral("versioned_id")).toString(source.value(QStringLiteral("id")).toString());
	if (!type.startsWith(QLatin1String("browser_source")))
		return false;
	QJsonObject settings = source.value(QStringLiteral("settings")).toObject();
	if (settings.value(QStringLiteral("is_local_file")).toBool())
		return false;
	const QString url = settings.value(QStringLiteral("url")).toString().trimmed();
	if (url.isEmpty() || url.compare(QLatin1String("about:blank"), Qt::CaseInsensitive) == 0)
		return false;
	const QUrl parsed(url);
	if (parsed.isLocalFile())
		return false;
	settings.insert(QLatin1String(kReviewUrlKey), url);
	settings.insert(QLatin1String(kReviewHostKey), parsed.host().isEmpty() ? QStringLiteral("(no host)") : parsed.host());
	settings.insert(QStringLiteral("url"), QStringLiteral("about:blank"));
	source.insert(QStringLiteral("settings"), settings);
	return true;
}

bool isSensitiveKey(const QString &key)
{
	static const QRegularExpression re(QStringLiteral("key|token|pass|secret|auth|url|cookie|bearer"),
					   QRegularExpression::CaseInsensitiveOption);
	return re.match(key).hasMatch();
}

QString sha256File(const QString &path, QString *error)
{
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly)) {
		if (error)
			*error = f.errorString();
		return QString();
	}
	QCryptographicHash h(QCryptographicHash::Sha256);
	if (!h.addData(&f)) {
		if (error)
			*error = QStringLiteral("read error");
		return QString();
	}
	return toHex(h.result());
}

DiscoveryReport discover(const QString &obsConfigDir, const QSet<QString> &available)
{
	DiscoveryReport rep;
	rep.configDir = QDir::cleanPath(obsConfigDir);
	rep.generated = QDateTime::currentDateTime();
	const QDir root(obsConfigDir);
	const QDir scenesDir(root.filePath(QStringLiteral("basic/scenes")));
	const QDir profilesDir(root.filePath(QStringLiteral("basic/profiles")));
	rep.found = scenesDir.exists() || profilesDir.exists();
	if (!rep.found) {
		rep.notes << QStringLiteral("No OBS Studio configuration was found in this folder.");
		return rep;
	}
	for (const QFileInfo &fi : scenesDir.entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Name))
		rep.collections.append(analyseCollection(fi.absoluteFilePath(), available));
	for (const QFileInfo &fi : profilesDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
		ProfileReport p;
		p.dir = fi.absoluteFilePath();
		p.name = fi.fileName();
		const QString ini = QDir(p.dir).filePath(QStringLiteral("basic.ini"));
		p.settings = readIniWhitelisted(ini);
		// The profile's display name lives in [General] Name; read only that.
		QFile f(ini);
		if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
			bool general = false;
			while (!f.atEnd()) {
				const QString line = QString::fromUtf8(f.readLine()).trimmed();
				if (line.startsWith(QLatin1Char('[')))
					general = line == QLatin1String("[General]");
				else if (general && line.startsWith(QLatin1String("Name=")))
					p.name = line.mid(5);
			}
		}
		p.recordEncoder = readEncoderWhitelisted(QDir(p.dir).filePath(QStringLiteral("recordEncoder.json")));
		p.streamEncoder = readEncoderWhitelisted(QDir(p.dir).filePath(QStringLiteral("streamEncoder.json")));
		p.streamServiceConfigured = QFileInfo::exists(QDir(p.dir).filePath(QStringLiteral("service.json")));
		rep.profiles.append(p);
	}
	rep.notes << QStringLiteral("Read-only scan. Stream service settings (service.json) were not opened.");
	log::info("[migration] discovery: %d collection(s), %d profile(s)", int(rep.collections.size()),
		  int(rep.profiles.size()));
	return rep;
}

QString DiscoveryReport::toText() const
{
	QStringList out;
	out << QStringLiteral("Spindle Studio — OBS Studio discovery report");
	out << QStringLiteral("Generated: %1").arg(generated.toString(Qt::ISODate));
	out << QStringLiteral("Folder: %1 (read-only)").arg(QDir::toNativeSeparators(configDir));
	for (const QString &n : notes)
		out << QStringLiteral("Note: ") + n;
	out << QString();
	out << QStringLiteral("Scene collections: %1").arg(collections.size());
	for (const CollectionReport &c : collections) {
		out << QStringLiteral("• %1 (%2, %3 KB, modified %4)")
			       .arg(c.name, QFileInfo(c.file).fileName())
			       .arg((c.bytes + 1023) / 1024)
			       .arg(c.modified.toString(QStringLiteral("yyyy-MM-dd HH:mm")));
		if (!c.parsed) {
			out << QStringLiteral("    Could not read: %1").arg(c.parseError);
			continue;
		}
		out << QStringLiteral("    %1 scene(s), %2 source(s), %3 group(s)").arg(c.scenes).arg(c.sources).arg(c.groups);
		if (!c.unsupportedTypes.isEmpty())
			out << QStringLiteral("    Kept as opaque data (type unavailable here): %1")
				       .arg(c.unsupportedTypes.join(QStringLiteral(", ")));
		if (!c.unsupportedFilters.isEmpty())
			out << QStringLiteral("    Filters unavailable here (kept): %1")
				       .arg(c.unsupportedFilters.join(QStringLiteral(", ")));
		if (!c.pluginHints.isEmpty())
			out << QStringLiteral("    Needs: %1").arg(c.pluginHints.join(QStringLiteral("; ")));
		if (!c.deviceSources.isEmpty())
			out << QStringLiteral("    Device-bound (check after import): %1")
				       .arg(c.deviceSources.join(QStringLiteral(", ")));
		out << QStringLiteral("    Media files: %1 found, %2 missing").arg(c.presentFiles.size()).arg(c.missingFiles.size());
		for (const QString &m : c.missingFiles)
			out << QStringLiteral("      missing: %1").arg(m);
	}
	out << QString();
	out << QStringLiteral("Profiles: %1").arg(profiles.size());
	for (const ProfileReport &p : profiles) {
		out << QStringLiteral("• %1").arg(p.name);
		for (auto it = p.settings.begin(); it != p.settings.end(); ++it)
			out << QStringLiteral("    %1 = %2").arg(it.key(), it.value());
		for (auto it = p.recordEncoder.begin(); it != p.recordEncoder.end(); ++it)
			out << QStringLiteral("    recordEncoder.%1 = %2").arg(it.key(), it.value());
		for (auto it = p.streamEncoder.begin(); it != p.streamEncoder.end(); ++it)
			out << QStringLiteral("    streamEncoder.%1 = %2").arg(it.key(), it.value());
		out << QStringLiteral("    Stream service: %1")
			       .arg(p.streamServiceConfigured ? QStringLiteral("configured (not read, not imported)")
							      : QStringLiteral("none"));
	}
	return out.join(QLatin1Char('\n'));
}

QJsonObject DiscoveryReport::toJson() const
{
	QJsonArray cols;
	for (const CollectionReport &c : collections) {
		QJsonObject types;
		for (auto it = c.sourceTypes.begin(); it != c.sourceTypes.end(); ++it)
			types.insert(it.key(), it.value());
		cols.append(QJsonObject{{"name", c.name},
					{"file", QDir::toNativeSeparators(c.file)},
					{"bytes", double(c.bytes)},
					{"parsed", c.parsed},
					{"parse_error", c.parseError},
					{"scenes", c.scenes},
					{"sources", c.sources},
					{"groups", c.groups},
					{"source_types", types},
					{"unsupported_types", QJsonArray::fromStringList(c.unsupportedTypes)},
					{"filters", QJsonArray::fromStringList(c.filters)},
					{"unsupported_filters", QJsonArray::fromStringList(c.unsupportedFilters)},
					{"plugin_hints", QJsonArray::fromStringList(c.pluginHints)},
					{"device_sources", QJsonArray::fromStringList(c.deviceSources)},
					{"missing_files", QJsonArray::fromStringList(c.missingFiles)},
					{"present_files", c.presentFiles.size()}});
	}
	QJsonArray profs;
	for (const ProfileReport &p : profiles) {
		QJsonObject settings, rec, stream;
		for (auto it = p.settings.begin(); it != p.settings.end(); ++it)
			settings.insert(it.key(), it.value());
		for (auto it = p.recordEncoder.begin(); it != p.recordEncoder.end(); ++it)
			rec.insert(it.key(), it.value());
		for (auto it = p.streamEncoder.begin(); it != p.streamEncoder.end(); ++it)
			stream.insert(it.key(), it.value());
		profs.append(QJsonObject{{"name", p.name},
					 {"settings", settings},
					 {"record_encoder", rec},
					 {"stream_encoder", stream},
					 {"stream_service_configured", p.streamServiceConfigured}});
	}
	return QJsonObject{{"config_dir", QDir::toNativeSeparators(configDir)},
			   {"found", found},
			   {"generated", generated.toString(Qt::ISODate)},
			   {"collections", cols},
			   {"profiles", profs},
			   {"notes", QJsonArray::fromStringList(notes)}};
}

bool importCollection(const CollectionReport &source, const QString &targetName, ImportRecord *record, QString *error)
{
	auto fail = [error](const QString &msg) {
		if (error)
			*error = msg;
		log::warn("[migration] import refused: %s", msg.toUtf8().constData());
		return false;
	};
	const QString name = targetName.trimmed();
	static const QRegularExpression bad(QStringLiteral(R"([<>:"/\\|?*\x00-\x1F])"));
	if (name.isEmpty() || name.contains(bad))
		return fail(QStringLiteral("Choose a collection name without < > : \" / \\ | ? *."));
	const QString dest = QDir(paths::collectionsDir()).filePath(name + QStringLiteral(".json"));
	if (QFileInfo::exists(dest))
		return fail(QStringLiteral("A Spindle Studio collection named “%1” already exists.").arg(name));
	if (QDir::cleanPath(QFileInfo(source.file).absolutePath())
		    .startsWith(QDir::cleanPath(paths::configDir()), Qt::CaseInsensitive))
		return fail(QStringLiteral("That file already belongs to Spindle Studio."));

	QString err;
	const QString before = sha256File(source.file, &err);
	if (before.isEmpty())
		return fail(QStringLiteral("The OBS collection could not be read: %1").arg(err));
	const QJsonObject root = readJson(source.file, &err);
	if (root.isEmpty())
		return fail(QStringLiteral("The OBS collection is not valid JSON: %1").arg(err));

	const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
	const QString importDir = QDir(paths::importsDir()).filePath(stamp + QLatin1Char('-') + paths::sanitizeFileName(name));
	if (!QDir().mkpath(importDir + QStringLiteral("/original")))
		return fail(QStringLiteral("The import folder could not be created."));
	const QString originalCopy = QDir(importDir).filePath(QStringLiteral("original/") + QFileInfo(source.file).fileName());
	if (!QFile::copy(source.file, originalCopy))
		return fail(QStringLiteral("The OBS collection could not be copied."));
	QFile::setPermissions(originalCopy, QFileDevice::ReadOwner | QFileDevice::ReadUser);

	// Only the display name changes; all other data is carried through.
	QJsonObject copy = root;
	copy.insert(QStringLiteral("name"), name);
	QJsonObject meta = copy.value(QStringLiteral("spindle")).toObject();
	meta.insert(QStringLiteral("imported_from"), QFileInfo(source.file).fileName());
	meta.insert(QStringLiteral("imported_at"), QDateTime::currentDateTime().toString(Qt::ISODate));
	copy.insert(QStringLiteral("spindle"), meta);

	// Remote pages wait for review (see holdRemoteBrowserUrl).
	int held = 0;
	QJsonArray sources = copy.value(QStringLiteral("sources")).toArray();
	for (qsizetype i = 0; i < sources.size(); ++i) {
		QJsonObject src = sources.at(i).toObject();
		if (holdRemoteBrowserUrl(src)) {
			sources.replace(i, src);
			++held;
		}
	}
	if (held)
		copy.insert(QStringLiteral("sources"), sources);

	QSaveFile out(dest);
	if (!out.open(QIODevice::WriteOnly))
		return fail(QStringLiteral("The collection could not be written: %1").arg(out.errorString()));
	out.write(QJsonDocument(copy).toJson(QJsonDocument::Indented));
	if (!out.commit())
		return fail(QStringLiteral("The collection could not be written: %1").arg(out.errorString()));

	const QString after = sha256File(source.file, &err);
	if (after != before)
		log::error("[migration] OBS source file changed during import (concurrent edit?): %s",
			   QFileInfo(source.file).fileName().toUtf8().constData());

	ImportRecord r;
	r.id = QFileInfo(importDir).fileName();
	r.when = QDateTime::currentDateTime();
	r.sourceFile = QDir::toNativeSeparators(source.file);
	r.sourceSha256 = before;
	r.collectionName = name;
	r.destFile = QDir::toNativeSeparators(dest);
	r.destSha256 = sha256File(dest);
	r.manifestPath = QDir(importDir).filePath(QStringLiteral("manifest.json"));
	r.heldWebPages = held;
	const QJsonObject manifest{{"schema", 1},
				   {"id", r.id},
				   {"when", r.when.toString(Qt::ISODate)},
				   {"source_file", r.sourceFile},
				   {"source_sha256", r.sourceSha256},
				   {"source_sha256_after", after},
				   {"original_copy", QDir::toNativeSeparators(originalCopy)},
				   {"collection_name", r.collectionName},
				   {"dest_file", r.destFile},
				   {"dest_sha256", r.destSha256},
				   {"unsupported_types", QJsonArray::fromStringList(source.unsupportedTypes)},
				   {"missing_files", QJsonArray::fromStringList(source.missingFiles)},
				   {"held_web_pages", held},
				   {"rolled_back", false}};
	QSaveFile mf(r.manifestPath);
	if (mf.open(QIODevice::WriteOnly)) {
		mf.write(QJsonDocument(manifest).toJson(QJsonDocument::Indented));
		mf.commit();
	}
	if (record)
		*record = r;
	log::info("[migration] imported %s; %d web page(s) held for review", recordToText(r).toUtf8().constData(), held);
	return true;
}

QVector<ImportRecord> importHistory()
{
	QVector<ImportRecord> out;
	const QDir dir(paths::importsDir());
	for (const QFileInfo &fi : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::Reversed)) {
		const QString manifestPath = QDir(fi.absoluteFilePath()).filePath(QStringLiteral("manifest.json"));
		const QJsonObject m = readJson(manifestPath, nullptr);
		if (m.isEmpty())
			continue;
		ImportRecord r;
		r.id = m.value(QStringLiteral("id")).toString();
		r.when = QDateTime::fromString(m.value(QStringLiteral("when")).toString(), Qt::ISODate);
		r.sourceFile = m.value(QStringLiteral("source_file")).toString();
		r.sourceSha256 = m.value(QStringLiteral("source_sha256")).toString();
		r.collectionName = m.value(QStringLiteral("collection_name")).toString();
		r.destFile = m.value(QStringLiteral("dest_file")).toString();
		r.destSha256 = m.value(QStringLiteral("dest_sha256")).toString();
		r.rolledBack = m.value(QStringLiteral("rolled_back")).toBool();
		r.manifestPath = manifestPath;
		r.originalCopy = QDir::fromNativeSeparators(m.value(QStringLiteral("original_copy")).toString());
		out.append(r);
	}
	return out;
}

bool rollbackImport(const QString &manifestPath, const QString &activeCollection, QString *error)
{
	QJsonObject m = readJson(manifestPath, error);
	if (m.isEmpty())
		return false;
	if (m.value(QStringLiteral("rolled_back")).toBool()) {
		if (error)
			*error = QStringLiteral("This import was already rolled back.");
		return false;
	}
	const QString name = m.value(QStringLiteral("collection_name")).toString();
	if (name == activeCollection) {
		if (error)
			*error = QStringLiteral("“%1” is open. Switch to another collection before rolling back.").arg(name);
		return false;
	}
	const QString dest = QDir::fromNativeSeparators(m.value(QStringLiteral("dest_file")).toString());
	QString note = QStringLiteral("removed");
	if (QFileInfo::exists(dest)) {
		const bool edited = sha256File(dest) != m.value(QStringLiteral("dest_sha256")).toString();
		const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
		const QString trash = QDir(paths::collectionsDir()).filePath(QStringLiteral(".removed/") + stamp);
		QDir().mkpath(trash);
		if (!QFile::rename(dest, QDir(trash).filePath(QFileInfo(dest).fileName()))) {
			if (error)
				*error = QStringLiteral("The imported collection could not be moved.");
			return false;
		}
		note = edited ? QStringLiteral("moved to %1 (it had been edited after import)").arg(trash)
			      : QStringLiteral("moved to %1").arg(trash);
	}
	m.insert(QStringLiteral("rolled_back"), true);
	m.insert(QStringLiteral("rolled_back_at"), QDateTime::currentDateTime().toString(Qt::ISODate));
	m.insert(QStringLiteral("rollback_note"), note);
	QSaveFile mf(manifestPath);
	if (mf.open(QIODevice::WriteOnly)) {
		mf.write(QJsonDocument(m).toJson(QJsonDocument::Indented));
		mf.commit();
	}
	log::info("[migration] rolled back import of %s: %s", name.toUtf8().constData(), note.toUtf8().constData());
	return true;
}

} // namespace spindle::migration

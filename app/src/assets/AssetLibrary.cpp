// SPDX-License-Identifier: GPL-2.0-or-later
#include "assets/AssetLibrary.hpp"

#include "core/Log.hpp"
#include "core/Paths.hpp"

#include <QElapsedTimer>
#include <QCollator>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>
#include <QSaveFile>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#ifdef Q_OS_WIN
#include <Windows.h>
#ifndef FILE_ATTRIBUTE_RECALL_ON_OPEN
#define FILE_ATTRIBUTE_RECALL_ON_OPEN 0x00040000
#endif
#ifndef FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS
#define FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS 0x00400000
#endif
#endif

namespace spindle::assets {

struct ScanFile {
	QString path;
	qint64 size = 0;
	qint64 mtimeMs = 0;
	bool cloudOnly = false;
};

struct ScanOutcome {
	QString root; // empty: standalone-file check
	bool rootMissing = false;
	bool truncated = false;
	QVector<ScanFile> files;
	QHash<QString, ScanFile> present; // known files the walk did not see that still exist (key -> stat)
	QSet<QString> checked;            // keys of the known files that were looked up
	int skipped = 0;
};

namespace {

constexpr int kMaxVisited = 100000; // directory entries looked at per folder scan
constexpr int kSaveDelayMs = 1500;
// A save runs on the UI thread and costs more as the library grows: the next
// automatic save waits at least this many times as long as the last one took,
// so saving stays a small share of the UI thread's time (AST-1).
constexpr int kSaveCostFactor = 30;
constexpr int kMaxSaveDelayMs = 30000;
constexpr int kChangeDelayMs = 60;
constexpr int kMaxTags = 32;
constexpr int kMaxTagLength = 64;
constexpr int kMaxNoteLength = 4000;

struct ExtensionKind {
	const char *ext;
	AssetKind kind;
};

const ExtensionKind kExtensions[] = {
	{"png", AssetKind::Image},   {"jpg", AssetKind::Image},   {"jpeg", AssetKind::Image}, {"gif", AssetKind::Image},
	{"bmp", AssetKind::Image},   {"webp", AssetKind::Image},  {"tga", AssetKind::Image},  {"mp4", AssetKind::Video},
	{"mov", AssetKind::Video},   {"mkv", AssetKind::Video},   {"webm", AssetKind::Video}, {"flv", AssetKind::Video},
	{"wav", AssetKind::Audio},   {"mp3", AssetKind::Audio},   {"flac", AssetKind::Audio}, {"ogg", AssetKind::Audio},
	{"m4a", AssetKind::Audio},   {"aac", AssetKind::Audio},   {"opus", AssetKind::Audio}, {"html", AssetKind::Overlay},
	{"htm", AssetKind::Overlay},
};

const QHash<QString, AssetKind> &extensionMap()
{
	static const QHash<QString, AssetKind> map = []() {
		QHash<QString, AssetKind> m;
		for (const ExtensionKind &e : kExtensions)
			m.insert(QLatin1String(e.ext), e.kind);
		return m;
	}();
	return map;
}

QString suffixOf(const QString &path)
{
	const int slash = int(std::max(path.lastIndexOf(QLatin1Char('/')), path.lastIndexOf(QLatin1Char('\\'))));
	const int dot = int(path.lastIndexOf(QLatin1Char('.')));
	if (dot <= slash + 1) // no dot in the name, or a dot file
		return QString();
	return path.mid(dot + 1).toLower();
}

QString idFromKey(const QString &key)
{
	return QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex().left(16));
}

QString probeName(ProbeState s)
{
	switch (s) {
	case ProbeState::Ok:
		return QStringLiteral("ok");
	case ProbeState::Unreadable:
		return QStringLiteral("unreadable");
	case ProbeState::Pending:
		break;
	}
	return QStringLiteral("pending");
}

ProbeState probeFromName(const QString &name)
{
	if (name == QLatin1String("ok"))
		return ProbeState::Ok;
	if (name == QLatin1String("unreadable"))
		return ProbeState::Unreadable;
	return ProbeState::Pending;
}

QStringList normalizeTags(const QStringList &in)
{
	QStringList out;
	QSet<QString> seen;
	for (QString t : in) {
		t = t.simplified();
		while (t.startsWith(QLatin1Char('#')))
			t.remove(0, 1);
		t = t.trimmed();
		if (t.isEmpty() || t.size() > kMaxTagLength)
			continue;
		const QString folded = t.toCaseFolded();
		if (seen.contains(folded))
			continue;
		seen.insert(folded);
		out.append(t);
		if (out.size() >= kMaxTags)
			break;
	}
	return out;
}

#ifdef Q_OS_WIN
constexpr DWORD kCloudAttributes =
	FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;

qint64 fileTimeToMs(const FILETIME &ft)
{
	const quint64 t = (quint64(ft.dwHighDateTime) << 32) | quint64(ft.dwLowDateTime);
	constexpr quint64 kEpochOffset = 116444736000000000ULL; // 1601-01-01 -> 1970-01-01 in 100 ns units
	return t > kEpochOffset ? qint64((t - kEpochOffset) / 10000ULL) : 0;
}

std::wstring win32Path(const QString &path)
{
	QString native = QDir::toNativeSeparators(path);
	if (native.size() >= MAX_PATH - 12 && !native.startsWith(QLatin1String("\\\\?\\"))) {
		if (native.startsWith(QLatin1String("\\\\")))
			native = QStringLiteral("\\\\?\\UNC\\") + native.mid(2);
		else
			native = QStringLiteral("\\\\?\\") + native;
	}
	return native.toStdWString();
}
#endif

// Size, modification time and online-only state of one file, without
// reading its content and without following links.
bool statFile(const QString &path, ScanFile *out)
{
#ifdef Q_OS_WIN
	WIN32_FILE_ATTRIBUTE_DATA data = {};
	const std::wstring native = win32Path(path);
	if (!GetFileAttributesExW(native.c_str(), GetFileExInfoStandard, &data))
		return false;
	if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
		return false;
	out->path = path;
	out->size = qint64((quint64(data.nFileSizeHigh) << 32) | quint64(data.nFileSizeLow));
	out->mtimeMs = fileTimeToMs(data.ftLastWriteTime);
	out->cloudOnly = (data.dwFileAttributes & kCloudAttributes) != 0;
	return true;
#else
	const QFileInfo fi(path);
	if (!fi.isFile())
		return false;
	out->path = path;
	out->size = fi.size();
	out->mtimeMs = fi.lastModified().toMSecsSinceEpoch();
	out->cloudOnly = false;
	return true;
#endif
}

// Updates size / time / online state from a fresh stat. A changed file needs
// a new probe; its previous metadata stays visible until then.
bool applyStat(Asset &a, const ScanFile &f)
{
	bool changed = false;
	if (a.missing) {
		a.missing = false;
		changed = true;
	}
	if (a.cloudOnly != f.cloudOnly) {
		a.cloudOnly = f.cloudOnly;
		changed = true;
	}
	if (a.size != f.size || a.modifiedMs != f.mtimeMs) {
		a.size = f.size;
		a.modifiedMs = f.mtimeMs;
		if (AssetLibrary::needsProbe(a.kind)) {
			a.probe = ProbeState::Pending;
			a.probeError.clear();
		}
		changed = true;
	}
	return changed;
}

class Walker {
public:
	Walker(const std::atomic_bool &cancel, bool recursive, const QString &excludeKey, ScanOutcome &out)
		: m_cancel(cancel),
		  m_recursive(recursive),
		  m_excludeKey(excludeKey),
		  m_out(out)
	{
	}

	void walk(const QString &dir, int depth)
	{
		if (m_out.truncated || m_cancel.load())
			return;
		QStringList subdirs;
#ifdef Q_OS_WIN
		const std::wstring pattern = win32Path(dir + QStringLiteral("/*"));
		WIN32_FIND_DATAW fd;
		HANDLE h = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr,
					    FIND_FIRST_EX_LARGE_FETCH);
		if (h == INVALID_HANDLE_VALUE)
			return;
		do {
			if (m_cancel.load())
				break;
			const QString name = QString::fromWCharArray(fd.cFileName);
			if (name == QLatin1String(".") || name == QLatin1String(".."))
				continue;
			if (++m_visited > kMaxVisited) {
				m_out.truncated = true;
				break;
			}
			const DWORD attr = fd.dwFileAttributes;
			if (name.startsWith(QLatin1Char('.')) || (attr & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) {
				++m_out.skipped;
				continue;
			}
			// Symbolic links, junctions and mount points are name surrogates:
			// never followed. Online-only (cloud) placeholders are not.
			if ((attr & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(fd.dwReserved0)) {
				++m_out.skipped;
				continue;
			}
			const QString full = dir + QLatin1Char('/') + name;
			if (attr & FILE_ATTRIBUTE_DIRECTORY) {
				if (m_recursive && depth < AssetLibrary::kMaxDepth)
					subdirs.append(full);
				continue;
			}
			if (!AssetLibrary::isSupportedFile(name))
				continue;
			ScanFile f;
			f.path = full;
			f.size = qint64((quint64(fd.nFileSizeHigh) << 32) | quint64(fd.nFileSizeLow));
			f.mtimeMs = fileTimeToMs(fd.ftLastWriteTime);
			f.cloudOnly = (attr & kCloudAttributes) != 0;
			m_out.files.append(f);
			if (m_out.files.size() >= AssetLibrary::kMaxFiles) {
				m_out.truncated = true;
				break;
			}
		} while (FindNextFileW(h, &fd));
		FindClose(h);
#else
		const QFileInfoList entries =
			QDir(dir).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Name);
		for (const QFileInfo &fi : entries) {
			if (m_cancel.load())
				break;
			if (++m_visited > kMaxVisited) {
				m_out.truncated = true;
				break;
			}
			if (fi.fileName().startsWith(QLatin1Char('.')) || fi.isHidden() || fi.isSymLink()) {
				++m_out.skipped;
				continue;
			}
			const QString full = dir + QLatin1Char('/') + fi.fileName();
			if (fi.isDir()) {
				if (m_recursive && depth < AssetLibrary::kMaxDepth)
					subdirs.append(full);
				continue;
			}
			if (!AssetLibrary::isSupportedFile(fi.fileName()))
				continue;
			ScanFile f;
			f.path = full;
			f.size = fi.size();
			f.mtimeMs = fi.lastModified().toMSecsSinceEpoch();
			m_out.files.append(f);
			if (m_out.files.size() >= AssetLibrary::kMaxFiles) {
				m_out.truncated = true;
				break;
			}
		}
#endif
		for (const QString &sub : std::as_const(subdirs)) {
			// Never index Spindle Studio's own data (thumbnail cache, library file).
			if (!m_excludeKey.isEmpty() && AssetLibrary::normalizedKey(sub) == m_excludeKey) {
				++m_out.skipped;
				continue;
			}
			walk(sub, depth + 1);
			if (m_out.truncated || m_cancel.load())
				return;
		}
	}

private:
	const std::atomic_bool &m_cancel;
	bool m_recursive;
	QString m_excludeKey;
	ScanOutcome &m_out;
	int m_visited = 0;
};

// Runs on the scan thread (or inline for blocking scans). Reads directory
// entries and file attributes only, never file content.
ScanOutcome runScan(const QString &root, bool recursive, const QStringList &known, const QString &excludeKey,
		    const std::atomic_bool &cancel)
{
	ScanOutcome out;
	out.root = root;
	if (!root.isEmpty()) {
		if (!QFileInfo(root).isDir())
			out.rootMissing = true;
		else
			Walker(cancel, recursive, excludeKey, out).walk(root, 0);
	}
	if (cancel.load())
		return out;
	QSet<QString> seen;
	seen.reserve(out.files.size());
	for (const ScanFile &f : std::as_const(out.files))
		seen.insert(AssetLibrary::normalizedKey(f.path));
	for (const QString &path : known) {
		// Each stat can block on an offline share, and quitting or reloading
		// joins this thread: stop as soon as it is cancelled (AST-2).
		if (cancel.load())
			return out;
		const QString key = AssetLibrary::normalizedKey(path);
		if (seen.contains(key))
			continue;
		out.checked.insert(key);
		if (out.rootMissing)
			continue;
		ScanFile f;
		if (statFile(path, &f))
			out.present.insert(key, f);
	}
	return out;
}

QJsonObject toJson(const Asset &a)
{
	QJsonObject o;
	o.insert(QStringLiteral("id"), a.id);
	o.insert(QStringLiteral("path"), a.path);
	if (!a.root.isEmpty())
		o.insert(QStringLiteral("root"), a.root);
	o.insert(QStringLiteral("kind"), AssetLibrary::kindName(a.kind));
	o.insert(QStringLiteral("size"), a.size);
	o.insert(QStringLiteral("modified"), a.modifiedMs);
	o.insert(QStringLiteral("added"), a.addedMs);
	if (a.width > 0)
		o.insert(QStringLiteral("width"), a.width);
	if (a.height > 0)
		o.insert(QStringLiteral("height"), a.height);
	if (a.durationMs > 0)
		o.insert(QStringLiteral("durationMs"), a.durationMs);
	if (a.hasAlpha)
		o.insert(QStringLiteral("alpha"), true);
	if (a.hasCoverArt)
		o.insert(QStringLiteral("coverArt"), true);
	if (!a.videoCodec.isEmpty())
		o.insert(QStringLiteral("videoCodec"), a.videoCodec);
	if (!a.audioCodec.isEmpty())
		o.insert(QStringLiteral("audioCodec"), a.audioCodec);
	if (a.audioChannels > 0)
		o.insert(QStringLiteral("audioChannels"), a.audioChannels);
	if (!a.tags.isEmpty())
		o.insert(QStringLiteral("tags"), QJsonArray::fromStringList(a.tags));
	if (a.favorite)
		o.insert(QStringLiteral("favorite"), true);
	if (!a.note.isEmpty())
		o.insert(QStringLiteral("note"), a.note);
	if (a.missing)
		o.insert(QStringLiteral("missing"), true);
	if (a.cloudOnly)
		o.insert(QStringLiteral("cloudOnly"), true);
	o.insert(QStringLiteral("probe"), probeName(a.probe));
	if (!a.probeError.isEmpty())
		o.insert(QStringLiteral("probeError"), a.probeError);
	if (a.probedMtimeMs > 0)
		o.insert(QStringLiteral("probedModified"), a.probedMtimeMs);
	return o;
}

Asset assetFromJson(const QJsonObject &o)
{
	Asset a;
	a.id = o.value(QStringLiteral("id")).toString();
	a.path = AssetLibrary::cleanPath(o.value(QStringLiteral("path")).toString());
	a.root = AssetLibrary::cleanPath(o.value(QStringLiteral("root")).toString());
	const QString kind = o.value(QStringLiteral("kind")).toString();
	a.kind = kind.isEmpty() ? AssetLibrary::kindForPath(a.path) : AssetLibrary::kindFromName(kind);
	a.size = o.value(QStringLiteral("size")).toInteger();
	a.modifiedMs = o.value(QStringLiteral("modified")).toInteger();
	a.addedMs = o.value(QStringLiteral("added")).toInteger();
	a.width = o.value(QStringLiteral("width")).toInt();
	a.height = o.value(QStringLiteral("height")).toInt();
	a.durationMs = o.value(QStringLiteral("durationMs")).toInteger();
	a.hasAlpha = o.value(QStringLiteral("alpha")).toBool();
	a.hasCoverArt = o.value(QStringLiteral("coverArt")).toBool();
	a.videoCodec = o.value(QStringLiteral("videoCodec")).toString();
	a.audioCodec = o.value(QStringLiteral("audioCodec")).toString();
	a.audioChannels = o.value(QStringLiteral("audioChannels")).toInt();
	QStringList tags;
	for (const QJsonValue &t : o.value(QStringLiteral("tags")).toArray())
		tags.append(t.toString());
	a.tags = normalizeTags(tags);
	a.favorite = o.value(QStringLiteral("favorite")).toBool();
	a.note = o.value(QStringLiteral("note")).toString().left(kMaxNoteLength);
	a.missing = o.value(QStringLiteral("missing")).toBool();
	a.cloudOnly = o.value(QStringLiteral("cloudOnly")).toBool();
	a.probe = probeFromName(o.value(QStringLiteral("probe")).toString());
	if (!AssetLibrary::needsProbe(a.kind))
		a.probe = ProbeState::Ok;
	a.probeError = o.value(QStringLiteral("probeError")).toString();
	a.probedMtimeMs = o.value(QStringLiteral("probedModified")).toInteger();
	return a;
}

} // namespace

// Asset / LibraryFolder ---------------------------------------------------------

QString Asset::fileName() const
{
	const int slash = int(path.lastIndexOf(QLatin1Char('/')));
	return slash >= 0 ? path.mid(slash + 1) : path;
}

QString Asset::nativePath() const
{
	return QDir::toNativeSeparators(path);
}

QString Asset::suffix() const
{
	return suffixOf(path);
}

QString LibraryFolder::name() const
{
	const int slash = int(path.lastIndexOf(QLatin1Char('/')));
	return slash >= 0 && slash + 1 < path.size() ? path.mid(slash + 1) : path;
}

// Static helpers -------------------------------------------------------------------

QString AssetLibrary::cleanPath(const QString &path)
{
	if (path.isEmpty())
		return QString();
	QString p = QDir::fromNativeSeparators(path);
	if (!QDir::isAbsolutePath(p))
		p = QDir::current().absoluteFilePath(p);
	p = QDir::cleanPath(p);
	if (p.size() >= 2 && p.at(1) == QLatin1Char(':'))
		p[0] = p.at(0).toUpper();
	return p;
}

QString AssetLibrary::normalizedKey(const QString &path)
{
#ifdef Q_OS_WIN
	return cleanPath(path).toCaseFolded();
#else
	return cleanPath(path);
#endif
}

QString AssetLibrary::makeId(const QString &path)
{
	return idFromKey(normalizedKey(path));
}

AssetKind AssetLibrary::kindForPath(const QString &path)
{
	return extensionMap().value(suffixOf(path), AssetKind::Other);
}

bool AssetLibrary::isSupportedFile(const QString &path)
{
	return extensionMap().contains(suffixOf(path));
}

bool AssetLibrary::needsProbe(AssetKind kind)
{
	return kind == AssetKind::Image || kind == AssetKind::Video || kind == AssetKind::Audio;
}

QStringList AssetLibrary::extensions(AssetKind kind)
{
	QStringList out;
	for (const ExtensionKind &e : kExtensions)
		if (e.kind == kind)
			out.append(QLatin1String(e.ext));
	return out;
}

QStringList AssetLibrary::allExtensions()
{
	QStringList out;
	for (const ExtensionKind &e : kExtensions)
		out.append(QLatin1String(e.ext));
	return out;
}

QString AssetLibrary::kindName(AssetKind kind)
{
	switch (kind) {
	case AssetKind::Image:
		return QStringLiteral("image");
	case AssetKind::Video:
		return QStringLiteral("video");
	case AssetKind::Audio:
		return QStringLiteral("audio");
	case AssetKind::Overlay:
		return QStringLiteral("overlay");
	case AssetKind::Other:
		break;
	}
	return QStringLiteral("other");
}

QString AssetLibrary::kindLabel(AssetKind kind)
{
	switch (kind) {
	case AssetKind::Image:
		return QStringLiteral("Image");
	case AssetKind::Video:
		return QStringLiteral("Video");
	case AssetKind::Audio:
		return QStringLiteral("Audio");
	case AssetKind::Overlay:
		return QStringLiteral("Overlay");
	case AssetKind::Other:
		break;
	}
	return QStringLiteral("Other");
}

AssetKind AssetLibrary::kindFromName(const QString &name)
{
	if (name == QLatin1String("image"))
		return AssetKind::Image;
	if (name == QLatin1String("video"))
		return AssetKind::Video;
	if (name == QLatin1String("audio"))
		return AssetKind::Audio;
	if (name == QLatin1String("overlay"))
		return AssetKind::Overlay;
	return AssetKind::Other;
}

// Lifecycle -------------------------------------------------------------------------

AssetLibrary::AssetLibrary(const QString &storageDir, QObject *parent)
	: QObject(parent),
	  m_storageDir(storageDir.isEmpty() ? QDir(paths::configDir()).filePath(QStringLiteral("assets"))
					    : cleanPath(storageDir)),
	  m_cancelScan(std::make_shared<std::atomic_bool>(false))
{
	m_saveTimer.setSingleShot(true);
	m_saveTimer.setInterval(kSaveDelayMs);
	connect(&m_saveTimer, &QTimer::timeout, this, [this]() {
		if (!m_dirty)
			return;
		QString error;
		QElapsedTimer cost;
		cost.start();
		const bool ok = save(&error);
		m_saveTimer.setInterval(int(std::clamp<qint64>(cost.elapsed() * kSaveCostFactor, kSaveDelayMs, kMaxSaveDelayMs)));
		if (!ok) {
			log::warn("[assets] library save failed: %s", error.toUtf8().constData());
			emit saveFailed(error);
		}
	});
	m_changeTimer.setSingleShot(true);
	m_changeTimer.setInterval(kChangeDelayMs);
	connect(&m_changeTimer, &QTimer::timeout, this, &AssetLibrary::flushChanges);
}

AssetLibrary::~AssetLibrary()
{
	stopScanThread();
	if (m_dirty) {
		QString error;
		if (!save(&error))
			log::warn("[assets] library save on exit failed: %s", error.toUtf8().constData());
	}
}

QString AssetLibrary::libraryFile() const
{
	return QDir(m_storageDir).filePath(QStringLiteral("library.json"));
}

void AssetLibrary::stopScanThread()
{
	m_cancelScan->store(true);
	if (m_scanThread.joinable())
		m_scanThread.join();
	const bool wasScanning = m_scanRunning || !m_scanQueue.isEmpty();
	m_scanQueue.clear();
	m_scanRunning = false;
	++m_scanEpoch;
	m_cancelScan = std::make_shared<std::atomic_bool>(false);
	if (wasScanning)
		emit scanningChanged(false);
}

bool AssetLibrary::load(QString *error)
{
	stopScanThread();
	const QStringList previous = m_assets.keys();
	m_folders.clear();
	m_assets.clear();
	m_idByKey.clear();
	m_keyById.clear();
	m_pendingChanged.clear();
	m_changeTimer.stop();
	m_dirty = false;
	m_backupBeforeSave = false;
	if (!previous.isEmpty())
		emit assetsRemoved(previous);

	QFile file(libraryFile());
	if (!file.exists()) {
		emit foldersChanged();
		return true;
	}
	if (!file.open(QIODevice::ReadOnly)) {
		m_backupBeforeSave = true;
		if (error)
			*error = QStringLiteral("The asset library could not be read: %1").arg(file.errorString());
		emit foldersChanged();
		return false;
	}
	QJsonParseError parseError;
	const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
	file.close();
	if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
		m_backupBeforeSave = true;
		const QString message = QStringLiteral("The asset library file is damaged (%1). It is kept as a backup next to "
						       "the new library when the library is saved.")
						.arg(parseError.errorString());
		log::warn("[assets] %s", message.toUtf8().constData());
		if (error)
			*error = message;
		emit foldersChanged();
		return false;
	}

	const QJsonObject root = doc.object();
	const int schema = root.value(QStringLiteral("schema")).toInt();
	if (schema > kSchemaVersion) {
		// Written by a newer Spindle Studio: read what is understood, and keep
		// the original file before this version overwrites it.
		m_backupBeforeSave = true;
		log::warn("[assets] library schema %d is newer than %d; a backup is kept before saving", schema,
			  kSchemaVersion);
	}

	QSet<QString> folderKeys;
	for (const QJsonValue &v : root.value(QStringLiteral("folders")).toArray()) {
		const QJsonObject o = v.toObject();
		LibraryFolder f;
		f.path = cleanPath(o.value(QStringLiteral("path")).toString());
		if (f.path.isEmpty() || folderKeys.contains(normalizedKey(f.path)))
			continue;
		folderKeys.insert(normalizedKey(f.path));
		f.recursive = o.value(QStringLiteral("recursive")).toBool(true);
		f.addedMs = o.value(QStringLiteral("added")).toInteger();
		f.lastScanMs = o.value(QStringLiteral("lastScan")).toInteger();
		f.fileCount = o.value(QStringLiteral("fileCount")).toInt();
		f.missing = o.value(QStringLiteral("missing")).toBool();
		f.truncated = o.value(QStringLiteral("truncated")).toBool();
		m_folders.append(f);
	}

	QStringList loaded;
	for (const QJsonValue &v : root.value(QStringLiteral("assets")).toArray()) {
		Asset a = assetFromJson(v.toObject());
		if (a.path.isEmpty())
			continue;
		const QString key = normalizedKey(a.path);
		if (m_idByKey.contains(key))
			continue;
		if (a.id.isEmpty() || m_assets.contains(a.id))
			a.id = uniqueId(key);
		insertAsset(a);
		loaded.append(a.id);
	}
	log::info("[assets] library loaded: %d folder(s), %d asset(s)", int(m_folders.size()), int(m_assets.size()));
	emit foldersChanged();
	if (!loaded.isEmpty())
		emit assetsAdded(loaded);
	return true;
}

bool AssetLibrary::save(QString *error)
{
	m_saveTimer.stop();
	if (!QDir().mkpath(m_storageDir)) {
		if (error)
			*error = QStringLiteral("Could not create %1").arg(QDir::toNativeSeparators(m_storageDir));
		return false;
	}
	const QString path = libraryFile();
	if (m_backupBeforeSave && QFile::exists(path)) {
		const QString backup = QDir(m_storageDir).filePath(
			QStringLiteral("library.backup-%1.json")
				.arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))));
		if (!QFile::copy(path, backup)) {
			if (error)
				*error = QStringLiteral("The previous asset library could not be backed up to %1; it was not "
							"overwritten.")
						 .arg(QDir::toNativeSeparators(backup));
			return false;
		}
		log::warn("[assets] previous library kept as %s", QDir::toNativeSeparators(backup).toUtf8().constData());
	}
	m_backupBeforeSave = false;

	QJsonArray folders;
	for (const LibraryFolder &f : std::as_const(m_folders)) {
		QJsonObject o;
		o.insert(QStringLiteral("path"), f.path);
		o.insert(QStringLiteral("recursive"), f.recursive);
		o.insert(QStringLiteral("added"), f.addedMs);
		if (f.lastScanMs > 0)
			o.insert(QStringLiteral("lastScan"), f.lastScanMs);
		o.insert(QStringLiteral("fileCount"), f.fileCount);
		if (f.missing)
			o.insert(QStringLiteral("missing"), true);
		if (f.truncated)
			o.insert(QStringLiteral("truncated"), true);
		folders.append(o);
	}

	// Sorted by path so the file is stable and readable.
	std::vector<const Asset *> sorted;
	sorted.reserve(size_t(m_assets.size()));
	for (const Asset &a : std::as_const(m_assets))
		sorted.push_back(&a);
	std::sort(sorted.begin(), sorted.end(),
		  [this](const Asset *x, const Asset *y) { return keyOf(x->id) < keyOf(y->id); });
	QJsonArray assets;
	for (const Asset *a : sorted)
		assets.append(toJson(*a));

	QJsonObject root;
	root.insert(QStringLiteral("schema"), kSchemaVersion);
	root.insert(QStringLiteral("generator"), QStringLiteral("Spindle Studio"));
	root.insert(QStringLiteral("about"), QStringLiteral("Asset library index. References only: Spindle Studio never "
							    "copies, moves, changes or uploads these files."));
	root.insert(QStringLiteral("folders"), folders);
	root.insert(QStringLiteral("assets"), assets);

	QSaveFile file(path);
	if (!file.open(QIODevice::WriteOnly)) {
		if (error)
			*error = QStringLiteral("Could not write %1: %2").arg(QDir::toNativeSeparators(path), file.errorString());
		return false;
	}
	const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
	if (file.write(bytes) != bytes.size() || !file.commit()) {
		if (error)
			*error = QStringLiteral("Could not write %1: %2").arg(QDir::toNativeSeparators(path), file.errorString());
		return false;
	}
	m_dirty = false;
	return true;
}

void AssetLibrary::markDirty()
{
	m_dirty = true;
	// Not restarted on every change: a long probe run still saves regularly.
	if (!m_saveTimer.isActive())
		m_saveTimer.start();
}

void AssetLibrary::queueChanged(const QStringList &ids)
{
	if (ids.isEmpty())
		return;
	for (const QString &id : ids)
		m_pendingChanged.insert(id);
	if (!m_changeTimer.isActive())
		m_changeTimer.start();
}

void AssetLibrary::queueChanged(const QString &id)
{
	queueChanged(QStringList{id});
}

void AssetLibrary::flushChanges()
{
	m_changeTimer.stop();
	if (m_pendingChanged.isEmpty())
		return;
	QStringList ids;
	ids.reserve(m_pendingChanged.size());
	for (const QString &id : std::as_const(m_pendingChanged))
		if (m_assets.contains(id))
			ids.append(id);
	m_pendingChanged.clear();
	if (!ids.isEmpty())
		emit assetsChanged(ids);
}

// Folders ------------------------------------------------------------------------------

const LibraryFolder *AssetLibrary::folder(const QString &path) const
{
	const QString key = normalizedKey(path);
	for (const LibraryFolder &f : m_folders)
		if (normalizedKey(f.path) == key)
			return &f;
	return nullptr;
}

LibraryFolder *AssetLibrary::folderRecord(const QString &path)
{
	const QString key = normalizedKey(path);
	for (LibraryFolder &f : m_folders)
		if (normalizedKey(f.path) == key)
			return &f;
	return nullptr;
}

QString AssetLibrary::coveringFolder(const QString &path, const QString &excludeKey) const
{
	const QString key = normalizedKey(path);
	QString best;
	qsizetype bestLength = -1;
	for (const LibraryFolder &f : m_folders) {
		const QString fk = normalizedKey(f.path);
		if (fk == excludeKey || !key.startsWith(fk + QLatin1Char('/')))
			continue;
		const qsizetype depth = key.mid(fk.size() + 1).count(QLatin1Char('/'));
		if (f.recursive ? depth > kMaxDepth : depth != 0)
			continue;
		if (fk.size() > bestLength) {
			best = f.path;
			bestLength = fk.size();
		}
	}
	return best;
}

bool AssetLibrary::addFolder(const QString &path, bool recursive, QString *error)
{
	auto fail = [error](const QString &message) {
		if (error)
			*error = message;
		return false;
	};
	const QString clean = cleanPath(path);
	if (clean.isEmpty())
		return fail(QStringLiteral("Choose a folder."));
	const QString shown = QDir::toNativeSeparators(clean);
	const QFileInfo fi(clean);
	if (!fi.exists() || !fi.isDir())
		return fail(QStringLiteral("The folder “%1” was not found.").arg(shown));
	if (fi.isSymLink() || fi.isJunction())
		return fail(QStringLiteral("“%1” is a link to another location (a junction or symbolic link). Links are "
					   "never followed; add the folder it points to instead.")
				    .arg(shown));
	if (QDir(clean).isRoot())
		return fail(QStringLiteral("Choose a specific folder of media, not a whole drive."));
	const QString key = normalizedKey(clean);
	const QString storageKey = normalizedKey(m_storageDir);
	if (key == storageKey || key.startsWith(storageKey + QLatin1Char('/')))
		return fail(QStringLiteral("This folder holds Spindle Studio's own asset data and cannot be added."));
	for (const LibraryFolder &f : std::as_const(m_folders)) {
		const QString fk = normalizedKey(f.path);
		if (fk == key)
			return fail(QStringLiteral("“%1” is already in the library.").arg(shown));
		if (f.recursive && key.startsWith(fk + QLatin1Char('/'))) {
			const qsizetype depth = key.mid(fk.size() + 1).count(QLatin1Char('/')) + 1;
			if (depth <= kMaxDepth)
				return fail(QStringLiteral("“%1” is already included through “%2” and its subfolders.")
						    .arg(shown, QDir::toNativeSeparators(f.path)));
		}
	}
	LibraryFolder f;
	f.path = clean;
	f.recursive = recursive;
	f.addedMs = QDateTime::currentMSecsSinceEpoch();
	m_folders.append(f);
	log::info("[assets] folder added (%s)", recursive ? "with subfolders" : "this folder only");
	markDirty();
	emit foldersChanged();
	requestScan(clean);
	return true;
}

bool AssetLibrary::removeFolder(const QString &path, int *removedAssets, QString *error)
{
	const QString key = normalizedKey(path);
	int index = -1;
	for (int i = 0; i < m_folders.size(); ++i)
		if (normalizedKey(m_folders.at(i).path) == key)
			index = i;
	if (index < 0) {
		if (error)
			*error = QStringLiteral("This folder is not in the library.");
		return false;
	}
	m_folders.remove(index);
	m_scanQueue.erase(std::remove_if(m_scanQueue.begin(), m_scanQueue.end(),
					 [&key](const ScanTask &t) { return normalizedKey(t.root) == key; }),
			  m_scanQueue.end());

	QStringList removed;
	QStringList changed;
	const QStringList ids = m_assets.keys();
	for (const QString &id : ids) {
		auto it = m_assets.find(id);
		if (it == m_assets.end() || normalizedKey(it->root) != key)
			continue;
		// Still inside another library folder: it stays, under that folder.
		const QString cover = coveringFolder(it->path);
		if (!cover.isEmpty()) {
			it->root = cover;
			changed.append(id);
			continue;
		}
		removed.append(id);
		eraseAsset(id);
	}
	if (removedAssets)
		*removedAssets = int(removed.size());
	log::info("[assets] folder removed from the library (%d asset reference(s) dropped, no files touched)",
		  int(removed.size()));
	markDirty();
	emit foldersChanged();
	if (!removed.isEmpty())
		emit assetsRemoved(removed);
	queueChanged(changed);
	return true;
}

int AssetLibrary::assetCountIn(const QString &folderPath) const
{
	const QString key = normalizedKey(folderPath);
	int n = 0;
	for (const Asset &a : m_assets)
		if (normalizedKey(a.root) == key)
			++n;
	return n;
}

void AssetLibrary::rescan()
{
	for (const LibraryFolder &f : std::as_const(m_folders))
		requestScan(f.path);
	requestStandaloneCheck();
}

void AssetLibrary::rescanFolder(const QString &path)
{
	if (const LibraryFolder *f = folder(path))
		requestScan(f->path);
}

AssetLibrary::ScanTask AssetLibrary::makeTask(const QString &root) const
{
	ScanTask task;
	task.root = root;
	if (!root.isEmpty()) {
		const LibraryFolder *f = folder(root);
		task.recursive = f ? f->recursive : true;
	}
	const QString rootKey = normalizedKey(root);
	for (const Asset &a : m_assets) {
		const bool belongs = root.isEmpty() ? a.root.isEmpty() : normalizedKey(a.root) == rootKey;
		if (belongs)
			task.known.append(a.path);
	}
	return task;
}

void AssetLibrary::requestStandaloneCheck()
{
	for (const Asset &a : std::as_const(m_assets)) {
		if (a.root.isEmpty()) {
			requestScan(QString());
			return;
		}
	}
}

void AssetLibrary::requestScan(const QString &root)
{
	ScanTask task = makeTask(root);
	if (m_blocking) {
		emit scanStarted(root);
		std::atomic_bool cancel{false};
		const ScanOutcome outcome = runScan(task.root, task.recursive, task.known, normalizedKey(m_storageDir), cancel);
		mergeScan(outcome);
		return;
	}
	const QString key = normalizedKey(root);
	for (ScanTask &queued : m_scanQueue) {
		if (normalizedKey(queued.root) == key) {
			queued = task;
			return;
		}
	}
	m_scanQueue.append(task);
	pumpScans();
}

void AssetLibrary::pumpScans()
{
	if (m_scanRunning || m_scanQueue.isEmpty())
		return;
	if (m_scanThread.joinable())
		m_scanThread.join(); // the previous batch has already posted its last result
	const QVector<ScanTask> tasks = m_scanQueue;
	m_scanQueue.clear();
	m_scanRunning = true;
	emit scanningChanged(true);

	const std::shared_ptr<std::atomic_bool> cancel = m_cancelScan;
	const quint64 epoch = m_scanEpoch;
	const QString excludeKey = normalizedKey(m_storageDir);
	m_scanThread = std::thread([this, tasks, cancel, epoch, excludeKey]() {
#ifdef Q_OS_WIN
		// Lower CPU and I/O priority: a scan must never compete with a recording.
		SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
#endif
		for (const ScanTask &task : tasks) {
			if (cancel->load())
				return;
			const QString root = task.root;
			QMetaObject::invokeMethod(
				this,
				[this, root, epoch]() {
					if (epoch == m_scanEpoch)
						emit scanStarted(root);
				},
				Qt::QueuedConnection);
			auto outcome = std::make_shared<ScanOutcome>(
				runScan(task.root, task.recursive, task.known, excludeKey, *cancel));
			if (cancel->load())
				return;
			QMetaObject::invokeMethod(
				this,
				[this, outcome, epoch]() {
					if (epoch == m_scanEpoch)
						mergeScan(*outcome);
				},
				Qt::QueuedConnection);
		}
		if (cancel->load())
			return;
		QMetaObject::invokeMethod(
			this,
			[this, epoch]() {
				if (epoch != m_scanEpoch)
					return;
				m_scanRunning = false;
				pumpScans();
				if (!m_scanRunning)
					emit scanningChanged(false);
			},
			Qt::QueuedConnection);
	});
}

void AssetLibrary::mergeScan(const ScanOutcome &out)
{
	LibraryFolder *folderRec = nullptr;
	if (!out.root.isEmpty()) {
		folderRec = folderRecord(out.root);
		if (!folderRec)
			return; // removed from the library while it was being scanned
		folderRec->missing = out.rootMissing;
		folderRec->truncated = out.truncated;
		folderRec->lastScanMs = QDateTime::currentMSecsSinceEpoch();
		if (!out.rootMissing)
			folderRec->fileCount = int(out.files.size());
	}

	const qint64 now = QDateTime::currentMSecsSinceEpoch();
	QStringList added;
	QStringList changed;
	QSet<QString> seen;
	seen.reserve(out.files.size());
	for (const ScanFile &f : out.files) {
		const QString key = normalizedKey(f.path);
		seen.insert(key);
		const QString existing = m_idByKey.value(key);
		if (!existing.isEmpty()) {
			auto it = m_assets.find(existing);
			if (it != m_assets.end() && applyStat(it.value(), f))
				changed.append(existing);
			continue;
		}
		Asset a;
		a.path = f.path;
		a.id = uniqueId(key);
		a.root = out.root;
		a.kind = kindForPath(f.path);
		a.size = f.size;
		a.modifiedMs = f.mtimeMs;
		a.cloudOnly = f.cloudOnly;
		a.addedMs = now;
		a.probe = needsProbe(a.kind) ? ProbeState::Pending : ProbeState::Ok;
		insertAsset(a);
		added.append(a.id);
	}

	const QString rootKey = normalizedKey(out.root);
	int missing = 0;
	for (auto it = m_assets.begin(); it != m_assets.end(); ++it) {
		Asset &a = it.value();
		const bool belongs = out.root.isEmpty() ? a.root.isEmpty() : normalizedKey(a.root) == rootKey;
		if (!belongs)
			continue;
		const QString key = keyOf(a.id);
		if (!seen.contains(key)) {
			if (out.rootMissing) {
				if (!a.missing) {
					a.missing = true;
					changed.append(a.id);
				}
			} else if (out.checked.contains(key)) {
				const auto present = out.present.constFind(key);
				if (present != out.present.cend()) {
					if (applyStat(a, present.value()))
						changed.append(a.id);
				} else if (!a.missing) {
					a.missing = true;
					changed.append(a.id);
				}
			}
			// else: added to the library after this scan started; left as is.
		}
		if (a.missing)
			++missing;
	}

	ScanSummary summary;
	summary.folder = out.root;
	summary.found = int(out.files.size());
	summary.added = int(added.size());
	summary.changed = int(changed.size());
	summary.missing = missing;
	summary.truncated = out.truncated;
	summary.folderMissing = out.rootMissing;
	if (out.truncated)
		log::warn("[assets] folder scan stopped at the %d-file limit", kMaxFiles);

	if (folderRec || !added.isEmpty() || !changed.isEmpty())
		markDirty();
	if (!added.isEmpty())
		emit assetsAdded(added);
	queueChanged(changed);
	if (folderRec)
		emit foldersChanged();
	emit scanFinished(summary);
}

// Assets -----------------------------------------------------------------------------------

QString AssetLibrary::uniqueId(const QString &key) const
{
	QString id = idFromKey(key);
	for (int salt = 1; m_assets.contains(id) && m_keyById.value(id) != key; ++salt)
		id = idFromKey(key + QLatin1Char('#') + QString::number(salt));
	return id;
}

void AssetLibrary::insertAsset(const Asset &asset)
{
	const QString key = normalizedKey(asset.path);
	m_assets.insert(asset.id, asset);
	m_idByKey.insert(key, asset.id);
	m_keyById.insert(asset.id, key);
}

void AssetLibrary::eraseAsset(const QString &id)
{
	const QString key = m_keyById.take(id);
	if (m_idByKey.value(key) == id)
		m_idByKey.remove(key);
	m_assets.remove(id);
	m_pendingChanged.remove(id);
}

QVector<Asset> AssetLibrary::assets() const
{
	QVector<Asset> out;
	out.reserve(m_assets.size());
	for (const Asset &a : m_assets)
		out.append(a);
	return out;
}

const Asset *AssetLibrary::find(const QString &id) const
{
	const auto it = m_assets.constFind(id);
	return it == m_assets.cend() ? nullptr : &it.value();
}

QString AssetLibrary::idForPath(const QString &path) const
{
	return m_idByKey.value(normalizedKey(path));
}

QVector<Asset> AssetLibrary::search(const AssetQuery &query) const
{
	QStringList tags;
	for (const QString &t : query.tags) {
		QString n = t.trimmed().toCaseFolded();
		while (n.startsWith(QLatin1Char('#')))
			n.remove(0, 1);
		if (!n.isEmpty())
			tags.append(n);
	}
	QStringList words;
	static const QRegularExpression space(QStringLiteral("\\s+"));
	for (const QString &w : query.text.split(space, Qt::SkipEmptyParts)) {
		if (w.startsWith(QLatin1Char('#'))) {
			if (w.size() > 1)
				tags.append(w.mid(1).toCaseFolded());
		} else {
			words.append(w.toCaseFolded());
		}
	}
	const QString folderPrefix =
		query.folder.isEmpty() ? QString() : normalizedKey(query.folder) + QLatin1Char('/');

	std::vector<const Asset *> hits;
	for (const Asset &a : m_assets) {
		if (query.kind && a.kind != *query.kind)
			continue;
		if (query.favoritesOnly && !a.favorite)
			continue;
		if (query.missingOnly && !a.missing)
			continue;
		if (!folderPrefix.isEmpty() && !keyOf(a.id).startsWith(folderPrefix))
			continue;
		bool match = true;
		for (const QString &t : std::as_const(tags)) {
			bool found = false;
			for (const QString &own : a.tags) {
				if (own.toCaseFolded().startsWith(t)) {
					found = true;
					break;
				}
			}
			if (!found) {
				match = false;
				break;
			}
		}
		if (!match)
			continue;
		if (!words.isEmpty()) {
			const QString haystack = (a.path + QLatin1Char(' ') + a.tags.join(QLatin1Char(' ')) + QLatin1Char(' ') +
						  a.note + QLatin1Char(' ') + kindLabel(a.kind) + QLatin1Char(' ') +
						  a.videoCodec + QLatin1Char(' ') + a.audioCodec)
							 .toCaseFolded();
			for (const QString &w : std::as_const(words)) {
				if (!haystack.contains(w)) {
					match = false;
					break;
				}
			}
			if (!match)
				continue;
		}
		hits.push_back(&a);
	}

	// Natural order ("clip 2" before "clip 10"), case-insensitive.
	QCollator collator;
	collator.setNumericMode(true);
	collator.setCaseSensitivity(Qt::CaseInsensitive);
	struct Entry {
		const Asset *asset;
		QCollatorSortKey key;
	};
	std::vector<Entry> entries;
	entries.reserve(hits.size());
	for (const Asset *a : hits)
		entries.push_back(Entry{a, collator.sortKey(a->fileName())});
	std::sort(entries.begin(), entries.end(), [this](const Entry &x, const Entry &y) {
		const int c = x.key.compare(y.key);
		if (c != 0)
			return c < 0;
		return keyOf(x.asset->id) < keyOf(y.asset->id);
	});
	QVector<Asset> out;
	out.reserve(qsizetype(entries.size()));
	for (const Entry &e : entries)
		out.append(*e.asset);
	return out;
}

FilterCounts AssetLibrary::counts(const QString &folder) const
{
	FilterCounts c;
	const QString prefix = folder.isEmpty() ? QString() : normalizedKey(folder) + QLatin1Char('/');
	for (const Asset &a : m_assets) {
		if (!prefix.isEmpty() && !keyOf(a.id).startsWith(prefix))
			continue;
		++c.all;
		switch (a.kind) {
		case AssetKind::Image:
			++c.images;
			break;
		case AssetKind::Video:
			++c.video;
			break;
		case AssetKind::Audio:
			++c.audio;
			break;
		case AssetKind::Overlay:
			++c.overlays;
			break;
		case AssetKind::Other:
			break;
		}
		if (a.favorite)
			++c.favorites;
		if (a.missing)
			++c.missing;
	}
	return c;
}

QStringList AssetLibrary::allTags() const
{
	QMap<QString, QString> byFolded;
	for (const Asset &a : m_assets)
		for (const QString &t : a.tags)
			if (!byFolded.contains(t.toCaseFolded()))
				byFolded.insert(t.toCaseFolded(), t);
	return byFolded.values();
}

bool AssetLibrary::setTags(const QString &id, const QStringList &tags)
{
	auto it = m_assets.find(id);
	if (it == m_assets.end())
		return false;
	const QStringList normalized = normalizeTags(tags);
	if (normalized == it->tags)
		return true;
	it->tags = normalized;
	markDirty();
	queueChanged(id);
	return true;
}

bool AssetLibrary::setFavorite(const QString &id, bool favorite)
{
	auto it = m_assets.find(id);
	if (it == m_assets.end())
		return false;
	if (it->favorite == favorite)
		return true;
	it->favorite = favorite;
	markDirty();
	queueChanged(id);
	return true;
}

bool AssetLibrary::setNote(const QString &id, const QString &note)
{
	auto it = m_assets.find(id);
	if (it == m_assets.end())
		return false;
	const QString trimmed = note.trimmed().left(kMaxNoteLength);
	if (it->note == trimmed)
		return true;
	it->note = trimmed;
	markDirty();
	queueChanged(id);
	return true;
}

QString AssetLibrary::relink(const QString &id, const QString &newPath, QString *error)
{
	auto fail = [error](const QString &message) {
		if (error)
			*error = message;
		return QString();
	};
	auto it = m_assets.find(id);
	if (it == m_assets.end())
		return fail(QStringLiteral("This asset is no longer in the library."));
	const QString clean = cleanPath(newPath);
	const QFileInfo fi(clean);
	if (clean.isEmpty() || !fi.isFile())
		return fail(QStringLiteral("“%1” was not found.").arg(QDir::toNativeSeparators(clean)));
	if (fi.isSymLink())
		return fail(QStringLiteral("Choose the file itself, not a link or shortcut to it."));
	if (!isSupportedFile(clean))
		return fail(QStringLiteral("“%1” is not a supported image, video, audio or HTML file.").arg(fi.fileName()));
	ScanFile st;
	if (!statFile(clean, &st))
		return fail(QStringLiteral("“%1” could not be read.").arg(QDir::toNativeSeparators(clean)));

	const QString newKey = normalizedKey(clean);
	if (newKey == keyOf(id)) {
		it->path = clean;
		applyStat(it.value(), st);
		markDirty();
		queueChanged(id);
		return id;
	}

	const QString existing = m_idByKey.value(newKey);
	if (!existing.isEmpty()) {
		// The new location is already indexed: keep that record and fold the
		// user's tags, favourite flag and note into it.
		const Asset old = it.value();
		Asset &target = m_assets[existing];
		target.tags = normalizeTags(target.tags + old.tags);
		target.favorite = target.favorite || old.favorite;
		if (target.note.isEmpty())
			target.note = old.note;
		else if (!old.note.isEmpty() && old.note != target.note)
			target.note = (target.note + QStringLiteral("\n\n") + old.note).left(kMaxNoteLength);
		if (old.addedMs > 0 && (target.addedMs == 0 || old.addedMs < target.addedMs))
			target.addedMs = old.addedMs;
		applyStat(target, st);
		eraseAsset(id);
		markDirty();
		emit assetRelinked(id, existing);
		emit assetsRemoved(QStringList{id});
		queueChanged(existing);
		return existing;
	}

	Asset a = it.value();
	eraseAsset(id);
	a.path = clean;
	a.id = uniqueId(newKey);
	a.kind = kindForPath(clean);
	a.root = coveringFolder(clean);
	a.size = st.size;
	a.modifiedMs = st.mtimeMs;
	a.cloudOnly = st.cloudOnly;
	a.missing = false;
	// A different file: its metadata is read again.
	a.width = 0;
	a.height = 0;
	a.durationMs = 0;
	a.hasAlpha = false;
	a.hasCoverArt = false;
	a.videoCodec.clear();
	a.audioCodec.clear();
	a.audioChannels = 0;
	a.probe = needsProbe(a.kind) ? ProbeState::Pending : ProbeState::Ok;
	a.probeError.clear();
	a.probedMtimeMs = 0;
	insertAsset(a);
	markDirty();
	emit assetRelinked(id, a.id);
	emit assetsRemoved(QStringList{id});
	emit assetsAdded(QStringList{a.id});
	return a.id;
}

RelinkReport AssetLibrary::relinkFolder(const QString &oldRoot, const QString &newRoot)
{
	RelinkReport report;
	const QString oldClean = cleanPath(oldRoot);
	const QString newClean = cleanPath(newRoot);
	if (oldClean.isEmpty() || newClean.isEmpty() || !QFileInfo(newClean).isDir())
		return report;
	const QString oldKey = normalizedKey(oldClean);
	if (oldKey == normalizedKey(newClean))
		return report;
	const QString oldPrefix = oldKey + QLatin1Char('/');

	// 1. Library folders that lived under a vanished oldRoot follow it.
	bool foldersMoved = false;
	for (LibraryFolder &f : m_folders) {
		const QString fk = normalizedKey(f.path);
		if (fk != oldKey && !fk.startsWith(oldPrefix))
			continue;
		if (QFileInfo(f.path).isDir())
			continue; // still there: not moved
		const QString moved = cleanPath(newClean + f.path.mid(oldClean.size()));
		if (!QFileInfo(moved).isDir() || folder(moved))
			continue;
		for (Asset &a : m_assets)
			if (normalizedKey(a.root) == fk)
				a.root = moved;
		f.path = moved;
		f.missing = false;
		foldersMoved = true;
	}

	// 2. Missing assets below oldRoot, matched by relative path.
	QStringList candidates;
	for (const Asset &a : std::as_const(m_assets))
		if (a.missing && keyOf(a.id).startsWith(oldPrefix))
			candidates.append(a.id);
	for (const QString &id : std::as_const(candidates)) {
		const Asset *a = find(id);
		if (!a)
			continue;
		const QString target = newClean + a->path.mid(oldClean.size());
		if (!QFileInfo(target).isFile()) {
			++report.notFound;
			continue;
		}
		const bool alreadyIndexed = m_idByKey.contains(normalizedKey(target));
		const QString newId = relink(id, target, nullptr);
		if (newId.isEmpty()) {
			++report.notFound;
			continue;
		}
		++report.relinked;
		if (alreadyIndexed)
			++report.merged;
		report.newIds.append(newId);
	}
	log::info("[assets] folder relink: %d relinked, %d not found", report.relinked, report.notFound);
	if (foldersMoved) {
		markDirty();
		emit foldersChanged();
	}
	return report;
}

QString AssetLibrary::detectRelinkRoot(const QString &id, const QString &newRoot) const
{
	const Asset *a = find(id);
	if (!a)
		return QString();
	const QString newClean = cleanPath(newRoot);
	if (newClean.isEmpty())
		return QString();
	QString dir = a->path.left(a->path.lastIndexOf(QLatin1Char('/')));
	for (int guard = 0; guard < 64 && !dir.isEmpty(); ++guard) {
		if (QFileInfo(newClean + a->path.mid(dir.size())).isFile())
			return dir;
		const qsizetype slash = dir.lastIndexOf(QLatin1Char('/'));
		if (slash <= 2) // stop above the drive or share root
			break;
		dir = dir.left(slash);
	}
	return QString();
}

void AssetLibrary::applyProbe(const ProbeResult &r)
{
	auto it = m_assets.find(r.id);
	if (it == m_assets.end())
		return;
	Asset &a = it.value();
	if (keyOf(a.id) != normalizedKey(r.path) || a.modifiedMs != r.modifiedMs)
		return; // the file changed or was relinked since the probe was requested
	if (r.notFound) {
		if (!a.missing) {
			a.missing = true;
			markDirty();
			queueChanged(a.id);
		}
		return;
	}
	a.probe = r.ok ? ProbeState::Ok : ProbeState::Unreadable;
	a.probeError = r.ok ? QString() : r.error;
	a.probedMtimeMs = r.modifiedMs;
	if (r.ok) {
		a.width = r.width;
		a.height = r.height;
		a.durationMs = r.durationMs;
		a.hasAlpha = r.hasAlpha;
		a.hasCoverArt = r.hasCoverArt;
		a.videoCodec = r.videoCodec;
		a.audioCodec = r.audioCodec;
		a.audioChannels = r.audioChannels;
	}
	markDirty();
	queueChanged(a.id);
}

} // namespace spindle::assets

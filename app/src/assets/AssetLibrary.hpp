// SPDX-License-Identifier: GPL-2.0-or-later
//
// AssetLibrary: Spindle Studio's local-first asset index.
//
//  * The user adds folders explicitly. Nothing outside those folders is ever
//    scanned. A folder is read non-recursively, or recursively up to
//    kMaxDepth levels and kMaxFiles supported files. Hidden and system
//    entries, dot files, symbolic links and junctions are skipped and never
//    followed.
//  * The index stores references only (path, size, times, probed metadata
//    and the user's tags, favourite flag and note). Files are never copied,
//    moved, renamed, written or deleted. Removing a folder removes it from
//    the library only.
//  * Stored as JSON in <storageDir>/library.json, written atomically with
//    QSaveFile. The default storageDir is paths::configDir()/assets.
//  * Folder scans run on one background thread; results are merged on the
//    owning (UI) thread. All public methods must be called on that thread.
#pragma once

#include <QHash>
#include <QMetaType>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>

#include <atomic>
#include <memory>
#include <optional>
#include <thread>

namespace spindle::assets {

enum class AssetKind { Image, Video, Audio, Overlay, Other };

// Metadata state. Pending until a MetadataWorker probe result is applied;
// Unreadable when the file could not be parsed (corrupt, unsupported codec,
// timed out). HTML overlays need no probe and start as Ok.
enum class ProbeState { Pending, Ok, Unreadable };

struct Asset {
	QString id;   // stable: hash of the normalized path
	QString path; // absolute, '/' separators
	QString root; // library folder the file was indexed under; empty for a standalone (relinked) file
	AssetKind kind = AssetKind::Other;
	qint64 size = 0;
	qint64 modifiedMs = 0; // file modification time, ms since epoch
	qint64 addedMs = 0;    // when it entered the library
	int width = 0;
	int height = 0;
	qint64 durationMs = 0;
	bool hasAlpha = false;
	bool hasCoverArt = false; // audio file with an embedded picture
	QString videoCodec;
	QString audioCodec;
	int audioChannels = 0;
	QStringList tags;
	bool favorite = false;
	QString note;
	bool missing = false;
	bool cloudOnly = false; // online-only placeholder (OneDrive etc.): its content is not read
	ProbeState probe = ProbeState::Pending;
	QString probeError;
	qint64 probedMtimeMs = 0;

	QString fileName() const;
	QString nativePath() const;
	QString suffix() const;
};

struct LibraryFolder {
	QString path; // absolute, '/' separators
	bool recursive = true;
	qint64 addedMs = 0;
	qint64 lastScanMs = 0;
	int fileCount = 0;
	bool missing = false;   // the folder itself was not found at the last scan
	bool truncated = false; // the last scan stopped at kMaxFiles

	QString name() const;
};

// Result of one MetadataWorker probe, applied with AssetLibrary::applyProbe().
struct ProbeResult {
	QString id;
	QString path;
	qint64 modifiedMs = 0; // the asset's modification time when the probe was requested
	bool ok = false;
	bool notFound = false;
	QString error;
	int width = 0;
	int height = 0;
	qint64 durationMs = 0;
	bool hasAlpha = false;
	bool hasCoverArt = false;
	QString videoCodec;
	QString audioCodec;
	int audioChannels = 0;
};

struct AssetQuery {
	// Whitespace-separated words; every word must appear in the file name,
	// path, tags, note, kind or codec (case-insensitive). Words starting
	// with '#' are tag filters.
	QString text;
	std::optional<AssetKind> kind;
	QStringList tags; // every tag must match an asset tag (case-insensitive prefix)
	bool favoritesOnly = false;
	bool missingOnly = false;
	QString folder; // only assets inside this folder; empty = everywhere
};

struct FilterCounts {
	int all = 0;
	int images = 0;
	int video = 0;
	int audio = 0;
	int overlays = 0;
	int favorites = 0;
	int missing = 0;
};

struct RelinkReport {
	int relinked = 0;
	int notFound = 0;
	int merged = 0; // the new location was already indexed; user data was merged into that record
	QStringList newIds;
};

struct ScanSummary {
	QString folder; // empty for the standalone-file check
	int found = 0;
	int added = 0;
	int changed = 0;
	int missing = 0;
	bool truncated = false;
	bool folderMissing = false;
};

struct ScanOutcome; // internal, defined in AssetLibrary.cpp

class AssetLibrary final : public QObject {
	Q_OBJECT

public:
	static constexpr int kSchemaVersion = 1;
	static constexpr int kMaxFiles = 5000; // supported files per folder scan
	static constexpr int kMaxDepth = 6;    // subfolder levels below a recursive folder

	// storageDir empty = paths::configDir()/assets.
	explicit AssetLibrary(const QString &storageDir = QString(), QObject *parent = nullptr);
	~AssetLibrary() override;

	QString storageDir() const { return m_storageDir; }
	QString libraryFile() const;
	// Replaces the in-memory index with library.json (a missing file is an
	// empty library). A damaged file is kept: it is backed up before the
	// next save overwrites it.
	bool load(QString *error = nullptr);
	// Atomic write (QSaveFile). Changes are also saved automatically, debounced.
	bool save(QString *error = nullptr);
	bool isDirty() const { return m_dirty; }

	// Self-tests: run scans inline on the calling thread instead of in the background.
	void setBlockingScans(bool blocking) { m_blocking = blocking; }
	bool isScanning() const { return m_scanRunning || !m_scanQueue.isEmpty(); }

	// Folders ---------------------------------------------------------------
	QVector<LibraryFolder> folders() const { return m_folders; }
	const LibraryFolder *folder(const QString &path) const;
	bool addFolder(const QString &path, bool recursive, QString *error = nullptr);
	// Library only: the folder's assets (and their tags and notes) leave the
	// index. Nothing on disk is touched.
	bool removeFolder(const QString &path, int *removedAssets = nullptr, QString *error = nullptr);
	// Re-reads every folder (new / missing / changed files) and checks
	// standalone files. Only the library's own folders are read.
	void rescan();
	void rescanFolder(const QString &path);
	int assetCountIn(const QString &folderPath) const;

	// Assets ----------------------------------------------------------------
	int count() const { return int(m_assets.size()); }
	QVector<Asset> assets() const;
	// Pointer stays valid until the library is next modified.
	const Asset *find(const QString &id) const;
	QString idForPath(const QString &path) const;
	// Sorted by file name (natural order), then path.
	QVector<Asset> search(const AssetQuery &query) const;
	FilterCounts counts(const QString &folder = QString()) const;
	QStringList allTags() const;

	bool setTags(const QString &id, const QStringList &tags);
	bool setFavorite(const QString &id, bool favorite);
	bool setNote(const QString &id, const QString &note);

	// Points an asset at a new file (non-destructive: nothing on disk moves).
	// User data is kept. Returns the asset's new id (the id follows the path),
	// or an empty string with *error set.
	QString relink(const QString &id, const QString &newPath, QString *error = nullptr);
	// Maps every missing asset below oldRoot to newRoot + its relative path,
	// when that file exists. Library folders that pointed at a vanished
	// oldRoot follow to newRoot.
	RelinkReport relinkFolder(const QString &oldRoot, const QString &newRoot);
	// The ancestor folder of the asset's old path whose contents appear to
	// have moved to newRoot (the relative path exists there); empty if none.
	QString detectRelinkRoot(const QString &id, const QString &newRoot) const;

	void applyProbe(const ProbeResult &result);
	// Emits pending assetsChanged() immediately.
	void flushChanges();

	// Helpers -----------------------------------------------------------------
	static QString cleanPath(const QString &path);     // absolute, '/' separators
	static QString normalizedKey(const QString &path); // cleanPath, case-folded on Windows
	static QString makeId(const QString &path);        // 16 hex chars of SHA-1(normalizedKey)
	static AssetKind kindForPath(const QString &path); // by extension
	static bool isSupportedFile(const QString &path);
	static bool needsProbe(AssetKind kind);
	static QStringList extensions(AssetKind kind);
	static QStringList allExtensions();
	static QString kindName(AssetKind kind);  // "image", "video", "audio", "overlay", "other"
	static QString kindLabel(AssetKind kind); // "Image", "Video", ...
	static AssetKind kindFromName(const QString &name);

signals:
	void foldersChanged();
	void assetsAdded(const QStringList &ids);
	void assetsRemoved(const QStringList &ids);
	// Metadata, tags, favourite, note, missing / changed state. Coalesced.
	void assetsChanged(const QStringList &ids);
	void assetRelinked(const QString &oldId, const QString &newId);
	void scanStarted(const QString &folder);
	void scanFinished(const spindle::assets::ScanSummary &summary);
	void scanningChanged(bool scanning);
	void saveFailed(const QString &error);

private:
	struct ScanTask {
		QString root; // empty: stat the standalone files only
		bool recursive = true;
		QStringList known;
	};

	void markDirty();
	void queueChanged(const QStringList &ids);
	void queueChanged(const QString &id);
	void requestScan(const QString &root);
	void requestStandaloneCheck();
	ScanTask makeTask(const QString &root) const;
	void pumpScans();
	void stopScanThread();
	void mergeScan(const ScanOutcome &outcome);
	LibraryFolder *folderRecord(const QString &path);
	QString coveringFolder(const QString &path, const QString &excludeKey = QString()) const;
	QString uniqueId(const QString &key) const;
	void insertAsset(const Asset &asset);
	void eraseAsset(const QString &id);
	QString keyOf(const QString &id) const { return m_keyById.value(id); }

	QString m_storageDir;
	QVector<LibraryFolder> m_folders;
	QHash<QString, Asset> m_assets;     // id -> asset
	QHash<QString, QString> m_idByKey;  // normalized path -> id
	QHash<QString, QString> m_keyById;  // id -> normalized path
	bool m_dirty = false;
	bool m_backupBeforeSave = false; // library.json was unreadable or newer: keep a copy before overwriting
	bool m_blocking = false;
	QTimer m_saveTimer;
	QTimer m_changeTimer;
	QSet<QString> m_pendingChanged;

	QVector<ScanTask> m_scanQueue;
	bool m_scanRunning = false;
	quint64 m_scanEpoch = 0; // bumped when scans are cancelled; stale queued results are dropped
	std::thread m_scanThread;
	std::shared_ptr<std::atomic_bool> m_cancelScan;
};

} // namespace spindle::assets

Q_DECLARE_METATYPE(spindle::assets::ProbeResult)
Q_DECLARE_METATYPE(spindle::assets::ScanSummary)

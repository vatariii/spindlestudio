// SPDX-License-Identifier: GPL-2.0-or-later
#include "assets/AssetsSelfTest.hpp"

#include "assets/AssetLibrary.hpp"
#include "assets/MetadataWorker.hpp"
#include "core/Log.hpp"

#include <QColor>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLinearGradient>
#include <QMap>
#include <QPainter>
#include <QSaveFile>
#include <QThread>
#include <QTimer>

#include <cmath>
#include <memory>

namespace spindle::assets {

namespace {

constexpr double kPi = 3.14159265358979323846;

class Checker {
public:
	explicit Checker(QStringList *out) : m_out(out) {}

	bool check(bool ok, const QString &name, const QString &detail = QString())
	{
		QString line = (ok ? QStringLiteral("PASS ") : QStringLiteral("FAIL ")) + name;
		if (!detail.isEmpty())
			line += QStringLiteral(": ") + detail;
		emitLine(line, !ok);
		if (ok)
			++m_passed;
		else
			++m_failed;
		return ok;
	}

	void info(const QString &text) { emitLine(QStringLiteral("INFO ") + text, false); }
	void skip(const QString &name, const QString &why)
	{
		emitLine(QStringLiteral("SKIP ") + name + QStringLiteral(": ") + why, false);
	}
	int passed() const { return m_passed; }
	int failed() const { return m_failed; }

private:
	void emitLine(const QString &line, bool warn)
	{
		if (m_out)
			m_out->append(line);
		if (warn)
			log::warn("[assets-selftest] %s", line.toUtf8().constData());
		else
			log::info("[assets-selftest] %s", line.toUtf8().constData());
	}

	QStringList *m_out;
	int m_passed = 0;
	int m_failed = 0;
};

// Fixtures ------------------------------------------------------------------------------

bool saveImage(const QImage &image, const QString &path, const char *format, int quality = -1)
{
	QSaveFile f(path);
	if (!f.open(QIODevice::WriteOnly))
		return false;
	if (!image.save(&f, format, quality))
		return false;
	return f.commit();
}

bool writeText(const QString &path, const QByteArray &text)
{
	QSaveFile f(path);
	if (!f.open(QIODevice::WriteOnly))
		return false;
	if (f.write(text) != text.size())
		return false;
	return f.commit();
}

// 16-bit PCM sine, little endian.
bool writeWav(const QString &path, int sampleRate, int channels, int frames, double hz)
{
	QSaveFile f(path);
	if (!f.open(QIODevice::WriteOnly))
		return false;
	const quint32 dataBytes = quint32(frames) * quint32(channels) * 2u;
	QDataStream s(&f);
	s.setByteOrder(QDataStream::LittleEndian);
	s.writeRawData("RIFF", 4);
	s << quint32(36u + dataBytes);
	s.writeRawData("WAVEfmt ", 8);
	s << quint32(16) << quint16(1) << quint16(channels) << quint32(sampleRate)
	  << quint32(sampleRate * channels * 2) << quint16(channels * 2) << quint16(16);
	s.writeRawData("data", 4);
	s << dataBytes;
	const double amplitude = 32767.0 * 0.1; // -20 dBFS
	for (int i = 0; i < frames; ++i) {
		const double t = double(i) / double(sampleRate);
		const qint16 v = qint16(std::lround(amplitude * std::sin(2.0 * kPi * hz * t)));
		for (int c = 0; c < channels; ++c)
			s << v;
	}
	return s.status() == QDataStream::Ok && f.commit();
}

bool makeFixtures(const QString &media, QString *error)
{
	auto fail = [error](const QString &what) {
		*error = what;
		return false;
	};
	if (!QDir().mkpath(media + QStringLiteral("/sub")))
		return fail(QStringLiteral("could not create the fixture folders"));

	// 64x32 overlay with transparent margins (PNG colour type 6).
	QImage overlay(64, 32, QImage::Format_ARGB32);
	overlay.fill(Qt::transparent);
	{
		QPainter p(&overlay);
		p.fillRect(8, 8, 48, 16, QColor(0xC3, 0xB1, 0xF2));
	}
	if (!saveImage(overlay, media + QStringLiteral("/overlay.png"), "PNG"))
		return fail(QStringLiteral("overlay.png"));

	// 800x600 opaque JPEG: large enough for the thumbnail to be scaled down.
	QImage photo(800, 600, QImage::Format_RGB32);
	{
		QPainter p(&photo);
		QLinearGradient g(0, 0, 800, 600);
		g.setColorAt(0.0, QColor(0x16, 0x17, 0x1F));
		g.setColorAt(1.0, QColor(0x9F, 0x94, 0xEE));
		p.fillRect(photo.rect(), g);
	}
	if (!saveImage(photo, media + QStringLiteral("/photo.jpg"), "JPG", 90))
		return fail(QStringLiteral("photo.jpg"));

	QImage nested(16, 16, QImage::Format_RGB32);
	nested.fill(QColor(0x62, 0xD2, 0xA2));
	if (!saveImage(nested, media + QStringLiteral("/sub/nested.png"), "PNG"))
		return fail(QStringLiteral("sub/nested.png"));
	// A valid image that must be skipped because its name starts with a dot.
	if (!saveImage(nested, media + QStringLiteral("/.hidden.png"), "PNG"))
		return fail(QStringLiteral(".hidden.png"));

	if (!writeWav(media + QStringLiteral("/tone.wav"), 48000, 2, 48000, 440.0))
		return fail(QStringLiteral("tone.wav"));

	const QByteArray html =
		"<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\"><title>Spindle overlay test</title></head>\n"
		"<body style=\"margin:0;background:transparent;font-family:sans-serif;color:#EEEBF5\">"
		"<div style=\"position:absolute;left:48px;bottom:48px;font-size:48px\">Overlay test</div>"
		"</body></html>\n";
	if (!writeText(media + QStringLiteral("/card.html"), html))
		return fail(QStringLiteral("card.html"));
	if (!writeText(media + QStringLiteral("/notes.txt"), "Not an asset: the library must ignore this file.\n"))
		return fail(QStringLiteral("notes.txt"));
	return true;
}

// Snapshot of every file below a folder: size, modification time, SHA-256.

struct FileState {
	qint64 size = 0;
	qint64 modifiedMs = 0;
	QByteArray sha256;
};

using Snapshot = QMap<QString, FileState>; // relative path -> state

Snapshot takeSnapshot(const QString &root)
{
	Snapshot snap;
	const QDir base(root);
	QDirIterator it(root, QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
			QDirIterator::Subdirectories);
	while (it.hasNext()) {
		const QString path = it.next();
		const QFileInfo fi(path);
		FileState st;
		st.size = fi.size();
		st.modifiedMs = fi.lastModified().toMSecsSinceEpoch();
		QFile f(path);
		if (f.open(QIODevice::ReadOnly)) {
			QCryptographicHash hash(QCryptographicHash::Sha256);
			if (hash.addData(&f))
				st.sha256 = hash.result();
		}
		snap.insert(base.relativeFilePath(path), st);
	}
	return snap;
}

QString compareSnapshots(const Snapshot &before, const Snapshot &after)
{
	QStringList problems;
	for (auto it = before.cbegin(); it != before.cend(); ++it) {
		const auto other = after.constFind(it.key());
		if (other == after.cend()) {
			problems.append(it.key() + QStringLiteral(" deleted"));
			continue;
		}
		if (other->size != it->size || other->sha256 != it->sha256)
			problems.append(it.key() + QStringLiteral(" content changed"));
		else if (other->modifiedMs != it->modifiedMs)
			problems.append(it.key() + QStringLiteral(" modification time changed"));
	}
	for (auto it = after.cbegin(); it != after.cend(); ++it)
		if (!before.contains(it.key()))
			problems.append(it.key() + QStringLiteral(" added"));
	return problems.join(QStringLiteral(", "));
}

// Antivirus or indexing services can hold a new file for a moment.
bool renameWithRetry(const QString &from, const QString &to)
{
	for (int attempt = 0; attempt < 30; ++attempt) {
		if (QDir().rename(from, to))
			return true;
		QThread::msleep(100);
	}
	return false;
}

QString firstDifference(const Asset &a, const Asset &b)
{
	if (a.id != b.id)
		return QStringLiteral("id");
	if (a.path != b.path)
		return QStringLiteral("path");
	if (a.root != b.root)
		return QStringLiteral("root");
	if (a.kind != b.kind)
		return QStringLiteral("kind");
	if (a.size != b.size)
		return QStringLiteral("size");
	if (a.modifiedMs != b.modifiedMs)
		return QStringLiteral("modified");
	if (a.addedMs != b.addedMs)
		return QStringLiteral("added");
	if (a.width != b.width || a.height != b.height)
		return QStringLiteral("dimensions");
	if (a.durationMs != b.durationMs)
		return QStringLiteral("duration");
	if (a.hasAlpha != b.hasAlpha)
		return QStringLiteral("alpha");
	if (a.hasCoverArt != b.hasCoverArt)
		return QStringLiteral("cover art");
	if (a.videoCodec != b.videoCodec || a.audioCodec != b.audioCodec)
		return QStringLiteral("codec");
	if (a.audioChannels != b.audioChannels)
		return QStringLiteral("channels");
	if (a.tags != b.tags)
		return QStringLiteral("tags");
	if (a.favorite != b.favorite)
		return QStringLiteral("favorite");
	if (a.note != b.note)
		return QStringLiteral("note");
	if (a.missing != b.missing)
		return QStringLiteral("missing");
	if (a.cloudOnly != b.cloudOnly)
		return QStringLiteral("cloudOnly");
	if (a.probe != b.probe || a.probeError != b.probeError || a.probedMtimeMs != b.probedMtimeMs)
		return QStringLiteral("probe state");
	return QString();
}

QStringList idsOf(const QVector<Asset> &assets)
{
	QStringList ids;
	for (const Asset &a : assets)
		ids.append(a.id);
	return ids;
}

QString yesNo(bool value)
{
	return value ? QStringLiteral("yes") : QStringLiteral("no");
}

QString names(const QVector<Asset> &assets)
{
	QStringList out;
	for (const Asset &a : assets)
		out.append(a.fileName());
	return out.join(QStringLiteral(", "));
}

} // namespace

bool runAssetsSelfTests(const QString &scratchDir, QStringList *out)
{
	Checker t(out);
	const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
	const QString runName = QStringLiteral("assets-selftest-") + stamp;
	const QString scratch = AssetLibrary::cleanPath(scratchDir);
	if (scratch.isEmpty() || !QDir().mkpath(scratch)) {
		t.check(false, QStringLiteral("setup"), QStringLiteral("no usable scratch folder"));
		return false;
	}
	const QString run = scratch + QLatin1Char('/') + runName;
	if (QFileInfo::exists(run) || !QDir().mkdir(run)) {
		t.check(false, QStringLiteral("setup"), QStringLiteral("could not create %1").arg(runName));
		return false;
	}
	const QString media = run + QStringLiteral("/media");
	const QString moved = run + QStringLiteral("/media-moved");
	const QString store = run + QStringLiteral("/store");
	t.info(QStringLiteral("fixtures in <scratch>/%1").arg(runName));

	QString error;
	const bool fixturesMade = makeFixtures(media, &error);
	const QString fixtureDetail =
		fixturesMade ? QStringLiteral("7 files generated") : QString(QStringLiteral("could not write ") + error);
	if (!t.check(fixturesMade, QStringLiteral("fixtures"), fixtureDetail))
		return false;
	QDir().mkpath(store);
	const Snapshot before = takeSnapshot(media);

	// Helpers ------------------------------------------------------------------------------
	t.check(AssetLibrary::kindForPath(QStringLiteral("a/b.WEBM")) == AssetKind::Video &&
			AssetLibrary::kindForPath(QStringLiteral("x.opus")) == AssetKind::Audio &&
			AssetLibrary::kindForPath(QStringLiteral("x.htm")) == AssetKind::Overlay &&
			AssetLibrary::kindForPath(QStringLiteral("x.tga")) == AssetKind::Image &&
			AssetLibrary::kindForPath(QStringLiteral("x.txt")) == AssetKind::Other &&
			AssetLibrary::kindForPath(QStringLiteral(".png")) == AssetKind::Other,
		QStringLiteral("kind by extension"));
	{
		const QString p = media + QStringLiteral("/overlay.png");
		bool stable = AssetLibrary::makeId(p) == AssetLibrary::makeId(QDir::toNativeSeparators(p)) &&
			      AssetLibrary::makeId(p).size() == 16;
#ifdef Q_OS_WIN
		stable = stable && AssetLibrary::makeId(p) == AssetLibrary::makeId(p.toUpper());
#endif
		t.check(stable, QStringLiteral("stable ids"), QStringLiteral("id follows the normalized path"));
	}

	const QString overlayPath = media + QStringLiteral("/overlay.png");
	const QString photoPath = media + QStringLiteral("/photo.jpg");
	const QString nestedPath = media + QStringLiteral("/sub/nested.png");
	const QString wavPath = media + QStringLiteral("/tone.wav");
	const QString htmlPath = media + QStringLiteral("/card.html");
	const QString renamedPhoto = media + QStringLiteral("/photo-renamed.jpg");

	auto lib = std::make_unique<AssetLibrary>(store);
	lib->setBlockingScans(true);
	t.check(lib->load(&error) && lib->count() == 0, QStringLiteral("empty library"), error);

	// Folders ---------------------------------------------------------------------------------
	// (Each step runs before its check: argument evaluation order is unspecified.)
	const bool addedFlat = lib->addFolder(media, false, &error);
	t.check(addedFlat && lib->count() == 4, QStringLiteral("index folder only"),
		QStringLiteral("%1 asset(s), expected 4").arg(lib->count()));
	t.check(lib->idForPath(nestedPath).isEmpty(), QStringLiteral("subfolder not read without recursion"));
	int removed = -1;
	const bool removedFlat = lib->removeFolder(media, &removed, &error);
	t.check(removedFlat && removed == 4 && lib->count() == 0, QStringLiteral("remove folder from library"),
		QStringLiteral("%1 reference(s) dropped").arg(removed));
	const bool addedDeep = lib->addFolder(media, true, &error);
	t.check(addedDeep && lib->count() == 5, QStringLiteral("index with subfolders"),
		QStringLiteral("%1 asset(s), expected 5").arg(lib->count()));
	t.check(lib->idForPath(media + QStringLiteral("/.hidden.png")).isEmpty() &&
			lib->idForPath(media + QStringLiteral("/notes.txt")).isEmpty(),
		QStringLiteral("dot files and unsupported files skipped"));
	{
		QString e1, e2, e3, e4;
		const bool r1 = lib->addFolder(media, true, &e1);
		const bool r2 = lib->addFolder(media + QStringLiteral("/sub"), true, &e2);
		const bool r3 = lib->addFolder(store, true, &e3);
		const bool r4 = lib->addFolder(run + QStringLiteral("/does-not-exist"), true, &e4);
		t.check(!r1 && !r2 && !r3 && !r4 && !e1.isEmpty() && !e2.isEmpty() && !e3.isEmpty() && !e4.isEmpty(),
			QStringLiteral("invalid folders refused"), QStringLiteral("duplicate, nested, own data, not found"));
	}
	const QString overlayId = lib->idForPath(overlayPath);
	const QString photoId = lib->idForPath(photoPath);
	const QString nestedId = lib->idForPath(nestedPath);
	const QString wavId = lib->idForPath(wavPath);
	const QString htmlId = lib->idForPath(htmlPath);
	if (!t.check(!overlayId.isEmpty() && !photoId.isEmpty() && !nestedId.isEmpty() && !wavId.isEmpty() &&
			     !htmlId.isEmpty(),
		     QStringLiteral("every fixture indexed")))
		return false;
	{
		const bool kinds = lib->find(overlayId)->kind == AssetKind::Image &&
				   lib->find(photoId)->kind == AssetKind::Image &&
				   lib->find(nestedId)->kind == AssetKind::Image &&
				   lib->find(wavId)->kind == AssetKind::Audio && lib->find(htmlId)->kind == AssetKind::Overlay;
		t.check(kinds, QStringLiteral("kinds"), QStringLiteral("png/jpg image, wav audio, html overlay"));
		t.check(lib->find(htmlId)->probe == ProbeState::Ok && lib->find(overlayId)->probe == ProbeState::Pending,
			QStringLiteral("probe states"), QStringLiteral("overlay needs no probe, images do"));
		t.check(lib->find(overlayId)->size == QFileInfo(overlayPath).size() &&
				lib->find(overlayId)->root == AssetLibrary::cleanPath(media) &&
				lib->find(nestedId)->root == AssetLibrary::cleanPath(media),
			QStringLiteral("size and folder recorded"));
	}

	// Metadata --------------------------------------------------------------------------------
	for (const QString &id : {overlayId, photoId, nestedId, wavId}) {
		const ProbeResult r = MetadataWorker::probe(*lib->find(id));
		lib->applyProbe(r);
	}
	{
		const Asset &o = *lib->find(overlayId);
		t.check(o.probe == ProbeState::Ok && o.width == 64 && o.height == 32 && o.hasAlpha,
			QStringLiteral("PNG size and alpha"),
			QStringLiteral("%1x%2, alpha %3").arg(o.width).arg(o.height).arg(yesNo(o.hasAlpha)));
		const Asset &p = *lib->find(photoId);
		t.check(p.probe == ProbeState::Ok && p.width == 800 && p.height == 600 && !p.hasAlpha,
			QStringLiteral("JPEG size, no alpha"),
			QStringLiteral("%1x%2, alpha %3").arg(p.width).arg(p.height).arg(yesNo(p.hasAlpha)));
		const Asset &n = *lib->find(nestedId);
		t.check(n.probe == ProbeState::Ok && n.width == 16 && n.height == 16 && !n.hasAlpha,
			QStringLiteral("opaque PNG, no alpha"),
			QStringLiteral("%1x%2, alpha %3").arg(n.width).arg(n.height).arg(yesNo(n.hasAlpha)));
		const Asset &w = *lib->find(wavId);
		const QString wavError = w.probeError.isEmpty() ? QString() : QString(QStringLiteral(" / ") + w.probeError);
		t.check(w.probe == ProbeState::Ok && qAbs(w.durationMs - 1000) <= 50 && w.audioChannels == 2 &&
				w.width == 0 && !w.audioCodec.isEmpty(),
			QStringLiteral("WAV duration and channels (FFmpeg)"),
			QStringLiteral("%1 ms, %2 channel(s), %3%4")
				.arg(w.durationMs)
				.arg(w.audioChannels)
				.arg(w.audioCodec, wavError));
	}
	{
		Asset ghost = *lib->find(photoId);
		ghost.path = media + QStringLiteral("/not-there.jpg");
		const ProbeResult r = MetadataWorker::probe(ghost);
		t.check(r.notFound && !r.ok, QStringLiteral("probe of a missing file"), r.error);
	}

	// Thumbnails (synchronous) ---------------------------------------------------------------------
	{
		QString why;
		const QImage big = MetadataWorker::thumbnail(*lib->find(photoId), MetadataWorker::kThumbMaxSide,
							     MetadataWorker::kThumbTimeoutMs, &why);
		t.check(!big.isNull() && big.width() == 320 && big.height() == 240, QStringLiteral("image thumbnail scaled"),
			big.isNull() ? why : QStringLiteral("%1x%2").arg(big.width()).arg(big.height()));
		const QImage small = MetadataWorker::thumbnail(*lib->find(overlayId), MetadataWorker::kThumbMaxSide,
							       MetadataWorker::kThumbTimeoutMs, &why);
		t.check(!small.isNull() && small.size() == QSize(64, 32) && !small.hasAlphaChannel(),
			QStringLiteral("alpha thumbnail on checkerboard, not enlarged"),
			small.isNull() ? why : QStringLiteral("%1x%2").arg(small.width()).arg(small.height()));
		why.clear();
		const QImage none = MetadataWorker::thumbnail(*lib->find(wavId), MetadataWorker::kThumbMaxSide,
							      MetadataWorker::kThumbTimeoutMs, &why);
		t.check(none.isNull() && !why.isEmpty(), QStringLiteral("audio without cover has no thumbnail"), why);
	}

	// Worker queue, caches, async signals -----------------------------------------------------------
	if (!QCoreApplication::instance()) {
		t.skip(QStringLiteral("worker queue"), QStringLiteral("no QCoreApplication"));
	} else {
		MetadataWorker worker(store + QStringLiteral("/thumbs"));
		QEventLoop loop;
		QImage overlayThumb;
		QString wavFailure;
		bool overlayDone = false;
		bool wavDone = false;
		int probes = 0;
		bool probeOk = false;
		auto maybeQuit = [&]() {
			if (overlayDone && wavDone && probes > 0)
				loop.quit();
		};
		QObject::connect(&worker, &MetadataWorker::thumbnailReady, &loop,
				 [&](const QString &id, const QImage &image) {
					 if (id == overlayId) {
						 overlayThumb = image;
						 overlayDone = true;
					 }
					 maybeQuit();
				 });
		QObject::connect(&worker, &MetadataWorker::thumbnailFailed, &loop,
				 [&](const QString &id, const QString &reason) {
					 if (id == overlayId)
						 overlayDone = true;
					 if (id == wavId) {
						 wavFailure = reason;
						 wavDone = true;
					 }
					 maybeQuit();
				 });
		QObject::connect(&worker, &MetadataWorker::probed, &loop, [&](const ProbeResult &r) {
			if (r.id == wavId) {
				++probes;
				probeOk = r.ok;
				lib->applyProbe(r);
			}
			maybeQuit();
		});
		QTimer::singleShot(20000, &loop, &QEventLoop::quit);
		worker.requestThumbnail(*lib->find(overlayId), 2);
		worker.requestThumbnail(*lib->find(wavId), 1);
		worker.requestProbe(*lib->find(wavId), 0);
		loop.exec();

		const Asset &o = *lib->find(overlayId);
		const QString diskFile = worker.cacheDir() + QLatin1Char('/') +
					 MetadataWorker::thumbKey(o.id, o.modifiedMs) + QStringLiteral(".jpg");
		t.check(!overlayThumb.isNull(), QStringLiteral("worker thumbnail delivered"));
		t.check(!worker.cachedThumbnail(o).isNull(), QStringLiteral("memory thumbnail cache"));
		t.check(QFileInfo(diskFile).isFile(), QStringLiteral("disk thumbnail cache"),
			QStringLiteral("<store>/thumbs/<id>-<mtime>.jpg"));
		t.check(wavDone && !wavFailure.isEmpty() && worker.thumbnailUnavailable(*lib->find(wavId)),
			QStringLiteral("failed thumbnail remembered"), wavFailure);
		t.check(probes == 1 && probeOk, QStringLiteral("worker probe delivered"));
		const quint64 g1 = worker.generation();
		const quint64 g2 = worker.beginGeneration();
		t.check(g2 == g1 + 1 && worker.pendingJobs() <= MetadataWorker::kMaxThreads,
			QStringLiteral("new generation drops queued jobs"));
	}

	// Tags, favourite, note, search ---------------------------------------------------------------------
	lib->setTags(overlayId, {QStringLiteral("Lower Third"), QStringLiteral("#brand"), QStringLiteral("BRAND"),
				 QStringLiteral("  ")});
	lib->setFavorite(overlayId, true);
	lib->setNote(photoId, QStringLiteral("Backdrop for the intro"));
	t.check(lib->find(overlayId)->tags == QStringList({QStringLiteral("Lower Third"), QStringLiteral("brand")}),
		QStringLiteral("tags normalized"), lib->find(overlayId)->tags.join(QStringLiteral(", ")));
	{
		AssetQuery q;
		q.text = QStringLiteral("#brand");
		const QVector<Asset> byTag = lib->search(q);
		q = AssetQuery();
		q.tags = {QStringLiteral("lower")};
		const QVector<Asset> byTagPrefix = lib->search(q);
		q = AssetQuery();
		q.favoritesOnly = true;
		const QVector<Asset> favorites = lib->search(q);
		q = AssetQuery();
		q.kind = AssetKind::Image;
		const QVector<Asset> images = lib->search(q);
		q = AssetQuery();
		q.text = QStringLiteral("BACKDROP");
		const QVector<Asset> byNote = lib->search(q);
		q = AssetQuery();
		q.folder = media + QStringLiteral("/sub");
		const QVector<Asset> inSub = lib->search(q);
		q = AssetQuery();
		q.kind = AssetKind::Audio;
		q.text = QStringLiteral("tone");
		const QVector<Asset> audio = lib->search(q);
		t.check(idsOf(byTag) == QStringList{overlayId}, QStringLiteral("search #tag"), names(byTag));
		t.check(idsOf(byTagPrefix) == QStringList{overlayId}, QStringLiteral("search tag prefix"), names(byTagPrefix));
		t.check(idsOf(favorites) == QStringList{overlayId}, QStringLiteral("search favourites"), names(favorites));
		t.check(images.size() == 3, QStringLiteral("search kind"), names(images));
		t.check(idsOf(byNote) == QStringList{photoId}, QStringLiteral("search note text"), names(byNote));
		t.check(idsOf(inSub) == QStringList{nestedId}, QStringLiteral("search folder"), names(inSub));
		t.check(idsOf(audio) == QStringList{wavId}, QStringLiteral("search kind and text"), names(audio));
		const FilterCounts c = lib->counts();
		t.check(c.all == 5 && c.images == 3 && c.audio == 1 && c.overlays == 1 && c.video == 0 && c.favorites == 1 &&
				c.missing == 0,
			QStringLiteral("filter counts"));
	}

	// JSON round trip --------------------------------------------------------------------------------------
	if (!t.check(lib->save(&error), QStringLiteral("save"), error))
		return false;
	{
		QFile f(lib->libraryFile());
		QJsonParseError parseError;
		const QJsonDocument doc =
			f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll(), &parseError) : QJsonDocument();
		const QJsonObject root = doc.object();
		t.check(doc.isObject() && root.value(QStringLiteral("schema")).toInt() == AssetLibrary::kSchemaVersion &&
				root.value(QStringLiteral("assets")).toArray().size() == 5 &&
				root.value(QStringLiteral("folders")).toArray().size() == 1,
			QStringLiteral("library.json readable"));
	}
	const QVector<Asset> savedAssets = lib->assets();
	const QVector<LibraryFolder> savedFolders = lib->folders();
	lib.reset();

	lib = std::make_unique<AssetLibrary>(store);
	lib->setBlockingScans(true);
	t.check(lib->load(&error), QStringLiteral("reload"), error);
	{
		QString diff;
		if (lib->count() != savedAssets.size())
			diff = QStringLiteral("%1 asset(s) instead of %2").arg(lib->count()).arg(savedAssets.size());
		for (const Asset &a : savedAssets) {
			if (!diff.isEmpty())
				break;
			const Asset *b = lib->find(a.id);
			if (!b)
				diff = a.fileName() + QStringLiteral(" lost");
			else if (const QString d = firstDifference(a, *b); !d.isEmpty())
				diff = a.fileName() + QStringLiteral(": ") + d;
		}
		const QVector<LibraryFolder> folders = lib->folders();
		if (diff.isEmpty() && (folders.size() != savedFolders.size() || folders.isEmpty() ||
				       folders.first().path != savedFolders.first().path ||
				       folders.first().recursive != savedFolders.first().recursive))
			diff = QStringLiteral("folder record");
		t.check(diff.isEmpty(), QStringLiteral("JSON round trip"), diff.isEmpty() ? QStringLiteral("identical") : diff);
	}

	// A damaged library file is kept as a backup, never silently lost.
	{
		const QString damagedStore = run + QStringLiteral("/store-damaged");
		QDir().mkpath(damagedStore);
		const QByteArray damaged = "{ \"schema\": 1, \"assets\": [ this is not json";
		writeText(damagedStore + QStringLiteral("/library.json"), damaged);
		AssetLibrary broken(damagedStore);
		QString loadError;
		const bool loaded = broken.load(&loadError);
		const bool saved = broken.save();
		const QStringList backups =
			QDir(damagedStore).entryList({QStringLiteral("library.backup-*.json")}, QDir::Files);
		QByteArray backupBytes;
		if (!backups.isEmpty()) {
			QFile b(damagedStore + QLatin1Char('/') + backups.first());
			if (b.open(QIODevice::ReadOnly))
				backupBytes = b.readAll();
		}
		t.check(!loaded && !loadError.isEmpty() && saved && backups.size() == 1 && backupBytes == damaged,
			QStringLiteral("damaged library backed up"));
	}

	// Missing detection after a rename ---------------------------------------------------------------------
	if (!t.check(renameWithRetry(photoPath, renamedPhoto), QStringLiteral("rename fixture")))
		return false;
	lib->rescan();
	const QString renamedId = lib->idForPath(renamedPhoto);
	{
		const Asset *old = lib->find(photoId);
		AssetQuery q;
		q.missingOnly = true;
		const QVector<Asset> missing = lib->search(q);
		t.check(old && old->missing && !renamedId.isEmpty() && lib->count() == 6 && lib->counts().missing == 1 &&
				idsOf(missing) == QStringList{photoId},
			QStringLiteral("missing detected after rename"),
			QStringLiteral("%1 record(s), %2 missing").arg(lib->count()).arg(lib->counts().missing));
	}

	// Relink: the renamed file is already indexed, so the records merge.
	{
		const QString newId = lib->relink(photoId, renamedPhoto, &error);
		const Asset *a = lib->find(newId);
		t.check(newId == renamedId && a && !lib->find(photoId) && a->note == QStringLiteral("Backdrop for the intro") &&
				!a->missing && lib->count() == 5 && lib->counts().missing == 0,
			QStringLiteral("relink keeps user data"), newId.isEmpty() ? error : QString());
	}

	// The whole folder moves ------------------------------------------------------------------------------------
	if (!t.check(renameWithRetry(media, moved), QStringLiteral("move fixture folder")))
		return false;
	lib->rescan();
	{
		const LibraryFolder *f = lib->folder(media);
		t.check(f && f->missing && lib->counts().missing == 5, QStringLiteral("moved folder detected"),
			QStringLiteral("%1 missing").arg(lib->counts().missing));
		const QString detected = lib->detectRelinkRoot(overlayId, moved);
		t.check(detected == AssetLibrary::cleanPath(media), QStringLiteral("relink root detected"));
	}
	{
		const RelinkReport report = lib->relinkFolder(media, moved);
		AssetQuery q;
		q.text = QStringLiteral("#brand");
		const QVector<Asset> tagged = lib->search(q);
		const Asset *photo = lib->find(lib->idForPath(moved + QStringLiteral("/photo-renamed.jpg")));
		const Asset *nested = lib->find(lib->idForPath(moved + QStringLiteral("/sub/nested.png")));
		t.check(report.relinked == 5 && report.notFound == 0, QStringLiteral("relink folder"),
			QStringLiteral("%1 relinked, %2 not found").arg(report.relinked).arg(report.notFound));
		t.check(lib->folder(moved) && !lib->folder(media) && !lib->folder(moved)->missing,
			QStringLiteral("library folder follows the move"));
		t.check(lib->counts().missing == 0 && tagged.size() == 1 && tagged.first().favorite &&
				tagged.first().path.startsWith(AssetLibrary::cleanPath(moved) + QLatin1Char('/')) && photo &&
				photo->note == QStringLiteral("Backdrop for the intro") && nested &&
				nested->root == AssetLibrary::cleanPath(moved),
			QStringLiteral("relinked assets keep tags, favourite and note"));

		int added = 0;
		const QMetaObject::Connection c =
			QObject::connect(lib.get(), &AssetLibrary::scanFinished,
					 [&added](const ScanSummary &s) { added += s.added; });
		lib->rescan();
		QObject::disconnect(c);
		t.check(added == 0 && lib->count() == 5 && lib->counts().missing == 0,
			QStringLiteral("rescan after relink is clean"));
	}

	// Removal is library-only ------------------------------------------------------------------------------------
	{
		int dropped = -1;
		const bool ok = lib->removeFolder(moved, &dropped, &error);
		t.check(ok && dropped == 5 && lib->count() == 0 && QFileInfo(moved + QStringLiteral("/overlay.png")).isFile(),
			QStringLiteral("remove folder keeps files"), QStringLiteral("%1 reference(s) dropped").arg(dropped));
	}
	lib->save();
	lib.reset();

	// Nothing on disk was changed, added or deleted ------------------------------------------------------------
	bool restored = renameWithRetry(moved, media);
	restored = restored && renameWithRetry(renamedPhoto, photoPath);
	if (t.check(restored, QStringLiteral("restore fixture names"))) {
		const QString diff = compareSnapshots(before, takeSnapshot(media));
		t.check(diff.isEmpty(), QStringLiteral("no fixture changed, added or deleted"),
			diff.isEmpty() ? QStringLiteral("%1 files identical (size, time, SHA-256)").arg(before.size()) : diff);
	}

	const bool allPassed = t.failed() == 0;
	t.info(QStringLiteral("assets self-test: %1 passed, %2 failed").arg(t.passed()).arg(t.failed()));
	if (allPassed) {
		// Only the folder this run created (unique name, created above).
		if (QFileInfo(run).fileName() == runName && run.startsWith(scratch + QLatin1Char('/')))
			QDir(run).removeRecursively();
	} else {
		t.info(QStringLiteral("fixtures kept in <scratch>/%1 for inspection").arg(runName));
	}
	return allPassed;
}

} // namespace spindle::assets

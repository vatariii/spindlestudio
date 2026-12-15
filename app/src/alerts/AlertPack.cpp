// SPDX-License-Identifier: GPL-2.0-or-later
#include "alerts/AlertPack.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

#include <cmath>
#include <cstring>

namespace spindle::alerts {

namespace {

constexpr qint64 kMaxVideoBytes = 512ll * 1024 * 1024;
constexpr qint64 kMaxAudioBytes = 128ll * 1024 * 1024;
constexpr qint64 kHeaderRead = 2ll * 1024 * 1024; // container headers live at the start
constexpr qint64 kMp3Read = 32ll * 1024 * 1024;

quint64 be(const uchar *p, int n)
{
	quint64 v = 0;
	for (int i = 0; i < n; ++i)
		v = (v << 8) | p[i];
	return v;
}

// --- WebM / Matroska (EBML) -------------------------------------------------------------

struct Ebml {
	const uchar *data;
	qint64 size;
	bool done = false;
	// results
	QString docType;
	quint64 timecodeScale = 1000000;
	double duration = -1; // in timecode units
	bool haveVideo = false;
	int width = 0, height = 0;
	bool alpha = false;
	QString codec;
	// current track
	quint64 trackType = 0;
	QString trackCodec;
	int trackW = 0, trackH = 0;
	bool trackAlpha = false;
};

bool readId(const Ebml &e, qint64 &pos, quint32 *id)
{
	if (pos >= e.size)
		return false;
	const uchar b = e.data[pos];
	int len = 0;
	for (int i = 0; i < 4; ++i)
		if (b & (0x80 >> i)) {
			len = i + 1;
			break;
		}
	if (!len || pos + len > e.size)
		return false;
	*id = quint32(be(e.data + pos, len));
	pos += len;
	return true;
}

bool readSize(const Ebml &e, qint64 &pos, quint64 *size, bool *unknown)
{
	if (pos >= e.size)
		return false;
	const uchar b = e.data[pos];
	int len = 0;
	for (int i = 0; i < 8; ++i)
		if (b & (0x80 >> i)) {
			len = i + 1;
			break;
		}
	if (!len || pos + len > e.size)
		return false;
	quint64 v = b & (0xFF >> len);
	bool allOnes = v == quint64(0xFF >> len);
	for (int i = 1; i < len; ++i) {
		v = (v << 8) | e.data[pos + i];
		allOnes = allOnes && e.data[pos + i] == 0xFF;
	}
	pos += len;
	*size = v;
	*unknown = allOnes;
	return true;
}

void walk(Ebml &e, qint64 pos, qint64 end, int depth)
{
	if (depth > 8)
		return;
	while (!e.done && pos < end) {
		quint32 id = 0;
		quint64 size = 0;
		bool unknown = false;
		if (!readId(e, pos, &id) || !readSize(e, pos, &size, &unknown))
			return;
		const qint64 start = pos;
		qint64 stop = unknown ? end : qint64(std::min<quint64>(size, quint64(e.size))) + start;
		const bool truncated = stop > e.size;
		if (truncated)
			stop = e.size;
		const qint64 len = stop - start;
		switch (id) {
		case 0x1A45DFA3: // EBML header
		case 0x18538067: // Segment
		case 0x1549A966: // Info
		case 0x1654AE6B: // Tracks
		case 0xE0:       // Video
			walk(e, start, stop, depth + 1);
			break;
		case 0xAE: // TrackEntry
			e.trackType = 0;
			e.trackCodec.clear();
			e.trackW = e.trackH = 0;
			e.trackAlpha = false;
			walk(e, start, stop, depth + 1);
			if (e.trackType == 1 && !e.haveVideo) {
				e.haveVideo = true;
				e.codec = e.trackCodec;
				e.width = e.trackW;
				e.height = e.trackH;
				e.alpha = e.trackAlpha;
			}
			break;
		case 0x1F43B675: // Cluster: the headers are behind us
			e.done = true;
			return;
		case 0x4282: // DocType
			if (len > 0 && len <= 32)
				e.docType = QString::fromLatin1(reinterpret_cast<const char *>(e.data + start), int(len));
			break;
		case 0x2AD7B1: // TimecodeScale
			if (len >= 1 && len <= 8)
				e.timecodeScale = be(e.data + start, int(len));
			break;
		case 0x4489: // Duration (float)
			if (len == 4) {
				const quint32 bits = quint32(be(e.data + start, 4));
				float f;
				std::memcpy(&f, &bits, 4);
				e.duration = f;
			} else if (len == 8) {
				const quint64 bits = be(e.data + start, 8);
				double d;
				std::memcpy(&d, &bits, 8);
				e.duration = d;
			}
			break;
		case 0x83: // TrackType
			if (len >= 1 && len <= 8)
				e.trackType = be(e.data + start, int(len));
			break;
		case 0x86: // CodecID
			if (len > 0 && len <= 64)
				e.trackCodec = QString::fromLatin1(reinterpret_cast<const char *>(e.data + start), int(len));
			break;
		case 0xB0: // PixelWidth
			if (len >= 1 && len <= 4)
				e.trackW = int(be(e.data + start, int(len)));
			break;
		case 0xBA: // PixelHeight
			if (len >= 1 && len <= 4)
				e.trackH = int(be(e.data + start, int(len)));
			break;
		case 0x53C0: // AlphaMode
			if (len >= 1 && len <= 8)
				e.trackAlpha = be(e.data + start, int(len)) != 0;
			break;
		default:
			break;
		}
		if (unknown || truncated)
			return;
		pos = stop;
	}
}

bool probeEbml(const QByteArray &head, MediaInfo *out)
{
	Ebml e{reinterpret_cast<const uchar *>(head.constData()), head.size()};
	walk(e, 0, e.size, 0);
	out->format = e.docType.isEmpty() ? QStringLiteral("matroska") : e.docType.trimmed().remove(QChar(0));
	out->codec = e.codec;
	out->isVideo = e.haveVideo;
	out->width = e.width;
	out->height = e.height;
	out->alpha = e.alpha;
	if (e.duration > 0 && std::isfinite(e.duration) && e.timecodeScale > 0)
		out->seconds = e.duration * double(e.timecodeScale) / 1e9;
	return true;
}

// --- MP4 / MOV (duration from mvhd) --------------------------------------------------------

bool probeMp4(QFile &f, MediaInfo *out)
{
	out->format = QStringLiteral("mp4");
	qint64 pos = 0;
	const qint64 size = f.size();
	for (int guard = 0; guard < 64 && pos + 8 <= size; ++guard) {
		if (!f.seek(pos))
			return true;
		const QByteArray h = f.read(16);
		if (h.size() < 8)
			return true;
		const auto *p = reinterpret_cast<const uchar *>(h.constData());
		quint64 boxSize = be(p, 4);
		const QByteArray type = h.mid(4, 4);
		qint64 headerLen = 8;
		if (boxSize == 1 && h.size() >= 16) {
			boxSize = be(p + 8, 8);
			headerLen = 16;
		} else if (boxSize == 0) {
			boxSize = quint64(size - pos);
		}
		if (boxSize < quint64(headerLen))
			return true;
		if (type == "moov") {
			const QByteArray moov = f.read(qint64(std::min<quint64>(boxSize, quint64(kHeaderRead))));
			const int at = moov.indexOf("mvhd");
			if (at >= 4 && at + 24 <= moov.size()) {
				const auto *m = reinterpret_cast<const uchar *>(moov.constData()) + at + 4;
				const int version = m[0];
				quint64 timescale = 0, duration = 0;
				if (version == 1 && at + 4 + 32 <= moov.size()) {
					timescale = be(m + 20, 4);
					duration = be(m + 24, 8);
				} else {
					timescale = be(m + 12, 4);
					duration = be(m + 16, 4);
				}
				if (timescale)
					out->seconds = double(duration) / double(timescale);
			}
			out->isVideo = moov.contains("vide");
			return true;
		}
		pos += qint64(boxSize);
	}
	return true;
}

// --- MP3 (frame walk) ------------------------------------------------------------------------

bool probeMp3(QFile &f, MediaInfo *out)
{
	out->format = QStringLiteral("mp3");
	const QByteArray all = f.read(kMp3Read);
	const auto *d = reinterpret_cast<const uchar *>(all.constData());
	const qint64 n = all.size();
	qint64 pos = 0;
	if (n >= 10 && std::memcmp(d, "ID3", 3) == 0) {
		const qint64 tag = (qint64(d[6] & 0x7F) << 21) | (qint64(d[7] & 0x7F) << 14) | (qint64(d[8] & 0x7F) << 7) |
				   qint64(d[9] & 0x7F);
		pos = 10 + tag + ((d[5] & 0x10) ? 10 : 0);
	}
	static const int br1[16] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
	static const int br2[16] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
	static const int sr[3][3] = {{44100, 48000, 32000}, {22050, 24000, 16000}, {11025, 12000, 8000}};
	quint64 samples = 0;
	int rate = 0;
	int frames = 0, resync = 0;
	bool first = true;
	while (pos + 4 <= n) {
		const uchar *h = d + pos;
		if (h[0] == 'T' && h[1] == 'A' && h[2] == 'G')
			break;
		const bool sync = h[0] == 0xFF && (h[1] & 0xE0) == 0xE0;
		const int ver = (h[1] >> 3) & 3; // 3 = MPEG1, 2 = MPEG2, 0 = MPEG2.5
		const int layer = (h[1] >> 1) & 3; // 1 = Layer III
		const int bri = h[2] >> 4;
		const int sri = (h[2] >> 2) & 3;
		const int pad = (h[2] >> 1) & 1;
		if (!sync || ver == 1 || layer != 1 || bri == 0 || bri == 15 || sri == 3) {
			if (++resync > 65536)
				break;
			++pos;
			continue;
		}
		const int vi = ver == 3 ? 0 : ver == 2 ? 1 : 2;
		const int bitrate = (vi == 0 ? br1[bri] : br2[bri]) * 1000;
		const int srate = sr[vi][sri];
		const int spf = vi == 0 ? 1152 : 576;
		const int len = (vi == 0 ? 144 : 72) * bitrate / srate + pad;
		if (len < 4)
			break;
		bool counts = true;
		if (first) {
			const QByteArray frame = all.mid(pos, std::min(len, 64));
			counts = !frame.contains("Xing") && !frame.contains("Info"); // VBR/LAME header frame
			first = false;
		}
		if (counts) {
			samples += quint64(spf);
			++frames;
		}
		rate = srate;
		pos += len;
	}
	if (!rate || !frames) {
		out->problem = QStringLiteral("No MP3 audio frames were found.");
		return false;
	}
	out->seconds = double(samples) / double(rate);
	return true;
}

// --- WAV -------------------------------------------------------------------------------------

bool probeWav(QFile &f, MediaInfo *out)
{
	out->format = QStringLiteral("wav");
	const QByteArray head = f.read(12);
	if (head.size() < 12 || !head.startsWith("RIFF") || head.mid(8, 4) != "WAVE") {
		out->problem = QStringLiteral("Not a WAV file.");
		return false;
	}
	quint32 byteRate = 0;
	qint64 pos = 12;
	for (int guard = 0; guard < 64; ++guard) {
		if (!f.seek(pos))
			break;
		const QByteArray ch = f.read(8);
		if (ch.size() < 8)
			break;
		const auto *p = reinterpret_cast<const uchar *>(ch.constData());
		const quint32 size = quint32(p[4]) | (quint32(p[5]) << 8) | (quint32(p[6]) << 16) | (quint32(p[7]) << 24);
		if (ch.startsWith("fmt ")) {
			const QByteArray fmt = f.read(16);
			if (fmt.size() == 16) {
				const auto *q = reinterpret_cast<const uchar *>(fmt.constData());
				byteRate = quint32(q[8]) | (quint32(q[9]) << 8) | (quint32(q[10]) << 16) | (quint32(q[11]) << 24);
			}
		} else if (ch.startsWith("data")) {
			if (byteRate)
				out->seconds = double(size) / double(byteRate);
			return true;
		}
		pos += 8 + qint64(size) + (size & 1);
	}
	return true;
}

QString cleanLine(QString s, int max)
{
	QString out;
	for (const QChar c : s)
		if (c.isPrint())
			out.append(c);
	return out.trimmed().left(max);
}

bool hasKeyword(const QString &lowerName, const QString &kind)
{
	if (kind == QLatin1String("follow"))
		return lowerName.contains(QLatin1String("follow"));
	if (kind == QLatin1String("gift"))
		return lowerName.contains(QLatin1String("gift"));
	if (kind == QLatin1String("sub"))
		return (lowerName.contains(QLatin1String("subscri")) || lowerName.contains(QLatin1String("_sub"))) &&
		       !lowerName.contains(QLatin1String("gift"));
	if (kind == QLatin1String("bits"))
		return lowerName.contains(QLatin1String("bits")) || lowerName.contains(QLatin1String("cheer"));
	if (kind == QLatin1String("raid"))
		return lowerName.contains(QLatin1String("raid"));
	return false;
}

bool excludedName(const QString &lowerName)
{
	return lowerName.contains(QLatin1String("preview")) || lowerName.contains(QLatin1String("review")) ||
	       lowerName.contains(QLatin1String("watch_all")) || lowerName.contains(QLatin1String("effects_only")) ||
	       lowerName.contains(QLatin1String("backup"));
}

QFileInfoList mediaIn(const QString &dir, const QStringList &exts)
{
	QStringList filters;
	for (const QString &e : exts)
		filters << QStringLiteral("*.") + e;
	return QDir(dir).entryInfoList(filters, QDir::Files | QDir::Readable, QDir::Name);
}

} // namespace

QStringList videoExtensions()
{
	return {QStringLiteral("webm"), QStringLiteral("mov"), QStringLiteral("mkv"), QStringLiteral("mp4"),
		QStringLiteral("m4v")};
}

QStringList audioExtensions()
{
	return {QStringLiteral("mp3"), QStringLiteral("wav"), QStringLiteral("ogg"), QStringLiteral("m4a"),
		QStringLiteral("flac")};
}

MediaInfo probeMedia(const QString &file)
{
	MediaInfo info;
	const QFileInfo fi(file);
	if (file.isEmpty() || !fi.isFile()) {
		info.problem = QStringLiteral("The file is missing.");
		return info;
	}
	info.bytes = fi.size();
	const QString ext = fi.suffix().toLower();
	const bool video = videoExtensions().contains(ext);
	const bool audio = audioExtensions().contains(ext);
	if (!video && !audio) {
		info.problem = QStringLiteral("This file type is not used for alerts.");
		return info;
	}
	if (info.bytes > (video ? kMaxVideoBytes : kMaxAudioBytes)) {
		info.problem = QStringLiteral("The file is too large for an alert.");
		return info;
	}
	QFile f(file);
	if (!f.open(QIODevice::ReadOnly)) {
		info.problem = QStringLiteral("The file could not be read.");
		return info;
	}
	const QByteArray magic = f.peek(12);
	bool ok = true;
	if (magic.startsWith("\x1A\x45\xDF\xA3")) {
		ok = probeEbml(f.read(kHeaderRead), &info);
	} else if (magic.size() >= 8 && magic.mid(4, 4) == "ftyp") {
		ok = probeMp4(f, &info);
	} else if (magic.startsWith("RIFF")) {
		ok = probeWav(f, &info);
	} else if (ext == QLatin1String("mp3")) {
		ok = probeMp3(f, &info);
	} else if (magic.startsWith("OggS")) {
		info.format = QStringLiteral("ogg");
	} else if (magic.startsWith("fLaC")) {
		info.format = QStringLiteral("flac");
	} else {
		info.problem = QStringLiteral("The file content does not match a supported media format.");
		return info;
	}
	if (!ok)
		return info;
	if (video && !info.isVideo) {
		info.problem = QStringLiteral("The file has no video track.");
		return info;
	}
	info.ok = true;
	return info;
}

QStringList packKindKeys()
{
	return {QStringLiteral("follow"), QStringLiteral("sub"), QStringLiteral("gift"), QStringLiteral("bits"),
		QStringLiteral("raid")};
}

PackScan scanPack(const QString &folderIn)
{
	PackScan scan;
	QString folder = QDir::cleanPath(QFileInfo(folderIn).absoluteFilePath());
	if (!QFileInfo(folder).isDir()) {
		scan.problem = QStringLiteral("The folder does not exist.");
		return scan;
	}
	// A zip extracted into a folder of the same name nests the pack once.
	if (!QFileInfo(QDir(folder).filePath(QStringLiteral("Visuals"))).isDir()) {
		const QFileInfoList subs = QDir(folder).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
		if (subs.size() == 1 && QFileInfo(QDir(subs.first().absoluteFilePath()).filePath(QStringLiteral("Visuals"))).isDir())
			folder = subs.first().absoluteFilePath();
	}
	scan.folder = folder;

	const QString visuals = QDir(folder).filePath(QStringLiteral("Visuals"));
	const QString sounds = QDir(folder).filePath(QStringLiteral("Audio"));
	QFileInfoList videos = mediaIn(QFileInfo(visuals).isDir() ? visuals : folder, videoExtensions());
	QFileInfoList audios = mediaIn(QFileInfo(sounds).isDir() ? sounds : folder, audioExtensions());
	scan.videosFound = int(videos.size());
	scan.soundsFound = int(audios.size());

	auto prefer = [](const QFileInfoList &list, const QStringList &order) -> QFileInfoList {
		QFileInfoList sorted;
		for (const QString &ext : order)
			for (const QFileInfo &fi : list)
				if (fi.suffix().compare(ext, Qt::CaseInsensitive) == 0)
					sorted << fi;
		return sorted;
	};
	videos = prefer(videos, {QStringLiteral("webm"), QStringLiteral("mov"), QStringLiteral("mkv"),
				 QStringLiteral("mp4"), QStringLiteral("m4v")});
	audios = prefer(audios, {QStringLiteral("mp3"), QStringLiteral("wav"), QStringLiteral("ogg"),
				 QStringLiteral("m4a"), QStringLiteral("flac")});

	for (const QString &kind : packKindKeys()) {
		PackFile pf;
		pf.kindKey = kind;
		for (const QFileInfo &v : videos) {
			const QString lower = v.completeBaseName().toLower();
			if (excludedName(lower) || !hasKeyword(lower, kind))
				continue;
			pf.video = v.absoluteFilePath();
			// Same name first, then any sound of the same kind.
			for (const QFileInfo &a : audios)
				if (a.completeBaseName().compare(v.completeBaseName(), Qt::CaseInsensitive) == 0) {
					pf.audio = a.absoluteFilePath();
					break;
				}
			break;
		}
		if (pf.audio.isEmpty() && !pf.video.isEmpty())
			for (const QFileInfo &a : audios) {
				const QString lower = a.completeBaseName().toLower();
				if (!excludedName(lower) && hasKeyword(lower, kind)) {
					pf.audio = a.absoluteFilePath();
					break;
				}
			}
		if (!pf.video.isEmpty())
			scan.files << pf;
	}

	QFile readme(QDir(folder).filePath(QStringLiteral("README.txt")));
	if (readme.open(QIODevice::ReadOnly)) {
		const QString text = QString::fromUtf8(readme.read(64 * 1024));
		const QRegularExpression re(QStringLiteral("Suggested set name:\\s*([^\\r\\n]{1,120})"));
		const QRegularExpressionMatch m = re.match(text);
		if (m.hasMatch())
			scan.name = cleanLine(m.captured(1), 80);
	}
	if (scan.name.isEmpty())
		scan.name = cleanLine(QFileInfo(folder).fileName().replace(QLatin1Char('_'), QLatin1Char(' ')), 80);

	if (scan.files.isEmpty()) {
		scan.problem = QStringLiteral("No alert clips were found. Clips are matched by name (Follower, Subscriber, "
					      "Gifted, Bits, Raid), usually in a Visuals folder.");
		return scan;
	}
	scan.ok = true;
	return scan;
}

QString alignmentNote(const MediaInfo &video, const MediaInfo &audio)
{
	if (!video.ok || !audio.ok || video.seconds <= 0 || audio.seconds <= 0)
		return QString();
	const double diff = audio.seconds - video.seconds;
	if (std::fabs(diff) <= 0.1)
		return QString();
	return diff > 0 ? QStringLiteral("The sound runs %1 s longer than the clip.").arg(diff, 0, 'f', 1)
			: QStringLiteral("The sound ends %1 s before the clip.").arg(-diff, 0, 'f', 1);
}

} // namespace spindle::alerts

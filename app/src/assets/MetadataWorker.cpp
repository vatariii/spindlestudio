// SPDX-License-Identifier: GPL-2.0-or-later
#include "assets/MetadataWorker.hpp"

#include "core/Log.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
#include <QPixelFormat>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTransform>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstring>
#include <exception>
#include <initializer_list>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#ifdef Q_OS_WIN
#include <Windows.h>
#endif

namespace spindle::assets {

namespace {

// Demuxers allowed to open library media. Playlist, concat and network
// formats (hls, dash, concat, ...) are not in the list, and only the file
// protocol is allowed: a file can never make FFmpeg read another file or a URL.
const char *const kDemuxers = "mov,mp4,m4a,3gp,3g2,mj2,matroska,webm,flv,wav,w64,mp3,flac,ogg,aac,mpegts";
constexpr int kMaxThumbPackets = 600;   // packets of the picture stream decoded after the seek
constexpr int kMaxReadPackets = 20000;  // all packets read, as a hard stop
constexpr int kJpegQuality = 82;
constexpr qint64 kMinDiskCacheBytes = 8LL * 1024 * 1024;

// ---------------------------------------------------------------------------
// Small helpers

QImage onCheckerboard(const QImage &src)
{
	// Transparent pixels are shown over a quiet checkerboard (theme bg2 / bg3).
	QImage out(src.size(), QImage::Format_RGB32);
	if (out.isNull())
		return out;
	const QColor dark(0x23, 0x25, 0x31);
	const QColor light(0x2B, 0x2D, 0x3A);
	constexpr int cell = 8;
	QPainter p(&out);
	for (int y = 0; y < out.height(); y += cell)
		for (int x = 0; x < out.width(); x += cell)
			p.fillRect(x, y, cell, cell, ((x / cell + y / cell) & 1) ? light : dark);
	p.drawImage(0, 0, src);
	p.end();
	return out;
}

QImage finishThumbnail(const QImage &image, bool alpha)
{
	if (image.isNull())
		return image;
	if (alpha && image.hasAlphaChannel())
		return onCheckerboard(image);
	return image.convertToFormat(QImage::Format_RGB32);
}

quint32 readBe32(const uchar *p)
{
	return (quint32(p[0]) << 24) | (quint32(p[1]) << 16) | (quint32(p[2]) << 8) | quint32(p[3]);
}

quint32 readLe16(const uchar *p)
{
	return quint32(p[0]) | (quint32(p[1]) << 8);
}

quint32 readLe24(const uchar *p)
{
	return readLe16(p) | (quint32(p[2]) << 16);
}

// ---------------------------------------------------------------------------
// Image headers: size and alpha without decoding pixels.

struct ImageHeader {
	bool valid = false;
	int width = 0;
	int height = 0;
	int alpha = -1; // -1 unknown, 0 no, 1 yes
};

ImageHeader pngHeader(QFile &f)
{
	ImageHeader h;
	static const uchar signature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
	const QByteArray head = f.read(33);
	if (head.size() < 33 || std::memcmp(head.constData(), signature, 8) != 0 ||
	    std::memcmp(head.constData() + 12, "IHDR", 4) != 0)
		return h;
	const auto *d = reinterpret_cast<const uchar *>(head.constData());
	h.width = int(readBe32(d + 16));
	h.height = int(readBe32(d + 20));
	h.valid = h.width > 0 && h.height > 0;
	const int colorType = d[25];
	if (colorType == 4 || colorType == 6) { // grey + alpha, RGBA
		h.alpha = 1;
		return h;
	}
	// Palette or RGB / grey with a tRNS chunk (which precedes the image data).
	qint64 pos = 33;
	for (int guard = 0; guard < 512; ++guard) {
		if (!f.seek(pos))
			break;
		const QByteArray chunk = f.read(8);
		if (chunk.size() < 8)
			break;
		const auto *c = reinterpret_cast<const uchar *>(chunk.constData());
		if (std::memcmp(c + 4, "tRNS", 4) == 0) {
			h.alpha = 1;
			return h;
		}
		if (std::memcmp(c + 4, "IDAT", 4) == 0 || std::memcmp(c + 4, "IEND", 4) == 0)
			break;
		pos += 12 + qint64(readBe32(c));
	}
	h.alpha = 0;
	return h;
}

ImageHeader webpHeader(QFile &f)
{
	ImageHeader h;
	const QByteArray head = f.read(30);
	if (head.size() < 30 || std::memcmp(head.constData(), "RIFF", 4) != 0 ||
	    std::memcmp(head.constData() + 8, "WEBP", 4) != 0)
		return h;
	const auto *p = reinterpret_cast<const uchar *>(head.constData());
	if (std::memcmp(p + 12, "VP8X", 4) == 0) { // extended: flags + canvas size
		h.alpha = (p[20] & 0x10) ? 1 : 0;
		h.width = int(readLe24(p + 24)) + 1;
		h.height = int(readLe24(p + 27)) + 1;
		h.valid = true;
	} else if (std::memcmp(p + 12, "VP8L", 4) == 0) { // lossless
		if (p[20] != 0x2F)
			return h;
		const quint32 bits = quint32(p[21]) | (quint32(p[22]) << 8) | (quint32(p[23]) << 16) | (quint32(p[24]) << 24);
		h.width = int(bits & 0x3FFF) + 1;
		h.height = int((bits >> 14) & 0x3FFF) + 1;
		h.alpha = int((bits >> 28) & 1);
		h.valid = true;
	} else if (std::memcmp(p + 12, "VP8 ", 4) == 0) { // lossy, no alpha
		if (p[23] != 0x9D || p[24] != 0x01 || p[25] != 0x2A)
			return h;
		h.width = int(readLe16(p + 26) & 0x3FFF);
		h.height = int(readLe16(p + 28) & 0x3FFF);
		h.alpha = 0;
		h.valid = h.width > 0 && h.height > 0;
	}
	return h;
}

ImageHeader tgaHeader(QFile &f)
{
	ImageHeader h;
	const QByteArray head = f.read(18);
	if (head.size() < 18)
		return h;
	const auto *p = reinterpret_cast<const uchar *>(head.constData());
	const int type = p[2];
	if (type != 1 && type != 2 && type != 3 && type != 9 && type != 10 && type != 11)
		return h;
	h.width = int(readLe16(p + 12));
	h.height = int(readLe16(p + 14));
	const int depth = p[16];
	const int alphaBits = p[17] & 0x0F;
	h.valid = h.width > 0 && h.height > 0;
	h.alpha = (alphaBits > 0 || depth == 32) ? 1 : 0;
	return h;
}

ImageHeader gifHeader(QFile &f)
{
	ImageHeader h;
	const QByteArray head = f.read(13);
	if (head.size() < 13 ||
	    (std::memcmp(head.constData(), "GIF87a", 6) != 0 && std::memcmp(head.constData(), "GIF89a", 6) != 0))
		return h;
	const auto *d = reinterpret_cast<const uchar *>(head.constData());
	h.width = int(readLe16(d + 6));
	h.height = int(readLe16(d + 8));
	h.valid = h.width > 0 && h.height > 0;
	h.alpha = 0;
	qint64 pos = 13;
	if (d[10] & 0x80) // global colour table
		pos += 3LL * (1LL << ((d[10] & 0x07) + 1));
	// Look for a graphic control extension with the transparency flag
	// before the first image.
	for (int guard = 0; guard < 256; ++guard) {
		if (!f.seek(pos))
			break;
		const QByteArray intro = f.read(2);
		if (intro.size() < 2 || uchar(intro[0]) != 0x21)
			break; // image descriptor, trailer or damage
		const uchar label = uchar(intro[1]);
		pos += 2;
		bool firstBlock = true;
		for (int blocks = 0; blocks < 4096; ++blocks) {
			if (!f.seek(pos))
				return h;
			const QByteArray lengthByte = f.read(1);
			if (lengthByte.isEmpty())
				return h;
			const int length = uchar(lengthByte[0]);
			pos += 1;
			if (length == 0)
				break;
			if (label == 0xF9 && firstBlock && length >= 4) {
				const QByteArray gce = f.read(length);
				if (!gce.isEmpty() && (uchar(gce[0]) & 0x01)) {
					h.alpha = 1;
					return h;
				}
			}
			firstBlock = false;
			pos += length;
		}
	}
	return h;
}

ImageHeader readImageHeader(const QString &path, const QString &suffix)
{
	const bool png = suffix == QLatin1String("png");
	const bool webp = suffix == QLatin1String("webp");
	const bool tga = suffix == QLatin1String("tga");
	const bool gif = suffix == QLatin1String("gif");
	if (!png && !webp && !tga && !gif)
		return ImageHeader();
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly))
		return ImageHeader();
	if (png)
		return pngHeader(f);
	if (webp)
		return webpHeader(f);
	if (gif)
		return gifHeader(f);
	return tgaHeader(f);
}

void probeImage(const Asset &asset, ProbeResult &r)
{
	const ImageHeader header = readImageHeader(asset.path, asset.suffix());
	QImageReader reader(asset.path);
	reader.setAutoTransform(true);
	QSize size = reader.size(); // header only
	if ((!size.isValid() || size.isEmpty()) && header.valid)
		size = QSize(header.width, header.height);
	if (!size.isValid() || size.isEmpty()) {
		r.ok = false;
		r.error = reader.errorString().isEmpty() ? QStringLiteral("Not a readable image.") : reader.errorString();
		return;
	}
	if (reader.transformation().testFlag(QImageIOHandler::TransformationRotate90))
		size.transpose();
	r.width = size.width();
	r.height = size.height();
	if (header.valid && header.alpha >= 0) {
		r.hasAlpha = header.alpha == 1;
	} else {
		const QImage::Format format = reader.imageFormat();
		r.hasAlpha = format != QImage::Format_Invalid &&
			     QImage::toPixelFormat(format).alphaUsage() == QPixelFormat::UsesAlpha;
	}
	r.ok = true;
}

QImage imageThumbnail(const QString &path, int maxSide, QString *error)
{
	QImageReader reader(path);
	reader.setAutoTransform(true);
	const QSize size = reader.size();
	if (size.isValid() && (size.width() > maxSide || size.height() > maxSide))
		reader.setScaledSize(size.scaled(maxSide, maxSide, Qt::KeepAspectRatio).expandedTo(QSize(1, 1)));
	QImage image = reader.read();
	if (image.isNull()) {
		*error = reader.errorString().isEmpty() ? QStringLiteral("The image could not be decoded.")
							: reader.errorString();
		return QImage();
	}
	if (image.width() > maxSide || image.height() > maxSide)
		image = image.scaled(maxSide, maxSide, Qt::KeepAspectRatio, Qt::SmoothTransformation);
	return finishThumbnail(image, image.hasAlphaChannel());
}

// ---------------------------------------------------------------------------
// FFmpeg

struct InterruptState {
	std::chrono::steady_clock::time_point deadline;
	const std::atomic_bool *stop = nullptr;
	bool expired = false;
};

int interruptCallback(void *opaque)
{
	auto *s = static_cast<InterruptState *>(opaque);
	if ((s->stop && s->stop->load(std::memory_order_relaxed)) || std::chrono::steady_clock::now() > s->deadline) {
		s->expired = true;
		return 1;
	}
	return 0;
}

class MediaInput {
public:
	MediaInput() = default;
	MediaInput(const MediaInput &) = delete;
	MediaInput &operator=(const MediaInput &) = delete;
	~MediaInput()
	{
		if (m_ctx)
			avformat_close_input(&m_ctx);
	}

	bool open(const QString &path, int timeoutMs, const std::atomic_bool *stop, QString *error)
	{
		m_timeoutMs = timeoutMs;
		m_irq.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
		m_irq.stop = stop;
		m_ctx = avformat_alloc_context();
		if (!m_ctx) {
			*error = QStringLiteral("Out of memory.");
			return false;
		}
		m_ctx->interrupt_callback.callback = interruptCallback;
		m_ctx->interrupt_callback.opaque = &m_irq;

		AVDictionary *options = nullptr;
		av_dict_set(&options, "probesize", "5000000", 0);       // bytes
		av_dict_set(&options, "analyzeduration", "5000000", 0); // microseconds
		av_dict_set(&options, "protocol_whitelist", "file", 0);
		av_dict_set(&options, "format_whitelist", kDemuxers, 0);
		const QByteArray url = QByteArrayLiteral("file:") + QDir::toNativeSeparators(path).toUtf8();
		int ret = avformat_open_input(&m_ctx, url.constData(), nullptr, &options);
		av_dict_free(&options);
		if (ret < 0) {
			m_ctx = nullptr; // freed by avformat_open_input on failure
			*error = describe(ret);
			return false;
		}
		ret = avformat_find_stream_info(m_ctx, nullptr);
		if (ret < 0) {
			*error = describe(ret);
			return false;
		}
		return true;
	}

	AVFormatContext *ctx() const { return m_ctx; }

	QString describe(int code) const
	{
		if (m_irq.expired || code == AVERROR_EXIT)
			return QStringLiteral("Reading the file took longer than %1 s; it may be damaged or on a slow drive.")
				.arg(std::max(1, m_timeoutMs / 1000));
		if (code == AVERROR_INVALIDDATA)
			return QStringLiteral("The file is damaged or not in a supported format.");
		if (code == AVERROR(EINVAL))
			return QStringLiteral("This file's container format is not supported here.");
		if (code == AVERROR(ENOENT))
			return QStringLiteral("File not found.");
		if (code == AVERROR(EACCES))
			return QStringLiteral("The file could not be opened (access denied or in use).");
		char buf[AV_ERROR_MAX_STRING_SIZE] = {};
		av_strerror(code, buf, sizeof(buf));
		return QString::fromUtf8(buf);
	}

private:
	AVFormatContext *m_ctx = nullptr;
	InterruptState m_irq;
	int m_timeoutMs = 0;
};

class CodecContext {
public:
	explicit CodecContext(AVCodecContext *c) : m_c(c) {}
	CodecContext(const CodecContext &) = delete;
	CodecContext &operator=(const CodecContext &) = delete;
	~CodecContext() { avcodec_free_context(&m_c); }
	AVCodecContext *get() const { return m_c; }

private:
	AVCodecContext *m_c;
};

class Packet {
public:
	Packet() : m_p(av_packet_alloc()) {}
	Packet(const Packet &) = delete;
	Packet &operator=(const Packet &) = delete;
	~Packet() { av_packet_free(&m_p); }
	AVPacket *get() const { return m_p; }

private:
	AVPacket *m_p;
};

class Frame {
public:
	Frame() : m_f(av_frame_alloc()) {}
	Frame(const Frame &) = delete;
	Frame &operator=(const Frame &) = delete;
	~Frame() { av_frame_free(&m_f); }
	AVFrame *get() const { return m_f; }

private:
	AVFrame *m_f;
};

struct Streams {
	AVStream *video = nullptr; // a real video stream (not a cover picture)
	AVStream *audio = nullptr;
	AVStream *cover = nullptr; // embedded picture (album art)
};

Streams pickStreams(AVFormatContext *ctx)
{
	Streams s;
	for (unsigned i = 0; i < ctx->nb_streams; ++i) {
		AVStream *st = ctx->streams[i];
		const AVCodecParameters *par = st->codecpar;
		const bool isDefault = (st->disposition & AV_DISPOSITION_DEFAULT) != 0;
		if (par->codec_type == AVMEDIA_TYPE_VIDEO) {
			if (st->disposition & AV_DISPOSITION_ATTACHED_PIC) {
				if (!s.cover && st->attached_pic.size > 0)
					s.cover = st;
			} else if (!s.video || (isDefault && !(s.video->disposition & AV_DISPOSITION_DEFAULT))) {
				s.video = st;
			}
		} else if (par->codec_type == AVMEDIA_TYPE_AUDIO) {
			if (!s.audio || (isDefault && !(s.audio->disposition & AV_DISPOSITION_DEFAULT)))
				s.audio = st;
		}
	}
	return s;
}

bool streamHasAlpha(const AVStream *st)
{
	const AVCodecParameters *par = st->codecpar;
	// WebM VP8 / VP9 keep alpha in a side channel announced by this tag.
	if (par->codec_id == AV_CODEC_ID_VP8 || par->codec_id == AV_CODEC_ID_VP9) {
		const AVDictionaryEntry *tag = av_dict_get(st->metadata, "alpha_mode", nullptr, 0);
		if (tag && tag->value && std::strcmp(tag->value, "1") == 0)
			return true;
	}
	// ProRes 4444, QuickTime Animation, PNG in MOV, ...
	if (par->format >= 0) {
		const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(par->format));
		if (desc && (desc->flags & AV_PIX_FMT_FLAG_ALPHA))
			return true;
	}
	return false;
}

// Clockwise rotation, in degrees (0 / 90 / 180 / 270), needed to show the picture upright.
int rotationOf(const AVStream *st)
{
	const AVCodecParameters *par = st->codecpar;
	const AVPacketSideData *sd =
		av_packet_side_data_get(par->coded_side_data, par->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
	if (!sd || !sd->data || sd->size < 9 * sizeof(int32_t))
		return 0;
	const double counterClockwise = av_display_rotation_get(reinterpret_cast<const int32_t *>(sd->data));
	if (std::isnan(counterClockwise))
		return 0;
	int degrees = int(std::lround(-counterClockwise)) % 360;
	if (degrees < 0)
		degrees += 360;
	return ((degrees + 45) / 90 * 90) % 360;
}

QString codecLabel(AVCodecID id)
{
	switch (id) {
	case AV_CODEC_ID_H264:
		return QStringLiteral("H.264");
	case AV_CODEC_ID_HEVC:
		return QStringLiteral("HEVC");
	case AV_CODEC_ID_AV1:
		return QStringLiteral("AV1");
	case AV_CODEC_ID_VP8:
		return QStringLiteral("VP8");
	case AV_CODEC_ID_VP9:
		return QStringLiteral("VP9");
	case AV_CODEC_ID_PRORES:
		return QStringLiteral("ProRes");
	case AV_CODEC_ID_MPEG4:
		return QStringLiteral("MPEG-4");
	case AV_CODEC_ID_AAC:
		return QStringLiteral("AAC");
	case AV_CODEC_ID_MP3:
		return QStringLiteral("MP3");
	case AV_CODEC_ID_OPUS:
		return QStringLiteral("Opus");
	case AV_CODEC_ID_VORBIS:
		return QStringLiteral("Vorbis");
	case AV_CODEC_ID_FLAC:
		return QStringLiteral("FLAC");
	default:
		break;
	}
	const char *name = avcodec_get_name(id);
	if (!name)
		return QStringLiteral("Unknown");
	QString label = QString::fromLatin1(name).toUpper();
	if (label.startsWith(QLatin1String("PCM_")))
		label = QStringLiteral("PCM ") + label.mid(4);
	return label;
}

qint64 durationOf(const AVFormatContext *ctx, const Streams &s)
{
	if (ctx->duration != AV_NOPTS_VALUE && ctx->duration > 0)
		return qint64(ctx->duration / 1000); // AV_TIME_BASE is microseconds
	for (const AVStream *st : {s.video, s.audio}) {
		if (st && st->duration != AV_NOPTS_VALUE && st->duration > 0)
			return qint64(double(st->duration) * av_q2d(st->time_base) * 1000.0);
	}
	return 0;
}

void probeMedia(const QString &path, int timeoutMs, const std::atomic_bool *stop, ProbeResult &r)
{
	MediaInput in;
	QString error;
	if (!in.open(path, timeoutMs, stop, &error)) {
		r.ok = false;
		r.error = error;
		return;
	}
	AVFormatContext *ctx = in.ctx();
	const Streams s = pickStreams(ctx);
	if (!s.video && !s.audio) {
		r.ok = false;
		r.error = QStringLiteral("No audio or video was found in this file.");
		return;
	}
	if (s.video) {
		const AVCodecParameters *par = s.video->codecpar;
		int w = par->width;
		int h = par->height;
		const int rotation = rotationOf(s.video);
		if (rotation == 90 || rotation == 270)
			std::swap(w, h);
		r.width = w;
		r.height = h;
		r.videoCodec = codecLabel(par->codec_id);
		r.hasAlpha = streamHasAlpha(s.video);
	}
	if (s.audio) {
		r.audioCodec = codecLabel(s.audio->codecpar->codec_id);
		r.audioChannels = s.audio->codecpar->ch_layout.nb_channels;
	}
	r.hasCoverArt = s.cover != nullptr;
	r.durationMs = durationOf(ctx, s);
	r.ok = true;
}

// Decodes one picture: the embedded cover, or the first picture after a seek
// to ~10 % of the duration. Only the chosen video stream is read; audio
// packets are discarded by the demuxer and never decoded.
bool decodePicture(MediaInput &in, AVStream *st, bool isCover, bool alpha, AVFrame *frame, QString *error)
{
	AVFormatContext *ctx = in.ctx();
	for (unsigned i = 0; i < ctx->nb_streams; ++i)
		ctx->streams[i]->discard = ctx->streams[i] == st ? AVDISCARD_DEFAULT : AVDISCARD_ALL;

	const AVCodecParameters *par = st->codecpar;
	const AVCodec *codec = nullptr;
	// The native VP8 / VP9 decoders ignore WebM alpha; libvpx keeps it.
	if (alpha && par->codec_id == AV_CODEC_ID_VP8)
		codec = avcodec_find_decoder_by_name("libvpx");
	else if (alpha && par->codec_id == AV_CODEC_ID_VP9)
		codec = avcodec_find_decoder_by_name("libvpx-vp9");
	if (!codec)
		codec = avcodec_find_decoder(par->codec_id);
	if (!codec) {
		*error = QStringLiteral("No %1 decoder is available in this build.").arg(codecLabel(par->codec_id));
		return false;
	}
	CodecContext cc(avcodec_alloc_context3(codec));
	if (!cc.get() || avcodec_parameters_to_context(cc.get(), par) < 0) {
		*error = QStringLiteral("The video decoder could not be set up.");
		return false;
	}
	cc.get()->thread_count = 2;
	cc.get()->pkt_timebase = st->time_base;
	if (avcodec_open2(cc.get(), codec, nullptr) < 0) {
		*error = QStringLiteral("The %1 decoder could not be opened.").arg(codecLabel(par->codec_id));
		return false;
	}

	if (isCover) {
		if (avcodec_send_packet(cc.get(), &st->attached_pic) < 0) {
			*error = QStringLiteral("The embedded picture is damaged.");
			return false;
		}
		avcodec_send_packet(cc.get(), nullptr);
		if (avcodec_receive_frame(cc.get(), frame) < 0) {
			*error = QStringLiteral("The embedded picture could not be decoded.");
			return false;
		}
		return true;
	}

	if (ctx->duration != AV_NOPTS_VALUE && ctx->duration > 0) {
		const int64_t start = ctx->start_time != AV_NOPTS_VALUE ? ctx->start_time : 0;
		if (av_seek_frame(ctx, -1, start + ctx->duration / 10, AVSEEK_FLAG_BACKWARD) < 0)
			av_seek_frame(ctx, -1, start, AVSEEK_FLAG_BACKWARD);
	}

	Packet pkt;
	if (!pkt.get()) {
		*error = QStringLiteral("Out of memory.");
		return false;
	}
	int decodedPackets = 0;
	for (int readPackets = 0; readPackets < kMaxReadPackets && decodedPackets < kMaxThumbPackets; ++readPackets) {
		const int ret = av_read_frame(ctx, pkt.get());
		if (ret < 0) {
			// End of file or read error: take what the decoder still holds.
			avcodec_send_packet(cc.get(), nullptr);
			if (avcodec_receive_frame(cc.get(), frame) >= 0)
				return true;
			*error = ret == AVERROR_EOF ? QStringLiteral("No picture could be decoded from this file.")
						    : in.describe(ret);
			return false;
		}
		if (pkt.get()->stream_index != st->index) {
			av_packet_unref(pkt.get());
			continue;
		}
		++decodedPackets;
		const int sent = avcodec_send_packet(cc.get(), pkt.get());
		av_packet_unref(pkt.get());
		if (sent < 0 && sent != AVERROR(EAGAIN))
			continue; // a damaged packet: try the next one
		if (avcodec_receive_frame(cc.get(), frame) >= 0)
			return true;
	}
	*error = QStringLiteral("No picture could be decoded from this file.");
	return false;
}

QImage frameToImage(const AVFrame *frame, AVRational sar, int maxSide, QString *error)
{
	const int w = frame->width;
	const int h = frame->height;
	if (w <= 0 || h <= 0 || frame->format < 0) {
		*error = QStringLiteral("The decoded picture is empty.");
		return QImage();
	}
	double displayWidth = double(w);
	if (sar.num > 0 && sar.den > 0)
		displayWidth = double(w) * av_q2d(sar);
	const double scale = std::min(1.0, double(maxSide) / std::max(displayWidth, double(h)));
	const int dw = std::max(1, int(std::lround(displayWidth * scale)));
	const int dh = std::max(1, int(std::lround(double(h) * scale)));
	SwsContext *sws = sws_getContext(w, h, static_cast<AVPixelFormat>(frame->format), dw, dh, AV_PIX_FMT_RGBA,
					 SWS_BILINEAR, nullptr, nullptr, nullptr);
	if (!sws) {
		*error = QStringLiteral("This picture format cannot be converted.");
		return QImage();
	}
	QImage image(dw, dh, QImage::Format_RGBA8888);
	if (image.isNull()) {
		sws_freeContext(sws);
		*error = QStringLiteral("Out of memory.");
		return QImage();
	}
	uint8_t *const dst[4] = {image.bits(), nullptr, nullptr, nullptr};
	const int dstStride[4] = {int(image.bytesPerLine()), 0, 0, 0};
	sws_scale(sws, frame->data, frame->linesize, 0, h, dst, dstStride);
	sws_freeContext(sws);
	return image;
}

QImage mediaThumbnail(const QString &path, int maxSide, int timeoutMs, const std::atomic_bool *stop, QString *error)
{
	MediaInput in;
	if (!in.open(path, timeoutMs, stop, error))
		return QImage();
	const Streams s = pickStreams(in.ctx());
	AVStream *st = s.video ? s.video : s.cover;
	if (!st) {
		*error = QStringLiteral("This file has no picture.");
		return QImage();
	}
	const bool isCover = st == s.cover;
	const bool alpha = !isCover && streamHasAlpha(st);
	Frame frame;
	if (!frame.get()) {
		*error = QStringLiteral("Out of memory.");
		return QImage();
	}
	if (!decodePicture(in, st, isCover, alpha, frame.get(), error))
		return QImage();
	const AVRational sar = av_guess_sample_aspect_ratio(in.ctx(), st, frame.get());
	QImage image = frameToImage(frame.get(), sar, maxSide, error);
	if (image.isNull())
		return image;
	const int rotation = isCover ? 0 : rotationOf(st);
	if (rotation != 0)
		image = image.transformed(QTransform().rotate(rotation)); // positive = clockwise on screen
	const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(frame.get()->format));
	const bool frameAlpha = desc && (desc->flags & AV_PIX_FMT_FLAG_ALPHA);
	return finishThumbnail(image, frameAlpha);
}

bool isCacheFileName(const QString &name)
{
	static const QRegularExpression pattern(QStringLiteral("^[0-9a-f]{16}-\\d+\\.jpg$"));
	return pattern.match(name).hasMatch();
}

} // namespace

// ---------------------------------------------------------------------------
// Synchronous API

QString MetadataWorker::thumbKey(const QString &id, qint64 modifiedMs)
{
	return id + QLatin1Char('-') + QString::number(modifiedMs);
}

ProbeResult MetadataWorker::probe(const Asset &asset, int timeoutMs, const std::atomic_bool *stop)
{
	ProbeResult r;
	r.id = asset.id;
	r.path = asset.path;
	r.modifiedMs = asset.modifiedMs;
	if (asset.cloudOnly) {
		r.error = QStringLiteral("Online-only file: its content is not on this computer and is not downloaded.");
		return r;
	}
	if (!QFileInfo(asset.path).isFile()) {
		r.notFound = true;
		r.error = QStringLiteral("File not found.");
		return r;
	}
	try {
		switch (asset.kind) {
		case AssetKind::Image:
			probeImage(asset, r);
			break;
		case AssetKind::Video:
		case AssetKind::Audio:
			probeMedia(asset.path, timeoutMs, stop, r);
			break;
		case AssetKind::Overlay:
		case AssetKind::Other:
			r.ok = true;
			break;
		}
	} catch (const std::exception &e) {
		r.ok = false;
		r.error = QStringLiteral("The file could not be read (%1).").arg(QString::fromUtf8(e.what()));
	} catch (...) {
		r.ok = false;
		r.error = QStringLiteral("The file could not be read.");
	}
	return r;
}

QImage MetadataWorker::thumbnail(const Asset &asset, int maxSide, int timeoutMs, QString *error,
				 const std::atomic_bool *stop)
{
	QString reason;
	QImage image;
	if (asset.cloudOnly) {
		reason = QStringLiteral("Online-only file: not downloaded for a preview.");
	} else if (!QFileInfo(asset.path).isFile()) {
		reason = QStringLiteral("File not found.");
	} else {
		try {
			switch (asset.kind) {
			case AssetKind::Image:
				image = imageThumbnail(asset.path, maxSide, &reason);
				break;
			case AssetKind::Video:
			case AssetKind::Audio:
				image = mediaThumbnail(asset.path, maxSide, timeoutMs, stop, &reason);
				break;
			case AssetKind::Overlay:
			case AssetKind::Other:
				reason = QStringLiteral("No preview for this type.");
				break;
			}
		} catch (...) {
			image = QImage();
			reason = QStringLiteral("The preview could not be made.");
		}
	}
	if (image.isNull() && error)
		*error = reason.isEmpty() ? QStringLiteral("No preview available.") : reason;
	return image;
}

// ---------------------------------------------------------------------------
// Worker

MetadataWorker::MetadataWorker(const QString &cacheDir, QObject *parent)
	: QObject(parent),
	  m_cacheDir(cacheDir.isEmpty() ? QString() : QDir::cleanPath(QDir::fromNativeSeparators(cacheDir)))
{
}

MetadataWorker::~MetadataWorker()
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_stop.store(true);
		m_queue.clear();
	}
	m_cv.notify_all();
	for (std::thread &t : m_threads)
		if (t.joinable())
			t.join();
}

quint64 MetadataWorker::beginGeneration()
{
	quint64 generation = 0;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		generation = ++m_generation;
		m_queue.clear(); // every queued job belongs to an older generation now
	}
	updatePending();
	return generation;
}

quint64 MetadataWorker::generation() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_generation;
}

void MetadataWorker::cancelAll()
{
	beginGeneration();
}

int MetadataWorker::pendingJobs() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return int(m_queue.size()) + int(m_inFlight.size());
}

void MetadataWorker::requestProbe(const Asset &asset, int priority)
{
	if (asset.missing || asset.cloudOnly || !AssetLibrary::needsProbe(asset.kind))
		return;
	Job job;
	job.type = Job::Type::Probe;
	job.asset = asset;
	job.priority = priority;
	job.key = QStringLiteral("p:") + thumbKey(asset.id, asset.modifiedMs);
	enqueue(std::move(job));
}

void MetadataWorker::requestThumbnail(const Asset &asset, int priority)
{
	const QString key = thumbKey(asset.id, asset.modifiedMs);
	if (m_memory.contains(key) || m_unavailable.contains(key))
		return;
	const bool cacheOnly = asset.missing || asset.cloudOnly;
	if (cacheOnly && (m_cacheOnlyMisses.contains(key) || m_cacheDir.isEmpty()))
		return;
	Job job;
	job.type = Job::Type::Thumbnail;
	job.asset = asset;
	job.cacheOnly = cacheOnly;
	job.priority = priority;
	job.key = (cacheOnly ? QStringLiteral("c:") : QStringLiteral("t:")) + key;
	enqueue(std::move(job));
}

QImage MetadataWorker::cachedThumbnail(const Asset &asset) const
{
	if (const QImage *image = m_memory.object(thumbKey(asset.id, asset.modifiedMs)))
		return *image;
	return QImage();
}

bool MetadataWorker::thumbnailUnavailable(const Asset &asset) const
{
	const QString key = thumbKey(asset.id, asset.modifiedMs);
	if (m_unavailable.contains(key))
		return true;
	return (asset.missing || asset.cloudOnly) && (m_cacheOnlyMisses.contains(key) || m_cacheDir.isEmpty());
}

void MetadataWorker::forgetFailures()
{
	m_unavailable.clear();
	m_cacheOnlyMisses.clear();
}

void MetadataWorker::setDiskCacheLimit(qint64 bytes)
{
	m_diskLimit.store(std::max(bytes, kMinDiskCacheBytes));
}

void MetadataWorker::enqueue(Job job)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_stop.load() || m_inFlight.contains(job.key))
			return;
		for (Job &queued : m_queue) {
			if (queued.key == job.key) {
				queued.priority = std::max(queued.priority, job.priority);
				queued.generation = m_generation;
				return;
			}
		}
		if (int(m_queue.size()) >= kMaxQueuedJobs)
			return;
		job.generation = m_generation;
		m_queue.push_back(std::move(job));
	}
	ensureThreads();
	m_cv.notify_one();
	updatePending();
}

void MetadataWorker::ensureThreads()
{
	if (!m_threads.empty())
		return;
	const unsigned hardware = std::thread::hardware_concurrency();
	const unsigned count = std::max(1u, std::min(unsigned(kMaxThreads), hardware == 0 ? 1u : hardware));
	for (unsigned i = 0; i < count; ++i)
		m_threads.emplace_back([this]() { threadMain(); });
}

void MetadataWorker::threadMain()
{
#ifdef Q_OS_WIN
	// Background CPU and I/O priority: thumbnails never compete with the
	// broadcast engine or a recording.
	SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
#endif
	for (;;) {
		Job job;
		{
			std::unique_lock<std::mutex> lock(m_mutex);
			m_cv.wait(lock, [this]() { return m_stop.load() || !m_queue.empty(); });
			if (m_stop.load())
				return;
			auto best = m_queue.begin();
			for (auto it = m_queue.begin(); it != m_queue.end(); ++it)
				if (it->priority > best->priority)
					best = it;
			job = std::move(*best);
			m_queue.erase(best);
			m_inFlight.insert(job.key);
		}
		postPending();
		try {
			if (job.type == Job::Type::Probe)
				runProbe(job);
			else
				runThumbnail(job);
		} catch (const std::exception &e) {
			log::warn("[assets] background job failed: %s", e.what());
		} catch (...) {
			log::warn("[assets] background job failed");
		}
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			m_inFlight.remove(job.key);
		}
		postPending();
	}
}

void MetadataWorker::runProbe(const Job &job)
{
	const ProbeResult result = probe(job.asset, kProbeTimeoutMs, &m_stop);
	if (m_stop.load())
		return;
	QMetaObject::invokeMethod(
		this, [this, result]() { emit probed(result); }, Qt::QueuedConnection);
}

QString MetadataWorker::diskPath(const QString &key) const
{
	return m_cacheDir.isEmpty() ? QString() : m_cacheDir + QLatin1Char('/') + key + QStringLiteral(".jpg");
}

void MetadataWorker::runThumbnail(const Job &job)
{
	const QString id = job.asset.id;
	const QString key = thumbKey(id, job.asset.modifiedMs);
	const bool cacheOnly = job.cacheOnly;
	QImage image;
	const QString file = diskPath(key);
	if (!file.isEmpty() && QFileInfo::exists(file))
		image.load(file, "JPG");
	QString reason;
	if (image.isNull() && !cacheOnly) {
		image = thumbnail(job.asset, kThumbMaxSide, kThumbTimeoutMs, &reason, &m_stop);
		if (!image.isNull())
			storeOnDisk(id, key, image);
	}
	if (m_stop.load())
		return;
	if (image.isNull()) {
		if (reason.isEmpty())
			reason = job.asset.missing ? QStringLiteral("File not found.")
						   : QStringLiteral("Online-only file: not downloaded for a preview.");
		QMetaObject::invokeMethod(
			this,
			[this, id, key, reason, cacheOnly]() {
				if (cacheOnly)
					m_cacheOnlyMisses.insert(key);
				else
					m_unavailable.insert(key);
				emit thumbnailFailed(id, reason);
			},
			Qt::QueuedConnection);
		return;
	}
	QMetaObject::invokeMethod(
		this,
		[this, id, key, image]() {
			m_memory.insert(key, new QImage(image));
			emit thumbnailReady(id, image);
		},
		Qt::QueuedConnection);
}

void MetadataWorker::storeOnDisk(const QString &id, const QString &key, const QImage &image)
{
	if (m_cacheDir.isEmpty())
		return;
	std::lock_guard<std::mutex> lock(m_diskMutex);
	if (!QDir().mkpath(m_cacheDir))
		return;
	const QString file = diskPath(key);
	{
		QSaveFile out(file);
		if (!out.open(QIODevice::WriteOnly) || !image.save(&out, "JPG", kJpegQuality) || !out.commit())
			return; // an uncommitted QSaveFile leaves nothing behind
	}
	QDir dir(m_cacheDir);
	// Thumbnails of older versions of this file.
	qint64 freed = 0;
	const QString current = key + QStringLiteral(".jpg");
	for (const QFileInfo &fi : dir.entryInfoList({id + QStringLiteral("-*.jpg")}, QDir::Files)) {
		if (fi.fileName() == current || !isCacheFileName(fi.fileName()))
			continue;
		const qint64 size = fi.size();
		if (QFile::remove(fi.filePath()))
			freed += size;
	}
	if (m_diskBytes < 0) {
		m_diskBytes = 0;
		for (const QFileInfo &fi : dir.entryInfoList({QStringLiteral("*.jpg")}, QDir::Files))
			m_diskBytes += fi.size();
	} else {
		m_diskBytes += QFileInfo(file).size() - freed;
	}
	const qint64 limit = m_diskLimit.load();
	if (m_diskBytes <= limit)
		return;
	// Over the cap: remove the oldest thumbnails until 80 % of it is used.
	const QFileInfoList files =
		dir.entryInfoList({QStringLiteral("*.jpg")}, QDir::Files, QDir::Time | QDir::Reversed);
	qint64 total = 0;
	for (const QFileInfo &fi : files)
		total += fi.size();
	const qint64 target = limit / 10 * 8;
	for (const QFileInfo &fi : files) {
		if (total <= target)
			break;
		if (fi.fileName() == current || !isCacheFileName(fi.fileName()))
			continue;
		const qint64 size = fi.size();
		if (QFile::remove(fi.filePath()))
			total -= size;
	}
	m_diskBytes = total;
}

void MetadataWorker::postPending()
{
	QMetaObject::invokeMethod(
		this, [this]() { updatePending(); }, Qt::QueuedConnection);
}

void MetadataWorker::updatePending()
{
	const int pending = pendingJobs();
	if (pending == m_lastPending)
		return;
	m_lastPending = pending;
	emit pendingChanged(pending);
}

} // namespace spindle::assets

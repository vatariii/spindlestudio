// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/TestMedia.hpp"

#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFont>
#include <QImage>
#include <QLinearGradient>
#include <QPainter>
#include <QSaveFile>

#include <cmath>

namespace spindle::testmedia {

namespace {
constexpr double kPi = 3.14159265358979323846;
}

QString ensureTestCard(const QString &dir, QString *error)
{
	const QString path = QDir(dir).filePath(QStringLiteral("spindle-test-card.png"));
	if (QFile::exists(path))
		return path;
	QDir().mkpath(dir);

	const int w = 1920, h = 1080;
	QImage img(w, h, QImage::Format_ARGB32);
	img.fill(QColor(0x11, 0x12, 0x18));
	QPainter p(&img);
	p.setRenderHint(QPainter::Antialiasing);

	// 60 px grid
	p.setPen(QPen(QColor(0x25, 0x26, 0x34), 1));
	for (int x = 0; x <= w; x += 60)
		p.drawLine(x, 0, x, h);
	for (int y = 0; y <= h; y += 60)
		p.drawLine(0, y, w, y);

	// Pearl colour bars (Vatari accents + neutrals)
	const QColor bars[] = {QColor(0xEE, 0xEB, 0xF5), QColor(0xF3, 0xC6, 0x9A), QColor(0xE9, 0xC2, 0x7A),
			       QColor(0xC8, 0x9B, 0xBE), QColor(0xC3, 0xB1, 0xF2), QColor(0x9F, 0x94, 0xEE),
			       QColor(0x62, 0xD2, 0xA2), QColor(0xF0, 0x52, 0x5B)};
	const int barW = 180, barH = 300, barX0 = (w - barW * 8) / 2, barY = 180;
	for (int i = 0; i < 8; i++)
		p.fillRect(barX0 + i * barW, barY, barW, barH, bars[i]);

	// Luma ramp (limited-range check: 16..235 should read as black..white)
	QLinearGradient ramp(barX0, 0, barX0 + barW * 8, 0);
	ramp.setColorAt(0.0, Qt::black);
	ramp.setColorAt(1.0, Qt::white);
	p.fillRect(barX0, barY + barH + 30, barW * 8, 70, ramp);

	// Centre circle and crosshair
	p.setPen(QPen(QColor(0xEE, 0xEB, 0xF5), 3));
	p.setBrush(Qt::NoBrush);
	p.drawEllipse(QPointF(w / 2.0, h / 2.0), 380, 380);
	p.drawLine(w / 2 - 40, h / 2, w / 2 + 40, h / 2);
	p.drawLine(w / 2, h / 2 - 40, w / 2, h / 2 + 40);

	// Corner markers (edge-of-frame check)
	p.setPen(QPen(QColor(0xF3, 0xC6, 0x9A), 6));
	const int m = 24, l = 90;
	p.drawLine(m, m, m + l, m);
	p.drawLine(m, m, m, m + l);
	p.drawLine(w - m, m, w - m - l, m);
	p.drawLine(w - m, m, w - m, m + l);
	p.drawLine(m, h - m, m + l, h - m);
	p.drawLine(m, h - m, m, h - m - l);
	p.drawLine(w - m, h - m, w - m - l, h - m);
	p.drawLine(w - m, h - m, w - m, h - m - l);

	QFont f(QStringLiteral("Segoe UI"));
	f.setPixelSize(64);
	f.setWeight(QFont::DemiBold);
	p.setFont(f);
	p.setPen(QColor(0xEE, 0xEB, 0xF5));
	p.drawText(QRect(0, 640, w, 90), Qt::AlignCenter, QStringLiteral("Spindle Studio test card"));
	f.setPixelSize(32);
	f.setWeight(QFont::Normal);
	p.setFont(f);
	p.setPen(QColor(0xB8, 0xB4, 0xC8));
	p.drawText(QRect(0, 730, w, 50), Qt::AlignCenter,
		   QStringLiteral("1920 × 1080 · generated locally · Rec. 709 limited-range check ramp above"));
	p.end();

	if (!img.save(path, "PNG")) {
		if (error)
			*error = QStringLiteral("Could not write %1").arg(QDir::toNativeSeparators(path));
		return QString();
	}
	return path;
}

namespace {
bool writeWav(const QString &path, const QByteArray &pcm, int rate, int channels, QString *error)
{
	QSaveFile f(path);
	if (!f.open(QIODevice::WriteOnly)) {
		if (error)
			*error = f.errorString();
		return false;
	}
	QDataStream ds(&f);
	ds.setByteOrder(QDataStream::LittleEndian);
	const quint32 dataBytes = quint32(pcm.size());
	f.write("RIFF", 4);
	ds << quint32(36 + dataBytes);
	f.write("WAVEfmt ", 8);
	ds << quint32(16) << quint16(1) << quint16(channels) << quint32(rate) << quint32(rate * channels * 2)
	   << quint16(channels * 2) << quint16(16);
	f.write("data", 4);
	ds << dataBytes;
	f.write(pcm);
	if (!f.commit()) {
		if (error)
			*error = f.errorString();
		return false;
	}
	return true;
}
} // namespace

QString ensureSteadyTone(const QString &dir, int hz, QString *error)
{
	const QString path = QDir(dir).filePath(QStringLiteral("spindle-tone-%1hz.wav").arg(hz));
	if (QFile::exists(path))
		return path;
	QDir().mkpath(dir);
	// 10 s holds a whole number of cycles for any integer frequency, so the
	// loop point is seamless.
	const int rate = 48000, channels = 2, seconds = 10;
	const int frames = rate * seconds;
	const double amp = std::pow(10.0, -18.0 / 20.0) * 32767.0;
	QByteArray pcm;
	pcm.resize(frames * channels * 2);
	auto *out = reinterpret_cast<int16_t *>(pcm.data());
	for (int i = 0; i < frames; i++) {
		const auto s = int16_t(std::lround(amp * std::sin(2.0 * kPi * hz * double(i) / rate)));
		out[i * 2] = s;
		out[i * 2 + 1] = s;
	}
	return writeWav(path, pcm, rate, channels, error) ? path : QString();
}

QString ensureTone(const QString &dir, QString *error)
{
	const QString path = QDir(dir).filePath(QStringLiteral("spindle-test-tone.wav"));
	if (QFile::exists(path))
		return path;
	QDir().mkpath(dir);

	const int rate = 48000, channels = 2, seconds = 10;
	const int frames = rate * seconds;
	const double amp = std::pow(10.0, -20.0 / 20.0) * 32767.0;
	QByteArray pcm;
	pcm.resize(frames * channels * 2);
	auto *out = reinterpret_cast<int16_t *>(pcm.data());
	for (int i = 0; i < frames; i++) {
		const double t = double(i) / rate;
		const double inSecond = std::fmod(t, 1.0);
		// 250 ms bursts with 5 ms raised-cosine edges (no clicks).
		double env = 0.0;
		if (inSecond < 0.25) {
			const double edge = 0.005;
			env = 1.0;
			if (inSecond < edge)
				env = 0.5 - 0.5 * std::cos(kPi * inSecond / edge);
			else if (inSecond > 0.25 - edge)
				env = 0.5 - 0.5 * std::cos(kPi * (0.25 - inSecond) / edge);
		}
		const auto s = int16_t(std::lround(amp * env * std::sin(2.0 * kPi * 1000.0 * t)));
		out[i * 2] = s;
		out[i * 2 + 1] = s;
	}

	QSaveFile f(path);
	if (!f.open(QIODevice::WriteOnly)) {
		if (error)
			*error = f.errorString();
		return QString();
	}
	QDataStream ds(&f);
	ds.setByteOrder(QDataStream::LittleEndian);
	const quint32 dataBytes = quint32(pcm.size());
	f.write("RIFF", 4);
	ds << quint32(36 + dataBytes);
	f.write("WAVEfmt ", 8);
	ds << quint32(16) << quint16(1) << quint16(channels) << quint32(rate) << quint32(rate * channels * 2)
	   << quint16(channels * 2) << quint16(16);
	f.write("data", 4);
	ds << dataBytes;
	f.write(pcm);
	if (!f.commit()) {
		if (error)
			*error = f.errorString();
		return QString();
	}
	return path;
}

} // namespace spindle::testmedia

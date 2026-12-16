// SPDX-License-Identifier: GPL-2.0-or-later
//
// Alert media: reading an alert pack folder and checking its files.
//
// Studio references the owner's files where they are; it never copies,
// converts or uploads them. A pack is a folder with clips (transparent WebM
// is the expected format, played as is) and matching sounds; the usual
// layout is Visuals/ and Audio/, and the files are matched to alert kinds by
// name (Follower, Subscriber, Gifted, Bits, Raid). Review copies in a
// Previews folder and alternate mixes are never picked automatically.
//
// probeMedia() reads only container headers (WebM/Matroska EBML, MP3 frame
// headers, WAV chunks), with fixed read limits, so a damaged or hostile file
// cannot make it read without bound.
#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace spindle::alerts {

struct MediaInfo {
	bool ok = false;      // the file exists, has an allowed type and size, and its header was read
	QString problem;      // why not (empty when ok)
	QString format;       // "webm", "mp3", "wav", ... (from the content where it was read)
	QString codec;        // video codec id from the container ("V_VP9"), when known
	qint64 bytes = 0;
	int width = 0;        // video only
	int height = 0;
	double seconds = -1;  // -1 when the container does not say
	bool alpha = false;   // video: the track declares an alpha channel
	bool isVideo = false;
	bool checking = false; // AlertEngine::media(): not checked yet (a worker thread is reading it)
};

MediaInfo probeMedia(const QString &file);

QStringList videoExtensions(); // without dots
QStringList audioExtensions();

struct PackFile {
	QString kindKey; // follow, sub, gift, bits, raid ("" when not matched)
	QString video;   // absolute paths
	QString audio;
};

struct PackScan {
	bool ok = false;
	QString problem;
	QString name;    // from README "Suggested set name:" or the folder name
	QString folder;  // absolute
	QVector<PackFile> files; // one per matched kind, in alert-kind order
	int videosFound = 0;
	int soundsFound = 0;
};

// Kind keys the pack is matched against, in order. Resubscriptions use the
// subscription clip unless the owner maps one.
QStringList packKindKeys();
PackScan scanPack(const QString &folder);

// Plain-text check: does the audio last as long as the video (within 0.1 s)?
// Returns an empty string when aligned or unknown, otherwise a short note.
QString alignmentNote(const MediaInfo &video, const MediaInfo &audio);

} // namespace spindle::alerts

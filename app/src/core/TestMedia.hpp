// SPDX-License-Identifier: GPL-2.0-or-later
//
// Locally generated test assets (no downloads, no third-party media):
//  * a 1920x1080 test card PNG drawn with QPainter;
//  * a 10 s, 48 kHz stereo WAV with a pulsed 1 kHz tone at -20 dBFS, so meters
//    and recordings show real, verifiable audio.
#pragma once

#include <QString>

namespace spindle::testmedia {

QString ensureTestCard(const QString &dir, QString *error = nullptr);
QString ensureTone(const QString &dir, QString *error = nullptr);
// A continuous sine at `hz` (10 s, 48 kHz stereo, -18 dBFS) that loops without
// a click; used to tell recorded audio tracks apart.
QString ensureSteadyTone(const QString &dir, int hz, QString *error = nullptr);

} // namespace spindle::testmedia

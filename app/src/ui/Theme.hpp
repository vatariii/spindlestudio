// SPDX-License-Identifier: GPL-2.0-or-later
//
// Spindle Studio visual tokens. Dark midnight surfaces with a restrained
// lavender accent and a warm secondary. No blur, no animated gradients.
// Sizes: body 10.5 pt (~14 px), labels 9.5 pt, headings 17 pt (~22 px),
// major actions 38-40 px tall.
#pragma once

#include <QColor>
#include <QString>

class QApplication;

namespace spindle::ui::theme {

// Stage 2 tokens: canvas #101117, panel #191B23, elevated #232531,
// border #343642, text #F3F1F7 / #B8B5C4 / #9693A4, accent #C9B5EE,
// warm #E7C6A9, live/rec #EF6F89 (dark text on red fills), healthy #91D0AF,
// warning #E5BB73.
inline const QColor bg0{0x10, 0x11, 0x17};  // canvas
inline const QColor bg1{0x19, 0x1B, 0x23};  // panel
inline const QColor bg2{0x23, 0x25, 0x31};  // elevated / controls
inline const QColor bg3{0x2B, 0x2D, 0x3A};  // hover
inline const QColor bg4{0x3A, 0x3C, 0x4A};  // pressed / selected
inline const QColor line{0x34, 0x36, 0x42}; // border
inline const QColor text0{0xF3, 0xF1, 0xF7};
inline const QColor text1{0xB8, 0xB5, 0xC4};
inline const QColor text2{0x96, 0x93, 0xA4};
inline const QColor lilac{0xC9, 0xB5, 0xEE};    // accent
inline const QColor lavender{0xB0, 0xA0, 0xE6}; // accent fills (meters, sliders)
inline const QColor peach{0xE7, 0xC6, 0xA9};    // warm
inline const QColor gold{0xE5, 0xBB, 0x73};
inline const QColor mauve{0xC8, 0x9B, 0xBE};
inline const QColor rec{0xEF, 0x6F, 0x89};      // live / recording
inline const QColor onRec{0x1A, 0x10, 0x14};    // text and icons on rec fills
inline const QColor onAccent{0x14, 0x12, 0x1C}; // text and icons on lilac (primary) fills
inline const QColor ok{0x91, 0xD0, 0xAF};       // healthy
inline const QColor warn{0xE5, 0xBB, 0x73};     // warning

QString fontFamily();
void apply(QApplication &app);
QString styleSheet();

} // namespace spindle::ui::theme

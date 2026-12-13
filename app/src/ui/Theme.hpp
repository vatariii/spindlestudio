// SPDX-License-Identifier: GPL-2.0-or-later
//
// Spindle Studio visual tokens. Dark charcoal / midnight surfaces with a
// restrained pearlescent Vatari accent set. No blur, no animated gradients;
// the only gradient is a static hairline used for the active navigation mark.
#pragma once

#include <QColor>
#include <QString>

class QApplication;

namespace spindle::ui::theme {

inline const QColor bg0{0x0B, 0x0C, 0x10};
inline const QColor bg1{0x11, 0x12, 0x18};
inline const QColor bg2{0x16, 0x17, 0x1F};
inline const QColor bg3{0x1D, 0x1E, 0x28};
inline const QColor bg4{0x25, 0x26, 0x34};
inline const QColor line{0x2A, 0x2B, 0x38};
inline const QColor text0{0xEE, 0xEB, 0xF5};
inline const QColor text1{0xB8, 0xB4, 0xC8};
inline const QColor text2{0x8A, 0x86, 0x9C};
inline const QColor lilac{0xC3, 0xB1, 0xF2};
inline const QColor lavender{0x9F, 0x94, 0xEE};
inline const QColor peach{0xF3, 0xC6, 0x9A};
inline const QColor gold{0xE9, 0xC2, 0x7A};
inline const QColor mauve{0xC8, 0x9B, 0xBE};
inline const QColor rec{0xF0, 0x52, 0x5B};
inline const QColor ok{0x62, 0xD2, 0xA2};
inline const QColor warn{0xF0, 0xB3, 0x5B};

QString fontFamily();
void apply(QApplication &app);
QString styleSheet();

} // namespace spindle::ui::theme

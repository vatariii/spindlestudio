// SPDX-License-Identifier: GPL-2.0-or-later
//
// Original line icons drawn for Spindle Studio (24 px grid, 1.75 px stroke),
// rendered from SVG at the exact device size so they stay crisp at 100, 125
// and 150 % scaling. Normal / active / disabled / checked colours come from
// the theme tokens.
#pragma once

#include <QColor>
#include <QIcon>
#include <QString>

namespace spindle::ui {

QIcon icon(const QString &name);
QIcon icon(const QString &name, const QColor &color);
QString iconForSourceType(const QString &typeId);

} // namespace spindle::ui

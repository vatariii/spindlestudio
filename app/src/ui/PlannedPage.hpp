// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QScrollArea>

namespace spindle::ui {

// Honest roadmap page for a module that does not exist in Stage 1. It shows
// no simulated data and has no controls that pretend to work.
class PlannedPage final : public QScrollArea {
	Q_OBJECT

public:
	PlannedPage(const QString &key, QWidget *parent = nullptr);
};

} // namespace spindle::ui

// SPDX-License-Identifier: GPL-2.0-or-later
//
// Wording shared by the Activity page and the Broadcast activity dock, so an
// event reads the same everywhere. Names and texts from Twitch are always
// treated as plain text.
#pragma once

#include "twitch/TwitchEvents.hpp"

#include <QString>

class QWidget;

namespace spindle::ui::activityfmt {

struct TypeInfo {
	QString label;
	QString icon;
};

TypeInfo typeInfo(const QString &type);
QString summary(const twitch::ActivityEvent &e);
QWidget *makeRow(const twitch::ActivityEvent &e, QWidget *parent);
QString eventSubChipText(twitch::EventSubState s);
QString eventSubChipTone(twitch::EventSubState s);

} // namespace spindle::ui::activityfmt

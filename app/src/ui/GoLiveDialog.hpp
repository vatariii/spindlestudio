// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QDialog>

namespace spindle {
class Studio;
}

namespace spindle::ui {

// Explicit confirmation before a stream starts. Names the channel (when a
// Twitch account is connected), service, server, scene, video and audio
// tracks. Never shows the stream key. "Go live" is never the default button.
class GoLiveDialog final : public QDialog {
	Q_OBJECT

public:
	GoLiveDialog(Studio *studio, const QString &channelName, QWidget *parent = nullptr);

	// Returns false (and a reason) when streaming cannot start at all.
	static bool canOffer(Studio *studio, QString *reason);
};

} // namespace spindle::ui

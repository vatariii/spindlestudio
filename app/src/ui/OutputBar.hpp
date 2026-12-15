// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "engine/EngineTypes.hpp"

#include <QFrame>
#include <QTimer>

#include <functional>

class QLabel;
class QPushButton;
class QToolButton;

namespace spindle {
class Studio;
}

namespace spindle::ui {

// Studio header and transport: the program context (scene, collection, page)
// plus recording and streaming controls with explicit asynchronous states,
// driven only by engine output signals. It sits above every page. "Live" is
// shown only after the stream output reports that it started; End stream is
// always on the bar while a stream is connecting, live or reconnecting.
class OutputBar final : public QFrame {
	Q_OBJECT

public:
	explicit OutputBar(Studio *studio, QWidget *parent = nullptr);

	QPushButton *recordButton() const { return m_record; }
	QPushButton *liveButton() const { return m_live; }
	void toggleRecording();
	// Opens the confirmation; never starts a stream without it.
	void requestGoLive();
	void requestEndStream();
	// Name of the connected Twitch channel for the confirmation (empty when
	// no account is connected).
	void setChannelNameProvider(std::function<QString()> provider) { m_channelName = std::move(provider); }
	// Name of the page shown below the header, for the context line.
	void setPageName(const QString &page);

private:
	void applyStatus(const engine::OutputStatus &status);
	void applyStream(const engine::StreamStatus &status);
	void tick();
	void updateContext();

	Studio *m_studio;
	QString m_page;
	QLabel *m_contextTitle;
	QLabel *m_contextDetail;
	QLabel *m_recChip;
	QPushButton *m_record;
	QLabel *m_dot;
	QLabel *m_status;
	QLabel *m_detail;
	QToolButton *m_openFolder;

	QLabel *m_liveChip;
	QLabel *m_streamStatus;
	QLabel *m_streamDetail;
	QPushButton *m_live;

	QTimer m_timer;
	engine::OutputPhase m_phase = engine::OutputPhase::Inactive;
	engine::StreamPhase m_streamPhase = engine::StreamPhase::Idle;
	std::function<QString()> m_channelName;
};

} // namespace spindle::ui

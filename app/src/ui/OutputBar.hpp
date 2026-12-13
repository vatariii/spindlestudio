// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "engine/EngineTypes.hpp"

#include <QFrame>
#include <QTimer>

class QLabel;
class QPushButton;

namespace spindle {
class Studio;
}

namespace spindle::ui {

// Record control with explicit asynchronous states (idle, starting, active,
// stopping, failed) driven only by engine output signals. Go Live is shown
// as unavailable: Stage 1 has no stream output at all.
class OutputBar final : public QFrame {
	Q_OBJECT

public:
	explicit OutputBar(Studio *studio, QWidget *parent = nullptr);

	QPushButton *recordButton() const { return m_record; }
	void toggleRecording();

private:
	void applyStatus(const engine::OutputStatus &status);
	void tick();

	Studio *m_studio;
	QPushButton *m_record;
	QLabel *m_dot;
	QLabel *m_status;
	QLabel *m_detail;
	QPushButton *m_openFolder;
	QPushButton *m_goLive;
	QTimer m_timer;
	engine::OutputPhase m_phase = engine::OutputPhase::Inactive;
};

} // namespace spindle::ui

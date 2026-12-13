// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/OutputBar.hpp"

#include "app/Studio.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QUrl>

namespace spindle::ui {

using namespace engine;

OutputBar::OutputBar(Studio *studio, QWidget *parent) : QFrame(parent), m_studio(studio)
{
	setObjectName(QStringLiteral("Panel"));
	auto *lay = new QHBoxLayout(this);
	lay->setContentsMargins(12, 8, 12, 8);
	lay->setSpacing(10);

	m_record = button(QStringLiteral("Start recording"), QStringLiteral("record"), this);
	m_record->setIcon(icon(QStringLiteral("record"), theme::rec));
	m_record->setIconSize(QSize(16, 16));
	m_record->setAccessibleName(QStringLiteral("Start recording"));
	m_record->setToolTip(QStringLiteral("Record the program output to a local file (Ctrl+R)"));
	lay->addWidget(m_record);

	m_dot = new QLabel(this);
	m_dot->setFixedSize(10, 10);
	lay->addWidget(m_dot);

	auto *texts = new QVBoxLayout;
	texts->setSpacing(0);
	m_status = label(QStringLiteral("Not recording"), "Value", this);
	m_detail = elidedLabel(QString(), this);
	m_detail->setObjectName(QStringLiteral("Hint"));
	m_detail->setTextInteractionFlags(Qt::TextSelectableByMouse);
	m_detail->setMinimumWidth(120);
	texts->addWidget(m_status);
	texts->addWidget(m_detail);
	lay->addLayout(texts, 1);

	m_openFolder = button(QStringLiteral("Recordings folder"), QStringLiteral("ghost"), this);
	m_openFolder->setIcon(icon(QStringLiteral("folder")));
	m_openFolder->setToolTip(QStringLiteral("Open the recording folder in Explorer"));
	lay->addWidget(m_openFolder);

	m_goLive = button(QStringLiteral("Go Live"), QString(), this);
	m_goLive->setIcon(icon(QStringLiteral("live")));
	m_goLive->setEnabled(false);
	m_goLive->setAccessibleName(QStringLiteral("Go Live, unavailable in Stage 1"));
	m_goLive->setToolTip(QStringLiteral("Streaming is not part of Stage 1. This build contains no stream output, "
					    "stream key storage or Twitch connection, so it cannot go live."));
	lay->addWidget(m_goLive);
	auto *liveNote = chip(QStringLiteral("Stage 2"), QStringLiteral("planned"), this);
	liveNote->setToolTip(m_goLive->toolTip());
	lay->addWidget(liveNote);

	connect(m_record, &QPushButton::clicked, this, &OutputBar::toggleRecording);
	connect(m_openFolder, &QPushButton::clicked, this, [this]() {
		const QString dir = m_studio->settings().profile().recording.directory;
		QDir().mkpath(dir);
		QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
	});
	connect(m_studio->engine(), &BroadcastEngine::recordingStatusChanged, this, &OutputBar::applyStatus);
	// The idle line names the recording folder, which Settings can change.
	connect(m_studio, &Studio::profileChanged, this, [this]() {
		if (m_phase == OutputPhase::Inactive || m_phase == OutputPhase::Failed)
			applyStatus(m_studio->engine()->recordingStatus());
	});
	m_timer.setInterval(500);
	connect(&m_timer, &QTimer::timeout, this, &OutputBar::tick);
	applyStatus(m_studio->engine()->recordingStatus());
}

void OutputBar::toggleRecording()
{
	if (m_phase == OutputPhase::Active || m_phase == OutputPhase::Starting) {
		m_studio->stopRecording();
		return;
	}
	if (m_phase == OutputPhase::Stopping)
		return;
	QString error;
	if (!m_studio->startRecording(&error) && !error.isEmpty())
		applyStatus(m_studio->engine()->recordingStatus());
}

void OutputBar::applyStatus(const OutputStatus &status)
{
	m_phase = status.phase;
	QString state = QStringLiteral("idle");
	QColor dot = theme::bg4;
	switch (status.phase) {
	case OutputPhase::Inactive:
		m_record->setText(QStringLiteral("Start recording"));
		m_record->setEnabled(true);
		m_status->setText(QStringLiteral("Not recording"));
		setElidedText(m_detail, status.path.isEmpty()
					  ? QStringLiteral("Saves to %1").arg(QDir::toNativeSeparators(
						    m_studio->settings().profile().recording.directory))
					  : QStringLiteral("Last file: %1").arg(QDir::toNativeSeparators(status.path)));
		setTone(m_status, QString());
		m_timer.stop();
		break;
	case OutputPhase::Starting:
		state = QStringLiteral("pending");
		m_record->setText(QStringLiteral("Starting…"));
		m_record->setEnabled(false);
		m_status->setText(QStringLiteral("Starting the encoder"));
		setElidedText(m_detail, status.encoderName);
		dot = theme::warn;
		break;
	case OutputPhase::Active:
		state = QStringLiteral("active");
		m_record->setText(QStringLiteral("Stop recording"));
		m_record->setEnabled(true);
		dot = theme::rec;
		m_timer.start();
		tick();
		break;
	case OutputPhase::Stopping:
		state = QStringLiteral("pending");
		m_record->setText(QStringLiteral("Stopping…"));
		m_record->setEnabled(false);
		m_status->setText(QStringLiteral("Finishing the file"));
		dot = theme::warn;
		break;
	case OutputPhase::Failed:
		m_record->setText(QStringLiteral("Start recording"));
		m_record->setEnabled(true);
		m_status->setText(QStringLiteral("Recording failed"));
		setTone(m_status, QStringLiteral("error"));
		setElidedText(m_detail, status.lastError);
		dot = theme::rec;
		m_timer.stop();
		break;
	}
	m_record->setAccessibleName(m_record->text());
	m_record->setProperty("state", state);
	repolish(m_record);
	m_record->setIcon(icon(status.phase == OutputPhase::Active ? QStringLiteral("stop") : QStringLiteral("record"),
			       status.phase == OutputPhase::Active ? QColor(Qt::white) : theme::rec));
	m_dot->setStyleSheet(QStringLiteral("background:%1;border-radius:5px;").arg(dot.name()));
}

void OutputBar::tick()
{
	const OutputStatus s = m_studio->engine()->recordingStatus();
	if (s.phase != OutputPhase::Active)
		return;
	m_status->setText(QStringLiteral("Recording · %1").arg(formatDuration(s.elapsedMs)));
	QString detail = QFileInfo(s.path).fileName();
	if (!s.encoderName.isEmpty())
		detail += QStringLiteral(" · ") + s.encoderName;
	if (s.totalFrames > 0)
		detail += QStringLiteral(" · %1 dropped of %2 frames").arg(s.droppedFrames).arg(s.totalFrames);
	setElidedText(m_detail, detail);
}

} // namespace spindle::ui

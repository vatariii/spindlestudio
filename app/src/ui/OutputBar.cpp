// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/OutputBar.hpp"

#include "app/Studio.hpp"
#include "core/Paths.hpp"
#include "ui/GoLiveDialog.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QToolButton>
#include <QUrl>

namespace spindle::ui {

using namespace engine;

OutputBar::OutputBar(Studio *studio, QWidget *parent) : QFrame(parent), m_studio(studio)
{
	// The studio header: always visible above every page, so recording and
	// streaming are never more than one click away. Left: the program
	// context (current scene, collection, page). Right: recording and
	// streaming, each with a text state, a duration and its own control.
	setObjectName(QStringLiteral("StudioHeader"));
	setAccessibleName(QStringLiteral("Studio header"));
	auto *lay = new QHBoxLayout(this);
	lay->setContentsMargins(16, 8, 12, 8);
	lay->setSpacing(10);

	auto *context = new QVBoxLayout;
	context->setSpacing(0);
	m_contextTitle = elidedLabel(QString(), this);
	m_contextTitle->setObjectName(QStringLiteral("HeaderTitle"));
	m_contextTitle->setMinimumWidth(120);
	m_contextDetail = elidedLabel(QString(), this);
	m_contextDetail->setObjectName(QStringLiteral("Hint"));
	m_contextDetail->setMinimumWidth(120);
	context->addWidget(m_contextTitle);
	context->addWidget(m_contextDetail);
	lay->addLayout(context, 3);

	auto *recTexts = new QVBoxLayout;
	recTexts->setSpacing(0);
	auto *recTop = new QHBoxLayout;
	recTop->setSpacing(8);
	m_dot = new QLabel(this);
	m_dot->setFixedSize(10, 10);
	m_recChip = chip(QStringLiteral("REC"), QStringLiteral("rec"), this);
	m_recChip->hide();
	m_status = elidedLabel(QStringLiteral("Not recording"), this);
	m_status->setObjectName(QStringLiteral("Value"));
	recTop->addWidget(m_dot, 0, Qt::AlignVCenter);
	recTop->addWidget(m_recChip);
	recTop->addWidget(m_status, 1);
	m_detail = elidedLabel(QString(), this);
	m_detail->setObjectName(QStringLiteral("Hint"));
	m_detail->setTextInteractionFlags(Qt::TextSelectableByMouse);
	m_detail->setMinimumWidth(110);
	recTexts->addLayout(recTop);
	recTexts->addWidget(m_detail);
	lay->addLayout(recTexts, 2);

	m_openFolder = toolButton(QStringLiteral("folder"), QStringLiteral("Open the recording folder in Explorer"), this);
	m_openFolder->setAccessibleName(QStringLiteral("Open recordings folder"));
	lay->addWidget(m_openFolder);

	m_record = button(QStringLiteral("Start recording"), QStringLiteral("record"), this);
	m_record->setObjectName(QStringLiteral("TransportButton"));
	m_record->setIcon(icon(QStringLiteral("record"), theme::rec));
	m_record->setIconSize(QSize(16, 16));
	m_record->setAccessibleName(QStringLiteral("Start recording"));
	m_record->setToolTip(QStringLiteral("Record the program output to a local file (Ctrl+R)"));
	m_record->setMinimumWidth(150);
	lay->addWidget(m_record);

	auto *sep = new QFrame(this);
	sep->setObjectName(QStringLiteral("Divider"));
	sep->setFixedWidth(1);
	lay->addWidget(sep);

	auto *streamTexts = new QVBoxLayout;
	streamTexts->setSpacing(0);
	auto *streamTop = new QHBoxLayout;
	streamTop->setSpacing(8);
	m_liveChip = chip(QStringLiteral("LIVE"), QStringLiteral("live"), this);
	m_liveChip->hide();
	m_streamStatus = elidedLabel(QStringLiteral("Not streaming"), this);
	m_streamStatus->setObjectName(QStringLiteral("Value"));
	streamTop->addWidget(m_liveChip);
	streamTop->addWidget(m_streamStatus, 1);
	m_streamDetail = elidedLabel(QString(), this);
	m_streamDetail->setObjectName(QStringLiteral("Hint"));
	m_streamDetail->setMinimumWidth(130);
	streamTexts->addLayout(streamTop);
	streamTexts->addWidget(m_streamDetail);
	lay->addLayout(streamTexts, 3);

	m_live = button(QStringLiteral("Go Live"), QStringLiteral("primary"), this);
	m_live->setObjectName(QStringLiteral("TransportButton"));
	m_live->setIcon(icon(QStringLiteral("live")));
	m_live->setIconSize(QSize(16, 16));
	m_live->setMinimumWidth(132);
	lay->addWidget(m_live);

	BroadcastEngine *engine = m_studio->engine();
	connect(engine, &BroadcastEngine::currentSceneChanged, this, &OutputBar::updateContext);
	connect(engine, &BroadcastEngine::scenesChanged, this, &OutputBar::updateContext);
	connect(m_studio, &Studio::activeCollectionChanged, this, &OutputBar::updateContext);

	connect(m_live, &QPushButton::clicked, this, [this]() {
		switch (m_streamPhase) {
		case StreamPhase::Idle:
		case StreamPhase::Failed:
			requestGoLive();
			break;
		case StreamPhase::Connecting:
		case StreamPhase::Reconnecting:
		case StreamPhase::Validating:
			m_studio->cancelStreaming();
			break;
		case StreamPhase::Live:
			requestEndStream();
			break;
		case StreamPhase::Stopping:
			// A second press while stopping forces the stop.
			m_studio->cancelStreaming();
			break;
		}
	});
	connect(m_studio->engine(), &BroadcastEngine::streamingStatusChanged, this, &OutputBar::applyStream);
	connect(m_studio, &Studio::streamKeyChanged, this,
		[this]() { applyStream(m_studio->engine()->streamingStatus()); });

	connect(m_record, &QPushButton::clicked, this, &OutputBar::toggleRecording);
	connect(m_openFolder, &QToolButton::clicked, this, [this]() {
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
	applyStream(m_studio->engine()->streamingStatus());
	updateContext();
}

void OutputBar::setPageName(const QString &page)
{
	m_page = page;
	updateContext();
}

void OutputBar::updateContext()
{
	const QString current = m_studio->engine()->currentSceneUuid();
	QString scene;
	for (const SceneInfo &s : m_studio->engine()->scenes())
		if (s.uuid == current)
			scene = s.name;
	setElidedText(m_contextTitle, scene.isEmpty() ? QStringLiteral("No scene") : scene);
	m_contextTitle->setToolTip(QStringLiteral("Program scene: %1").arg(scene.isEmpty() ? QStringLiteral("none") : scene));
	QStringList parts;
	parts << QStringLiteral("Program scene");
	if (!m_studio->activeCollection().isEmpty())
		parts << m_studio->activeCollection();
	if (!m_page.isEmpty())
		parts << m_page;
	setElidedText(m_contextDetail, parts.join(QStringLiteral(" · ")));
}

void OutputBar::requestGoLive()
{
	QString reason;
	if (!GoLiveDialog::canOffer(m_studio, &reason)) {
		showError(window(), QStringLiteral("Cannot go live yet"), reason);
		return;
	}
	GoLiveDialog dlg(m_studio, m_channelName ? m_channelName() : QString(), window());
	if (dlg.exec() != QDialog::Accepted)
		return;
	QString error;
	if (!m_studio->startStreaming(&error) && !error.isEmpty())
		applyStream(m_studio->engine()->streamingStatus());
}

void OutputBar::requestEndStream()
{
	if (m_streamPhase != StreamPhase::Live)
		return;
	if (!confirm(window(), QStringLiteral("End the stream?"),
		     QStringLiteral("The stream stops after the remaining buffered video is sent."),
		     QStringLiteral("End stream"), true))
		return;
	m_studio->stopStreaming();
}

void OutputBar::applyStream(const StreamStatus &status)
{
	m_streamPhase = status.phase;
	QString button = QStringLiteral("Go Live");
	QString variant = QStringLiteral("primary");
	QString text;
	QString detail;
	bool chipVisible = false;
	QString iconName = QStringLiteral("live");
	switch (status.phase) {
	case StreamPhase::Idle: {
		text = QStringLiteral("Not streaming");
		const StreamConfig &cfg = m_studio->settings().profile().stream;
		QString reason;
		m_streamDetail->setToolTip(QString());
		if (!GoLiveDialog::canOffer(m_studio, &reason)) {
			// The header keeps a short form; the full reason is the tooltip
			// and is repeated in the Go Live sheet.
			detail = m_studio->hasStreamKey(cfg.service) ? reason : QStringLiteral("Setup needed · Settings › Stream");
			m_streamDetail->setToolTip(reason);
		}
		else
			detail = cfg.service == QLatin1String("twitch") ? QStringLiteral("Twitch · ready")
									: QStringLiteral("Custom server · ready");
		if (status.bytesSent > 0)
			detail = QStringLiteral("Last stream: %1 · %2 sent · %3 dropped frames")
					 .arg(formatDuration(status.elapsedMs), formatBytes(status.bytesSent))
					 .arg(status.droppedFrames);
		break;
	}
	case StreamPhase::Validating:
		text = QStringLiteral("Checking settings…");
		button = QStringLiteral("Cancel");
		variant = QString();
		break;
	case StreamPhase::Connecting:
		text = QStringLiteral("Connecting to %1…").arg(status.serviceName);
		detail = status.serverDisplay;
		button = QStringLiteral("Cancel");
		variant = QString();
		iconName = QStringLiteral("stop");
		break;
	case StreamPhase::Live:
		chipVisible = true;
		button = QStringLiteral("End stream");
		variant = QStringLiteral("record");
		iconName = QStringLiteral("stop");
		break;
	case StreamPhase::Reconnecting:
		chipVisible = true;
		text = QStringLiteral("Reconnecting (attempt %1)…").arg(status.reconnectAttempts);
		detail = status.serverDisplay;
		button = QStringLiteral("Stop trying");
		variant = QStringLiteral("record");
		iconName = QStringLiteral("stop");
		break;
	case StreamPhase::Stopping:
		text = QStringLiteral("Ending the stream…");
		button = QStringLiteral("Force stop");
		variant = QString();
		iconName = QStringLiteral("stop");
		break;
	case StreamPhase::Failed:
		text = QStringLiteral("Stream failed");
		detail = status.lastError;
		button = QStringLiteral("Go Live");
		break;
	}
	m_liveChip->setVisible(chipVisible);
	m_liveChip->setText(status.loopbackTest ? QStringLiteral("LOCAL TEST") : QStringLiteral("LIVE"));
	setTone(m_liveChip, status.phase == StreamPhase::Reconnecting ? QStringLiteral("warn")
				       : status.loopbackTest		      ? QStringLiteral("accent")
									      : QStringLiteral("live"));
	m_live->setText(button);
	m_live->setAccessibleName(button);
	m_live->setProperty("variant", variant);
	m_live->setIcon(icon(iconName, variant == QLatin1String("record") ? theme::rec : theme::text0));
	repolish(m_live);
	if (!text.isEmpty())
		setElidedText(m_streamStatus, text);
	setTone(m_streamStatus, status.phase == StreamPhase::Failed ? QStringLiteral("error") : QString());
	if (status.phase != StreamPhase::Live)
		setElidedText(m_streamDetail, detail);
	if (status.phase == StreamPhase::Live || status.phase == StreamPhase::Reconnecting)
		m_timer.start();
	tick();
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
		setElidedText(m_status, QStringLiteral("Not recording"));
		setElidedText(m_detail, status.path.isEmpty()
					  ? QStringLiteral("Saves to %1").arg(paths::forDisplay(m_studio->settings().profile().recording.directory))
					  : QStringLiteral("Last file: %1").arg(QFileInfo(status.path).fileName()));
		m_detail->setToolTip(QDir::toNativeSeparators(status.path.isEmpty()
								      ? m_studio->settings().profile().recording.directory
								      : status.path));
		setTone(m_status, QString());
		break;
	case OutputPhase::Starting:
		state = QStringLiteral("pending");
		m_record->setText(QStringLiteral("Starting…"));
		m_record->setEnabled(false);
		setElidedText(m_status, QStringLiteral("Starting the encoder"));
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
		setElidedText(m_status, QStringLiteral("Finishing the file"));
		dot = theme::warn;
		break;
	case OutputPhase::Failed:
		m_record->setText(QStringLiteral("Start recording"));
		m_record->setEnabled(true);
		setElidedText(m_status, QStringLiteral("Recording failed"));
		setTone(m_status, QStringLiteral("error"));
		setElidedText(m_detail, status.lastError);
		dot = theme::rec;
		break;
	}
	m_recChip->setVisible(status.phase == OutputPhase::Active);
	m_record->setAccessibleName(m_record->text());
	m_record->setProperty("state", state);
	repolish(m_record);
	m_record->setIcon(icon(status.phase == OutputPhase::Active ? QStringLiteral("stop") : QStringLiteral("record"),
			       status.phase == OutputPhase::Active ? theme::onRec : theme::rec));
	m_dot->setStyleSheet(QStringLiteral("background:%1;border-radius:5px;").arg(dot.name()));
}

void OutputBar::tick()
{
	const StreamStatus st = m_studio->engine()->streamingStatus();
	if (st.phase == StreamPhase::Live) {
		setElidedText(m_streamStatus, QStringLiteral("%1 %2 · %3")
						      .arg(st.loopbackTest ? QStringLiteral("Local test") : QStringLiteral("Live"),
							   formatDuration(st.elapsedMs), st.serviceName));
		QStringList parts;
		parts << QStringLiteral("%1 kbps").arg(qRound(st.kbps));
		parts << QStringLiteral("%1×%2 %3").arg(st.width).arg(st.height).arg(st.videoCodec.toUpper());
		const double dropPct = st.totalFrames ? 100.0 * st.droppedFrames / double(st.totalFrames) : 0.0;
		parts << QStringLiteral("%1 dropped (%2%)").arg(st.droppedFrames).arg(dropPct, 0, 'f', 1);
		if (st.congestion > 0.05f)
			parts << QStringLiteral("congestion %1%").arg(qRound(st.congestion * 100));
		if (st.vodTrackActive)
			parts << QStringLiteral("VOD track on");
		if (!st.adjustments.isEmpty())
			parts << st.adjustments.join(QStringLiteral("; "));
		setElidedText(m_streamDetail, parts.join(QStringLiteral(" · ")));
		m_streamDetail->setToolTip(parts.join(QLatin1Char('\n')));
	}
	const OutputStatus s = m_studio->engine()->recordingStatus();
	if (s.phase != OutputPhase::Active) {
		if (st.phase != StreamPhase::Live && st.phase != StreamPhase::Reconnecting)
			m_timer.stop();
		return;
	}
	setElidedText(m_status, QStringLiteral("Recording %1").arg(formatDuration(s.elapsedMs)));
	QString detail = QFileInfo(s.path).fileName();
	if (!s.encoderName.isEmpty())
		detail += QStringLiteral(" · ") + s.encoderName;
	if (s.totalFrames > 0)
		detail += QStringLiteral(" · %1 dropped of %2 frames").arg(s.droppedFrames).arg(s.totalFrames);
	setElidedText(m_detail, detail);
}

} // namespace spindle::ui

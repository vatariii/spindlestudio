// SPDX-License-Identifier: GPL-2.0-or-later
#include "app/Diagnostics.hpp"

#include "BuildInfo.hpp"
#include "app/Studio.hpp"
#include "core/Log.hpp"
#include "core/Paths.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStringList>
#include <QSysInfo>
#include <QTextStream>
#include <QUrl>

namespace spindle::diagnostics {

using namespace engine;

QString sanitize(const QString &text)
{
	// Secrets and URLs as the log writes them: a URL keeps its scheme and
	// host only, and a user name or password before the host goes too.
	QString out = log::redact(text);
	// The Windows user folder, in both separator styles.
	const QString home = QDir::homePath();
	for (const QString &h : {home, QDir::toNativeSeparators(home)})
		if (h.size() > 3)
			out.replace(h, QStringLiteral("%USERPROFILE%"), Qt::CaseInsensitive);
	const QString user = qEnvironmentVariable("USERNAME");
	if (user.size() >= 3) {
		const QRegularExpression word(QStringLiteral("\\b%1\\b").arg(QRegularExpression::escape(user)),
					      QRegularExpression::CaseInsensitiveOption);
		out.replace(word, QStringLiteral("<user>"));
	}
	return out;
}

static QStringList logTail(int maxLines)
{
	log::flush(); // the log is written by a background thread
	QFile f(log::currentLogFile());
	if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
		return {QStringLiteral("(log not readable)")};
	QStringList lines;
	QTextStream in(&f);
	while (!in.atEnd()) {
		lines << in.readLine();
		if (lines.size() > maxLines)
			lines.removeFirst();
	}
	return lines;
}

bool exportReport(Studio *studio, const QString &file, QString *error)
{
	BroadcastEngine *engine = studio->engine();
	const ProfileConfig &p = studio->settings().profile();
	QStringList r;
	r << QStringLiteral("Spindle Studio diagnostics");
	r << QStringLiteral("Generated %1").arg(QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
	r << QStringLiteral("This report has stream keys, tokens, URL paths and the user folder removed.");
	r << QString();
	r << QStringLiteral("[build]");
	r << QStringLiteral("version=%1 stage=%2 git=%3").arg(QLatin1String(build::kVersion), QLatin1String(build::kStage),
							      QLatin1String(build::kGitHash));
	r << QStringLiteral("upstream=OBS Studio %1 (%2)").arg(QLatin1String(build::kUpstreamVersion),
								QLatin1String(build::kUpstreamCommit).left(12));
	r << QStringLiteral("engine=%1 contract=%2.%3").arg(engine->description()).arg(engine->contractMajor()).arg(engine->contractMinor());
	r << QStringLiteral("os=%1 %2 cpu=%3").arg(QSysInfo::prettyProductName(), QSysInfo::kernelVersion(),
						     QSysInfo::currentCpuArchitecture());
	r << QStringLiteral("modules=%1").arg(engine->loadedModules().join(QLatin1Char(',')));
	QStringList enc;
	for (const EncoderTypeInfo &e : engine->videoEncoders())
		enc << QStringLiteral("%1(%2%3)").arg(e.id, e.codec, e.hardware ? QStringLiteral(",hw") : QString());
	r << QStringLiteral("video_encoders=%1").arg(enc.join(QLatin1Char(' ')));
	r << QStringLiteral("streaming_available=%1 %2")
		     .arg(engine->streamingAvailable() ? QStringLiteral("yes") : QStringLiteral("no"),
			  engine->streamingAvailable() ? QString() : engine->streamingUnavailableReason());
	r << QString();
	r << QStringLiteral("[profile]");
	r << QStringLiteral("video=%1x%2 -> %3x%4 @ %5/%6 %7 %8 %9")
		     .arg(p.video.baseWidth)
		     .arg(p.video.baseHeight)
		     .arg(p.video.outputWidth)
		     .arg(p.video.outputHeight)
		     .arg(p.video.fpsNum)
		     .arg(p.video.fpsDen)
		     .arg(p.video.colorFormat, p.video.colorSpace, p.video.colorRange);
	r << QStringLiteral("audio=%1 Hz %2 floor:%3ms").arg(p.audio.sampleRate).arg(p.audio.channelSetup).arg(p.audio.bufferFloorMs);
	r << QStringLiteral("recording=format:%1 encoder:%2 options:%3 tracks:0x%4 audio:%5kbps")
		     .arg(p.recording.format, p.recording.videoEncoderId.isEmpty() ? QStringLiteral("auto") : p.recording.videoEncoderId,
			  p.recording.videoEncoderSettingsJson.isEmpty() ? QStringLiteral("{}")
									 : sanitize(p.recording.videoEncoderSettingsJson))
		     .arg(p.recording.tracks, 0, 16)
		     .arg(p.recording.audioBitrateKbps);
	r << QStringLiteral("stream=service:%1 server:%2 encoder:%3 options:%4 %5kbps keyint:%6s size:%7x%8 live:%9")
		     .arg(p.stream.service, sanitize(p.stream.server),
			  p.stream.videoEncoderId.isEmpty() ? QStringLiteral("auto") : p.stream.videoEncoderId,
			  p.stream.videoEncoderSettingsJson.isEmpty() ? QStringLiteral("{}")
								      : sanitize(p.stream.videoEncoderSettingsJson))
		     .arg(p.stream.videoBitrateKbps)
		     .arg(p.stream.keyframeSec)
		     .arg(p.stream.scaledWidth)
		     .arg(p.stream.scaledHeight)
		     .arg(p.stream.liveTrack + 1);
	r << QStringLiteral("stream_vod=%1 stream_key_saved=%2")
		     .arg(p.stream.vodTrack ? QString::number(p.stream.vodTrackIndex + 1) : QStringLiteral("off"),
			  studio->hasStreamKey(p.stream.service) ? QStringLiteral("yes") : QStringLiteral("no"));
	r << QStringLiteral("transition=%1 %2ms").arg(p.transition.type).arg(p.transition.durationMs);
	r << QString();
	r << QStringLiteral("[engine]");
	const EngineStats s = engine->stats(p.recording.directory);
	r << QStringLiteral("fps=%1/%2 render_ms=%3 lagged=%4/%5 skipped=%6/%7 cpu=%8 rss=%9MB")
		     .arg(s.activeFps, 0, 'f', 2)
		     .arg(s.targetFps, 0, 'f', 2)
		     .arg(s.avgRenderMs, 0, 'f', 2)
		     .arg(s.renderLagged)
		     .arg(s.renderTotal)
		     .arg(s.encodeSkipped)
		     .arg(s.encodeTotal)
		     .arg(s.cpuPercent, 0, 'f', 1)
		     .arg(s.residentBytes / (1024 * 1024));
	const StreamStatus st = engine->streamingStatus();
	r << QStringLiteral("stream_phase=%1 last_error=%2").arg(int(st.phase)).arg(sanitize(st.lastError));
	r << QStringLiteral("collection_scenes=%1 missing_assets=%2 preserved_unavailable=%3")
		     .arg(engine->scenes().size())
		     .arg(engine->missingAssets().size())
		     .arg(engine->preservedData().size());
	r << QString();
	r << QStringLiteral("[log tail]");
	for (const QString &line : logTail(400))
		r << sanitize(line);

	QSaveFile out(file);
	if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
		if (error)
			*error = out.errorString();
		return false;
	}
	out.write(r.join(QLatin1Char('\n')).toUtf8());
	out.write("\n");
	if (!out.commit()) {
		if (error)
			*error = out.errorString();
		return false;
	}
	log::info("[diagnostics] report exported");
	return true;
}

} // namespace spindle::diagnostics

// SPDX-License-Identifier: GPL-2.0-or-later
#include "app/OverloadAnalyzer.hpp"

#include <algorithm>

namespace spindle {

namespace {

constexpr double kWarnFraction = 0.01;     // 1 % of frames
constexpr double kCriticalFraction = 0.05; // 5 % of frames
constexpr double kOffFraction = 0.005;     // recovered below 0.5 %
constexpr uint32_t kMinFrames = 30;
constexpr int kRecurringIntervals = 2; // render/encode lateness must recur to be raised
constexpr uint64_t kGiB = 1024ull * 1024ull * 1024ull;

QString pct(double f)
{
	return QString::number(f * 100.0, 'f', f < 0.1 ? 1 : 0) + QLatin1Char('%');
}

QString gib(uint64_t bytes)
{
	return QString::number(double(bytes) / double(kGiB), 'f', 1) + QStringLiteral(" GB");
}

OverloadSeverity levelFor(double fraction, double warn = kWarnFraction, double critical = kCriticalFraction)
{
	if (fraction >= critical)
		return OverloadSeverity::Critical;
	if (fraction >= warn)
		return OverloadSeverity::Warning;
	return OverloadSeverity::None;
}

} // namespace

OverloadAnalyzer::OverloadAnalyzer() = default;

OverloadAnalyzer::OverloadAnalyzer(const Tuning &tuning) : m_tuning(tuning) {}

void OverloadAnalyzer::reset()
{
	m_window.clear();
	m_engineStart = m_streamStart = m_recordStart = -1;
	m_states = {};
	m_events.clear();
}

QString OverloadAnalyzer::causeId(OverloadCause cause)
{
	switch (cause) {
	case OverloadCause::Render:
		return QStringLiteral("render");
	case OverloadCause::Encode:
		return QStringLiteral("encode");
	case OverloadCause::Network:
		return QStringLiteral("network");
	case OverloadCause::Reconnect:
		return QStringLiteral("reconnect");
	case OverloadCause::Disk:
		return QStringLiteral("disk");
	case OverloadCause::DiskSpace:
		return QStringLiteral("disk-space");
	case OverloadCause::Capture:
		return QStringLiteral("capture");
	default:
		return QStringLiteral("unknown");
	}
}

void OverloadAnalyzer::add(const HealthSample &s)
{
	if (m_engineStart < 0)
		m_engineStart = s.tMs;
	if (!m_window.isEmpty()) {
		const HealthSample &prev = m_window.last();
		// A counter going backwards means its output (or the video
		// pipeline) restarted: deltas across it are meaningless.
		if (s.renderTotal < prev.renderTotal || s.renderLagged < prev.renderLagged) {
			m_window.clear();
			m_engineStart = s.tMs;
		} else if (s.encodeTotal < prev.encodeTotal || s.encodeSkipped < prev.encodeSkipped ||
			   s.streamTotal < prev.streamTotal || s.streamDropped < prev.streamDropped ||
			   s.recordTotal < prev.recordTotal || s.recordDropped < prev.recordDropped) {
			m_window.clear();
		}
	}
	const bool wasStreaming = !m_window.isEmpty() && m_window.last().streamLive;
	const bool wasRecording = !m_window.isEmpty() && m_window.last().recording;
	if (s.streamLive && (!wasStreaming || m_streamStart < 0))
		m_streamStart = s.tMs;
	if (!s.streamLive && !s.reconnecting)
		m_streamStart = -1;
	if (s.recording && (!wasRecording || m_recordStart < 0))
		m_recordStart = s.tMs;
	if (!s.recording)
		m_recordStart = -1;

	m_window.append(s);
	while (m_window.size() > 2 && m_window.first().tMs < s.tMs - m_tuning.windowMs)
		m_window.removeFirst();
	if (m_window.size() < 2 || s.tMs - m_window.first().tMs < m_tuning.minSpanMs)
		return;

	for (int c = 0; c < int(OverloadCause::Unknown); ++c)
		apply(OverloadCause(c), evaluate(OverloadCause(c)), s.tMs);
	apply(OverloadCause::Unknown, evaluate(OverloadCause::Unknown), s.tMs);
}

OverloadAnalyzer::Reading OverloadAnalyzer::evaluate(OverloadCause cause) const
{
	Reading r;
	const HealthSample &a = m_window.first();
	const HealthSample &b = m_window.last();
	const double seconds = double(b.tMs - a.tMs) / 1000.0;
	const QString span = QString::number(seconds, 'f', 0);
	const bool engineWarm = b.tMs - m_engineStart >= m_tuning.warmupMs;

	// Sample intervals in the window in which a counter grew. A single
	// hitch (a game loading, a dialog opening) lands in one interval and
	// is not "can't keep up"; lateness that recurs is. The counters, the
	// status bar and Insights still show every late frame.
	const auto intervalsWith = [this](uint32_t HealthSample::*counter) {
		int n = 0;
		for (int i = 1; i < m_window.size(); ++i)
			n += m_window[i].*counter > m_window[i - 1].*counter;
		return n;
	};

	switch (cause) {
	case OverloadCause::Render: {
		const uint32_t total = b.renderTotal - a.renderTotal;
		const uint32_t late = b.renderLagged - a.renderLagged;
		if (!engineWarm || total < kMinFrames)
			return r;
		const double f = double(late) / double(total);
		r.level = intervalsWith(&HealthSample::renderLagged) >= kRecurringIntervals ? levelFor(f)
											      : OverloadSeverity::None;
		r.aboveOff = f >= kOffFraction;
		const double budget = b.targetFps > 0 ? 1000.0 / b.targetFps : 0.0;
		r.evidence = QStringLiteral("%1 of %2 frames were rendered late in the last %3 s (%4). Average render "
					    "time %5 ms; the budget at %6 fps is %7 ms.")
				     .arg(late)
				     .arg(total)
				     .arg(span, pct(f))
				     .arg(b.avgRenderMs, 0, 'f', 2)
				     .arg(b.targetFps, 0, 'f', 0)
				     .arg(budget, 0, 'f', 2);
		return r;
	}
	case OverloadCause::Encode: {
		const uint32_t total = b.encodeTotal - a.encodeTotal;
		const uint32_t skipped = b.encodeSkipped - a.encodeSkipped;
		if (!engineWarm || total < kMinFrames)
			return r;
		const double f = double(skipped) / double(total);
		r.level = intervalsWith(&HealthSample::encodeSkipped) >= kRecurringIntervals ? levelFor(f)
											       : OverloadSeverity::None;
		r.aboveOff = f >= kOffFraction;
		r.evidence = QStringLiteral("The encoder skipped %1 of %2 frames in the last %3 s (%4).")
				     .arg(skipped)
				     .arg(total)
				     .arg(span, pct(f));
		return r;
	}
	case OverloadCause::Network: {
		r.outputEnded = !b.streamLive && !b.reconnecting;
		if (!b.streamLive || b.reconnecting || m_streamStart < 0 || b.tMs - m_streamStart < m_tuning.warmupMs)
			return r;
		const uint32_t total = b.streamTotal - a.streamTotal;
		const uint32_t dropped = b.streamDropped - a.streamDropped;
		if (total < kMinFrames)
			return r;
		const double f = double(dropped) / double(total);
		r.level = levelFor(f);
		r.aboveOff = f >= kOffFraction;
		r.evidence = QStringLiteral("The stream dropped %1 of %2 frames in the last %3 s (%4) because the "
					    "connection could not keep up; congestion %5.")
				     .arg(dropped)
				     .arg(total)
				     .arg(span, pct(f), pct(double(b.congestion)));
		return r;
	}
	case OverloadCause::Reconnect:
		r.outputEnded = !b.reconnecting && !b.streamLive;
		if (b.reconnecting) {
			r.level = OverloadSeverity::Critical;
			r.aboveOff = true;
			r.evidence = QStringLiteral("The connection to the ingest server dropped; reconnect attempt %1.")
					     .arg(std::max(1, b.reconnectAttempts));
		}
		return r;
	case OverloadCause::Disk: {
		r.outputEnded = !b.recording;
		if (!b.recording || m_recordStart < 0 || b.tMs - m_recordStart < m_tuning.warmupMs)
			return r;
		const uint32_t total = b.recordTotal - a.recordTotal;
		const uint32_t dropped = b.recordDropped - a.recordDropped;
		const uint32_t encTotal = b.encodeTotal - a.encodeTotal;
		const uint32_t encSkipped = b.encodeSkipped - a.encodeSkipped;
		if (total < kMinFrames)
			return r;
		const double f = double(dropped) / double(total);
		const double enc = encTotal ? double(encSkipped) / double(encTotal) : 0.0;
		if (enc >= kOffFraction)
			return r; // the encoder is the bottleneck, reported as Encode
		r.level = levelFor(f, kOffFraction, kCriticalFraction);
		r.aboveOff = f >= kOffFraction / 2.0;
		r.evidence = QStringLiteral("The recording dropped %1 of %2 frames in the last %3 s (%4) while the "
					    "encoder kept up, so the file is probably not being written fast enough.")
				     .arg(dropped)
				     .arg(total)
				     .arg(span, pct(f));
		return r;
	}
	case OverloadCause::DiskSpace:
		r.outputEnded = !b.recording;
		if (b.recording && b.diskKnown) {
			r.level = b.diskFreeBytes < 2 * kGiB    ? OverloadSeverity::Critical
				  : b.diskFreeBytes < 10 * kGiB ? OverloadSeverity::Warning
								: OverloadSeverity::None;
			r.aboveOff = b.diskFreeBytes < 11 * kGiB;
			r.evidence = QStringLiteral("%1 free on the recording drive.").arg(gib(b.diskFreeBytes));
		}
		return r;
	case OverloadCause::Capture:
		if (engineWarm && b.captureStalled > 0) {
			r.level = OverloadSeverity::Warning;
			r.aboveOff = true;
			r.evidence = QStringLiteral("%1 of %2 capture sources in the program scene show no picture.")
					     .arg(b.captureStalled)
					     .arg(b.captureSources);
		}
		return r;
	case OverloadCause::Unknown: {
		if (!engineWarm || b.targetFps <= 0)
			return r;
		// Only when nothing else explains a low frame rate: neither a raised
		// cause nor counters that show lateness not yet raised (it must
		// recur first, see intervalsWith).
		for (OverloadCause other : {OverloadCause::Render, OverloadCause::Encode, OverloadCause::Capture})
			if (m_states[size_t(other)].active || evaluate(other).aboveOff)
				return r;
		const double ratio = b.activeFps / b.targetFps;
		r.level = ratio < 0.9 ? OverloadSeverity::Warning : OverloadSeverity::None;
		r.aboveOff = ratio < 0.97;
		r.evidence = QStringLiteral("%1 fps against a target of %2 fps, and none of the counters explains it.")
				     .arg(b.activeFps, 0, 'f', 1)
				     .arg(b.targetFps, 0, 'f', 0);
		return r;
	}
	default:
		return r;
	}
}

void OverloadAnalyzer::apply(OverloadCause cause, const Reading &r, qint64 now)
{
	State &st = m_states[size_t(cause)];
	if (!st.active) {
		st.above = r.level != OverloadSeverity::None ? st.above + 1 : 0;
		if (st.above < m_tuning.raiseAfter)
			return;
		st.active = true;
		st.severity = r.level;
		st.since = now;
		st.below = 0;
		st.evidence = r.evidence;
		st.episodeAnnounced = st.lastAnnounced < 0 || now - st.lastAnnounced >= m_tuning.cooldownMs;
		if (st.episodeAnnounced)
			st.lastAnnounced = now;
		m_events.append({OverloadEvent::Kind::Raised, issueFor(cause, st), st.episodeAnnounced});
		return;
	}
	if (r.aboveOff) {
		st.below = 0;
		if (!r.evidence.isEmpty())
			st.evidence = r.evidence;
		if (r.level > st.severity) {
			st.severity = r.level;
			const bool announce = r.level == OverloadSeverity::Critical;
			if (announce) {
				st.episodeAnnounced = true;
				st.lastAnnounced = now;
			}
			m_events.append({OverloadEvent::Kind::Escalated, issueFor(cause, st), announce});
		}
		return;
	}
	// An issue whose output ended closes at once and is never announced as a
	// recovery: "Recovered: Recording drive almost full" after the user stopped
	// recording would be false (COR-1).
	if (!r.outputEnded && ++st.below < m_tuning.clearAfter)
		return;
	OverloadIssue recovered = issueFor(cause, st);
	m_events.append({OverloadEvent::Kind::Recovered, recovered, st.episodeAnnounced && !r.outputEnded});
	st.active = false;
	st.severity = OverloadSeverity::None;
	st.above = 0;
	st.below = 0;
}

OverloadIssue OverloadAnalyzer::issueFor(OverloadCause cause, const State &st) const
{
	OverloadIssue i;
	i.cause = cause;
	i.severity = st.severity;
	i.sinceMs = st.since;
	i.evidence = st.evidence;
	switch (cause) {
	case OverloadCause::Render:
		i.title = QStringLiteral("Rendering can't keep up");
		i.mitigation = QStringLiteral("Lower the canvas or output resolution or the frame rate, hide sources you "
					      "don't need, or close GPU-heavy apps.");
		break;
	case OverloadCause::Encode:
		i.title = QStringLiteral("Encoding is overloaded");
		i.mitigation = QStringLiteral("Use a faster encoder preset, a hardware encoder, or a lower output "
					      "resolution. A stream and an AV1 recording together use two encoders.");
		break;
	case OverloadCause::Network:
		i.title = QStringLiteral("The connection can't keep up");
		i.mitigation = QStringLiteral("Lower the stream bitrate, use a wired connection, pause large uploads, or "
					      "choose a closer ingest server.");
		break;
	case OverloadCause::Reconnect:
		i.title = QStringLiteral("Stream reconnecting");
		i.mitigation = QStringLiteral("Spindle Studio reconnects by itself, and a recording keeps going. If it "
					      "keeps failing, check the internet connection.");
		break;
	case OverloadCause::Disk:
		i.title = QStringLiteral("The recording drive may be too slow");
		i.mitigation = QStringLiteral("Record to a faster drive, such as an SSD, or use a higher CQP value for "
					      "smaller files.");
		break;
	case OverloadCause::DiskSpace:
		i.title = QStringLiteral("Recording drive almost full");
		i.mitigation = QStringLiteral("Free up space or choose another folder. When the drive is full the "
					      "recording stops.");
		break;
	case OverloadCause::Capture:
		i.title = QStringLiteral("A capture shows no picture");
		i.mitigation = QStringLiteral("Check that the game or window is open and not minimised, and that the "
					      "camera is connected. Some games block capture; Spindle Studio does not work "
					      "around that.");
		break;
	default:
		i.title = QStringLiteral("Frame rate below target, cause unclear");
		i.mitigation = QStringLiteral("Background apps, power saving or GPU scheduling can cause this. Spindle "
					      "Studio does not guess; watch the counters for a minute.");
		break;
	}
	i.mitigation += QStringLiteral(" Spindle Studio never changes quality or closes apps on its own.");
	return i;
}

QVector<OverloadIssue> OverloadAnalyzer::active() const
{
	QVector<OverloadIssue> out;
	for (int c = 0; c < int(OverloadCause::Count); ++c)
		if (m_states[size_t(c)].active)
			out.append(issueFor(OverloadCause(c), m_states[size_t(c)]));
	std::stable_sort(out.begin(), out.end(),
			 [](const OverloadIssue &x, const OverloadIssue &y) { return x.severity > y.severity; });
	return out;
}

QVector<OverloadEvent> OverloadAnalyzer::takeEvents()
{
	QVector<OverloadEvent> out;
	out.swap(m_events);
	return out;
}

} // namespace spindle

// SPDX-License-Identifier: GPL-2.0-or-later
//
// Overload diagnostics: turns the engine's cumulative counters into named
// causes with evidence, a suggested fix and a recovery notice.
//
// The analyzer only reads numbers. It holds no engine handle, so it cannot
// change quality, stop an output, kill a process or touch a source: every
// mitigation is advice shown to the streamer.
//
// Causes are told apart from different counters:
//   Render    frames the compositor rendered late (obs_get_lagged_frames)
//   Encode    frames the encoder thread skipped (video_output_get_skipped_frames)
//   Network   frames the stream output dropped while connected
//   Reconnect the stream output lost its connection and is reconnecting
//   Disk      frames the recording output dropped while encoding kept up
//   DiskSpace little free space on the recording drive while recording
//   Capture   capture sources in the program showing no picture
//   Unknown   frame rate below target with none of the above
//
// Counters are compared over a rolling window. Each domain waits out a
// warm-up after it starts, because counters jump while outputs initialise.
// Hysteresis: a cause is raised after `raiseAfter` evaluations above its
// "on" threshold, and recovers only after `clearAfter` evaluations below a
// lower "off" threshold. Cooldown: a cause that was raised and recovered is
// not *announced* again within `cooldownMs`; it is still shown while active.
#pragma once

#include <QString>
#include <QVector>

#include <array>
#include <cstdint>

namespace spindle {

struct HealthSample {
	qint64 tMs = 0; // monotonic milliseconds
	double targetFps = 0.0;
	double activeFps = 0.0;
	double avgRenderMs = 0.0;
	uint32_t renderLagged = 0;
	uint32_t renderTotal = 0;
	uint32_t encodeSkipped = 0;
	uint32_t encodeTotal = 0;
	bool streaming = false; // a stream output exists (connecting, live or reconnecting)
	bool streamLive = false;
	bool reconnecting = false;
	int reconnectAttempts = 0;
	uint32_t streamDropped = 0;
	uint32_t streamTotal = 0;
	float congestion = 0.0f;
	bool recording = false;
	uint32_t recordDropped = 0;
	uint32_t recordTotal = 0;
	bool diskKnown = false;
	uint64_t diskFreeBytes = 0;
	int captureSources = 0;
	int captureStalled = 0;
};

enum class OverloadCause { Render, Encode, Network, Reconnect, Disk, DiskSpace, Capture, Unknown, Count };
enum class OverloadSeverity { None, Warning, Critical };

struct OverloadIssue {
	OverloadCause cause = OverloadCause::Unknown;
	OverloadSeverity severity = OverloadSeverity::None;
	qint64 sinceMs = 0;
	QString title;      // "Encoding is overloaded"
	QString evidence;   // the numbers behind it
	QString mitigation; // what the streamer can do; never done automatically
};

struct OverloadEvent {
	enum class Kind { Raised, Escalated, Recovered };
	Kind kind = Kind::Raised;
	OverloadIssue issue;
	bool announce = false; // false while the cause is cooling down
};

class OverloadAnalyzer {
public:
	struct Tuning {
		int windowMs = 10000;
		int warmupMs = 5000;
		int minSpanMs = 2000;
		int raiseAfter = 2;
		int clearAfter = 5;
		int cooldownMs = 60000;
	};

	OverloadAnalyzer();
	explicit OverloadAnalyzer(const Tuning &tuning);

	void add(const HealthSample &sample);
	void reset();

	// Active causes, most severe first.
	QVector<OverloadIssue> active() const;
	// Events since the last call.
	QVector<OverloadEvent> takeEvents();

	static QString causeId(OverloadCause cause);

private:
	struct Reading {
		OverloadSeverity level = OverloadSeverity::None;
		bool aboveOff = false; // still above the lower "off" threshold
		// The output this cause watches is no longer running (the stream or the
		// recording ended): the issue ends without being called a recovery,
		// because nothing was fixed (COR-1).
		bool outputEnded = false;
		QString evidence;
	};
	struct State {
		bool active = false;
		OverloadSeverity severity = OverloadSeverity::None;
		int above = 0;
		int below = 0;
		qint64 since = 0;
		qint64 lastAnnounced = -1;
		bool episodeAnnounced = false;
		QString evidence;
	};

	Reading evaluate(OverloadCause cause) const;
	void apply(OverloadCause cause, const Reading &reading, qint64 now);
	OverloadIssue issueFor(OverloadCause cause, const State &state) const;

	Tuning m_tuning;
	QVector<HealthSample> m_window;
	qint64 m_engineStart = -1;
	qint64 m_streamStart = -1;
	qint64 m_recordStart = -1;
	std::array<State, size_t(OverloadCause::Count)> m_states{};
	QVector<OverloadEvent> m_events;
};

} // namespace spindle

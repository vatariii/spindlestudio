// SPDX-License-Identifier: GPL-2.0-or-later
//
// Real audio levels from libobs' volmeter. The volmeter callback runs on the
// audio thread; it only stores the latest values in atomics. The UI polls
// levels() on its own timer, so no Qt events are queued per audio packet.
#pragma once

#include "engine/EngineTypes.hpp"

#include <obs.h>
#include <obs-audio-controls.h>

#include <atomic>

namespace spindle::engine {

class ObsAudioMeter {
public:
	explicit ObsAudioMeter(obs_source_t *source);
	~ObsAudioMeter();
	ObsAudioMeter(const ObsAudioMeter &) = delete;
	ObsAudioMeter &operator=(const ObsAudioMeter &) = delete;

	AudioLevels levels() const;

private:
	static void onLevels(void *param, const float magnitude[MAX_AUDIO_CHANNELS], const float peak[MAX_AUDIO_CHANNELS],
			     const float inputPeak[MAX_AUDIO_CHANNELS]);

	obs_volmeter_t *m_meter = nullptr;
	std::atomic<float> m_peak[2];
	std::atomic<float> m_magnitude[2];
	std::atomic<float> m_inputPeak[2];
	std::atomic<int> m_channels{0};
	std::atomic<uint64_t> m_lastUpdateNs{0};
};

} // namespace spindle::engine

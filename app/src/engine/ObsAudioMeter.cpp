// SPDX-License-Identifier: GPL-2.0-or-later
#include "engine/ObsAudioMeter.hpp"

#include <util/platform.h>

#include <algorithm>
#include <cmath>

namespace spindle::engine {

ObsAudioMeter::ObsAudioMeter(obs_source_t *source)
{
	for (int i = 0; i < 2; i++) {
		m_peak[i].store(-INFINITY);
		m_magnitude[i].store(-INFINITY);
		m_inputPeak[i].store(-INFINITY);
	}
	m_meter = obs_volmeter_create(OBS_FADER_LOG);
	if (!m_meter)
		return;
	obs_volmeter_add_callback(m_meter, &ObsAudioMeter::onLevels, this);
	obs_volmeter_attach_source(m_meter, source);
}

ObsAudioMeter::~ObsAudioMeter()
{
	if (!m_meter)
		return;
	obs_volmeter_remove_callback(m_meter, &ObsAudioMeter::onLevels, this);
	obs_volmeter_destroy(m_meter);
}

void ObsAudioMeter::onLevels(void *param, const float magnitude[MAX_AUDIO_CHANNELS],
			     const float peak[MAX_AUDIO_CHANNELS], const float inputPeak[MAX_AUDIO_CHANNELS])
{
	auto *self = static_cast<ObsAudioMeter *>(param);
	const int channels = std::clamp(obs_volmeter_get_nr_channels(self->m_meter), 0, 2);
	for (int i = 0; i < 2; i++) {
		self->m_peak[i].store(i < channels ? peak[i] : -INFINITY, std::memory_order_relaxed);
		self->m_magnitude[i].store(i < channels ? magnitude[i] : -INFINITY, std::memory_order_relaxed);
		self->m_inputPeak[i].store(i < channels ? inputPeak[i] : -INFINITY, std::memory_order_relaxed);
	}
	self->m_channels.store(channels, std::memory_order_relaxed);
	self->m_lastUpdateNs.store(os_gettime_ns(), std::memory_order_release);
}

AudioLevels ObsAudioMeter::levels() const
{
	AudioLevels out;
	const uint64_t last = m_lastUpdateNs.load(std::memory_order_acquire);
	// A source that stops delivering audio (muted device, inactive source)
	// stops calling back; show silence instead of a frozen level.
	if (!last || os_gettime_ns() - last > 300000000ull)
		return out;
	out.channels = m_channels.load(std::memory_order_relaxed);
	for (int i = 0; i < 2; i++) {
		out.peakDb[i] = m_peak[i].load(std::memory_order_relaxed);
		out.magnitudeDb[i] = m_magnitude[i].load(std::memory_order_relaxed);
		out.inputPeakDb[i] = m_inputPeak[i].load(std::memory_order_relaxed);
	}
	return out;
}

} // namespace spindle::engine

// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QString>

#include <cstdint>
#include <memory>

namespace spindle::engine {

// A minimum amount of libobs audio buffering, given once when the engine starts
// (S4-04 in docs/STAGE4_FINDINGS.md; how it works is in the .cpp). libobs stays
// free to add more when a device needs it, as in OBS Studio.
class ObsAudioFloor {
public:
	// Starts the floor for an audio output just reset with obs_reset_audio2.
	// Returns null when floorMs is 0 or less, or when libobs refuses the private
	// source; the engine then behaves exactly like OBS Studio.
	static std::unique_ptr<ObsAudioFloor> start(int floorMs, uint32_t sampleRate, int speakers);
	// Stops listening to the mix and releases the private source.
	~ObsAudioFloor();

	ObsAudioFloor(const ObsAudioFloor &) = delete;
	ObsAudioFloor &operator=(const ObsAudioFloor &) = delete;

	// True once the mix has run and the floor was given (or found already met).
	bool settled() const;
	// One line for the log, after settled().
	QString summary() const;

	// Mix ticks (1024 samples each) for a floor in milliseconds, rounded to the
	// nearest tick: 64 ms is 3 ticks at 48 kHz and at 44.1 kHz.
	static int ticksFor(int floorMs, uint32_t sampleRate);

	struct State;

private:
	explicit ObsAudioFloor(std::unique_ptr<State> state);
	std::unique_ptr<State> d;
};

} // namespace spindle::engine

// SPDX-License-Identifier: GPL-2.0-or-later
//
// libobs mixes sound in ticks of 1024 samples and starts with no audio
// buffering: each tick is mixed as soon as it has passed in real time. It adds
// buffering, a tick at a time, only when a source's sound arrives stamped
// behind the tick being mixed (obs-audio.c, add_audio_buffering).
//
// A media file's sound is decoded just in time. With no buffering, a packet that
// reaches libobs a few milliseconds after its tick was mixed leaves the source
// short for that tick: libobs marks it pending, mixes nothing from it, moves the
// source's clock on a tick (discard_audio, "data still pending") and appends the
// late sound after that. The listener hears a 21 ms hole and the rest of the
// sound plays 21 ms behind its picture. This is how OBS Studio behaves too; in
// practice a microphone or desktop capture usually makes libobs add 40 to 90 ms
// within seconds of starting, but not always, and never before the first alert of
// a session. The Stage 4 alert-stress runs measured it (S4-04).
//
// The floor gives libobs that reserve at the start. Right after a mix, on the
// audio thread, it reads how far behind real time the mix runs (the buffering
// libobs already has) and, if that is short of the floor, outputs one tick of
// silence from a private source that is in no scene and never mixed. The
// silence is stamped exactly as many ticks before the next mix as are missing,
// so libobs adds exactly that many (an offset of whole ticks, never a fraction
// of a sample: see S4-05 for what a fraction does). After that the source is
// released and libobs is left to itself.

#include "engine/ObsAudioFloor.hpp"

#include <obs.h>
#include <media-io/audio-io.h>
#include <util/platform.h>
#include <util/util_uint64.h>

#include <atomic>

namespace spindle::engine {

namespace {

const char *const kFloorTypeId = "spindle_audio_floor";

const char *floorName(void *)
{
	return "Audio buffering floor";
}

void *floorCreate(obs_data_t *, obs_source_t *source)
{
	return source;
}

void floorDestroy(void *) {}

void registerFloorType()
{
	if (obs_get_source_output_flags(kFloorTypeId))
		return;
	obs_source_info info = {};
	info.id = kFloorTypeId;
	info.type = OBS_SOURCE_TYPE_INPUT;
	// Never offered to the user: the Sources panel lists a fixed set of types,
	// and the flag hides it from anything that lists them all.
	info.output_flags = OBS_SOURCE_AUDIO | OBS_SOURCE_CAP_DISABLED;
	info.get_name = floorName;
	info.create = floorCreate;
	info.destroy = floorDestroy;
	obs_register_source(&info);
}

} // namespace

struct ObsAudioFloor::State {
	obs_source_t *source = nullptr;
	int floorTicks = 0;
	uint32_t rate = 48000;
	speaker_layout speakers = SPEAKERS_STEREO;
	size_t channels = 2;
	bool connected = false;
	std::atomic<bool> fired{false};
	std::atomic<bool> settled{false};
	std::atomic<int> hadTicks{-1};   // buffering found, in ticks
	std::atomic<int> addedTicks{-1}; // ticks asked of libobs
};

namespace {

// Runs on the audio thread after every mix of track 1 until the floor is given.
void onMix(void *param, size_t, struct audio_data *data)
{
	auto *s = static_cast<ObsAudioFloor::State *>(param);
	if (s->fired.exchange(true))
		return;

	const uint64_t tick = util_mul_div64(AUDIO_OUTPUT_FRAMES, 1000000000ULL, s->rate);
	// The mix just delivered covers [timestamp, timestamp + tick). libobs mixes a
	// tick once it has passed in real time, so without buffering this runs about
	// one tick after `timestamp`; every tick of buffering puts it one tick later.
	// Rounding to the nearest tick absorbs the thread's own wake-up delay.
	const int64_t behind = int64_t(os_gettime_ns()) - int64_t(data->timestamp) - int64_t(tick);
	const int had = behind > 0 ? int((uint64_t(behind) + tick / 2) / tick) : 0;
	s->hadTicks = had;
	const int add = s->floorTicks - had;
	if (add <= 0) {
		s->addedTicks = 0;
		s->settled = true;
		return;
	}

	// The next mix starts one tick after this one. Silence stamped `add` ticks
	// before that start is behind it by a whole number of ticks (to within the
	// nanosecond libobs rounds its own tick to), which libobs answers with
	// exactly `add` ticks of buffering.
	static const float zeros[AUDIO_OUTPUT_FRAMES] = {};
	obs_source_audio audio = {};
	for (size_t ch = 0; ch < s->channels && ch < MAX_AV_PLANES; ch++)
		audio.data[ch] = reinterpret_cast<const uint8_t *>(zeros);
	audio.frames = AUDIO_OUTPUT_FRAMES;
	audio.speakers = s->speakers;
	audio.format = AUDIO_FORMAT_FLOAT_PLANAR;
	audio.samples_per_sec = s->rate;
	audio.timestamp = data->timestamp + tick - uint64_t(add) * tick;
	obs_source_output_audio(s->source, &audio);
	s->addedTicks = add;
	s->settled = true;
}

} // namespace

int ObsAudioFloor::ticksFor(int floorMs, uint32_t sampleRate)
{
	if (floorMs <= 0 || sampleRate == 0)
		return 0;
	const uint64_t frames = uint64_t(floorMs) * sampleRate / 1000;
	return int((frames + AUDIO_OUTPUT_FRAMES / 2) / AUDIO_OUTPUT_FRAMES);
}

std::unique_ptr<ObsAudioFloor> ObsAudioFloor::start(int floorMs, uint32_t sampleRate, int speakers)
{
	const int ticks = ticksFor(floorMs, sampleRate);
	if (ticks <= 0)
		return nullptr;
	registerFloorType();

	auto s = std::make_unique<State>();
	s->floorTicks = ticks;
	s->rate = sampleRate;
	s->speakers = speaker_layout(speakers);
	s->channels = get_audio_channels(s->speakers);
	s->source = obs_source_create_private(kFloorTypeId, "Audio buffering floor", nullptr);
	if (!s->source)
		return nullptr;
	obs_add_raw_audio_callback(0, nullptr, onMix, s.get());
	s->connected = true;
	return std::unique_ptr<ObsAudioFloor>(new ObsAudioFloor(std::move(s)));
}

ObsAudioFloor::ObsAudioFloor(std::unique_ptr<State> state) : d(std::move(state)) {}

ObsAudioFloor::~ObsAudioFloor()
{
	// Removing the callback waits for a call in progress (libobs holds the
	// output's input lock around it), so the state outlives every call.
	if (d->connected)
		obs_remove_raw_audio_callback(0, onMix, d.get());
	if (d->source)
		obs_source_release(d->source);
}

bool ObsAudioFloor::settled() const
{
	return d->settled;
}

QString ObsAudioFloor::summary() const
{
	const double tickMs = AUDIO_OUTPUT_FRAMES * 1000.0 / d->rate;
	const int had = d->hadTicks;
	const int added = d->addedTicks;
	if (!d->settled)
		return QStringLiteral("audio buffering floor of %1 ms not given: the mix did not run")
			.arg(qRound(d->floorTicks * tickMs));
	if (added == 0)
		return QStringLiteral("audio buffering floor of %1 ms already met (libobs had %2 ms)")
			.arg(qRound(d->floorTicks * tickMs))
			.arg(qRound(had * tickMs));
	return QStringLiteral("audio buffering floor of %1 ms given (libobs had %2 ms, asked for %3 ms more)")
		.arg(qRound(d->floorTicks * tickMs))
		.arg(qRound(had * tickMs))
		.arg(qRound(added * tickMs));
}

} // namespace spindle::engine

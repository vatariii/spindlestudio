// SPDX-License-Identifier: GPL-2.0-or-later
//
// "Spindle test pattern": a moving source drawn on the GPU every frame, used
// to see repeated or dropped frames in recordings and streams. It shows
// - a bar sweeping across the canvas (one pass every two seconds),
// - the output frame number and a timecode as seven-segment digits,
// - the frame number as a 24-cell binary strip (white = 1, LSB on the left),
//   which can be read back from a decoded frame.
// The frame number comes from the canvas frame time (obs_get_video_frame_time),
// so the preview and every output show the same value for the same frame.
#include "engine/ObsEngine.hpp"

#include <graphics/graphics.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace spindle::engine {

namespace {

struct TestPattern {
	obs_source_t *source = nullptr;
	uint32_t width = 1920;
	uint32_t height = 1080;
	bool showDigits = true;
};

// Seven-segment masks, bits a..g = 0..6.
const uint8_t kSegments[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};

void rect(gs_eparam_t *color, uint32_t argb, float x, float y, float w, float h)
{
	if (w <= 0.0f || h <= 0.0f)
		return;
	gs_effect_set_color(color, argb);
	gs_matrix_push();
	gs_matrix_translate3f(x, y, 0.0f);
	gs_draw_sprite(nullptr, 0, uint32_t(std::lround(w)), uint32_t(std::lround(h)));
	gs_matrix_pop();
}

void digit(gs_eparam_t *color, uint32_t argb, int value, float x, float y, float w, float h)
{
	const float t = std::max(2.0f, w * 0.16f);
	const float half = h / 2.0f;
	const uint8_t m = kSegments[value % 10];
	if (m & 0x01)
		rect(color, argb, x + t, y, w - 2 * t, t); // a
	if (m & 0x02)
		rect(color, argb, x + w - t, y + t, t, half - 1.5f * t); // b
	if (m & 0x04)
		rect(color, argb, x + w - t, y + half + 0.5f * t, t, half - 1.5f * t); // c
	if (m & 0x08)
		rect(color, argb, x + t, y + h - t, w - 2 * t, t); // d
	if (m & 0x10)
		rect(color, argb, x, y + half + 0.5f * t, t, half - 1.5f * t); // e
	if (m & 0x20)
		rect(color, argb, x, y + t, t, half - 1.5f * t); // f
	if (m & 0x40)
		rect(color, argb, x + t, y + half - 0.5f * t, w - 2 * t, t); // g
}

// Draws digits of `text` ('0'-'9' and ':' as a colon), returns the width used.
float number(gs_eparam_t *color, uint32_t argb, const char *text, float x, float y, float dw, float dh)
{
	const float gap = dw * 0.35f;
	float cx = x;
	for (const char *p = text; *p; ++p) {
		if (*p == ':') {
			const float s = std::max(2.0f, dw * 0.18f);
			rect(color, argb, cx + gap * 0.3f, y + dh * 0.28f, s, s);
			rect(color, argb, cx + gap * 0.3f, y + dh * 0.68f, s, s);
			cx += gap + s;
			continue;
		}
		digit(color, argb, *p - '0', cx, y, dw, dh);
		cx += dw + gap;
	}
	return cx - x;
}

const char *tpName(void *)
{
	return "Spindle test pattern (moving)";
}

void tpUpdate(void *data, obs_data_t *settings)
{
	auto *tp = static_cast<TestPattern *>(data);
	tp->width = uint32_t(std::max<long long>(16, obs_data_get_int(settings, "width")));
	tp->height = uint32_t(std::max<long long>(16, obs_data_get_int(settings, "height")));
	tp->showDigits = obs_data_get_bool(settings, "show_digits");
}

void *tpCreate(obs_data_t *settings, obs_source_t *source)
{
	auto *tp = new TestPattern;
	tp->source = source;
	tpUpdate(tp, settings);
	return tp;
}

void tpDestroy(void *data)
{
	delete static_cast<TestPattern *>(data);
}

void tpDefaults(obs_data_t *settings)
{
	obs_video_info ovi = {};
	const bool have = obs_get_video_info(&ovi);
	obs_data_set_default_int(settings, "width", have ? ovi.base_width : 1920);
	obs_data_set_default_int(settings, "height", have ? ovi.base_height : 1080);
	obs_data_set_default_bool(settings, "show_digits", true);
}

obs_properties_t *tpProperties(void *)
{
	obs_properties_t *props = obs_properties_create();
	obs_properties_add_int(props, "width", "Width", 16, 8192, 1);
	obs_properties_add_int(props, "height", "Height", 16, 8192, 1);
	obs_properties_add_bool(props, "show_digits", "Show frame number and timecode");
	return props;
}

uint32_t tpWidth(void *data)
{
	return static_cast<TestPattern *>(data)->width;
}

uint32_t tpHeight(void *data)
{
	return static_cast<TestPattern *>(data)->height;
}

void tpRender(void *data, gs_effect_t *)
{
	auto *tp = static_cast<TestPattern *>(data);
	obs_video_info ovi = {};
	if (!obs_get_video_info(&ovi) || ovi.fps_num == 0)
		return;
	const uint64_t ns = obs_get_video_frame_time();
	// Frame index of the canvas clock (rounded to the nearest frame).
	const double fps = double(ovi.fps_num) / double(ovi.fps_den);
	const uint64_t frame = uint64_t(std::llround(double(ns) * fps / 1e9));

	const float W = float(tp->width);
	const float H = float(tp->height);

	gs_effect_t *solid = obs_get_base_effect(OBS_EFFECT_SOLID);
	gs_eparam_t *color = gs_effect_get_param_by_name(solid, "color");
	gs_technique_t *tech = gs_effect_get_technique(solid, "Solid");

	gs_technique_begin(tech);
	gs_technique_begin_pass(tech, 0);

	rect(color, 0xFF14121A, 0, 0, W, H);
	// Static reference grid (eight columns) so motion is easy to judge.
	for (int i = 1; i < 8; i++)
		rect(color, 0xFF2A2734, W * float(i) / 8.0f - 1.0f, 0, 2.0f, H);

	// Sweeping bar: one pass every two seconds of frames.
	const uint64_t period = std::max<uint64_t>(1, uint64_t(std::llround(fps * 2.0)));
	const float phase = float(frame % period) / float(period);
	const float barW = std::max(8.0f, W / 40.0f);
	rect(color, 0xFFC9B5EE, phase * (W - barW), 0, barW, H);

	if (tp->showDigits) {
		const float dh = H * 0.11f;
		const float dw = dh * 0.55f;
		char text[32];
		snprintf(text, sizeof(text), "%07llu", static_cast<unsigned long long>(frame % 10000000ull));
		rect(color, 0xE0101016, W * 0.04f - dw * 0.4f, H * 0.08f - dh * 0.3f, dw * 1.35f * 7 + dw, dh * 1.6f);
		number(color, 0xFFF3F1F7, text, W * 0.04f, H * 0.08f, dw, dh);

		const uint64_t fpsInt = uint64_t(std::llround(fps));
		const uint64_t totalSec = fpsInt ? frame / fpsInt : 0;
		const uint64_t ff = fpsInt ? frame % fpsInt : 0;
		snprintf(text, sizeof(text), "%02llu:%02llu:%02llu:%02llu",
			 static_cast<unsigned long long>((totalSec / 3600) % 100),
			 static_cast<unsigned long long>((totalSec / 60) % 60),
			 static_cast<unsigned long long>(totalSec % 60), static_cast<unsigned long long>(ff));
		const float th = dh * 0.6f;
		const float tw = th * 0.55f;
		number(color, 0xFFE7C6A9, text, W * 0.04f, H * 0.08f + dh * 1.7f, tw, th);
	}

	// Binary frame strip along the bottom edge.
	const int bits = 24;
	const float cell = W / float(bits + 2);
	const float stripH = std::max(8.0f, H * 0.04f);
	rect(color, 0xFF000000, 0, H - stripH * 1.5f, W, stripH * 1.5f);
	for (int b = 0; b < bits; b++) {
		const bool on = (frame >> b) & 1u;
		rect(color, on ? 0xFFFFFFFF : 0xFF303030, cell * float(b + 1) + 2.0f, H - stripH * 1.25f, cell - 4.0f,
		     stripH);
	}

	gs_technique_end_pass(tech);
	gs_technique_end(tech);
}

} // namespace

void ObsEngine::registerSpindleSources()
{
	static bool registered = false;
	if (registered)
		return;
	registered = true;
	obs_source_info info = {};
	info.id = "spindle_test_pattern";
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
	info.get_name = tpName;
	info.create = tpCreate;
	info.destroy = tpDestroy;
	info.update = tpUpdate;
	info.get_defaults = tpDefaults;
	info.get_properties = tpProperties;
	info.get_width = tpWidth;
	info.get_height = tpHeight;
	info.video_render = tpRender;
	info.icon_type = OBS_ICON_TYPE_COLOR;
	obs_register_source(&info);
}

} // namespace spindle::engine

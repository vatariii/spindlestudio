// SPDX-License-Identifier: GPL-2.0-or-later
//
// Display lifecycle adapted from OBS Studio's OBSQTDisplay
// (frontend/widgets/OBSQTDisplay.cpp), Copyright the OBS Studio contributors,
// GPL-2.0-or-later. See NOTICE.
#include "engine/ObsAudition.hpp"

#include "engine/ObsEngine.hpp"
#include "engine/ObsBrowserEvents.hpp"
#include "engine/MinimizeWatch.hpp"
#include "engine/NativeClip.hpp"

#include <graphics/graphics.h>
#include <graphics/vec4.h>

#include <QPlatformSurfaceEvent>
#include <QWindow>

#include <algorithm>
#include <cmath>

#include <windows.h>

namespace spindle::engine {

namespace {

// 0xAABBGGRR: panel colour #191B23.
constexpr uint32_t kBackground = 0xFF231B19u;

void fillRect(gs_effect_t *solid, float x, float y, float w, float h, float r, float g, float b)
{
	gs_eparam_t *color = gs_effect_get_param_by_name(solid, "color");
	vec4 c;
	vec4_set(&c, r, g, b, 1.0f);
	gs_effect_set_vec4(color, &c);
	gs_technique_t *tech = gs_effect_get_technique(solid, "Solid");
	gs_technique_begin(tech);
	gs_technique_begin_pass(tech, 0);
	gs_matrix_push();
	gs_matrix_translate3f(x, y, 0.0f);
	gs_draw_sprite(nullptr, 0, uint32_t(std::max(1.0f, w)), uint32_t(std::max(1.0f, h)));
	gs_matrix_pop();
	gs_technique_end_pass(tech);
	gs_technique_end(tech);
}

} // namespace

ObsAudition::ObsAudition(obs_source_t *source, QWidget *parent) : QWidget(parent)
{
	m_source = OBSSource(source);
	obs_source_release(source); // OBSSource took its own reference
	setAttribute(Qt::WA_PaintOnScreen);
	setAttribute(Qt::WA_StaticContents);
	setAttribute(Qt::WA_NoSystemBackground);
	setAttribute(Qt::WA_OpaquePaintEvent);
	setAttribute(Qt::WA_DontCreateNativeAncestors);
	setAttribute(Qt::WA_NativeWindow);
	// A native window over alien ancestors: keep it inside what they show.
	new NativeClip(this);
	m_minimize = new MinimizeWatch(this, [this](bool) { applyEnabled(); });
	setMinimumSize(200, 112);
	setAccessibleName(QStringLiteral("Overlay audition"));
	setAccessibleDescription(QStringLiteral("A private copy of the overlay. Not part of the program output."));
	// Showing makes the copy run its video tick and draw; it is never active,
	// so it does not count as on air.
	if (m_source) {
		obs_source_inc_showing(m_source);
		m_showing = true;
	}
	if (QWindow *w = windowHandle()) {
		connect(w, &QWindow::visibleChanged, this, [this](bool visible) {
			if (!visible)
				return;
			if (!m_display) {
				createDisplay();
			} else {
				const QSize size = pixelSize();
				obs_display_resize(m_display, uint32_t(size.width()), uint32_t(size.height()));
			}
		});
		w->installEventFilter(this);
	}
}

ObsAudition::~ObsAudition()
{
	destroyDisplay();
	if (m_showing && m_source)
		obs_source_dec_showing(m_source);
	m_source = nullptr;
}

QSize ObsAudition::pixelSize() const
{
	const qreal dpr = devicePixelRatioF();
	return QSize(int(width() * dpr), int(height() * dpr));
}

void ObsAudition::createDisplay()
{
	if (m_display || !windowHandle() || !windowHandle()->isExposed())
		return;
	const QSize size = pixelSize();
	gs_init_data info = {};
	info.cx = uint32_t(std::max(1, size.width()));
	info.cy = uint32_t(std::max(1, size.height()));
	info.format = GS_BGRA;
	info.zsformat = GS_ZS_NONE;
	info.window.hwnd = reinterpret_cast<HWND>(windowHandle()->winId());
	m_margin.store(float(10.0 * devicePixelRatioF()));
	m_display = obs_display_create(&info, kBackground);
	if (!m_display)
		return;
	obs_display_add_draw_callback(m_display, &ObsAudition::draw, this);
	applyEnabled();
}

void ObsAudition::destroyDisplay()
{
	if (!m_display)
		return;
	obs_display_remove_draw_callback(m_display, &ObsAudition::draw, this);
	m_display = nullptr;
}

void ObsAudition::setRenderingEnabled(bool enabled)
{
	m_enabled.store(enabled);
	applyEnabled();
}

void ObsAudition::applyEnabled()
{
	if (m_display)
		obs_display_set_enabled(m_display, m_enabled.load() && !m_minimize->minimized());
}

QString ObsAudition::settingsJson() const
{
	if (!m_source)
		return QStringLiteral("{}");
	OBSDataAutoRelease settings = obs_source_get_settings(m_source);
	const char *json = settings ? obs_data_get_json(settings) : nullptr;
	return json ? QString::fromUtf8(json) : QStringLiteral("{}");
}

bool ObsAudition::updateSettings(const QString &patchJson, QString *error)
{
	if (!m_source) {
		if (error)
			*error = QStringLiteral("The audition copy is not available.");
		return false;
	}
	OBSDataAutoRelease patch = obs_data_create_from_json(patchJson.toUtf8().constData());
	if (!patch) {
		if (error)
			*error = QStringLiteral("The settings are not valid JSON.");
		return false;
	}
	browser::clampBeforeUpdate(m_source, patch);
	obs_source_update(m_source, patch);
	return true;
}

QSize ObsAudition::sourceSize() const
{
	if (!m_source)
		return QSize();
	return QSize(int(obs_source_get_width(m_source)), int(obs_source_get_height(m_source)));
}

void ObsAudition::draw(void *param, uint32_t cx, uint32_t cy)
{
	auto *self = static_cast<ObsAudition *>(param);
	if (!self->m_enabled.load() || !self->m_source)
		return;
	const uint32_t sw = obs_source_get_width(self->m_source);
	const uint32_t sh = obs_source_get_height(self->m_source);

	gs_effect_t *solid = obs_get_base_effect(OBS_EFFECT_SOLID);
	gs_viewport_push();
	gs_projection_push();
	gs_set_viewport(0, 0, int(cx), int(cy));
	gs_ortho(0.0f, float(cx), 0.0f, float(cy), -100.0f, 100.0f);
	// Checkerboard, so transparent parts of the overlay read as transparent.
	// The clear colour is the dark square; only the light squares are drawn,
	// and the squares grow with the view so a frame stays a few hundred quads.
	const float tile = std::max(std::round(12.0f * self->m_margin.load() / 10.0f), float(cx) / 48.0f);
	int row = 0;
	for (float y = 0.0f; y < float(cy); y += tile, ++row)
		for (float x = (row % 2) ? tile : 0.0f; x < float(cx); x += 2.0f * tile)
			fillRect(solid, x, y, tile, tile, 0.125f, 0.133f, 0.165f);
	gs_projection_pop();
	gs_viewport_pop();

	if (!sw || !sh)
		return;
	const float margin = self->m_margin.load();
	const float availW = std::max(1.0f, float(cx) - 2.0f * margin);
	const float availH = std::max(1.0f, float(cy) - 2.0f * margin);
	const float scale = std::min(availW / float(sw), availH / float(sh));
	const float w = float(sw) * scale;
	const float h = float(sh) * scale;
	const float x = (float(cx) - w) / 2.0f;
	const float y = (float(cy) - h) / 2.0f;

	gs_viewport_push();
	gs_projection_push();
	gs_set_viewport(int(x), int(y), int(w), int(h));
	gs_ortho(0.0f, float(sw), 0.0f, float(sh), -100.0f, 100.0f);
	gs_blend_state_push();
	gs_enable_blending(true);
	gs_blend_function_separate(GS_BLEND_SRCALPHA, GS_BLEND_INVSRCALPHA, GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
	obs_source_video_render(self->m_source);
	gs_blend_state_pop();
	gs_projection_pop();
	gs_viewport_pop();
}

void ObsAudition::paintEvent(QPaintEvent *event)
{
	createDisplay();
	QWidget::paintEvent(event);
}

void ObsAudition::resizeEvent(QResizeEvent *event)
{
	QWidget::resizeEvent(event);
	createDisplay();
	if (m_display && isVisible()) {
		const QSize size = pixelSize();
		obs_display_resize(m_display, uint32_t(std::max(1, size.width())), uint32_t(std::max(1, size.height())));
	}
}

void ObsAudition::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	m_minimize->attach();
	createDisplay();
}

bool ObsAudition::eventFilter(QObject *obj, QEvent *event)
{
	if (event->type() == QEvent::PlatformSurface) {
		auto *surfaceEvent = static_cast<QPlatformSurfaceEvent *>(event);
		if (surfaceEvent->surfaceEventType() == QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed)
			destroyDisplay();
	}
	return QWidget::eventFilter(obj, event);
}

// --- factory ------------------------------------------------------------------------

SourceAudition *ObsEngine::createAudition(const QString &typeId, const QString &settingsJson, QWidget *parent,
					  QString *error)
{
	if (!isSourceTypeAvailable(typeId)) {
		if (error)
			*error = QStringLiteral("The source type is not loaded.");
		return nullptr;
	}
	OBSDataAutoRelease settings = settingsJson.trimmed().isEmpty()
					      ? obs_data_create()
					      : obs_data_create_from_json(settingsJson.toUtf8().constData());
	if (!settings) {
		if (error)
			*error = QStringLiteral("The settings are not valid JSON.");
		return nullptr;
	}
	obs_source_t *source = obs_source_create_private(typeId.toUtf8().constData(), "Spindle Studio audition",
							   settings);
	if (!source) {
		if (error)
			*error = QStringLiteral("The audition copy could not be created.");
		return nullptr;
	}
	return new ObsAudition(source, parent);
}

} // namespace spindle::engine

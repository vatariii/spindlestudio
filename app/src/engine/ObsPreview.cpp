// SPDX-License-Identifier: GPL-2.0-or-later
//
// Display lifecycle adapted from OBS Studio's OBSQTDisplay
// (frontend/widgets/OBSQTDisplay.cpp), Copyright the OBS Studio contributors,
// GPL-2.0-or-later. See NOTICE.
#include "engine/ObsPreview.hpp"

#include "engine/MinimizeWatch.hpp"
#include "engine/NativeClip.hpp"
#include "engine/ObsEngine.hpp"

#include <graphics/graphics.h>
#include <graphics/matrix4.h>
#include <graphics/vec3.h>
#include <graphics/vec4.h>
#include <util/platform.h>

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPlatformSurfaceEvent>
#include <QWindow>

#include <algorithm>

#include <windows.h>

namespace spindle::engine {

namespace {

// 0xAABBGGRR, matches the workspace background (#0B0C10).
constexpr uint32_t kBackground = 0xFF100C0Bu;

void drawRectOutline(gs_effect_t *solid, float x0, float y0, float x1, float y1, float r, float g, float b, float a)
{
	gs_eparam_t *color = gs_effect_get_param_by_name(solid, "color");
	struct vec4 c;
	vec4_set(&c, r, g, b, a);
	gs_effect_set_vec4(color, &c);
	gs_render_start(true);
	gs_vertex2f(x0, y0);
	gs_vertex2f(x1, y0);
	gs_vertex2f(x1, y1);
	gs_vertex2f(x0, y1);
	gs_vertex2f(x0, y0);
	gs_render_stop(GS_LINESTRIP);
}

struct DrawCtx {
	gs_effect_t *solid;
};

bool drawSelected(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
	if (!obs_sceneitem_selected(item) || !obs_sceneitem_visible(item))
		return true;
	auto *ctx = static_cast<DrawCtx *>(param);
	struct matrix4 box;
	obs_sceneitem_get_box_transform(item, &box);
	gs_matrix_push();
	gs_matrix_mul(&box);
	// Pearl lilac selection outline (#C3B1F2); peach when locked.
	if (obs_sceneitem_locked(item))
		drawRectOutline(ctx->solid, 0.0f, 0.0f, 1.0f, 1.0f, 0.953f, 0.776f, 0.604f, 1.0f);
	else
		drawRectOutline(ctx->solid, 0.0f, 0.0f, 1.0f, 1.0f, 0.765f, 0.694f, 0.949f, 1.0f);
	gs_matrix_pop();
	return true;
}

std::atomic<quint64> g_resizes{0};
std::atomic<quint64> g_moves{0};
std::atomic<quint64> g_draws{0};
std::atomic<quint64> g_slowDraws{0};
std::atomic<quint64> g_drawNs{0};

// Counts one draw callback and its duration when it goes out of scope.
struct DrawTimer {
	const uint64_t start = os_gettime_ns();
	~DrawTimer()
	{
		const uint64_t ns = os_gettime_ns() - start;
		g_draws.fetch_add(1, std::memory_order_relaxed);
		g_drawNs.fetch_add(ns, std::memory_order_relaxed);
		if (ns > 2000000)
			g_slowDraws.fetch_add(1, std::memory_order_relaxed);
	}
};

} // namespace

ObsPreview::Churn ObsPreview::churn()
{
	Churn c;
	c.resizes = g_resizes.load(std::memory_order_relaxed);
	c.moves = g_moves.load(std::memory_order_relaxed);
	c.draws = g_draws.load(std::memory_order_relaxed);
	c.slowDraws = g_slowDraws.load(std::memory_order_relaxed);
	c.drawMsTotal = double(g_drawNs.load(std::memory_order_relaxed)) / 1e6;
	return c;
}

ObsPreview::ObsPreview(ObsEngine *engine, QWidget *parent, Role role)
	: QWidget(parent), m_engine(engine), m_role(role)
{
	setAttribute(Qt::WA_PaintOnScreen);
	setAttribute(Qt::WA_StaticContents);
	setAttribute(Qt::WA_NoSystemBackground);
	setAttribute(Qt::WA_OpaquePaintEvent);
	setAttribute(Qt::WA_DontCreateNativeAncestors);
	setAttribute(Qt::WA_NativeWindow);
	// A native window over alien ancestors: keep it inside what they show.
	new NativeClip(this);
	m_minimize = new MinimizeWatch(this, [this](bool) { applyEnabled(); });
	setFocusPolicy(Qt::StrongFocus);
	setMouseTracking(false);
	setMinimumSize(160, 90);
	setAccessibleName(QStringLiteral("Program preview"));
	setAccessibleDescription(QStringLiteral("Live program output. Click a source to select it, drag to move it, "
						"arrow keys nudge the selection, Escape clears it."));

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
		connect(w, &QWindow::screenChanged, this, [this](QScreen *) {
			createDisplay();
			const QSize size = pixelSize();
			if (m_display)
				obs_display_resize(m_display, uint32_t(size.width()), uint32_t(size.height()));
		});
		w->installEventFilter(this);
	}

	if (m_role == Role::StudioPreview) {
		setAccessibleName(QStringLiteral("Preview"));
		setAccessibleDescription(QStringLiteral("Studio Mode preview: the scene you are preparing. It is not "
							"on the stream or the recording until you transition. Click a "
							"source to select it, drag to move it, arrow keys nudge the "
							"selection, Escape clears it."));
		connect(engine, &BroadcastEngine::previewSceneChanged, this, &ObsPreview::setScene);
		setScene(engine->previewSceneUuid());
	} else {
		connect(engine, &BroadcastEngine::currentSceneChanged, this, &ObsPreview::setScene);
		connect(engine, &BroadcastEngine::studioModeChanged, this, [this](bool on) {
			m_editable.store(!on);
			m_dragItem = nullptr;
		});
		m_editable.store(!engine->studioMode());
		setScene(engine->currentSceneUuid());
	}
}

ObsPreview::~ObsPreview()
{
	destroyDisplay();
}

QSize ObsPreview::pixelSize() const
{
	const qreal dpr = devicePixelRatioF();
	return QSize(int(width() * dpr), int(height() * dpr));
}

void ObsPreview::createDisplay()
{
	if (m_display || m_destroying || !windowHandle() || !windowHandle()->isExposed())
		return;
	const QSize size = pixelSize();
	gs_init_data info = {};
	info.cx = uint32_t(std::max(1, size.width()));
	info.cy = uint32_t(std::max(1, size.height()));
	info.format = GS_BGRA;
	info.zsformat = GS_ZS_NONE;
	info.window.hwnd = reinterpret_cast<HWND>(windowHandle()->winId());
	m_margin.store(float(8.0 * devicePixelRatioF()));
	m_display = obs_display_create(&info, kBackground);
	if (!m_display)
		return;
	obs_display_add_draw_callback(m_display, &ObsPreview::draw, this);
	applyEnabled();
}

void ObsPreview::destroyDisplay()
{
	if (!m_display)
		return;
	obs_display_remove_draw_callback(m_display, &ObsPreview::draw, this);
	m_display = nullptr; // obs_display_destroy
}

void ObsPreview::setRenderingEnabled(bool enabled)
{
	m_enabled.store(enabled);
	applyEnabled();
}

void ObsPreview::applyEnabled()
{
	if (m_display)
		obs_display_set_enabled(m_display, m_enabled.load() && !m_minimize->minimized());
}

void ObsPreview::setZoom(float zoom)
{
	m_zoom.store(std::max(0.0f, zoom));
	m_panX.store(0.0f);
	m_panY.store(0.0f);
}

void ObsPreview::setScene(const QString &uuid)
{
	OBSSourceAutoRelease source = uuid.isEmpty() ? nullptr : obs_get_source_by_uuid(uuid.toUtf8().constData());
	std::lock_guard<std::mutex> lock(m_sceneMutex);
	m_scene = source ? OBSGetWeakRef(source) : OBSWeakSource();
	m_dragItem = nullptr;
}

OBSScene ObsPreview::sceneRef() const
{
	OBSSource source;
	{
		std::lock_guard<std::mutex> lock(m_sceneMutex);
		source = OBSGetStrongRef(m_scene);
	}
	return source ? OBSScene(obs_scene_from_source(source)) : OBSScene();
}

QString ObsPreview::sceneUuid() const
{
	OBSScene scene = sceneRef();
	return scene ? QString::fromUtf8(obs_source_get_uuid(obs_scene_get_source(scene))) : QString();
}

ObsPreview::Layout ObsPreview::layoutFor(uint32_t cx, uint32_t cy, uint32_t baseW, uint32_t baseH) const
{
	Layout l;
	if (!baseW || !baseH || !cx || !cy)
		return l;
	const float zoom = m_zoom.load();
	if (zoom <= 0.0f) {
		const float margin = m_margin.load();
		const float availW = std::max(1.0f, float(cx) - 2.0f * margin);
		const float availH = std::max(1.0f, float(cy) - 2.0f * margin);
		l.scale = std::min(availW / float(baseW), availH / float(baseH));
	} else {
		l.scale = zoom;
	}
	l.w = float(baseW) * l.scale;
	l.h = float(baseH) * l.scale;
	l.x = (float(cx) - l.w) / 2.0f + (zoom > 0.0f ? m_panX.load() : 0.0f);
	l.y = (float(cy) - l.h) / 2.0f + (zoom > 0.0f ? m_panY.load() : 0.0f);
	return l;
}

void ObsPreview::draw(void *param, uint32_t cx, uint32_t cy)
{
	const DrawTimer timer;
	auto *self = static_cast<ObsPreview *>(param);
	if (!self->m_enabled.load())
		return;
	obs_video_info ovi;
	if (!obs_get_video_info(&ovi))
		return;
	const Layout l = self->layoutFor(cx, cy, ovi.base_width, ovi.base_height);
	if (l.w < 1.0f || l.h < 1.0f)
		return;

	gs_viewport_push();
	gs_projection_push();
	gs_set_viewport(int(l.x), int(l.y), int(l.w), int(l.h));
	gs_ortho(0.0f, float(ovi.base_width), 0.0f, float(ovi.base_height), -100.0f, 100.0f);

	OBSSource scene;
	{
		std::lock_guard<std::mutex> lock(self->m_sceneMutex);
		scene = OBSGetStrongRef(self->m_scene);
	}

	gs_effect_t *solid = obs_get_base_effect(OBS_EFFECT_SOLID);
	gs_technique_t *tech = gs_effect_get_technique(solid, "Solid");

	if (self->m_role == Role::StudioPreview) {
		// The scene itself over a black backdrop, as the output composites it
		// (OBSBasic::RenderMain in Preview/Program mode). Nothing here reaches
		// an output.
		gs_eparam_t *color = gs_effect_get_param_by_name(solid, "color");
		struct vec4 black;
		vec4_set(&black, 0.0f, 0.0f, 0.0f, 1.0f);
		gs_effect_set_vec4(color, &black);
		gs_technique_begin(tech);
		gs_technique_begin_pass(tech, 0);
		gs_draw_sprite(nullptr, 0, ovi.base_width, ovi.base_height);
		gs_technique_end_pass(tech);
		gs_technique_end(tech);
		if (scene)
			obs_source_video_render(scene);
		gs_load_vertexbuffer(nullptr);
	} else {
		obs_render_main_texture_src_color_only();
	}

	gs_blend_state_push();
	gs_enable_blending(true);
	gs_blend_function(GS_BLEND_SRCALPHA, GS_BLEND_INVSRCALPHA);
	gs_technique_begin(tech);
	gs_technique_begin_pass(tech, 0);

	if (scene && self->m_editable.load()) {
		DrawCtx ctx{solid};
		obs_scene_enum_items(obs_scene_from_source(scene), drawSelected, &ctx);
	}

	if (self->m_safeAreas.load()) {
		const float w = float(ovi.base_width);
		const float h = float(ovi.base_height);
		// EBU R 95: action safe 93 %, graphics (title) safe 90 %.
		drawRectOutline(solid, w * 0.035f, h * 0.035f, w * 0.965f, h * 0.965f, 0.933f, 0.922f, 0.961f, 0.55f);
		drawRectOutline(solid, w * 0.05f, h * 0.05f, w * 0.95f, h * 0.95f, 0.914f, 0.761f, 0.478f, 0.65f);
		// 4:3 centre-cut guide for 16:9 canvases.
		const float cut = (w - h * 4.0f / 3.0f) / 2.0f;
		if (cut > 1.0f)
			drawRectOutline(solid, cut, 0.0f, w - cut, h, 0.624f, 0.580f, 0.933f, 0.45f);
	}

	gs_technique_end_pass(tech);
	gs_technique_end(tech);
	gs_blend_state_pop();

	gs_projection_pop();
	gs_viewport_pop();
}

void ObsPreview::paintEvent(QPaintEvent *event)
{
	createDisplay();
	QWidget::paintEvent(event);
}

void ObsPreview::resizeEvent(QResizeEvent *event)
{
	QWidget::resizeEvent(event);
	createDisplay();
	if (m_display && isVisible()) {
		const QSize size = pixelSize();
		g_resizes.fetch_add(1, std::memory_order_relaxed);
		obs_display_resize(m_display, uint32_t(std::max(1, size.width())), uint32_t(std::max(1, size.height())));
	}
}

void ObsPreview::moveEvent(QMoveEvent *event)
{
	QWidget::moveEvent(event);
	if (m_display) {
		g_moves.fetch_add(1, std::memory_order_relaxed);
		obs_display_update_color_space(m_display);
	}
}

void ObsPreview::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	m_minimize->attach();
	createDisplay();
}

bool ObsPreview::nativeEvent(const QByteArray &, void *message, qintptr *)
{
	const MSG &msg = *static_cast<MSG *>(message);
	if (msg.message == WM_DISPLAYCHANGE && m_display)
		obs_display_update_color_space(m_display);
	return false;
}

bool ObsPreview::eventFilter(QObject *obj, QEvent *event)
{
	if (event->type() == QEvent::PlatformSurface) {
		auto *surfaceEvent = static_cast<QPlatformSurfaceEvent *>(event);
		if (surfaceEvent->surfaceEventType() == QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed)
			destroyDisplay();
	}
	return QWidget::eventFilter(obj, event);
}

bool ObsPreview::canvasPoint(const QPointF &widgetPos, float *x, float *y) const
{
	obs_video_info ovi;
	if (!obs_get_video_info(&ovi))
		return false;
	const QSize size = pixelSize();
	const Layout l = layoutFor(uint32_t(size.width()), uint32_t(size.height()), ovi.base_width, ovi.base_height);
	if (l.scale <= 0.0f)
		return false;
	const qreal dpr = devicePixelRatioF();
	*x = (float(widgetPos.x() * dpr) - l.x) / l.scale;
	*y = (float(widgetPos.y() * dpr) - l.y) / l.scale;
	return true;
}

OBSSceneItem ObsPreview::hitTest(float x, float y) const
{
	OBSScene scene = sceneRef();
	if (!scene)
		return OBSSceneItem();
	struct Ctx {
		vec3 pt;
		obs_sceneitem_t *hit = nullptr;
	} ctx;
	vec3_set(&ctx.pt, x, y, 0.0f);
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
			auto *c = static_cast<Ctx *>(param);
			obs_source_t *source = obs_sceneitem_get_source(item);
			if (!obs_sceneitem_visible(item) || !(obs_source_get_output_flags(source) & OBS_SOURCE_VIDEO))
				return true;
			struct matrix4 box, inv;
			obs_sceneitem_get_box_transform(item, &box);
			if (!matrix4_inv(&inv, &box))
				return true;
			vec3 t;
			vec3_transform(&t, &c->pt, &inv);
			if (t.x >= 0.0f && t.x <= 1.0f && t.y >= 0.0f && t.y <= 1.0f)
				c->hit = item; // later items are higher in the stack
			return true;
		},
		&ctx);
	return OBSSceneItem(ctx.hit);
}

void ObsPreview::mousePressEvent(QMouseEvent *event)
{
	setFocus(Qt::MouseFocusReason);
	if (event->button() == Qt::MiddleButton && m_zoom.load() > 0.0f) {
		m_panning = true;
		m_panStart = event->position();
		m_panStartX = m_panX.load();
		m_panStartY = m_panY.load();
		return;
	}
	if (event->button() != Qt::LeftButton || !m_editable.load())
		return;
	float x = 0, y = 0;
	if (!canvasPoint(event->position(), &x, &y))
		return;
	OBSSceneItem item = hitTest(x, y);
	m_engine->notifySelectionFromPreview(sceneUuid(), item ? obs_sceneitem_get_id(item) : 0);
	m_dragItem = nullptr;
	if (item && !obs_sceneitem_locked(item)) {
		m_dragItem = item;
		struct vec2 pos;
		obs_sceneitem_get_pos(item, &pos);
		m_itemStartX = pos.x;
		m_itemStartY = pos.y;
		m_dragStartX = x;
		m_dragStartY = y;
	}
}

void ObsPreview::mouseMoveEvent(QMouseEvent *event)
{
	if (m_panning) {
		const qreal dpr = devicePixelRatioF();
		const QPointF d = (event->position() - m_panStart) * dpr;
		m_panX.store(m_panStartX + float(d.x()));
		m_panY.store(m_panStartY + float(d.y()));
		return;
	}
	if (!m_dragItem || !(event->buttons() & Qt::LeftButton))
		return;
	float x = 0, y = 0;
	if (!canvasPoint(event->position(), &x, &y))
		return;
	struct vec2 pos;
	vec2_set(&pos, std::round(m_itemStartX + (x - m_dragStartX)), std::round(m_itemStartY + (y - m_dragStartY)));
	obs_sceneitem_set_pos(m_dragItem, &pos);
}

void ObsPreview::mouseReleaseEvent(QMouseEvent *event)
{
	if (event->button() == Qt::MiddleButton)
		m_panning = false;
	if (event->button() == Qt::LeftButton)
		m_dragItem = nullptr;
}

void ObsPreview::nudge(float dx, float dy)
{
	OBSScene scene = sceneRef();
	const int64_t id = m_engine->selectedItem();
	if (!scene || !id || !m_editable.load())
		return;
	obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(scene, id);
	if (!item || obs_sceneitem_locked(item))
		return;
	struct vec2 pos;
	obs_sceneitem_get_pos(item, &pos);
	pos.x += dx;
	pos.y += dy;
	obs_sceneitem_set_pos(item, &pos);
}

void ObsPreview::keyPressEvent(QKeyEvent *event)
{
	const float step = (event->modifiers() & Qt::ShiftModifier) ? 10.0f : 1.0f;
	switch (event->key()) {
	case Qt::Key_Left:
		nudge(-step, 0.0f);
		return;
	case Qt::Key_Right:
		nudge(step, 0.0f);
		return;
	case Qt::Key_Up:
		nudge(0.0f, -step);
		return;
	case Qt::Key_Down:
		nudge(0.0f, step);
		return;
	case Qt::Key_Escape:
		if (m_editable.load())
			m_engine->notifySelectionFromPreview(sceneUuid(), 0);
		return;
	default:
		QWidget::keyPressEvent(event);
	}
}

void ObsPreview::focusInEvent(QFocusEvent *event)
{
	QWidget::focusInEvent(event);
	emit focusChanged(true);
}

void ObsPreview::focusOutEvent(QFocusEvent *event)
{
	QWidget::focusOutEvent(event);
	emit focusChanged(false);
}

} // namespace spindle::engine

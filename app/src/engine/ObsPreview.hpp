// SPDX-License-Identifier: GPL-2.0-or-later
//
// Native program preview: a Qt native child window that libobs renders into
// through obs_display (swap chain on the graphics thread). Window/display
// lifecycle handling is adapted from OBS Studio's OBSQTDisplay
// (frontend/widgets/OBSQTDisplay.cpp), Copyright the OBS Studio contributors,
// GPL-2.0-or-later. See NOTICE.
//
// Guides (selection boxes, safe areas) are drawn only into this display's
// swap chain, after the program texture; they are never part of the output.
#pragma once

#include "engine/BroadcastEngine.hpp"

#include <obs.hpp>

#include <QWidget>

#include <atomic>
#include <mutex>

namespace spindle::engine {

class MinimizeWatch;
class ObsEngine;

class ObsPreview final : public QWidget, public PreviewView {
	Q_OBJECT

public:
	// Program: the output texture (what is streamed and recorded). It is
	// editable while Studio Mode is off and read-only while it is on.
	// StudioPreview: the Studio Mode preview scene, rendered from the scene
	// itself (never from an output) and always editable.
	enum class Role { Program, StudioPreview };

	ObsPreview(ObsEngine *engine, QWidget *parent = nullptr, Role role = Role::Program);
	~ObsPreview() override;

	QPaintEngine *paintEngine() const override { return nullptr; }

	void createDisplay();
	void destroyDisplay();

	// 0 = fit to the window; otherwise 1.0 = 100 % (one canvas pixel per
	// device pixel).
	QWidget *widget() override { return this; }
	void setZoom(float zoom) override;
	float zoom() const override { return m_zoom.load(); }
	void setSafeAreas(bool on) override { m_safeAreas.store(on); }
	bool safeAreas() const override { return m_safeAreas.load(); }
	void setRenderingEnabled(bool enabled) override;
	bool renderingEnabled() const override { return m_enabled.load(); }

	// Diagnostics for every preview in the process: how often a display was
	// resized or moved (each makes the graphics thread resize its swap chain or
	// re-check its colour space) and how long the draw callbacks took. Read by
	// the comparison bench.
	struct Churn {
		quint64 resizes = 0;
		quint64 moves = 0;
		quint64 draws = 0;
		quint64 slowDraws = 0; // over 2 ms
		double drawMsTotal = 0.0;
	};
	static Churn churn();

signals:
	void focusChanged(bool focused);

protected:
	void paintEvent(QPaintEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	void moveEvent(QMoveEvent *event) override;
	void showEvent(QShowEvent *event) override;
	bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;
	bool eventFilter(QObject *obj, QEvent *event) override;
	void mousePressEvent(QMouseEvent *event) override;
	void mouseMoveEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;
	void keyPressEvent(QKeyEvent *event) override;
	void focusInEvent(QFocusEvent *event) override;
	void focusOutEvent(QFocusEvent *event) override;

private:
	struct Layout {
		float scale = 1.0f;
		float x = 0.0f;
		float y = 0.0f;
		float w = 0.0f;
		float h = 0.0f;
	};

	static void draw(void *param, uint32_t cx, uint32_t cy);
	Layout layoutFor(uint32_t cx, uint32_t cy, uint32_t baseW, uint32_t baseH) const;
	QSize pixelSize() const;
	bool canvasPoint(const QPointF &widgetPos, float *x, float *y) const;
	OBSSceneItem hitTest(float x, float y) const;
	void setScene(const QString &uuid);
	OBSScene sceneRef() const;
	QString sceneUuid() const;
	void nudge(float dx, float dy);
	// Draws only while rendering is on and the window is not minimized.
	void applyEnabled();

	ObsEngine *m_engine;
	const Role m_role;
	// Program role: false while Studio Mode is on (the program display is
	// then read-only and draws no selection).
	std::atomic<bool> m_editable{true};
	OBSDisplay m_display;
	bool m_destroying = false;

	std::atomic<bool> m_enabled{true};
	MinimizeWatch *m_minimize = nullptr;
	std::atomic<bool> m_safeAreas{false};
	std::atomic<float> m_zoom{0.0f};
	std::atomic<float> m_panX{0.0f};
	std::atomic<float> m_panY{0.0f};
	std::atomic<float> m_margin{8.0f};

	mutable std::mutex m_sceneMutex;
	OBSWeakSource m_scene;

	OBSSceneItem m_dragItem;
	float m_dragStartX = 0.0f;
	float m_dragStartY = 0.0f;
	float m_itemStartX = 0.0f;
	float m_itemStartY = 0.0f;
	bool m_panning = false;
	QPointF m_panStart;
	float m_panStartX = 0.0f;
	float m_panStartY = 0.0f;
};

} // namespace spindle::engine

// SPDX-License-Identifier: GPL-2.0-or-later
//
// Isolated source audition: a private libobs source (obs_source_create_private,
// never added to a scene, so never part of the program output, a recording or
// a stream) rendered into its own obs_display over a checkerboard, so that
// transparency is visible. Display lifecycle handling follows ObsPreview,
// which is adapted from OBS Studio's OBSQTDisplay
// (frontend/widgets/OBSQTDisplay.cpp), Copyright the OBS Studio contributors,
// GPL-2.0-or-later. See NOTICE.
#pragma once

#include "engine/BroadcastEngine.hpp"

#include <obs.hpp>

#include <QWidget>

#include <atomic>

namespace spindle::engine {

class MinimizeWatch;

class ObsAudition final : public QWidget, public SourceAudition {
	Q_OBJECT

public:
	// Takes ownership of one reference to source.
	ObsAudition(obs_source_t *source, QWidget *parent = nullptr);
	~ObsAudition() override;

	QPaintEngine *paintEngine() const override { return nullptr; }

	QWidget *widget() override { return this; }
	QString settingsJson() const override;
	bool updateSettings(const QString &patchJson, QString *error) override;
	QSize sourceSize() const override;
	void setRenderingEnabled(bool enabled) override;
	bool dispatchBrowserEvent(const QString &eventName, const QString &jsonObject) override;
	bool reloadBrowserPage() override;

protected:
	void paintEvent(QPaintEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	void showEvent(QShowEvent *event) override;
	bool eventFilter(QObject *obj, QEvent *event) override;

private:
	static void draw(void *param, uint32_t cx, uint32_t cy);
	void createDisplay();
	void destroyDisplay();
	QSize pixelSize() const;
	// Draws only while rendering is on and the window is not minimized.
	void applyEnabled();

	OBSSource m_source;
	OBSDisplay m_display;
	std::atomic<bool> m_enabled{true};
	MinimizeWatch *m_minimize = nullptr;
	std::atomic<float> m_margin{8.0f};
	bool m_showing = false;
};

} // namespace spindle::engine

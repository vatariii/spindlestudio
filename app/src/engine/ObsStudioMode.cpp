// SPDX-License-Identifier: GPL-2.0-or-later
//
// Studio Mode: a Preview scene the owner edits, committed to Program with an
// explicit transition. Program stays output channel 0 (the transition source),
// so stream, recording and the audio mix only ever see Program; the preview
// scene is drawn by its own display and counted as showing, never as active,
// like the OBS Studio frontend's Preview/Program mode
// (frontend/widgets/OBSBasic_StudioMode.cpp, OBSBasic_Transitions.cpp).
#include "engine/ObsEngine.hpp"

#include "core/Log.hpp"
#include "engine/ObsPreview.hpp"

namespace spindle::engine {

namespace {

QString qstr(const char *s)
{
	return s ? QString::fromUtf8(s) : QString();
}

} // namespace

OBSSource ObsEngine::sceneSourceByUuid(const QString &uuid) const
{
	if (uuid.isEmpty())
		return OBSSource();
	for (const auto &s : m_sceneOrder)
		if (qstr(obs_source_get_uuid(s)) == uuid)
			return s;
	return OBSSource();
}

void ObsEngine::setPreviewSource(obs_source_t *scene)
{
	if (m_previewScene.Get() == scene)
		return;
	// The new scene starts showing before the old one stops, so a source in
	// both never sees a hide/show pair (OBSBasic::SetCurrentScene does the same).
	OBSSource previous = m_previewScene;
	m_previewScene = scene;
	if (m_previewScene)
		obs_source_inc_showing(m_previewScene);
	if (previous)
		obs_source_dec_showing(previous);
}

void ObsEngine::setStudioMode(bool on)
{
	if (on == m_studioMode)
		return;
	OBSSource program = OBSGetStrongRef(m_currentScene);
	if (on) {
		m_studioMode = true;
		// Preview starts on the program scene; the selection (an item of that
		// scene) stays.
		setPreviewSource(program);
	} else {
		// Leaving Studio Mode never changes Program (as OBS Studio): the
		// editing panels return to the program scene.
		if (m_previewScene.Get() != program.Get()) {
			clearSelectionFlags(m_previewScene);
			clearSelectionFlags(program);
			m_selectedItem = 0;
		}
		setPreviewSource(nullptr);
		m_studioMode = false;
	}
	log::info("[studio] Studio Mode %s", on ? "on" : "off");
	const QString edit = editSceneUuid();
	emit studioModeChanged(on);
	emit previewSceneChanged(previewSceneUuid());
	emit editSceneChanged(edit);
	emit selectionChanged(edit, m_selectedItem);
}

QString ObsEngine::previewSceneUuid() const
{
	if (!m_studioMode)
		return currentSceneUuid();
	return m_previewScene ? qstr(obs_source_get_uuid(m_previewScene)) : QString();
}

bool ObsEngine::setPreviewScene(const QString &uuid)
{
	if (!m_studioMode)
		return false;
	OBSSource target = sceneSourceByUuid(uuid);
	if (!target)
		return false;
	if (target.Get() == m_previewScene.Get())
		return true;
	clearSelectionFlags(m_previewScene);
	clearSelectionFlags(target);
	setPreviewSource(target);
	m_selectedItem = 0;
	emit previewSceneChanged(uuid);
	emit editSceneChanged(uuid);
	emit selectionChanged(uuid, 0);
	return true;
}

void ObsEngine::ensurePreviewSceneValid()
{
	if (!m_studioMode || !m_previewScene)
		return;
	for (const auto &s : m_sceneOrder)
		if (s.Get() == m_previewScene.Get())
			return;
	// The preview scene was deleted: Preview follows Program.
	OBSSource program = OBSGetStrongRef(m_currentScene);
	setPreviewSource(program);
	clearSelectionFlags(program);
	m_selectedItem = 0;
	const QString uuid = previewSceneUuid();
	emit previewSceneChanged(uuid);
	emit editSceneChanged(uuid);
	emit selectionChanged(uuid, 0);
}

bool ObsEngine::transitionToProgram(bool cut, QString *error)
{
	auto fail = [error](const QString &why) {
		if (error)
			*error = why;
		return false;
	};
	if (!m_studioMode)
		return fail(QStringLiteral("Studio Mode is off: choosing a scene switches Program directly."));
	if (!m_previewScene)
		return fail(QStringLiteral("There is no preview scene."));
	OBSSource program = OBSGetStrongRef(m_currentScene);
	if (program.Get() == m_previewScene.Get())
		return fail(QStringLiteral("Preview and Program already show the same scene."));
	const QString uuid = qstr(obs_source_get_uuid(m_previewScene));
	m_forceCut = cut;
	const bool ok = setCurrentScene(uuid);
	m_forceCut = false;
	if (!ok)
		return fail(QStringLiteral("The preview scene is no longer in this collection."));
	log::info("[studio] preview committed to program (%s)",
		  cut ? "cut" : m_lastSwitchTransition.toUtf8().constData());
	return true;
}

PreviewView *ObsEngine::createStudioPreview(QWidget *parent)
{
	auto *preview = new ObsPreview(this, parent, ObsPreview::Role::StudioPreview);
	// Each Studio Mode session makes a new display; drop the deleted ones.
	m_previews.removeIf([](const QPointer<ObsPreview> &p) { return p.isNull(); });
	m_previews.append(preview);
	return preview;
}

} // namespace spindle::engine

// SPDX-License-Identifier: GPL-2.0-or-later
//
// libobs implementation of AlertStage (engine contract 1.9).
//
// Media sources play with restart_on_activate and close_when_inactive off:
// load() sets the files while the items are hidden, which opens and decodes
// the first frame of each without playing it. On a program stage play()
// shows the items, libobs activates both media sources in the same video
// tick and each restarts from the first frame, so picture and sound start
// together. Hiding the items deactivates them, which stops playback; a stage
// therefore never leaves anything running, and a scene that leaves the output
// takes the alert with it instead of resuming it later.
//
// A private stage has no activation (it is never part of the output), so it
// restarts both media itself. Its sound is set to "monitor only".
#pragma once

#include "engine/BroadcastEngine.hpp"

#include <obs.hpp>

#include <QPointer>

#include <functional>

namespace spindle::engine {

class ObsAudition;

class ObsAlertStage final : public AlertStage {
public:
	// A private stage with its own scene and view.
	static ObsAlertStage *createPrivate(const QString &textTypeId, QWidget *parent, QString *error);
	// A stage driving three items of a collection scene.
	// mixerChanged runs when a layer joins or leaves the audio mixer.
	static ObsAlertStage *bind(obs_scene_t *scene, int64_t videoItem, int64_t audioItem, int64_t captionItem,
				   std::function<void()> mixerChanged, QString *error);
	~ObsAlertStage() override;

	QWidget *widget() override;
	bool isPrivate() const override { return m_private; }
	bool valid() const override;
	bool load(const AlertCue &cue, QString *error) override;
	bool play(QString *error) override;
	void stop() override;
	AlertPlayback playback() const override;
	void setAudible(bool audible) override;
	void setRenderingEnabled(bool enabled) override;

private:
	ObsAlertStage() = default;

	struct Items {
		OBSScene scene;
		OBSSceneItem video;
		OBSSceneItem audio;
		OBSSceneItem caption;
		bool ok() const { return scene && video && audio && caption; }
	};
	Items resolve() const;
	void applyMute(const Items &items) const;
	void applyMixerVisibility(const Items &items, bool pictureSound);

	bool m_private = false;
	// Private stage: owned.
	OBSScene m_ownScene;
	QPointer<ObsAudition> m_view;
	// Program stage: the scene is held weakly; items are found by id each time.
	OBSWeakSource m_sceneWeak;
	int64_t m_videoId = 0;
	int64_t m_audioId = 0;
	int64_t m_captionId = 0;
	std::function<void()> m_mixerChanged;

	bool m_loaded = false;
	bool m_playing = false;
	bool m_hasAudioFile = false;
	bool m_hasCaption = false;
	bool m_audible = true;
};

} // namespace spindle::engine

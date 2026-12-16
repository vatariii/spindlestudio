// SPDX-License-Identifier: GPL-2.0-or-later
//
// libobs implementation of AlertStage (engine contract 1.10).
//
// Media sources play with restart_on_activate and close_when_inactive off:
// load() sets the files while the items are hidden, which opens each file and
// decodes its first frames on the media thread without playing it. ready()
// reports when that is done (and, on a program stage, when both sources have
// been deactivated since the last alert, so showing them activates them again).
//
// A program start runs as a graphics task, between two video ticks: the three
// items become visible under the scene lock, and the next tick activates both
// media sources, so each restarts in the same frame and the picture's first
// frame is in that frame's render. Hiding the items deactivates them, which
// stops playback; a stage never leaves anything running, and a scene that
// leaves the output takes the alert with it instead of resuming it later.
//
// Timing. libobs re-anchors a media source's audio timing when its video
// starts (the picture), but a sound-only source keeps its previous timing
// unless its timestamps jump by more than two seconds, and ffmpeg_source
// stamps a clip from the moment it was opened, not the moment it plays. Two
// alerts less than two seconds apart would therefore place the second sound
// by the difference of their load-to-play waits (up to ±100 ms, and into the
// past, which makes libobs grow its audio buffering mid-stream). Each start
// resets the sound source's timing, so the first sound packet maps to the
// moment it arrives, as the picture's first frame does.
//
// The per-alert level is a gain filter Studio manages on each layer; the
// sources' own volume is the user's mixer fader and is never changed by a
// program alert. Without a gain filter a program alert below full level is
// refused rather than played at the fader's level.
//
// A private stage has no activation (it is never part of the output), so it
// restarts both media itself. Its sound is set to "monitor only".
#pragma once

#include "engine/BroadcastEngine.hpp"

#include <obs.hpp>

#include <QElapsedTimer>
#include <QPointer>

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>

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
	bool ready() const override;
	bool play(QString *error) override;
	void stop() override;
	AlertPlayback playback() const override;
	void setAudible(bool audible) override;
	void setRenderingEnabled(bool enabled) override;

	// Shared with a queued program start: stop() advances the generation, so a
	// start that the graphics thread has not run yet does nothing.
	struct StartGate {
		std::mutex mutex;
		uint64_t generation = 0;
	};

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
	std::shared_ptr<StartGate> m_gate = std::make_shared<StartGate>();

	bool m_loaded = false;
	bool m_playing = false;
	bool m_hasAudioFile = false;
	bool m_hasCaption = false;
	bool m_audible = true;
	QElapsedTimer m_loadedAt;
	int m_settleMs = 50; // two video frames: long enough for a tick to see the sources inactive
	// ready(): how long both media sources have been seen inactive (program stage).
	mutable QElapsedTimer m_inactiveFor;
};

} // namespace spindle::engine

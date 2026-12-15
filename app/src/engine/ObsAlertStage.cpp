// SPDX-License-Identifier: GPL-2.0-or-later
#include "engine/ObsAlertStage.hpp"

#include "engine/ObsAudition.hpp"
#include "engine/ObsEngine.hpp"

#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

#include <algorithm>
#include <cmath>

namespace spindle::engine {

namespace {

constexpr const char *kMediaType = "ffmpeg_source";
constexpr const char *kGainType = "gain_filter";
constexpr const char *kLevelFilterName = "Studio alert level";

// The per-event level of a program alert. It is a gain filter Studio manages,
// so the source's own volume stays the user's mixer fader and is never reset
// by an alert. Returns false when no gain filter is available.
bool setAlertLevel(obs_source_t *source, double linear)
{
	if (!source)
		return true;
	if (!obs_source_get_display_name(kGainType))
		return false; // libobs would create an unusable placeholder for an unknown type
	OBSSourceAutoRelease filter = obs_source_get_filter_by_name(source, kLevelFilterName);
	if (filter && !isManagedFilter(filter))
		filter = nullptr; // a filter of the user's that happens to share the name
	const double db = linear > 0.00001 ? 20.0 * std::log10(linear) : -100.0;
	if (!filter) {
		OBSDataAutoRelease settings = obs_data_create();
		obs_data_set_double(settings, "db", db);
		filter = obs_source_create_private(kGainType, kLevelFilterName, settings);
		if (!filter)
			return false;
		OBSDataAutoRelease priv = obs_source_get_private_settings(filter);
		obs_data_set_bool(priv, kManagedFilterKey, true);
		obs_source_filter_add(source, filter);
	} else {
		OBSDataAutoRelease settings = obs_data_create();
		obs_data_set_double(settings, "db", db);
		obs_source_update(filter, settings);
		obs_source_set_enabled(filter, true);
	}
	keepManagedFiltersLast(source);
	return true;
}

MediaState mediaState(obs_source_t *source)
{
	if (!source)
		return MediaState::None;
	switch (obs_source_media_get_state(source)) {
	case OBS_MEDIA_STATE_PLAYING:
		return MediaState::Playing;
	case OBS_MEDIA_STATE_OPENING:
		return MediaState::Opening;
	case OBS_MEDIA_STATE_BUFFERING:
		return MediaState::Buffering;
	case OBS_MEDIA_STATE_PAUSED:
		return MediaState::Paused;
	case OBS_MEDIA_STATE_STOPPED:
		return MediaState::Stopped;
	case OBS_MEDIA_STATE_ENDED:
		return MediaState::Ended;
	case OBS_MEDIA_STATE_ERROR:
		return MediaState::Error;
	case OBS_MEDIA_STATE_NONE:
	default:
		return MediaState::None;
	}
}

// One clip, played once from the start whenever it is activated or restarted.
void setMediaFile(obs_source_t *source, const QString &file)
{
	OBSDataAutoRelease s = obs_data_create();
	obs_data_set_bool(s, "is_local_file", true);
	obs_data_set_string(s, "local_file", QFileInfo(file).absoluteFilePath().toUtf8().constData());
	obs_data_set_bool(s, "looping", false);
	obs_data_set_bool(s, "restart_on_activate", true);
	obs_data_set_bool(s, "close_when_inactive", false);
	obs_data_set_bool(s, "clear_on_media_end", true);
	obs_data_set_bool(s, "hw_decode", false); // transparent VP9 decodes in software (libvpx)
	obs_data_set_int(s, "speed_percent", 100);
	obs_source_update(source, s);
}

void clearMediaFile(obs_source_t *source)
{
	OBSDataAutoRelease s = obs_data_create();
	obs_data_set_bool(s, "is_local_file", true);
	obs_data_set_string(s, "local_file", "");
	obs_data_set_bool(s, "looping", false);
	obs_data_set_bool(s, "restart_on_activate", true);
	obs_data_set_bool(s, "close_when_inactive", false);
	obs_source_update(source, s);
}

void applyTransform(obs_sceneitem_t *item, const ItemTransform &t)
{
	auto finite = [](double v) { return std::isfinite(v); };
	if (!item || !finite(t.posX) || !finite(t.posY) || !finite(t.scaleX) || !finite(t.scaleY))
		return;
	obs_transform_info info = {};
	obs_sceneitem_get_info2(item, &info);
	vec2_set(&info.pos, float(t.posX), float(t.posY));
	info.rot = 0.0f;
	vec2_set(&info.scale, float(std::clamp(t.scaleX, 0.01, 20.0)), float(std::clamp(t.scaleY, 0.01, 20.0)));
	info.alignment = t.alignment;
	info.bounds_type = OBS_BOUNDS_NONE;
	obs_sceneitem_crop crop = {};
	obs_sceneitem_defer_update_begin(item);
	obs_sceneitem_set_info2(item, &info);
	obs_sceneitem_set_crop(item, &crop);
	obs_sceneitem_defer_update_end(item);
}

bool isMedia(obs_sceneitem_t *item)
{
	obs_source_t *s = item ? obs_sceneitem_get_source(item) : nullptr;
	const char *id = s ? obs_source_get_unversioned_id(s) : nullptr;
	return id && strcmp(id, kMediaType) == 0;
}

bool isText(obs_sceneitem_t *item)
{
	obs_source_t *s = item ? obs_sceneitem_get_source(item) : nullptr;
	const char *id = s ? obs_source_get_unversioned_id(s) : nullptr;
	return id && (strcmp(id, "text_gdiplus") == 0 || strcmp(id, "text_ft2_source") == 0);
}

obs_sceneitem_t *addPrivate(obs_scene_t *scene, const char *typeId, const char *name, obs_data_t *settings)
{
	OBSSourceAutoRelease source = obs_source_create_private(typeId, name, settings);
	if (!source)
		return nullptr;
	obs_sceneitem_t *item = obs_scene_add(scene, source); // the scene keeps the reference
	if (item)
		obs_sceneitem_set_visible(item, false);
	return item;
}

} // namespace

ObsAlertStage *ObsAlertStage::createPrivate(const QString &textTypeId, QWidget *parent, QString *error)
{
	OBSSceneAutoRelease scene = obs_scene_create_private("Spindle alert audition");
	if (!scene) {
		if (error)
			*error = QStringLiteral("The audition stage could not be created.");
		return nullptr;
	}
	// Each source gets its own settings object: libobs keeps the object it is
	// given as the source's settings, so a shared one would make the picture
	// and the sound play the same file.
	auto mediaSettings = []() {
		obs_data_t *media = obs_data_create();
		obs_data_set_bool(media, "is_local_file", true);
		obs_data_set_bool(media, "looping", false);
		obs_data_set_bool(media, "restart_on_activate", true);
		obs_data_set_bool(media, "close_when_inactive", false);
		return media;
	};
	OBSDataAutoRelease videoSettings = mediaSettings();
	OBSDataAutoRelease audioSettings = mediaSettings();
	obs_sceneitem_t *video = addPrivate(scene, kMediaType, "Alert audition picture", videoSettings);
	obs_sceneitem_t *audio = addPrivate(scene, kMediaType, "Alert audition sound", audioSettings);
	OBSDataAutoRelease text = obs_data_create();
	obs_sceneitem_t *caption =
		textTypeId.isEmpty() ? nullptr
				     : addPrivate(scene, textTypeId.toUtf8().constData(), "Alert audition caption", text);
	if (!video || !audio || !caption) {
		if (error)
			*error = caption || !textTypeId.isEmpty()
					 ? QStringLiteral("The media player is not available in this build.")
					 : QStringLiteral("The text source is not available in this build.");
		return nullptr;
	}
	// Private: heard on the monitoring device only, never mixed into the output.
	obs_source_set_monitoring_enabled(obs_sceneitem_get_source(video), true);
	obs_source_set_monitoring_enabled(obs_sceneitem_get_source(audio), true);

	auto *stage = new ObsAlertStage;
	stage->m_private = true;
	stage->m_ownScene = OBSScene(scene.Get());
	stage->m_videoId = obs_sceneitem_get_id(video);
	stage->m_audioId = obs_sceneitem_get_id(audio);
	stage->m_captionId = obs_sceneitem_get_id(caption);
	// The view takes its own reference to the scene's source.
	obs_source_t *sceneSource = obs_source_get_ref(obs_scene_get_source(scene));
	stage->m_view = new ObsAudition(sceneSource, parent);
	stage->m_view->setAccessibleName(QStringLiteral("Alert audition"));
	stage->m_view->setAccessibleDescription(
		QStringLiteral("A private stage the size of your canvas. Not part of the stream or recording."));
	return stage;
}

ObsAlertStage *ObsAlertStage::bind(obs_scene_t *scene, int64_t videoItem, int64_t audioItem, int64_t captionItem,
				   std::function<void()> mixerChanged, QString *error)
{
	if (!scene) {
		if (error)
			*error = QStringLiteral("The alert scene was not found.");
		return nullptr;
	}
	obs_sceneitem_t *v = obs_scene_find_sceneitem_by_id(scene, videoItem);
	obs_sceneitem_t *a = obs_scene_find_sceneitem_by_id(scene, audioItem);
	obs_sceneitem_t *c = obs_scene_find_sceneitem_by_id(scene, captionItem);
	if (!isMedia(v) || !isMedia(a) || !isText(c)) {
		if (error)
			*error = QStringLiteral("The alert scene is missing its picture, sound or caption layer.");
		return nullptr;
	}
	auto *stage = new ObsAlertStage;
	stage->m_private = false;
	stage->m_sceneWeak = OBSGetWeakRef(obs_scene_get_source(scene));
	stage->m_videoId = videoItem;
	stage->m_audioId = audioItem;
	stage->m_captionId = captionItem;
	stage->m_mixerChanged = std::move(mixerChanged);
	// Items left visible (for example by a crash during an alert) must not play later.
	stage->stop();
	// Until a cue says otherwise, sound comes from the sound layer.
	stage->applyMixerVisibility(stage->resolve(), false);
	return stage;
}

ObsAlertStage::~ObsAlertStage()
{
	stop();
	delete m_view.data(); // releases the view's scene reference and its display
}

ObsAlertStage::Items ObsAlertStage::resolve() const
{
	Items out;
	if (m_private) {
		out.scene = m_ownScene;
	} else {
		OBSSourceAutoRelease src = obs_weak_source_get_source(m_sceneWeak);
		if (!src || obs_source_removed(src))
			return out;
		out.scene = OBSScene(obs_scene_from_source(src));
	}
	if (!out.scene)
		return out;
	out.video = OBSSceneItem(obs_scene_find_sceneitem_by_id(out.scene, m_videoId));
	out.audio = OBSSceneItem(obs_scene_find_sceneitem_by_id(out.scene, m_audioId));
	out.caption = OBSSceneItem(obs_scene_find_sceneitem_by_id(out.scene, m_captionId));
	if (out.video && !isMedia(out.video))
		out.video = nullptr;
	if (out.audio && !isMedia(out.audio))
		out.audio = nullptr;
	if (out.caption && !isText(out.caption))
		out.caption = nullptr;
	return out;
}

QWidget *ObsAlertStage::widget()
{
	return m_view.data();
}

bool ObsAlertStage::valid() const
{
	return resolve().ok();
}

void ObsAlertStage::applyMute(const Items &items) const
{
	obs_source_t *video = obs_sceneitem_get_source(items.video);
	obs_source_t *audio = obs_sceneitem_get_source(items.audio);
	const bool silent = m_private && !m_audible;
	// With a separate sound file the picture is silent; without one the
	// picture's own sound (if any) plays.
	obs_source_set_muted(video, silent || m_hasAudioFile);
	obs_source_set_muted(audio, silent || !m_hasAudioFile);
}

void ObsAlertStage::applyMixerVisibility(const Items &items, bool pictureSound)
{
	// The layer that makes no sound stays out of the audio mixer, so the mixer
	// shows no dead fader for it.
	bool changed = false;
	auto set = [&changed](obs_sceneitem_t *item, bool hidden) {
		obs_source_t *src = obs_sceneitem_get_source(item);
		if (!src)
			return;
		OBSDataAutoRelease priv = obs_source_get_private_settings(src);
		if (obs_data_get_bool(priv, kMixerHiddenKey) != hidden) {
			obs_data_set_bool(priv, kMixerHiddenKey, hidden);
			changed = true;
		}
	};
	set(items.video, !pictureSound);
	set(items.audio, pictureSound);
	if (changed && m_mixerChanged)
		m_mixerChanged();
}

bool ObsAlertStage::load(const AlertCue &cue, QString *error)
{
	const Items items = resolve();
	if (!items.ok()) {
		if (error)
			*error = QStringLiteral("The alert scene is missing its picture, sound or caption layer.");
		return false;
	}
	if (cue.videoFile.isEmpty() || !QFileInfo(cue.videoFile).isFile()) {
		if (error)
			*error = QStringLiteral("The alert picture file is missing.");
		return false;
	}
	if (!cue.audioFile.isEmpty() && !QFileInfo(cue.audioFile).isFile()) {
		if (error)
			*error = QStringLiteral("The alert sound file is missing.");
		return false;
	}
	stop();

	obs_source_t *video = obs_sceneitem_get_source(items.video);
	obs_source_t *audio = obs_sceneitem_get_source(items.audio);
	obs_source_t *caption = obs_sceneitem_get_source(items.caption);

	setMediaFile(video, cue.videoFile);
	m_hasAudioFile = !cue.audioFile.isEmpty();
	if (m_hasAudioFile)
		setMediaFile(audio, cue.audioFile);
	else
		clearMediaFile(audio);
	if (!m_private)
		applyMixerVisibility(items, !m_hasAudioFile);
	const double volume = std::clamp(cue.volume, 0.0, 1.0);
	if (m_private || !setAlertLevel(video, volume) || !setAlertLevel(audio, volume)) {
		// The private audition has no mixer fader of its own to keep.
		obs_source_set_volume(video, float(volume));
		obs_source_set_volume(audio, float(volume));
	}
	applyMute(items);

	m_hasCaption = !cue.caption.trimmed().isEmpty();
	OBSDataAutoRelease text = cue.captionSettingsJson.trimmed().isEmpty()
					  ? obs_data_create()
					  : obs_data_create_from_json(cue.captionSettingsJson.toUtf8().constData());
	if (!text)
		text = obs_data_create();
	obs_data_set_string(text, "text", m_hasCaption ? cue.caption.toUtf8().constData() : "");
	obs_data_set_bool(text, "read_from_file", false);
	obs_data_set_bool(text, "chatlog", false);
	obs_source_update(caption, text);

	applyTransform(items.video, cue.videoTransform);
	applyTransform(items.caption, cue.captionTransform);
	m_loaded = true;
	return true;
}

bool ObsAlertStage::play(QString *error)
{
	const Items items = resolve();
	if (!m_loaded || !items.ok()) {
		if (error)
			*error = QStringLiteral("No alert is loaded.");
		return false;
	}
	if (!m_private && !obs_source_active(obs_scene_get_source(items.scene))) {
		if (error)
			*error = QStringLiteral("The alert scene is not part of the program output.");
		return false;
	}
	if (!m_private && (m_playing || obs_sceneitem_visible(items.video) || obs_sceneitem_visible(items.audio))) {
		// Hiding and showing within one video frame would not re-activate the
		// clips (libobs compares the state once per frame), so a busy program
		// stage is stopped and the caller loads and plays again.
		stop();
		if (error)
			*error = QStringLiteral("The alert stage was busy; it has been stopped.");
		return false;
	}
	stop();
	m_playing = true;
	obs_sceneitem_set_visible(items.video, true);
	if (m_hasAudioFile)
		obs_sceneitem_set_visible(items.audio, true);
	if (m_hasCaption)
		obs_sceneitem_set_visible(items.caption, true);
	if (m_private) {
		// Never activated, so restart both clips by hand (same video tick).
		obs_source_media_restart(obs_sceneitem_get_source(items.video));
		if (m_hasAudioFile)
			obs_source_media_restart(obs_sceneitem_get_source(items.audio));
	}
	return true;
}

void ObsAlertStage::stop()
{
	m_playing = false;
	const Items items = resolve();
	for (obs_sceneitem_t *item : {items.video.Get(), items.audio.Get(), items.caption.Get()}) {
		if (!item)
			continue;
		obs_sceneitem_set_visible(item, false);
	}
	for (obs_sceneitem_t *item : {items.video.Get(), items.audio.Get()}) {
		obs_source_t *s = item ? obs_sceneitem_get_source(item) : nullptr;
		if (s && obs_source_media_get_state(s) == OBS_MEDIA_STATE_PLAYING)
			obs_source_media_stop(s);
	}
}

AlertPlayback ObsAlertStage::playback() const
{
	AlertPlayback p;
	p.loaded = m_loaded;
	p.playing = m_playing;
	const Items items = resolve();
	if (!items.ok())
		return p;
	obs_source_t *video = obs_sceneitem_get_source(items.video);
	obs_source_t *audio = obs_sceneitem_get_source(items.audio);
	p.video = mediaState(video);
	p.videoMs = obs_source_media_get_time(video);
	p.videoDurationMs = obs_source_media_get_duration(video);
	if (m_hasAudioFile) {
		p.audio = mediaState(audio);
		p.audioMs = obs_source_media_get_time(audio);
		p.audioDurationMs = obs_source_media_get_duration(audio);
	}
	p.onProgram = m_private ? false : obs_source_active(obs_scene_get_source(items.scene));
	return p;
}

void ObsAlertStage::setAudible(bool audible)
{
	if (!m_private)
		return;
	m_audible = audible;
	const Items items = resolve();
	if (items.ok())
		applyMute(items);
}

void ObsAlertStage::setRenderingEnabled(bool enabled)
{
	if (m_view)
		m_view->setRenderingEnabled(enabled);
}

// --- ObsEngine factories ------------------------------------------------------------

AlertStage *ObsEngine::createPrivateAlertStage(QWidget *parent, QString *error)
{
	if (!isSourceTypeAvailable(QString::fromLatin1(kMediaType))) {
		if (error)
			*error = QStringLiteral("The media player is not available in this build.");
		return nullptr;
	}
	return ObsAlertStage::createPrivate(resolveTypeId(QStringLiteral("text_gdiplus")), parent, error);
}

AlertStage *ObsEngine::bindAlertStage(const QString &sceneUuid, int64_t videoItem, int64_t audioItem,
				      int64_t captionItem, QString *error)
{
	OBSScene scene = sceneByUuid(sceneUuid);
	QPointer<ObsEngine> self(this);
	auto mixerChanged = [self]() {
		if (self)
			QTimer::singleShot(0, self, [self]() {
				if (self)
					self->rebuildAudioMeters();
			});
	};
	return ObsAlertStage::bind(scene, videoItem, audioItem, captionItem, mixerChanged, error);
}

bool ObsEngine::sourceOnProgram(const QString &sourceUuid) const
{
	OBSSource source = sourceByUuid(sourceUuid);
	return source && obs_source_active(source);
}

} // namespace spindle::engine

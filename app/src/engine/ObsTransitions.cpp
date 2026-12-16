// SPDX-License-Identifier: GPL-2.0-or-later
//
// ObsEngine contract 1.7: named transitions.
//
// The open scene collection owns its transitions, exactly like OBS Studio:
//  - "Fade" and "Cut" always exist and are never written to the file;
//  - every other transition is a named, configured instance ("Steven U Star",
//    a stinger) saved in the collection's "transitions" array as
//    {name, id, settings};
//  - "current_transition" names the one used for scene switches and
//    "transition_duration" is the duration of non-fixed transitions;
//  - a scene can override the transition for switches *to* it through its
//    private settings "transition" / "transition_duration" (the keys OBS
//    Studio uses), so an imported collection keeps its overrides.
// Entries whose type this build does not load are kept byte-for-byte and
// written back in place. Media referenced by a stinger is never copied: the
// path stays where the user put it, and a missing file is reported.
#include "engine/ObsEngine.hpp"

#include "core/Log.hpp"
#include "engine/ObsPropertiesDialog.hpp"

#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <algorithm>

namespace spindle::engine {

namespace {

QString str(const char *s)
{
	return s ? QString::fromUtf8(s) : QString();
}

const QString kFade = QStringLiteral("Fade");
const QString kCut = QStringLiteral("Cut");

bool isStinger(const QString &typeId)
{
	return typeId == QLatin1String("obs_stinger_transition");
}

// A stinger path that names a web address is never loaded automatically.
bool isRemotePath(const QString &path)
{
	const QString p = path.trimmed().toLower();
	return p.startsWith(QLatin1String("http://")) || p.startsWith(QLatin1String("https://")) ||
	       p.startsWith(QLatin1String("rtmp://")) || p.startsWith(QLatin1String("srt://")) ||
	       p.startsWith(QLatin1String("rtsp://")) || p.startsWith(QLatin1String("udp://"));
}

} // namespace

// --- lookup ----------------------------------------------------------------

ObsEngine::NamedTransition *ObsEngine::findTransition(const QString &name)
{
	for (auto &t : m_transitions)
		if (t.name == name)
			return &t;
	return nullptr;
}

const ObsEngine::NamedTransition *ObsEngine::findTransition(const QString &name) const
{
	for (const auto &t : m_transitions)
		if (t.name == name)
			return &t;
	return nullptr;
}

QString ObsEngine::uniqueTransitionName(const QString &base) const
{
	const QString b = base.trimmed().isEmpty() ? QStringLiteral("Transition") : base.trimmed();
	if (!findTransition(b))
		return b;
	for (int i = 2;; ++i) {
		const QString candidate = QStringLiteral("%1 %2").arg(b, QString::number(i));
		if (!findTransition(candidate))
			return candidate;
	}
}

obs_source_t *ObsEngine::createTransitionSource(const QString &typeId, const QString &name, obs_data_t *settings)
{
	// A stinger must not be pointed at a network address by an imported file.
	if (settings && isStinger(typeId)) {
		for (const char *key : {"path", "track_matte_path"}) {
			const QString p = str(obs_data_get_string(settings, key));
			if (isRemotePath(p)) {
				log::warn("[transition] \"%s\": remote media address not loaded", name.toUtf8().constData());
				obs_data_set_string(settings, key, "");
			}
		}
	}
	obs_source_t *source =
		obs_source_create_private(typeId.toUtf8().constData(), name.toUtf8().constData(), settings);
	if (!source)
		return nullptr;
	obs_video_info ovi;
	if (obs_get_video_info(&ovi))
		obs_transition_set_size(source, ovi.base_width, ovi.base_height);
	return source;
}

void ObsEngine::initBuiltinTransitions()
{
	if (!findTransition(kFade)) {
		NamedTransition fade;
		fade.name = kFade;
		fade.builtin = true;
		fade.source = createTransitionSource(QStringLiteral("fade_transition"), kFade, nullptr);
		m_transitions.insert(m_transitions.begin(), std::move(fade));
	}
	if (!findTransition(kCut)) {
		NamedTransition cut;
		cut.name = kCut;
		cut.builtin = true;
		cut.source = createTransitionSource(QStringLiteral("cut_transition"), kCut, nullptr);
		m_transitions.insert(m_transitions.begin() + 1, std::move(cut));
	}
	if (!m_transition) {
		if (NamedTransition *t = findTransition(m_currentTransition); t && t->source)
			setOutputTransition(t->source);
		else if (NamedTransition *f = findTransition(kFade))
			setOutputTransition(f->source);
	}
}

// Same sequence as OBSBasic::SetTransition: the new transition takes over
// whatever the old one shows (also mid-transition), then becomes the output.
void ObsEngine::setOutputTransition(obs_source_t *transition)
{
	if (!transition || m_transition.Get() == transition)
		return;
	OBSSource old = m_transition;
	if (old) {
		obs_transition_swap_begin(transition, old);
		obs_set_output_source(0, transition);
		obs_transition_swap_end(transition, old);
	} else {
		obs_set_output_source(0, transition);
	}
	m_transition = transition;
	m_transitionStopSignal.Connect(obs_source_get_signal_handler(transition), "transition_stop",
				       &ObsEngine::onTransitionStop, this);
}

// libobs thread: the panels' "on Program" notes are refreshed on the UI thread.
void ObsEngine::onTransitionStop(void *data, calldata_t *)
{
	auto *self = static_cast<ObsEngine *>(data);
	QMetaObject::invokeMethod(self, [self]() { emit self->programTransitionFinished(); }, Qt::QueuedConnection);
}

TransitionInfo ObsEngine::describeTransition(const NamedTransition &t) const
{
	TransitionInfo info;
	info.name = t.name;
	info.builtin = t.builtin;
	if (!t.source)
		return info;
	info.typeId = str(obs_source_get_id(t.source));
	info.typeName = str(obs_source_get_display_name(info.typeId.toUtf8().constData()));
	info.fixedDuration = obs_transition_fixed(t.source);
	info.configurable = obs_source_configurable(t.source);
	if (isStinger(info.typeId)) {
		OBSDataAutoRelease s = obs_source_get_settings(t.source);
		info.mediaPath = str(obs_data_get_string(s, "path"));
		info.mediaMissing = info.mediaPath.isEmpty() || !QFileInfo::exists(info.mediaPath);
		if (obs_data_get_bool(s, "track_matte_enabled")) {
			const QString matte = str(obs_data_get_string(s, "track_matte_path"));
			if (!matte.isEmpty() && !QFileInfo::exists(matte))
				info.mediaMissing = true;
		}
		info.fixedDuration = true; // its length comes from the video
	}
	return info;
}

// --- contract 1.7 ------------------------------------------------------------

QVector<TransitionInfo> ObsEngine::transitions() const
{
	QVector<TransitionInfo> out;
	out.reserve(int(m_transitions.size()) + m_opaqueTransitions.size());
	for (const auto &t : m_transitions)
		out.append(describeTransition(t));
	for (const QByteArray &raw : m_opaqueTransitions) {
		const QJsonObject o = QJsonDocument::fromJson(raw).object();
		TransitionInfo info;
		info.name = o.value(QStringLiteral("name")).toString();
		info.typeId = o.value(QStringLiteral("id")).toString();
		info.typeName = info.typeId;
		info.available = false;
		out.append(info);
	}
	return out;
}

bool ObsEngine::setCurrentTransition(const QString &name, QString *error)
{
	NamedTransition *t = findTransition(name);
	if (!t || !t->source) {
		if (error)
			*error = QStringLiteral("There is no transition named \"%1\".").arg(name);
		return false;
	}
	if (m_currentTransition == name && m_transition.Get() == t->source.Get())
		return true;
	m_currentTransition = name;
	setOutputTransition(t->source);
	log::info("[transition] current: \"%s\"", name.toUtf8().constData());
	emit transitionsChanged();
	return true;
}

void ObsEngine::setTransitionDurationMs(int ms)
{
	ms = std::clamp(ms, 50, 20000);
	if (ms == m_transitionDurationMs)
		return;
	m_transitionDurationMs = ms;
	emit transitionsChanged();
}

bool ObsEngine::addTransition(const QString &typeId, const QString &name, const QString &settingsJson,
			      QString *error)
{
	const QString clean = name.trimmed();
	if (clean.isEmpty()) {
		if (error)
			*error = QStringLiteral("Give the transition a name.");
		return false;
	}
	if (findTransition(clean)) {
		if (error)
			*error = QStringLiteral("A transition named \"%1\" already exists.").arg(clean);
		return false;
	}
	if (!transitionTypes().contains(typeId)) {
		if (error)
			*error = QStringLiteral("This transition type is not available in this build.");
		return false;
	}
	OBSDataAutoRelease settings = settingsJson.isEmpty()
					      ? obs_data_create()
					      : obs_data_create_from_json(settingsJson.toUtf8().constData());
	NamedTransition t;
	t.name = clean;
	t.source = createTransitionSource(typeId, clean, settings ? settings.Get() : nullptr);
	if (!t.source) {
		if (error)
			*error = QStringLiteral("The transition could not be created.");
		return false;
	}
	m_transitions.push_back(std::move(t));
	log::info("[transition] added \"%s\" (%s)", clean.toUtf8().constData(), typeId.toUtf8().constData());
	emit transitionsChanged();
	return true;
}

bool ObsEngine::removeTransition(const QString &name, QString *error)
{
	auto it = std::find_if(m_transitions.begin(), m_transitions.end(),
			       [&name](const NamedTransition &t) { return t.name == name; });
	if (it == m_transitions.end()) {
		// An entry of an unavailable type can be removed too.
		for (int i = 0; i < m_opaqueTransitions.size(); ++i) {
			const QJsonObject o = QJsonDocument::fromJson(m_opaqueTransitions[i]).object();
			if (o.value(QStringLiteral("name")).toString() == name) {
				m_opaqueTransitions.removeAt(i);
				emit transitionsChanged();
				return true;
			}
		}
		if (error)
			*error = QStringLiteral("There is no transition named \"%1\".").arg(name);
		return false;
	}
	if (it->builtin) {
		if (error)
			*error = QStringLiteral("Fade and Cut are built in and cannot be removed.");
		return false;
	}
	obs_source_t *dying = it->source.Get();
	if (m_currentTransition == name)
		m_currentTransition = kFade;
	if (m_transition.Get() == dying) {
		if (NamedTransition *cur = findTransition(m_currentTransition))
			setOutputTransition(cur->source);
	}
	m_transitions.erase(it);
	log::info("[transition] removed \"%s\"", name.toUtf8().constData());
	emit transitionsChanged();
	return true;
}

bool ObsEngine::renameTransition(const QString &from, const QString &to, QString *error)
{
	NamedTransition *t = findTransition(from);
	const QString clean = to.trimmed();
	if (!t) {
		if (error)
			*error = QStringLiteral("There is no transition named \"%1\".").arg(from);
		return false;
	}
	if (t->builtin) {
		if (error)
			*error = QStringLiteral("Fade and Cut are built in and cannot be renamed.");
		return false;
	}
	if (clean.isEmpty() || (clean != from && findTransition(clean))) {
		if (error)
			*error = clean.isEmpty() ? QStringLiteral("Give the transition a name.")
						 : QStringLiteral("A transition named \"%1\" already exists.").arg(clean);
		return false;
	}
	if (clean == from)
		return true;
	t->name = clean;
	obs_source_set_name(t->source, clean.toUtf8().constData());
	if (m_currentTransition == from)
		m_currentTransition = clean;
	// Keep scene overrides pointing at the renamed transition.
	for (const auto &scene : m_sceneOrder) {
		OBSDataAutoRelease priv = obs_source_get_private_settings(scene);
		if (str(obs_data_get_string(priv, "transition")) == from)
			obs_data_set_string(priv, "transition", clean.toUtf8().constData());
	}
	emit transitionsChanged();
	return true;
}

QString ObsEngine::transitionSettingsJson(const QString &name) const
{
	const NamedTransition *t = findTransition(name);
	if (!t || !t->source)
		return QString();
	OBSDataAutoRelease s = obs_source_get_settings(t->source);
	return str(obs_data_get_json(s));
}

bool ObsEngine::updateTransitionSettings(const QString &name, const QString &settingsJson, QString *error)
{
	NamedTransition *t = findTransition(name);
	if (!t || !t->source) {
		if (error)
			*error = QStringLiteral("There is no transition named \"%1\".").arg(name);
		return false;
	}
	OBSDataAutoRelease patch = obs_data_create_from_json(settingsJson.toUtf8().constData());
	if (!patch) {
		if (error)
			*error = QStringLiteral("The transition settings are not valid.");
		return false;
	}
	if (isStinger(str(obs_source_get_id(t->source)))) {
		for (const char *key : {"path", "track_matte_path"})
			if (obs_data_has_user_value(patch, key) && isRemotePath(str(obs_data_get_string(patch, key)))) {
				if (error)
					*error = QStringLiteral("Choose a video file on this PC, not a web address.");
				return false;
			}
	}
	obs_source_update(t->source, patch);
	emit transitionsChanged();
	return true;
}

bool ObsEngine::openTransitionProperties(QWidget *parent, const QString &name)
{
	NamedTransition *t = findTransition(name);
	if (!t || !t->source || !obs_source_configurable(t->source))
		return false;
	openSourceProperties(parent, t->source);
	emit transitionsChanged();
	return true;
}

QString ObsEngine::sceneTransitionOverride(const QString &sceneUuid, int *durationMs) const
{
	OBSScene scene = sceneByUuid(sceneUuid);
	if (durationMs)
		*durationMs = 0;
	if (!scene)
		return QString();
	OBSDataAutoRelease priv = obs_source_get_private_settings(obs_scene_get_source(scene));
	if (durationMs)
		*durationMs = int(obs_data_get_int(priv, "transition_duration"));
	return str(obs_data_get_string(priv, "transition"));
}

bool ObsEngine::setSceneTransitionOverride(const QString &sceneUuid, const QString &name, int durationMs)
{
	OBSScene scene = sceneByUuid(sceneUuid);
	if (!scene)
		return false;
	if (!name.isEmpty() && !findTransition(name))
		return false;
	OBSDataAutoRelease priv = obs_source_get_private_settings(obs_scene_get_source(scene));
	if (name.isEmpty()) {
		obs_data_erase(priv, "transition");
		obs_data_erase(priv, "transition_duration");
	} else {
		obs_data_set_string(priv, "transition", name.toUtf8().constData());
		obs_data_set_int(priv, "transition_duration", std::clamp(durationMs, 0, 20000));
	}
	emit transitionsChanged();
	return true;
}

// --- collection load / save --------------------------------------------------

void ObsEngine::releaseCustomTransitions()
{
	if (m_transition)
		obs_transition_force_stop(m_transition);
	NamedTransition *fade = findTransition(kFade);
	if (fade && fade->source) {
		if (m_transition)
			obs_transition_set(m_transition, nullptr);
		setOutputTransition(fade->source);
		obs_transition_set(fade->source, nullptr);
	}
	m_transitions.erase(std::remove_if(m_transitions.begin(), m_transitions.end(),
					   [](const NamedTransition &t) { return !t.builtin; }),
			    m_transitions.end());
	m_opaqueTransitions.clear();
	m_currentTransition = kFade;
}

void ObsEngine::loadTransitions(obs_data_t *collection)
{
	releaseCustomTransitions();
	QSet<QString> registered;
	for (const QString &id : transitionTypes())
		registered.insert(id);
	// Plugin transitions that are loaded but not in Spindle's list still load.
	const char *tid = nullptr;
	for (size_t i = 0; obs_enum_transition_types(i, &tid); i++)
		registered.insert(str(tid));

	OBSDataArrayAutoRelease list = obs_data_get_array(collection, "transitions");
	const size_t count = list ? obs_data_array_count(list) : 0;
	for (size_t i = 0; i < count; i++) {
		OBSDataAutoRelease item = obs_data_array_item(list, i);
		const QString name = str(obs_data_get_string(item, "name"));
		const QString id = str(obs_data_get_string(item, "id"));
		if (name.isEmpty() || id.isEmpty())
			continue;
		if (!registered.contains(id)) {
			m_opaqueTransitions.append(QByteArray(obs_data_get_json(item)));
			log::warn("[transition] \"%s\": type %s is not available; kept unchanged",
				  name.toUtf8().constData(), id.toUtf8().constData());
			continue;
		}
		OBSDataAutoRelease settings = obs_data_get_obj(item, "settings");
		NamedTransition t;
		t.name = uniqueTransitionName(name);
		t.source = createTransitionSource(id, t.name, settings);
		if (!t.source)
			continue;
		if (t.name != name)
			log::warn("[transition] \"%s\" renamed to \"%s\" (name taken)", name.toUtf8().constData(),
				  t.name.toUtf8().constData());
		m_transitions.push_back(std::move(t));
	}

	const int duration = int(obs_data_get_int(collection, "transition_duration"));
	if (duration > 0)
		m_transitionDurationMs = std::clamp(duration, 50, 20000);

	QString current = str(obs_data_get_string(collection, "current_transition"));
	// Collections written by Spindle Studio before contract 1.7 stored the
	// profile transition as "Fade"/"Cut". If the profile used anything else
	// (a stinger set in Settings), keep it as a named transition.
	OBSDataAutoRelease meta = obs_data_get_obj(collection, "spindle");
	const QString contract = meta ? str(obs_data_get_string(meta, "contract")) : QString();
	const QStringList parts = contract.split(QLatin1Char('.'));
	const bool legacySpindle = meta && parts.size() >= 2 && parts[0].toInt() == 1 && parts[1].toInt() < 7;
	if (legacySpindle) {
		const QString type = m_transitionConfig.type;
		if (type == QLatin1String("cut_transition")) {
			current = kCut;
		} else if (!type.isEmpty() && type != QLatin1String("fade_transition") && registered.contains(type)) {
			OBSDataAutoRelease s = m_transitionConfig.settingsJson.isEmpty()
						       ? obs_data_create()
						       : obs_data_create_from_json(
								 m_transitionConfig.settingsJson.toUtf8().constData());
			NamedTransition t;
			t.name = uniqueTransitionName(str(obs_source_get_display_name(type.toUtf8().constData())));
			t.source = createTransitionSource(type, t.name, s);
			if (t.source) {
				current = t.name;
				m_transitions.push_back(std::move(t));
			}
		}
		if (m_transitionConfig.durationMs > 0)
			m_transitionDurationMs = std::clamp(m_transitionConfig.durationMs, 50, 20000);
	}
	if (current.isEmpty() || !findTransition(current))
		current = kFade;
	m_currentTransition = current;
	if (NamedTransition *t = findTransition(current))
		setOutputTransition(t->source);
	log::info("[transition] %d transition(s) loaded, current \"%s\"", int(m_transitions.size()),
		  current.toUtf8().constData());
	emit transitionsChanged();
}

void ObsEngine::saveTransitions(obs_data_t *save) const
{
	OBSDataArrayAutoRelease list = obs_data_array_create();
	for (const auto &t : m_transitions) {
		if (t.builtin || !t.source)
			continue;
		OBSDataAutoRelease entry = obs_data_create();
		OBSDataAutoRelease settings = obs_source_get_settings(t.source);
		obs_data_set_string(entry, "name", t.name.toUtf8().constData());
		obs_data_set_string(entry, "id", obs_source_get_id(t.source));
		obs_data_set_obj(entry, "settings", settings);
		obs_data_array_push_back(list, entry);
	}
	for (const QByteArray &raw : m_opaqueTransitions) {
		OBSDataAutoRelease entry = obs_data_create_from_json(raw.constData());
		if (entry)
			obs_data_array_push_back(list, entry);
	}
	obs_data_set_array(save, "transitions", list);
	obs_data_set_string(save, "current_transition", m_currentTransition.toUtf8().constData());
	obs_data_set_int(save, "transition_duration", m_transitionDurationMs);
}

} // namespace spindle::engine

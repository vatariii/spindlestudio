// SPDX-License-Identifier: GPL-2.0-or-later
//
// ObsEngine contract 1.4: source filters, source settings updates and shared
// source references. Filters are the upstream obs-filters / nv-filters
// implementations; Spindle Studio only lists, orders and edits them.
#include "engine/ObsEngine.hpp"

#include "core/Log.hpp"
#include "engine/ObsPropertiesDialog.hpp"
#include "engine/ObsBrowserEvents.hpp"

#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <vector>

namespace spindle::engine {

bool isManagedFilter(obs_source_t *filter)
{
	if (!filter)
		return false;
	OBSDataAutoRelease priv = obs_source_get_private_settings(filter);
	return obs_data_get_bool(priv, kManagedFilterKey);
}

void keepManagedFiltersLast(obs_source_t *source)
{
	std::vector<OBSSource> managed;
	obs_source_enum_filters(
		source,
		[](obs_source_t *, obs_source_t *filter, void *param) {
			if (isManagedFilter(filter))
				static_cast<std::vector<OBSSource> *>(param)->emplace_back(filter);
		},
		&managed);
	for (const OBSSource &f : managed)
		obs_source_filter_set_order(source, f, OBS_ORDER_MOVE_BOTTOM);
}

namespace {

QString str(const char *s)
{
	return s ? QString::fromUtf8(s) : QString();
}

// Audio filters offered in the mixer, in the order a voice chain is usually
// built. Unversioned ids; the newest registered version is created.
const char *const kAudioFilterOrder[] = {
	"noise_suppress_filter", "nvidia_audiofx_filter", "noise_gate_filter", "expander_filter",
	"upward_compressor_filter", "basic_eq_filter",    "compressor_filter", "limiter_filter",
	"gain_filter",
};

const char *const kTransitionOrder[] = {
	"fade_transition",  "cut_transition",           "swipe_transition", "slide_transition",
	"fade_to_color_transition", "wipe_transition", "obs_stinger_transition",
};

// libobs registers versioned filter ids as "<id>_v<N>".
QString unversioned(const QString &id)
{
	static const QRegularExpression v(QStringLiteral("_v\\d+$"));
	QString out = id;
	return out.remove(v);
}

obs_source_t *findFilter(obs_source_t *source, const QString &name)
{
	return obs_source_get_filter_by_name(source, name.toUtf8().constData());
}

} // namespace

bool ObsEngine::updateSourceSettings(const QString &sourceUuid, const QString &settingsJson, QString *error)
{
	OBSSource source = sourceByUuid(sourceUuid);
	if (!source) {
		if (error)
			*error = QStringLiteral("Source not found.");
		return false;
	}
	OBSDataAutoRelease patch = obs_data_create_from_json(settingsJson.toUtf8().constData());
	if (!patch) {
		if (error)
			*error = QStringLiteral("The settings are not valid JSON.");
		return false;
	}
	browser::clampBeforeUpdate(source, patch);
	obs_source_update(source, patch);
	emit sceneItemsChanged(currentSceneUuid());
	return true;
}

bool ObsEngine::openSourcePropertiesByUuid(QWidget *parent, const QString &sourceUuid, std::function<void()> onClosed)
{
	OBSSource source = sourceByUuid(sourceUuid);
	if (!source || !obs_source_configurable(source))
		return false;
	openSourceProperties(parent, source, std::move(onClosed));
	return true;
}

int64_t ObsEngine::addExistingSource(const QString &sceneUuid, const QString &sourceUuid, QString *error)
{
	OBSScene scene = sceneByUuid(sceneUuid);
	OBSSource source = sourceByUuid(sourceUuid);
	if (!scene || !source) {
		if (error)
			*error = scene ? QStringLiteral("Source not found.") : QStringLiteral("Scene not found.");
		return 0;
	}
	if (obs_source_is_scene(source)) {
		return addExistingScene(sceneUuid, sourceUuid, error);
	}
	obs_sceneitem_t *item = obs_scene_add(scene, source);
	if (!item) {
		if (error)
			*error = QStringLiteral("The source could not be added to the scene.");
		return 0;
	}
	return obs_sceneitem_get_id(item);
}

QVector<SceneItemInfo> ObsEngine::allSources() const
{
	QVector<SceneItemInfo> out;
	obs_enum_sources(
		[](void *param, obs_source_t *source) {
			auto *list = static_cast<QVector<SceneItemInfo> *>(param);
			if (obs_source_get_type(source) != OBS_SOURCE_TYPE_INPUT)
				return true;
			SceneItemInfo info;
			info.sourceUuid = str(obs_source_get_uuid(source));
			info.name = str(obs_source_get_name(source));
			const char *unv = obs_source_get_unversioned_id(source);
			info.typeId = str(unv ? unv : obs_source_get_id(source));
			const char *display = obs_source_get_display_name(obs_source_get_id(source));
			info.typeName = str(display);
			info.unavailableType = display == nullptr;
			const uint32_t flags = obs_source_get_output_flags(source);
			info.hasVideo = flags & OBS_SOURCE_VIDEO;
			info.hasAudio = flags & OBS_SOURCE_AUDIO;
			list->append(info);
			return true;
		},
		&out);
	std::sort(out.begin(), out.end(),
		  [](const SceneItemInfo &a, const SceneItemInfo &b) { return a.name.localeAwareCompare(b.name) < 0; });
	return out;
}

QVector<FilterTypeInfo> ObsEngine::filterTypes(bool audio) const
{
	// Newest non-obsolete version of each registered filter.
	QHash<QString, QString> newest;
	const char *id = nullptr;
	for (size_t i = 0; obs_enum_filter_types(i, &id); i++) {
		const uint32_t flags = obs_get_source_output_flags(id);
		if (flags & (OBS_SOURCE_DEPRECATED | OBS_SOURCE_CAP_OBSOLETE))
			continue;
		const QString full = str(id);
		const QString base = unversioned(full);
		const QString prev = newest.value(base);
		if (prev.isEmpty() || full.size() > prev.size() || full > prev)
			newest.insert(base, full);
	}
	QVector<FilterTypeInfo> out;
	auto make = [](const QString &full) {
		FilterTypeInfo info;
		info.id = full;
		const QByteArray b = full.toUtf8();
		info.displayName = str(obs_source_get_display_name(b.constData()));
		const uint32_t flags = obs_get_source_output_flags(b.constData());
		info.audio = flags & OBS_SOURCE_AUDIO;
		info.video = flags & OBS_SOURCE_VIDEO;
		return info;
	};
	QSet<QString> listed;
	if (audio) {
		for (const char *base : kAudioFilterOrder) {
			const QString full = newest.value(QLatin1String(base));
			if (full.isEmpty())
				continue;
			out.append(make(full));
			listed.insert(QLatin1String(base));
		}
	}
	QStringList rest = newest.keys();
	rest.sort();
	for (const QString &base : rest) {
		if (listed.contains(base))
			continue;
		const FilterTypeInfo info = make(newest.value(base));
		if (info.displayName.isEmpty())
			continue;
		if (audio ? info.audio : info.video)
			out.append(info);
	}
	return out;
}

QVector<FilterInfo> ObsEngine::filters(const QString &sourceUuid) const
{
	QVector<FilterInfo> out;
	OBSSource source = sourceByUuid(sourceUuid);
	if (!source)
		return out;
	obs_source_enum_filters(
		source,
		[](obs_source_t *, obs_source_t *filter, void *param) {
			if (isManagedFilter(filter))
				return;
			auto *list = static_cast<QVector<FilterInfo> *>(param);
			FilterInfo info;
			info.name = str(obs_source_get_name(filter));
			const char *unv = obs_source_get_unversioned_id(filter);
			info.typeId = str(unv ? unv : obs_source_get_id(filter));
			info.typeName = str(obs_source_get_display_name(obs_source_get_id(filter)));
			info.enabled = obs_source_enabled(filter);
			info.configurable = obs_source_configurable(filter);
			list->append(info);
		},
		&out);
	// Opaque (unavailable) filters of this source are kept by the collection
	// preservation layer; list them so the UI can report them.
	for (const auto &f : m_opaqueFilters) {
		if (f.ownerUuid != sourceUuid)
			continue;
		FilterInfo info;
		info.name = f.name;
		info.typeId = f.typeId;
		info.enabled = false;
		info.configurable = false;
		out.append(info);
	}
	return out;
}

bool ObsEngine::addFilter(const QString &sourceUuid, const QString &typeId, const QString &name,
			  const QString &settingsJson, QString *error)
{
	OBSSource source = sourceByUuid(sourceUuid);
	if (!source) {
		if (error)
			*error = QStringLiteral("Source not found.");
		return false;
	}
	const QByteArray id = typeId.toUtf8();
	if (!obs_source_get_display_name(id.constData())) {
		if (error)
			*error = QStringLiteral("The filter type “%1” is not available in this build.").arg(typeId);
		return false;
	}
	QString unique = name.trimmed().isEmpty() ? str(obs_source_get_display_name(id.constData())) : name.trimmed();
	const QString base = unique;
	auto taken = [&source](const QString &n) {
		OBSSourceAutoRelease existing = findFilter(source, n);
		return existing.Get() != nullptr;
	};
	for (int n = 2; taken(unique) && n < 1000; n++)
		unique = QStringLiteral("%1 %2").arg(base, QString::number(n));
	OBSDataAutoRelease settings = settingsJson.isEmpty() ? obs_data_create()
							     : obs_data_create_from_json(settingsJson.toUtf8().constData());
	OBSSourceAutoRelease filter =
		obs_source_create(id.constData(), unique.toUtf8().constData(), settings ? settings.Get() : nullptr, nullptr);
	if (!filter) {
		if (error)
			*error = QStringLiteral("The filter could not be created.");
		return false;
	}
	obs_source_filter_add(source, filter);
	log::info("[filters] added %s to source", id.constData());
	emit filtersChanged(sourceUuid);
	return true;
}

bool ObsEngine::removeFilter(const QString &sourceUuid, const QString &filterName)
{
	OBSSource source = sourceByUuid(sourceUuid);
	if (!source)
		return false;
	OBSSourceAutoRelease filter = findFilter(source, filterName);
	if (!filter)
		return false;
	obs_source_filter_remove(source, filter);
	emit filtersChanged(sourceUuid);
	return true;
}

bool ObsEngine::moveFilter(const QString &sourceUuid, const QString &filterName, int delta)
{
	OBSSource source = sourceByUuid(sourceUuid);
	if (!source || delta == 0)
		return false;
	OBSSourceAutoRelease filter = findFilter(source, filterName);
	if (!filter)
		return false;
	obs_source_filter_set_order(source, filter, delta < 0 ? OBS_ORDER_MOVE_UP : OBS_ORDER_MOVE_DOWN);
	// A filter Studio manages stays last, so moving the last listed filter down
	// changes nothing that can be seen.
	keepManagedFiltersLast(source);
	emit filtersChanged(sourceUuid);
	return true;
}

bool ObsEngine::setFilterEnabled(const QString &sourceUuid, const QString &filterName, bool enabled)
{
	OBSSource source = sourceByUuid(sourceUuid);
	if (!source)
		return false;
	OBSSourceAutoRelease filter = findFilter(source, filterName);
	if (!filter)
		return false;
	obs_source_set_enabled(filter, enabled);
	emit filtersChanged(sourceUuid);
	return true;
}

bool ObsEngine::openFilterProperties(QWidget *parent, const QString &sourceUuid, const QString &filterName)
{
	OBSSource source = sourceByUuid(sourceUuid);
	if (!source)
		return false;
	OBSSourceAutoRelease filter = findFilter(source, filterName);
	if (!filter || !obs_source_configurable(filter))
		return false;
	openSourceProperties(parent, filter);
	return true;
}

QVector<QString> ObsEngine::transitionTypes() const
{
	QSet<QString> registered;
	const char *id = nullptr;
	for (size_t i = 0; obs_enum_transition_types(i, &id); i++)
		registered.insert(str(id));
	QVector<QString> out;
	for (const char *t : kTransitionOrder)
		if (registered.contains(QLatin1String(t)))
			out.append(QLatin1String(t));
	return out;
}

} // namespace spindle::engine

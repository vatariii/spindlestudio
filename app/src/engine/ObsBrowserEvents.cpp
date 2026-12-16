// SPDX-License-Identifier: GPL-2.0-or-later
#include "engine/ObsBrowserEvents.hpp"

#include "core/Log.hpp"
#include "engine/ObsAudition.hpp"
#include "engine/ObsEngine.hpp"

#include <obs.hpp>

#include <QJsonDocument>
#include <QJsonParseError>
#include <QRegularExpression>

#include <cstring>

namespace spindle::engine {

namespace browser {

bool isBrowserSource(obs_source_t *source)
{
	const char *id = source ? obs_source_get_unversioned_id(source) : nullptr;
	return id && std::strcmp(id, "browser_source") == 0;
}

bool clampControlLevel(obs_data_t *settings, const char *sourceName)
{
	if (!settings || !obs_data_has_user_value(settings, "webpage_control_level"))
		return false;
	const long long level = obs_data_get_int(settings, "webpage_control_level");
	if (level <= 1)
		return false;
	obs_data_set_int(settings, "spindle_original_webpage_control_level", level);
	obs_data_set_int(settings, "webpage_control_level", 1);
	log::warn("[browser] \"%s\": page control level %lld reduced to 1 (read status only)", sourceName ? sourceName : "",
		  level);
	return true;
}

bool clampBeforeUpdate(obs_source_t *source, obs_data_t *settings)
{
	return isBrowserSource(source) && clampControlLevel(settings, obs_source_get_name(source));
}

bool isValidEventName(const QString &eventName)
{
	static const QRegularExpression re(QStringLiteral("^[a-z][a-z0-9-]{0,31}$"));
	return re.match(eventName).hasMatch();
}

bool isValidEventJson(const QString &jsonObject)
{
	const QByteArray utf8 = jsonObject.toUtf8();
	if (utf8.isEmpty() || utf8.size() > kMaxEventJsonBytes)
		return false;
	QJsonParseError error{};
	const QJsonDocument doc = QJsonDocument::fromJson(utf8, &error);
	return error.error == QJsonParseError::NoError && doc.isObject();
}

bool dispatch(obs_source_t *source, const QString &eventName, const QString &jsonObject)
{
	if (!isBrowserSource(source) || !isValidEventName(eventName) || !isValidEventJson(jsonObject))
		return false;
	proc_handler_t *ph = obs_source_get_proc_handler(source);
	if (!ph)
		return false;
	const QByteArray name = eventName.toUtf8();
	const QByteArray json = jsonObject.toUtf8();
	calldata_t cd;
	calldata_init(&cd);
	calldata_set_string(&cd, "eventName", name.constData());
	calldata_set_string(&cd, "jsonString", json.constData());
	const bool ok = proc_handler_call(ph, "javascript_event", &cd);
	calldata_free(&cd);
	return ok;
}

bool reload(obs_source_t *source)
{
	if (!isBrowserSource(source))
		return false;
	obs_properties_t *props = obs_source_properties(source);
	if (!props)
		return false;
	bool ok = false;
	if (obs_property_t *p = obs_properties_get(props, "refreshnocache")) {
		obs_property_button_clicked(p, source);
		ok = true;
	}
	obs_properties_destroy(props);
	return ok;
}

} // namespace browser

bool ObsEngine::dispatchBrowserEvent(const QString &sourceUuid, const QString &eventName, const QString &jsonObject)
{
	if (sourceUuid.isEmpty())
		return false;
	OBSSourceAutoRelease source = obs_get_source_by_uuid(sourceUuid.toUtf8().constData());
	return browser::dispatch(source, eventName, jsonObject);
}

bool ObsEngine::reloadBrowserSource(const QString &sourceUuid)
{
	if (sourceUuid.isEmpty())
		return false;
	OBSSourceAutoRelease source = obs_get_source_by_uuid(sourceUuid.toUtf8().constData());
	return browser::reload(source);
}

bool ObsAudition::dispatchBrowserEvent(const QString &eventName, const QString &jsonObject)
{
	return browser::dispatch(m_source, eventName, jsonObject);
}

bool ObsAudition::reloadBrowserPage()
{
	return browser::reload(m_source);
}

} // namespace spindle::engine

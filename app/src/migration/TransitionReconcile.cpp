// SPDX-License-Identifier: GPL-2.0-or-later
#include "migration/TransitionReconcile.hpp"

#include "engine/BroadcastEngine.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUrl>

#include <algorithm>

namespace spindle::migration {

namespace {
// The same ceiling the collection import uses; real collections are far smaller.
constexpr qint64 kMaxObsFileBytes = 64ll * 1024 * 1024;
} // namespace

using namespace engine;

namespace {

bool isPathKey(const QString &key)
{
	return key == QLatin1String("path") || key == QLatin1String("track_matte_path");
}

bool isRemote(const QString &value)
{
	const QString scheme = QUrl(value.trimmed()).scheme().toLower();
	return scheme == QLatin1String("http") || scheme == QLatin1String("https") || scheme == QLatin1String("rtmp") ||
	       scheme == QLatin1String("rtmps") || scheme == QLatin1String("srt") || scheme == QLatin1String("rtsp") ||
	       scheme == QLatin1String("udp");
}

bool sameValue(const QString &key, const QJsonValue &a, const QJsonValue &b)
{
	if (isPathKey(key) && a.isString() && b.isString())
		return QDir::cleanPath(QDir::fromNativeSeparators(a.toString()))
			       .compare(QDir::cleanPath(QDir::fromNativeSeparators(b.toString())), Qt::CaseInsensitive) == 0;
	if (a.isDouble() && b.isDouble())
		return qFuzzyCompare(1.0 + a.toDouble(), 1.0 + b.toDouble());
	return a == b;
}

// Keys OBS has that Studio lacks or holds differently. Keys only Studio has
// are left alone: they are Studio's own additions or defaults.
QStringList differingKeys(const QJsonObject &obs, const QJsonObject &studio)
{
	QStringList out;
	for (auto it = obs.begin(); it != obs.end(); ++it)
		if (!studio.contains(it.key()) || !sameValue(it.key(), it.value(), studio.value(it.key())))
			out.append(it.key());
	return out;
}

QString compact(const QJsonObject &o)
{
	return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

QString quoted(const QString &s)
{
	return QStringLiteral("“%1”").arg(s);
}

} // namespace

QString TransitionPlan::toText() const
{
	QStringList lines;
	for (const TransitionChange &c : changes)
		lines.append(QStringLiteral("• ") + c.summary);
	for (const QString &n : notes)
		lines.append(QStringLiteral("◦ ") + n);
	return lines.join(QLatin1Char('\n'));
}

TransitionState captureTransitionState(const BroadcastEngine *engine)
{
	TransitionState st;
	st.transitions = engine->transitions();
	for (const TransitionInfo &t : st.transitions)
		if (t.available)
			st.settingsJson.insert(t.name, engine->transitionSettingsJson(t.name));
	st.current = engine->currentTransition();
	st.durationMs = engine->transitionDurationMs();
	st.scenes = engine->scenes();
	for (const SceneInfo &s : st.scenes) {
		int ms = 0;
		const QString name = engine->sceneTransitionOverride(s.uuid, &ms);
		if (!name.isEmpty())
			st.overrides.insert(s.uuid, {name, ms});
	}
	for (const QString &id : engine->registeredTypeIds())
		st.availableTypes.insert(id);
	return st;
}

TransitionPlan planTransitionReconcile(const QJsonObject &obs, const TransitionState &studio)
{
	TransitionPlan plan;
	QHash<QString, const TransitionInfo *> studioByName;
	for (const TransitionInfo &t : studio.transitions)
		studioByName.insert(t.name, &t);

	// Names that will exist once the plan is applied (for current/overrides).
	QSet<QString> usable;
	for (const TransitionInfo &t : studio.transitions)
		if (t.available)
			usable.insert(t.name);

	const QJsonArray list = obs.value(QStringLiteral("transitions")).toArray();
	for (const QJsonValue &v : list) {
		const QJsonObject t = v.toObject();
		const QString name = t.value(QStringLiteral("name")).toString().trimmed();
		const QString id = t.value(QStringLiteral("id")).toString();
		const QJsonObject settings = t.value(QStringLiteral("settings")).toObject();
		if (name.isEmpty() || id.isEmpty())
			continue;
		if (!studio.availableTypes.contains(id)) {
			plan.notes.append(QStringLiteral("%1 uses a transition type Spindle Studio cannot load (%2). It is "
							 "not brought over.")
						  .arg(quoted(name), id));
			continue;
		}
		bool remote = false;
		for (const QString &key : {QStringLiteral("path"), QStringLiteral("track_matte_path")})
			if (isRemote(settings.value(key).toString()))
				remote = true;
		if (remote) {
			plan.notes.append(QStringLiteral("%1 plays media from a network address. Studio only plays local "
							 "stinger files, so it is not brought over.")
						  .arg(quoted(name)));
			continue;
		}
		const QString mediaPath = settings.value(QStringLiteral("path")).toString();
		const bool mediaMissing = id == QLatin1String("obs_stinger_transition") &&
					  (mediaPath.isEmpty() || !QFileInfo::exists(mediaPath));
		const TransitionInfo *mine = studioByName.value(name, nullptr);
		if (!mine) {
			TransitionChange c;
			c.kind = TransitionChange::Kind::Add;
			c.name = name;
			c.typeId = id;
			c.settingsJson = compact(settings);
			c.summary = QStringLiteral("Add %1 (%2)").arg(quoted(name), id == QLatin1String("obs_stinger_transition")
										 ? QStringLiteral("stinger")
										 : id);
			plan.changes.append(c);
			usable.insert(name);
		} else if (!mine->available) {
			plan.notes.append(QStringLiteral("%1 is kept in the collection but its type is not loaded. Left as is.")
						  .arg(quoted(name)));
			continue;
		} else if (mine->typeId != id) {
			plan.notes.append(QStringLiteral("%1 is a different kind of transition in Studio (%2, OBS has %3). "
							 "Rename one of them to bring it over.")
						  .arg(quoted(name), mine->typeId, id));
			continue;
		} else {
			const QJsonObject current =
				QJsonDocument::fromJson(studio.settingsJson.value(name).toUtf8()).object();
			const QStringList keys = differingKeys(settings, current);
			if (!keys.isEmpty()) {
				TransitionChange c;
				c.kind = TransitionChange::Kind::UpdateSettings;
				c.name = name;
				c.typeId = id;
				QJsonObject only;
				for (const QString &k : keys)
					only.insert(k, settings.value(k));
				c.settingsJson = compact(only);
				c.summary = QStringLiteral("Update %1: %2").arg(quoted(name), keys.join(QStringLiteral(", ")));
				plan.changes.append(c);
			}
		}
		if (mediaMissing)
			plan.notes.append(QStringLiteral("The media file of %1 is not on this computer. Switches with it "
							 "fall back to a cut until you relink it.")
						  .arg(quoted(name)));
	}

	if (obs.contains(QStringLiteral("transition_duration"))) {
		const int ms = obs.value(QStringLiteral("transition_duration")).toInt();
		if (ms >= 50 && ms <= 20000 && ms != studio.durationMs) {
			TransitionChange c;
			c.kind = TransitionChange::Kind::SetDuration;
			c.durationMs = ms;
			c.summary = QStringLiteral("Transition duration %1 ms (now %2 ms)").arg(ms).arg(studio.durationMs);
			plan.changes.append(c);
		}
	}

	const QString obsCurrent = obs.value(QStringLiteral("current_transition")).toString();
	if (!obsCurrent.isEmpty() && obsCurrent != studio.current) {
		if (usable.contains(obsCurrent)) {
			TransitionChange c;
			c.kind = TransitionChange::Kind::SetCurrent;
			c.name = obsCurrent;
			c.summary = QStringLiteral("Use %1 for scene switches (now %2)").arg(quoted(obsCurrent), quoted(studio.current));
			plan.changes.append(c);
		} else {
			plan.notes.append(QStringLiteral("OBS switches scenes with %1, which is not available here.")
						  .arg(quoted(obsCurrent)));
		}
	}

	// Per-scene overrides live in each scene's private settings.
	QHash<QString, QString> studioScenes; // name -> uuid
	for (const SceneInfo &s : studio.scenes)
		studioScenes.insert(s.name, s.uuid);
	for (const QJsonValue &v : obs.value(QStringLiteral("sources")).toArray()) {
		const QJsonObject src = v.toObject();
		if (src.value(QStringLiteral("id")).toString() != QLatin1String("scene"))
			continue;
		const QString sceneName = src.value(QStringLiteral("name")).toString();
		const QJsonObject priv = src.value(QStringLiteral("private_settings")).toObject();
		const QString over = priv.value(QStringLiteral("transition")).toString();
		const int ms = priv.value(QStringLiteral("transition_duration")).toInt();
		const QString uuid = studioScenes.value(sceneName);
		if (uuid.isEmpty()) {
			if (!over.isEmpty())
				plan.notes.append(QStringLiteral("OBS scene %1 has a transition override, but Studio has no "
								 "scene by that name.")
							  .arg(quoted(sceneName)));
			continue;
		}
		const auto mine = studio.overrides.value(uuid);
		if (over.isEmpty()) {
			if (!mine.first.isEmpty())
				plan.notes.append(QStringLiteral("Scene %1 has a Studio-only override (%2). Left as is.")
							  .arg(quoted(sceneName), quoted(mine.first)));
			continue;
		}
		if (mine.first == over && mine.second == ms)
			continue;
		if (!usable.contains(over)) {
			plan.notes.append(QStringLiteral("Scene %1 overrides with %2, which is not available here.")
						  .arg(quoted(sceneName), quoted(over)));
			continue;
		}
		TransitionChange c;
		c.kind = TransitionChange::Kind::SetSceneOverride;
		c.name = over;
		c.sceneName = sceneName;
		c.sceneUuid = uuid;
		c.durationMs = ms;
		c.summary = ms > 0 ? QStringLiteral("Scene %1 switches in with %2 (%3 ms)").arg(quoted(sceneName), quoted(over)).arg(ms)
				   : QStringLiteral("Scene %1 switches in with %2").arg(quoted(sceneName), quoted(over));
		plan.changes.append(c);
	}
	return plan;
}

TransitionPlan planTransitionReconcileFromFile(const QString &file, const BroadcastEngine *engine, QString *error)
{
	TransitionPlan plan;
	QFile f(file);
	if (!f.open(QIODevice::ReadOnly)) {
		if (error)
			*error = QStringLiteral("Could not read %1.").arg(QFileInfo(file).fileName());
		return plan;
	}
	if (f.size() > kMaxObsFileBytes) {
		if (error)
			*error = QStringLiteral("%1 is too large to be a scene collection.").arg(QFileInfo(file).fileName());
		return plan;
	}
	QJsonParseError pe{};
	const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
	f.close();
	if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
		if (error)
			*error = QStringLiteral("%1 is not a scene collection.").arg(QFileInfo(file).fileName());
		return plan;
	}
	plan = planTransitionReconcile(doc.object(), captureTransitionState(engine));
	plan.sourceLabel = QFileInfo(file).fileName();
	return plan;
}

bool applyTransitionPlan(const TransitionPlan &plan, BroadcastEngine *engine, QStringList *applied, QString *error)
{
	// Order: transitions first, then duration, current and overrides, which
	// may refer to the transitions just added.
	auto rank = [](TransitionChange::Kind k) {
		switch (k) {
		case TransitionChange::Kind::Add:
			return 0;
		case TransitionChange::Kind::UpdateSettings:
			return 1;
		case TransitionChange::Kind::SetDuration:
			return 2;
		case TransitionChange::Kind::SetCurrent:
			return 3;
		case TransitionChange::Kind::SetSceneOverride:
			return 4;
		}
		return 5;
	};
	QVector<TransitionChange> ordered = plan.changes;
	std::stable_sort(ordered.begin(), ordered.end(),
			 [&](const TransitionChange &a, const TransitionChange &b) { return rank(a.kind) < rank(b.kind); });
	for (const TransitionChange &c : ordered) {
		QString err;
		bool ok = true;
		switch (c.kind) {
		case TransitionChange::Kind::Add:
			ok = engine->addTransition(c.typeId, c.name, c.settingsJson, &err);
			break;
		case TransitionChange::Kind::UpdateSettings:
			ok = engine->updateTransitionSettings(c.name, c.settingsJson, &err);
			break;
		case TransitionChange::Kind::SetDuration:
			engine->setTransitionDurationMs(c.durationMs);
			break;
		case TransitionChange::Kind::SetCurrent:
			ok = engine->setCurrentTransition(c.name, &err);
			break;
		case TransitionChange::Kind::SetSceneOverride:
			ok = engine->setSceneTransitionOverride(c.sceneUuid, c.name, c.durationMs);
			if (!ok)
				err = QStringLiteral("Could not set the override of scene %1.").arg(quoted(c.sceneName));
			break;
		}
		if (!ok) {
			if (error)
				*error = err;
			return false;
		}
		if (applied)
			applied->append(c.summary);
	}
	return true;
}

} // namespace spindle::migration

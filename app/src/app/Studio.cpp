// SPDX-License-Identifier: GPL-2.0-or-later
#include "app/Studio.hpp"

#include "core/Log.hpp"
#include "core/Paths.hpp"
#include "core/SecretStore.hpp"
#include "core/TestMedia.hpp"
#include "migration/ObsImport.hpp"
#include "migration/TransitionReconcile.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

namespace spindle {

using namespace engine;

namespace {
QString json(const QJsonObject &o)
{
	return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}
} // namespace

Studio::Studio(BroadcastEngine *engine, AppSettings *settings, QObject *parent)
	: QObject(parent),
	  m_engine(engine),
	  m_settings(settings)
{
	m_saveTimer.setSingleShot(true);
	m_saveTimer.setInterval(1500);
	connect(&m_saveTimer, &QTimer::timeout, this, [this]() { saveCollectionNow(); });

	auto dirty = [this]() { markDirty(); };
	connect(engine, &BroadcastEngine::scenesChanged, this, dirty);
	connect(engine, &BroadcastEngine::currentSceneChanged, this, dirty);
	connect(engine, &BroadcastEngine::previewSceneChanged, this, dirty); // saved as current_scene
	connect(engine, &BroadcastEngine::sceneItemsChanged, this, dirty);
	connect(engine, &BroadcastEngine::itemTransformChanged, this, dirty);
	connect(engine, &BroadcastEngine::audioStateChanged, this, dirty);
	connect(engine, &BroadcastEngine::audioChannelsChanged, this, dirty);
	connect(engine, &BroadcastEngine::transitionsChanged, this, dirty);

	connect(engine, &BroadcastEngine::recordingStatusChanged, this, [this](const OutputStatus &s) {
		if (s.phase == OutputPhase::Inactive && !s.path.isEmpty()) {
			m_lastRecording = s.path;
			emit notify(QStringLiteral("info"),
				    QStringLiteral("Recording saved: %1").arg(paths::forDisplay(s.path)));
		} else if (s.phase == OutputPhase::Failed) {
			emit notify(QStringLiteral("error"), s.lastError);
		}
	});

	connect(engine, &BroadcastEngine::streamingStatusChanged, this, [this](const StreamStatus &s) {
		switch (s.phase) {
		case StreamPhase::Live:
			// Replaces any earlier stream error still on screen.
			if (s.reconnectAttempts > 0)
				emit notify(QStringLiteral("info"), QStringLiteral("Stream reconnected."));
			else
				emit notify(QStringLiteral("info"),
					    s.loopbackTest ? QStringLiteral("Local test stream connected (on this computer, not public).")
							   : QStringLiteral("You are live on %1.").arg(s.serviceName));
			break;
		case StreamPhase::Reconnecting:
			emit notify(QStringLiteral("warn"),
				    QStringLiteral("Connection lost. Reconnecting (attempt %1)…").arg(s.reconnectAttempts));
			break;
		case StreamPhase::Failed:
			emit notify(QStringLiteral("error"), s.lastError);
			break;
		default:
			break;
		}
	});
}

bool Studio::validCollectionName(const QString &name, QString *error) const
{
	const QString trimmed = name.trimmed();
	static const QRegularExpression bad(QStringLiteral(R"([<>:"/\\|?*\x00-\x1F])"));
	if (trimmed.isEmpty() || trimmed.size() > 80 || trimmed.contains(bad) || trimmed.startsWith(QLatin1Char('.')) ||
	    trimmed.endsWith(QLatin1Char('.'))) {
		if (error)
			*error = QStringLiteral("Use 1–80 characters without < > : \" / \\ | ? * and no leading or trailing dot.");
		return false;
	}
	return true;
}

QStringList Studio::collections() const
{
	QDir dir(paths::collectionsDir());
	QStringList names;
	for (const QFileInfo &fi : dir.entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Name))
		names.append(fi.completeBaseName());
	return names;
}

QString Studio::collectionPath(const QString &name) const
{
	return QDir(paths::collectionsDir()).filePath(name.trimmed() + QStringLiteral(".json"));
}

void Studio::markDirty()
{
	if (m_loading || m_settings->activeCollection.isEmpty())
		return;
	m_dirty = true;
	m_saveTimer.start();
}

bool Studio::saveCollectionNow(QString *error)
{
	m_saveTimer.stop();
	if (m_settings->activeCollection.isEmpty())
		return true;
	QString err;
	if (!m_engine->saveCollection(collectionPath(m_settings->activeCollection), m_settings->activeCollection, &err)) {
		log::error("[studio] collection save failed: %s", err.toUtf8().constData());
		emit notify(QStringLiteral("error"), err);
		if (error)
			*error = err;
		return false;
	}
	m_dirty = false;
	return true;
}

QString Studio::obsTransitionSource() const
{
	const QString active = m_settings->activeCollection;
	if (active.isEmpty())
		return {};
	for (const migration::ImportRecord &r : migration::importHistory())
		if (!r.rolledBack && r.collectionName == active && !r.originalCopy.isEmpty() &&
		    QFileInfo::exists(r.originalCopy))
			return r.originalCopy;
	return {};
}

bool Studio::backupActiveCollection(QString *backupPath, QString *error)
{
	const QString active = m_settings->activeCollection;
	const QString src = collectionPath(active);
	if (active.isEmpty() || !QFile::exists(src)) {
		if (error)
			*error = QStringLiteral("There is no saved collection to back up.");
		return false;
	}
	const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
	const QString dir = QDir(paths::collectionsDir()).filePath(QStringLiteral(".backups/") + stamp);
	if (!QDir().mkpath(dir)) {
		if (error)
			*error = QStringLiteral("Could not create the backup folder.");
		return false;
	}
	const QString dest = QDir(dir).filePath(QFileInfo(src).fileName());
	if (!QFile::copy(src, dest) ||
	    migration::sha256File(dest) != migration::sha256File(src)) {
		if (error)
			*error = QStringLiteral("The backup copy could not be verified. Nothing was changed.");
		return false;
	}
	if (backupPath)
		*backupPath = dest;
	log::info("[studio] collection backed up before a change: %s", paths::forDisplay(dest).toUtf8().constData());
	return true;
}

bool Studio::applyTransitionReconcile(const migration::TransitionPlan &plan, QStringList *applied, QString *backupPath,
				      QString *error)
{
	if (plan.isEmpty())
		return true;
	if (!saveCollectionNow(error) || !backupActiveCollection(backupPath, error))
		return false;
	QString err;
	const bool ok = migration::applyTransitionPlan(plan, m_engine, applied, &err);
	// Whatever was applied is saved; the backup restores the previous state.
	saveCollectionNow();
	if (!ok) {
		log::warn("[studio] transition reconcile stopped: %s", err.toUtf8().constData());
		if (error)
			*error = err;
		return false;
	}
	log::info("[studio] transitions brought over from OBS: %d change(s)", int(plan.changes.size()));
	return true;
}

bool Studio::openCollection(const QString &name, QString *error)
{
	if (!QFile::exists(collectionPath(name))) {
		if (error)
			*error = QStringLiteral("The collection “%1” does not exist.").arg(name);
		return false;
	}
	if (m_engine->outputsActive()) {
		if (error)
			*error = QStringLiteral("%1 before switching scene collections.").arg(m_engine->stopOutputsFirstText());
		return false;
	}
	// Never leave unsaved work behind: if the current collection cannot be
	// saved, stay on it and say why instead of switching.
	emit collectionAboutToChange();
	if (!m_settings->activeCollection.isEmpty() && m_settings->activeCollection != name &&
	    !saveCollectionNow(error))
		return false;
	m_loading = true;
	const bool ok = m_engine->loadCollection(collectionPath(name), error);
	m_loading = false;
	if (!ok)
		return false;
	m_settings->activeCollection = name;
	saveSettings();
	emit activeCollectionChanged(name);
	return true;
}

bool Studio::createCollection(const QString &name, bool withTestScenes, QString *error)
{
	if (!validCollectionName(name, error))
		return false;
	if (QFile::exists(collectionPath(name))) {
		if (error)
			*error = QStringLiteral("A collection named “%1” already exists.").arg(name.trimmed());
		return false;
	}
	if (m_engine->outputsActive()) {
		if (error)
			*error = QStringLiteral("%1 before switching scene collections.").arg(m_engine->stopOutputsFirstText());
		return false;
	}
	emit collectionAboutToChange();
	if (!m_settings->activeCollection.isEmpty() && !saveCollectionNow(error))
		return false;

	m_loading = true;
	m_engine->clearCollection();
	m_settings->activeCollection = name.trimmed();
	bool ok = true;
	if (withTestScenes) {
		ok = buildTestScenes(error);
	} else {
		ok = !m_engine->createScene(QStringLiteral("Scene"), error).isEmpty();
	}
	m_loading = false;
	if (!ok)
		return false;
	if (!saveCollectionNow(error))
		return false;
	saveSettings();
	emit collectionsChanged();
	emit activeCollectionChanged(m_settings->activeCollection);
	return true;
}

bool Studio::duplicateCollection(const QString &from, const QString &to, QString *error)
{
	if (!validCollectionName(to, error))
		return false;
	if (QFile::exists(collectionPath(to))) {
		if (error)
			*error = QStringLiteral("A collection named “%1” already exists.").arg(to.trimmed());
		return false;
	}
	if (from == m_settings->activeCollection)
		saveCollectionNow();
	if (!QFile::copy(collectionPath(from), collectionPath(to))) {
		if (error)
			*error = QStringLiteral("The collection file could not be copied.");
		return false;
	}
	emit collectionsChanged();
	return true;
}

bool Studio::renameCollection(const QString &from, const QString &to, QString *error)
{
	if (!validCollectionName(to, error))
		return false;
	if (QFile::exists(collectionPath(to))) {
		if (error)
			*error = QStringLiteral("A collection named “%1” already exists.").arg(to.trimmed());
		return false;
	}
	const bool active = from == m_settings->activeCollection;
	if (active)
		saveCollectionNow();
	if (!QFile::rename(collectionPath(from), collectionPath(to))) {
		if (error)
			*error = QStringLiteral("The collection file could not be renamed.");
		return false;
	}
	if (active) {
		m_settings->activeCollection = to.trimmed();
		saveCollectionNow(); // rewrites the embedded name
		saveSettings();
		emit activeCollectionChanged(m_settings->activeCollection);
	}
	emit collectionsChanged();
	return true;
}

bool Studio::removeCollection(const QString &name, QString *error)
{
	if (name == m_settings->activeCollection) {
		if (error)
			*error = QStringLiteral("Switch to another collection before removing this one.");
		return false;
	}
	const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
	const QString trashDir = QDir(paths::collectionsDir()).filePath(QStringLiteral(".removed/") + stamp);
	QDir().mkpath(trashDir);
	if (!QFile::rename(collectionPath(name), QDir(trashDir).filePath(name + QStringLiteral(".json")))) {
		if (error)
			*error = QStringLiteral("The collection could not be moved to the removed folder.");
		return false;
	}
	emit collectionsChanged();
	emit notify(QStringLiteral("info"),
		    QStringLiteral("“%1” moved to %2 (recoverable).").arg(name, QDir::toNativeSeparators(trashDir)));
	return true;
}

bool Studio::buildTestScenes(QString *error)
{
	QString err;
	const QString card = testmedia::ensureTestCard(paths::mediaDir(), &err);
	const QString tone = testmedia::ensureTone(paths::mediaDir(), &err);

	const QString main = m_engine->createScene(QStringLiteral("Main"), error);
	if (main.isEmpty())
		return false;
	const QString brb = m_engine->createScene(QStringLiteral("Be right back"), error);

	const VideoConfig &video = m_settings->profile().video;
	auto colorSettings = [&video](uint32_t abgr) {
		QJsonObject o;
		o.insert(QStringLiteral("color"), double(abgr));
		o.insert(QStringLiteral("width"), int(video.baseWidth));
		o.insert(QStringLiteral("height"), int(video.baseHeight));
		return json(o);
	};
	auto textSettings = [](const QString &text, int size) {
		QJsonObject font;
		font.insert(QStringLiteral("face"), QStringLiteral("Segoe UI"));
		font.insert(QStringLiteral("size"), size);
		font.insert(QStringLiteral("style"), QStringLiteral("Semibold"));
		font.insert(QStringLiteral("flags"), 0);
		QJsonObject o;
		o.insert(QStringLiteral("text"), text);
		o.insert(QStringLiteral("font"), font);
		o.insert(QStringLiteral("color"), double(0xF5EBEE));
		return json(o);
	};

	// Main: background, test card (fit), caption, pulsed tone.
	m_engine->addSource(main, QStringLiteral("color_source"), QStringLiteral("Background"), colorSettings(0xFF1C1418),
			    nullptr);
	if (!card.isEmpty()) {
		QJsonObject o;
		o.insert(QStringLiteral("file"), QDir::toNativeSeparators(card));
		const int64_t id = m_engine->addSource(main, QStringLiteral("image_source"), QStringLiteral("Test card"),
						       json(o), nullptr);
		if (id)
			m_engine->fitItemToScreen(main, id);
	}
	const int64_t caption = m_engine->addSource(main, QStringLiteral("text_gdiplus"), QStringLiteral("Caption"),
						    textSettings(QStringLiteral("Spindle Studio · test scene"), 44),
						    nullptr);
	if (caption) {
		ItemTransform t;
		if (m_engine->itemTransform(main, caption, &t)) {
			t.posX = 64;
			t.posY = double(video.baseHeight) - 120;
			m_engine->setItemTransform(main, caption, t);
		}
	}
	if (!tone.isEmpty()) {
		QJsonObject o;
		o.insert(QStringLiteral("is_local_file"), true);
		o.insert(QStringLiteral("local_file"), QDir::toNativeSeparators(tone));
		o.insert(QStringLiteral("looping"), true);
		o.insert(QStringLiteral("restart_on_activate"), false);
		o.insert(QStringLiteral("close_when_inactive"), false);
		m_engine->addSource(main, QStringLiteral("ffmpeg_source"), QStringLiteral("Test tone (1 kHz pulses)"),
				    json(o), nullptr);
	}

	if (!brb.isEmpty()) {
		m_engine->addSource(brb, QStringLiteral("color_source"), QStringLiteral("BRB background"),
				    colorSettings(0xFF2A1F26), nullptr);
		const int64_t text = m_engine->addSource(brb, QStringLiteral("text_gdiplus"), QStringLiteral("BRB message"),
							 textSettings(QStringLiteral("Back in a moment"), 96), nullptr);
		if (text) {
			ItemTransform t;
			if (m_engine->itemTransform(brb, text, &t)) {
				t.posX = double(video.baseWidth) / 2.0;
				t.posY = double(video.baseHeight) / 2.0;
				t.alignment = 0; // OBS_ALIGN_CENTER
				m_engine->setItemTransform(brb, text, t);
			}
		}
	}
	m_engine->setCurrentScene(main);
	return true;
}

bool Studio::applyVideo(const VideoConfig &video, QString *error)
{
	if (!m_engine->applyVideo(video, error))
		return false;
	m_settings->profile().video = video;
	saveSettings();
	emit profileChanged();
	return true;
}

void Studio::updateProfile(const ProfileConfig &profile)
{
	const QString key = m_settings->activeProfile;
	ProfileConfig p = profile;
	p.name = key;
	const TransitionConfig before = m_settings->profile().transition;
	m_settings->profiles.insert(key, p);
	// Since contract 1.7 the scene collection owns its named transitions; the
	// profile transition only matters when something still edits it.
	if (before.type != p.transition.type || before.durationMs != p.transition.durationMs ||
	    before.settingsJson != p.transition.settingsJson)
		m_engine->applyTransition(p.transition);
	saveSettings();
	emit profileChanged();
}

bool Studio::saveSettings(QString *error)
{
	QString err;
	if (!m_settings->save(&err)) {
		log::error("[studio] settings save failed: %s", err.toUtf8().constData());
		if (error)
			*error = err;
		return false;
	}
	return true;
}

bool Studio::startRecording(QString *error)
{
	return m_engine->startRecording(m_settings->profile().recording, error);
}

void Studio::stopRecording()
{
	m_engine->stopRecording();
}

QString Studio::streamKeyName(const QString &service)
{
	return QStringLiteral("stream/") + (service == QLatin1String("custom") ? QStringLiteral("custom") : QStringLiteral("twitch"));
}

bool Studio::hasStreamKey(const QString &service) const
{
	return secrets::exists(streamKeyName(service));
}

bool Studio::setStreamKey(const QString &service, const QString &key, QString *error)
{
	const QString trimmed = key.trimmed();
	if (trimmed.isEmpty()) {
		if (error)
			*error = QStringLiteral("The stream key is empty.");
		return false;
	}
	if (trimmed.contains(QLatin1Char(' ')) || trimmed.size() > 512) {
		if (error)
			*error = QStringLiteral("That does not look like a stream key (it contains spaces or is too long).");
		return false;
	}
	log::registerSecret(trimmed);
	if (!secrets::write(streamKeyName(service), trimmed.toUtf8(), error))
		return false;
	log::info("[studio] stream key saved for %s", service.toUtf8().constData());
	emit streamKeyChanged(service);
	return true;
}

bool Studio::removeStreamKey(const QString &service, QString *error)
{
	if (!secrets::remove(streamKeyName(service), error))
		return false;
	log::info("[studio] stream key removed for %s", service.toUtf8().constData());
	emit streamKeyChanged(service);
	return true;
}

void Studio::updateStreamConfig(const StreamConfig &config)
{
	m_settings->profile().stream = config;
	saveSettings();
	emit profileChanged();
}

bool Studio::startStreaming(QString *error)
{
	const StreamConfig &config = m_settings->profile().stream;
	QString readError;
	std::optional<QByteArray> key = secrets::read(streamKeyName(config.service), &readError);
	if (!key || key->isEmpty()) {
		if (error)
			*error = readError.isEmpty() ? QStringLiteral("No stream key is saved. Add it in Settings › Stream.")
						     : readError;
		return false;
	}
	QString keyText = QString::fromUtf8(*key);
	key->fill('\0');
	const bool ok = m_engine->startStreaming(config, keyText, error);
	keyText.fill(QChar(0));
	keyText.clear();
	return ok;
}

void Studio::stopStreaming()
{
	m_engine->stopStreaming();
}

void Studio::cancelStreaming()
{
	m_engine->cancelStreaming();
}

void Studio::finalSave()
{
	emit aboutToFinalSave();
	saveCollectionNow();
	saveSettings();
}

bool Studio::isHeldWebPage(const QString &sourceUuid, QString *host) const
{
	const QJsonObject o = QJsonDocument::fromJson(m_engine->sourceSettingsJson(sourceUuid).toUtf8()).object();
	const QString url = o.value(QLatin1String(migration::kReviewUrlKey)).toString();
	if (url.isEmpty())
		return false;
	if (host)
		*host = o.value(QLatin1String(migration::kReviewHostKey)).toString();
	return true;
}

QVector<Studio::HeldWebPage> Studio::heldWebPages() const
{
	QVector<HeldWebPage> out;
	QSet<QString> seen;
	for (const engine::SceneInfo &scene : m_engine->scenes()) {
		for (const engine::SceneItemInfo &item : m_engine->sceneItems(scene.uuid)) {
			if (!item.typeId.startsWith(QLatin1String("browser_source")) || seen.contains(item.sourceUuid))
				continue;
			seen.insert(item.sourceUuid);
			QString host;
			if (isHeldWebPage(item.sourceUuid, &host))
				out.append({item.sourceUuid, item.name, host});
		}
	}
	return out;
}

bool Studio::allowHeldWebPage(const QString &sourceUuid, QString *error)
{
	const QJsonObject o = QJsonDocument::fromJson(m_engine->sourceSettingsJson(sourceUuid).toUtf8()).object();
	const QString url = o.value(QLatin1String(migration::kReviewUrlKey)).toString();
	if (url.isEmpty()) {
		if (error)
			*error = QStringLiteral("This source has no page waiting for review.");
		return false;
	}
	// obs_source_update merges, so the review keys are cleared rather than removed.
	const QJsonObject patch{{QStringLiteral("url"), url},
				{QLatin1String(migration::kReviewUrlKey), QString()},
				{QLatin1String(migration::kReviewHostKey), QString()}};
	if (!m_engine->updateSourceSettings(sourceUuid, QString::fromUtf8(QJsonDocument(patch).toJson(QJsonDocument::Compact)),
					    error))
		return false;
	log::info("[studio] imported web page allowed by the user (source %s)", sourceUuid.toUtf8().constData());
	markDirty();
	return true;
}

} // namespace spindle

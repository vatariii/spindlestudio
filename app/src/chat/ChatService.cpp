// SPDX-License-Identifier: GPL-2.0-or-later
#include "chat/ChatService.hpp"

#include "chat/ChatAssets.hpp"
#include "chat/ImageCache.hpp"
#include "core/JsonStore.hpp"
#include "core/Log.hpp"
#include "events/EventBus.hpp"
#include "twitch/TwitchBroker.hpp"

#include <algorithm>

namespace spindle::chat {

namespace {
ChatService *g_instance = nullptr;
}

ChatService::ChatService(twitch::TwitchBroker *broker, events::EventBus *bus, QObject *parent)
	: QObject(parent),
	  m_broker(broker),
	  m_model(new ChatModel(this)),
	  m_assets(new ChatAssets(broker, this))
{
	if (!g_instance)
		g_instance = this;
	loadPrefs();
	applyPrefs();
	if (bus)
		connect(bus, &events::EventBus::published, this, [this](const events::BusEvent &e) {
			if (e.isChat())
				m_model->apply(e);
		});
	if (m_broker) {
		connect(m_broker, &twitch::TwitchBroker::identityChanged, this, &ChatService::updateOwner);
		updateOwner();
	}
}

ChatService::~ChatService()
{
	if (g_instance == this)
		g_instance = nullptr;
}

ChatService *ChatService::instance()
{
	return g_instance;
}

void ChatService::setPrefs(const ChatPrefs &prefs)
{
	m_prefs = prefs;
	applyPrefs();
	savePrefs();
	emit prefsChanged();
}

void ChatService::updateOwner()
{
	if (!m_broker)
		return;
	const twitch::TwitchIdentity id = m_broker->identity();
	m_model->setOwner(id.id, id.login);
}

void ChatService::applyPrefs()
{
	m_model->setCapacity(m_prefs.capacity);
	m_assets->images()->setLoadingEnabled(m_prefs.loadImages);
	m_assets->setSevenTvEnabled(m_prefs.sevenTv && m_prefs.loadImages);
}

void ChatService::loadPrefs()
{
	const jsonstore::LoadResult r = jsonstore::load(QStringLiteral("chat"), ChatPrefs::kSchema);
	const QJsonObject o = r.data;
	ChatPrefs p;
	p.timestamps = o.value(QStringLiteral("timestamps")).toBool(p.timestamps);
	p.showDeleted = o.value(QStringLiteral("show_deleted")).toBool(p.showDeleted);
	p.sevenTv = o.value(QStringLiteral("seven_tv")).toBool(p.sevenTv);
	p.loadImages = o.value(QStringLiteral("load_images")).toBool(p.loadImages);
	p.capacity = std::clamp(o.value(QStringLiteral("capacity")).toInt(p.capacity), ChatModel::kMinCapacity,
				ChatModel::kMaxCapacity);
	p.fontPx = std::clamp(o.value(QStringLiteral("font_px")).toInt(p.fontPx), 11, 22);
	p.sendAsBot = o.value(QStringLiteral("send_as_bot")).toBool(false);
	m_prefs = p;
}

void ChatService::savePrefs()
{
	const QJsonObject o{{QStringLiteral("timestamps"), m_prefs.timestamps},
			    {QStringLiteral("show_deleted"), m_prefs.showDeleted},
			    {QStringLiteral("seven_tv"), m_prefs.sevenTv},
			    {QStringLiteral("load_images"), m_prefs.loadImages},
			    {QStringLiteral("capacity"), m_prefs.capacity},
			    {QStringLiteral("font_px"), m_prefs.fontPx},
			    {QStringLiteral("send_as_bot"), m_prefs.sendAsBot}};
	QString error;
	if (!jsonstore::save(QStringLiteral("chat"), ChatPrefs::kSchema, o, &error))
		log::warn("[chat] preferences not saved: %s", error.toUtf8().constData());
}

} // namespace spindle::chat

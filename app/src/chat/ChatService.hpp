// SPDX-License-Identifier: GPL-2.0-or-later
//
// Chat for the whole app: the bounded history (ChatModel), chat assets and
// the owner's chat preferences (<config>/creator/chat.json). Fed only by the
// event bus, so chat, alerts, the overlay and automation all see the same
// messages from the one EventSub connection.
#pragma once

#include "chat/ChatModel.hpp"

#include <QObject>

namespace spindle::twitch {
class TwitchBroker;
}
namespace spindle::events {
class EventBus;
}

namespace spindle::chat {

class ChatAssets;

struct ChatPrefs {
	static constexpr int kSchema = 1;
	bool timestamps = true;
	bool showDeleted = false;
	bool sevenTv = true;
	bool loadImages = true;
	int capacity = ChatModel::kDefaultCapacity;
	int fontPx = 13;
	bool sendAsBot = false; // last "Send as" choice in the composer
};

class ChatService final : public QObject {
	Q_OBJECT

public:
	ChatService(twitch::TwitchBroker *broker, events::EventBus *bus, QObject *parent = nullptr);
	~ChatService() override;
	static ChatService *instance();

	ChatModel *model() const { return m_model; }
	ChatAssets *assets() const { return m_assets; }
	twitch::TwitchBroker *broker() const { return m_broker; }

	const ChatPrefs &prefs() const { return m_prefs; }
	void setPrefs(const ChatPrefs &prefs);

signals:
	void prefsChanged();

private:
	void loadPrefs();
	void savePrefs();
	void applyPrefs();
	void updateOwner();

	twitch::TwitchBroker *m_broker;
	ChatModel *m_model;
	ChatAssets *m_assets;
	ChatPrefs m_prefs;
};

} // namespace spindle::chat

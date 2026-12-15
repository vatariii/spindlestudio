// SPDX-License-Identifier: GPL-2.0-or-later
#include "events/EngineEvents.hpp"

#include "engine/BroadcastEngine.hpp"
#include "events/EventBus.hpp"

#include <QPointer>

#include <memory>

namespace spindle::events {

void connectEngineEvents(engine::BroadcastEngine *engine, EventBus *bus)
{
	struct State {
		bool live = false;
		bool recording = false;
		QString scene;
	};
	auto state = std::make_shared<State>();
	QPointer<EventBus> b(bus);
	QPointer<engine::BroadcastEngine> eng(engine);

	QObject::connect(engine, &engine::BroadcastEngine::streamingStatusChanged, bus,
			 [state, b](const engine::StreamStatus &s) {
				 const bool live = s.phase == engine::StreamPhase::Live ||
						   s.phase == engine::StreamPhase::Reconnecting;
				 if (live == state->live || !b)
					 return;
				 state->live = live;
				 b->publishStudio(live ? Kind::StreamStarted : Kind::StreamStopped,
						  s.loopbackTest ? QStringLiteral("local test") : s.serviceName);
			 });
	QObject::connect(engine, &engine::BroadcastEngine::recordingStatusChanged, bus,
			 [state, b](const engine::OutputStatus &s) {
				 const bool rec = s.phase == engine::OutputPhase::Active;
				 if (rec == state->recording || !b)
					 return;
				 state->recording = rec;
				 b->publishStudio(rec ? Kind::RecordingStarted : Kind::RecordingStopped, QString());
			 });
	QObject::connect(engine, &engine::BroadcastEngine::currentSceneChanged, bus,
			 [state, b, eng](const QString &uuid) {
				 if (!b || !eng)
					 return;
				 QString name;
				 for (const engine::SceneInfo &s : eng->scenes())
					 if (s.uuid == uuid)
						 name = s.name;
				 if (name.isEmpty() || name == state->scene)
					 return;
				 state->scene = name;
				 b->publishStudio(Kind::SceneChanged, name);
			 });
}

} // namespace spindle::events

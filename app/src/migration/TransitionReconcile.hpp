// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

// Brings an OBS scene collection's transitions into the open Studio
// collection: named transitions with their settings, the transition used for
// switches, its duration and per-scene overrides.
//
// Planning is read-only. The OBS file is opened for reading and nothing in
// it, or in Studio, changes until applyTransitionPlan() runs, which only the
// owner's explicit confirmation does (Studio backs the collection up first).

#include "engine/EngineTypes.hpp"

#include <QHash>
#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

namespace spindle::engine {
class BroadcastEngine;
}

namespace spindle::migration {

struct TransitionChange {
	enum class Kind { Add, UpdateSettings, SetDuration, SetCurrent, SetSceneOverride };
	Kind kind = Kind::Add;
	QString name;         // the transition (Add, UpdateSettings, SetCurrent, override target)
	QString typeId;       // Add
	QString settingsJson; // Add / UpdateSettings: the OBS settings object
	QString sceneName;    // SetSceneOverride
	QString sceneUuid;    // SetSceneOverride (Studio's scene)
	int durationMs = 0;   // SetDuration, SetSceneOverride (0 = transition default)
	QString summary;      // one line for the owner, no file paths
};

struct TransitionPlan {
	QString sourceLabel; // shown to the owner (file name only)
	QVector<TransitionChange> changes;
	QStringList notes; // things that will not be applied, or need attention afterwards
	bool isEmpty() const { return changes.isEmpty(); }
	QString toText() const;
};

// Studio's side, captured from the engine (or built by hand in tests).
struct TransitionState {
	QVector<engine::TransitionInfo> transitions;
	QHash<QString, QString> settingsJson; // by transition name
	QString current;
	int durationMs = 300;
	QVector<engine::SceneInfo> scenes;
	QHash<QString, QPair<QString, int>> overrides; // scene uuid -> (transition, ms)
	QSet<QString> availableTypes;
};

TransitionState captureTransitionState(const engine::BroadcastEngine *engine);

// Pure comparison of an OBS collection (parsed JSON) with Studio's state.
TransitionPlan planTransitionReconcile(const QJsonObject &obsCollection, const TransitionState &studio);

// Reads the file (read-only) and plans against the engine.
TransitionPlan planTransitionReconcileFromFile(const QString &obsCollectionFile, const engine::BroadcastEngine *engine,
					       QString *error);

// Applies the changes in order. Stops at the first failure and reports what
// was applied before it.
bool applyTransitionPlan(const TransitionPlan &plan, engine::BroadcastEngine *engine, QStringList *applied,
			 QString *error);

} // namespace spindle::migration

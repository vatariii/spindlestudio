// SPDX-License-Identifier: GPL-2.0-or-later
//
// Least-privilege scope selection. The user picks feature groups; each group
// adds only the scopes it needs and enables only the EventSub types those
// scopes allow. Read groups are on by default. Write groups (sending chat,
// moderation, managing rewards) are off until the owner adds them, are
// requested incrementally (a new sign-in asks for the union of what is held
// and what was added), and every action they allow still asks to confirm.
#pragma once

#include <QList>
#include <QString>
#include <QStringList>

namespace spindle::twitch {

struct FeatureGroup {
	QString key;         // stable id: chat, follows, subs, bits, redemptions, streamkey
	QString title;       // plain-language name for the UI
	QString description; // what it lets Spindle Studio do
	QStringList scopes;
	QStringList eventTypes; // EventSub types this group enables
	bool defaultOn = true;
	bool write = false;     // lets Spindle Studio change something on Twitch
};

const QList<FeatureGroup> &featureGroups();
QStringList defaultFeatureGroupKeys();
// Union of the scopes of the given groups (unknown keys are ignored), sorted.
QStringList scopesForGroups(const QStringList &groupKeys);

// EventSub types that need no scope at all (raids, stream online/offline).
QStringList scopeFreeEventTypes();
// The scope an EventSub type needs, or an empty string when it needs none.
// Unknown types return "?" so they are never subscribed by mistake.
QString scopeForEventType(const QString &type);
// Every type Spindle Studio knows how to show, in subscription order.
QStringList knownEventTypes();
// Types whose scope is in grantedScopes.
QStringList permittedEventTypes(const QStringList &grantedScopes);
// The subscription version Spindle Studio uses for a type ("1" or "2").
QString eventTypeVersion(const QString &type);

// Plain-language name of a scope for the account panel.
QString describeScope(const QString &scope);
// Group keys whose scopes are all in grantedScopes.
QStringList grantedGroups(const QStringList &grantedScopes);

// Scopes of the separate bot account: it only ever sends chat messages.
QStringList botScopes();

} // namespace spindle::twitch

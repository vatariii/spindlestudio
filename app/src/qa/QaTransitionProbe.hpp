// SPDX-License-Identifier: GPL-2.0-or-later
//
// What a program switch really did, read from libobs rather than from the
// engine's own account of it. ObsEngine::lastSwitchTransition() names the
// transition the switch asked for, also when the engine then cut instead (a
// stinger without its video, a transition that would not start); a QA check
// that only reads it passes a switch that never animated.
//
// libobs: obs_transition_start() sets the transition's B source to the new
// scene at once (before any frame is drawn) and marks it active, while
// obs_transition_set(), the engine's cut, clears B and leaves it inactive. So,
// called right after setCurrentScene(target) on the same thread, a transition
// that animates is the program output, is active and has the target as B.
#pragma once

#include <QString>

#include <obs.h>

namespace spindle::qa {

struct TransitionProbe {
	bool output = false;    // a transition is the program output (channel 0)
	QString id;             // its type, e.g. "fade_transition", "cut_transition"
	QString name;           // its name
	bool animating = false; // it is animating to the target scene right now
};

inline TransitionProbe probeTransitionTo(const QString &targetUuid)
{
	TransitionProbe p;
	obs_source_t *out = obs_get_output_source(0);
	if (!out)
		return p;
	if (obs_source_get_type(out) == OBS_SOURCE_TYPE_TRANSITION) {
		p.output = true;
		p.id = QString::fromUtf8(obs_source_get_id(out));
		p.name = QString::fromUtf8(obs_source_get_name(out));
		obs_source_t *b = obs_transition_get_source(out, OBS_TRANSITION_SOURCE_B);
		p.animating = b && obs_transition_is_active(out) &&
			      QString::fromUtf8(obs_source_get_uuid(b)) == targetUuid;
		obs_source_release(b);
	}
	obs_source_release(out);
	return p;
}

} // namespace spindle::qa

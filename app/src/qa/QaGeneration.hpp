// SPDX-License-Identifier: GPL-2.0-or-later
//
// Which QA step the running code belongs to. Every step has a generation;
// when a step times out its generation is abandoned and the next step gets
// a new one. The runner's own after() and waitFor() carry the generation of
// the code that called them, but a chain moves from stage to stage on a bare
// zero-delay timer, which on its own would run as "no step" and pick up the
// next step's generation. A chain therefore takes the generation it was made
// in, stops at its next stage once that generation is abandoned, and runs
// each stage (and its end) as that generation (QAL-8).
#pragma once

#include <QtGlobal>

#include <functional>

namespace spindle::qa {

struct GenerationHooks {
	// The generation of the code running now (the current step's when none).
	std::function<quint64()> current;
	// True once that generation's step has timed out.
	std::function<bool(quint64)> abandoned;
	// Runs fn as code of that generation.
	std::function<void(quint64, const std::function<void()> &)> runAs;
};

inline GenerationHooks &generationHooks()
{
	static GenerationHooks hooks;
	return hooks;
}

inline quint64 currentGeneration()
{
	const auto &h = generationHooks();
	return h.current ? h.current() : 0;
}

inline bool generationAbandoned(quint64 gen)
{
	const auto &h = generationHooks();
	return gen != 0 && h.abandoned && h.abandoned(gen);
}

inline void runAsGeneration(quint64 gen, const std::function<void()> &fn)
{
	const auto &h = generationHooks();
	if (gen != 0 && h.runAs)
		h.runAs(gen, fn);
	else
		fn();
}

} // namespace spindle::qa

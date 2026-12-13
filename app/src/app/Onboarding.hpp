// SPDX-License-Identifier: GPL-2.0-or-later
//
// First-run setup shared by the onboarding dialog and scripted QA runs.
// Creates a Spindle-only test profile and test scene collection. It never
// reads or writes OBS Studio's own profiles, scenes or stream settings.
#pragma once

#include <QString>

namespace spindle {

class Studio;

struct OnboardingChoices {
	QString canvas = QStringLiteral("1080p60"); // 1080p60 | 1440p60
	QString recordingDir;                       // empty = Videos/Spindle Studio
	bool buildTestScenes = true;
	bool desktopAudio = false; // opt-in: captures the default output device
	bool microphone = false;   // opt-in: captures the default input device
};

bool completeOnboarding(Studio &studio, const OnboardingChoices &choices, QString *error);

} // namespace spindle

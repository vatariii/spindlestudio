// SPDX-License-Identifier: GPL-2.0-or-later
#include "app/Onboarding.hpp"

#include "app/Studio.hpp"
#include "core/Log.hpp"
#include "core/Paths.hpp"

#include <QDir>
#include <QFile>

namespace spindle {

using namespace engine;

bool completeOnboarding(Studio &studio, const OnboardingChoices &choices, QString *error)
{
	AppSettings &settings = studio.settings();
	ProfileConfig profile = AppSettings::defaultProfile();
	if (choices.canvas == QLatin1String("1440p60")) {
		profile.video.baseWidth = profile.video.outputWidth = 2560;
		profile.video.baseHeight = profile.video.outputHeight = 1440;
	}
	profile.video.fpsNum = 60;
	profile.video.fpsDen = 1;
	if (!choices.recordingDir.isEmpty())
		profile.recording.directory = choices.recordingDir;
	QDir().mkpath(profile.recording.directory);

	settings.profiles.insert(profile.name, profile);
	settings.activeProfile = profile.name;
	if (!studio.applyVideo(profile.video, error))
		return false;

	// A new name: an existing collection is never replaced.
	QString name = QStringLiteral("Default");
	for (int i = 2; QFile::exists(studio.collectionPath(name)); ++i)
		name = QStringLiteral("Default %1").arg(i);
	if (!studio.createCollection(name, choices.buildTestScenes, error))
		return false;

	QString audioError;
	if (choices.desktopAudio &&
	    !studio.engine()->setGlobalAudioDevice(QStringLiteral("desktop"), QStringLiteral("default"), &audioError))
		log::warn("[onboarding] desktop audio not enabled: %s", audioError.toUtf8().constData());
	if (choices.microphone &&
	    !studio.engine()->setGlobalAudioDevice(QStringLiteral("mic"), QStringLiteral("default"), &audioError))
		log::warn("[onboarding] microphone not enabled: %s", audioError.toUtf8().constData());

	settings.onboardingComplete = true;
	studio.saveCollectionNow();
	studio.saveSettings();
	log::info("[onboarding] profile '%s' (%ux%u@%u) and collection '%s' created",
		  profile.name.toUtf8().constData(), profile.video.baseWidth, profile.video.baseHeight,
		  profile.video.fpsNum, name.toUtf8().constData());
	emit studio.profileChanged();
	return true;
}

} // namespace spindle

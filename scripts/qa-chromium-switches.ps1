# SPDX-License-Identifier: GPL-2.0-or-later
#
# The Chromium switches every QA launcher passes to Spindle Studio: the same list
# as app/src/core/ChromiumSwitches.cpp. With them on its command line the app runs
# as one process; without them it starts a copy of itself that has them and exits,
# and a launcher waiting on the first pid would see it end at once. The QA step
# s4switches reports the app's own list, and run-qa-stage4.ps1 checks that the two
# agree and that a launch without them relaunches.
#
# Dot-source it: . (Join-Path $PSScriptRoot 'qa-chromium-switches.ps1')
$SpindleChromiumSwitches = @(
	'--disable-background-networking',
	'--disable-component-update',
	('--disable-features=NetworkTimeServiceQuerying,AimServerEligibilityEnabled,AimServerRequestOnStartupEnabled,' +
		'OptimizationHints,OptimizationTargetPrediction'),
	'--gaia-url=http://gaia.localhost:9/'
)

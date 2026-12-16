# SPDX-License-Identifier: GPL-2.0-or-later
#
# The owner's files every QA launcher proves unchanged: listing and comparison,
# shared so the scripts cannot drift apart. Read-only: files are listed and
# hashed, never opened for writing.
#
# OBS Studio: every file under %APPDATA%\obs-studio\basic (profiles and scene
# collections, whatever their extension) and global.ini. service.json holds the
# stream key, and OBS keeps .bak/.tmp copies of it next to it: every file whose
# name starts with "service.json" is skipped by name, never opened, read or
# hashed.
#
# Dot-source it: . (Join-Path $PSScriptRoot 'qa-owner-files.ps1')

function Get-QaObsOwnerFiles([string]$ObsData) {
	$files = @()
	if ($ObsData -and (Test-Path -LiteralPath $ObsData)) {
		$files += Get-ChildItem -LiteralPath (Join-Path $ObsData 'basic') -Recurse -File -ErrorAction SilentlyContinue |
			Where-Object { $_.Name -notmatch '^service\.json' }
		$files += Get-ChildItem -LiteralPath $ObsData -File -Filter 'global.ini' -ErrorAction SilentlyContinue
	}
	return $files
}

# Both ways: a file added, removed or changed between two hash tables (path ->
# SHA-256). Paths are reported with %APPDATA% and %ProgramData% in place of the
# folders, so a results file names no user folder.
function Compare-QaOwnerHashes($Before, $After) {
	$mask = { param($p) $p.Replace($env:APPDATA, '%APPDATA%').Replace($env:ProgramData, '%ProgramData%') }
	$changed = @($Before.Keys | Where-Object { $After.Contains($_) -and $After[$_] -ne $Before[$_] } | ForEach-Object { & $mask $_ })
	$removed = @($Before.Keys | Where-Object { -not $After.Contains($_) } | ForEach-Object { & $mask $_ })
	$added = @($After.Keys | Where-Object { -not $Before.Contains($_) } | ForEach-Object { & $mask $_ })
	return [ordered]@{
		files = $Before.Count; added = $added; removed = $removed; changed = $changed
		ok = ($Before.Count -gt 0 -and $added.Count -eq 0 -and $removed.Count -eq 0 -and $changed.Count -eq 0)
	}
}

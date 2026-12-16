# SPDX-License-Identifier: GPL-2.0-or-later
#
# Runs the Spindle Studio scripted QA against an isolated config folder.
# Nothing touches %APPDATA%\obs-studio or the default Spindle Studio config:
# every run uses its own --config-dir, and recordings go under -OutRoot.
#
#   powershell -File scripts/run-qa.ps1           # full suite + restart check
#   powershell -File scripts/run-qa.ps1 -OutRoot D:\qa -Scales "1.25,1.5"
#
# Results: <OutRoot>\out\<tag>-results.{json,txt}, screenshots <tag>-*.png,
# recordings <OutRoot>\out\recordings, migration-report.{txt,json}.
param(
	[string]$OutRoot = (Join-Path $env:TEMP 'spindle-studio-qa'),
	[string]$Config = 'RelWithDebInfo',
	# The build folder (scripts/build.ps1 -BuildDir); build\x64 when empty.
	[string]$BuildDir = $env:SPINDLE_BUILD_DIR,
	[int]$RecordSeconds = 10,
	[int]$PerfSeconds = 10,
	[string]$Scales = '',   # e.g. "1.25,1.5" for DPI screenshot runs
	[switch]$Clean
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'qa-chromium-switches.ps1')
$buildRoot = if (-not $BuildDir) { Join-Path $root 'build\x64' } elseif ([System.IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $root $BuildDir }
$bin = Join-Path $buildRoot "rundir\$Config\bin\64bit"
$exe = Join-Path $bin 'spindle-studio.exe'
if (-not (Test-Path $exe)) { throw "Build first: $exe not found (see docs/BUILD.md)." }

if ($Clean -and (Test-Path $OutRoot)) { Remove-Item -Recurse -Force $OutRoot }
New-Item -ItemType Directory -Force -Path $OutRoot | Out-Null

# The migration step scans a copy of the synthetic fixture, so the fixture in
# the repository is never opened by the app under test.
$fixture = Join-Path $OutRoot 'fixture\obs-config'
if (-not (Test-Path $fixture)) {
	New-Item -ItemType Directory -Force -Path (Split-Path $fixture) | Out-Null
	Copy-Item -Recurse (Join-Path $root 'tests\fixtures\obs-config') $fixture
}

function Invoke-Qa([string]$Tag, [string[]]$Steps, [string]$ConfigDir, [string]$OutDir, [double]$Scale = 0) {
	$script = [ordered]@{
		tag = $Tag; steps = $Steps; fixture = $fixture
		recordSeconds = $RecordSeconds; perfSeconds = $PerfSeconds
	}
	$scriptFile = Join-Path $OutRoot "$Tag.json"
	[IO.File]::WriteAllText($scriptFile, ($script | ConvertTo-Json), (New-Object Text.UTF8Encoding $false))
	$qaArgs = @('--config-dir', $ConfigDir, '--qa', $scriptFile, '--qa-out', $OutDir)
	if ($Scale -gt 0) { $qaArgs += @('--scale', $Scale.ToString([Globalization.CultureInfo]::InvariantCulture)) }
	$argLine = (($qaArgs + $SpindleChromiumSwitches) | ForEach-Object { '"' + $_ + '"' }) -join ' '
	# libobs resolves its data and plugin folders relative to the working directory.
	$p = Start-Process -FilePath $exe -ArgumentList $argLine -WorkingDirectory $bin -PassThru -Wait
	$txt = Join-Path $OutDir "$Tag-results.txt"
	if (Test-Path $txt) { Get-Content $txt | Select-String 'PASS|FAIL|SKIP|passed' | ForEach-Object { Write-Host $_.Line } }
	Write-Host "[$Tag] exit code $($p.ExitCode)"
	return $p.ExitCode
}

$cfg = Join-Path $OutRoot 'config'
$out = Join-Path $OutRoot 'out'
$full = @('baseline', 'screens', 'scene-crud', 'scene-switch', 'visibility-transform', 'audio', 'settings',
	'record', 'error-path', 'migration', 'perf-sample', 'persist-write')
$codes = @()
$codes += Invoke-Qa 'run1-100' $full $cfg $out
# Second launch on the same config: values written by persist-write must survive.
$codes += Invoke-Qa 'run2-restart' @('baseline', 'persist-verify') $cfg $out
foreach ($s in ($Scales -split ',' | Where-Object { $_.Trim() } | ForEach-Object { [double]::Parse($_.Trim(), [Globalization.CultureInfo]::InvariantCulture) })) {
	$t = 'dpi-' + ([int]($s * 100))
	$codes += Invoke-Qa $t @('baseline', 'screens') (Join-Path $OutRoot "$t\config") (Join-Path $OutRoot "$t\out") $s
}
if ($codes | Where-Object { $_ -ne 0 }) { exit 1 }
exit 0

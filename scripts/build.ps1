# SPDX-License-Identifier: GPL-2.0-or-later
#
# Configures and builds Spindle Studio against the pinned, unmodified OBS
# Studio checkout in upstream/obs-studio (git submodule, tag 33.0.3).
#
#   powershell -File scripts/build.ps1                 # configure if needed, build
#   powershell -File scripts/build.ps1 -Reconfigure    # force a fresh configure
#   powershell -File scripts/build.ps1 -UpstreamOnly   # unmodified OBS Studio build
#       (for the Stage 4 comparison: the same pinned source with no Spindle
#        injection; only OBS Studio's own network fetches and the virtual camera
#        are switched off by its own CMake options, as in the Spindle build)
#   powershell -File scripts/build.ps1 -BuildDir build\x64-dev
#       (a second build folder, so a copy running from build\x64 keeps its files;
#        the QA scripts take the same -BuildDir, or SPINDLE_BUILD_DIR for all of them)
#
# Output: build\x64\rundir\<Config>\bin\64bit\spindle-studio.exe
#         (-UpstreamOnly: build\x64-upstream\rundir\<Config>\bin\64bit\obs64.exe)
# Requirements: docs/BUILD.md.
param(
	[string]$Config = 'RelWithDebInfo',
	[switch]$Reconfigure,
	[switch]$UpstreamOnly,
	[string]$BuildDir = $env:SPINDLE_BUILD_DIR
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$src = Join-Path $root 'upstream\obs-studio'
# The unmodified upstream build gets its own folder so its cache never
# carries the Spindle Studio injection.
$build = Join-Path $root $(if ($UpstreamOnly) { 'build\x64-upstream' } else { 'build\x64' })
if ($BuildDir -and -not $UpstreamOnly) {
	$build = if ([System.IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $root $BuildDir }
}
$inject = (Join-Path $root 'cmake\spindle-inject.cmake') -replace '\\', '/'

function Invoke-Checked([string]$what, [scriptblock]$cmd) {
	& $cmd
	if ($LASTEXITCODE -ne 0) { throw "$what failed (exit $LASTEXITCODE)" }
}

if (-not (Test-Path (Join-Path $src 'CMakePresets.json'))) {
	Invoke-Checked 'submodule checkout' { git -C $root submodule update --init --recursive --depth 1 }
}

# The upstream checkout must stay unmodified: Spindle Studio is added from
# outside through CMAKE_PROJECT_INCLUDE (see cmake/spindle-inject.cmake).
$dirty = git -C $src status --porcelain --ignore-submodules=dirty
if ($dirty) { Write-Warning "upstream/obs-studio has local changes:`n$dirty" }

$cache = Join-Path $build 'CMakeCache.txt'
# A cache made before a flag above was added is configured again once.
$stale = (-not $UpstreamOnly) -and (Test-Path $cache) -and
	((Select-String -Path $cache -SimpleMatch -Quiet 'ENABLE_SERVICE_UPDATES:BOOL=ON') -or
	 (Select-String -Path $cache -SimpleMatch -Quiet 'COMPAT_URL:STRING=http'))
if ($Reconfigure -or $stale -or -not (Test-Path $cache)) {
	$flags = @('--preset', 'windows-x64', '-B', $build)
	if ($UpstreamOnly) {
		# Stock OBS Studio for the comparison: no update manifests, service list,
		# compatibility list or What's New page fetched from obsproject.com
		# while it is measured, and no virtual camera (it needs the x86 ATL
		# libraries). These are OBS Studio's own options; no source is changed.
		$flags += @('-DENABLE_COMPAT_UPDATES=OFF', '-DENABLE_VIRTUALCAM=OFF', '-DENABLE_SERVICE_UPDATES=OFF',
			'-DCOMPAT_URL=', '-DENABLE_WHATSNEW=OFF')
	} else {
		# VIRTUALCAM needs the x86 ATL libraries; COMPAT_UPDATES would fetch
		# OBS Studio's update manifests. Neither is part of Spindle Studio.
		# SERVICE_UPDATES would make rtmp-services download OBS Studio's
		# service list from obsproject.com every time the module loads.
		# win-capture in OBS 33.0.3 ignores ENABLE_COMPAT_UPDATES and fetches
		# its compatibility list from COMPAT_URL on every load. An empty
		# COMPAT_URL leaves curl a URL with no host, so the request fails
		# before any DNS lookup and the list bundled in data/ is used.
		$flags += @("-DCMAKE_PROJECT_INCLUDE=$inject", '-DENABLE_COMPAT_UPDATES=OFF', '-DENABLE_VIRTUALCAM=OFF',
			'-DENABLE_SERVICE_UPDATES=OFF', '-DCOMPAT_URL=')
	}
	Push-Location $src
	try { Invoke-Checked 'configure' { cmake @flags } } finally { Pop-Location }
}

# Stock OBS Studio is built whole, as its own release builds are: obs64.exe does
# not link the graphics module (libobs-d3d11) or libobs-winrt, which libobs
# loads at run time, so building only its target leaves an obs64.exe that
# cannot start its video.
$targetArgs = if ($UpstreamOnly) { @() } else { @('--target', 'spindle-studio') }
# No lingering MSBuild worker nodes: the nested 32-bit helper build (win-capture)
# otherwise races reused nodes for its log files.
$env:MSBUILDDISABLENODEREUSE = '1'
Invoke-Checked 'build' { cmake --build $build --config $Config @targetArgs --parallel -- '/v:minimal' '/nologo' '/nr:false' }

$exeName = if ($UpstreamOnly) { 'obs64.exe' } else { 'spindle-studio.exe' }
$exe = Join-Path $build "rundir\$Config\bin\64bit\$exeName"
if (-not (Test-Path $exe)) { throw "Build finished but $exe is missing" }
if ($UpstreamOnly) {
	$d3d11 = Join-Path $build "rundir\$Config\bin\64bit\libobs-d3d11.dll"
	if (-not (Test-Path $d3d11)) { throw "Build finished but $d3d11 is missing" }
}
"Built $exe"

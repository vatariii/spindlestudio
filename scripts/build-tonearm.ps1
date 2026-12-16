# SPDX-License-Identifier: GPL-2.0-or-later
#
# Builds Tonearm (GPL-2.0-or-later, a separate project with its own releases)
# against this checkout's libobs and places the module in Spindle Studio's own
# plugin folder:
#
#   build\x64\rundir\<Config>\spindle-plugins\64bit\tonearm.dll
#   build\x64\rundir\<Config>\spindle-plugins\data\tonearm\...
#
# Spindle Studio loads only modules on its allowlist from that folder; it never
# reads OBS Studio's plugin folders. The Tonearm checkout is used read-only:
# the build tree lives under build\tonearm, and the script refuses to continue
# if the checkout has uncommitted changes afterwards that were not there before.
#
#   powershell -File scripts/build-tonearm.ps1 [-TonearmSource <path>] [-Config RelWithDebInfo]
#
# Default source: $env:TONEARM_SOURCE, else "..\Tonearm Workspace\tonearm-media"
# next to this repository.
param(
	[string]$TonearmSource = '',
	[string]$Config = 'RelWithDebInfo',
	# The Spindle Studio build folder (scripts/build.ps1 -BuildDir); build\x64 when empty.
	[string]$BuildDir = $env:SPINDLE_BUILD_DIR
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $TonearmSource) { $TonearmSource = $env:TONEARM_SOURCE }
if (-not $TonearmSource) { $TonearmSource = Join-Path (Split-Path -Parent $root) 'Tonearm Workspace\tonearm-media' }
if (-not (Test-Path (Join-Path $TonearmSource 'CMakeLists.txt'))) {
	throw "Tonearm source not found. Pass -TonearmSource or set TONEARM_SOURCE."
}
$TonearmSource = (Resolve-Path $TonearmSource).Path

$obsBuild = if (-not $BuildDir) { Join-Path $root 'build\x64' } elseif ([System.IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $root $BuildDir }
$libobsDir = Join-Path $obsBuild 'libobs'
$pthreadsDir = Join-Path $obsBuild 'deps\w32-pthreads'
if (-not (Test-Path (Join-Path $libobsDir 'libobsConfig.cmake'))) { throw 'Build Spindle Studio first (scripts/build.ps1).' }
$deps = Get-ChildItem (Join-Path $root 'upstream\obs-studio\.deps') -Directory -Filter 'obs-deps-*-x64' |
	Where-Object { $_.Name -notlike '*qt6*' } | Select-Object -First 1
if (-not $deps) { throw 'obs-deps not found under upstream\obs-studio\.deps.' }
$finders = Join-Path $root 'upstream\obs-studio\cmake\finders'
$cache = Join-Path $obsBuild 'CMakeCache.txt'
$generator = (Select-String -Path $cache -Pattern '^CMAKE_GENERATOR:INTERNAL=(.+)$').Matches[0].Groups[1].Value
# Same compiler toolset as Spindle Studio itself.
$toolsetMatch = Select-String -Path $cache -Pattern '^CMAKE_GENERATOR_TOOLSET:INTERNAL=(.+)$'
$toolset = if ($toolsetMatch) { $toolsetMatch.Matches[0].Groups[1].Value } else { '' }

function Get-TreeState([string]$Dir) {
	$ErrorActionPreference = 'Continue'
	$s = & git -C $Dir status --porcelain 2>$null
	$h = & git -C $Dir rev-parse HEAD 2>$null
	return @{ status = ($s -join "`n"); head = "$h".Trim() }
}
$before = Get-TreeState $TonearmSource

# Each Spindle Studio build folder links its own Tonearm build tree.
$buildDir = if (-not $BuildDir) { Join-Path $root 'build\tonearm' } else { "$obsBuild-tonearm" }
$cacheFile = Join-Path $buildDir 'CMakeCache.txt'
if ($toolset -and (Test-Path $cacheFile) -and -not (Select-String -Path $cacheFile -SimpleMatch "CMAKE_GENERATOR_TOOLSET:INTERNAL=$toolset" -Quiet)) {
	Remove-Item -Recurse -Force $buildDir   # toolset changed: start a fresh build tree
}
$cmakeArgs = @('-S', $TonearmSource, '-B', $buildDir, '-G', $generator, '-A', 'x64')
if ($toolset) { $cmakeArgs += @('-T', $toolset) }
$cmakeArgs += @(
	"-Dlibobs_DIR=$libobsDir", "-Dw32-pthreads_DIR=$pthreadsDir",
	"-DCMAKE_MODULE_PATH=$($finders -replace '\\', '/')",
	"-DCMAKE_PREFIX_PATH=$($deps.FullName -replace '\\', '/')",
	'-DTONEARM_BUILD_TESTS=OFF', '-DTONEARM_BUILD_TOOLS=OFF')
& cmake @cmakeArgs
if ($LASTEXITCODE -ne 0) { throw "Tonearm configure failed ($LASTEXITCODE)." }
& cmake --build $buildDir --config $Config --target tonearm --parallel -- '/v:minimal' '/nologo'
if ($LASTEXITCODE -ne 0) { throw "Tonearm build failed ($LASTEXITCODE)." }

$after = Get-TreeState $TonearmSource
if ($after.status -ne $before.status -or $after.head -ne $before.head) {
	throw 'The Tonearm checkout changed during the build; nothing was installed. Check git status there.'
}

$dll = Join-Path $buildDir "$Config\tonearm.dll"
if (-not (Test-Path $dll)) { throw "tonearm.dll not produced at $dll" }
$rundir = Join-Path $obsBuild "rundir\$Config"
$binOut = Join-Path $rundir 'spindle-plugins\64bit'
$dataOut = Join-Path $rundir 'spindle-plugins\data\tonearm'
New-Item -ItemType Directory -Force -Path $binOut, $dataOut | Out-Null
Copy-Item -Force $dll $binOut
$pdb = Join-Path $buildDir "$Config\tonearm.pdb"
if (Test-Path $pdb) { Copy-Item -Force $pdb $binOut }
Copy-Item -Recurse -Force (Join-Path $TonearmSource 'data\*') $dataOut
# Tonearm's licence travels with the binary.
foreach ($f in @('LICENSE', 'NOTICE.md')) {
	$p = Join-Path $TonearmSource $f
	if (Test-Path $p) { Copy-Item -Force $p (Join-Path $dataOut "tonearm-$f") }
}

$version = (Select-String -Path (Join-Path $TonearmSource 'CMakeLists.txt') -Pattern 'project\(tonearm VERSION ([0-9.]+)').Matches[0].Groups[1].Value
$manifest = [ordered]@{
	module = 'tonearm'
	version = $version
	source_commit = $after.head
	built = (Get-Date).ToString('s')
	config = $Config
	sha256 = (Get-FileHash -Algorithm SHA256 (Join-Path $binOut 'tonearm.dll')).Hash.ToLowerInvariant()
	license = 'GPL-2.0-or-later'
}
[IO.File]::WriteAllText((Join-Path $rundir 'spindle-plugins\tonearm.json'), ($manifest | ConvertTo-Json),
	(New-Object Text.UTF8Encoding $false))
Write-Host "Tonearm $version ($($after.head.Substring(0, [Math]::Min(8, $after.head.Length)))) installed to $binOut"

# SPDX-License-Identifier: GPL-2.0-or-later
#
# Stage 4 comparison with stock OBS Studio 33.0.3 (qualification protocol,
# section 4): the same workloads in Spindle Studio and in a portable copy of OBS
# Studio built from the same pinned source (scripts/build.ps1 -UpstreamOnly), one
# app at a time, both watched from outside by the same telemetry.
#
#   powershell -File scripts/run-qa-bench4.ps1 -OutRoot C:\SpindleQA\s4-bench -Minutes 10
#       [-Workloads 1,2,3] [-Passes 5] [-WarmupSec 120] [-PauseSec 120] [-ThermalWarmupSec 300]
#       [-Order random|alternate] [-Seed n] [-LiquidGlassSource <owner's overlay folder>]
#
#   W1  a 1440p60 test card and a 1 kHz tone; NVENC H.264 1080p60 6000 kbps CBR to a
#       local RTMP listener and NVENC AV1 1440p60 CQP 18 in Hybrid MP4, tracks 1-3.
#   W2  W1, three looping 1080p60 clips, the Liquid Glass overlay at 10 messages a
#       second, a Tonearm source and an alert every 30 s.
#   W3  W2 while the QA GPU load keeps the GPU about 85 % busy: calibrated once with
#       no app running, then the same fixed work per frame (--loops) for both apps.
#
# Spindle Studio runs its QA step s4bench in an isolated config folder. OBS Studio
# runs from <OutRoot>\obs-portable with a configuration written by
# tests/tools/bench/obs_bench.py (never %APPDATA%\obs-studio or the installed OBS)
# and is driven by tests/tools/bench/obs_bench.lua through its own Scripts tool;
# obs-websocket is not used. Both apps get the same Chromium switches, so neither
# browser source engine makes background requests to the internet. Nothing is
# streamed anywhere but the local listener.
#
# Each run lasts WarmupSec (left out of every statistic) plus Minutes measured, and
# PauseSec of rest comes before the next run. First, ThermalWarmupSec of an
# unmeasured Spindle Studio run (W2 when chosen, so it also makes the overlay page and
# encoder settings the OBS Studio runs reuse) brings the machine to temperature.
# Order: -Order random (default) shuffles the workloads of each pass and which app
# goes first in each workload with a seeded generator (-Seed), so a run's place is
# not tied to its app; the plan is written to s4-bench-order.json before the first
# run. -Order alternate is the earlier fixed scheme (pass 1: W1 and W2 Spindle first,
# W3 OBS first; pass 2 the reverse).
# Every recording is decoded in full with ffmpeg right after its run (before the
# cooldown); a recording that decodes without an error is then deleted unless
# -KeepRecordings, since 30 runs of 1440p would fill the disk.
# -NoSpindlePreview (with -SpindleOnly only) pauses Spindle Studio's preview, as its toggle
# does, to measure what drawing it costs; diagnostics, never part of a comparison.
# -SpindleOnly runs only the Spindle Studio half, for diagnostics; the comparison is
# then incomplete by design. -StopIfRunning takes process name patterns, separated
# by commas: the comparison refuses to start, and stops before the next run, while one
# is running (for example a game that would compete for the machine).
# The protocol needs five valid pairs per workload (-Passes 5, the default); with
# fewer, every gate of that workload is NOT QUALIFYING. The script exits 0 only when
# every gate of every workload passed and no owner file changed; the last line
# names the verdict per workload.
# Results: <OutRoot>\s4-bench-summary.md / .json, and one folder per run.
param(
	[string]$OutRoot = 'C:\SpindleQA\s4-bench',
	[string]$Config = 'RelWithDebInfo',
	[string]$BuildDir = 'build/x64-dev',
	[string]$UpstreamDir = 'build/x64-upstream',
	[string]$FFmpeg = '',
	[double]$Minutes = 10,
	[string]$Workloads = '1,2,3',
	[int]$Passes = 5,
	[int]$PauseSec = 120,
	[int]$WarmupSec = 120,
	[int]$ThermalWarmupSec = 300,
	[ValidateSet('random', 'alternate')][string]$Order = 'random',
	[int]$Seed = 20261216,
	[switch]$KeepRecordings,
	[switch]$SpindleOnly,
	[switch]$NoSpindlePreview,
	[double]$GpuTarget = 85,
	[int]$Calibrate = 60,
	[string]$LiquidGlassSource = '',
	[int]$RtmpPort = 19390,
	[string]$StopIfRunning = ''
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'qa-chromium-switches.ps1')
. (Join-Path $PSScriptRoot 'qa-owner-files.ps1')
$abs = { param($p) if ([System.IO.Path]::IsPathRooted($p)) { $p } else { Join-Path $root $p } }
$bin = Join-Path (& $abs $BuildDir) "rundir\$Config\bin\64bit"
$exe = Join-Path $bin 'spindle-studio.exe'
$obsRun = Join-Path (& $abs $UpstreamDir) "rundir\$Config"
if (-not (Test-Path $exe)) { throw "Build Spindle Studio first: $exe not found." }
if (-not (Test-Path (Join-Path $obsRun 'bin\64bit\obs64.exe'))) { throw "Build stock OBS Studio first (scripts/build.ps1 -UpstreamOnly): $obsRun" }
# libobs loads its graphics module at run time; a build of only the obs-studio
# target lacks it, and OBS Studio then stops at "Failed to initialize video".
if (-not (Test-Path (Join-Path $obsRun 'bin\64bit\libobs-d3d11.dll'))) { throw "Stock OBS Studio has no graphics module; build it again with scripts/build.ps1 -UpstreamOnly: $obsRun" }
$plugins = Join-Path (& $abs $BuildDir) "rundir\$Config\spindle-plugins"
if (-not (Test-Path (Join-Path $plugins '64bit\tonearm.dll'))) { throw "Build Tonearm first (scripts/build-tonearm.ps1)." }
$wl = @($Workloads -split ',' | ForEach-Object { [int]$_.Trim() } | Where-Object { $_ -ge 1 -and $_ -le 3 } | Sort-Object -Unique)
if ($Minutes -le 0 -or $WarmupSec -lt 0 -or $PauseSec -lt 0 -or $ThermalWarmupSec -lt 0) { throw 'Minutes must be positive; WarmupSec, PauseSec and ThermalWarmupSec not negative.' }
# What each app runs for: the warm-up and then the measured minutes.
$runMinutes = $Minutes + $WarmupSec / 60.0
if (($wl | Where-Object { $_ -ge 2 }) -and -not $LiquidGlassSource) { throw 'W2 and W3 need -LiquidGlassSource (the overlay folder).' }
if ($NoSpindlePreview -and -not $SpindleOnly) { throw '-NoSpindlePreview is a diagnostic: use it with -SpindleOnly.' }

if (-not $FFmpeg) {
	$cmd = Get-Command ffmpeg.exe -ErrorAction SilentlyContinue
	if ($cmd) { $FFmpeg = $cmd.Source }
	else {
		$found = Get-ChildItem (Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Packages') -Recurse -Filter ffmpeg.exe -ErrorAction SilentlyContinue | Select-Object -First 1
		if ($found) { $FFmpeg = $found.FullName }
	}
}
if (-not $FFmpeg -or -not (Test-Path $FFmpeg)) { throw 'ffmpeg.exe not found; pass -FFmpeg.' }
$FFprobe = Join-Path (Split-Path $FFmpeg) 'ffprobe.exe'
$smi = (Get-Command nvidia-smi.exe -ErrorAction SilentlyContinue).Source
$python = (Get-Command python.exe -ErrorAction SilentlyContinue).Source
if (-not $python) { throw 'python.exe not found.' }
$benchPy = Join-Path $root 'tests\tools\bench\obs_bench.py'
$procmonPy = Join-Path $root 'tests\tools\bench\procmon.py'
$lua = Join-Path $root 'tests\tools\bench\obs_bench.lua'
# Chromium inside obs-browser takes its switches from the app's own command line;
# stock OBS Studio gets the same ones, so neither browser engine contacts Google.
$browserSwitches = $SpindleChromiumSwitches

$stopPatterns = @($StopIfRunning -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ })
function Get-BusyProcess { @(Get-Process -ErrorAction SilentlyContinue | Where-Object { $n = $_.ProcessName; $stopPatterns | Where-Object { $n -like $_ } }) }
$busy = Get-BusyProcess
if ($busy.Count) { throw "$($busy[0].ProcessName) is running; the comparison would compete with it. Start it later." }
New-Item -ItemType Directory -Force -Path $OutRoot | Out-Null
$media = Join-Path $OutRoot 'media'
New-Item -ItemType Directory -Force -Path $media | Out-Null

# --- what must not change -------------------------------------------------------------------
$studioData = Join-Path $env:APPDATA 'Vatari\Spindle Studio'
$obsData = Join-Path $env:APPDATA 'obs-studio'
$hookDir = Join-Path $env:ProgramData 'obs-studio-hook'
function Get-Hashes {
	$h = [ordered]@{}
	$files = @()
	if (Test-Path $obsData) {
		# Every file under basic\ and global.ini; service.json (the stream key) and its
		# copies are skipped by name, never read or hashed (qa-owner-files.ps1).
		$files += Get-QaObsOwnerFiles $obsData
	}
	if (Test-Path $studioData) {
		$files += Get-ChildItem (Join-Path $studioData 'collections') -File -Filter *.json -ErrorAction SilentlyContinue
		$files += Get-ChildItem $studioData -File -Filter 'settings.json' -ErrorAction SilentlyContinue
	}
	if (Test-Path $hookDir) { $files += Get-ChildItem $hookDir -File -ErrorAction SilentlyContinue }
	foreach ($f in $files) { $h[$f.FullName] = (Get-FileHash -Algorithm SHA256 $f.FullName).Hash }
	return $h
}
$before = Get-Hashes

# --- generated media (no third-party content) ------------------------------------------------
function Invoke-FF([string[]]$FfArgs) {
	$p = Start-Process -FilePath $FFmpeg -ArgumentList (($FfArgs | ForEach-Object { '"' + $_ + '"' }) -join ' ') -NoNewWindow -Wait -PassThru -RedirectStandardError (Join-Path $OutRoot 'ffmpeg-gen.log')
	if ($p.ExitCode -ne 0) { throw "ffmpeg failed: $($FfArgs -join ' ')" }
}
$card = Join-Path $media 'card-1440p.png'
if (-not (Test-Path $card)) { Invoke-FF @('-y', '-f', 'lavfi', '-i', 'smptehdbars=s=2560x1440', '-frames:v', '1', $card) }
$tone = Join-Path $media 'tone-1khz.wav'
if (-not (Test-Path $tone)) { Invoke-FF @('-y', '-f', 'lavfi', '-i', 'sine=frequency=1000:sample_rate=48000:duration=30', '-ac', '2', $tone) }
$clipSources = @('testsrc2=s=1920x1080:r=60:d=30', 'gradients=s=1920x1080:r=60:d=30:speed=0.02',
	'life=s=1920x1080:r=60:mold=10:ratio=0.1:death_color=#202040:life_color=#80c0ff,trim=duration=30')
$clips = @()
for ($i = 0; $i -lt 3; $i++) {
	$c = Join-Path $media ("clip-{0}-1080p60.mp4" -f ($i + 1))
	if (-not (Test-Path $c)) {
		Invoke-FF @('-y', '-f', 'lavfi', '-i', $clipSources[$i], '-an', '-c:v', 'libx264', '-preset', 'medium', '-crf', '20',
			'-g', '120', '-pix_fmt', 'yuv420p', '-movflags', '+faststart', $c)
	}
	$clips += $c
}
# The alert pack of the Stage 3/4 sync checks: a white box and a 1 kHz tone.
$syncPack = Join-Path $media 'sync-pack'
$syncVideo = Join-Path $syncPack 'Visuals\01_Follow_Sync.webm'
$syncSound = Join-Path $syncPack 'Audio\01_Follow_Sync.wav'
if (-not (Test-Path $syncSound)) {
	New-Item -ItemType Directory -Force -Path (Split-Path $syncVideo), (Split-Path $syncSound) | Out-Null
	$on = 'between(t,1,1.299)+between(t,2.5,2.799)'
	$toneExpr = "aevalsrc=exprs='0.5*sin(2*PI*1000*t)*(between(t,1,1.3)+between(t,2.5,2.8))':s=48000:d=4"
	Invoke-FF @('-y', '-f', 'lavfi', '-i', 'color=c=black@0.0:s=1280x768:r=30:d=4,format=rgba',
		'-f', 'lavfi', '-i', 'color=c=white:s=640x384:r=30:d=4',
		'-filter_complex', "[0][1]overlay=x=320:y=192:enable='$on':format=auto,format=yuva420p",
		'-c:v', 'libvpx-vp9', '-pix_fmt', 'yuva420p', '-auto-alt-ref', '0', '-b:v', '1M', $syncVideo)
	Invoke-FF @('-y', '-f', 'lavfi', '-i', $toneExpr, '-ac', '2', $syncSound)
}

# --- the portable stock OBS Studio ---------------------------------------------------------------
$portable = Join-Path $OutRoot 'obs-portable'
# robocopy: exit codes below 8 are success. The copy's own config folder is kept out.
& robocopy $obsRun $portable /MIR /XD (Join-Path $portable 'config') /NFL /NDL /NJH /NJS /NP | Out-Null
if ($LASTEXITCODE -ge 8) { throw "copying stock OBS Studio failed (robocopy $LASTEXITCODE)" }
# Tonearm, the one third-party module of the workloads: the build Spindle Studio loads.
New-Item -ItemType Directory -Force -Path (Join-Path $portable 'obs-plugins\64bit'), (Join-Path $portable 'data\obs-plugins\tonearm') | Out-Null
Copy-Item -Force (Join-Path $plugins '64bit\tonearm.dll') (Join-Path $portable 'obs-plugins\64bit\tonearm.dll')
& robocopy (Join-Path $plugins 'data\tonearm') (Join-Path $portable 'data\obs-plugins\tonearm') /MIR /NFL /NDL /NJH /NJS /NP | Out-Null
if ($LASTEXITCODE -ge 8) { throw "copying Tonearm's data failed (robocopy $LASTEXITCODE)" }
# Two stock modules stay out of the copy. win-capture copies its game-capture hook
# into %ProgramData%\obs-studio-hook (the installed OBS Studio's) whenever its own
# build is newer, and may add Vulkan layer registry keys; Spindle Studio guards that
# path and stock OBS Studio does not. obs-websocket would open a listening socket.
# No workload uses either (no capture sources, no remote control).
# Core modules live in core\<name>\<name>.dll and libobs loads them in a fixed order,
# stopping at the first one whose file is missing (libobs/obs-core-modules-loader-win.c):
# without win-capture or obs-websocket, rtmp-services, obs-x264 and win-wasapi would not
# load either. So each module left out keeps an empty file in its place: libobs finds
# it, reads no PE header from it, logs "not an OBS plugin" and moves on. Nothing loads it.
$removedModules = @()
foreach ($m in @('win-capture', 'obs-websocket')) {
	$dir = Join-Path $portable "core\$m"
	if (Test-Path $dir) { Remove-Item -LiteralPath $dir -Recurse -Force; $removedModules += $m }
	New-Item -ItemType Directory -Force -Path $dir | Out-Null
	New-Item -ItemType File -Force -Path (Join-Path $dir "$m.dll") | Out-Null
}
foreach ($m in @('win-capture', 'obs-websocket')) {
	$left = @(Get-ChildItem $portable -Recurse -Filter "$m.dll" -ErrorAction SilentlyContinue | Where-Object { $_.Length -gt 0 })
	if ($left.Count) { throw "$m is still in the portable copy." }
}
$hookHelpers = @(Get-ChildItem $portable -Recurse -Include 'graphics-hook*.dll', 'inject-helper*.exe', 'get-graphics-offsets*.exe' -ErrorAction SilentlyContinue)
if ($hookHelpers.Count) { throw 'game-capture helpers are still in the portable copy.' }
$obsExe = Join-Path $portable 'bin\64bit\obs64.exe'
$obsVersion = (Get-Item $obsExe).VersionInfo.ProductVersion

# --- the GPU load ---------------------------------------------------------------------------------
$gpuExe = Join-Path $root 'build\qa-tools\gpuload\Release\gpuload.exe'
if (-not (Test-Path (Join-Path $root 'build\qa-tools\gpuload\CMakeCache.txt'))) {
	& cmake -S (Join-Path $root 'tests\tools\gpuload') -B (Join-Path $root 'build\qa-tools\gpuload') -G 'Visual Studio 18 2026' -A x64 | Out-Null
}
& cmake --build (Join-Path $root 'build\qa-tools\gpuload') --config Release -- '/v:minimal' '/nologo' | Out-Null
if ($LASTEXITCODE -ne 0 -or -not (Test-Path $gpuExe)) { throw 'gpuload did not build.' }
$gpuLoops = 0
if ($wl -contains 3) {
	$calib = Join-Path $OutRoot 'gpuload-calibration.json'
	$p = Start-Process -FilePath $gpuExe -ArgumentList @('--target', $GpuTarget.ToString([Globalization.CultureInfo]::InvariantCulture),
		'--calibrate', $Calibrate, '--seconds', ($Calibrate + 15), '--cap', 99, '--report', "`"$calib`"") -PassThru -Wait
	$gpuLoops = [int](Get-Content $calib -Raw | ConvertFrom-Json).finalLoops
	if ($gpuLoops -le 0) { throw 'GPU load calibration failed.' }
	Write-Host "GPU load calibrated with no app running: $gpuLoops loops per frame for $GpuTarget %."
}

# --- helpers ---------------------------------------------------------------------------------------
Add-Type -Namespace SpindleQa -Name Win -MemberDefinition '[DllImport("user32.dll")] public static extern bool ShowWindow(System.IntPtr h, int cmd);'
function Start-Telemetry([int]$TargetPid, [string]$Dir, [string[]]$Exclude) {
	$stopFile = Join-Path $Dir 'telemetry.stop'
	Remove-Item -LiteralPath $stopFile -Force -ErrorAction SilentlyContinue
	$a = @('-I', "`"$procmonPy`"", '--pid', $TargetPid, '--out', "`"$(Join-Path $Dir 'procmon.jsonl')`"", '--every', 2, '--stop-file', "`"$stopFile`"")
	foreach ($x in $Exclude) { $a += @('--exclude', $x) }
	$pm = Start-Process -FilePath $python -ArgumentList $a -PassThru -WindowStyle Hidden
	return [pscustomobject]@{ procmon = $pm; stop = $stopFile; gpuCsv = (Join-Path $Dir 'gpu.csv') }
}
function Write-GpuRow([string]$Csv) {
	if (-not $smi) { return }
	if (-not (Test-Path $Csv)) { [IO.File]::WriteAllText($Csv, "timestamp,tempC,gpuPct,encPct,powerW,clockMHz,memMiB,fanPct,reasons`n") }
	$row = "$(& $smi '--query-gpu=timestamp,temperature.gpu,utilization.gpu,utilization.encoder,power.draw,clocks.gr,memory.used,fan.speed,clocks_event_reasons.active' --format=csv,noheader,nounits 2>$null | Select-Object -First 1)".Trim()
	if ($row) { [IO.File]::AppendAllText($Csv, (($row -split ',\s*') -join ',') + "`n") }
}
function Start-GpuLoad([string]$Dir) {
	if ($gpuLoops -le 0) { return $null }
	$stopFile = Join-Path $Dir 'gpuload.stop'
	$a = @('--target', $GpuTarget.ToString([Globalization.CultureInfo]::InvariantCulture), '--loops', $gpuLoops, '--cap', 99, '--fps', 60,
		'--seconds', [int]($script:currentRunMinutes * 60 + 900), '--stop-file', "`"$stopFile`"", '--parent', $PID, '--report', "`"$(Join-Path $Dir 'gpuload.json')`"")
	$p = Start-Process -FilePath $gpuExe -ArgumentList $a -PassThru
	Start-Sleep -Seconds 5
	return [pscustomobject]@{ proc = $p; stop = $stopFile }
}
function Stop-ByFile($h, [int]$WaitMs = 30000) {
	if (-not $h) { return }
	New-Item -ItemType File -Force -Path $h.stop | Out-Null
	$p = if ($h.PSObject.Properties['proc']) { $h.proc } else { $h.procmon }
	if ($p -and -not $p.WaitForExit($WaitMs)) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
}
function Get-Probe([string]$Dir) {
	$rec = Get-ChildItem -LiteralPath $Dir -File -Filter *.mp4 -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1
	if (-not $rec) { return @{ found = $false } }
	$j = & $FFprobe -v error -show_entries 'format=duration,size,bit_rate:stream=index,codec_type,codec_name,width,height,r_frame_rate,pix_fmt,color_range,color_space,sample_rate,channels' -of json $rec.FullName | ConvertFrom-Json
	return @{ found = $true; file = $rec.Name; sizeMB = [Math]::Round($rec.Length / 1MB, 1); format = $j.format; streams = $j.streams }
}
# Decodes every stream of the newest recording in $Dir to nothing: a recording that is
# cut short or corrupt shows up as an ffmpeg error or a non-zero exit. -Discard deletes
# a recording that decoded cleanly (or, for the unmeasured warm-up, any recording).
function Test-Recording([string]$Dir, [string]$Work, [switch]$Discard, [switch]$NoDecode) {
	$rec = Get-ChildItem -LiteralPath $Dir -File -Filter *.mp4 -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1
	if (-not $rec) { return @{ checked = $false; reason = 'no recording' } }
	$res = [ordered]@{ checked = $false; file = $rec.Name; sizeMB = [Math]::Round($rec.Length / 1MB, 1) }
	if (-not $NoDecode) {
		$prog = Join-Path $Work 'decode-progress.txt'
		$errFile = Join-Path $Work 'decode-errors.txt'
		$sw = [Diagnostics.Stopwatch]::StartNew()
		$p = Start-Process -FilePath $FFmpeg -PassThru -Wait -WindowStyle Hidden -RedirectStandardError $errFile -ArgumentList (
			@('-hide_banner', '-nostdin', '-nostats', '-v', 'error', '-progress', ('"' + $prog + '"'), '-i', ('"' + $rec.FullName + '"'),
				'-map', '0', '-f', 'null', '-') -join ' ')
		$errs = @(Get-Content -LiteralPath $errFile -ErrorAction SilentlyContinue | Where-Object { $_.Trim() })
		$frames = $null
		$fl = @(Get-Content -LiteralPath $prog -ErrorAction SilentlyContinue | Where-Object { $_ -match '^frame=(\d+)' })
		if ($fl.Count) { $frames = [int]($fl[-1] -replace '^frame=', '') }
		$res['checked'] = $true
		$res['exitCode'] = $p.ExitCode
		$res['errorLines'] = $errs.Count
		$res['firstErrors'] = @($errs | Select-Object -First 5)
		$res['videoFrames'] = $frames
		$res['decodeSec'] = [Math]::Round($sw.Elapsed.TotalSeconds, 1)
		$res['ok'] = ($p.ExitCode -eq 0 -and $errs.Count -eq 0 -and $frames -gt 0)
	}
	if ($Discard -and -not $KeepRecordings -and ($NoDecode -or $res['ok'])) {
		Remove-Item -LiteralPath $rec.FullName -Force
		$res['deleted'] = $true
	}
	return $res
}

$summaries = @()
$runIndex = 0
$currentRunMinutes = $runMinutes
# One run of one app. -Prime: the unmeasured thermal warm-up (Spindle Studio only),
# kept out of the comparison.
function Invoke-Run([string]$App, [int]$W, [int]$Pass, [int]$Slot = 0, [switch]$Prime) {
	$name = if ($Prime) { "prime-{0}-w{1}" -f $App, $W } else { "w{0}-{1}-p{2}" -f $W, $App, $Pass }
	$dir = Join-Path $OutRoot $name
	$script:currentRunMinutes = if ($Prime) { [Math]::Max(1.0, $ThermalWarmupSec / 60.0) } else { $runMinutes }
	$runMin = $script:currentRunMinutes
	if (Test-Path $dir) { Remove-Item -Recurse -Force $dir }
	New-Item -ItemType Directory -Force -Path $dir | Out-Null
	if ($script:runIndex++ -gt 0) { Write-Host "  pause $PauseSec s"; Start-Sleep -Seconds $PauseSec }
	$busy = Get-BusyProcess
	if ($busy.Count) { throw "$($busy[0].ProcessName) started; stopping the comparison." }
	$csv = Join-Path $dir 'gpu.csv'
	Write-GpuRow $csv
	$load = if ($W -eq 3) { Start-GpuLoad $dir } else { $null }
	$run = [ordered]@{ app = $App; workload = $W; pass = $Pass; minutes = $Minutes; warmupSec = $WarmupSec; runMinutes = $runMin
		prime = [bool]$Prime; seq = $script:runIndex; slot = $Slot; gpuCsv = $csv; procmon = (Join-Path $dir 'procmon.jsonl') }
	$timeout = [int]($runMin * 60 + 600)
	if ($App -eq 'spindle') {
		$cfg = Join-Path $dir 'config'
		$out = Join-Path $dir 'out'
		New-Item -ItemType Directory -Force -Path $out | Out-Null
		$script = [ordered]@{
			tag = "s4bench-w$W-p$Pass"; steps = @('baseline', 's4bench'); fixture = (Join-Path $root 'tests\fixtures\obs-config')
			benchWorkload = $W; benchMinutes = $runMin; benchCard = $card; benchTone = $tone; benchClips = $clips
			syncPack = $syncPack; alertEverySec = 30; rtmpPort = $RtmpPort; ffmpeg = $FFmpeg
		}
		if ($LiquidGlassSource) { $script['lgmSource'] = $LiquidGlassSource }
		if ($NoSpindlePreview) { $script['benchPreview'] = $false }
		$scriptFile = Join-Path $dir 'qa-script.json'
		[IO.File]::WriteAllText($scriptFile, ($script | ConvertTo-Json), (New-Object Text.UTF8Encoding $false))
		$argLine = ((@('--config-dir', $cfg, '--qa', $scriptFile, '--qa-out', $out) + $browserSwitches) | ForEach-Object { '"' + $_ + '"' }) -join ' '
		$p = Start-Process -FilePath $exe -ArgumentList $argLine -WorkingDirectory $bin -PassThru
		# Spindle Studio starts its RTMP listener as a child: the harness's, not the app's.
		$tel = Start-Telemetry $p.Id $dir @('ffmpeg.exe')
		$t0 = Get-Date
		while (-not $p.HasExited) {
			Start-Sleep -Seconds 5
			Write-GpuRow $csv
			if (((Get-Date) - $t0).TotalSeconds -gt $timeout) { Stop-Process -Id $p.Id -Force; $run['notes'] = 'timed out'; break }
		}
		Stop-ByFile $tel
		$run['samples'] = Join-Path $out "s4-bench-w$W-samples.jsonl"
		$benchJson = Join-Path $out "s4-bench-w$W.json"
		$run['result'] = if (Test-Path $benchJson) { Get-Content $benchJson -Raw | ConvertFrom-Json } else { $null }
		$log = Get-ChildItem (Join-Path $cfg 'logs') -File -Filter *.txt -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1
		if ($log) { $run['log'] = $log.FullName }
		$run['probe'] = Get-Probe (Join-Path $out "bench-recording-w$W")
		$run['decode'] = Test-Recording (Join-Path $out "bench-recording-w$W") $dir -Discard -NoDecode:$Prime
		$run['exitCode'] = $p.ExitCode
		if ($benchJson -and (Test-Path $benchJson)) { $script:lastSpindleBench[$W] = $benchJson }
	} else {
		$spBench = $script:lastSpindleBench[$W]
		if (-not $spBench) { $spBench = $script:lastSpindleBench[2] }
		if (-not $spBench) { $spBench = @($script:lastSpindleBench.Values)[0] }
		if (-not $spBench) { throw "OBS W$W needs a Spindle Studio bench result first (its encoders and overlay page)." }
		$spJson = Get-Content $spBench -Raw | ConvertFrom-Json
		$recDir = Join-Path $dir 'recording'
		$done = Join-Path $dir 'obs-done.json'
		$spec = [ordered]@{
			portable = $portable; spindleBench = $spBench; workload = $W; minutes = $runMin; card = $card; tone = $tone
			clips = $clips; alertVideo = $syncVideo; alertSound = $syncSound; rtmpPort = $RtmpPort
			throwawayKey = ('spindle-qa-bench-' + [guid]::NewGuid().ToString('N')); recordingDir = $recDir
			samples = (Join-Path $dir 'obs-samples.jsonl'); done = $done; lua = $lua; alertEverySec = 30; streamKbps = 6000
		}
		if ($W -ge 2) {
			$page = if ($spJson.overlayPage) { $spJson.overlayPage } else { (Get-Content $script:lastSpindleBench[2] -Raw | ConvertFrom-Json).overlayPage }
			$spec['overlayPage'] = $page
		}
		$specFile = Join-Path $dir 'obs-spec.json'
		[IO.File]::WriteAllText($specFile, ($spec | ConvertTo-Json), (New-Object Text.UTF8Encoding $false))
		$prep = & $python -I $benchPy prepare --spec $specFile --out (Join-Path $dir 'obs-prepare.json')
		if ($LASTEXITCODE -ne 0) { throw "obs_bench.py prepare failed: $prep" }
		$prepJson = Get-Content (Join-Path $dir 'obs-prepare.json') -Raw | ConvertFrom-Json
		# The local RTMP listener, as Spindle Studio's QA step starts it.
		$listener = Start-Process -FilePath $FFmpeg -PassThru -WindowStyle Hidden -RedirectStandardError (Join-Path $dir 'rtmp-listener.log') -ArgumentList (
			@('-hide_banner', '-loglevel', 'info', '-stats_period', '30', '-timeout', '120', '-listen', '1', '-i', "rtmp://127.0.0.1:$RtmpPort/live/qa",
				'-map', '0', '-c', 'copy', '-f', 'null', '-') -join ' ')
		Start-Sleep -Seconds 2
		$env:OBS_PLUGINS_PATH = $null; $env:OBS_PLUGINS_DATA_PATH = $null
		$argLine = (@($prepJson.args) + $browserSwitches) -join ' '
		$p = Start-Process -FilePath $prepJson.exe -ArgumentList $argLine -WorkingDirectory (Split-Path $prepJson.exe) -PassThru
		$tel = Start-Telemetry $p.Id $dir @()
		$t0 = Get-Date
		$maximized = $false
		while (-not (Test-Path $done) -and -not $p.HasExited) {
			Start-Sleep -Seconds 5
			Write-GpuRow $csv
			if (-not $maximized) {
				$p.Refresh()
				if ($p.MainWindowHandle -ne [IntPtr]::Zero) { [void][SpindleQa.Win]::ShowWindow($p.MainWindowHandle, 3); $maximized = $true }
			}
			if (((Get-Date) - $t0).TotalSeconds -gt $timeout) { $run['notes'] = 'timed out'; break }
			# The script samples every 10 s once the outputs run; nothing after three
			# minutes means OBS Studio stopped before that (an error dialog, say).
			if (((Get-Date) - $t0).TotalSeconds -gt 180 -and -not (Test-Path $spec.samples)) { $run['notes'] = 'timed out: no samples after 3 minutes'; break }
		}
		Start-Sleep -Seconds 2
		if (-not $p.HasExited) {
			[void]$p.CloseMainWindow()
			if (-not $p.WaitForExit(60000)) { Stop-Process -Id $p.Id -Force; $run['notes'] = (@($run['notes'], 'closed by force') -join '; ').Trim('; ') }
		}
		Stop-ByFile $tel
		if (-not $listener.WaitForExit(30000)) { Stop-Process -Id $listener.Id -Force -ErrorAction SilentlyContinue }
		$run['samples'] = $spec.samples
		$run['result'] = if (Test-Path $done) { Get-Content $done -Raw | ConvertFrom-Json } else { $null }
		$log = Get-ChildItem (Join-Path $prepJson.config 'logs') -File -Filter *.txt -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1
		if ($log) { Copy-Item $log.FullName (Join-Path $dir 'obs-log.txt'); $run['log'] = (Join-Path $dir 'obs-log.txt') }
		$run['probe'] = Get-Probe $recDir
		$run['decode'] = Test-Recording $recDir $dir -Discard
		$run['exitCode'] = $p.ExitCode
		$run['obsVersion'] = $obsVersion
		$run['notes'] = (@($run['notes'], ('modules left out of the stock copy: ' + ($removedModules -join ', '))) |
			Where-Object { $_ }) -join '; '
	}
	Stop-ByFile $load
	if ($load) { $run['gpuload'] = Get-Content (Join-Path $dir 'gpuload.json') -Raw -ErrorAction SilentlyContinue | ConvertFrom-Json }
	$runFile = Join-Path $dir 'run.json'
	[IO.File]::WriteAllText($runFile, ($run | ConvertTo-Json -Depth 8), (New-Object Text.UTF8Encoding $false))
	if ($Prime) {
		Write-Host ("  thermal warm-up done ({0})" -f $(if ($run['result']) { 'Spindle Studio bench result kept for the OBS Studio runs' } else { 'no result' }))
		return
	}
	& $python -I $benchPy summarize --run $runFile --out (Join-Path $dir 'summary.json') | Out-Null
	if ($LASTEXITCODE -ne 0) { throw "summarize failed for $dir" }
	$script:summaries += (Join-Path $dir 'summary.json')
	$s = Get-Content (Join-Path $dir 'summary.json') -Raw | ConvertFrom-Json
	if ($s.valid -eq $false) {
		Write-Host ("  W{0} {1,-7} pass {2}: LEFT OUT: {3}" -f $W, $App, $Pass, (@($s.problems) -join '; '))
	} else {
		Write-Host ("  W{0} {1,-7} pass {2}: fps {3} render {4} ms lagged {5} % cpu {6} % private {7} MB" -f $W, $App, $Pass,
			$s.fps.mean, $s.renderMs.mean, $s.renderLagPct, $s.cpuPct.mean, $s.privateMB.mean)
	}
}

$lastSpindleBench = @{}
# The plan, decided before the first run.
$rng = New-Object System.Random $Seed
$plan = @()
for ($pass = 1; $pass -le $Passes; $pass++) {
	$ws = @($wl)
	if ($Order -eq 'random') {
		for ($i = $ws.Count - 1; $i -gt 0; $i--) { $j = $rng.Next($i + 1); $t = $ws[$i]; $ws[$i] = $ws[$j]; $ws[$j] = $t }
	}
	foreach ($w in $ws) {
		if ($Order -eq 'random') { $spindleFirst = $rng.Next(2) -eq 0 }
		else {
			$spindleFirst = ($w -ne 3)
			if ($pass % 2 -eq 0) { $spindleFirst = -not $spindleFirst }
		}
		$plan += [pscustomobject]@{ pass = $pass; workload = $w; first = $(if ($spindleFirst) { 'spindle' } else { 'obs' }) }
	}
}
[IO.File]::WriteAllText((Join-Path $OutRoot 's4-bench-order.json'), ([ordered]@{ order = $Order; seed = $Seed; passes = $Passes
	minutes = $Minutes; warmupSec = $WarmupSec; pauseSec = $PauseSec; thermalWarmupSec = $ThermalWarmupSec; plan = $plan } | ConvertTo-Json -Depth 4),
	(New-Object Text.UTF8Encoding $false))
Write-Host ("Plan ({0}, seed {1}): {2}" -f $Order, $Seed, (($plan | ForEach-Object { "p$($_.pass) W$($_.workload) $($_.first) first" }) -join ', '))

if ($ThermalWarmupSec -gt 0) {
	$primeW = if (@($wl | Where-Object { $_ -ge 2 }).Count) { 2 } else { $wl[0] }
	Write-Host "Thermal warm-up: Spindle Studio W$primeW for $ThermalWarmupSec s, not measured..."
	Invoke-Run 'spindle' $primeW 0 -Prime
}
foreach ($step in $plan) {
	$w = $step.workload
	$apps = if ($step.first -eq 'spindle') { @('spindle', 'obs') } else { @('obs', 'spindle') }
	# OBS Studio reuses a Spindle Studio result (encoder settings, overlay page): with
	# no thermal warm-up, a workload with none yet starts with Spindle Studio.
	if ($apps[0] -eq 'obs' -and -not $lastSpindleBench.Count) {
		$apps = @('spindle', 'obs')
		Write-Host "  W$w pass $($step.pass): Spindle Studio first (OBS Studio needs a Spindle Studio result)"
	}
	if ($SpindleOnly) { $apps = @('spindle') }
	for ($i = 0; $i -lt $apps.Count; $i++) {
		Write-Host ("W{0} {1} (pass {2}) for {3} min, {4} s of it warm-up..." -f $w, $apps[$i], $step.pass, $runMinutes, $WarmupSec)
		Invoke-Run $apps[$i] $w $step.pass -Slot ($i + 1)
	}
}

$after = Get-Hashes
# Both ways: a file added, removed or changed.
$owner = Compare-QaOwnerHashes $before $after
$changed = @($owner.changed | ForEach-Object { "changed $_" }) + @($owner.removed | ForEach-Object { "removed $_" }) +
	@($owner.added | ForEach-Object { "added $_" })
& $python -I $benchPy compare --plan (Join-Path $OutRoot 's4-bench-order.json') --summaries $summaries --out (Join-Path $OutRoot 's4-bench-summary.json') --markdown (Join-Path $OutRoot 's4-bench-summary.md') | Out-Host
$compareCode = $LASTEXITCODE
$verdict = ''
$summaryJson = Join-Path $OutRoot 's4-bench-summary.json'
if (Test-Path $summaryJson) { $verdict = (Get-Content $summaryJson -Raw | ConvertFrom-Json).verdict }
if (-not $verdict) { $verdict = 'no verdict written' }
Write-Host ("ownerFilesUnchanged: {0} ({1} files)" -f $(if ($changed.Count) { 'CHANGED: ' + ($changed -join ', ') } else { 'OK' }), $before.Count)
# compare exits 3 when a gate is FAIL, n/a or NOT QUALIFYING (fewer than five valid
# pairs), 2 when every gate passed but a run was left out, 0 only when all passed.
$state = switch ($compareCode) {
	0 { 'ALL GATES PASS' }
	2 { 'INCOMPLETE (runs left out, listed above)' }
	3 { 'NOT ALL GATES PASS' }
	default { "FAILED (compare exit $compareCode)" }
}
Write-Host "comparison: $state - $verdict"
# The same rule as every other runner: no owner file seen at all is not ok either.
if (-not $owner.ok -or $compareCode -ne 0) { exit 1 }

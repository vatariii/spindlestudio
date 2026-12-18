# SPDX-License-Identifier: GPL-2.0-or-later
#
# Stage 4 active soak (qualification protocol, section 3): Spindle Studio on air
# for -Minutes with the studio preset (1080p60 H.264 to a local RTMP listener and
# 1440p60 AV1 Hybrid MP4 with three tracks), a real window capture of a
# calibrated GPU load, generated media, TEST events, alerts, armed automation
# against a fixture outlet and, when -LiquidGlassSource is given, the Liquid
# Glass overlay. Runs against an isolated config folder; nothing reaches Twitch,
# a player or any computer other than this one.
#
#   powershell -File scripts/run-qa-soak4.ps1 -OutRoot C:\SpindleQA\s4-soak -Minutes 240
#   powershell -File scripts/run-qa-soak4.ps1 -OutRoot C:\SpindleQA\s4-soak-trial -Minutes 10
#
# Safety: the run is ended early (outputs stopped cleanly, results kept) when the
# GPU reaches -TempLimit for two readings in a row or the recording drive falls
# below 8 GB free. It refuses to start while a process named in -StopIfRunning
# (process name patterns, separated by commas) is running. The owner's OBS
# and Spindle Studio files, and OBS's shared hook folder, are hashed before and
# after (OBS's service.json, which holds the stream key, is neither read nor
# hashed). Global audio devices are muted inside the app for the whole run.
#
# Afterwards: ffprobe of the recording, a demux of the whole file, sampled decodes,
# and tests/tools/soak/analyze_soak.py for the slopes and gates.
#
# Only -Minutes 240 or more, run to the end with the 30-minute warm-up, qualifies;
# a shorter run is a TRIAL (not qualifying) and the script exits 4 even when every
# gate is ok. Without nvidia-smi.exe there is no temperature reading, so the heat
# guard cannot work: the gpu check is then not ok. Exit codes: 0 qualifying and
# every gate ok, 2 a gate not ok, 3 no samples or summary, 4 a trial.
param(
	[string]$OutRoot = 'C:\SpindleQA\s4-soak',
	[string]$Config = 'RelWithDebInfo',
	[string]$BuildDir = 'build/x64-dev',
	[string]$FFmpeg = '',
	[int]$Minutes = 240,
	[int]$AlertEverySec = 15,
	[double]$GpuTarget = 85,
	# The GPU load's own guard: it lowers its work after five seconds above this
	# total 3D use. High by default so the workload stays fixed; heat is guarded below.
	[double]$GpuCap = 99,
	[int]$Calibrate = 60,
	[int]$TempLimit = 87,
	[int]$MinFreeGB = 20,
	[string]$LiquidGlassSource = '',
	# Extra switches for the app's command line, separated by spaces (an
	# experiment's, not the soak's; powershell -File passes an array as one string,
	# and a switch such as --disable-features=A,B carries commas).
	[string]$AppArgs = '',
	# Process name patterns, separated by commas, that must not be running (for
	# example a game whose anti-cheat should not share the machine with the soak).
	[string]$StopIfRunning = '',
	[string]$Tag = 's4soak',
	# Diagnostic: sample the heap summary every 10 s. It walks every process heap under its
	# lock and stalls the app (S4-31): leave it off for a qualifying run.
	[switch]$HeapSummary,
	# Diagnostic: minutes at which to take a heap census, separated by commas (for example
	# 30,90); each stalls the app for a few hundred ms.
	[string]$HeapCensus = ''
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'qa-chromium-switches.ps1')
. (Join-Path $PSScriptRoot 'qa-owner-files.ps1')
$buildRoot = if ([System.IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $root $BuildDir }
$bin = Join-Path $buildRoot "rundir\$Config\bin\64bit"
$exe = Join-Path $bin 'spindle-studio.exe'
if (-not (Test-Path $exe)) { throw "Build first: $exe not found." }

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
if (-not $smi) { Write-Warning 'nvidia-smi.exe not found: no GPU temperature readings, so the heat guard cannot end the soak; the gpu check will not be ok.' }
if ($Minutes -lt 240) { Write-Host "TRIAL: $Minutes min is shorter than the protocol's 240; the result will not qualify." }
$python = (Get-Command python.exe -ErrorAction SilentlyContinue).Source
if (-not $python) { throw 'python.exe not found (needed for the analysis).' }

# --- preconditions -------------------------------------------------------------------
$stopPatterns = @($StopIfRunning -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ })
$busy = @(Get-Process -ErrorAction SilentlyContinue | Where-Object { $n = $_.ProcessName; $stopPatterns | Where-Object { $n -like $_ } })
if ($busy.Count) { throw "$($busy[0].ProcessName) is running; the soak would compete with it. Start it later." }
New-Item -ItemType Directory -Force -Path $OutRoot | Out-Null
$drive = (Get-Item $OutRoot).PSDrive
$freeGB = [Math]::Round((Get-PSDrive $drive.Name).Free / 1GB, 1)
if ($freeGB -lt $MinFreeGB) { throw "Only $freeGB GB free on $($drive.Name):; the soak needs at least $MinFreeGB GB." }
$out = Join-Path $OutRoot 'out'
$media = Join-Path $OutRoot 'media'
New-Item -ItemType Directory -Force -Path $out, $media | Out-Null
$stop = Join-Path $OutRoot 'soak.stop'
Remove-Item -LiteralPath $stop -Force -ErrorAction SilentlyContinue

# --- what must not change --------------------------------------------------------------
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

# --- generated media (no third-party content) ------------------------------------------------
function Invoke-FF([string[]]$FfArgs) {
	$p = Start-Process -FilePath $FFmpeg -ArgumentList (($FfArgs | ForEach-Object { '"' + $_ + '"' }) -join ' ') -NoNewWindow -Wait -PassThru -RedirectStandardError (Join-Path $OutRoot 'ffmpeg-gen.log')
	if ($p.ExitCode -ne 0) { throw "ffmpeg failed: $($FfArgs -join ' ')" }
}
# Runs ffmpeg for a check and returns its exit code and what it wrote to stderr, read
# from a file: PowerShell 5.1 turns a native program's stderr lines into error records
# when they are piped, which a count of "error lines" would then include.
function Invoke-FFText([string[]]$FfArgs) {
	$errFile = Join-Path $OutRoot 'ffmpeg-check.log'
	$p = Start-Process -FilePath $FFmpeg -ArgumentList (($FfArgs | ForEach-Object { '"' + $_ + '"' }) -join ' ') -NoNewWindow -Wait -PassThru -RedirectStandardError $errFile -RedirectStandardOutput (Join-Path $OutRoot 'ffmpeg-check.out')
	$text = if (Test-Path $errFile) { [IO.File]::ReadAllText($errFile) } else { '' }
	return [pscustomobject]@{ code = $p.ExitCode; lines = @($text -split "[`r`n]+" | Where-Object { $_ -match '\S' }) }
}
# The alert pack of the Stage 3/4 sync checks: a white box and a 1 kHz tone.
$syncPack = Join-Path $media 'sync-pack'
$syncVideo = Join-Path $syncPack 'Visuals\01_Follow_Sync.webm'
$syncSound = Join-Path $syncPack 'Audio\01_Follow_Sync.wav'
if (-not (Test-Path $syncSound)) {
	New-Item -ItemType Directory -Force -Path (Split-Path $syncVideo), (Split-Path $syncSound) | Out-Null
	$on = 'between(t,1,1.299)+between(t,2.5,2.799)'
	$tone = "aevalsrc=exprs='0.5*sin(2*PI*1000*t)*(between(t,1,1.3)+between(t,2.5,2.8))':s=48000:d=4"
	Invoke-FF @('-y', '-f', 'lavfi', '-i', 'color=c=black@0.0:s=1280x768:r=30:d=4,format=rgba',
		'-f', 'lavfi', '-i', 'color=c=white:s=640x384:r=30:d=4',
		'-filter_complex', "[0][1]overlay=x=320:y=192:enable='$on':format=auto,format=yuva420p",
		'-c:v', 'libvpx-vp9', '-pix_fmt', 'yuva420p', '-auto-alt-ref', '0', '-b:v', '1M', $syncVideo)
	Invoke-FF @('-y', '-f', 'lavfi', '-i', $tone, '-ac', '2', $syncSound)
}
# A 1080p60 clip that loops for the whole run (bounded media decode): moving test
# pattern, no sound.
$clip = Join-Path $media 'loop-1080p60.mp4'
if (-not (Test-Path $clip)) {
	Invoke-FF @('-y', '-f', 'lavfi', '-i', 'testsrc2=s=1920x1080:r=60:d=60', '-an', '-c:v', 'libx264',
		'-preset', 'medium', '-crf', '20', '-g', '120', '-pix_fmt', 'yuv420p', '-movflags', '+faststart', $clip)
}

# --- the GPU load ---------------------------------------------------------------------------------
$gpuExe = Join-Path $root 'build\qa-tools\gpuload\Release\gpuload.exe'
# Built every time (incremental, a few seconds), so a changed tool is never stale.
if (-not (Test-Path (Join-Path $root 'build\qa-tools\gpuload\CMakeCache.txt'))) {
	& cmake -S (Join-Path $root 'tests\tools\gpuload') -B (Join-Path $root 'build\qa-tools\gpuload') -G 'Visual Studio 18 2026' -A x64 | Out-Null
}
& cmake --build (Join-Path $root 'build\qa-tools\gpuload') --config Release -- '/v:minimal' '/nologo' | Out-Null
if ($LASTEXITCODE -ne 0 -or -not (Test-Path $gpuExe)) { throw 'gpuload did not build.' }

$before = Get-Hashes
$runStart = Get-Date
# GPU telemetry, polled by the monitoring loop below (fixed columns, no units).
$smiLog = Join-Path $out "$Tag-gpu.csv"
$smiQuery = '--query-gpu=timestamp,temperature.gpu,utilization.gpu,utilization.encoder,power.draw,clocks.gr,memory.used,fan.speed,clocks_event_reasons.active'
if ($smi) { [IO.File]::WriteAllText($smiLog, "timestamp,tempC,gpuPct,encPct,powerW,clockMHz,memMiB,fanPct,reasons`n") }
$gpuReport = Join-Path $out "$Tag-gpuload.json"
$gpuSeconds = $Minutes * 60 + 1800
$gpuProc = Start-Process -FilePath $gpuExe -ArgumentList @('--target', $GpuTarget.ToString([Globalization.CultureInfo]::InvariantCulture),
	'--cap', $GpuCap.ToString([Globalization.CultureInfo]::InvariantCulture), '--calibrate', $Calibrate, '--fps', 60,
	'--seconds', $gpuSeconds, '--stop-file', "`"$stop`"", '--parent', $PID, '--report', "`"$gpuReport`"") -PassThru
Write-Host "GPU load started (pid $($gpuProc.Id)); calibrating for $Calibrate s..."
Start-Sleep -Seconds ($Calibrate + 10)
if ($gpuProc.HasExited) { throw 'The GPU load ended during calibration.' }

# --- the app ------------------------------------------------------------------------------------------
$cfg = Join-Path $OutRoot 'config-1'
if (Test-Path $cfg) { Remove-Item -Recurse -Force $cfg }
$script = [ordered]@{
	tag = "$Tag-run1"; steps = @('baseline', 's4soak'); fixture = (Join-Path $root 'tests\fixtures\obs-config')
	syncPack = $syncPack; ffmpeg = $FFmpeg; rtmpPort = 19380
	soakMinutes = $Minutes; alertEverySec = $AlertEverySec; soakClip = $clip; soakStopFile = $stop
	gpuWindow = 'Spindle QA GPU load:SpindleQaGpuLoad:gpuload.exe'
}
if ($LiquidGlassSource) { $script['lgmSource'] = $LiquidGlassSource }
if ($HeapSummary) { $script['soakHeapSummary'] = $true }
if ($HeapCensus) { $script['soakHeapCensus'] = @($HeapCensus -split ',' | ForEach-Object { [double]$_.Trim() }) }
$scriptFile = Join-Path $OutRoot "$Tag-run1.json"
[IO.File]::WriteAllText($scriptFile, ($script | ConvertTo-Json), (New-Object Text.UTF8Encoding $false))
$extra = @($AppArgs -split '\s+' | Where-Object { $_ })
$argLine = ((@('--config-dir', $cfg, '--qa', $scriptFile, '--qa-out', $out) + $SpindleChromiumSwitches + $extra) | ForEach-Object { '"' + $_ + '"' }) -join ' '
$app = Start-Process -FilePath $exe -ArgumentList $argLine -WorkingDirectory $bin -PassThru
Write-Host "Spindle Studio QA started (pid $($app.Id)) for $Minutes min."

$guard = [ordered]@{ maxTempC = $null; hotReadings = 0; stoppedBecause = $null }
$hot = 0
$lastNote = Get-Date
while (-not $app.HasExited) {
	Start-Sleep -Seconds 15
	if ($smi) {
		$row = "$(& $smi $smiQuery --format=csv,noheader,nounits 2>$null | Select-Object -First 1)".Trim()
		if ($row) { [IO.File]::AppendAllText($smiLog, (($row -split ',\s*') -join ',') + "`n") }
		$t = ($row -split ',\s*')[1]
		$temp = 0; [void][int]::TryParse("$t".Trim(), [ref]$temp)
		if ($null -eq $guard.maxTempC -or $temp -gt $guard.maxTempC) { $guard.maxTempC = $temp }
		if ($temp -ge $TempLimit) { $hot++; $guard.hotReadings++ } else { $hot = 0 }
		if ($hot -ge 2 -and -not (Test-Path $stop)) {
			$guard.stoppedBecause = "GPU at $temp C"
			New-Item -ItemType File -Path $stop -Force | Out-Null
			Write-Host "GPU at $temp C: ending the soak early."
		}
	}
	$free = (Get-PSDrive $drive.Name).Free / 1GB
	if ($free -lt 8 -and -not (Test-Path $stop)) {
		$guard.stoppedBecause = "only $([Math]::Round($free, 1)) GB free"
		New-Item -ItemType File -Path $stop -Force | Out-Null
	}
	if (((Get-Date) - $lastNote).TotalMinutes -ge 10) {
		$lastNote = Get-Date
		$sf = Join-Path $out 's4-soak-samples.jsonl'
		if (Test-Path $sf) {
			$last = Get-Content $sf -Tail 1 | ConvertFrom-Json
			Write-Host ("  t={0:N0} min private {1} MB handles {2} fps {3} lagged {4} stream dropped {5} GPU max {6} C" -f
				($last.t / 60), $last.privateMB, $last.handles, $last.fps, $last.renderLagged, $last.streamDropped, $guard.maxTempC)
		}
	}
}
Write-Host "[$Tag] app exit code $($app.ExitCode)"

# --- stop the helpers (by process id) -----------------------------------------------------------------
New-Item -ItemType File -Path $stop -Force | Out-Null
if (-not $gpuProc.WaitForExit(30000)) { Stop-Process -Id $gpuProc.Id -Force }

# --- the recording ---------------------------------------------------------------------------------------
$checks = [ordered]@{}
$summaryFile = Join-Path $out 's4-soak.json'
$summary = if (Test-Path $summaryFile) { Get-Content $summaryFile -Raw | ConvertFrom-Json } else { $null }
$recDir = Join-Path $out 'soak-recording'
$rec = Get-ChildItem -LiteralPath $recDir -File -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt $runStart } |
	Sort-Object LastWriteTime | Select-Object -Last 1
$ErrorActionPreference = 'Continue'
if ($rec) {
	$probe = & $FFprobe -v error -show_format -show_streams -of json $rec.FullName 2>$null | Out-String | ConvertFrom-Json
	$v = @($probe.streams | Where-Object { $_.codec_type -eq 'video' })
	$a = @($probe.streams | Where-Object { $_.codec_type -eq 'audio' })
	$dur = 0.0; [void][double]::TryParse("$($probe.format.duration)", [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture, [ref]$dur)
	# The whole file read packet by packet: a damaged index or a truncated box shows here.
	$demux = Invoke-FFText @('-hide_banner', '-nostats', '-v', 'error', '-i', $rec.FullName, '-map', '0', '-c', 'copy', '-f', 'null', '-')
	$demuxErrors = $demux.lines.Count + $(if ($demux.code -ne 0) { 1 } else { 0 })
	# Decodes of 10 s at six points (NVDEC), and 3 s in software (libaom) at the middle.
	$points = @(5, ($dur * 0.2), ($dur * 0.4), ($dur * 0.6), ($dur * 0.8), [Math]::Max(5, $dur - 15))
	$decodes = @()
	foreach ($p in $points) {
		$ss = ([Math]::Round($p, 1)).ToString([Globalization.CultureInfo]::InvariantCulture)
		$r = Invoke-FFText @('-hide_banner', '-v', 'error', '-stats', '-hwaccel', 'cuda', '-ss', $ss, '-i', $rec.FullName, '-t', '10', '-map', '0:v:0', '-map', '0:a', '-f', 'null', '-')
		$frames = [regex]::Matches(($r.lines -join "`n"), 'frame=\s*(\d+)') | Select-Object -Last 1
		$errs = @($r.lines | Where-Object { $_ -notmatch '^\s*(frame=|size=|\[out#)' -and $_ -notmatch 'speed=' })
		$decodes += [ordered]@{ atS = [Math]::Round($p); frames = $(if ($frames) { [int]$frames.Groups[1].Value } else { 0 })
			errors = $errs.Count + $(if ($r.code -ne 0) { 1 } else { 0 }); firstError = $(if ($errs.Count) { "$($errs[0])".Trim() } else { $null }) }
	}
	$mid = ([Math]::Round($dur / 2, 1)).ToString([Globalization.CultureInfo]::InvariantCulture)
	$sw = Invoke-FFText @('-hide_banner', '-v', 'error', '-stats', '-c:v', 'libaom-av1', '-ss', $mid, '-i', $rec.FullName, '-t', '3', '-map', '0:v:0', '-f', 'null', '-')
	$swFrames = if ($sw.code -eq 0) { [regex]::Matches(($sw.lines -join "`n"), 'frame=\s*(\d+)') | Select-Object -Last 1 } else { $null }
	$expected = $Minutes * 60
	$ranS = if ($summary) { [double]$summary.ranMinutes * 60 } else { $expected }
	$checks['recording'] = [ordered]@{
		file = $rec.Name; bytes = $rec.Length; gb = [Math]::Round($rec.Length / 1GB, 2); durationS = [Math]::Round($dur, 1)
		mbitPerS = $(if ($dur -gt 0) { [Math]::Round($rec.Length * 8 / $dur / 1e6, 2) } else { $null })
		video = $(if ($v.Count) { [ordered]@{ codec = $v[0].codec_name; size = "$($v[0].width)x$($v[0].height)"; rate = $v[0].r_frame_rate
			pixFmt = $v[0].pix_fmt; range = $v[0].color_range; space = $v[0].color_space; transfer = $v[0].color_transfer; primaries = $v[0].color_primaries } } else { $null })
		audioTracks = $a.Count; audio = @($a | ForEach-Object { "$($_.codec_name) $($_.sample_rate) Hz $($_.channels) ch" })
		demuxErrors = $demuxErrors
		sampledDecodes = $decodes; softwareDecodeFrames = $(if ($swFrames) { [int]$swFrames.Groups[1].Value } else { 0 })
		ok = ($v.Count -eq 1 -and $v[0].codec_name -eq 'av1' -and $v[0].width -eq 2560 -and $v[0].height -eq 1440 -and $a.Count -eq 3 -and
			[Math]::Abs($dur - $ranS) -le 30 -and $demuxErrors -eq 0 -and
			@($decodes | Where-Object { $_.errors -gt 0 -or $_.frames -lt 500 }).Count -eq 0 -and $swFrames)
	}
} else {
	$checks['recording'] = [ordered]@{ ok = $false; why = 'no recording found' }
}
$ErrorActionPreference = 'Stop'

# --- GPU and heat ------------------------------------------------------------------------------------------
$gpu = [ordered]@{ guard = $guard; ok = ($null -eq $guard.stoppedBecause) }
if (Test-Path $gpuReport) {
	$g = Get-Content $gpuReport -Raw | ConvertFrom-Json
	$soakSamples = @($g.samples | Where-Object { $_.t -ge ($Calibrate + 10) -and $_.gpu3d -ge 0 })
	$gpu['load'] = [ordered]@{ adapter = $g.adapter; target = $g.targetPercent; loops = $g.finalLoops; ended = $g.ended
		events = $g.events
		total3dPercentMean = $(if ($soakSamples.Count) { [Math]::Round(($soakSamples | Measure-Object gpu3d -Average).Average, 1) } else { $null })
		total3dPercentMin = $(if ($soakSamples.Count) { ($soakSamples | Measure-Object gpu3d -Minimum).Minimum } else { $null })
		total3dPercentMax = $(if ($soakSamples.Count) { ($soakSamples | Measure-Object gpu3d -Maximum).Maximum } else { $null })
		loadFpsMean = $(if ($soakSamples.Count) { [Math]::Round(($soakSamples | Measure-Object fps -Average).Average, 1) } else { $null }) }
}
if (Test-Path $smiLog) {
	$rows = @(Import-Csv $smiLog)
	$num = { param($s) $x = 0.0; [void][double]::TryParse(("$s" -replace '[^\d.]', ''), [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture, [ref]$x); $x }
	$temps = @($rows | ForEach-Object { & $num $_.tempC })
	$power = @($rows | ForEach-Object { & $num $_.powerW })
	$util = @($rows | ForEach-Object { & $num $_.gpuPct })
	$gpu['telemetry'] = [ordered]@{ readings = $rows.Count
		tempMaxC = ($temps | Measure-Object -Maximum).Maximum; tempMeanC = [Math]::Round(($temps | Measure-Object -Average).Average, 1)
		powerMeanW = [Math]::Round(($power | Measure-Object -Average).Average, 1)
		gpuUtilMeanPct = [Math]::Round(($util | Measure-Object -Average).Average, 1) }
}
# The heat guard works only on temperature readings: none means it was never
# armed, and a guard that lost its readings part way ("[N/A]" parses to 0, or
# rows stop coming) watched only part of the soak. One reading is taken about
# every 15 s; nine in ten of those the soak's length calls for must be real.
$readings = if ($gpu.Contains('telemetry')) { [int]$gpu['telemetry'].readings } else { 0 }
$validTemps = if ($gpu.Contains('telemetry')) { @($temps | Where-Object { $_ -gt 0 }).Count } else { 0 }
$neededTemps = [int][Math]::Floor(0.9 * $Minutes * 60 / 15)
if ($gpu.Contains('telemetry')) {
	$gpu['telemetry']['validTempReadings'] = $validTemps
	$gpu['telemetry']['neededTempReadings'] = $neededTemps
}
if (-not $smi) {
	$gpu['ok'] = $false
	$gpu['why'] = 'nvidia-smi.exe not found: no temperature readings, the heat guard never ran'
} elseif ($readings -eq 0 -or $validTemps -eq 0) {
	$gpu['ok'] = $false
	$gpu['why'] = 'no temperature readings from nvidia-smi.exe, the heat guard never ran'
} elseif ($validTemps -lt $neededTemps) {
	$gpu['ok'] = $false
	$gpu['why'] = "only $validTemps temperature readings of the $neededTemps the soak needs: the heat guard watched part of it"
}
$checks['gpu'] = $gpu

$after = Get-Hashes
$checks['ownerFilesUnchanged'] = Compare-QaOwnerHashes $before $after
$checks['ownerFilesUnchanged']['hookFolderIncluded'] = (Test-Path $hookDir)
$checks['appExit'] = [ordered]@{ code = $app.ExitCode; ok = ($app.ExitCode -eq 0) }

$checksFile = Join-Path $out "$Tag-file-checks.json"
[IO.File]::WriteAllText($checksFile, ($checks | ConvertTo-Json -Depth 7), (New-Object Text.UTF8Encoding $false))
foreach ($k in $checks.Keys) { Write-Host ("  {0}: {1}" -f $k, $(if ($checks[$k].ok) { 'OK' } else { 'MISMATCH' })) }

# --- statistics and gates ------------------------------------------------------------------------------------------
$samples = Join-Path $out 's4-soak-samples.jsonl'
$analysis = Join-Path $out "$Tag-analysis.json"
if ((Test-Path $samples) -and (Test-Path $summaryFile)) {
	& $python -I (Join-Path $root 'tests\tools\soak\analyze_soak.py') $samples $summaryFile $analysis --extra $checksFile
	$code = $LASTEXITCODE
	Write-Host "Analysis: $analysis (exit $code)"
	exit $code
}
Write-Host 'No samples or summary: the soak did not complete.'
exit 3

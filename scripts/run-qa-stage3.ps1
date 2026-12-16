# SPDX-License-Identifier: GPL-2.0-or-later
#
# Stage 3 QA against an isolated config folder. Nothing here writes to OBS
# Studio's folders, to Spindle Studio's own data folder or to any service:
# the owner's imported collection and the OBS file it came from are COPIED
# into the QA folder (read-only access to the originals), the app opens only
# those copies, and the originals are hashed before and after to prove they
# did not change.
#
#   powershell -File scripts/run-qa-stage3.ps1                  (star transition migration)
#   powershell -File scripts/run-qa-stage3.ps1 -Only star-migration
#   powershell -File scripts/run-qa-stage3.ps1 -Collection 'Name'  (another imported collection)
#   powershell -File scripts/run-qa-stage3.ps1 -Only overlay -LiquidGlassSource <folder>
#       (the owner's Liquid Glass folder, read only; also hashed before and after.
#        twitch-auth.js and .git are never read.)
#   powershell -File scripts/run-qa-stage3.ps1 -Only alerts -AlertPack <folder>
#       (the owner's alert pack, read only and hashed before and after; the QA
#        recording is measured for audition privacy and picture/sound alignment)
#   powershell -File scripts/run-qa-stage3.ps1 -Only creator-soak -SoakSeconds 600
#       (synthetic TEST load through chat, Activity, alerts and dry-run automation;
#        memory, handles, GUI objects, threads and frame rate sampled every 10 s)
param(
	[string]$OutRoot = (Join-Path $env:TEMP 'spindle-studio-qa-stage3'),
	[string]$Config = 'RelWithDebInfo',
	# The build folder (scripts/build.ps1 -BuildDir); build\x64 when empty.
	[string]$BuildDir = $env:SPINDLE_BUILD_DIR,
	[string]$FFmpeg = '',
	[string]$Collection = 'Untitled (from OBS)',
	[string[]]$Only = @(),
	[double]$Scale = 0,
	[string]$LiquidGlassSource = $env:SPINDLE_QA_LGM_SOURCE,
	[string]$AlertPack = $env:SPINDLE_QA_ALERT_PACK,
	# Spindle end to end: a Python with Spindle's requirements and Spindle's
	# tools/studio_control_harness.py (test pipe name, temporary database, stub catalog).
	[string]$SpindlePython = $env:SPINDLE_QA_PYTHON,
	[string]$SpindleHarness = $env:SPINDLE_QA_HARNESS,
	# creator-soak: how long the synthetic creator load runs (30..7200 s).
	[int]$SoakSeconds = 600,
	# creator-soak: which parts of the load run (chat, other, alerts, pages, pause); all when not given.
	[string]$SoakParts,
	# leak-probe diagnostic: cut this many event consumers before measuring (-1: off).
	[int]$ProbeCutFirst = -1,
	# leak-probe diagnostic: 1 detaches the chat view, 2 also the chat filter (-1: off).
	[int]$ProbeChatCut = -1
)
$ErrorActionPreference = 'Stop'
$soakPartsGiven = $PSBoundParameters.ContainsKey('SoakParts')
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'qa-chromium-switches.ps1')
. (Join-Path $PSScriptRoot 'qa-owner-files.ps1')
$buildRoot = if (-not $BuildDir) { Join-Path $root 'build\x64' } elseif ([System.IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $root $BuildDir }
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

New-Item -ItemType Directory -Force -Path $OutRoot | Out-Null
$media = Join-Path $OutRoot 'media'
$copies = Join-Path $OutRoot 'copies'
New-Item -ItemType Directory -Force -Path $media, $copies | Out-Null

# --- what must not change --------------------------------------------------------
$studioData = Join-Path $env:APPDATA 'Vatari\Spindle Studio'
$obsData = Join-Path $env:APPDATA 'obs-studio'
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
	if ($LiquidGlassSource -and (Test-Path -LiteralPath $LiquidGlassSource)) {
		$files += Get-ChildItem -LiteralPath $LiquidGlassSource -Recurse -File -ErrorAction SilentlyContinue |
			Where-Object { $_.Name -ne 'twitch-auth.js' -and $_.FullName -notmatch '[\\/]\.git[\\/]' }
	}
	if ($AlertPack -and (Test-Path -LiteralPath $AlertPack)) {
		$files += Get-ChildItem -LiteralPath $AlertPack -Recurse -File -ErrorAction SilentlyContinue
	}
	foreach ($f in $files) { $h[$f.FullName] = (Get-FileHash -Algorithm SHA256 $f.FullName).Hash }
	return $h
}

# --- copies of the owner's collection and its OBS original ------------------------
$src = Join-Path $studioData "collections\$Collection.json"
if (-not (Test-Path $src)) { throw "No Spindle Studio collection named '$Collection'." }
$manifest = Get-ChildItem (Join-Path $studioData 'imports') -Recurse -Filter manifest.json -ErrorAction SilentlyContinue |
	Where-Object { (Get-Content $_.FullName -Raw | ConvertFrom-Json).collection_name -eq $Collection } | Select-Object -First 1
if (-not $manifest) { throw "'$Collection' was not imported from OBS; there is no original to compare with." }
$original = (Get-Content $manifest.FullName -Raw | ConvertFrom-Json).original_copy
$collCopy = Join-Path $copies 'collection.json'
$obsCopy = Join-Path $copies 'obs-original.json'
Copy-Item -LiteralPath $src -Destination $collCopy -Force
Copy-Item -LiteralPath $original -Destination $obsCopy -Force
foreach ($f in @($collCopy, $obsCopy)) { (Get-Item $f).IsReadOnly = $false }

# --- generated media (no third-party content) --------------------------------------
function Invoke-FF([string[]]$FfArgs) {
	$p = Start-Process -FilePath $FFmpeg -ArgumentList (($FfArgs | ForEach-Object { '"' + $_ + '"' }) -join ' ') -NoNewWindow -Wait -PassThru -RedirectStandardError (Join-Path $OutRoot 'ffmpeg-gen.log')
	if ($p.ExitCode -ne 0) { throw "ffmpeg failed: $($FfArgs -join ' ')" }
}
$stinger = Join-Path $media 'qa-stinger.webm'
$sine = Join-Path $media 'qa-sine.wav'
if (-not (Test-Path $stinger)) {
	Invoke-FF @('-y', '-f', 'lavfi', '-i', 'color=c=black@0.0:s=1280x720:r=30:d=1.2,format=rgba',
		'-f', 'lavfi', '-i', 'color=c=0xE7C6A9:s=1280x720:r=30:d=1.2',
		'-filter_complex', "[0][1]overlay=x='-1280+t*2200':y=0:format=auto,format=yuva420p",
		'-c:v', 'libvpx-vp9', '-pix_fmt', 'yuva420p', '-auto-alt-ref', '0', '-b:v', '2M', $stinger)
}
if (-not (Test-Path $sine)) {
	Invoke-FF @('-y', '-f', 'lavfi', '-i', 'sine=f=440:sample_rate=48000:d=12', '-ac', '2', $sine)
}

# A/V sync calibration: a white box and a 1 kHz tone that start together at 1.000 s
# and 2.500 s, as a transparent picture plus a separate sound (an alert pack with a
# follow clip) and as one file with both.
$syncPack = Join-Path $media 'sync-pack'
$syncVideo = Join-Path $syncPack 'Visuals\01_Follow_Sync.webm'
$syncSound = Join-Path $syncPack 'Audio\01_Follow_Sync.wav'
$syncFileA = Join-Path $media 'sync-clip-a.mkv'
$syncFileB = Join-Path $media 'sync-clip-b.mkv'
if (-not (Test-Path $syncFileB)) {
	New-Item -ItemType Directory -Force -Path (Split-Path $syncVideo), (Split-Path $syncSound) | Out-Null
	$on = 'between(t,1,1.299)+between(t,2.5,2.799)'
	$tone = "aevalsrc=exprs='0.5*sin(2*PI*1000*t)*(between(t,1,1.3)+between(t,2.5,2.8))':s=48000:d=4"
	Invoke-FF @('-y', '-f', 'lavfi', '-i', 'color=c=black@0.0:s=1280x768:r=30:d=4,format=rgba',
		'-f', 'lavfi', '-i', 'color=c=white:s=640x384:r=30:d=4',
		'-filter_complex', "[0][1]overlay=x=320:y=192:enable='$on':format=auto,format=yuva420p",
		'-c:v', 'libvpx-vp9', '-pix_fmt', 'yuva420p', '-auto-alt-ref', '0', '-b:v', '1M', $syncVideo)
	Invoke-FF @('-y', '-f', 'lavfi', '-i', $tone, '-ac', '2', $syncSound)
	Invoke-FF @('-y', '-f', 'lavfi', '-i', 'color=c=0x101010:s=1280x720:r=30:d=4',
		'-f', 'lavfi', '-i', 'color=c=white:s=640x360:r=30:d=4', '-f', 'lavfi', '-i', $tone,
		'-filter_complex', "[0][1]overlay=x=320:y=180:enable='$on',format=yuv420p[v]", '-map', '[v]', '-map', '2:a', '-ac', '2',
		'-c:v', 'libx264', '-preset', 'veryfast', '-g', '30', '-c:a', 'pcm_s16le', $syncFileA)
	Copy-Item -LiteralPath $syncFileA -Destination $syncFileB -Force
}

function Invoke-Qa([string]$Tag, [string[]]$Steps, [string]$ConfigDir, [string]$OutDir) {
	$script = [ordered]@{
		tag = $Tag; steps = $Steps; fixture = (Join-Path $root 'tests\fixtures\obs-config')
		starCollection = $collCopy; starObsFile = $obsCopy; sineWav = $sine; stingerFile = $stinger
	}
	if ($LiquidGlassSource) { $script['lgmSource'] = $LiquidGlassSource }
	if ($AlertPack) { $script['alertPack'] = $AlertPack }
	if ($SpindlePython) { $script['spindlePython'] = $SpindlePython }
	if ($SpindleHarness) { $script['spindleHarness'] = $SpindleHarness }
	$script['soakSeconds'] = $SoakSeconds
	if ($soakPartsGiven) { $script['soakParts'] = [string]$SoakParts }
	if ($ProbeCutFirst -ge 0) { $script['probeCutFirst'] = $ProbeCutFirst }
	if ($ProbeChatCut -ge 0) { $script['probeChatCut'] = $ProbeChatCut }
	$script['syncPack'] = $syncPack; $script['syncFileA'] = $syncFileA; $script['syncFileB'] = $syncFileB
	# Loopback-only RTMP listener for local test streams (never a public endpoint).
	$script['ffmpeg'] = $FFmpeg; $script['rtmpPort'] = 19380
	$scriptFile = Join-Path $OutRoot "$Tag.json"
	[IO.File]::WriteAllText($scriptFile, ($script | ConvertTo-Json), (New-Object Text.UTF8Encoding $false))
	$qaArgs = @('--config-dir', $ConfigDir, '--qa', $scriptFile, '--qa-out', $OutDir)
	if ($Scale -gt 0) { $qaArgs += @('--scale', $Scale.ToString([Globalization.CultureInfo]::InvariantCulture)) }
	$argLine = (($qaArgs + $SpindleChromiumSwitches) | ForEach-Object { '"' + $_ + '"' }) -join ' '
	$p = Start-Process -FilePath $exe -ArgumentList $argLine -WorkingDirectory $bin -PassThru -Wait
	$txt = Join-Path $OutDir "$Tag-results.txt"
	if (Test-Path $txt) { Get-Content $txt | Select-String 'PASS|FAIL|SKIP|passed' | ForEach-Object { Write-Host $_.Line } }
	Write-Host "[$Tag] exit code $($p.ExitCode)"
	return $p.ExitCode
}

$before = Get-Hashes
$runStart = Get-Date
$cfg = Join-Path $OutRoot 'config'
$out = Join-Path $OutRoot 'out'
if (Test-Path $cfg) { Remove-Item -Recurse -Force $cfg }
New-Item -ItemType Directory -Force -Path $out | Out-Null
$codes = @()
$Only = @($Only | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
if ($Only.Count -gt 0) {
	$codes += Invoke-Qa 's3-focus' (@('baseline') + $Only) $cfg $out
} else {
	$codes += Invoke-Qa 's3-run1' @('baseline', 'star-migration') $cfg $out
	$codes += Invoke-Qa 's3-run2' @('baseline', 'star-persist') $cfg $out
}
$after = Get-Hashes
# The copies hold the imported pages' addresses; they are not kept.
foreach ($f in @($collCopy, $obsCopy)) { if (Test-Path $f) { Remove-Item -LiteralPath $f -Force } }

# --- evidence ------------------------------------------------------------------
$checks = [ordered]@{}
$checks['ownerFilesUnchanged'] = Compare-QaOwnerHashes $before $after

$recList = Join-Path $out 'last-star-recording.txt'
# Only a list and a recording written by this run count: a file left in the same
# OutRoot by an earlier run would otherwise be measured as this run's.
$starExpected = ($Only.Count -eq 0) -or ($Only -contains 'star-migration')
$starFresh = (Test-Path $recList) -and ((Get-Item $recList).LastWriteTime -gt $runStart)
if ($starFresh) {
	$rec = Get-Content $recList | Select-Object -First 1
	if (-not $rec -or -not (Test-Path -LiteralPath $rec) -or (Get-Item -LiteralPath $rec).LastWriteTime -le $runStart) { $starFresh = $false }
}
if (-not $starFresh -and $starExpected) {
	$checks['starRecording'] = [ordered]@{ ok = $false; why = 'no star recording written by this run (missing, or left by an earlier run)' }
}
if ($starFresh) {
	$ErrorActionPreference = 'Continue'
	$streams = (& $FFprobe -v error -show_streams -show_format -of json $rec 2>$null | Out-String | ConvertFrom-Json)
	# Audio level per 100 ms window (RMS dBFS), to see the stinger's audio fade at its cut point.
	$astats = & $FFmpeg -hide_banner -nostats -i $rec -map 0:a:0 -af 'asetnsamples=4800,astats=metadata=1:reset=1,ametadata=print:key=lavfi.astats.Overall.RMS_level' -f null - 2>&1 | Out-String
	$levels = @([regex]::Matches($astats, 'RMS_level=(-?[\d.]+|-inf)') | ForEach-Object { if ($_.Groups[1].Value -eq '-inf') { -200.0 } else { [double]$_.Groups[1].Value } })
	# Frames around the star for the visual review.
	$frames = Join-Path $out 'star-frames'
	New-Item -ItemType Directory -Force -Path $frames | Out-Null
	& $FFmpeg -hide_banner -v error -y -i $rec -vf 'fps=5,scale=480:-1,tile=6x4' -frames:v 1 (Join-Path $frames 'contact.png') 2>$null
	$ErrorActionPreference = 'Stop'
	$v = $streams.streams | Where-Object codec_type -eq 'video' | Select-Object -First 1
	$audioOk = ($levels.Count -gt 20) -and (($levels | Select-Object -First 10 | Measure-Object -Maximum).Maximum -gt -40) -and (($levels | Select-Object -Last 5 | Measure-Object -Maximum).Maximum -gt -40)
	$checks['starRecording'] = [ordered]@{ video = "$($v.codec_name) $($v.width)x$($v.height)"; seconds = [double]$streams.format.duration
		rmsPer100ms = $levels; minRmsDb = ($levels | Measure-Object -Minimum).Minimum; ok = ($v.codec_name -and $audioOk) }
}
# RMS level (dBFS) per 10 ms of a file's first audio track, on its timeline from t=0.
function Get-Rms([string]$File) {
	$txt = & $FFmpeg -hide_banner -nostats -i $File -map 0:a:0 -af 'aresample=48000:async=1:first_pts=0,asetnsamples=n=480:p=0,astats=metadata=1:reset=1,ametadata=print:key=lavfi.astats.Overall.RMS_level' -f null - 2>&1 | Out-String
	return @([regex]::Matches($txt, 'RMS_level=(-?[\d.]+|-inf)') | ForEach-Object { if ($_.Groups[1].Value -eq '-inf') { -200.0 } else { [double]$_.Groups[1].Value } })
}
# Steps this run passed: each of those that writes evidence must have written
# it in this run, or its file check is not ok (a missing or stale file is not
# a skipped check).
$passedSteps = @()
foreach ($rj in @(Get-ChildItem -LiteralPath $out -Filter '*-results.json' -ErrorAction SilentlyContinue |
		Where-Object { $_.LastWriteTime -gt $runStart })) {
	$passedSteps += @((Get-Content -LiteralPath $rj.FullName -Raw | ConvertFrom-Json).results |
		Where-Object { $_.status -eq 'pass' } | ForEach-Object { $_.step })
}
$alertJson = Join-Path $out 'alert-recording.json'
$alertFresh = (Test-Path $alertJson) -and ((Get-Item $alertJson).LastWriteTime -gt $runStart)
if (-not $alertFresh -and $passedSteps -contains 'alerts') {
	$checks['alertRecording'] = [ordered]@{ ok = $false; why = 'the alerts step passed but wrote no alert-recording.json in this run' }
}
if ($alertFresh) {
	$a = Get-Content $alertJson -Raw | ConvertFrom-Json
	$rec = $a.recording
	$ErrorActionPreference = 'Continue'
	$vs = (& $FFprobe -v error -select_streams v:0 -show_entries stream=width,height,r_frame_rate -of json $rec 2>$null | Out-String | ConvertFrom-Json).streams[0]
	$W = [int]$vs.width; $H = [int]$vs.height
	$fr = $vs.r_frame_rate -split '/'; $fps = [double]$fr[0] / [double]$fr[1]
	$gw = 96; $gh = 54; $fsz = $gw * $gh
	function Get-Changed([byte[]]$G, [int]$Ref, [int]$I) {
		$n = 0; $o1 = $Ref * $fsz; $o2 = $I * $fsz
		for ($k = 0; $k -lt $fsz; $k++) { if ([Math]::Abs([int]$G[$o1 + $k] - [int]$G[$o2 + $k]) -gt 10) { $n++ } }
		return $n
	}
	function Get-Onset([byte[]]$G, [int]$Ref, [int]$From) {
		$frames = [int]($G.Length / $fsz)
		for ($i = $From; $i -lt $frames; $i++) { if ((Get-Changed $G $Ref $i) -ge 3) { return $i } }
		return -1
	}
	$grayRec = Join-Path $out 'alert-rec.gray'
	$grayRef = Join-Path $out 'alert-ref.gray'
	# Both streams on the file's timeline from t=0 (padding where a stream starts later).
	& $FFmpeg -hide_banner -v error -y -i $rec -vf "fps=fps=$($vs.r_frame_rate):start_time=0,scale=${gw}:${gh}:flags=area,format=gray" -f rawvideo $grayRec 2>$null
	# Reference: the same clip over the same backdrop, picture and sound both from t=0.
	$clip = (& $FFprobe -v error -select_streams v:0 -show_entries stream=width,height -of json $a.video 2>$null | Out-String | ConvertFrom-Json).streams[0]
	$cw = [int]([Math]::Round([int]$clip.width * $H / 1080.0 / 2) * 2); $ch = [int]([Math]::Round([int]$clip.height * $H / 1080.0 / 2) * 2)
	$y = [int]($H * 0.04)
	& $FFmpeg -hide_banner -v error -y -f lavfi -i "color=c=0x222A3A:s=${W}x${H}:r=$($vs.r_frame_rate):d=12" -c:v libvpx-vp9 -i $a.video -filter_complex "[1:v]scale=${cw}:${ch}[c];[0:v][c]overlay=x=(W-w)/2:y=${y}:eof_action=pass:format=auto,scale=${gw}:${gh}:flags=area,format=gray" -f rawvideo $grayRef 2>$null
	$gRec = [IO.File]::ReadAllBytes($grayRec); $gRef = [IO.File]::ReadAllBytes($grayRef)
	$recRms = Get-Rms $rec; $refRms = Get-Rms $a.audio
	$ms2f = { param($ms) [int][Math]::Floor($ms / 1000.0 * $fps) }
	# Audition window: the program must stay still and silent.
	$aRef = & $ms2f ([Math]::Max(0, $a.auditionFromMs - 400))
	$auditionMaxPx = 0
	for ($i = $aRef + 1; $i -le (& $ms2f ($a.auditionToMs + 300)); $i++) { $auditionMaxPx = [Math]::Max($auditionMaxPx, (Get-Changed $gRec $aRef $i)) }
	$w0 = [int](($a.auditionFromMs - 300) / 10); $w1 = [int](($a.testAtMs - 150) / 10)
	$auditionMaxDb = ($recRms[[Math]::Max(0, $w0)..[Math]::Max(0, $w1)] | Measure-Object -Maximum).Maximum
	# Alert: onsets in the recording vs. the reference.
	$tRef = & $ms2f ($a.testAtMs - 400)
	$vRecF = Get-Onset $gRec $tRef ($tRef + 1)
	$vRefF = Get-Onset $gRef 0 1
	# Sound: where the reference's level curve (dB, 10 ms steps) fits the recording best. A fixed
	# threshold would not do: the alert plays below full volume and a quiet start crosses it late.
	$w0 = [int][Math]::Floor(($a.testAtMs - 400) / 10)
	$refLen = [Math]::Min(600, $refRms.Count); $maxLag = [Math]::Min(250, $recRms.Count - $w0 - $refLen - 1)
	$f = New-Object double[] $refLen; $mf = 0.0
	for ($i = 0; $i -lt $refLen; $i++) { $f[$i] = [Math]::Max($refRms[$i], -70.0); $mf += $f[$i] }
	$mf /= $refLen; $sf = 0.0; for ($i = 0; $i -lt $refLen; $i++) { $f[$i] -= $mf; $sf += $f[$i] * $f[$i] }
	$aLag = -1; $aCorr = -2.0
	for ($lag = 0; $lag -le $maxLag; $lag++) {
		$ms = 0.0; for ($i = 0; $i -lt $refLen; $i++) { $ms += [Math]::Max($recRms[$w0 + $lag + $i], -70.0) }
		$ms /= $refLen; $num = 0.0; $ss = 0.0
		for ($i = 0; $i -lt $refLen; $i++) { $x = [Math]::Max($recRms[$w0 + $lag + $i], -70.0) - $ms; $num += $x * $f[$i]; $ss += $x * $x }
		if ($ss -gt 0 -and $sf -gt 0) { $c = $num / [Math]::Sqrt($ss * $sf); if ($c -gt $aCorr) { $aCorr = $c; $aLag = $lag } }
	}
	$vRecMs = $vRecF / $fps * 1000; $vRefMs = $vRefF / $fps * 1000
	# Where each clip's own t=0 lands in the recording.
	$videoT0 = $vRecMs - $vRefMs; $audioT0 = ($w0 + $aLag) * 10
	$syncErr = [Math]::Round($audioT0 - $videoT0, 1)
	$frames = Join-Path $out 'alert-frames'
	New-Item -ItemType Directory -Force -Path $frames | Out-Null
	& $FFmpeg -hide_banner -v error -y -ss ([Math]::Max(0, ($a.testAtMs - 500) / 1000.0)) -i $rec -t 7 -vf 'fps=2,scale=480:-1,tile=5x3' -frames:v 1 (Join-Path $frames 'contact.png') 2>$null
	Remove-Item -LiteralPath $grayRec, $grayRef -Force -ErrorAction SilentlyContinue
	$ErrorActionPreference = 'Stop'
	$found = ($vRecF -ge 0) -and ($vRefF -ge 0) -and ($aLag -ge 0)
	$checks['alertRecording'] = [ordered]@{ size = "${W}x${H}"; fps = [Math]::Round($fps, 2)
		auditionProgramMaxChangedPx = $auditionMaxPx; auditionProgramMaxRmsDb = $auditionMaxDb
		pictureStartAfterTestMs = [Math]::Round($videoT0 - $a.testAtMs); soundStartAfterTestMs = [Math]::Round($audioT0 - $a.testAtMs)
		soundFitCorrelation = [Math]::Round($aCorr, 3); syncErrorMs = $syncErr
		ok = ($found -and $auditionMaxPx -le 2 -and $auditionMaxDb -lt -60 -and $aCorr -ge 0.9 -and [Math]::Abs($syncErr) -le 70) }
}
$syncJson = Join-Path $out 'alert-sync.json'
$syncFresh = (Test-Path $syncJson) -and ((Get-Item $syncJson).LastWriteTime -gt $runStart)
if (-not $syncFresh -and $passedSteps -contains 'alertsync') {
	$checks['alertSync'] = [ordered]@{ ok = $false; why = 'the alertsync step passed but wrote no alert-sync.json in this run' }
}
if ($syncFresh) {
	$sj = Get-Content $syncJson -Raw | ConvertFrom-Json
	$rec = $sj.recording
	$ErrorActionPreference = 'Continue'
	$vs = (& $FFprobe -v error -select_streams v:0 -show_entries stream=r_frame_rate -of json $rec 2>$null | Out-String | ConvertFrom-Json).streams[0]
	$fr = $vs.r_frame_rate -split '/'; $fps = [double]$fr[0] / [double]$fr[1]
	# Mean picture level per frame and sound level per 10 ms, both from t=0.
	$txt = & $FFmpeg -hide_banner -nostats -i $rec -vf "fps=fps=$($vs.r_frame_rate):start_time=0,scale=320:180,signalstats,metadata=print:key=lavfi.signalstats.YAVG" -f null - 2>&1 | Out-String
	$luma = @([regex]::Matches($txt, 'YAVG=([\d.]+)') | ForEach-Object { [double]$_.Groups[1].Value })
	$rms = Get-Rms $rec
	$ErrorActionPreference = 'Stop'
	$vEdges = @(); for ($i = 1; $i -lt $luma.Count; $i++) { if ($luma[$i] - $luma[$i - 1] -ge 8) { $vEdges += $i / $fps * 1000 } }
	$aEdges = @(); for ($k = 1; $k -lt $rms.Count; $k++) { if ($rms[$k] -gt -30 -and $rms[$k - 1] -lt -50) { $aEdges += $k * 10 + 5 } }
	$segs = @(); $allOk = $true
	foreach ($seg in $sj.segments) {
		$from = $seg.atMs - 300; $to = $seg.atMs + 4000
		$v = @($vEdges | Where-Object { $_ -ge $from -and $_ -le $to } | Select-Object -First 2)
		$a = @($aEdges | Where-Object { $_ -ge $from -and $_ -le $to } | Select-Object -First 2)
		$off = @(); for ($j = 0; $j -lt [Math]::Min($v.Count, $a.Count); $j++) { $off += [Math]::Round($a[$j] - $v[$j], 1) }
		$ok = ($v.Count -eq 2) -and ($a.Count -eq 2)
		if ($seg.how -eq 'alert') { $ok = $ok -and (@($off | Where-Object { [Math]::Abs($_) -gt 45 }).Count -eq 0) }
		$allOk = $allOk -and $ok
		$segs += [ordered]@{ label = $seg.label; how = $seg.how
			boxAfterMarkMs = @($v | ForEach-Object { [Math]::Round($_ - $seg.atMs) }); toneAfterMarkMs = @($a | ForEach-Object { [Math]::Round($_ - $seg.atMs) })
			toneMinusBoxMs = $off; ok = $ok }
	}
	# A plain media file in the same recording is the baseline. Its own skew varies from run
	# to run (about 2 to 3.5 frames of audio lead, measured), so the alert may not be further
	# from zero than the baseline by more than one frame; each alert stays within 45 ms
	# (ITU-R BT.1359 detectability of audio lead).
	$base = @($segs | Where-Object { $_.how -like 'file*' } | ForEach-Object { $_.toneMinusBoxMs } | ForEach-Object { $_ })
	$alrt = @($segs | Where-Object { $_.how -eq 'alert' } | ForEach-Object { $_.toneMinusBoxMs } | ForEach-Object { $_ })
	$baseMean = if ($base.Count) { ($base | Measure-Object -Average).Average } else { 0 }
	$alertMean = if ($alrt.Count) { ($alrt | Measure-Object -Average).Average } else { 0 }
	$checks['alertSync'] = [ordered]@{ fps = [Math]::Round($fps, 2); boxEdges = $vEdges.Count; toneEdges = $aEdges.Count
		plainFileToneMinusBoxMs = [Math]::Round($baseMean, 1); alertToneMinusBoxMs = [Math]::Round($alertMean, 1); segments = $segs
		ok = ($allOk -and $base.Count -ge 2 -and $alrt.Count -ge 2 -and [Math]::Abs($alertMean) -le [Math]::Abs($baseMean) + 1000 / $fps) }
}
$checksFile = Join-Path $out 's3-file-checks.json'
[IO.File]::WriteAllText($checksFile, ($checks | ConvertTo-Json -Depth 5), (New-Object Text.UTF8Encoding $false))
Write-Host "File checks: $checksFile"
foreach ($k in $checks.Keys) { Write-Host ("  {0}: {1}" -f $k, $(if ($checks[$k].ok) { 'OK' } else { 'MISMATCH' })) }

if ($codes | Where-Object { $_ -ne 0 }) { exit 1 }
foreach ($k in $checks.Keys) { if (-not $checks[$k].ok) { exit 2 } }
exit 0

# SPDX-License-Identifier: GPL-2.0-or-later
#
# Stage 2 targeted QA against an isolated config folder and an isolated
# Credential Manager namespace. Streaming steps connect only to an ffmpeg
# RTMP listener on 127.0.0.1 that the app under test starts itself; nothing
# is sent to Twitch or any other service.
#
#   powershell -File scripts/run-qa-stage2.ps1 [-BrowserFixture C:\path\index.html] [-Clean]
#   powershell -File scripts/run-qa-stage2.ps1 -Only twitch,migration   (focused run)
#
# Generates its own test media with ffmpeg (alpha WebM, looping MP4,
# stinger), runs the app, then checks the produced files with ffprobe:
# stream files (H.264, size), the Twitch VOD track file, and the AV1
# recording (codec, 2560x1440, 60 fps, colour, one distinct tone per track).
# The owner's OBS Studio and Spindle Studio files are hashed before and after
# (service.json skipped by name); a change, or no owner file at all, exits 2.
param(
	[string]$OutRoot = (Join-Path $env:TEMP 'spindle-studio-qa-stage2'),
	[string]$Config = 'RelWithDebInfo',
	# The build folder (scripts/build.ps1 -BuildDir); build\x64 when empty.
	[string]$BuildDir = $env:SPINDLE_BUILD_DIR,
	[string]$FFmpeg = '',
	[string]$BrowserFixture = '',   # local HTML file; opened with ?demo=1&obs=1, never committed or logged
	[int]$RtmpPort = 19350,
	[switch]$Clean,
	[switch]$ChecksOnly,  # only re-run the ffprobe checks on the last run's files
	[string[]]$Only = @(), # focused run of these steps only (no restart run, no file checks)
	[double]$Scale = 0     # e.g. 1.5 for a 150% screenshot run (focused runs only)
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'qa-chromium-switches.ps1')
. (Join-Path $PSScriptRoot 'qa-owner-files.ps1')
# The owner's OBS Studio and Spindle Studio files are hashed before and after
# the runs (read only; service.json is skipped by name, never read).
$ownerObs = Join-Path $env:APPDATA 'obs-studio'
$ownerStudio = Join-Path $env:APPDATA 'Vatari\Spindle Studio'
function Get-OwnerHashes {
	$h = [ordered]@{}
	$files = @()
	if (Test-Path $ownerObs) { $files += Get-QaObsOwnerFiles $ownerObs }
	if (Test-Path $ownerStudio) {
		$files += Get-ChildItem (Join-Path $ownerStudio 'collections') -File -Filter *.json -ErrorAction SilentlyContinue
		$files += Get-ChildItem $ownerStudio -File -Filter 'settings.json' -ErrorAction SilentlyContinue
	}
	foreach ($f in $files) { $h[$f.FullName] = (Get-FileHash -Algorithm SHA256 $f.FullName).Hash }
	return $h
}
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

if ($Clean -and (Test-Path $OutRoot)) { Remove-Item -Recurse -Force $OutRoot }
$media = Join-Path $OutRoot 'media'
New-Item -ItemType Directory -Force -Path $media | Out-Null

function Invoke-FF([string[]]$FfArgs) {
	$p = Start-Process -FilePath $FFmpeg -ArgumentList (($FfArgs | ForEach-Object { '"' + $_ + '"' }) -join ' ') -NoNewWindow -Wait -PassThru -RedirectStandardError (Join-Path $OutRoot 'ffmpeg-gen.log')
	if ($p.ExitCode -ne 0) { throw "ffmpeg failed: $($FfArgs -join ' ')" }
}

# --- generated media (no third-party content) ---------------------------------
$alpha = Join-Path $media 'qa-alpha.webm'
$loop = Join-Path $media 'qa-loop.mp4'
$stinger = Join-Path $media 'qa-stinger.webm'
if (-not (Test-Path $alpha)) {
	Invoke-FF @('-y', '-f', 'lavfi', '-i', 'color=c=black@0.0:s=640x360:r=30:d=4,format=rgba',
		'-f', 'lavfi', '-i', 'color=c=0xC9B5EE:s=160x160:r=30:d=4',
		'-filter_complex', "[0][1]overlay=x='t*110':y=100:format=auto,format=yuva420p",
		'-c:v', 'libvpx-vp9', '-pix_fmt', 'yuva420p', '-auto-alt-ref', '0', '-b:v', '1M', $alpha)
}
if (-not (Test-Path $loop)) {
	Invoke-FF @('-y', '-f', 'lavfi', '-i', 'testsrc2=s=1280x720:r=30:d=4', '-f', 'lavfi', '-i', 'sine=f=660:d=4',
		'-c:v', 'libx264', '-pix_fmt', 'yuv420p', '-c:a', 'aac', '-shortest', $loop)
}
if (-not (Test-Path $stinger)) {
	Invoke-FF @('-y', '-f', 'lavfi', '-i', 'color=c=black@0.0:s=1280x720:r=30:d=1.2,format=rgba',
		'-f', 'lavfi', '-i', 'color=c=0xE7C6A9:s=1280x720:r=30:d=1.2',
		'-filter_complex', "[0][1]overlay=x='-1280+t*2200':y=0:format=auto,format=yuva420p",
		'-c:v', 'libvpx-vp9', '-pix_fmt', 'yuva420p', '-auto-alt-ref', '0', '-b:v', '2M', $stinger)
}

$browserUrl = ''
if ($BrowserFixture) {
	if (-not (Test-Path $BrowserFixture)) { throw "Browser fixture not found." }
	$browserUrl = ([Uri](Resolve-Path $BrowserFixture).Path).AbsoluteUri + '?demo=1&obs=1'
}

function Invoke-Qa([string]$Tag, [string[]]$Steps, [string]$ConfigDir, [string]$OutDir) {
	$script = [ordered]@{
		tag = $Tag; steps = $Steps; fixture = (Join-Path $OutRoot 'fixture\obs-config')
		recordSeconds = 8; perfSeconds = 10; av1Seconds = 10
		ffmpeg = $FFmpeg; rtmpPort = $RtmpPort
		browserUrl = $browserUrl; alphaWebm = $alpha; loopMp4 = $loop; stingerFile = $stinger
	}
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

$fixture = Join-Path $OutRoot 'fixture\obs-config'
if (-not (Test-Path $fixture)) {
	New-Item -ItemType Directory -Force -Path (Split-Path $fixture) | Out-Null
	Copy-Item -Recurse (Join-Path $root 'tests\fixtures\obs-config') $fixture
}

$cfg = Join-Path $OutRoot 'config'
$out = Join-Path $OutRoot 'out'
$codes = @()
$Only = @($Only | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
if ($Only.Count -gt 0) {
	$focusCfg = Join-Path $OutRoot 'config-focus'
	if (Test-Path $focusCfg) { Remove-Item -Recurse -Force $focusCfg }
	$focusTag = if ($Scale -gt 0) { 's2-focus-dpi' + [int]($Scale * 100) } else { 's2-focus' }
	$ownerBefore = Get-OwnerHashes
	$code = Invoke-Qa $focusTag (@('baseline') + $Only) $focusCfg $out
	$owner = Compare-QaOwnerHashes $ownerBefore (Get-OwnerHashes)
	Write-Host ("  ownerFilesUnchanged: {0} ({1} files)" -f $(if ($owner.ok) { 'OK' } else { 'NOT OK' }), $owner.files)
	if ($code -eq 0 -and -not $owner.ok) { exit 2 }
	exit $code
}
$ownerBefore = Get-OwnerHashes
if (-not $ChecksOnly) {
$steps = @('baseline', 'secrets', 'redaction', 'twitch', 'music', 'assets', 'filters', 'test-pattern', 'transitions', 'media', 'browser-source',
	'golive-sheet', 'stream-fail', 'stream-local', 'stream-vod', 'record-av1',
	'scene-crud', 'scene-switch', 'audio', 'settings', 'record', 'error-path', 'migration', 'perf-sample', 'maximized', 'persist-write')
$codes += Invoke-Qa 's2-run1' $steps $cfg $out
$codes += Invoke-Qa 's2-run2' @('baseline', 'persist-verify') $cfg $out
}

# --- file checks with ffprobe ---------------------------------------------------
$checks = [ordered]@{}
$checks['ownerFilesUnchanged'] = Compare-QaOwnerHashes $ownerBefore (Get-OwnerHashes)
function Probe([string]$File) {
	$ErrorActionPreference = 'Continue'
	$json = & $FFprobe -v error -show_streams -show_format -of json $File 2>$null
	if (-not $json) { return $null }
	return ($json | Out-String | ConvertFrom-Json)
}
function BandLevel([string]$File, [int]$Track, [int]$Hz) {
	$ErrorActionPreference = 'Continue'   # ffmpeg reports on stderr
	$o = & $FFmpeg -hide_banner -nostats -t 4 -i $File -map "0:a:$Track" -af "bandpass=f=$($Hz):width_type=q:w=8,volumedetect" -f null - 2>&1 | Out-String
	if ($o -match 'mean_volume:\s*(-?[\d.]+|-inf) dB') { if ($Matches[1] -eq '-inf') { return -200.0 } return [double]$Matches[1] }
	return -200.0
}

$streamList = Join-Path $out 'last-stream-files.txt'
if (Test-Path $streamList) {
	$i = 0
	foreach ($f in (Get-Content $streamList)) {
		$i++
		$pr = Probe $f
		$v = $pr.streams | Where-Object codec_type -eq 'video' | Select-Object -First 1
		$a = @($pr.streams | Where-Object codec_type -eq 'audio')
		# The first file's listener is killed mid-stream on purpose, so its FLV
		# header has no duration: count the video packets instead.
		$ErrorActionPreference = 'Continue'
		$packets = [int](& $FFprobe -v error -select_streams v:0 -count_packets -show_entries stream=nb_read_packets -of csv=p=0 $f 2>$null | Select-Object -First 1)
		$ErrorActionPreference = 'Stop'
		$checks["stream$i"] = [ordered]@{ video = "$($v.codec_name) $($v.width)x$($v.height)"; audio = $a.Count; seconds = [double]$pr.format.duration; videoPackets = $packets
			ok = ($v.codec_name -eq 'h264' -and $v.width -eq 1280 -and $v.height -eq 720 -and $packets -gt 120) }
	}
}
$vodList = Join-Path $out 'last-vod-file.txt'
if (Test-Path $vodList) {
	$f = (Get-Content $vodList | Select-Object -First 1)
	$pr = Probe $f
	$a = @($pr.streams | Where-Object codec_type -eq 'audio')
	$v = $pr.streams | Where-Object codec_type -eq 'video' | Select-Object -First 1
	$checks['vod'] = [ordered]@{ video = "$($v.codec_name) $($v.width)x$($v.height)"; audioStreamsSeenByFFmpeg = $a.Count
		note = 'The VOD track travels as Enhanced RTMP multitrack audio; the local listener records both tracks.'
		ok = ($v.codec_name -eq 'h264' -and $a.Count -eq 2) }
}
$av1List = Join-Path $out 'last-av1-recording.txt'
if (Test-Path $av1List) {
	$f = (Get-Content $av1List | Select-Object -First 1)
	$pr = Probe $f
	$v = $pr.streams | Where-Object codec_type -eq 'video' | Select-Object -First 1
	$a = @($pr.streams | Where-Object codec_type -eq 'audio')
	$tones = @(440, 1000, 2500)
	$trackResults = @()
	$tonesOk = $a.Count -ge 3
	for ($t = 0; $t -lt [Math]::Min(3, $a.Count); $t++) {
		$levels = @{}
		foreach ($hz in $tones) { $levels["$hz"] = BandLevel $f $t $hz }
		$best = [int]($levels.GetEnumerator() | Sort-Object Value -Descending | Select-Object -First 1).Key
		$trackResults += [ordered]@{ track = $t + 1; expectedHz = $tones[$t]; strongestHz = $best; levelsDb = $levels }
		if ($best -ne $tones[$t]) { $tonesOk = $false }
	}
	$checks['av1'] = [ordered]@{
		container = $pr.format.format_name; video = "$($v.codec_name) $($v.width)x$($v.height) $($v.r_frame_rate) $($v.pix_fmt) range=$($v.color_range) space=$($v.color_space)"
		audioTracks = $a.Count; seconds = [double]$pr.format.duration; tracks = $trackResults
		ok = ($v.codec_name -eq 'av1' -and $v.width -eq 2560 -and $v.height -eq 1440 -and $v.r_frame_rate -eq '60/1' -and $v.color_range -eq 'tv' -and $v.color_space -eq 'bt709' -and $tonesOk)
	}
}
# Encoder settings as libobs logged them for the AV1 recording.
$log = Get-ChildItem (Join-Path $cfg 'logs') -Filter '*.txt' -ErrorAction SilentlyContinue | Sort-Object LastWriteTime | Select-Object -Last 2
$nvencLines = @()
foreach ($l in $log) { $nvencLines += Select-String -Path $l.FullName -Pattern 'obs_nvenc_av1|rate_control|cqp|multipass|lookahead|preset|adaptive|aq|\[recording\]' -SimpleMatch:$false | Select-Object -First 80 | ForEach-Object { $_.Line } }
$checks['av1EncoderLog'] = $nvencLines
$checksFile = Join-Path $out 's2-file-checks.json'
[IO.File]::WriteAllText($checksFile, ($checks | ConvertTo-Json -Depth 6), (New-Object Text.UTF8Encoding $false))
Write-Host "File checks: $checksFile"
foreach ($k in $checks.Keys) { if ($checks[$k] -is [System.Collections.IDictionary]) { Write-Host ("  {0}: {1}" -f $k, $(if ($checks[$k].ok) { 'OK' } else { 'MISMATCH' })) } }

if ($codes | Where-Object { $_ -ne 0 }) { exit 1 }
foreach ($k in $checks.Keys) { if ($checks[$k] -is [System.Collections.IDictionary] -and -not $checks[$k].ok) { exit 2 } }
exit 0

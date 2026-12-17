# SPDX-License-Identifier: GPL-2.0-or-later
#
# Stage 4 QA against an isolated config folder. Like the Stage 3 script, it
# never writes to OBS Studio's folders, to Spindle Studio's own data folder or
# to any service, and it hashes the owner's files before and after to prove
# they did not change (OBS's service.json, which holds the stream key, is
# neither read nor hashed).
#
#   powershell -File scripts/run-qa-stage4.ps1 -Only alertstress,alertstress-tone -Load 28
#       (twenty alerts, spaced and queued back to back, recorded while 28 CPU
#        threads are kept busy; every alert's picture/sound offset is measured
#        against a one-file baseline in the same recording, and the sound is
#        searched for gaps)
#   powershell -File scripts/run-qa-stage4.ps1 -Only stage4
#       (the Stage 4 unit and integration checks, no recording)
#   powershell -File scripts/run-qa-stage4.ps1 -OutRoot <earlier run> -Reanalyse -Tag s4-again
#       (measures the recordings of an earlier alert-stress run again, without
#        starting the app)
#
# Exit codes: 0 every step passed and every file check is ok; 1 a step failed;
# 2 a file check is not ok (a step that skipped, an owner file added, removed or
# changed, a recording that did not measure up).
param(
	[string]$OutRoot = (Join-Path $env:TEMP 'spindle-studio-qa-stage4'),
	[string]$Config = 'RelWithDebInfo',
	# The build folder (scripts/build.ps1 -BuildDir); build\x64 when empty.
	[string]$BuildDir = $env:SPINDLE_BUILD_DIR,
	[string]$FFmpeg = '',
	[string[]]$Only = @('stage4'),
	[double]$Scale = 0,
	# Busy CPU threads kept running while the app runs (0: none). They are
	# stopped by process id when the run ends.
	[int]$Load = 0,
	# How many times the listed steps run, each in a fresh app.
	[int]$Repeat = 1,
	[string]$Tag = 's4',
	# Measure the alert-stress recordings already in -OutRoot instead of running.
	[switch]$Reanalyse
)
$ErrorActionPreference = 'Stop'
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
New-Item -ItemType Directory -Force -Path $media | Out-Null

# --- what must not change --------------------------------------------------------
$studioData = Join-Path $env:APPDATA 'Vatari\Spindle Studio'
$obsData = Join-Path $env:APPDATA 'obs-studio'
# OBS's shared game-capture hook (win-capture copies it there): Spindle Studio
# loads capture only when that copy would be a no-op, and this proves it.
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

# --- generated media (no third-party content) --------------------------------------
function Invoke-FF([string[]]$FfArgs) {
	$p = Start-Process -FilePath $FFmpeg -ArgumentList (($FfArgs | ForEach-Object { '"' + $_ + '"' }) -join ' ') -NoNewWindow -Wait -PassThru -RedirectStandardError (Join-Path $OutRoot 'ffmpeg-gen.log')
	if ($p.ExitCode -ne 0) { throw "ffmpeg failed: $($FfArgs -join ' ')" }
}
# A/V sync calibration (as in Stage 3): a white box and a 1 kHz tone that start
# together at 1.000 s and 2.500 s, as a transparent picture plus a separate
# sound (an alert pack with a follow clip) and as one file with both.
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
# A steady 200 Hz tone, quiet (-30 dBFS) and long enough for a stress run: any gap
# in the program sound shows as a dip in it. The alert's 1 kHz tone is told
# apart from it by filtering.
$stressTone = Join-Path $media 'steady-200hz.flac'
# Its level in the recordings, as every earlier run measured it (5 ms RMS windows
# after the 350 Hz low-pass: -51.9 to -52.0 dBFS, the app's mix and the source's
# volume included). A run more than 3 dB from it did not record the tone as set
# up, and the gap search below would not be calibrated.
$SteadyToneExpectedDb = -52.0
if (-not (Test-Path $stressTone)) {
	Invoke-FF @('-y', '-f', 'lavfi', '-i', 'sine=f=200:sample_rate=48000:d=600', '-af', 'volume=0.0447', '-ac', '2', '-c:a', 'flac', $stressTone)
}

# --- CPU load ------------------------------------------------------------------------
$loadProc = $null
function Start-Load {
	if ($Load -le 0) { return }
	$node = Get-Command node.exe -ErrorAction SilentlyContinue
	if (-not $node) { throw 'node.exe not found; -Load needs it for the busy threads.' }
	$js = "const {Worker}=require('worker_threads');for(let i=0;i<$Load;i++)new Worker('for(;;){}',{eval:true});setTimeout(()=>process.exit(0),3600000);"
	$script:loadProc = Start-Process -FilePath $node.Source -ArgumentList @('-e', "`"$js`"") -WindowStyle Hidden -PassThru
	Start-Sleep -Seconds 2
	Write-Host "CPU load: $Load busy threads (pid $($script:loadProc.Id))"
}
function Stop-Load {
	if ($script:loadProc -and -not $script:loadProc.HasExited) { Stop-Process -Id $script:loadProc.Id -Force }
	$script:loadProc = $null
}

function Invoke-Qa([string]$RunTag, [string[]]$Steps, [string]$ConfigDir, [string]$OutDir) {
	$script = [ordered]@{
		tag = $RunTag; steps = $Steps; fixture = (Join-Path $root 'tests\fixtures\obs-config')
		syncPack = $syncPack; syncFileA = $syncFileA; syncFileB = $syncFileB; stressTone = $stressTone
		ffmpeg = $FFmpeg; rtmpPort = 19380
	}
	$scriptFile = Join-Path $OutRoot "$RunTag.json"
	[IO.File]::WriteAllText($scriptFile, ($script | ConvertTo-Json), (New-Object Text.UTF8Encoding $false))
	$qaArgs = @('--config-dir', $ConfigDir, '--qa', $scriptFile, '--qa-out', $OutDir)
	if ($Scale -gt 0) { $qaArgs += @('--scale', $Scale.ToString([Globalization.CultureInfo]::InvariantCulture)) }
	$argLine = (($qaArgs + $SpindleChromiumSwitches) | ForEach-Object { '"' + $_ + '"' }) -join ' '
	$p = Start-Process -FilePath $exe -ArgumentList $argLine -WorkingDirectory $bin -PassThru -Wait
	$txt = Join-Path $OutDir "$RunTag-results.txt"
	if (Test-Path $txt) { Get-Content $txt | Select-String 'PASS|FAIL|SKIP|passed' | ForEach-Object { Write-Host $_.Line } }
	Write-Host "[$RunTag] exit code $($p.ExitCode)"
	return $p.ExitCode
}

# A launch without the Chromium switches (S4-23): the first process starts a copy
# of itself that has them and exits at once; the copy runs the QA script. The copy's
# s4switches result names the first process and lists the app's switches, which
# must be the ones scripts/qa-chromium-switches.ps1 gives every launcher.
function Test-Relaunch([string]$OutDir) {
	$cfg = Join-Path $OutRoot 'config-relaunch'
	if (Test-Path $cfg) { Remove-Item -Recurse -Force $cfg }
	$runTag = "$Tag-relaunch"
	$script = [ordered]@{ tag = $runTag; steps = @('baseline', 's4switches') }
	$scriptFile = Join-Path $OutRoot "$runTag.json"
	[IO.File]::WriteAllText($scriptFile, ($script | ConvertTo-Json), (New-Object Text.UTF8Encoding $false))
	$res = Join-Path $OutDir "$runTag-results.json"
	Remove-Item -LiteralPath $res -Force -ErrorAction SilentlyContinue
	$argLine = (@('--config-dir', $cfg, '--qa', $scriptFile, '--qa-out', $OutDir) | ForEach-Object { '"' + $_ + '"' }) -join ' '
	$clock = [Diagnostics.Stopwatch]::StartNew()
	$p = Start-Process -FilePath $exe -ArgumentList $argLine -WorkingDirectory $bin -PassThru
	$null = $p.Handle # keeps the exit code readable after the process ends
	$firstExited = $p.WaitForExit(15000)
	$firstMs = $clock.ElapsedMilliseconds
	$firstCode = if ($firstExited) { $p.ExitCode } else { $null }
	if (-not $firstExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
	while (-not (Test-Path $res) -and $clock.Elapsed.TotalSeconds -lt 180) { Start-Sleep -Milliseconds 500 }
	$data = $null
	if (Test-Path $res) {
		Start-Sleep -Milliseconds 500
		$j = Get-Content $res -Raw | ConvertFrom-Json
		$step = @($j.results | Where-Object { $_.step -eq 's4switches' }) | Select-Object -First 1
		if ($step) { $data = $step.data }
	}
	if ($data -and $data.pid) {
		# The copy ends by itself once its results are written.
		Wait-Process -Id ([int]$data.pid) -Timeout 60 -ErrorAction SilentlyContinue
	}
	$listsAgree = $data -and ((@($data.switches) -join '|') -eq ($SpindleChromiumSwitches -join '|'))
	return [ordered]@{
		firstPid = $p.Id; firstExitCode = $firstCode; firstExitMs = $firstMs
		copyPid = if ($data) { $data.pid } else { $null }; copyState = if ($data) { $data.state } else { $null }
		relaunchedFrom = if ($data) { $data.relaunchedFrom } else { $null }
		onCommandLine = if ($data) { $data.onCommandLine } else { $null }; scriptListAgrees = [bool]$listsAgree
		ok = [bool]($firstExited -and $firstCode -eq 0 -and $firstMs -lt 5000 -and $data -and $data.state -eq 'present' -and
			[int]$data.relaunchedFrom -eq $p.Id -and [int]$data.pid -ne $p.Id -and $data.onCommandLine -and $listsAgree)
	}
}

# --- measuring a recording ------------------------------------------------------------
# Sound level (RMS dBFS) per window of $Win samples at 48 kHz, on the file's timeline from t=0,
# after an optional filter.
function Get-Rms([string]$File, [string]$Filter = '', [int]$Win = 480) {
	$chain = 'aresample=48000:async=1:first_pts=0'
	if ($Filter) { $chain += ",$Filter" }
	$chain += ",asetnsamples=n=${Win}:p=0,astats=metadata=1:reset=1,ametadata=print:key=lavfi.astats.Overall.RMS_level"
	$txt = & $FFmpeg -hide_banner -nostats -i $File -map 0:a:0 -af $chain -f null - 2>&1 | Out-String
	return @([regex]::Matches($txt, 'RMS_level=(-?[\d.]+|-inf)') | ForEach-Object { if ($_.Groups[1].Value -eq '-inf') { -200.0 } else { [double]$_.Groups[1].Value } })
}
# Stretches where every sample of the (filtered) sound stays below $NoiseDb dBFS for
# at least $MinS seconds, at sample resolution (ffmpeg silencedetect), on the same
# timeline as Get-Rms. Returns start and end in seconds; a stretch still open at
# the end of the file ends there.
function Get-Silences([string]$File, [string]$Filter, [double]$NoiseDb, [double]$MinS) {
	$inv = [Globalization.CultureInfo]::InvariantCulture
	$chain = 'aresample=48000:async=1:first_pts=0'
	if ($Filter) { $chain += ",$Filter" }
	$chain += ',silencedetect=noise=' + $NoiseDb.ToString('0.00', $inv) + 'dB:duration=' + $MinS.ToString('0.0000', $inv)
	$txt = & $FFmpeg -hide_banner -nostats -i $File -map 0:a:0 -af $chain -f null - 2>&1 | Out-String
	$out = @()
	$start = $null
	foreach ($m in [regex]::Matches($txt, 'silence_(start|end): (-?[\d.]+)')) {
		$v = [double]::Parse($m.Groups[2].Value, $inv)
		if ($m.Groups[1].Value -eq 'start') { $start = $v }
		elseif ($null -ne $start) { $out += [pscustomobject]@{ start = $start; end = $v }; $start = $null }
	}
	if ($null -ne $start) { $out += [pscustomobject]@{ start = $start; end = [double]::PositiveInfinity } }
	return $out
}
function Get-Median([double[]]$Values) {
	if (-not $Values -or $Values.Count -eq 0) { return $null }
	$s = $Values | Sort-Object
	$n = $s.Count
	if ($n % 2) { return [double]$s[[int](($n - 1) / 2)] }
	return ([double]$s[$n / 2 - 1] + [double]$s[$n / 2]) / 2
}
function Get-Percentile([double[]]$Values, [double]$P) {
	if (-not $Values -or $Values.Count -eq 0) { return $null }
	$s = @($Values | Sort-Object)
	$i = [Math]::Min($s.Count - 1, [int][Math]::Ceiling($P / 100.0 * $s.Count) - 1)
	return [double]$s[[Math]::Max(0, $i)]
}

# One alert-stress recording: per-alert offsets against the one-file baseline,
# gaps inside each tone burst and (with the steady tone) anywhere, and audio
# buffering the log reports during the run.
function Measure-AlertStress([string]$JsonFile, [string]$LogDir) {
	$sj = Get-Content $JsonFile -Raw | ConvertFrom-Json
	$rec = $sj.recording
	$ErrorActionPreference = 'Continue'
	$vs = (& $FFprobe -v error -select_streams v:0 -show_entries stream=r_frame_rate -of json $rec 2>$null | Out-String | ConvertFrom-Json).streams[0]
	$fr = $vs.r_frame_rate -split '/'; $fps = [double]$fr[0] / [double]$fr[1]
	$txt = & $FFmpeg -hide_banner -nostats -i $rec -vf "fps=fps=$($vs.r_frame_rate):start_time=0,scale=320:180,signalstats,metadata=print:key=lavfi.signalstats.YAVG" -f null - 2>&1 | Out-String
	$luma = @([regex]::Matches($txt, 'YAVG=([\d.]+)') | ForEach-Object { [double]$_.Groups[1].Value })
	# The 1 kHz bursts, with the 200 Hz steady tone filtered out, in 1 ms windows.
	$hp = 'highpass=f=600,highpass=f=600'
	$rms1 = Get-Rms $rec $hp 48
	# The steady tone, with the bursts filtered out.
	$steady = if ($sj.tone) { Get-Rms $rec 'lowpass=f=350,lowpass=f=350' 240 } else { @() }
	$ErrorActionPreference = 'Stop'

	$vEdges = @(); for ($i = 1; $i -lt $luma.Count; $i++) { if ($luma[$i] - $luma[$i - 1] -ge 8) { $vEdges += $i / $fps * 1000 } }
	# A burst starts at the first window above -30 dBFS after at least 40 ms below
	# -45 dBFS. The window just before it is left out of that test: a burst that
	# starts inside it leaves it anywhere between the two levels (with 10 ms windows
	# and a strict silent-then-loud pair, about one burst in thirty went unseen).
	# A gap shorter than 40 ms inside a burst is therefore not a new burst; it is
	# counted below.
	$aEdges = @()
	$lastLoud = -100000
	for ($k = 2; $k -lt $rms1.Count; $k++) {
		if ($rms1[$k - 2] -gt -45) { $lastLoud = $k - 2 }
		if ($rms1[$k] -gt -30 -and $rms1[$k - 1] -le -30 -and ($k - $lastLoud) -gt 41) { $aEdges += $k + 0.5 }
	}
	$segs = @()
	$burstGaps = @()
	foreach ($seg in $sj.segments) {
		$from = $seg.atMs - 300; $to = $seg.atMs + 4500
		$v = @($vEdges | Where-Object { $_ -ge $from -and $_ -le $to } | Select-Object -First 2)
		$a = @($aEdges | Where-Object { $_ -ge $from -and $_ -le $to } | Select-Object -First 2)
		$off = @(); for ($j = 0; $j -lt [Math]::Min($v.Count, $a.Count); $j++) { $off += [Math]::Round($a[$j] - $v[$j], 1) }
		# Gaps inside each 300 ms burst: 1 ms windows more than 6 dB below the burst's median.
		$gapMs = 0
		foreach ($edge in $a) {
			$w0 = [int][Math]::Floor($edge) + 5; $w1 = [int][Math]::Floor($edge) + 290
			if ($w1 -ge $rms1.Count) { continue }
			$win = @($rms1[$w0..$w1])
			$med = Get-Median $win
			$low = @($win | Where-Object { $_ -lt $med - 6 }).Count
			$gapMs = [Math]::Max($gapMs, $low)
		}
		if ($gapMs -gt 0) { $burstGaps += [ordered]@{ label = $seg.label; gapMs = $gapMs } }
		# The two bursts are 1500 ms apart in the file. Sound that slips during
		# playback (a tick of silence pushed in, the rest played later) shows here.
		$spacing = if ($a.Count -eq 2) { [Math]::Round($a[1] - $a[0], 1) } else { $null }
		$segs += [ordered]@{ label = $seg.label; how = $seg.how; atMs = [Math]::Round($seg.atMs)
			boxAfterMarkMs = @($v | ForEach-Object { [Math]::Round($_ - $seg.atMs) }); toneAfterMarkMs = @($a | ForEach-Object { [Math]::Round($_ - $seg.atMs, 1) })
			toneMinusBoxMs = $off; burstGapMs = $gapMs; burstSpacingMs = $spacing; found = ($v.Count -eq 2 -and $a.Count -eq 2) }
	}
	# Gaps in the steady tone, from 2 s in to 1 s before the end. Its level is the
	# median of the 5 ms RMS windows. A gap is found at sample resolution: every
	# sample below half the tone's peak (RMS + 3.01 dB - 6.02 dB) for 2 ms or more.
	# A 200 Hz sine stays below half its peak for 0.83 ms around each zero crossing,
	# so the tone itself never trips it; a dropout of 2 ms or more always does (5 ms
	# windows could hide a dropout that straddled two of them). The measured length
	# includes the below-half stretch of the wave on each side, up to 0.83 ms each,
	# so it can read up to about 1.7 ms long: the 5 ms gate is conservative and can
	# flag a dropout from about 3.3 ms.
	$steadyGaps = @()
	$steadyMedian = $null
	$steadyProblems = @()
	if ($sj.tone) {
		if ($steady.Count -gt 1000) {
			$i0 = 400; $i1 = $steady.Count - 200
			$med = Get-Median @($steady[$i0..$i1])
			$steadyMedian = [Math]::Round($med, 1)
			if ([Math]::Abs($med - $SteadyToneExpectedDb) -gt 3) {
				$steadyProblems += ('steady tone at {0} dBFS, expected {1} +/- 3 dB' -f $steadyMedian, $SteadyToneExpectedDb)
			}
			$from = 2.0; $to = $steady.Count * 0.005 - 1.0
			$ErrorActionPreference = 'Continue'
			$sil = @(Get-Silences $rec 'lowpass=f=350,lowpass=f=350' ($med - 3.0) 0.002)
			$ErrorActionPreference = 'Stop'
			foreach ($g in $sil) {
				$a0 = [Math]::Max($g.start, $from); $a1 = [Math]::Min($g.end, $to)
				if ($a1 -gt $a0) { $steadyGaps += [ordered]@{ atMs = [Math]::Round($a0 * 1000, 1); ms = [Math]::Round(($a1 - $a0) * 1000, 1) } }
			}
		} else {
			$steadyProblems += 'the steady tone is missing from the recording'
		}
	}
	# Audio buffering the log reports after the recording started.
	$buffering = @()
	$log = Get-ChildItem $LogDir -Filter 'spindle-*.txt' -ErrorAction SilentlyContinue | Sort-Object LastWriteTime | Select-Object -Last 1
	if ($log -and $sj.recordingActiveAt) {
		$t0 = [TimeSpan]::Parse($sj.recordingActiveAt)
		foreach ($line in (Get-Content $log.FullName)) {
			if ($line -match '^(\d\d:\d\d:\d\d\.\d{3}) .*adding (\d+) milliseconds of audio buffering.*source: (.*)\)') {
				$t = [TimeSpan]::Parse($Matches[1])
				if ($t -ge $t0) { $buffering += [ordered]@{ atMs = [Math]::Round(($t - $t0).TotalMilliseconds); ms = [int]$Matches[2]; source = $Matches[3] } }
			}
		}
	}
	$base = @($segs | Where-Object { $_.how -eq 'file' } | ForEach-Object { $_.toneMinusBoxMs } | ForEach-Object { [double]$_ })
	$baseMean = if ($base.Count) { ($base | Measure-Object -Average).Average } else { 0 }
	$perAlert = @($segs | Where-Object { $_.how -like 'alert*' -and $_.toneMinusBoxMs.Count -gt 0 } | ForEach-Object { ($_.toneMinusBoxMs | Measure-Object -Average).Average })
	$rel = @($perAlert | ForEach-Object { $_ - $baseMean })
	$absRel = @($rel | ForEach-Object { [Math]::Abs($_) })
	$byPhase = [ordered]@{}
	foreach ($ph in @('alert-spaced', 'alert-queued')) {
		$vals = @($segs | Where-Object { $_.how -eq $ph -and $_.toneMinusBoxMs.Count -gt 0 } | ForEach-Object { ($_.toneMinusBoxMs | Measure-Object -Average).Average })
		$byPhase[$ph] = [ordered]@{ count = $vals.Count; median = (Get-Median $vals); min = ($vals | Measure-Object -Minimum).Minimum; max = ($vals | Measure-Object -Maximum).Maximum }
	}
	$missing = @($segs | Where-Object { -not $_.found } | ForEach-Object { $_.label })
	$slips = @($segs | Where-Object { $null -ne $_.burstSpacingMs -and [Math]::Abs($_.burstSpacingMs - 1500) -gt 3 } |
		ForEach-Object { [ordered]@{ label = $_.label; spacingMs = $_.burstSpacingMs } })
	$medRel = Get-Median $rel
	$p95 = Get-Percentile $absRel 95
	$ready = @($sj.readyMs | ForEach-Object { [double]$_ })
	$result = [ordered]@{ fps = [Math]::Round($fps, 2); tone = [bool]$sj.tone
		alerts = $perAlert.Count; notFound = $missing
		plainFileToneMinusBoxMs = [Math]::Round($baseMean, 1); baselineSegments = $base
		alertMedianVsBaselineMs = if ($null -ne $medRel) { [Math]::Round($medRel, 1) } else { $null }
		alertP95AbsVsBaselineMs = if ($null -ne $p95) { [Math]::Round($p95, 1) } else { $null }
		alertMaxAbsVsBaselineMs = if ($absRel.Count) { [Math]::Round(($absRel | Measure-Object -Maximum).Maximum, 1) } else { $null }
		byPhase = $byPhase
		readyMsMedian = (Get-Median $ready); readyMsMax = ($ready | Measure-Object -Maximum).Maximum
		burstGaps = $burstGaps; burstSpacingSlips = $slips; steadyToneMedianDb = $steadyMedian; steadyToneGaps = $steadyGaps
		steadyToneProblems = $steadyProblems
		bufferingAdded = $buffering; faderMoves = @($sj.faderMoves); segments = $segs }
	# Pre-registered gates (Stage 4 plan): every alert found; median within 25 ms of the
	# baseline and 95% within 40 ms; no gap over 5 ms in any burst or in the steady tone;
	# faders unchanged. Added after the first no-load runs (S4-03, S4-04): the two
	# bursts of every segment 1500 ms apart, within 3 ms. Audio buffering added is
	# reported, not gated (see STAGE4_FINDINGS.md). With the steady tone: a dropout of
	# 5 ms or more fails (found at sample resolution, see above), and so does a tone
	# that is missing or not at its level.
	$result['ok'] = ($missing.Count -eq 0 -and $perAlert.Count -ge 20 -and $null -ne $medRel -and [Math]::Abs($medRel) -le 25 -and
		$p95 -le 40 -and @($burstGaps | Where-Object { $_.gapMs -gt 5 }).Count -eq 0 -and $slips.Count -eq 0 -and
		@($steadyGaps | Where-Object { $_.ms -ge 5 }).Count -eq 0 -and $steadyProblems.Count -eq 0 -and @($sj.faderMoves).Count -eq 0)
	return $result
}

# The audio buffering floor (S4-04): the engine reports it gave the floor at
# start, and libobs's own first buffering line is the floor's, of that size.
function Get-FloorCheck([string]$LogDir, [int]$Ms = 64) {
	$log = Get-ChildItem $LogDir -Filter 'spindle-*.txt' -ErrorAction SilentlyContinue | Sort-Object LastWriteTime | Select-Object -Last 1
	if (-not $log) { return [ordered]@{ engine = $null; libobs = $null; ok = $false } }
	$lines = Get-Content $log.FullName
	# The engine's own summary line; libobs's line names the floor source too
	# ("source: Audio buffering floor") and must not be taken for it.
	$given = @($lines | Where-Object { $_ -match '\[engine\] audio buffering floor' } | Select-Object -First 1)
	$first = @($lines | Where-Object { $_ -match 'milliseconds of audio buffering' } | Select-Object -First 1)
	$ok = ($given.Count -eq 1 -and $given[0] -match "floor of $Ms ms given \(libobs had 0 ms, asked for $Ms ms more\)" -and
		$first.Count -eq 1 -and $first[0] -match "adding $Ms milliseconds of audio buffering, total audio buffering is now $Ms milliseconds \(source: Audio buffering floor\)")
	return [ordered]@{
		engine = if ($given.Count) { $given[0] -replace '^.*\[engine\] ', '' } else { $null }
		libobs = if ($first.Count) { $first[0] -replace '^\S+ \[\w+\] ', '' } else { $null }
		ok = $ok }
}

# The colour of one frame of a recording: ffmpeg scales it to one pixel.
function Get-FrameColour([string]$File, [double]$AtS) {
	$tmp = Join-Path $OutRoot 'frame-probe.rgb'
	if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Force }
	$t = $AtS.ToString('0.000', [Globalization.CultureInfo]::InvariantCulture)
	& $FFmpeg -v error -y -ss $t -i $File -frames:v 1 -vf 'scale=1:1:flags=area' -f rawvideo -pix_fmt rgb24 $tmp 2>$null
	$b = if (Test-Path -LiteralPath $tmp) { [IO.File]::ReadAllBytes($tmp) } else { @() }
	if ($b.Length -lt 3) { return [ordered]@{ atS = [Math]::Round($AtS, 3); rgb = $null; colour = 'none' } }
	$c = if ($b[0] -gt 160 -and $b[1] -lt 80 -and $b[2] -lt 80) { 'red' }
		elseif ($b[2] -gt 160 -and $b[0] -lt 80 -and $b[1] -lt 80) { 'blue' } else { 'other' }
	return [ordered]@{ atS = [Math]::Round($AtS, 3); rgb = ('{0},{1},{2}' -f $b[0], $b[1], $b[2]); colour = $c }
}

# Studio Mode (s4studio): Program is red and the staged Preview blue until the
# cut, so every frame before it must be red; then blue; red again after the
# cut made in the middle of a fade. Times are from the step's own clock, which
# starts when the recording is seen active (the file starts slightly earlier),
# so each sample keeps 400 ms or more from a switch.
function Measure-StudioRecording([string]$JsonFile) {
	$j = Get-Content -Raw -LiteralPath $JsonFile | ConvertFrom-Json
	$file = [string]$j.recording
	$res = [ordered]@{ recording = (Split-Path -Leaf $file); samples = @(); mismatches = 0; ok = $false }
	if (-not $file -or -not (Test-Path -LiteralPath $file)) { $res['error'] = 'recording missing'; return $res }
	$cut = [double]$j.cutAtMs / 1000.0
	$final = [double]$j.finalCutAtMs / 1000.0
	$stop = [double]$j.stopAtMs / 1000.0
	$plan = @()
	for ($t = 0.25; $t -le $cut - 0.4; $t += 0.25) { $plan += , @($t, 'red', 'staged in Preview, not committed') }
	$plan += , @(($cut + 0.5), 'blue', 'after Cut')
	$plan += , @(($cut + 1.0), 'blue', 'after Cut')
	$plan += , @(($final + 0.7), 'red', 'after Cut in the middle of a fade')
	$plan += , @(($stop - 0.5), 'red', 'end')
	$samples = @()
	$bad = 0
	foreach ($p in $plan) {
		$s = Get-FrameColour $file ([double]$p[0])
		$s['expected'] = $p[1]
		$s['phase'] = $p[2]
		if ($s.colour -ne $p[1]) { $bad++ }
		$samples += , $s
	}
	$res['samples'] = $samples
	$res['mismatches'] = $bad
	$res['ok'] = ($bad -eq 0 -and $samples.Count -ge 8)
	return $res
}

# --- measuring an earlier run again ----------------------------------------------------
if ($Reanalyse) {
	$out = Join-Path $OutRoot 'out'
	$stress = @()
	$floorsAgain = @()
	for ($r = 1; $r -le 20; $r++) {
		$cfg = Join-Path $OutRoot "config-$r"
		if (-not (Test-Path $cfg)) { break }
		foreach ($name in @('alert-stress', 'alert-stress-tone')) {
			$jf = Join-Path $out "$name-run$r.json"
			if (-not (Test-Path $jf)) { continue }
			$m = Measure-AlertStress $jf (Join-Path $cfg 'logs')
			$m['run'] = $r
			$stress += $m
		}
		$f = Get-FloorCheck (Join-Path $cfg 'logs')
		$f['run'] = $r
		$floorsAgain += $f
	}
	$checks = [ordered]@{ alertStress = [ordered]@{ runs = $stress; ok = ($stress.Count -gt 0 -and @($stress | Where-Object { -not $_.ok }).Count -eq 0) }
		audioFloor = [ordered]@{ runs = $floorsAgain; ok = ($floorsAgain.Count -gt 0 -and @($floorsAgain | Where-Object { -not $_.ok }).Count -eq 0) } }
	$checksFile = Join-Path $out "$Tag-file-checks.json"
	[IO.File]::WriteAllText($checksFile, ($checks | ConvertTo-Json -Depth 7), (New-Object Text.UTF8Encoding $false))
	Write-Host "Measured again: $checksFile"
	foreach ($m in $stress) {
		Write-Host ("  run {0} tone={1}: {2} alerts, not found [{3}], median {4} ms, p95 {5} ms; burst gaps [{6}]; slips [{7}]; ok {8}" -f
			$m.run, $m.tone, $m.alerts, ($m.notFound -join ', '), $m.alertMedianVsBaselineMs, $m.alertP95AbsVsBaselineMs,
			((@($m.burstGaps) | ForEach-Object { '{0} {1} ms' -f $_.label, $_.gapMs }) -join ', '),
			((@($m.burstSpacingSlips) | ForEach-Object { '{0} {1} ms' -f $_.label, $_.spacingMs }) -join ', '), $m.ok)
	}
	foreach ($f in $floorsAgain) { Write-Host ("  run {0} floor: {1}; ok {2}" -f $f.run, $f.engine, $f.ok) }
	if (-not $checks.alertStress.ok -or -not $checks.audioFloor.ok) { exit 2 }
	exit 0
}

# --- run ---------------------------------------------------------------------------
$before = Get-Hashes
$runStart = Get-Date
$out = Join-Path $OutRoot 'out'
New-Item -ItemType Directory -Force -Path $out | Out-Null
$Only = @($Only | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
# 'stage4' stands for the Stage 4 checks that need no recording analysis here.
$Only = @($Only | ForEach-Object { if ($_ -eq 'stage4') { 's4switches', 's4quiet', 's4insights', 's4nowplaying', 's4audioprops', 's4studio', 's4hotkeys', 's4scenes', 's4chat', 's4flow', 's4activity', 's4nativeclip', 's4minimize', 's4findings', 's4overlaysync', 's4quit', 's4layout', 's4chatstall' } else { $_ } })
$codes = @()
$checks = [ordered]@{}
$stress = @()
$floors = @()
$studio = @()
$skipped = @()
Start-Load
try {
	for ($r = 1; $r -le [Math]::Max(1, $Repeat); $r++) {
		$cfg = Join-Path $OutRoot "config-$r"
		if (Test-Path $cfg) { Remove-Item -Recurse -Force $cfg }
		$codes += Invoke-Qa "$Tag-run$r" (@('baseline') + $Only) $cfg $out
		# A step that skipped did not check anything: no Stage 4 step skips in a
		# normal run, so a skip is reported, and the run is not ok.
		$resJson = Join-Path $out "$Tag-run$r-results.json"
		if (Test-Path $resJson) {
			foreach ($res in @((Get-Content $resJson -Raw | ConvertFrom-Json).results)) {
				if ("$($res.status)" -match '^skip') { $skipped += ('run {0}: {1}' -f $r, $res.step) }
			}
		} else { $skipped += ('run {0}: no results file' -f $r) }
		$f = Get-FloorCheck (Join-Path $cfg 'logs')
		$f['run'] = $r
		$floors += $f
		foreach ($name in @('alert-stress', 'alert-stress-tone')) {
			$jf = Join-Path $out "$name.json"
			if ((Test-Path $jf) -and ((Get-Item $jf).LastWriteTime -gt $runStart)) {
				$m = Measure-AlertStress $jf (Join-Path $cfg 'logs')
				$m['run'] = $r; $m['load'] = $Load
				$stress += $m
				Copy-Item -LiteralPath $jf -Destination (Join-Path $out "$name-run$r.json") -Force
				Remove-Item -LiteralPath $jf -Force
			}
		}
		$sj = Join-Path $out 'studio-recording.json'
		if ((Test-Path $sj) -and ((Get-Item $sj).LastWriteTime -gt $runStart)) {
			$m = Measure-StudioRecording $sj
			$m['run'] = $r
			$studio += $m
			Copy-Item -LiteralPath $sj -Destination (Join-Path $out "studio-recording-run$r.json") -Force
			Remove-Item -LiteralPath $sj -Force
		}
	}
} finally {
	Stop-Load
}
if ($Only -contains 's4switches') {
	$checks['chromiumRelaunch'] = Test-Relaunch $out
	$c = $checks['chromiumRelaunch']
	Write-Host ("  relaunch: first process {0} exited {1} after {2} ms; copy {3} ({4}, from {5}); lists agree {6}" -f
		$c.firstPid, $c.firstExitCode, $c.firstExitMs, $c.copyPid, $c.copyState, $c.relaunchedFrom, $c.scriptListAgrees)
}
# The recording finished by the quit-flow check must be a complete file.
$quitFiles = @(Get-ChildItem -LiteralPath (Join-Path $out 'recordings-quit') -Filter *.mkv -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt $runStart })
if ($quitFiles.Count) {
	$q = $quitFiles | Sort-Object LastWriteTime | Select-Object -Last 1
	$dur = & $FFprobe -v error -show_entries format=duration -of default=nw=1:nk=1 $q.FullName 2>$null | Select-Object -First 1
	$frames = & $FFprobe -v error -select_streams v:0 -count_packets -show_entries stream=nb_read_packets -of default=nw=1:nk=1 $q.FullName 2>$null | Select-Object -First 1
	$d = 0.0; [void][double]::TryParse(("$dur").Trim(), [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture, [ref]$d)
	$checks['quitRecording'] = [ordered]@{ file = $q.Name; bytes = $q.Length; durationS = [Math]::Round($d, 2); videoPackets = "$frames".Trim(); ok = ($d -ge 2.5) }
}
$after = Get-Hashes
$checks['ownerFilesUnchanged'] = Compare-QaOwnerHashes $before $after
$checks['audioFloor'] = [ordered]@{ runs = $floors; ok = ($floors.Count -gt 0 -and @($floors | Where-Object { -not $_.ok }).Count -eq 0) }
$checks['stepsSkipped'] = [ordered]@{ steps = $skipped; ok = ($skipped.Count -eq 0) }
if ($studio.Count) {
	$checks['studioRecording'] = [ordered]@{ runs = $studio; ok = (@($studio | Where-Object { -not $_.ok }).Count -eq 0) }
}
if ($stress.Count) {
	$checks['alertStress'] = [ordered]@{ runs = $stress; ok = (@($stress | Where-Object { -not $_.ok }).Count -eq 0) }
}
$checksFile = Join-Path $out "$Tag-file-checks.json"
[IO.File]::WriteAllText($checksFile, ($checks | ConvertTo-Json -Depth 7), (New-Object Text.UTF8Encoding $false))
Write-Host "File checks: $checksFile"
foreach ($k in $checks.Keys) { Write-Host ("  {0}: {1}" -f $k, $(if ($checks[$k].ok) { 'OK' } else { 'MISMATCH' })) }
foreach ($m in $stress) {
	Write-Host ("  run {0} tone={1}: {2} alerts, median {3} ms, p95 {4} ms vs baseline {5} ms; burst gaps {6}; slips {7}; steady gaps {8}; buffering +{9}; ready median {10} ms" -f
		$m.run, $m.tone, $m.alerts, $m.alertMedianVsBaselineMs, $m.alertP95AbsVsBaselineMs, $m.plainFileToneMinusBoxMs,
		@($m.burstGaps).Count, @($m.burstSpacingSlips).Count, @($m.steadyToneGaps).Count, @($m.bufferingAdded).Count, $m.readyMsMedian)
}

foreach ($m in $studio) {
	Write-Host ("  run {0} studio recording: {1} frames sampled, {2} wrong colour; ok {3}" -f $m.run, @($m.samples).Count, $m.mismatches, $m.ok)
}

if ($codes | Where-Object { $_ -ne 0 }) { exit 1 }
# A file check that is not ok fails the run too (owner files, skipped steps, the
# recordings measured here).
if (@($checks.Keys | Where-Object { -not $checks[$_].ok }).Count) { exit 2 }
foreach ($k in $checks.Keys) { if (-not $checks[$k].ok) { exit 2 } }
exit 0

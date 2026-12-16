# SPDX-License-Identifier: GPL-2.0-or-later
"""The stock OBS Studio half of the Stage 4 comparison (qualification protocol,
section 4). Spindle Studio's half is the QA step s4bench (app/src/qa/QaBench4.cpp).

    python -I tests/tools/bench/obs_bench.py prepare --spec spec.json
    python -I tests/tools/bench/obs_bench.py logstats --log obs.log [--out stats.json]

prepare writes a complete portable configuration into <portable>/config/obs-studio
of a copied, self-built OBS Studio 33.0.3 (never the installed one, never
%APPDATA%/obs-studio): global.ini and user.ini, a profile "Bench" (Advanced output
with the encoders, rescale, tracks and bitrates Spindle Studio used in the same
workload, read from its s4-bench-w<n>.json), a custom RTMP service to the local
listener with a throwaway key, and a scene collection "Bench" with the same
sources at the same places, no global audio devices, and obs_bench.lua loaded
through the Scripts tool (obs-websocket stays off: OBS opens no listening port).

logstats reads the counters libobs writes to its log when outputs stop (lagged
frames, frames skipped by encoding lag, dropped frames) from either app's log.
summarize turns one run into its statistics after the warm-up; compare reports
every run, the medians and spread, the paired differences with a distribution-free
interval, and the protocol's suggested acceptance gates.

Standard library only. Paths in the spec are absolute; nothing outside the
portable copy and the spec's output folders is written.
"""

import argparse
import io
import json
import math
import os
import re
import shutil
import sys
import uuid

PROFILE = "Bench"
COLLECTION = "Bench"
# OBS Studio 33.0.3 as libobs encodes it: (major << 24) | (minor << 16) | patch.
LAST_VERSION = (33 << 24) | (0 << 16) | 3
OBS_SCALE_DISABLE = 0
OBS_SCALE_LANCZOS = 4
# The same CSS Spindle Studio gives its overlay browser source.
OVERLAY_CSS = "body { background-color: rgba(0, 0, 0, 0); margin: 0px auto; overflow: hidden; }"


def ini_value(v):
    """A value as libobs's config files store it (util/config-file.c): a backslash
    doubled, CR and LF as \\r and \\n. Written plain, C:\\x\\recording would read back
    with a carriage return in it."""
    if isinstance(v, bool):
        return "true" if v else "false"
    return str(v).replace("\\", "\\\\").replace("\r", "\\r").replace("\n", "\\n")


def ini_text(sections):
    """OBS reads plain INI; configparser would lower-case keys, so write it by hand."""
    out = io.StringIO()
    for name, values in sections.items():
        out.write("[%s]\n" % name)
        for k, v in values.items():
            out.write("%s=%s\n" % (k, ini_value(v)))
        out.write("\n")
    return out.getvalue()


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def source(sid, name, settings, mixers=0, monitoring=0):
    return {"id": sid, "versioned_id": sid, "name": name, "uuid": str(uuid.uuid4()), "settings": settings,
            "mixers": mixers, "monitoring_type": monitoring, "volume": 1.0, "balance": 0.5, "enabled": True,
            "muted": False, "flags": 0, "sync": 0, "filters": [], "hotkeys": {}}


def item(src, item_id, x=0.0, y=0.0, scale=1.0):
    return {"name": src["name"], "source_uuid": src["uuid"], "visible": True, "locked": False, "rot": 0.0,
            "pos": {"x": float(x), "y": float(y)}, "scale": {"x": float(scale), "y": float(scale)},
            "align": 5, "bounds_type": 0, "bounds_align": 0, "bounds": {"x": 0.0, "y": 0.0},
            "crop_left": 0, "crop_top": 0, "crop_right": 0, "crop_bottom": 0, "id": item_id,
            "group_item_backup": False, "scale_filter": "disable", "blend_method": "default",
            "blend_type": "normal", "private_settings": {}}


def media(file, looping=True):
    # The settings Spindle Studio gives its media sources (QaBench4.cpp mediaSettings).
    return {"local_file": os.path.normpath(file), "is_local_file": True, "looping": looping,
            "restart_on_activate": False}


def encoder_json(settings_json, extra=None):
    s = json.loads(settings_json) if settings_json else {}
    for k, v in (extra or {}).items():
        s.setdefault(k, v)
    return json.dumps(s, indent=1)


def prepare(spec):
    portable = spec["portable"]
    exe = os.path.join(portable, "bin", "64bit", "obs64.exe")
    if not os.path.isfile(exe):
        raise SystemExit("no obs64.exe in the portable copy: %s" % exe)
    cfg = os.path.join(portable, "config", "obs-studio")
    # A fresh configuration for every run: nothing carries over between workloads.
    if os.path.isdir(cfg):
        shutil.rmtree(cfg)
    os.makedirs(cfg)
    open(os.path.join(portable, "obs_portable_mode.txt"), "w").close()

    # Spindle Studio's own bench result: the encoders and settings its studio preset
    # used (the same in every workload) and, from W2 on, the overlay page it made.
    sp = json.load(open(spec["spindleBench"], encoding="utf-8"))
    workload = int(spec["workload"])
    for k in ("streamEncoder", "recordEncoder"):
        if not sp.get(k):
            raise SystemExit("the Spindle bench file has no %s" % k)
    cw, ch = spec.get("canvas", [2560, 1440])
    sw, sh = spec.get("streamSize", [1920, 1080])

    write(os.path.join(cfg, "global.ini"), ini_text({
        "General": {"LastVersion": LAST_VERSION, "Pre31Migrated": True, "InfoIncrement": -1,
                    "EnableAutoUpdates": False},
    }))
    write(os.path.join(cfg, "user.ini"), ini_text({
        "General": {"FirstRun": True, "ConfirmOnExit": False, "EnableAutoUpdates": False},
        "Basic": {"Profile": PROFILE, "ProfileDir": PROFILE, "SceneCollection": COLLECTION,
                  "SceneCollectionFile": COLLECTION},
        "BasicWindow": {"WarnBeforeStartingStream": False, "WarnBeforeStoppingStream": False,
                        "WarnBeforeStoppingRecord": False, "RecordWhenStreaming": False,
                        "KeepRecordingWhenStreamStops": True, "SysTrayEnabled": False,
                        "ShowTransitions": True, "ShowListboxToolbars": True, "ShowStatusBar": True,
                        "VerticalVolControl": False, "PreviewEnabled": True},
    }))

    prof = os.path.join(cfg, "basic", "profiles", PROFILE)
    rec_dir = spec["recordingDir"]
    os.makedirs(rec_dir, exist_ok=True)
    write(os.path.join(prof, "basic.ini"), ini_text({
        "General": {"Name": PROFILE},
        "Output": {"Mode": "Advanced", "Reconnect": True, "RetryDelay": 2, "MaxRetries": 3},
        "AdvOut": {
            "Encoder": sp["streamEncoder"], "RecEncoder": sp["recordEncoder"],
            "AudioEncoder": "ffmpeg_aac", "RecAudioEncoder": "ffmpeg_aac",
            "RecType": "Standard", "RecFormat2": "hybrid_mp4", "RecFilePath": os.path.normpath(rec_dir),
            "RecTracks": 7, "TrackIndex": 1, "VodTrackEnabled": False, "VodTrackIndex": 2,
            "RescaleRes": "%dx%d" % (sw, sh), "RescaleFilter": OBS_SCALE_LANCZOS,
            "RecRescaleFilter": OBS_SCALE_DISABLE, "RecSplitFile": False, "ApplyServiceSettings": True,
            "Track1Bitrate": 160, "Track2Bitrate": 160, "Track3Bitrate": 160,
            "Track4Bitrate": 160, "Track5Bitrate": 160, "Track6Bitrate": 160,
        },
        "Video": {"BaseCX": cw, "BaseCY": ch, "OutputCX": cw, "OutputCY": ch, "FPSType": 2,
                  "FPSNum": 60, "FPSDen": 1, "ScaleType": "bicubic", "ColorFormat": "NV12",
                  "ColorSpace": "709", "ColorRange": "Partial", "SdrWhiteLevel": 300, "HdrNominalPeakLevel": 1000},
        "Audio": {"SampleRate": 48000, "ChannelSetup": "Stereo", "MonitoringDeviceId": "default"},
    }))
    # The stream encoder gets what Spindle Studio adds when the saved settings lack it
    # (ObsEngineStream.cpp): CBR at the profile's bitrate, the keyframe interval.
    write(os.path.join(prof, "streamEncoder.json"), encoder_json(
        sp.get("streamEncoderSettings", ""),
        {"rate_control": "CBR", "bitrate": int(spec.get("streamKbps", 6000)), "keyint_sec": 2}))
    write(os.path.join(prof, "recordEncoder.json"), encoder_json(sp.get("recordEncoderSettings", "")))
    write(os.path.join(prof, "service.json"), json.dumps({
        "type": "rtmp_custom",
        "settings": {"server": "rtmp://127.0.0.1:%d/live" % int(spec["rtmpPort"]), "key": spec["throwawayKey"],
                     "use_auth": False, "bwtest": False},
    }, indent=1))

    # --- the scene collection: QaBench4.cpp's layout -----------------------------------
    sources = []
    items = []

    def add(src, x=0.0, y=0.0, scale=1.0):
        sources.append(src)
        items.append(item(src, len(items) + 1, x, y, scale))
        return src

    add(source("image_source", "Bench card", {"file": os.path.normpath(spec["card"])}))
    add(source("ffmpeg_source", "Bench tone", media(spec["tone"]), mixers=0x7))
    alert_names = []
    overlay_name = ""
    if workload >= 2:
        for i, clip in enumerate(spec["clips"][:3]):
            add(source("ffmpeg_source", "Bench clip %d" % (i + 1), media(clip), mixers=0x7), 40 + i * 840, 900, 0.4)
        add(source("tonearm_now_playing", "Bench Tonearm", {}), 1640, 60)
        # The alert: Spindle Studio's alert engine plays the generated sync pack's
        # video and sound together. Here the same two files, restarted by the script.
        vx, vy = spec.get("alertVideoSize", [1280, 768])
        add(source("ffmpeg_source", "Bench alert video", media(spec["alertVideo"], looping=False), mixers=0x7),
            (cw - vx) / 2, (ch - vy) / 2)
        add(source("ffmpeg_source", "Bench alert sound", media(spec["alertSound"], looping=False), mixers=0x7))
        alert_names = ["Bench alert video", "Bench alert sound"]
        page = spec.get("overlayPage") or sp.get("overlayPage")
        if not page or not os.path.isfile(page):
            raise SystemExit("W%d needs the Liquid Glass page Spindle Studio generated" % workload)
        overlay_name = "Bench Liquid Glass"
        add(source("browser_source", overlay_name, {
            "is_local_file": True, "local_file": os.path.normpath(page), "width": cw, "height": ch,
            "css": OVERLAY_CSS, "webpage_control_level": 0, "shutdown": False, "restart_when_active": False,
            "reroute_audio": False}))

    scene = source("scene", "Bench", {"items": items, "id_counter": len(items), "custom_size": False})
    scene["mixers"] = 0
    lua_settings = {
        "workload": workload, "minutes": float(spec["minutes"]), "alert_every": int(spec.get("alertEverySec", 30)),
        "overlay": overlay_name, "alert_video": alert_names[0] if alert_names else "",
        "alert_sound": alert_names[1] if alert_names else "",
        "samples": os.path.normpath(spec["samples"]), "done": os.path.normpath(spec["done"]),
    }
    collection = {
        "name": COLLECTION, "current_scene": "Bench", "current_program_scene": "Bench",
        "scene_order": [{"name": "Bench"}], "sources": [scene] + sources, "groups": [],
        "transitions": [], "quick_transitions": [], "saved_projectors": [], "current_transition": "Fade",
        "transition_duration": 300, "preview_locked": False, "scaling_enabled": False, "scaling_level": 0,
        "scaling_off_x": 0.0, "scaling_off_y": 0.0, "virtual-camera": {"type2": 3},
        "modules": {"scripts-tool": [{"path": os.path.normpath(spec["lua"]).replace("\\", "/"),
                                      "settings": lua_settings}]},
    }
    write(os.path.join(cfg, "basic", "scenes", COLLECTION + ".json"), json.dumps(collection, indent=1))
    return {"exe": exe, "args": ["--portable", "--multi", "--disable-updater", "--disable-missing-files-check",
                                 "--profile", PROFILE, "--collection", COLLECTION, "--scene", "Bench"],
            "config": cfg, "logs": os.path.join(cfg, "logs")}


LAG = re.compile(r"Number of lagged frames due to rendering lag/stalls: (\d+)")
DRAWN = re.compile(r"Output '([^']+)': Total drawn frames: (\d+)(?: \((\d+) attempted\))?")
OUT_TOTAL = re.compile(r"Output '([^']+)': Total frames output: (\d+)(?: \((\d+) attempted\))?")
DROPPED = re.compile(r"Output '([^']+)': Number of dropped frames due to insufficient bandwidth/connection stalls: (\d+)")
SKIPPED = re.compile(r"Video stopped, number of skipped frames due to encoding lag: (\d+)/(\d+)")
# Startup failures that leave the app without the modules or service a workload needs.
STARTUP = re.compile(r"Failed to load core module (\S+)|Failed to initialize (service|video)|"
                     r"LoadLibrary failed for '([^']+)'")
# The libobs profiler's summary at exit (util/profiler.c). Each video reset starts a
# new obs_graphics_thread entry; the last one is the thread that ran the workload.
# Time between frames: the share within 2 % of the frame time.
PACING = re.compile(r"obs_graphics_thread\([\d.]+\s*ms\): min=.*?([\d.]+)% within")
# Time the graphics thread spent drawing and presenting the app's own windows.
DISPLAYS = re.compile(r"render_displays: min=[\d.]+\s*ms, median=([\d.]+)\s*ms, max=([\d.]+)\s*ms, "
                      r"99th percentile=([\d.]+)\s*ms")


def logstats(path):
    """The libobs counters both apps log when their outputs stop."""
    st = {"outputs": {}, "skipped": [], "lines": 0}
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            st["lines"] += 1
            m = DRAWN.search(line)
            if m:
                o = st["outputs"].setdefault(m.group(1), {})
                attempted = int(m.group(3) or m.group(2))
                o["drawnAttempted"] = attempted
                o["lagged"] = attempted - int(m.group(2)) if m.group(3) else 0
            m = OUT_TOTAL.search(line)
            if m:
                o = st["outputs"].setdefault(m.group(1), {})
                attempted = int(m.group(3) or m.group(2))
                o["framesAttempted"] = attempted
                o["framesOutput"] = int(m.group(2))
            m = DROPPED.search(line)
            if m:
                st["outputs"].setdefault(m.group(1), {})["dropped"] = int(m.group(2))
            m = SKIPPED.search(line)
            if m:
                st["skipped"].append({"skipped": int(m.group(1)), "total": int(m.group(2))})
            m = PACING.search(line)
            if m:
                st["pacingWithin2Pct"] = float(m.group(1))
            m = DISPLAYS.search(line)
            if m:
                st["renderDisplays"] = {"medianMs": float(m.group(1)), "maxMs": float(m.group(2)),
                                        "p99Ms": float(m.group(3))}
            m = STARTUP.search(line)
            if m and len(st.setdefault("startupErrors", [])) < 20:
                if m.group(1):
                    st["startupErrors"].append("core module %s did not load" % m.group(1))
                elif m.group(2):
                    st["startupErrors"].append("%s did not initialize" % m.group(2))
                else:
                    st["startupErrors"].append("%s did not load" % os.path.basename(m.group(3)))
    st["skippedMax"] = max((s["skipped"] for s in st["skipped"]), default=0)
    return st


# --- per-run summary and the comparison ------------------------------------------------

def read_jsonl(path):
    rows = []
    if path and os.path.isfile(path):
        with open(path, encoding="utf-8", errors="replace") as f:
            for line in f:
                line = line.strip()
                if not line:
                    continue
                try:
                    rows.append(json.loads(line))
                except ValueError:
                    pass
    return rows


def quantile(values, q):
    v = sorted(values)
    if not v:
        return None
    k = (len(v) - 1) * q
    lo = int(k)
    hi = min(lo + 1, len(v) - 1)
    return v[lo] + (v[hi] - v[lo]) * (k - lo)


def describe(values):
    v = [float(x) for x in values if isinstance(x, (int, float))]
    if not v:
        return None
    return {"mean": round(sum(v) / len(v), 3), "p95": round(quantile(v, 0.95), 3), "max": round(max(v), 3),
            "min": round(min(v), 3), "n": len(v)}


def read_gpu_csv(path):
    rows = []
    if not path or not os.path.isfile(path):
        return rows
    with open(path, encoding="utf-8", errors="replace") as f:
        header = None
        for line in f:
            cells = [c.strip() for c in line.strip().split(",")]
            if header is None:
                header = cells
                continue
            if len(cells) != len(header):
                continue
            row = {}
            for k, c in zip(header, cells):
                try:
                    row[k] = float(c)
                except ValueError:
                    row[k] = c
            rows.append(row)
    return rows


def _isnum(v):
    return isinstance(v, (int, float)) and not isinstance(v, bool)


def window_counters(app, warm):
    """Frame counters over the measured window only. Both apps' sample counters are
    cumulative from the start of their outputs (renderLagged and renderTotal from the
    driver's own start, streamDropped and streamTotal from the stream output's), so
    the warm-up drops out as the difference between the first sample at or after the
    warm-up and the last sample."""
    base = next((r for r in app if r.get("t", 0) >= warm), None)
    last = app[-1] if app else None
    if base is None or last is None or last is base:
        return None
    w = {"fromT": base.get("t"), "toT": last.get("t")}
    for key in ("renderLagged", "renderTotal", "encodeSkipped", "encodeTotal", "streamDropped", "streamTotal",
                "recordTotal"):
        a, b = base.get(key), last.get(key)
        if _isnum(a) and _isnum(b):
            w[key] = b - a
    return w


def live_at(run):
    """Wall-clock time (s since 1970) at which the app's outputs were live and its
    run clock started: Spindle Studio writes it in ms, the OBS Studio driver in s."""
    res = run.get("result")
    if not isinstance(res, dict):
        return None
    if _isnum(res.get("liveAtUnixMs")):
        return float(res["liveAtUnixMs"]) / 1000.0
    if _isnum(res.get("liveAtUnix")):
        return float(res["liveAtUnix"])
    return None


def summarize(run):
    """One run of one app: its in-app counters, the external telemetry, the libobs
    end counters from its log, the GPU log and the recording."""
    warm = float(run.get("warmupSec", 60))
    app = read_jsonl(run.get("samples"))
    mon = read_jsonl(run.get("procmon"))
    gpu = read_gpu_csv(run.get("gpuCsv"))
    out = {"app": run["app"], "workload": run["workload"], "pass": run.get("pass", 1),
           "minutes": run.get("minutes"), "warmupSec": warm}
    steady = [r for r in app if r.get("t", 0) >= warm]
    last = app[-1] if app else {}
    out["fps"] = describe([r.get("fps") for r in steady])
    out["renderMs"] = describe([r.get("renderMs") for r in steady])
    out["streamKbps"] = describe([r.get("streamKbps") for r in steady[1:]])
    # Lagged, skipped and dropped frames after the warm-up only (protocol section 4).
    # The whole-run totals are kept for reference.
    out["wholeRun"] = {k: last.get(k) for k in ("renderLagged", "renderTotal", "encodeSkipped", "encodeTotal",
                                                 "streamDropped", "streamTotal", "recordTotal") if k in last}
    w = window_counters(app, warm)
    out["counterWindow"] = {"fromT": w["fromT"], "toT": w["toT"]} if w else None
    w = w or {}
    rt = w.get("renderTotal") or 0
    out["renderLagged"] = w.get("renderLagged")
    out["renderTotal"] = w.get("renderTotal")
    out["renderLagPct"] = round(100.0 * (w.get("renderLagged") or 0) / rt, 4) if rt > 0 else None
    if "encodeTotal" in w:
        # Spindle Studio only: obs_bench.lua cannot read libobs's video-io counters
        # (obslua does not bind media-io/video-io.h).
        et = w.get("encodeTotal") or 0
        out["encodeSkipped"] = w.get("encodeSkipped")
        out["encodeTotal"] = w.get("encodeTotal")
        out["encodeSkipPct"] = round(100.0 * (w.get("encodeSkipped") or 0) / et, 4) if et > 0 else None
    out["streamDropped"] = w.get("streamDropped")
    out["streamTotal"] = w.get("streamTotal")
    out["recordTotal"] = w.get("recordTotal")
    out["messages"] = last.get("messages")
    out["alerts"] = last.get("alerts")
    # The external telemetry on the app's own clock: procmon's t starts when procmon
    # does (a few seconds after the app, before its outputs) and runs on past the app's
    # end into its shutdown. With the wall-clock time at which the app's run clock
    # started, the rows are cut to exactly the measured window.
    live0 = live_at(run)
    if live0 is not None and any(_isnum(r.get("wall")) for r in mon):
        lo = live0 + warm
        hi = lo + float(run["minutes"]) * 60.0 if _isnum(run.get("minutes")) else math.inf
        ms = [r for r in mon if _isnum(r.get("wall")) and lo <= r["wall"] <= hi]
        out["procmonWindow"] = {"clock": "wall clock, from the app's live time", "fromUnix": round(lo, 1),
                                "toUnix": round(hi, 1) if hi != math.inf else None, "rows": len(ms)}
    else:
        ms = [r for r in mon if r.get("t", 0) >= warm]
        out["procmonWindow"] = {"clock": "procmon's own (no live time or wall clock in this run's files)",
                                "rows": len(ms)}
    for key, name in (("cpuPercent", "cpuPct"), ("privateMB", "privateMB"), ("wsMB", "workingSetMB"),
                      ("handles", "handles"), ("threads", "threads"), ("gpu3d", "gpu3dPct"),
                      ("gpuEncode", "gpuEncodePct"), ("gpu3dMachine", "gpu3dMachinePct"),
                      ("processes", "processes"), ("rootPrivateMB", "rootPrivateMB")):
        out[name] = describe([r.get(key) for r in ms])
    out["gpuSmi"] = {k: describe([r.get(k) for r in gpu]) for k in ("gpuPct", "encPct", "powerW", "tempC", "clockMHz")}
    if run.get("log") and os.path.isfile(run["log"]):
        out["logCounters"] = logstats(run["log"])
    # W3: the GPU load does fixed work per frame, capped at its frame rate, so the frames
    # it managed show how much of the GPU the app left to it. Reported and compared, not
    # a validity problem: an app that leaves more room lets the load do more work.
    # The load looks for its stop file every 60th frame, so the count is a multiple of
    # 60: within about a second's frames of the true end.
    gl = run.get("gpuload") if int(run.get("workload") or 0) == 3 else None
    if isinstance(gl, dict) and _isnum(gl.get("frames")) and _isnum(gl.get("ranSeconds")) and gl["ranSeconds"] > 0:
        out["gpuLoad"] = {"fps": round(gl["frames"] / gl["ranSeconds"], 2), "targetFps": gl.get("fps"),
                          "frames": gl["frames"], "ranSeconds": gl["ranSeconds"],
                          "meanGpu3dPercent": gl.get("meanGpu3dPercent")}
    for k in ("probe", "decode", "result", "notes", "seq", "slot"):
        if run.get(k) is not None:
            out[k] = run[k]
    out["problems"] = run_problems(run, out)
    out["valid"] = not out["problems"]
    return out


def run_problems(run, out):
    """Why a run cannot be compared: it never reached its end, said it failed, or
    left no samples, recording or output counters. Such a run is listed, never
    averaged in."""
    problems = []
    result = run.get("result")
    if not isinstance(result, dict):
        problems.append("the app did not report the end of its run")
    else:
        if result.get("ok") is False:
            problems.append("the app reported a failure")
        for p in result.get("problems") or []:
            problems.append("the app reported: %s" % p)
    if not out.get("fps"):
        problems.append("no samples from the app after the warm-up")
    elif out.get("renderLagPct") is None:
        problems.append("no frame counters across the measured window")
    # W3: the GPU load must have done the same fixed work per frame for the whole run.
    # gpuload.exe never changes --loops (its guard is off then); a report that says
    # otherwise, or none, means this run's contention load is not the other app's.
    if int(run.get("workload") or 0) == 3:
        gl = run.get("gpuload")
        if not isinstance(gl, dict):
            problems.append("no report from the GPU load")
        else:
            fixed, final = gl.get("fixedLoops"), gl.get("finalLoops")
            if not _isnum(fixed) or fixed <= 0:
                problems.append("the GPU load did not run with a fixed loop count")
            elif final != fixed:
                problems.append("the GPU load changed its work per frame (loops %s, then %s)" % (fixed, final))
            events = [e.get("what") if isinstance(e, dict) else str(e) for e in (gl.get("events") or [])]
            if events:
                problems.append("the GPU load reported: %s" % "; ".join(str(e) for e in events[:3]))
            if gl.get("ended") != "stop file":
                problems.append("the GPU load ended before the run did (%s)" % gl.get("ended"))
    probe = run.get("probe") or {}
    if not probe.get("found"):
        problems.append("no recording")
    dec = run.get("decode") or {}
    if dec.get("checked") and not dec.get("ok"):
        problems.append("the recording does not decode cleanly (%s error lines, ffmpeg exit %s)" % (
            dec.get("errorLines"), dec.get("exitCode")))
    counters = (out.get("logCounters") or {}).get("outputs") or {}
    if not counters:
        problems.append("no output counters in the app's log")
    for e in (out.get("logCounters") or {}).get("startupErrors") or []:
        problems.append("startup: %s" % e)
    if "timed out" in (run.get("notes") or ""):
        problems.append("timed out")
    return problems


def _num(it, path):
    v = it
    for k in path:
        v = v.get(k) if isinstance(v, dict) else None
    if isinstance(v, bool) or not isinstance(v, (int, float)):
        return None
    return float(v)


def _pct(part, whole):
    if not isinstance(part, (int, float)) or not isinstance(whole, (int, float)) or whole <= 0:
        return None
    return 100.0 * part / whole


def derived(s):
    """Rates both apps report the same way: frames lagged and stream frames dropped from
    the in-app counters over the measured window (summarize), frames skipped from the
    lines libobs logs when a video output's last encoder stops (media-io/video-io.c
    log_skipped). Those lines are the one skip count both apps have (obslua does not
    bind video-io), so the skip rate covers the whole run, warm-up included, for both.
    There is one line per video output (the main mix and, with a GPU rescale, the
    stream's own); the worst one counts. libobs writes a line only when frames were
    skipped, so a log whose outputs stopped and logged their counters, with no such
    line, means none were."""
    d = {"lagPct": s.get("renderLagPct"), "dropPct": _pct(s.get("streamDropped"), s.get("streamTotal"))}
    lc = s.get("logCounters") or {}
    skipped = [e for e in (lc.get("skipped") or []) if _pct(e.get("skipped"), e.get("total")) is not None]
    if skipped:
        d["skipPct"] = max(_pct(e.get("skipped"), e.get("total")) for e in skipped)
    else:
        d["skipPct"] = 0.0 if lc.get("outputs") else None
    dec = s.get("decode")
    d["decodeOk"] = dec.get("ok") if isinstance(dec, dict) and dec.get("checked") else None
    d["pacingPct"] = lc.get("pacingWithin2Pct")
    d["displays99"] = (lc.get("renderDisplays") or {}).get("p99Ms")
    return d


def sd(values):
    if len(values) < 2:
        return None
    m = sum(values) / len(values)
    return math.sqrt(sum((x - m) ** 2 for x in values) / (len(values) - 1))


def sign_ci(diffs, target=0.90):
    """A distribution-free interval for the median paired difference, from the sign
    test: the k-th smallest and k-th largest difference, with the coverage that k gives
    (for five pairs, the smallest and largest at 93.75 %)."""
    d = sorted(diffs)
    n = len(d)
    if n < 2:
        return None
    best = None
    for k in range(1, n // 2 + 1):
        cov = 1.0 - 2.0 * sum(math.comb(n, i) for i in range(k)) / 2.0 ** n
        if cov < target:
            break
        best = (d[k - 1], d[n - k], cov)
    return best or (d[0], d[-1], 1.0 - 2.0 / 2.0 ** n)


def hodges_lehmann(diffs):
    """The median of the Walsh averages: a robust estimate of the paired difference."""
    w = [(diffs[i] + diffs[j]) / 2.0 for i in range(len(diffs)) for j in range(i, len(diffs))]
    return quantile(w, 0.5)


METRICS = [
    # label, how to read it, format, lower is better (None: neither)
    ("Frame rate (fps, mean)", ("fps", "mean"), "{:.2f}", None),
    ("Render time (ms, mean)", ("renderMs", "mean"), "{:.3f}", True),
    ("Render time (ms, p95 of 10 s samples)", ("renderMs", "p95"), "{:.3f}", True),
    ("Frames on time (% of frame intervals within 2 % of 16.7 ms, profiler)", ("@pacingPct",), "{:.1f}", False),
    ("Drawing the app's own windows, 99th percentile (ms, profiler render_displays)", ("@displays99",), "{:.3f}", True),
    ("Frames lagged (%, after the warm-up)", ("@lagPct",), "{:.3f}", True),
    ("Frames skipped by encoding lag (%, log, worst output, whole run)", ("@skipPct",), "{:.3f}", True),
    ("Stream frames dropped (%, after the warm-up)", ("@dropPct",), "{:.3f}", True),
    ("CPU (% of all logical processors, mean)", ("cpuPct", "mean"), "{:.2f}", True),
    ("CPU (p95 of 2 s samples)", ("cpuPct", "p95"), "{:.2f}", True),
    ("Private memory, process tree (MB, mean)", ("privateMB", "mean"), "{:.0f}", True),
    ("Private memory, process tree (MB, max)", ("privateMB", "max"), "{:.0f}", True),
    ("Working set, process tree (MB, mean)", ("workingSetMB", "mean"), "{:.0f}", True),
    ("Processes in the tree (mean)", ("processes", "mean"), "{:.1f}", None),
    ("Kernel handles (mean)", ("handles", "mean"), "{:.0f}", True),
    ("Threads (mean)", ("threads", "mean"), "{:.0f}", None),
    # Windows charges an engine's running time, queued presents and flips included, to
    # the process that queued them: not a measure of work (nvidia-smi and board power are).
    ("GPU 3D engine time charged to the app (Windows accounting, %, mean)", ("gpu3dPct", "mean"), "{:.1f}", None),
    ("GPU video encode, app's processes (%, mean)", ("gpuEncodePct", "mean"), "{:.1f}", None),
    ("GPU 3D, whole machine (%, mean)", ("gpu3dMachinePct", "mean"), "{:.1f}", None),
    ("GPU utilisation, nvidia-smi (%, mean)", ("gpuSmi", "gpuPct", "mean"), "{:.1f}", None),
    ("GPU board power (W, mean)", ("gpuSmi", "powerW", "mean"), "{:.0f}", True),
    ("GPU temperature (C, max)", ("gpuSmi", "tempC", "max"), "{:.0f}", None),
    # W3 only: frames the GPU load drew per second over its whole run (its cap is 60).
    ("GPU load's own frame rate (W3, fps, whole run)", ("gpuLoad", "fps"), "{:.2f}", False),
]


def metric_value(s, path):
    if path[0].startswith("@"):
        v = derived(s).get(path[0][1:])
        return float(v) if isinstance(v, (int, float)) and not isinstance(v, bool) else None
    return _num(s, path)


# Protocol section 4: five paired runs per app and workload. With fewer valid pairs a
# gate's PASS or FAIL is still shown, but the gate reads NOT QUALIFYING.
MIN_PAIRS = 5
# What is not equal between the two halves by construction, printed with every comparison.
ASYMMETRIES = [
    "OBS Studio's half is driven by obs_bench.lua, whose timers libobs runs on its graphics thread "
    "(obs-scripting timers are tick callbacks): the 10 overlay messages a second, the alert restarts and "
    "the 10 s counter reads are charged to OBS Studio's frame time and lag. Its sample file is written "
    "once, after the outputs stop. Spindle Studio's half runs on its UI thread. This favours Spindle "
    "Studio on render time and frames lagged; the size is not measured.",
    "Frames skipped by encoding lag come from the log line libobs writes when outputs stop, for both "
    "apps, so they cover the whole run including the warm-up (obslua cannot read the counter during the "
    "run). Frames lagged and stream frames dropped are counted after the warm-up only.",
]


def gates(sp, ob, sp_all, ob_all, n_pairs=None):
    """The protocol's suggested acceptance, per workload. Each gate: (key, label,
    PASS, FAIL, n/a or NOT QUALIFYING, the numbers it used)."""
    def med(items, path):
        v = [x for x in (metric_value(s, path) for s in items) if x is not None]
        return quantile(v, 0.5) if v else None

    out = []
    a, b = med(sp, ("renderMs", "mean")), med(ob, ("renderMs", "mean"))
    if a is None or b is None:
        out.append(("render", "Median render time <= OBS Studio + 0.5 ms", "n/a", "no paired data"))
    else:
        out.append(("render", "Median render time <= OBS Studio + 0.5 ms", "PASS" if a <= b + 0.5 else "FAIL",
                    "%.3f ms against %.3f + 0.5 ms" % (a, b)))
    for key, name in (("lagPct", "frames lagged"), ("skipPct", "frames skipped"), ("dropPct", "frames dropped")):
        vals = [derived(s).get(key) for s in sp]
        vals = [v for v in vals if isinstance(v, (int, float))]
        ovals = [v for v in (derived(s).get(key) for s in ob) if isinstance(v, (int, float))]
        label = "Every run's %s <= 0.1 %%, median <= OBS Studio + 0.05 points" % name
        if not vals or not ovals:
            out.append((key[:-3], label, "n/a", "not reported"))
            continue
        worst, ms, mo = max(vals), quantile(vals, 0.5), quantile(ovals, 0.5)
        ok = worst <= 0.1 and ms <= mo + 0.05
        out.append((key[:-3], label, "PASS" if ok else "FAIL",
                    "worst %.3f %%, median %.3f %% against %.3f %% + 0.05" % (worst, ms, mo)))
    a, b = med(sp, ("privateMB", "mean")), med(ob, ("privateMB", "mean"))
    if a is None or b is None or b <= 0:
        out.append(("memory", "Median private memory of the process tree <= OBS Studio + 15 %", "n/a", "no paired data"))
    else:
        out.append(("memory", "Median private memory of the process tree <= OBS Studio + 15 %",
                    "PASS" if a <= b * 1.15 else "FAIL",
                    "%.0f MB against %.0f MB + 15 %% = %.0f MB (%+.1f %%)" % (a, b, b * 1.15, 100.0 * (a - b) / b)))
    dec = [derived(s).get("decodeOk") for s in sp_all + ob_all]
    bad = sum(1 for d in dec if d is False)
    unchecked = sum(1 for d in dec if d is None)
    label = "Every recording decodes without an error (both apps)"
    if bad:
        out.append(("decode", label, "FAIL", "%d of %d recordings did not decode cleanly" % (bad, len(dec))))
    elif unchecked:
        out.append(("decode", label, "n/a" if unchecked == len(dec) else "PASS",
                    "%d decoded cleanly, %d not decoded by this version of the harness" % (len(dec) - unchecked, unchecked)))
    else:
        out.append(("decode", label, "PASS", "%d recordings decoded cleanly" % len(dec)))
    if n_pairs is not None and n_pairs < MIN_PAIRS:
        out = [(k, label, "NOT QUALIFYING", "%s on %d valid pair(s), the protocol needs %d: %s" % (res, n_pairs, MIN_PAIRS, why))
               for k, label, res, why in out]
    return out


def verdict_line(verdict):
    """One line per comparison: per workload, how many gates gave each result, and
    which gates did not pass."""
    parts = []
    for w in sorted({g["workload"] for g in verdict}):
        gs = [g for g in verdict if g["workload"] == w]
        counts = {}
        for g in gs:
            counts[g["result"]] = counts.get(g["result"], 0) + 1
        text = ", ".join("%d %s" % (n, r) for r, n in sorted(counts.items(), key=lambda kv: kv[0] != "PASS"))
        bad = [g["key"] for g in gs if g["result"] != "PASS"]
        parts.append("W%s: %s%s" % (w, text, " [%s]" % ", ".join(bad) if bad else ""))
    return "; ".join(parts) if parts else "no gates evaluated"


def compare(summaries, plan=None):
    """Per workload: each run as measured, then the medians, spread and paired
    differences (Spindle Studio minus OBS Studio, paired by pass), and the protocol's
    suggested acceptance. A run left out is listed with its reasons, never averaged in."""
    rows = []
    by = {}
    every = {}
    left_out = {}
    for s in summaries:
        every.setdefault((s["workload"], s["app"]), []).append(s)
        # A summary from before validity was recorded counts as valid.
        if s.get("valid", True):
            by.setdefault((s["workload"], s["app"]), []).append(s)
        else:
            left_out.setdefault(s["workload"], []).append(s)
            by.setdefault((s["workload"], s["app"]), [])
    md = []
    if plan:
        md.append("Protocol: %s order (seed %s), %s passes; each run %s s of warm-up left out of every statistic, "
                  "then %s min measured; %s s of rest before each run; %s s of unmeasured thermal warm-up first." % (
                      plan.get("order"), plan.get("seed"), plan.get("passes"), plan.get("warmupSec"), plan.get("minutes"),
                      plan.get("pauseSec"), plan.get("thermalWarmupSec")))
        md.append("")
    md.append("Differences are Spindle Studio minus OBS Studio, paired by pass. Spread is the lowest and highest run. "
              "The interval is the sign test's for the median difference, with the coverage the number of pairs allows. "
              "d_z is the mean paired difference over its standard deviation; with five pairs it is a rough guide only. "
              "A workload with fewer than %d valid pairs is NOT QUALIFYING in every gate." % MIN_PAIRS)
    md.append("")
    md.append("Not equal between the two halves:\n")
    for a_text in ASYMMETRIES:
        md.append("- " + a_text)
    md.append("")
    verdict = []
    workloads = sorted({w for (w, _) in by})
    for w in workloads:
        sp = sorted(by.get((w, "spindle"), []), key=lambda s: s.get("pass", 1))
        ob = sorted(by.get((w, "obs"), []), key=lambda s: s.get("pass", 1))
        ob_by_pass = {s.get("pass", 1): s for s in ob}
        pairs = [(s, ob_by_pass[s.get("pass", 1)]) for s in sp if s.get("pass", 1) in ob_by_pass]
        md.append("### W%d (valid runs: Spindle Studio %d, OBS Studio %d; pairs %d)\n" % (w, len(sp), len(ob), len(pairs)))

        md.append("Runs as measured:\n")
        md.append("| Pass | App | Order in pass | fps | Render ms | Lagged % | Skipped % | Dropped % | CPU % | Private MB | Recording |")
        md.append("|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---|")
        for s in sorted(every.get((w, "spindle"), []) + every.get((w, "obs"), []), key=lambda s: (s.get("pass", 1), s.get("seq", 0))):
            d = derived(s)

            def f(v, fmt):
                return fmt.format(v) if isinstance(v, (int, float)) and not isinstance(v, bool) else "n/a"
            rec = {True: "decodes", False: "DECODE ERRORS", None: "found" if (s.get("probe") or {}).get("found") else "none"}[d["decodeOk"]]
            md.append("| %s | %s%s | %s | %s | %s | %s | %s | %s | %s | %s | %s |" % (
                s.get("pass", 1), "Spindle Studio" if s["app"] == "spindle" else "OBS Studio",
                "" if s.get("valid", True) else " (left out)", s.get("slot") or "n/a",
                f(_num(s, ("fps", "mean")), "{:.2f}"), f(_num(s, ("renderMs", "mean")), "{:.3f}"),
                f(d["lagPct"], "{:.3f}"), f(d["skipPct"], "{:.3f}"), f(d["dropPct"], "{:.3f}"),
                f(_num(s, ("cpuPct", "mean")), "{:.2f}"), f(_num(s, ("privateMB", "mean")), "{:.0f}"), rec))
        md.append("")

        md.append("| Metric | Spindle Studio median [spread] | OBS Studio 33.0.3 median [spread] | Paired difference: median (HL) | Interval (coverage) | Relative | d_z |")
        md.append("|---|---:|---:|---:|---:|---:|---:|")
        for label, path, fmt, lower in METRICS:
            va = [x for x in (metric_value(s, path) for s in sp) if x is not None]
            vb = [x for x in (metric_value(s, path) for s in ob) if x is not None]
            diffs = []
            for a_s, b_s in pairs:
                a, b = metric_value(a_s, path), metric_value(b_s, path)
                if a is not None and b is not None:
                    diffs.append(a - b)
            row = {"workload": w, "metric": label, "spindleRuns": va, "obsRuns": vb, "pairedDifferences": diffs}

            def cell(v):
                if not v:
                    return "n/a"
                return "%s [%s, %s]" % (fmt.format(quantile(v, 0.5)), fmt.format(min(v)), fmt.format(max(v)))
            ma = quantile(va, 0.5) if va else None
            mb = quantile(vb, 0.5) if vb else None
            row.update({"spindleMedian": ma, "obsMedian": mb, "spindleSd": sd(va), "obsSd": sd(vb)})
            dcell = icell = rcell = zcell = "n/a"
            if diffs:
                med_d, hl = quantile(diffs, 0.5), hodges_lehmann(diffs)
                dcell = "%s%s (%s%s)" % ("+" if med_d >= 0 else "", fmt.format(med_d), "+" if hl >= 0 else "", fmt.format(hl))
                ci = sign_ci(diffs)
                if ci:
                    icell = "%s to %s (%.1f %%)" % (fmt.format(ci[0]), fmt.format(ci[1]), 100.0 * ci[2])
                    row.update({"ciLow": ci[0], "ciHigh": ci[1], "ciCoverage": ci[2]})
                s_d = sd(diffs)
                if s_d and s_d > 1e-12:
                    z = (sum(diffs) / len(diffs)) / s_d
                    zcell = "%+.2f" % z
                    row["dz"] = z
                row.update({"medianDifference": med_d, "hodgesLehmann": hl})
            if ma is not None and mb is not None and abs(mb) > 1e-9:
                rcell = "%+.1f %%" % (100.0 * (ma - mb) / mb)
                row["relativeMedian"] = (ma - mb) / mb
            md.append("| %s | %s | %s | %s | %s | %s | %s |" % (label, cell(va), cell(vb), dcell, icell, rcell, zcell))
            rows.append(row)
        md.append("")
        g = gates(sp, ob, every.get((w, "spindle"), []), every.get((w, "obs"), []), len(pairs))
        md.append("Suggested acceptance (05_QUALIFICATION_PROTOCOL.md):\n")
        md.append("| Gate | Result | Numbers |")
        md.append("|---|---|---|")
        for key, label, res, why in g:
            md.append("| %s | %s | %s |" % (label, res, why))
            verdict.append({"workload": w, "key": key, "gate": label, "result": res, "numbers": why,
                            "pairs": len(pairs)})
        md.append("")
        for s in left_out.get(w, []):
            app = "Spindle Studio" if s["app"] == "spindle" else "OBS Studio"
            md.append("Left out: %s, pass %s: %s." % (app, s.get("pass", 1), "; ".join(s["problems"])))
        if left_out.get(w):
            md.append("")
    invalid = [{"workload": s["workload"], "app": s["app"], "pass": s.get("pass", 1), "problems": s["problems"]}
               for w in left_out for s in left_out[w]]
    line = verdict_line(verdict)
    md.append("Verdict: %s" % line)
    all_pass = bool(verdict) and all(g["result"] == "PASS" for g in verdict)
    return {"rows": rows, "gates": verdict, "invalid": invalid, "plan": plan, "asymmetries": ASYMMETRIES,
            "allGatesPass": all_pass, "verdict": line, "markdown": "\n".join(md)}


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("prepare")
    p.add_argument("--spec", required=True)
    p.add_argument("--out", default=None)
    l = sub.add_parser("logstats")
    l.add_argument("--log", required=True)
    l.add_argument("--out", default=None)
    s = sub.add_parser("summarize")
    s.add_argument("--run", required=True, help="a JSON file describing one run")
    s.add_argument("--out", default=None)
    c = sub.add_parser("compare")
    c.add_argument("--summaries", nargs="+", required=True)
    c.add_argument("--plan", default=None, help="s4-bench-order.json, for the protocol line")
    c.add_argument("--out", default=None)
    c.add_argument("--markdown", default=None)
    a = ap.parse_args()
    if a.cmd == "prepare":
        res = prepare(json.load(open(a.spec, encoding="utf-8")))
    elif a.cmd == "logstats":
        res = logstats(a.log)
    elif a.cmd == "summarize":
        res = summarize(json.load(open(a.run, encoding="utf-8-sig")))
    else:
        plan = json.load(open(a.plan, encoding="utf-8-sig")) if a.plan and os.path.isfile(a.plan) else None
        res = compare([json.load(open(x, encoding="utf-8-sig")) for x in a.summaries], plan)
        if a.markdown:
            write(a.markdown, res["markdown"] + "\n")
    text = json.dumps(res, indent=1)
    if a.out:
        write(a.out, text)
    print(text if a.cmd != "compare" else res["markdown"])
    if a.cmd != "compare":
        return 0
    # Only a comparison whose every gate passed, on enough pairs, with no run left out,
    # is a success: 3 when a gate is FAIL, n/a or NOT QUALIFYING, 2 when only a run was
    # left out.
    if not res["allGatesPass"]:
        return 3
    return 2 if res["invalid"] else 0


if __name__ == "__main__":
    sys.exit(main())

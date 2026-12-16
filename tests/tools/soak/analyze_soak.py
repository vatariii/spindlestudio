# SPDX-License-Identifier: GPL-2.0-or-later
"""Statistics for the Stage 4 active soak (qualification protocol, section 3.2).

    python -I tests/tools/soak/analyze_soak.py <s4-soak-samples.jsonl> <s4-soak.json> <out.json>
        [--warmup-min 30] [--extra <file-checks.json>]

For each resource series sampled every 10 s it fits a straight line over the
samples after the warm-up (minutes 30-240 of a 4-hour run) and gives the slope
per minute with two 95 % intervals that allow for the samples not being
independent:

  * Newey-West (HAC) standard error, Bartlett kernel, lag floor(4 (n/100)^(2/9));
  * a moving-block bootstrap of (time, value) pairs, block length about n^(1/3),
    2000 resamples, fixed seed (the run can be re-analysed to the same numbers).

A gate passes only when the slope and the larger of the two upper bounds are
within the limit. The output frame counts (render lag, encoder skips, network
drops) are read from the last sample and the step's summary.

Standard library only: the soak machine needs nothing installed.
"""

import argparse
import json
import math
import random
import sys

GATES = {
    # series: (slope limit per minute, upper-bound limit per minute)
    "privateMB": (0.05, 0.08),
    "handles": (0.1, 0.1),
    "gdi": (0.1, 0.1),
    "user": (0.1, 0.1),
}
REPORTED = ["workingSetMB", "heapMB", "libobsAllocs", "threads", "familyPrivateMB", "family",
            "chatRows", "chatLayouts", "activityRows", "audit", "alertHistory"]


def ols(x, y):
    n = len(x)
    mx = sum(x) / n
    my = sum(y) / n
    sxx = sum((a - mx) ** 2 for a in x)
    if sxx == 0:
        return 0.0, my, [0.0] * n
    b = sum((a - mx) * (c - my) for a, c in zip(x, y)) / sxx
    a0 = my - b * mx
    res = [c - (a0 + b * a) for a, c in zip(x, y)]
    return b, a0, res


def newey_west(x, res, lag):
    """HAC standard error of the OLS slope."""
    n = len(x)
    mx = sum(x) / n
    d = [a - mx for a in x]
    sxx = sum(v * v for v in d)
    if sxx == 0:
        return 0.0
    u = [di * ri for di, ri in zip(d, res)]
    s = sum(v * v for v in u)
    for l in range(1, lag + 1):
        w = 1.0 - l / (lag + 1.0)
        s += 2.0 * w * sum(u[t] * u[t - l] for t in range(l, n))
    s *= n / max(1, n - 2)  # small-sample degrees-of-freedom correction
    return math.sqrt(max(0.0, s)) / sxx


def block_bootstrap(x, y, block, reps=2000, seed=20261216):
    rng = random.Random(seed)
    n = len(x)
    starts = n - block + 1
    slopes = []
    for _ in range(reps):
        xs, ys = [], []
        while len(xs) < n:
            s = rng.randrange(starts)
            xs.extend(x[s:s + block])
            ys.extend(y[s:s + block])
        b, _, _ = ols(xs[:n], ys[:n])
        slopes.append(b)
    slopes.sort()
    return slopes[int(0.025 * reps)], slopes[int(0.975 * reps) - 1]


def series_stats(x, y):
    n = len(x)
    b, a0, res = ols(x, y)
    lag = max(1, int(math.floor(4 * (n / 100.0) ** (2.0 / 9.0))))
    se = newey_west(x, res, lag)
    block = max(2, int(round(n ** (1.0 / 3.0))))
    lo_b, hi_b = block_bootstrap(x, y, block) if n >= 3 * block else (float("nan"), float("nan"))
    return {
        "n": n,
        "first": y[0],
        "last": y[-1],
        "min": min(y),
        "max": max(y),
        "slopePerMin": b,
        "hac": {"lag": lag, "se": se, "ci95": [b - 1.96 * se, b + 1.96 * se]},
        "blockBootstrap": {"block": block, "reps": 2000, "ci95": [lo_b, hi_b]},
        "upper95": max(b + 1.96 * se, hi_b if not math.isnan(hi_b) else -math.inf),
    }


def rounded(v, nd=5):
    if isinstance(v, float):
        if math.isnan(v) or math.isinf(v):
            return None
        return round(v, nd)
    if isinstance(v, dict):
        return {k: rounded(w, nd) for k, w in v.items()}
    if isinstance(v, list):
        return [rounded(w, nd) for w in v]
    return v


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("samples")
    ap.add_argument("summary")
    ap.add_argument("out")
    ap.add_argument("--warmup-min", type=float, default=None)
    ap.add_argument("--extra", default=None, help="the QA script's file checks (ffprobe, owner files)")
    args = ap.parse_args()

    samples = []
    with open(args.samples, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if line:
                samples.append(json.loads(line))
    with open(args.summary, encoding="utf-8") as f:
        summary = json.load(f)
    warm = args.warmup_min if args.warmup_min is not None else float(summary.get("warmupMinutes", 30))

    after = [s for s in samples if s["t"] / 60.0 >= warm]
    out = {
        "samples": len(samples),
        "samplesAfterWarmup": len(after),
        "warmupMinutes": warm,
        "spanMinutes": [round(after[0]["t"] / 60.0, 2), round(after[-1]["t"] / 60.0, 2)] if after else None,
        "series": {},
        "gates": {},
    }
    if len(after) < 12:
        out["gates"]["enoughSamples"] = {"ok": False, "why": "fewer than 12 samples after the warm-up"}
    for key in list(GATES) + REPORTED:
        pts = [(s["t"] / 60.0, float(s[key])) for s in after if key in s and s[key] is not None]
        if len(pts) < 12:
            continue
        x = [p[0] for p in pts]
        y = [p[1] for p in pts]
        out["series"][key] = series_stats(x, y)
        if key in GATES:
            lim, lim_hi = GATES[key]
            st = out["series"][key]
            out["gates"][key + "Slope"] = {
                "slopePerMin": st["slopePerMin"],
                "upper95": st["upper95"],
                "limit": lim,
                "upperLimit": lim_hi,
                "ok": st["slopePerMin"] <= lim and st["upper95"] <= lim_hi,
            }

    # Frames, from the step's own totals (counted from the start of the outputs).
    fr = summary.get("frames", {})
    lag = fr.get("renderLagPercent", -1)
    skip = fr.get("encodeSkipPercent", -1)
    stream = summary.get("streamAtEnd", {})
    out["gates"]["renderLag"] = {"percent": lag, "limit": 0.1, "ok": 0 <= lag < 0.1}
    out["gates"]["encodeSkips"] = {"percent": skip, "limit": 0.1, "ok": 0 <= skip < 0.1}
    out["gates"]["networkDrops"] = {"dropped": stream.get("dropped"), "reconnects": stream.get("reconnects"),
                                    "ok": stream.get("dropped") == 0 and stream.get("reconnects") == 0}
    # Frames lagged and skipped after the warm-up, from the cumulative counters in the samples.
    if after and samples:
        base = next((s for s in samples if s["t"] / 60.0 >= warm), None)
        last = samples[-1]
        if base:
            rt = last["renderTotal"] - base["renderTotal"]
            et = last["encodeTotal"] - base["encodeTotal"]
            out["afterWarmup"] = {
                "renderLagPercent": round(100.0 * (last["renderLagged"] - base["renderLagged"]) / rt, 4) if rt else None,
                "encodeSkipPercent": round(100.0 * (last["encodeSkipped"] - base["encodeSkipped"]) / et, 4) if et else None,
                "uiLateMaxMs": max((s.get("uiLateMaxMs", 0) for s in after), default=0),
                "fpsMin": min((s.get("fps", 0) for s in after), default=0),
            }
    out["gates"]["externalConnections"] = {"seen": summary.get("externalConnections", []),
                                           "ok": not summary.get("externalConnections")}
    out["gates"]["stepFunctional"] = {"problems": summary.get("problems", []), "ok": not summary.get("problems")}
    out["gates"]["ranFullLength"] = {"endReason": summary.get("endReason"), "ranMinutes": summary.get("ranMinutes"),
                                     "planned": summary.get("minutes"),
                                     "ok": summary.get("endReason") == "time"}
    if args.extra:
        with open(args.extra, encoding="utf-8") as f:
            extra = json.load(f)
        for k, v in extra.items():
            if isinstance(v, dict) and "ok" in v:
                out["gates"][k] = v
    out["ok"] = all(g.get("ok") for g in out["gates"].values())
    out = rounded(out)
    with open(args.out, "w", encoding="utf-8") as f:
        json.dump(out, f, indent=2)
    for k, g in out["gates"].items():
        print("%-22s %s" % (k, "ok" if g.get("ok") else "FAIL"))
    for k in GATES:
        st = out["series"].get(k)
        if st:
            print("  %-14s slope %+.5f /min  HAC %s  bootstrap %s" % (
                k, st["slopePerMin"], st["hac"]["ci95"], st["blockBootstrap"]["ci95"]))
    return 0 if out["ok"] else 2


if __name__ == "__main__":
    sys.exit(main())

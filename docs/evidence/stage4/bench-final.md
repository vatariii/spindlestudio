# Stage 4 comparison with stock OBS Studio (log 507)

Spindle Studio build `2773d99` (QA build 493) against OBS Studio 33.0.3 (`f2aa9ce`) built from the
same pinned source and run portable from the QA folder. Workloads as in 05_QUALIFICATION_PROTOCOL:
W1 a 1440p60 test card and a 1 kHz tone, streamed (NVENC H.264 1080p60 6000 kbit/s CBR to a
local RTMP listener) and recorded (NVENC AV1 1440p60 CQP 18, hybrid MP4, tracks 1 to 3); W2 adds
three looping 1080p60 clips, the chat overlay at 10 messages a second, a Tonearm source and an
alert every 30 s; W3 is W2 while a QA program keeps the GPU about 85 % busy with the same fixed
work per frame for both apps. Run on 2026-12-17,
00:51 to 11:40, in a random order.

**Result: W1 and W2 pass every gate. W3 passes five gates and fails the render-time gate
(5.061 ms against 3.708 + 0.5 ms).** The cause is S4-30: the time to draw Studio's preview while
the GPU is saturated (render_displays p99 8.7 ms against 4.3 ms). Output was unaffected (worst run
0.008 % lagged, no dropped frames).

**Outside activity during the run.** The bench hashes the files of the installed OBS Studio before
and after; they changed. Their own logs show the installed OBS Studio (not portable, started with
no arguments) running three times between 03:18:41 and 03:35:09, outside the bench, which only
starts its portable copy with `--portable`. The bench wrote nothing there. One measured run overlapped
that window: W2 Spindle Studio pass 2 (03:10:36 to 03:22:38), for the last 4 of its 10 measured
minutes; W2 OBS Studio pass 2 overlapped for 39 s of its unmeasured warm-up. W2 passes with that
pair included; the overlap could only have worked against Spindle Studio. No W1 or W3 run overlapped.

The report as the bench wrote it:

Protocol: random order (seed 20261216), 5 passes; each run 120 s of warm-up left out of every statistic, then 10 min measured; 120 s of rest before each run; 300 s of unmeasured thermal warm-up first.

Differences are Spindle Studio minus OBS Studio, paired by pass. Spread is the lowest and highest run. The interval is the sign test's for the median difference, with the coverage the number of pairs allows. d_z is the mean paired difference over its standard deviation; with five pairs it is a rough guide only. A workload with fewer than 5 valid pairs is NOT QUALIFYING in every gate.

Not equal between the two halves:

- OBS Studio's half is driven by obs_bench.lua, whose timers libobs runs on its graphics thread (obs-scripting timers are tick callbacks): the 10 overlay messages a second, the alert restarts and the 10 s counter reads are charged to OBS Studio's frame time and lag. Its sample file is written once, after the outputs stop. Spindle Studio's half runs on its UI thread. This favours Spindle Studio on render time and frames lagged; the size is not measured.
- Frames skipped by encoding lag come from the log line libobs writes when outputs stop, for both apps, so they cover the whole run including the warm-up (obslua cannot read the counter during the run). Frames lagged and stream frames dropped are counted after the warm-up only.

### W1 (valid runs: Spindle Studio 5, OBS Studio 5; pairs 5)

Runs as measured:

| Pass | App | Order in pass | fps | Render ms | Lagged % | Skipped % | Dropped % | CPU % | Private MB | Recording |
|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 1 | Spindle Studio | 1 | 60.00 | 0.618 | 0.000 | 0.000 | 0.000 | 0.85 | 1082 | decodes |
| 1 | OBS Studio | 2 | 60.00 | 0.511 | 0.000 | 0.000 | 0.000 | 0.64 | 1024 | decodes |
| 2 | OBS Studio | 1 | 60.00 | 0.651 | 0.000 | 0.000 | 0.000 | 0.80 | 1004 | decodes |
| 2 | Spindle Studio | 2 | 60.00 | 0.631 | 0.000 | 0.000 | 0.000 | 0.81 | 1075 | decodes |
| 3 | OBS Studio | 1 | 60.00 | 0.538 | 0.000 | 0.000 | 0.000 | 1.12 | 1023 | decodes |
| 3 | Spindle Studio | 2 | 60.00 | 0.517 | 0.000 | 0.000 | 0.000 | 0.94 | 1084 | decodes |
| 4 | Spindle Studio | 1 | 60.00 | 0.542 | 0.000 | 0.000 | 0.000 | 0.58 | 1084 | decodes |
| 4 | OBS Studio | 2 | 60.00 | 0.515 | 0.000 | 0.000 | 0.000 | 1.02 | 1021 | decodes |
| 5 | Spindle Studio | 1 | 60.00 | 0.508 | 0.000 | 0.000 | 0.000 | 0.78 | 1087 | decodes |
| 5 | OBS Studio | 2 | 60.00 | 0.514 | 0.000 | 0.000 | 0.000 | 0.58 | 1019 | decodes |

| Metric | Spindle Studio median [spread] | OBS Studio 33.0.3 median [spread] | Paired difference: median (HL) | Interval (coverage) | Relative | d_z |
|---|---:|---:|---:|---:|---:|---:|
| Frame rate (fps, mean) | 60.00 [60.00, 60.00] | 60.00 [60.00, 60.00] | +0.00 (+0.00) | 0.00 to 0.00 (93.8 %) | +0.0 % | n/a |
| Render time (ms, mean) | 0.542 [0.508, 0.631] | 0.515 [0.511, 0.651] | -0.006 (+0.004) | -0.021 to 0.107 (93.8 %) | +5.2 % | +0.32 |
| Render time (ms, p95 of 10 s samples) | 0.574 [0.545, 0.657] | 0.563 [0.539, 0.683] | +0.006 (+0.006) | -0.028 to 0.094 (93.8 %) | +2.0 % | +0.34 |
| Frames on time (% of frame intervals within 2 % of 16.7 ms, profiler) | 99.3 [95.2, 99.9] | 99.8 [4.6, 99.9] | -0.5 (-0.5) | -2.8 to 94.9 (93.8 %) | -0.5 % | +0.41 |
| Drawing the app's own windows, 99th percentile (ms, profiler render_displays) | 0.144 [0.126, 0.169] | 0.160 [0.136, 0.172] | -0.003 (-0.006) | -0.034 to 0.010 (93.8 %) | -10.0 % | -0.42 |
| Frames lagged (%, after the warm-up) | 0.000 [0.000, 0.000] | 0.000 [0.000, 0.000] | +0.000 (+0.000) | 0.000 to 0.000 (93.8 %) | n/a | n/a |
| Frames skipped by encoding lag (%, log, worst output, whole run) | 0.000 [0.000, 0.000] | 0.000 [0.000, 0.000] | +0.000 (+0.000) | 0.000 to 0.000 (93.8 %) | n/a | n/a |
| Stream frames dropped (%, after the warm-up) | 0.000 [0.000, 0.000] | 0.000 [0.000, 0.000] | +0.000 (+0.000) | 0.000 to 0.000 (93.8 %) | n/a | n/a |
| CPU (% of all logical processors, mean) | 0.81 [0.58, 0.94] | 0.80 [0.58, 1.12] | +0.00 (+0.00) | -0.44 to 0.22 (93.8 %) | +0.4 % | -0.15 |
| CPU (p95 of 2 s samples) | 1.00 [0.76, 1.12] | 1.22 [0.73, 3.44] | -0.20 (-0.20) | -2.46 to 0.27 (93.8 %) | -18.0 % | -0.47 |
| Private memory, process tree (MB, mean) | 1084 [1075, 1087] | 1021 [1004, 1024] | +63 (+64) | 58 to 71 (93.8 %) | +6.2 % | +13.10 |
| Private memory, process tree (MB, max) | 1086 [1077, 1088] | 1023 [1006, 1026] | +63 (+64) | 58 to 70 (93.8 %) | +6.2 % | +13.21 |
| Working set, process tree (MB, mean) | 520 [514, 535] | 496 [491, 510] | +29 (+23) | 6 to 39 (93.8 %) | +4.8 % | +1.78 |
| Processes in the tree (mean) | 1.0 [1.0, 1.0] | 1.0 [1.0, 1.0] | +0.0 (+0.0) | 0.0 to 0.0 (93.8 %) | +0.0 % | n/a |
| Kernel handles (mean) | 2772 [2770, 2773] | 2710 [2708, 2712] | +61 (+61) | 60 to 65 (93.8 %) | +2.3 % | +29.20 |
| Threads (mean) | 119 [119, 119] | 112 [111, 112] | +7 (+7) | 7 to 8 (93.8 %) | +6.4 % | +19.67 |
| GPU 3D engine time charged to the app (Windows accounting, %, mean) | 42.2 [34.5, 53.5] | 16.3 [14.2, 23.0] | +27.3 (+27.3) | 11.5 to 39.3 (93.8 %) | +159.0 % | +2.66 |
| GPU video encode, app's processes (%, mean) | 39.9 [39.9, 40.0] | 40.0 [40.0, 40.0] | -0.1 (-0.1) | -0.1 to -0.0 (93.8 %) | -0.4 % | -1.85 |
| GPU 3D, whole machine (%, mean) | 43.9 [35.7, 54.7] | 17.8 [15.5, 24.4] | +26.0 (+26.0) | 11.3 to 39.1 (93.8 %) | +145.9 % | +2.62 |
| GPU utilisation, nvidia-smi (%, mean) | 8.8 [8.7, 10.4] | 9.4 [9.2, 14.9] | -0.7 (-0.7) | -4.5 to -0.5 (93.8 %) | -6.9 % | -0.83 |
| GPU board power (W, mean) | 51 [51, 52] | 52 [51, 54] | -1 (-1) | -2 to 0 (93.8 %) | -1.2 % | -0.90 |
| GPU temperature (C, max) | 39 [38, 41] | 39 [38, 42] | +0 (+0) | -3 to 3 (93.8 %) | +0.0 % | +0.00 |
| GPU load's own frame rate (W3, fps, whole run) | n/a | n/a | n/a | n/a | n/a | n/a |

Suggested acceptance (05_QUALIFICATION_PROTOCOL.md):

| Gate | Result | Numbers |
|---|---|---|
| Median render time <= OBS Studio + 0.5 ms | PASS | 0.542 ms against 0.515 + 0.5 ms |
| Every run's frames lagged <= 0.1 %, median <= OBS Studio + 0.05 points | PASS | worst 0.000 %, median 0.000 % against 0.000 % + 0.05 |
| Every run's frames skipped <= 0.1 %, median <= OBS Studio + 0.05 points | PASS | worst 0.000 %, median 0.000 % against 0.000 % + 0.05 |
| Every run's frames dropped <= 0.1 %, median <= OBS Studio + 0.05 points | PASS | worst 0.000 %, median 0.000 % against 0.000 % + 0.05 |
| Median private memory of the process tree <= OBS Studio + 15 % | PASS | 1084 MB against 1021 MB + 15 % = 1174 MB (+6.2 %) |
| Every recording decodes without an error (both apps) | PASS | 10 recordings decoded cleanly |

### W2 (valid runs: Spindle Studio 5, OBS Studio 5; pairs 5)

Runs as measured:

| Pass | App | Order in pass | fps | Render ms | Lagged % | Skipped % | Dropped % | CPU % | Private MB | Recording |
|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 1 | OBS Studio | 1 | 60.00 | 1.799 | 0.000 | 0.000 | 0.000 | 7.56 | 2008 | decodes |
| 1 | Spindle Studio | 2 | 60.00 | 2.652 | 0.000 | 0.000 | 0.000 | 8.22 | 2116 | decodes |
| 2 | Spindle Studio | 1 | 60.00 | 2.380 | 0.003 | 0.002 | 0.000 | 8.07 | 2142 | decodes |
| 2 | OBS Studio | 2 | 60.00 | 3.125 | 0.006 | 0.005 | 0.000 | 8.13 | 2005 | decodes |
| 3 | Spindle Studio | 1 | 60.00 | 1.733 | 0.000 | 0.000 | 0.000 | 7.15 | 2146 | decodes |
| 3 | OBS Studio | 2 | 60.00 | 1.612 | 0.000 | 0.000 | 0.000 | 6.98 | 1995 | decodes |
| 4 | OBS Studio | 1 | 60.00 | 1.719 | 0.000 | 0.000 | 0.000 | 6.97 | 1999 | decodes |
| 4 | Spindle Studio | 2 | 60.00 | 1.667 | 0.000 | 0.000 | 0.000 | 6.69 | 2130 | decodes |
| 5 | OBS Studio | 1 | 60.00 | 1.643 | 0.000 | 0.000 | 0.000 | 6.72 | 2002 | decodes |
| 5 | Spindle Studio | 2 | 60.00 | 1.631 | 0.000 | 0.000 | 0.000 | 6.63 | 2134 | decodes |

| Metric | Spindle Studio median [spread] | OBS Studio 33.0.3 median [spread] | Paired difference: median (HL) | Interval (coverage) | Relative | d_z |
|---|---:|---:|---:|---:|---:|---:|
| Frame rate (fps, mean) | 60.00 [60.00, 60.00] | 60.00 [60.00, 60.00] | +0.00 (+0.00) | 0.00 to 0.00 (93.8 %) | +0.0 % | n/a |
| Render time (ms, mean) | 1.733 [1.631, 2.652] | 1.719 [1.612, 3.125] | -0.012 (+0.034) | -0.745 to 0.853 (93.8 %) | +0.8 % | +0.06 |
| Render time (ms, p95 of 10 s samples) | 1.936 [1.817, 3.118] | 1.881 [1.808, 3.659] | -0.023 (+0.045) | -0.637 to 0.862 (93.8 %) | +2.9 % | +0.11 |
| Frames on time (% of frame intervals within 2 % of 16.7 ms, profiler) | 99.3 [99.0, 100.0] | 99.9 [14.1, 100.0] | -0.0 (-0.0) | -0.9 to 85.2 (93.8 %) | -0.6 % | +0.44 |
| Drawing the app's own windows, 99th percentile (ms, profiler render_displays) | 0.248 [0.211, 0.270] | 0.231 [0.209, 0.350] | +0.002 (+0.002) | -0.086 to 0.019 (93.8 %) | +7.4 % | -0.23 |
| Frames lagged (%, after the warm-up) | 0.000 [0.000, 0.003] | 0.000 [0.000, 0.006] | +0.000 (+0.000) | -0.003 to 0.000 (93.8 %) | n/a | -0.45 |
| Frames skipped by encoding lag (%, log, worst output, whole run) | 0.000 [0.000, 0.002] | 0.000 [0.000, 0.005] | +0.000 (+0.000) | -0.002 to 0.000 (93.8 %) | n/a | -0.45 |
| Stream frames dropped (%, after the warm-up) | 0.000 [0.000, 0.000] | 0.000 [0.000, 0.000] | +0.000 (+0.000) | 0.000 to 0.000 (93.8 %) | n/a | n/a |
| CPU (% of all logical processors, mean) | 7.15 [6.63, 8.22] | 6.98 [6.72, 8.13] | -0.06 (+0.04) | -0.28 to 0.66 (93.8 %) | +2.5 % | +0.23 |
| CPU (p95 of 2 s samples) | 8.52 [7.91, 9.69] | 8.08 [7.81, 12.50] | +0.25 (+0.25) | -3.25 to 1.00 (93.8 %) | +5.5 % | -0.17 |
| Private memory, process tree (MB, mean) | 2134 [2116, 2146] | 2002 [1995, 2008] | +132 (+132) | 108 to 150 (93.8 %) | +6.6 % | +8.63 |
| Private memory, process tree (MB, max) | 2162 [2158, 2171] | 2022 [2017, 2028] | +138 (+138) | 134 to 153 (93.8 %) | +6.9 % | +18.96 |
| Working set, process tree (MB, mean) | 1471 [1462, 1475] | 1426 [1417, 1432] | +40 (+44) | 30 to 57 (93.8 %) | +3.2 % | +3.67 |
| Processes in the tree (mean) | 6.0 [6.0, 6.0] | 6.0 [6.0, 6.0] | +0.0 (+0.0) | 0.0 to 0.0 (93.8 %) | +0.0 % | n/a |
| Kernel handles (mean) | 6582 [6560, 6596] | 6290 [6250, 6374] | +279 (+279) | 209 to 344 (93.8 %) | +4.6 % | +5.76 |
| Threads (mean) | 469 [466, 470] | 458 [450, 468] | +9 (+9) | 0 to 20 (93.8 %) | +2.3 % | +1.38 |
| GPU 3D engine time charged to the app (Windows accounting, %, mean) | 25.4 [16.0, 32.7] | 16.1 [12.5, 34.2] | +3.5 (+3.5) | -3.8 to 18.6 (93.8 %) | +57.8 % | +0.51 |
| GPU video encode, app's processes (%, mean) | 40.0 [39.9, 40.0] | 40.0 [39.8, 40.0] | +0.0 (+0.0) | -0.1 to 0.3 (93.8 %) | -0.0 % | +0.24 |
| GPU 3D, whole machine (%, mean) | 26.8 [19.6, 33.9] | 17.7 [15.0, 35.9] | +4.6 (+4.6) | -4.3 to 18.1 (93.8 %) | +51.0 % | +0.52 |
| GPU utilisation, nvidia-smi (%, mean) | 14.4 [13.9, 20.9] | 15.1 [14.3, 19.4] | -0.3 (+0.3) | -0.9 to 1.5 (93.8 %) | -5.0 % | +0.22 |
| GPU board power (W, mean) | 54 [53, 57] | 54 [54, 56] | -0 (+0) | -1 to 2 (93.8 %) | -1.2 % | +0.20 |
| GPU temperature (C, max) | 39 [38, 43] | 40 [39, 41] | +0 (+0) | -3 to 3 (93.8 %) | -2.5 % | +0.00 |
| GPU load's own frame rate (W3, fps, whole run) | n/a | n/a | n/a | n/a | n/a | n/a |

Suggested acceptance (05_QUALIFICATION_PROTOCOL.md):

| Gate | Result | Numbers |
|---|---|---|
| Median render time <= OBS Studio + 0.5 ms | PASS | 1.733 ms against 1.719 + 0.5 ms |
| Every run's frames lagged <= 0.1 %, median <= OBS Studio + 0.05 points | PASS | worst 0.003 %, median 0.000 % against 0.000 % + 0.05 |
| Every run's frames skipped <= 0.1 %, median <= OBS Studio + 0.05 points | PASS | worst 0.002 %, median 0.000 % against 0.000 % + 0.05 |
| Every run's frames dropped <= 0.1 %, median <= OBS Studio + 0.05 points | PASS | worst 0.000 %, median 0.000 % against 0.000 % + 0.05 |
| Median private memory of the process tree <= OBS Studio + 15 % | PASS | 2134 MB against 2002 MB + 15 % = 2302 MB (+6.6 %) |
| Every recording decodes without an error (both apps) | PASS | 10 recordings decoded cleanly |

### W3 (valid runs: Spindle Studio 5, OBS Studio 5; pairs 5)

Runs as measured:

| Pass | App | Order in pass | fps | Render ms | Lagged % | Skipped % | Dropped % | CPU % | Private MB | Recording |
|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 1 | Spindle Studio | 1 | 60.00 | 4.714 | 0.000 | 0.000 | 0.000 | 8.13 | 2136 | decodes |
| 1 | OBS Studio | 2 | 60.00 | 4.708 | 0.000 | 0.000 | 0.000 | 8.15 | 2012 | decodes |
| 2 | OBS Studio | 1 | 60.00 | 4.037 | 0.031 | 0.025 | 0.000 | 8.65 | 2003 | decodes |
| 2 | Spindle Studio | 2 | 60.00 | 4.795 | 0.008 | 0.007 | 0.000 | 7.50 | 2140 | decodes |
| 3 | Spindle Studio | 1 | 60.00 | 5.151 | 0.000 | 0.002 | 0.000 | 7.88 | 2154 | decodes |
| 3 | OBS Studio | 2 | 60.00 | 3.708 | 0.000 | 0.000 | 0.000 | 7.58 | 2004 | decodes |
| 4 | Spindle Studio | 1 | 60.00 | 5.068 | 0.000 | 0.000 | 0.000 | 7.69 | 2146 | decodes |
| 4 | OBS Studio | 2 | 60.00 | 3.417 | 0.000 | 0.000 | 0.000 | 7.51 | 2003 | decodes |
| 5 | Spindle Studio | 1 | 60.00 | 5.061 | 0.000 | 0.000 | 0.000 | 7.64 | 2145 | decodes |
| 5 | OBS Studio | 2 | 60.00 | 3.606 | 0.000 | 0.000 | 0.000 | 7.68 | 2000 | decodes |

| Metric | Spindle Studio median [spread] | OBS Studio 33.0.3 median [spread] | Paired difference: median (HL) | Interval (coverage) | Relative | d_z |
|---|---:|---:|---:|---:|---:|---:|
| Frame rate (fps, mean) | 60.00 [60.00, 60.00] | 60.00 [60.00, 60.00] | +0.00 (+0.00) | 0.00 to 0.00 (93.8 %) | +0.0 % | n/a |
| Render time (ms, mean) | 5.061 [4.714, 5.151] | 3.708 [3.417, 4.708] | +1.443 (+1.107) | 0.006 to 1.651 (93.8 %) | +36.5 % | +1.56 |
| Render time (ms, p95 of 10 s samples) | 6.080 [5.765, 6.616] | 4.377 [4.245, 5.514] | +1.751 (+1.611) | 0.306 to 2.344 (93.8 %) | +38.9 % | +2.00 |
| Frames on time (% of frame intervals within 2 % of 16.7 ms, profiler) | 99.5 [99.5, 100.0] | 99.6 [4.6, 99.8] | +0.1 (+47.4) | -0.4 to 95.4 (93.8 %) | -0.0 % | +0.73 |
| Drawing the app's own windows, 99th percentile (ms, profiler render_displays) | 8.742 [8.252, 8.866] | 4.259 [3.603, 7.985] | +4.512 (+4.512) | 0.267 to 5.091 (93.8 %) | +105.3 % | +1.91 |
| Frames lagged (%, after the warm-up) | 0.000 [0.000, 0.008] | 0.000 [0.000, 0.031] | +0.000 (+0.000) | -0.022 to 0.000 (93.8 %) | n/a | -0.45 |
| Frames skipped by encoding lag (%, log, worst output, whole run) | 0.000 [0.000, 0.007] | 0.000 [0.000, 0.025] | +0.000 (+0.000) | -0.019 to 0.002 (93.8 %) | n/a | -0.38 |
| Stream frames dropped (%, after the warm-up) | 0.000 [0.000, 0.000] | 0.000 [0.000, 0.000] | +0.000 (+0.000) | 0.000 to 0.000 (93.8 %) | n/a | n/a |
| CPU (% of all logical processors, mean) | 7.69 [7.50, 8.13] | 7.68 [7.51, 8.65] | -0.02 (-0.02) | -1.14 to 0.30 (93.8 %) | +0.2 % | -0.25 |
| CPU (p95 of 2 s samples) | 9.20 [8.76, 9.37] | 8.91 [8.54, 14.65] | -0.15 (-2.32) | -5.48 to 0.83 (93.8 %) | +3.2 % | -0.61 |
| Private memory, process tree (MB, mean) | 2145 [2136, 2154] | 2003 [2000, 2012] | +142 (+141) | 124 to 150 (93.8 %) | +7.0 % | +14.13 |
| Private memory, process tree (MB, max) | 2170 [2166, 2185] | 2025 [2023, 2041] | +145 (+145) | 135 to 160 (93.8 %) | +7.2 % | +15.44 |
| Working set, process tree (MB, mean) | 1478 [1472, 1481] | 1439 [1430, 1460] | +39 (+39) | 12 to 46 (93.8 %) | +2.7 % | +2.66 |
| Processes in the tree (mean) | 6.0 [6.0, 6.0] | 6.0 [6.0, 6.0] | +0.0 (+0.0) | 0.0 to 0.0 (93.8 %) | +0.0 % | n/a |
| Kernel handles (mean) | 6583 [6554, 6623] | 6296 [6294, 6334] | +268 (+274) | 221 to 327 (93.8 %) | +4.6 % | +7.09 |
| Threads (mean) | 468 [465, 476] | 459 [457, 462] | +6 (+7) | 4 to 19 (93.8 %) | +1.8 % | +1.45 |
| GPU 3D engine time charged to the app (Windows accounting, %, mean) | 5.8 [5.7, 5.8] | 6.1 [5.9, 6.1] | -0.3 (-0.2) | -0.3 to -0.1 (93.8 %) | -4.5 % | -2.15 |
| GPU video encode, app's processes (%, mean) | 39.8 [39.7, 39.9] | 39.8 [39.7, 39.9] | +0.0 (+0.0) | -0.1 to 0.2 (93.8 %) | +0.0 % | +0.10 |
| GPU 3D, whole machine (%, mean) | 77.9 [75.5, 78.4] | 81.2 [75.3, 82.1] | -3.4 (-3.2) | -4.9 to 0.1 (93.8 %) | -4.1 % | -1.56 |
| GPU utilisation, nvidia-smi (%, mean) | 99.3 [99.3, 99.3] | 98.3 [98.2, 99.3] | +1.0 (+0.5) | -0.0 to 1.1 (93.8 %) | +1.0 % | +1.06 |
| GPU board power (W, mean) | 214 [212, 215] | 214 [212, 216] | +0 (-0) | -1 to 0 (93.8 %) | -0.3 % | -0.38 |
| GPU temperature (C, max) | 72 [71, 72] | 71 [71, 72] | +0 (+0) | 0 to 1 (93.8 %) | +1.4 % | +0.45 |
| GPU load's own frame rate (W3, fps, whole run) | 56.12 [54.88, 56.48] | 56.61 [53.72, 56.74] | -0.23 (-0.19) | -0.56 to 1.16 (93.8 %) | -0.9 % | -0.00 |

Suggested acceptance (05_QUALIFICATION_PROTOCOL.md):

| Gate | Result | Numbers |
|---|---|---|
| Median render time <= OBS Studio + 0.5 ms | FAIL | 5.061 ms against 3.708 + 0.5 ms |
| Every run's frames lagged <= 0.1 %, median <= OBS Studio + 0.05 points | PASS | worst 0.008 %, median 0.000 % against 0.000 % + 0.05 |
| Every run's frames skipped <= 0.1 %, median <= OBS Studio + 0.05 points | PASS | worst 0.007 %, median 0.000 % against 0.000 % + 0.05 |
| Every run's frames dropped <= 0.1 %, median <= OBS Studio + 0.05 points | PASS | worst 0.000 %, median 0.000 % against 0.000 % + 0.05 |
| Median private memory of the process tree <= OBS Studio + 15 % | PASS | 2145 MB against 2003 MB + 15 % = 2304 MB (+7.0 %) |
| Every recording decodes without an error (both apps) | PASS | 10 recordings decoded cleanly |

Verdict: W1: 6 PASS; W2: 6 PASS; W3: 5 PASS, 1 FAIL [render]

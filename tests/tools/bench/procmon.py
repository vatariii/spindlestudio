# SPDX-License-Identifier: GPL-2.0-or-later
"""External telemetry for the Stage 4 comparison: the same sampler watches
Spindle Studio and stock OBS Studio, from outside either process.

    python -I tests/tools/bench/procmon.py --pid <root pid> --out samples.jsonl
        [--every 2] [--seconds 600] [--stop-file path] [--exclude ffmpeg.exe ...]

Every --every seconds it writes one JSON line for the process and all of its
descendants (browser helpers included): CPU as a share of all logical
processors, private bytes and working set, kernel handles, threads, the root's
GDI and USER objects, and the GPU engine use Windows reports per process (3D and
video encode, PDH "GPU Engine" counters), plus the whole machine's 3D use.
Read-only: it opens the processes with query rights only. Standard library only.
"""

import argparse
import ctypes
import ctypes.wintypes as wt
import json
import os
import sys
import time

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
psapi = ctypes.WinDLL("psapi", use_last_error=True)
user32 = ctypes.WinDLL("user32", use_last_error=True)
pdh = ctypes.WinDLL("pdh", use_last_error=True)

PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
PROCESS_QUERY_INFORMATION = 0x0400
PROCESS_VM_READ = 0x0010
TH32CS_SNAPPROCESS = 0x2


class PROCESSENTRY32W(ctypes.Structure):
    _fields_ = [("dwSize", wt.DWORD), ("cntUsage", wt.DWORD), ("th32ProcessID", wt.DWORD),
                ("th32DefaultHeapID", ctypes.c_void_p), ("th32ModuleID", wt.DWORD), ("cntThreads", wt.DWORD),
                ("th32ParentProcessID", wt.DWORD), ("pcPriClassBase", ctypes.c_long), ("dwFlags", wt.DWORD),
                ("szExeFile", ctypes.c_wchar * 260)]


class PMCEX(ctypes.Structure):
    _fields_ = [("cb", wt.DWORD), ("PageFaultCount", wt.DWORD), ("PeakWorkingSetSize", ctypes.c_size_t),
                ("WorkingSetSize", ctypes.c_size_t), ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
                ("QuotaPagedPoolUsage", ctypes.c_size_t), ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
                ("QuotaNonPagedPoolUsage", ctypes.c_size_t), ("PagefileUsage", ctypes.c_size_t),
                ("PeakPagefileUsage", ctypes.c_size_t), ("PrivateUsage", ctypes.c_size_t)]


class FILETIME(ctypes.Structure):
    _fields_ = [("lo", wt.DWORD), ("hi", wt.DWORD)]


k32.CreateToolhelp32Snapshot.restype = wt.HANDLE
k32.OpenProcess.restype = wt.HANDLE
k32.Process32FirstW.argtypes = [wt.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
k32.Process32NextW.argtypes = [wt.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]


def tree(root, exclude=()):
    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
    pe = PROCESSENTRY32W()
    pe.dwSize = ctypes.sizeof(pe)
    procs = {}
    ok = k32.Process32FirstW(snap, ctypes.byref(pe))
    while ok:
        procs[pe.th32ProcessID] = (pe.th32ParentProcessID, pe.cntThreads, pe.szExeFile)
        ok = k32.Process32NextW(snap, ctypes.byref(pe))
    k32.CloseHandle(snap)
    if root not in procs:
        return {}
    keep = {root: procs[root]}
    grew = True
    while grew:
        grew = False
        for pid, (ppid, n, name) in procs.items():
            if pid not in keep and ppid in keep and pid != ppid and name.lower() not in exclude:
                keep[pid] = (ppid, n, name)
                grew = True
    return keep


def ft(f):
    return (f.hi << 32) | f.lo


def proc_stats(pid):
    h = k32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, False, pid)
    if not h:
        h = k32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
    if not h:
        return None
    try:
        c, e, kt, ut = FILETIME(), FILETIME(), FILETIME(), FILETIME()
        k32.GetProcessTimes(h, ctypes.byref(c), ctypes.byref(e), ctypes.byref(kt), ctypes.byref(ut))
        m = PMCEX()
        m.cb = ctypes.sizeof(m)
        psapi.GetProcessMemoryInfo(h, ctypes.byref(m), m.cb)
        hc = wt.DWORD(0)
        k32.GetProcessHandleCount(h, ctypes.byref(hc))
        return {"cpu100ns": ft(kt) + ft(ut), "private": m.PrivateUsage, "ws": m.WorkingSetSize,
                "handles": hc.value, "gdi": user32.GetGuiResources(h, 0), "user": user32.GetGuiResources(h, 1)}
    finally:
        k32.CloseHandle(h)


# --- PDH: GPU engine use per process --------------------------------------------------------

class PDH_FMT_COUNTERVALUE(ctypes.Structure):
    _fields_ = [("CStatus", wt.DWORD), ("doubleValue", ctypes.c_double)]


class PDH_FMT_COUNTERVALUE_ITEM_W(ctypes.Structure):
    _fields_ = [("szName", wt.LPWSTR), ("FmtValue", PDH_FMT_COUNTERVALUE)]


PDH_FMT_DOUBLE = 0x200
PDH_MORE_DATA = 0x800007D2


class Gpu:
    def __init__(self):
        self.q = wt.HANDLE()
        self.c = wt.HANDLE()
        self.ok = pdh.PdhOpenQueryW(None, 0, ctypes.byref(self.q)) == 0 and pdh.PdhAddEnglishCounterW(
            self.q, "\\GPU Engine(*)\\Utilization Percentage", 0, ctypes.byref(self.c)) == 0
        if self.ok:
            pdh.PdhCollectQueryData(self.q)

    def sample(self):
        """{pid: {"3d": pct, "enc": pct}}, total 3D"""
        if not self.ok or pdh.PdhCollectQueryData(self.q) != 0:
            return {}, None
        size = wt.DWORD(0)
        count = wt.DWORD(0)
        r = pdh.PdhGetFormattedCounterArrayW(self.c, PDH_FMT_DOUBLE, ctypes.byref(size), ctypes.byref(count), None)
        if (r & 0xFFFFFFFF) != PDH_MORE_DATA:
            return {}, None
        buf = (ctypes.c_byte * size.value)()
        r = pdh.PdhGetFormattedCounterArrayW(self.c, PDH_FMT_DOUBLE, ctypes.byref(size), ctypes.byref(count), buf)
        if r != 0:
            return {}, None
        items = ctypes.cast(buf, ctypes.POINTER(PDH_FMT_COUNTERVALUE_ITEM_W))
        per = {}
        total3d = 0.0
        for i in range(count.value):
            name = items[i].szName or ""
            v = items[i].FmtValue.doubleValue
            if "pid_" not in name:
                continue
            try:
                pid = int(name.split("pid_")[1].split("_")[0])
            except ValueError:
                continue
            kind = "3d" if "engtype_3D" in name else "enc" if "engtype_VideoEncode" in name else None
            if not kind:
                continue
            per.setdefault(pid, {"3d": 0.0, "enc": 0.0})[kind] += v
            if kind == "3d":
                total3d += v
        return per, total3d


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pid", type=int, required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--every", type=float, default=2.0)
    ap.add_argument("--seconds", type=float, default=0)
    ap.add_argument("--stop-file", default=None)
    # A child that is part of the harness, not of the app (Spindle's QA run starts
    # its local RTMP listener as a child; for OBS the driver starts it): it and
    # its descendants are left out.
    ap.add_argument("--exclude", action="append", default=[])
    a = ap.parse_args()
    exclude = {x.lower() for x in a.exclude}
    ncpu = os.cpu_count() or 1
    gpu = Gpu()
    prev = {}
    t0 = time.perf_counter()
    last = t0
    with open(a.out, "w", encoding="utf-8") as f:
        while True:
            time.sleep(max(0.0, a.every - (time.perf_counter() - last)))
            now = time.perf_counter()
            dt = now - last
            last = now
            procs = tree(a.pid, exclude)
            if not procs:
                break
            per_gpu, total3d = gpu.sample()
            # t is procmon's own clock; wall (s since 1970) lets the comparison cut the
            # rows to the app's measured window, which starts on the app's clock.
            row = {"t": round(now - t0, 2), "wall": round(time.time(), 3), "processes": len(procs),
                   "cpuPercent": 0.0, "privateMB": 0.0, "wsMB": 0.0,
                   "handles": 0, "threads": 0, "gpu3d": 0.0, "gpuEncode": 0.0,
                   "gpu3dMachine": round(total3d, 2) if total3d is not None else None}
            cur = {}
            for pid, (_, threads, _name) in procs.items():
                s = proc_stats(pid)
                if not s:
                    continue
                cur[pid] = s["cpu100ns"]
                if pid in prev:
                    row["cpuPercent"] += (s["cpu100ns"] - prev[pid]) / 1e7 / dt / ncpu * 100.0
                row["privateMB"] += s["private"] / 1048576.0
                row["wsMB"] += s["ws"] / 1048576.0
                row["handles"] += s["handles"]
                row["threads"] += threads
                if pid == a.pid:
                    row["gdi"] = s["gdi"]
                    row["user"] = s["user"]
                    row["rootPrivateMB"] = round(s["private"] / 1048576.0, 2)
                g = per_gpu.get(pid)
                if g:
                    row["gpu3d"] += g["3d"]
                    row["gpuEncode"] += g["enc"]
            prev = cur
            for k in ("cpuPercent", "privateMB", "wsMB", "gpu3d", "gpuEncode"):
                row[k] = round(row[k], 2)
            f.write(json.dumps(row) + "\n")
            f.flush()
            if a.seconds and now - t0 >= a.seconds:
                break
            if a.stop_file and os.path.exists(a.stop_file):
                break
    return 0


if __name__ == "__main__":
    sys.exit(main())

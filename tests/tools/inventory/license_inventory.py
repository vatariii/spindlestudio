# SPDX-License-Identifier: GPL-2.0-or-later
"""Licence inventory check (Stage 4, F-16).

Maps every module the app's process tree loaded (s4-modules.json, written by the
QA step s4quiet) and every binary in the build output to a component, and checks
that each component has an entry in LICENSES/THIRD_PARTY.md.

  python -I tests/tools/inventory/license_inventory.py --modules <out>/s4-modules.json
      --rundir build/x64-dev/rundir/RelWithDebInfo --inventory LICENSES/THIRD_PARTY.md
      [--out inventory.json] [--markdown inventory.md]

Exit 0 when every loaded module and every shipped binary maps to a component
listed in the inventory; 1 otherwise. Windows' own files (<windows>/...) are not
shipped and are only counted.
"""
import argparse
import fnmatch
import json
import os
import sys

# (component, text that must appear in THIRD_PARTY.md, patterns on the path
# relative to the run folder, lower case, forward slashes)
COMPONENTS = [
    ("Spindle Studio", "Spindle Studio", ["bin/64bit/spindle-studio.exe"]),
    ("Tonearm", "Tonearm", ["spindle-plugins/*/tonearm.dll"]),
    ("Qt", "Qt 6", ["bin/64bit/qt6*.dll", "bin/64bit/platforms/*", "bin/64bit/styles/*",
                    "bin/64bit/imageformats/*", "bin/64bit/iconengines/*", "bin/64bit/tls/*",
                    "bin/64bit/networkinformation/*", "bin/64bit/generic/*"]),
    ("FFmpeg", "FFmpeg", ["bin/64bit/avcodec-*.dll", "bin/64bit/avdevice-*.dll", "bin/64bit/avfilter-*.dll",
                          "bin/64bit/avformat-*.dll", "bin/64bit/avutil-*.dll", "bin/64bit/swresample-*.dll",
                          "bin/64bit/swscale-*.dll"]),
    ("x264", "x264", ["bin/64bit/libx264-*.dll"]),
    ("libcurl", "libcurl", ["bin/64bit/libcurl.dll"]),
    ("librist", "librist", ["bin/64bit/librist.dll"]),
    ("SRT", "SRT", ["bin/64bit/srt.dll"]),
    ("zlib", "zlib", ["bin/64bit/zlib.dll"]),
    ("w32-pthreads", "w32-pthreads", ["bin/64bit/w32-pthreads.dll"]),
    ("libdatachannel", "libdatachannel", ["bin/64bit/datachannel.dll"]),
    ("LuaJIT", "LuaJIT", ["bin/64bit/lua51.dll"]),
    ("dxil.dll (Microsoft, bundled with CEF)", "`dxil.dll`",
     ["core/obs-browser/d3dcompiler_47.dll", "core/obs-browser/dxil.dll"]),
    ("Chromium Embedded Framework", "Chromium Embedded Framework",
     ["core/obs-browser/libcef.dll", "core/obs-browser/chrome_elf.dll", "core/obs-browser/libegl.dll",
      "core/obs-browser/libglesv2.dll", "core/obs-browser/dxcompiler.dll", "core/obs-browser/vk_swiftshader.dll",
      "core/obs-browser/vulkan-1.dll", "core/obs-browser/*.pak", "core/obs-browser/*.dat",
      "core/obs-browser/*.bin", "core/obs-browser/*.json", "core/obs-browser/locales/*"]),
    ("OBS Studio", "OBS Studio", ["bin/64bit/obs.dll", "bin/64bit/obs-frontend-api.dll", "bin/64bit/libobs-*.dll",
                                  "bin/64bit/obs-*.exe", "bin/64bit/obs-scripting.dll", "bin/64bit/obs64.exe",
                                  "core/*/*.dll", "core/*/*.exe", "core/*/*/*.dll", "core/*/*/*.exe"]),
]

BINARY_EXT = (".dll", ".exe")


def component_of(rel):
    r = rel.lower().replace("\\", "/")
    for name, _, patterns in COMPONENTS:
        if any(fnmatch.fnmatchcase(r, p) for p in patterns):
            return name
    return None


def shipped_binaries(rundir):
    out = []
    for top in ("bin", "core", "spindle-plugins"):
        base = os.path.join(rundir, top)
        for dirpath, _, files in os.walk(base):
            for f in files:
                if f.lower().endswith(BINARY_EXT):
                    rel = os.path.relpath(os.path.join(dirpath, f), rundir).replace("\\", "/")
                    out.append(rel)
    return sorted(out, key=str.lower)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--modules", required=True)
    ap.add_argument("--rundir", required=True)
    ap.add_argument("--inventory", required=True)
    ap.add_argument("--out")
    ap.add_argument("--markdown")
    a = ap.parse_args()

    with open(a.modules, encoding="utf-8-sig") as f:
        loaded = json.load(f)
    with open(a.inventory, encoding="utf-8") as f:
        inventory = f.read()

    comps = {name: {"inInventory": key in inventory, "loaded": set(), "shipped": set()}
             for name, key, _ in COMPONENTS}
    windows_count = {}
    unmapped_loaded = set()
    other_loaded = set()
    for proc, mods in loaded.items():
        windows_count[proc] = sum(1 for m in mods if m.startswith("<windows>/"))
        for m in mods:
            if m.startswith("<windows>/"):
                continue
            if m.startswith("<other>/"):
                other_loaded.add(m)
                continue
            c = component_of(m)
            if c:
                comps[c]["loaded"].add(m)
            else:
                unmapped_loaded.add(m)

    unmapped_shipped = []
    for rel in shipped_binaries(a.rundir):
        c = component_of(rel)
        if c:
            comps[c]["shipped"].add(rel)
        else:
            unmapped_shipped.append(rel)

    missing_rows = [n for n, c in comps.items() if not c["inInventory"] and (c["loaded"] or c["shipped"])]
    result = {
        "components": {n: {"inInventory": c["inInventory"], "loaded": sorted(c["loaded"], key=str.lower),
                           "shippedBinaries": len(c["shipped"])} for n, c in comps.items()},
        "windowsModulesByProcess": windows_count,
        "otherLoaded": sorted(other_loaded, key=str.lower),
        "unmappedLoaded": sorted(unmapped_loaded, key=str.lower),
        "unmappedShipped": unmapped_shipped,
        "missingInventoryRows": missing_rows,
    }
    result["ok"] = not (missing_rows or unmapped_loaded or unmapped_shipped)

    md = ["| Component | Loaded modules | Binaries in the build output | In THIRD_PARTY.md |",
          "|---|---:|---:|---|"]
    for n, c in comps.items():
        if c["loaded"] or c["shipped"]:
            md.append("| %s | %d | %d | %s |" % (n, len(c["loaded"]), len(c["shipped"]),
                                                  "yes" if c["inInventory"] else "**no**"))
    md.append("")
    md.append("Windows' own modules loaded (not shipped): " +
              ", ".join("%s %d" % (p, n) for p, n in sorted(windows_count.items())) + ".")
    if other_loaded:
        md.append("Loaded from outside the app and Windows (not shipped): " + ", ".join(sorted(other_loaded)) + ".")
    if unmapped_loaded:
        md.append("**Loaded but not mapped:** " + ", ".join(sorted(unmapped_loaded)) + ".")
    if unmapped_shipped:
        md.append("**In the build output but not mapped:** " + ", ".join(unmapped_shipped) + ".")
    if missing_rows:
        md.append("**No entry in THIRD_PARTY.md:** " + ", ".join(missing_rows) + ".")
    text = "\n".join(md) + "\n"

    if a.out:
        with open(a.out, "w", encoding="utf-8", newline="\n") as f:
            json.dump(result, f, indent=1)
    if a.markdown:
        with open(a.markdown, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    print(text)
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())

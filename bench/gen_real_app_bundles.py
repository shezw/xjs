#!/usr/bin/env python3
# XJS Engine
# bench/gen_real_app_bundles.py    2026-12-31
#  ______     __  __     ______     ______     __     __
# /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
# \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
#  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
#   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
# @link    : https://github.com/shezw/xjs
# @author  : shezw
# @email   : hello@shezw.com

"""Generate a build-directory C11 header from user-supplied external JS app bundles.

No business bundles or paths are stored in the XJS repository. Pass either:
  --apps-dir <dir>   (or set XJS_EXT_APPS_DIR=<dir>)
  --out <header.h>   (output path inside build/ or CMAKE_CURRENT_BINARY_DIR)

`<dir>` may contain either:
  1. `manifest.json`: `[{"name": "...", "bundle": "path/to/app.js",
                        "init_js": "optional/init.js", "driver_js": "optional/driver.js",
                        "timer_steps": 0}, ...]`
  2. One or more `<case>/app.js` subdirectories (with optional `init.js` and `driver.js`).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import sys
from pathlib import Path


def sanitize_ident(name: str, idx: int) -> str:
    clean = re.sub(r"[^A-Za-z0-9_]", "_", name)
    if not clean or clean[0].isdigit():
        clean = f"app_{idx}_{clean}"
    return f"k_ext_bundle_{idx}_{clean}"


def format_c_bytes(sym: str, raw: bytes) -> str:
    sha = hashlib.sha256(raw).hexdigest()[:16]
    lines = [
        f"/* {len(raw)} bytes, sha256={sha}... */",
        f"static const uint8_t {sym}[{len(raw) + 1}] = {{",
    ]
    for off in range(0, len(raw), 24):
        chunk = ", ".join(str(b) for b in raw[off : off + 24])
        lines.append(f"    {chunk},")
    lines.append("    0")
    lines.append("};\n")
    return "\n".join(lines)


def format_c_string_or_null(text: str | None) -> str:
    if not text:
        return "NULL"
    encoded = json.dumps(text)
    return encoded


def discover_cases(apps_dir: Path) -> list[dict]:
    manifest = apps_dir / "manifest.json"
    cases: list[dict] = []
    if manifest.is_file():
        entries = json.loads(manifest.read_text(encoding="utf-8"))
        for entry in entries:
            bpath = (apps_dir / entry["bundle"]).resolve()
            if not bpath.is_file():
                sys.exit(f"ERROR: Bundle file not found: {bpath}")
            init_js = None
            if entry.get("init_js"):
                ip = (apps_dir / entry["init_js"]).resolve()
                init_js = ip.read_text(encoding="utf-8")
            driver_js = None
            if entry.get("driver_js"):
                dp = (apps_dir / entry["driver_js"]).resolve()
                driver_js = dp.read_text(encoding="utf-8")
            cases.append(
                {
                    "name": entry["name"],
                    "bundle_bytes": bpath.read_bytes(),
                    "init_js": init_js,
                    "driver_js": driver_js,
                    "timer_steps": int(entry.get("timer_steps", 0)),
                }
            )
        return cases

    for app_js in sorted(apps_dir.glob("*/app.js")):
        cdir = app_js.parent
        init_p = cdir / "init.js"
        drv_p = cdir / "driver.js"
        cases.append(
            {
                "name": cdir.name,
                "bundle_bytes": app_js.read_bytes(),
                "init_js": init_p.read_text(encoding="utf-8") if init_p.is_file() else None,
                "driver_js": drv_p.read_text(encoding="utf-8") if drv_p.is_file() else None,
                "timer_steps": 0,
            }
        )
    return cases


def main() -> int:
    ap = argparse.ArgumentParser(description="Generate C11 header for opt-in external JS app bundles.")
    ap.add_argument("--apps-dir", default=os.environ.get("XJS_EXT_APPS_DIR", ""), help="External apps directory")
    ap.add_argument("--out", required=True, help="Output header path inside build directory")
    args = ap.parse_args()

    if not args.apps_dir:
        sys.stderr.write(
            "ERROR: External app benchmark is opt-in and requires XJS_EXT_APPS_DIR=<dir> "
            "(or --apps-dir <dir>) containing manifest.json or <case>/app.js.\n"
        )
        return 2

    apps_dir = Path(args.apps_dir).resolve()
    if not apps_dir.is_dir():
        sys.stderr.write(f"ERROR: XJS_EXT_APPS_DIR does not exist or is not a directory: {apps_dir}\n")
        return 2

    cases = discover_cases(apps_dir)
    if not cases:
        sys.stderr.write(f"ERROR: No manifest.json or */app.js bundles found under {apps_dir}\n")
        return 2

    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)

    out = [
        "/* Auto-generated in build directory by bench/gen_real_app_bundles.py. Do not commit. */",
        "#ifndef XJS_EXT_APP_BUNDLES_GEN_H",
        "#define XJS_EXT_APP_BUNDLES_GEN_H",
        "",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "",
    ]

    entries_c = []
    for idx, c in enumerate(cases):
        sym = sanitize_ident(c["name"], idx)
        out.append(format_c_bytes(sym, c["bundle_bytes"]))
        entries_c.append(
            "    {\n"
            f"        {json.dumps(c['name'])},\n"
            f"        {format_c_string_or_null(c['init_js'])},\n"
            f"        {sym},\n"
            f"        {len(c['bundle_bytes'])}u,\n"
            f"        {format_c_string_or_null(c['driver_js'])},\n"
            f"        {c['timer_steps']},\n"
            "    },"
        )

    out.append(f"static const RaExtAppCase k_ext_app_cases[{len(cases)}] = {{")
    out.extend(entries_c)
    out.append("};")
    out.append(f"static const size_t k_ext_app_case_count = {len(cases)}u;\n")
    out.append("#endif /* XJS_EXT_APP_BUNDLES_GEN_H */\n")

    out_path.write_text("\n".join(out), encoding="utf-8")
    print(f"Generated {out_path} ({len(cases)} external app bundles, {out_path.stat().st_size} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

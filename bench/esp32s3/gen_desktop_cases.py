#!/usr/bin/env python3
# XJS Engine
# bench/esp32s3/gen_desktop_cases.py    2026-12-30
# @link    : https://github.com/shezw/xjs
# @author  : shezw
# @email   : hello@shezw.com

"""Embed bench/cases/*.js into a C header for PSRAM-enabled ESP32-S3 desktop-scale runs."""

import glob
import os
import sys


def c_escape(text: str) -> str:
    out = []
    for line in text.splitlines(keepends=True):
        escaped = (
            line.replace("\\", "\\\\")
            .replace('"', '\\"')
            .replace("\r", "")
            .replace("\n", "\\n")
        )
        out.append(f'    "{escaped}"')
    return "\n".join(out) if out else '    ""'


def main() -> int:
    if len(sys.argv) != 3:
        sys.stderr.write("Usage: gen_desktop_cases.py <cases_dir> <out_header>\n")
        return 1
    cases_dir, out_path = sys.argv[1], sys.argv[2]
    paths = sorted(glob.glob(os.path.join(cases_dir, "*.js")))
    if not paths:
        sys.stderr.write(f"No .js files found in {cases_dir}\n")
        return 1

    expected_map = {
        "01_tight_loop": "35000000",
        "02_fib32": "2178309",
        "03_obj_ic_prop": "2000000",
        "04_sieve200k": "17984",
        "05_physics_f64": "-4819910",
        "06_aster_vdom": "40000",
        "07_aster_json": "3302120",
        "08_aster_numeric": "30670355",
        "09_closures_hof": "5166743181",
        "10_class_dom_tree": "215205600",
        "11_try_catch_error": "560000",
        "12_typed_array_dsp": "9107520",
        "13_array_str_hof": "881245",
        "14_async_promise": "1,2,3,4,5,7,6|5569",
        "15_modern_es_collections": "aster:9090/n=5|9105|7|20|4000|41983632|1022|130557|64|2016|383",
    }

    lines = [
        "/* Auto-generated from bench/cases by gen_desktop_cases.py. Do not edit manually. */",
        "#ifndef XJS_ESP32S3_DESKTOP_CASES_GEN_H",
        "#define XJS_ESP32S3_DESKTOP_CASES_GEN_H",
        "",
        "static const JsScriptCase k_desktop_cases[] = {",
    ]
    for p in paths:
        stem = os.path.splitext(os.path.basename(p))[0]
        with open(p, "r", encoding="utf-8") as fp:
            src = fp.read()
        exp = expected_map.get(stem, "")
        lines.append(f'  {{"{stem}", "{exp}",')
        lines.append(c_escape(src))
        lines.append("  },")
    lines.append("};")
    lines.append("")
    lines.append("#endif /* XJS_ESP32S3_DESKTOP_CASES_GEN_H */")
    lines.append("")

    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    content = "\n".join(lines)
    if os.path.exists(out_path):
        with open(out_path, "r", encoding="utf-8") as fp:
            if fp.read() == content:
                return 0
    with open(out_path, "w", encoding="utf-8") as fp:
        fp.write(content)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

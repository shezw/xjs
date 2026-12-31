#!/usr/bin/env python3
# XJS Engine
# bench/build_frame_probe.py    2026-12-30
#  ______     __  __     ______     ______     __     __
# /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
# \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
#  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
#   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
# @link    : https://github.com/shezw/xjs
# @author  : shezw
# @email   : hello@shezw.com

"""Relink a separate Linux Aster viewer with timing hooks. Requires GNU ld."""
import argparse
from pathlib import Path
import re
import shlex
import subprocess
import tempfile


def find(text, pattern):
    match = re.search(pattern, text, re.M)
    if not match:
        raise SystemExit(f"Missing CMake entry {pattern}")
    return match[1]


def inject(text, statement, replacement):
    if text.count(statement) != 1:
        raise SystemExit(f"Check the Aster viewer integration point {statement!r}")
    return text.replace(statement, replacement)


def viewer(path):
    source = path.read_text()
    phases = (
        "status=aster_pump_for(dialogs.page->owner,256,batch,&delay);",
        "status=aster_view_render_changes(view,target,host.exposed,&region);",
        "wait_briefly(headless,delay);",
    )
    for index, line in enumerate(phases, 1):
        source = inject(source, line,
                        f"{{ xjs_probe_phase({index}); {line} xjs_probe_phase(-{index}); }}")
    first = "if(!first_frame_ns)first_frame_ns=presented_now>=started?presented_now-started:0;"
    source = inject(source, first, first + "\n            xjs_probe_paint(region.width!=0);")
    return "extern void xjs_probe_phase(int), xjs_probe_paint(int);\n" + source


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, help="Aster Unix Makefiles tree with a built aster_view_demo")
    parser.add_argument("output", type=Path, help="new headless viewer path")
    parser.add_argument("--libxjs", type=Path, help="optional alternate target archive with the same C ABI")
    args = parser.parse_args()
    out = args.output.absolute()
    if out.exists() or out.is_symlink():
        parser.error("use a new output path to keep the original viewer intact")
    build = args.build.resolve()
    cache = (build / "CMakeCache.txt").read_text()
    root = Path(find(cache, r"^CMAKE_HOME_DIRECTORY:INTERNAL=(.+)$"))
    runtime = build / "runtime"
    targets = runtime / "CMakeFiles"
    link = shlex.split((targets / "aster_view_demo.dir/link.txt").read_text())
    toolchain = [a for a in link if a.startswith(("--target=", "--gcc-toolchain=", "--sysroot="))]
    if args.libxjs:
        if find(cache, r"^ASTER_JS_ENGINE:\w+=(.+)$") != "XJS":
            parser.error("--libxjs requires an XJS viewer")
        archive = find(cache, r"^ASTER_XJS_TARGET_LIB:\w+=(.+)$")
        link[link.index(archive)] = str(args.libxjs.resolve(strict=True))

    def compile_source(target, path, text, obj):
        flags = (targets / f"aster_{target}.dir/flags.make").read_text()
        compiler = find(flags, r"^# compile C with (.+)$")
        command = [compiler, *toolchain]
        for group in ("DEFINES", "INCLUDES", "FLAGS"):
            command.extend(shlex.split(find(flags, rf"^C_{group} = (.*)$")))
        command.extend(["-iquote", path.parent, "-x", "c", "-c", "-", "-o", obj])
        subprocess.run(command, cwd=runtime, input=text, text=True, check=True)

    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out.parent) as scratch:
        view, probe = (Path(scratch) / s for s in ("viewer.o", "probe.o"))
        host = root / "host/view_demo.c"
        source = Path(__file__).resolve().with_name("aster_frame.c")
        compile_source("view_demo", host, viewer(host), view)
        compile_source("quickjs", source, source.read_text(), probe)
        index, = [i for i, arg in enumerate(link) if arg.endswith("/view_demo.c.o")]
        link[index:index + 1] = [view, probe]
        link[link.index("-o") + 1] = out
        for name in ("Call", "Eval", "EvalFunction", "ExecutePendingJob", "RunGC"):
            link.append("-Wl,--wrap=JS_" + name)
        subprocess.run(link, cwd=runtime, check=True)


if __name__ == "__main__":
    main()

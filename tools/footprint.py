#!/usr/bin/env python3
"""Measure the library's memory footprint.

Usage: footprint.py <pio build dir> <output prefix>

Writes <output prefix>.json and <output prefix>.md. Each board's flash comes
from its mecp.cpp object, as its framework compiled it. Each MECP_CONVENTIONS
level is measured on Cortex-M4 with the RP2040 toolchain's GCC, because
worst-case stack comes from GCC's call graph (-fcallgraph-info, GCC 10 or
later), without exceptions or RTTI, which the library doesn't use.
"""

import configparser
import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
ENTRY_POINTS = ["decode", "encode"]
ENTRY_POINT = re.compile(r"mecp::(?:Builder::|Message::)?(\w+)\(")
LEVELS = ["MECP_CODES_ONLY", "MECP_THROUGH_APP_DESIGNATOR", "MECP_THROUGH_GPS", "MECP_THROUGH_TIMESTAMP",
          "MECP_THROUGH_LANGUAGE", "MECP_THROUGH_CALLSIGN", "MECP_THROUGH_REFERENCE", "MECP_THROUGH_PAX",
          "MECP_ALL_CONVENTIONS"]
CORTEX_M4 = ["-mcpu=cortex-m4", "-mthumb", "-Os", "-fno-exceptions", "-fno-rtti"]
CI_NODE = re.compile(r'node: \{ title: "([^"]+)" label: "[^"]*\\n[^"]*\\n(\d+) bytes')
CI_EDGE = re.compile(r'edge: \{ sourcename: "([^"]+)" targetname: "([^"]+)"')
ARM_CALLS = {"R_ARM_CALL", "R_ARM_JUMP24", "R_ARM_THM_CALL", "R_ARM_THM_JUMP24"}


def run(*command, cwd=None):
    return subprocess.run(command, check=True, capture_output=True, text=True, cwd=cwd).stdout


def library_version():
    return json.loads((ROOT / "library.json").read_text(encoding="utf-8"))["version"]


def commit():
    if "GITHUB_SHA" in os.environ:
        return os.environ["GITHUB_SHA"][:12]
    try:
        return run("git", "rev-parse", "--short=12", "HEAD", cwd=ROOT).strip()
    except subprocess.CalledProcessError:
        return "none"


def environments():
    config = configparser.ConfigParser()
    config.read(ROOT / "test" / "platformio.ini")
    return [section[len("env:"):] for section in config.sections() if section.startswith("env:")]


def board_sizes(build_dir):
    sizes = {}
    for environment in environments():
        objects = list((build_dir / ".pio" / "build" / environment).glob("**/mecp.cpp.o"))
        if len(objects) != 1:
            sys.exit(f"{environment}: expected one mecp.cpp.o, found {len(objects)}")
        text, data = (int(field) for field in run("size", str(objects[0])).splitlines()[1].split()[:2])
        sizes[environment] = {"flash": text + data}
    return sizes


def address_taken(object_path):
    """Functions referenced other than by a call: the targets of function pointers."""
    relocations = run("readelf", "-rW", str(object_path)).splitlines()
    return {fields[4] for fields in (line.split() for line in relocations)
            if len(fields) > 4 and fields[2].startswith("R_ARM_") and fields[2] not in ARM_CALLS}


def deepest_stack(call_graph, pointer_targets):
    """GCC's call graph shows a call through a pointer as __indirect_call, so
    that call counts as any function whose address is taken. The library has
    no recursion, so a chain that would visit a function twice is left out:
    it can't happen, and the longest remaining chain is still an upper bound."""
    frames = {name: int(size) for name, size in CI_NODE.findall(call_graph)}
    callees = {}
    for caller, callee in CI_EDGE.findall(call_graph):
        callees.setdefault(caller, []).append(callee)
    indirect = [name for name in frames if name.rpartition(":")[2] in pointer_targets]

    def depth(function, chain=frozenset()):
        targets = [callee for callee in callees.get(function, []) if callee in frames]
        if "__indirect_call" in callees.get(function, []):
            targets += indirect
        chain = chain | {function}
        return frames[function] + max((depth(target, chain) for target in targets if target not in chain),
                                      default=0)

    linked_names = {}
    for name, readable in zip(frames, run("c++filt", *frames).splitlines()):
        found = ENTRY_POINT.match(readable)
        if found and found.group(1) in ENTRY_POINTS:
            linked_names[found.group(1)] = name
    return {function: depth(linked_names[function]) for function in ENTRY_POINTS if function in linked_names}


def core_sizes(compiler, flags):
    with tempfile.TemporaryDirectory() as scratch:
        directory = pathlib.Path(scratch)
        run(compiler, "-std=gnu++11", *flags, "-ffunction-sections", "-fcallgraph-info=su",
            f"-I{ROOT / 'src'}", "-c", str(ROOT / "src" / "mecp.cpp"), "-o", str(directory / "mecp.o"),
            "-dumpdir", f"{directory}/")
        stack = deepest_stack(next(directory.glob("*.ci")).read_text(encoding="utf-8"),
                              address_taken(directory / "mecp.o"))
        sizes = run("size", str(directory / "mecp.o")).splitlines()[1].split()
        text, data = int(sizes[0]), int(sizes[1])
        probe = directory / "probe.cpp"
        probe.write_text('#include "mecp.h"\nextern const char message_size[sizeof(mecp::Message)] = {};\n',
                         encoding="utf-8")
        run(compiler, "-std=gnu++11", *flags, f"-I{ROOT / 'src'}", "-c", str(probe), "-o",
            str(directory / "probe.o"))
        symbols = run("nm", "-S", "--defined-only", str(directory / "probe.o")).splitlines()
        message_size = next(int(line.split()[1], 16) for line in symbols
                            if line.endswith(" message_size"))
    return {"flash": text + data, "stack": stack, "message_size": message_size}


def level_sizes(compiler):
    """Each MECP_CONVENTIONS level on Cortex-M4, with and without the encoder."""
    levels = {}
    for name in LEVELS:
        with_encoder = core_sizes(compiler, CORTEX_M4 + [f"-DMECP_CONVENTIONS={name}"])
        without = core_sizes(compiler, CORTEX_M4 + [f"-DMECP_CONVENTIONS={name}", "-DMECP_ENCODER=0"])
        levels[name] = {"flash": with_encoder["flash"], "decoder_flash": without["flash"],
                        "stack": with_encoder["stack"], "message_size": with_encoder["message_size"]}
    return levels


def arm_gcc():
    info = json.loads(run("pio", "system", "info", "--json-output"))
    return str(pathlib.Path(info["core_dir"]["value"]) / "packages" / "toolchain-rp2040-earlephilhower" /
               "bin" / "arm-none-eabi-g++")


def markdown(report):
    lines = [f"## Memory footprint: mecp {report['version']}, commit {report['commit']}", "",
             "Flash is the object's text and data, as each board's framework compiles the library.", "",
             "| Board | Flash (bytes) |", "|---|---:|"]
    for environment, size in report["boards"].items():
        lines.append(f"| {environment} | {size['flash']} |")
    lines += ["", f"Each `MECP_CONVENTIONS` level on Cortex-M4 ({report['levels_compiler']} "
              f"{' '.join(CORTEX_M4)}). `MECP_ENCODER=0` leaves out the encoder.", "",
              "| `MECP_CONVENTIONS` | Flash | Flash, `MECP_ENCODER=0` | `decode` stack | "
              "`encode` stack | `sizeof(mecp::Message)` |", "|---|---:|---:|---:|---:|---:|"]
    for name, size in report["levels"].items():
        lines.append(f"| `{name}` | {size['flash']} | {size['decoder_flash']} | "
                     f"{size['stack']['decode']} | "
                     f"{size['stack']['encode']} | {size['message_size']} |")
    return "\n".join(lines) + "\n"


def main():
    build_dir, output = (pathlib.Path(argument) for argument in sys.argv[1:])
    arm = arm_gcc()
    report = {
        "version": library_version(),
        "commit": commit(),
        "boards": board_sizes(build_dir),
        "levels_compiler": f"GCC {run(arm, '-dumpfullversion').strip()}",
        "levels": level_sizes(arm),
    }
    output.with_suffix(".json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    output.with_suffix(".md").write_text(markdown(report), encoding="utf-8")


if __name__ == "__main__":
    main()

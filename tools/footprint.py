#!/usr/bin/env python3
"""Measure the library's memory footprint.

Usage: footprint.py <pio build dir> <output file>

Writes a Markdown report. Each board's flash comes from its mecp.cpp object,
as its framework compiled it. Each MECP_CONVENTIONS level is compiled with the
command PlatformIO compiled mecp.cpp with for rp2040, plus the level's macros.
Worst-case stack comes from GCC's call graph (-fcallgraph-info), which needs
GCC 10 or later, so the board must have one.
"""

import configparser
import json
import os
import pathlib
import re
import shlex
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
ENTRY_POINTS = ["decode", "encode"]
ENTRY_POINT = re.compile(r"mecp::\w+::(?:Builder::|Message::)?(\w+)\(")
LEVELS = ["MECP_CODES_ONLY", "MECP_THROUGH_APP_DESIGNATOR", "MECP_THROUGH_GPS", "MECP_THROUGH_TIMESTAMP",
          "MECP_THROUGH_LANGUAGE", "MECP_THROUGH_CALLSIGN", "MECP_THROUGH_REFERENCE", "MECP_THROUGH_PAX",
          "MECP_ALL_CONVENTIONS"]
LEVELS_ENVIRONMENT = "rp2040"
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
    return {section[len("env:"):]: config[section]["board"] for section in config.sections()
            if section.startswith("env:")}


def board_flash(board):
    """PlatformIO's upload.maximum_size: the flash left for the program, less any
    bootloader or SoftDevice."""
    boards = json.loads(run("pio", "boards", "--json-output", board))
    return next(entry["rom"] for entry in boards if entry["id"] == board)


def board_sizes(build_dir):
    sizes = {}
    for environment, board in environments().items():
        objects = list((build_dir / ".pio" / "build" / environment).glob("**/mecp.cpp.o"))
        if len(objects) != 1:
            sys.exit(f"{environment}: expected one mecp.cpp.o, found {len(objects)}")
        text, data = (int(field) for field in run("size", str(objects[0])).splitlines()[1].split()[:2])
        sizes[environment] = {"flash": text + data, "board_flash": board_flash(board)}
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


def compile_command(build_dir):
    """PlatformIO's command for mecp.cpp in LEVELS_ENVIRONMENT, without its
    output and source file, and the directory it runs in."""
    run("pio", "run", "-d", str(build_dir), "-e", LEVELS_ENVIRONMENT, "-t", "compiledb")
    entries = json.loads((build_dir / "compile_commands.json").read_text(encoding="utf-8"))
    entry = next(entry for entry in entries if pathlib.Path(entry["file"]).name == "mecp.cpp")
    arguments = shlex.split(entry["command"])
    output = arguments.index("-o")
    del arguments[output:output + 2]
    arguments.remove(entry["file"])
    return arguments, entry["directory"], entry["file"]


def level_size(command, defines):
    arguments, working_directory, source = command
    with tempfile.TemporaryDirectory() as scratch:
        directory = pathlib.Path(scratch)
        run(*arguments, *defines, "-fcallgraph-info=su", "-dumpdir", f"{directory}/", "-o",
            str(directory / "mecp.o"), source, cwd=working_directory)
        stack = deepest_stack(next(directory.glob("*.ci")).read_text(encoding="utf-8"),
                              address_taken(directory / "mecp.o"))
        sizes = run("size", str(directory / "mecp.o")).splitlines()[1].split()
        text, data = int(sizes[0]), int(sizes[1])
        probe = directory / "probe.cpp"
        probe.write_text('#include <mecp.h>\nextern const char message_size[sizeof(mecp::Message)] = {};\n',
                         encoding="utf-8")
        run(*arguments, *defines, "-o", str(directory / "probe.o"), str(probe), cwd=working_directory)
        symbols = run("nm", "-S", "--defined-only", str(directory / "probe.o")).splitlines()
        message_size = next(int(line.split()[1], 16) for line in symbols
                            if line.endswith(" message_size"))
    return {"flash": text + data, "stack": stack, "message_size": message_size}


def level_sizes(command):
    """Each MECP_CONVENTIONS level, with and without the encoder."""
    levels = {}
    for name in LEVELS:
        with_encoder = level_size(command, [f"-DMECP_CONVENTIONS={name}"])
        without = level_size(command, [f"-DMECP_CONVENTIONS={name}", "-DMECP_ENCODER=0"])
        levels[name] = {"flash": with_encoder["flash"], "decoder_flash": without["flash"],
                        "stack": with_encoder["stack"], "message_size": with_encoder["message_size"]}
    return levels


def markdown(report):
    lines = [f"## Memory footprint: mecp {report['version']}, commit {report['commit']}", "",
             "Flash is the object's text and data, as each board's framework compiles the library. "
             "Each % is of the board's flash for the program, as PlatformIO's board definition gives it.", "",
             "| Board | Flash (bytes) | % |", "|---|---:|---:|"]
    for environment, size in report["boards"].items():
        lines.append(f"| {environment} | {size['flash']} | {size['flash'] / size['board_flash']:.1%} |")
    lines += ["", f"Each `MECP_CONVENTIONS` level as {LEVELS_ENVIRONMENT} compiles the library, with "
              f"{report['levels_compiler']}. `MECP_ENCODER=0` leaves out the encoder. Each % is of "
              "`MECP_ALL_CONVENTIONS` with the encoder.", "",
              "| `MECP_CONVENTIONS` | Flash | % | Flash, `MECP_ENCODER=0` | % | `decode` stack | % | "
              "`encode` stack | % | `sizeof(mecp::Message)` | % |",
              "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|"]
    full = report["levels"]["MECP_ALL_CONVENTIONS"]

    def cells(value, reference):
        return f"{value} | {value / reference:.0%}"

    for name, size in report["levels"].items():
        lines.append(f"| `{name}` | {cells(size['flash'], full['flash'])} | "
                     f"{cells(size['decoder_flash'], full['flash'])} | "
                     f"{cells(size['stack']['decode'], full['stack']['decode'])} | "
                     f"{cells(size['stack']['encode'], full['stack']['encode'])} | "
                     f"{cells(size['message_size'], full['message_size'])} |")
    return "\n".join(lines) + "\n"


def main():
    build_dir, output = (pathlib.Path(argument) for argument in sys.argv[1:])
    command = compile_command(build_dir)
    report = {
        "version": library_version(),
        "commit": commit(),
        "boards": board_sizes(build_dir),
        "levels_compiler": f"GCC {run(command[0][0], '-dumpfullversion').strip()}",
        "levels": level_sizes(command),
    }
    output.write_text(markdown(report), encoding="utf-8")


if __name__ == "__main__":
    main()

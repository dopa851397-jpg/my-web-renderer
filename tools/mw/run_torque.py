#!/usr/bin/env python3
"""MW wrapper around the torque generator (Task 5).

GN's run_torque action (v8/BUILD.gn:2768) relies on ninja to pre-create every
declared output directory before the action runs. torque itself writes with
plain ofstream and silently drops files whose directories do not exist
(ReplaceFileContentsIfDifferent, v8/src/torque/utils.cc:329), so this wrapper
reproduces the ninja behaviour: it creates the output directory tree for all
per-file outputs, then execs the torque binary with the GN argument shape:

    torque -o <out> -v8-root <v8-root> -layout-json <layouts.json>
           -use-cpp-layouts <...torque_files>

The .tq file list is tools/mw/torque_files.txt - verbatim the GN torque_files
list from v8/BUILD.gn (250 entries: 248 src/ + third_party/v8/builtins/
array-sort.tq + test/torque/test-torque.tq). Paths are resolved by torque
against -v8-root, exactly like GN passes them.

Usage:
  run_torque.py --torque <binary> --out <dir> --v8-root <root>
                --layout-json <path> [--files <list>]

Exit code is the torque exit code (torque aborts on the first Torque Error).
"""

import argparse
import os
import subprocess
import sys


def main() -> int:
  p = argparse.ArgumentParser()
  p.add_argument("--torque", required=True,
                 help="path to the torque executable (MW target output)")
  p.add_argument("--out", required=True, help="output directory")
  p.add_argument("--v8-root", required=True,
                 help="V8 source root that .tq paths resolve against")
  p.add_argument("--layout-json", required=True,
                 help="metagen layouts.json (passed with -use-cpp-layouts)")
  p.add_argument("--files",
                 default=os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                      "torque_files.txt"),
                 help="newline-separated .tq list (default: torque_files.txt)")
  args = p.parse_args()

  with open(args.files) as f:
    tq_files = [line.strip() for line in f if line.strip()]
  if not tq_files:
    print(f"error: {args.files} lists no .tq files", file=sys.stderr)
    return 2

  # Ninja-equivalent: create every output directory torque will write into.
  # The 15 aggregate outputs go directly in --out; the 3 per-file outputs of
  # each .tq go in <out>/<dirname of the .tq path>.
  os.makedirs(args.out, exist_ok=True)
  for tq in tq_files:
    d = os.path.join(args.out, os.path.dirname(tq))
    if d and d != args.out:
      os.makedirs(d, exist_ok=True)

  cmd = ([args.torque, "-o", args.out, "-v8-root", args.v8_root,
          "-layout-json", args.layout_json, "-use-cpp-layouts"] + tq_files)
  proc = subprocess.run(cmd)
  return proc.returncode


if __name__ == "__main__":
  sys.exit(main())

#!/usr/bin/env python3
# Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
# Use of this source code is governed by a BSD-style license that can be
# found in the LICENSE file.
"""webidl_pipeline.py — end-to-end WebIDL codegen pipeline driver for UDF.

Drives the restored upstream Blink codegen tools (unmodified semantics)
through the four canonical stages, mirroring the invocations defined by
upstream //third_party/blink/renderer/bindings/BUILD.gn at the pinned
Chromium commit (see docs/provenance/):

  collect   Parse the static IDL lists (tools/codegen/idl_lists/*.txt,
            derived from upstream idl_in_{core,modules}.gni) into per-target
            AstGroup pickles via collect_idl_files.py — 4 targets exactly as
            upstream: core, core_for_testing (--for_testing), modules,
            modules_for_testing.
  database  Compile the 4 AstGroups + runtime_enabled_features.json5 into
            web_idl_database.pickle (build_web_idl_database.py).
  generate  Generate C++ V8 bindings for the 11 upstream task classes into
            <gen>/third_party/blink/renderer/bindings/{core,modules}/v8/
            (generate_bindings.py).
  validate  Validate the database against
            third_party/blink/renderer/bindings/idl_syntax_known_issues.txt
            (validate_web_idl.py).

Layout convention (matches upstream GN):
  root_src_dir = repository root  ("//")
  root_gen_dir = <root>/gen       ("out/Default/gen" equivalent)
  bindings_gen_dir = <root_gen_dir>/third_party/blink/renderer/bindings

Intermediates live under <gen> (git-ignored). MW will eventually own
scheduling, caching and fingerprints; the generator invocations and their
arguments stay exactly as upstream defines them.

Usage:
  python3 tools/codegen/webidl_pipeline.py [--stage all|collect|database|generate|validate]
                                           [--root <repo-root>] [--gen-dir <dir>]
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
import time

SCRIPTS_DIR = "third_party/blink/renderer/bindings/scripts"

# The 11 generator task classes of generate_bindings.py (upstream dispatch
# table == the 11 generate_bindings("generate_bindings_<task>") actions).
GENERATOR_TASKS = [
    "async_iterator",
    "callback_function",
    "callback_interface",
    "dictionary",
    "enumeration",
    "interface",
    "namespace",
    "observable_array",
    "sync_iterator",
    "typedef",
    "union",
]

# (component, for_testing) -> static IDL list file (repo-relative).
IDL_LISTS = {
    ("core", False): "tools/codegen/idl_lists/core.txt",
    ("core", True): "tools/codegen/idl_lists/core_for_testing.txt",
    ("modules", False): "tools/codegen/idl_lists/modules.txt",
    ("modules", True): "tools/codegen/idl_lists/modules_for_testing.txt",
}

# Upstream //third_party/blink/renderer/core:generated_testing_idls_* targets:
# two of the core_for_testing IDL inputs are themselves generated from json5
# by these makers (see core/BUILD.gn at the pinned commit). They feed
# collect_idl_files for core_for_testing.
TEST_IDL_MAKERS = [
    ("third_party/blink/renderer/build/scripts/make_internal_settings.py",
     "third_party/blink/renderer/core/frame/settings.json5"),
    ("third_party/blink/renderer/build/scripts/make_internal_runtime_flags.py",
     "third_party/blink/renderer/platform/runtime_enabled_features.json5"),
]
GENERATED_TEST_IDLS = [
    "gen/third_party/blink/renderer/core/testing/internal_runtime_flags.idl",
    "gen/third_party/blink/renderer/core/testing/internal_settings_generated.idl",
]


def run_stage(script: str, args: list[str], env: dict, cwd: str) -> int:
    cmd = [sys.executable, os.path.join(cwd, script), *args]
    t0 = time.time()
    brief = " ".join(a if len(a) <= 80 else a[:77] + "..." for a in args[:3])
    print(f"[codegen] {os.path.basename(script)} {brief} ...",
          file=sys.stderr, flush=True)
    proc = subprocess.run(cmd, cwd=cwd, env=env)
    dt = time.time() - t0
    status = "OK" if proc.returncode == 0 else f"FAILED(rc={proc.returncode})"
    print(f"[codegen] -> {status} in {dt:.1f}s", file=sys.stderr, flush=True)
    return proc.returncode


def build_env(root: str) -> dict:
    """PYTHONPATH mirroring what GN's py_library deps provide upstream.

    Required because third_party/blink is a symlink in this tree: the
    generators' internal _setup_sys_path() walks up a fixed number of levels
    from __file__, which Python resolves to the real path (blink/...), making
    the computed root wrong. Explicit PYTHONPATH entries make every import
    resolve correctly regardless (the internal bogus inserts are harmless).
    """
    env = dict(os.environ)
    p = lambda *parts: os.path.join(root, *parts)
    extra = [
        p("third_party", "blink", "renderer", "bindings", "scripts"),
        p("third_party", "blink", "renderer", "build", "scripts"),
        p("third_party", "mako", "mako"),
        p("third_party", "pyjson5", "src"),
        p("third_party", "markupsafe"),
        p("third_party", "jinja2"),
        p("third_party"),  # ply
        p("tools"),        # idl_parser
    ]
    env["PYTHONPATH"] = os.pathsep.join(extra) + (
        os.pathsep + env["PYTHONPATH"] if env.get("PYTHONPATH") else "")
    env["PYTHONIOENCODING"] = "utf-8"
    return env


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--stage", default="all",
                    choices=["all", "collect", "database", "generate", "validate"])
    ap.add_argument("--root", default=os.getcwd(), help="repository root")
    ap.add_argument("--gen-dir", default=None,
                    help="generated output root (default: <root>/gen)")
    args = ap.parse_args()

    root = os.path.abspath(args.root)
    gen_dir = os.path.abspath(args.gen_dir or os.path.join(root, "gen"))
    # bindings_gen_dir — upstream: get_path_info(".", "gen_dir") of
    # //third_party/blink/renderer/bindings == <root_gen_dir>/<src rel path>.
    bindings_gen = os.path.join(gen_dir, "third_party", "blink", "renderer",
                                "bindings")
    os.makedirs(bindings_gen, exist_ok=True)
    env = build_env(root)

    def rel(p: str) -> str:
        return os.path.relpath(p, root).replace(os.sep, "/")

    db_path = os.path.join(bindings_gen, "web_idl_database.pickle")
    pickles = {}
    for (comp, for_testing), list_file in IDL_LISTS.items():
        name = f"web_idl_in_{comp}{'_for_testing' if for_testing else ''}.pickle"
        pickles[(comp, for_testing)] = os.path.join(bindings_gen, name)
        # Sanity: every listed IDL must exist.
        missing = [ln.strip() for ln in open(os.path.join(root, list_file),
                                             encoding="utf-8")
                   if ln.strip() and not os.path.exists(os.path.join(root, ln.strip()))]
        if missing:
            print(f"[codegen] ERROR: {len(missing)} IDL files missing, "
                  f"e.g. {missing[:3]}", file=sys.stderr)
            return 2

    rc = 0
    if args.stage in ("all", "collect"):
        # Step 0: generate the two testing IDLs (upstream generated_testing_idls_*).
        test_idl_outdir = os.path.join(gen_dir, "third_party", "blink",
                                       "renderer", "core", "testing")
        for maker, json5_src in TEST_IDL_MAKERS:
            rc |= run_stage(maker, [json5_src, "--output_dir",
                                    rel(test_idl_outdir)], env, root)
            if rc:
                return rc
        for g in GENERATED_TEST_IDLS:
            if not os.path.exists(os.path.join(root, g)):
                print(f"[codegen] ERROR: expected generated IDL missing: {g}",
                      file=sys.stderr)
                return 2
        for (comp, for_testing), list_file in IDL_LISTS.items():
            idl_list = list_file
            if for_testing and comp == "core":
                # Append generated testing IDLs to the static list (upstream
                # adds them as extra action inputs to web_idl_in_core_for_testing
                # only — modules_for_testing has no generated inputs).
                merged = os.path.join(bindings_gen,
                                      f"{comp}_for_testing_idl_list.txt")
                with open(os.path.join(root, list_file), encoding="utf-8") as src:
                    entries = [ln.strip() for ln in src if ln.strip()]
                entries += [g for g in GENERATED_TEST_IDLS]
                with open(merged, "w", encoding="utf-8", newline="\n") as dst:
                    dst.write("\n".join(entries) + "\n")
                idl_list = rel(merged)
            cmd_args = [
                "--idl_list_file", idl_list,
                "--component", comp,
                "--output", rel(pickles[(comp, for_testing)]),
            ]
            if for_testing:
                cmd_args.append("--for_testing")
            rc |= run_stage(os.path.join(SCRIPTS_DIR, "collect_idl_files.py"),
                            cmd_args, env, root)
            if rc:
                return rc

    if args.stage in ("all", "database"):
        # Upstream: --output <db> --runtime_enabled_features <json5> -- <pickles>
        rc = run_stage(
            os.path.join(SCRIPTS_DIR, "build_web_idl_database.py"),
            ["--output", rel(db_path),
             "--runtime_enabled_features",
             "third_party/blink/renderer/platform/runtime_enabled_features.json5",
             "--"] + [rel(pickles[k]) for k in IDL_LISTS],
            env, root)
        if rc:
            return rc

    if args.stage in ("all", "generate"):
        rc = run_stage(
            os.path.join(SCRIPTS_DIR, "generate_bindings.py"),
            ["--web_idl_database", rel(db_path),
             "--root_src_dir", root,
             "--root_gen_dir", gen_dir,
             "--output_reldir",
             "core=third_party/blink/renderer/bindings/core/v8",
             "--output_reldir",
             "modules=third_party/blink/renderer/bindings/modules/v8",
             "--single_process",
             *GENERATOR_TASKS],
            env, root)
        if rc:
            return rc

    if args.stage in ("all", "validate"):
        rc = run_stage(
            os.path.join(SCRIPTS_DIR, "validate_web_idl.py"),
            ["--web_idl_database", rel(db_path),
             "--idl_syntax_known_issues",
             "third_party/blink/renderer/bindings/idl_syntax_known_issues.txt",
             "--output", rel(os.path.join(bindings_gen,
                                          "validate_web_idl_results.txt"))],
            env, root)
        if rc:
            return rc

    print("[codegen] pipeline complete", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
#!/usr/bin/env python3
# Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
# Use of this source code is governed by a BSD-style license that can be
# found in the LICENSE file.
"""fetch_upstream.py — deterministic, integrity-verified upstream source fetcher.

Restores files/directories from pinned upstream commits (Chromium and V8
mirrors on github.com) into this repository, verifying every file by its
**git blob SHA-1** (content addressing — not file names) and recording a
provenance manifest.

Design rules (see docs/provenance/):
  * Upstream refs are always full 40-char commit SHAs; never branch/tag names.
  * Every fetched blob is re-hashed locally (git blob object format) and
    compared against the SHA reported by the GitHub API before being written.
  * Symlinks are restored as symlinks (verified by target content hash).
  * Exclusions mirror the project's intentional removal of Chromium build
    infrastructure (BUILD.gn/*.gni/DEPS/OWNERS/...) and governance files.
  * Idempotent and resumable: files already present with a matching blob SHA
    are skipped; mismatching files are a hard error unless --force.

Scope file format (JSON):
  {
    "repo":  "<owner>/<repo>",            # default upstream repo
    "ref":   "<40-char sha>",             # default pinned commit
    "paths": [
      "<repo-relative path or directory>",          # uses default repo/ref
      {"path": "<repo path>",                       # per-entry overrides:
       "repo": "<owner>/<repo>", "ref": "<sha>",
       "dest": "<destination dir in this repo>"}    # default: same as path
    ]
  }

Usage:
  python3 tools/upstream/fetch_upstream.py \
      --scope tools/upstream/scopes/webidl_codegen.json \
      [--dest <repo-root>] [--manifest <out.json>] [--workers N] [--force]

Authentication:
  Uses $GH_TOKEN if set, otherwise `gh auth token`. Read-only access is
  sufficient (public mirrors). The token is never written to disk or logs.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import json
import os
import subprocess
import sys
import time
import urllib.error
import urllib.request

API = "https://api.github.com"
DEFAULT_REPO = "chromium/chromium"

# Files intentionally NOT restored: they belong to the Chromium build
# infrastructure / governance layers that this project removed on purpose
# (see BUILD_SYSTEM_REMOVAL.md). Their functional replacements live in MW.
EXCLUDE_NAMES = {
    "OWNERS",
    "DIR_METADATA",
    "PRESUBMIT.py",
    "BUILD.gn",
    "DEPS",
    "WATCHLISTS",
    "codereview.settings",
    "COMMON_METADATA",
    ".gn",
}
EXCLUDE_SUFFIXES = (".gni", ".vpython", ".vpython3")


def get_token() -> str:
    tok = os.environ.get("GH_TOKEN") or os.environ.get("GITHUB_TOKEN")
    if tok:
        return tok.strip()
    try:
        out = subprocess.run(
            ["gh", "auth", "token"], capture_output=True, text=True, check=True
        )
        return out.stdout.strip()
    except Exception as exc:  # pragma: no cover
        sys.exit(f"error: no GitHub token available ({exc})")


class Api:
    def __init__(self, token: str):
        self.token = token

    def _request(self, url: str, accept: str = "application/vnd.github+json"):
        req = urllib.request.Request(url)
        req.add_header("Authorization", f"Bearer {self.token}")
        req.add_header("Accept", accept)
        req.add_header("X-GitHub-Api-Version", "2022-11-28")
        req.add_header("User-Agent", "udf-fetch-upstream/1.0")
        for attempt in range(6):
            try:
                with urllib.request.urlopen(req, timeout=60) as resp:
                    return resp.read()
            except urllib.error.HTTPError as e:
                if e.code in (403, 429) and attempt < 5:
                    wait = int(e.headers.get("Retry-After") or 5 * (attempt + 1))
                    time.sleep(min(wait, 120))
                    continue
                if e.code == 404:
                    return None
                raise
            except (urllib.error.URLError, TimeoutError):
                if attempt < 5:
                    time.sleep(3 * (attempt + 1))
                    continue
                raise

    def get_json(self, repo: str, path: str):
        body = self._request(f"{API}/repos/{repo}/{path}")
        return json.loads(body) if body is not None else None

    def get_raw(self, repo: str, path: str) -> bytes | None:
        return self._request(f"{API}/repos/{repo}/{path}",
                             accept="application/vnd.github.raw")


def git_blob_sha1(data: bytes) -> str:
    h = hashlib.sha1()
    h.update(b"blob %d\x00" % len(data))
    h.update(data)
    return h.hexdigest()


def excluded(rel: str) -> bool:
    name = os.path.basename(rel)
    if name in EXCLUDE_NAMES:
        return True
    return any(name.endswith(suf) for suf in EXCLUDE_SUFFIXES)


def resolve_file_entry(api: Api, repo: str, ref: str,
                       path: str) -> dict | None:
    """Resolve a single file's exact git entry (mode + blob sha) by walking
    non-recursive trees from the repo root (the contents API hides modes)."""
    segments = path.split("/")
    tree = api.get_json(repo, f"git/trees/{ref}")
    if tree is None:
        return None
    for i, seg in enumerate(segments):
        node = next((n for n in tree["tree"] if n["path"] == seg), None)
        if node is None:
            return None
        if i == len(segments) - 1:
            if node["type"] != "blob":
                return None
            return {"upstream_path": path, "mode": node.get("mode", "100644"),
                    "sha": node["sha"], "size": node.get("size", 0)}
        if node["type"] != "tree":
            return None
        tree = api.get_json(repo, f"git/trees/{node['sha']}")
        if tree is None:
            return None
    return None


def expand_tree(api: Api, repo: str, ref: str,
                top: str) -> list[dict] | None:
    """Return flat list of entries for a top-level path.

    Each entry: {upstream_path, mode, sha, size}. Directories are expanded via
    the recursive git-trees API (paths there are subtree-relative, so the top
    prefix is re-attached); single files via an exact tree walk.
    """
    entries = api.get_json(repo, f"contents/{top}?ref={ref}")
    if entries is None:
        return None
    if isinstance(entries, dict):  # single file
        ent = resolve_file_entry(api, repo, ref, top)
        return [ent] if ent else None
    out: list[dict] = []
    for ent in entries:
        if ent["type"] == "dir":
            tree = api.get_json(repo, f"git/trees/{ent['sha']}?recursive=1")
            if tree is None:
                sys.exit(f"error: tree not found for {ent['path']}")
            if tree.get("truncated"):
                sys.exit(f"error: tree truncated for {ent['path']} (too large)")
            prefix = ent["path"].rstrip("/") + "/"
            for node in tree["tree"]:
                if node["type"] != "blob":
                    continue
                up = node["path"]
                if not up.startswith(prefix):
                    up = prefix + up
                out.append({"upstream_path": up, "mode": node.get("mode", "100644"),
                            "sha": node["sha"], "size": node.get("size", 0)})
        elif ent["type"] == "file":
            e = resolve_file_entry(api, repo, ref, ent["path"])
            if e is None:  # fallback: trust the contents entry
                e = {"upstream_path": ent["path"], "mode": "100644",
                     "sha": ent["sha"], "size": ent.get("size", 0)}
            out.append(e)
        elif ent["type"] == "symlink":
            out.append({"upstream_path": ent["path"], "mode": "120000",
                        "sha": ent["sha"], "size": ent.get("size", 0)})
    return out


def fetch_one(api: Api, repo: str, ref: str, dest_root: str, ent: dict,
              dest_rel: str, force: bool, allow_excluded: bool = False):
    dest = os.path.normpath(dest_rel)
    # The exclusion list (BUILD.gn/DEPS/*.gni/OWNERS/...) exists so routine
    # restores never smuggle GN inputs into the tree. Scopes may opt in per
    # scope with "include_excluded": true - for Task-5 reference material
    # that MW reads to DERIVE source closures (GN/Ninja are still never
    # executed). Every file is still fetched + blob-SHA verified.
    if excluded(dest) and not allow_excluded:
        return {"path": dest, "status": "excluded", "blob": ent["sha"],
                "source": {"repo": repo, "ref": ref}}
    target = os.path.join(dest_root, dest)
    raw = api.get_raw(repo, f"git/blobs/{ent['sha']}")
    if raw is None:
        return {"path": dest, "status": "missing-upstream", "blob": ent["sha"],
                "source": {"repo": repo, "ref": ref}}
    ok = git_blob_sha1(raw) == ent["sha"]
    is_link = ent.get("mode") == "120000"
    status = "restored"
    if os.path.lexists(target):
        if is_link:
            same = os.path.islink(target) and os.readlink(target) == raw.decode()
        else:
            try:
                with open(target, "rb") as f:
                    same = git_blob_sha1(f.read()) == ent["sha"]
            except OSError:
                same = False
        if same:
            status = "unchanged"
        elif not force:
            status = "CONFLICT"
        else:
            status = "overwritten"
    if status in ("restored", "overwritten"):
        os.makedirs(os.path.dirname(target), exist_ok=True)
        if is_link:
            if os.path.lexists(target):
                os.unlink(target)
            os.symlink(raw.decode("utf-8"), target)
        else:
            with open(target, "wb") as f:
                f.write(raw)
            if ent.get("mode") == "100755":
                os.chmod(target, 0o755)
    return {"path": dest, "status": status, "blob": ent["sha"], "verified": ok,
            "sha256": hashlib.sha256(raw).hexdigest(), "bytes": len(raw),
            "mode": ent.get("mode", "100644"),
            "source": {"repo": repo, "ref": ref}}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--scope", required=True, help="scope JSON file")
    ap.add_argument("--dest", default=".", help="repo root (destination)")
    ap.add_argument("--manifest", default=None, help="provenance manifest output")
    ap.add_argument("--workers", type=int, default=6)
    ap.add_argument("--force", action="store_true",
                    help="overwrite local files that differ from upstream")
    args = ap.parse_args()

    with open(args.scope) as f:
        scope = json.load(f)
    default_ref = scope["ref"]
    if len(default_ref) != 40 or any(c not in "0123456789abcdef"
                                     for c in default_ref.lower()):
        sys.exit("error: scope ref must be a full 40-char commit SHA")
    default_repo = scope.get("repo", DEFAULT_REPO)

    # Normalize scope path entries: string or {path, repo?, ref?, dest?, files?}.
    entries_spec = []
    for item in scope["paths"]:
        if isinstance(item, str):
            entries_spec.append({"repo": default_repo, "ref": default_ref,
                                 "path": item, "dest": item, "files": None})
        else:
            ref = item.get("ref", default_ref)
            if len(ref) != 40:
                sys.exit(f"error: ref must be a full SHA for {item['path']}")
            entries_spec.append({
                "repo": item.get("repo", default_repo), "ref": ref,
                "path": item["path"], "dest": item.get("dest", item["path"]),
                "files": item.get("files")})

    dest_root = os.path.abspath(args.dest)
    include_excluded = bool(scope.get("include_excluded", False))
    if include_excluded:
        print("[scope] include_excluded=true - GN/DEPS reference files will "
              "be fetched (verification unchanged; they are never executed)",
              file=sys.stderr)
    api = Api(get_token())

    # 1. Expand all top-level paths. Entries may carry pre-resolved "files"
    # (from a previously fetched git tree) to skip expand API calls.
    jobs: list[tuple[str, str, str, dict]] = []  # repo,ref,dest_rel,entry
    for spec in entries_spec:
        repo, ref, top = spec["repo"], spec["ref"], spec["path"]
        dest0 = spec["dest"]
        if spec["files"] is not None:
            for f in spec["files"]:
                fdest = f.get("dest", f["path"])
                jobs.append((repo, ref, fdest, {
                    "upstream_path": f["path"],
                    "mode": f.get("mode", "100644"),
                    "sha": f["sha"], "size": f.get("size", 0)}))
            print(f"[pre-resolved] {repo}@{ref[:12]}:{top} -> "
                  f"{len(spec['files'])} entries", file=sys.stderr)
            continue
        ents = expand_tree(api, repo, ref, top)
        if ents is None:
            sys.exit(f"error: upstream path not found at {repo}@{ref}: {top}")
        print(f"[expand] {repo}@{ref[:12]}:{top} -> {len(ents)} entries",
              file=sys.stderr)
        for e in ents:
            up = e["upstream_path"]
            rel = up[len(top):].lstrip("/") if up.startswith(top) else up
            jobs.append((repo, ref,
                         os.path.normpath(os.path.join(dest0, rel)), e))

    # 2. Fetch + verify (parallel, conservative).
    results: list[dict] = []
    done = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.workers) as ex:
        futs = [ex.submit(fetch_one, api, repo, ref, dest_root, e, dest_rel,
                          args.force, include_excluded)
                for repo, ref, dest_rel, e in jobs]
        for fut in concurrent.futures.as_completed(futs):
            r = fut.result()
            results.append(r)
            done += 1
            if (r["status"] in ("CONFLICT", "missing-upstream")
                    or r.get("verified") is False):
                print(f"[!!] {r['status']}: {r['path']}", file=sys.stderr)
            if done % 100 == 0:
                print(f"[fetch] {done}/{len(jobs)}", file=sys.stderr)

    # 3. Provenance manifest.
    results.sort(key=lambda r: r["path"])
    counts: dict[str, int] = {}
    for r in results:
        counts[r["status"]] = counts.get(r["status"], 0) + 1
    sources = sorted({f"{r['source']['repo']}@{r['source']['ref']}"
                      for r in results if "source" in r})
    manifest = {
        "tool": "tools/upstream/fetch_upstream.py",
        "scope": os.path.relpath(args.scope, dest_root),
        "sources": sources,
        "generated_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "counts": counts,
        "files": results,
    }
    manifest_path = args.manifest or os.path.join(
        dest_root, "docs/provenance",
        os.path.splitext(os.path.basename(args.scope))[0] + "_restore.json")
    os.makedirs(os.path.dirname(manifest_path), exist_ok=True)
    with open(manifest_path, "w") as f:
        json.dump(manifest, f, indent=1, sort_keys=True)
    print(json.dumps(counts, indent=1))
    print(f"manifest: {manifest_path}", file=sys.stderr)

    bad = [r for r in results
           if r["status"] in ("CONFLICT", "missing-upstream")
           or r.get("verified") is False]
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
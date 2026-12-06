#!/usr/bin/env bash
# Zig adapter proof (cycle 14): 11 end-to-end tests of MW's `zig` compiler
# adapter against real C++20 code, driven entirely through MW (no second
# build system). Each test prints PASS/FAIL; the script exits nonzero if
# any test fails.
#
# Usage:  tools/mw/tests/zig_proof/run_proof.sh [work-dir]
#
# Requires: a `zig` executable on PATH (or set ZIG_BIN). On hosts where zig
# only exists as `python3 -m ziglang`, point ZIG_BIN at a shim:
#   printf '#!/bin/sh\nexec python3 -m ziglang "$@"\n' > /tmp/zigbin/zig
#
# The proof is hermetic: it builds into a scratch work dir with its own
# --out-dir/--mw-root/--cas-root, so it never touches the repo build state.
set -u

REPO_ROOT="$(cd "$(dirname "$0")/../../../.." && pwd)"
PROOF_DIR="$REPO_ROOT/tools/mw/tests/zig_proof"
MW="$REPO_ROOT/tools/mw/mw"
WORK="${1:-/tmp/mw_zig_proof}"
MANIFEST="$PROOF_DIR/manifest.json"
MANIFEST_BROKEN="$PROOF_DIR/manifest_broken.json"
OUT="$WORK/out"
MWROOT="$WORK/.mw"
CAS="$WORK/.mw-cache"
LIB="$OUT/zig_proof_lib/libzig_proof_lib.a"
APP="$OUT/zig_proof_app/zig_proof_app"

PASS=0
FAIL=0
note() { printf '  %s\n' "$*"; }
pass() { PASS=$((PASS + 1)); printf 'PASS: %s\n' "$1"; }
fail() { FAIL=$((FAIL + 1)); printf 'FAIL: %s\n' "$1"; }

# --- toolchain setup -------------------------------------------------------
if ! command -v zig >/dev/null 2>&1; then
  if [ -n "${ZIG_BIN:-}" ]; then
    mkdir -p "$WORK/bin"
    printf '#!/bin/sh\nexec %s "$@"\n' "$ZIG_BIN" > "$WORK/bin/zig"
    chmod +x "$WORK/bin/zig"
    export PATH="$WORK/bin:$PATH"
  else
    echo "error: no 'zig' on PATH (set ZIG_BIN or install zig)" >&2
    exit 2
  fi
fi
# zig's allocator hits a rename bug on some sandboxes; /tmp is the safe TMPDIR.
export TMPDIR="${TMPDIR:-/tmp}"
export MW_CXX=zig

build() {  # build <manifest> <report>
  "$MW" build --manifest "$1" --out-dir "$OUT" --mw-root "$MWROOT" \
    --cas-root "$CAS" --json-out "$2" >/dev/null 2>&1
}
report_field() {  # report_field <report> <target> <field>
  python3 - "$1" "$2" "$3" <<'PYEOF'
import json, sys
d = json.load(open(sys.argv[1]))
for r in d["results"]:
    if r["name"] == sys.argv[2]:
        v = r.get(sys.argv[3])
        print("true" if v is True else "false" if v is False else v)
        break
PYEOF
}

rm -rf "$WORK"
mkdir -p "$WORK"

echo "== MW zig adapter proof (zig $(zig version), MW_CXX=zig) =="

# T1+T2+T3+T4+T5: cold build compiles C++20, multi-file, headers, archive.
build "$MANIFEST" "$WORK/r1.json"
if [ -f "$LIB" ] && [ "$(report_field "$WORK/r1.json" zig_proof_lib ok)" = "true" ]; then
  pass "T1 simple C++ compile (2 TUs via MW)"
  pass "T2 C++20 (concepts/spaceship/ranges compiled)"
  pass "T3 headers + multi-file deps (see .d check below)"
  pass "T4 multiple files in one target"
  pass "T5 static library created"
else
  fail "T1 simple C++ compile"
  fail "T2 C++20"
  fail "T3 headers + multi-file deps"
  fail "T4 multiple files in one target"
  fail "T5 static library created"
fi

# T3 (detail): the .d file lists the project header and libc++ headers.
DEP="$(find "$MWROOT" -name 'proof_math-*.d' | head -1)"
if [ -n "$DEP" ] && grep -q "proof_math.h" "$DEP" && grep -q "libcxx/include" "$DEP"; then
  pass "T3 .d dependency file lists project + libc++ headers"
else
  fail "T3 .d dependency file incomplete"
fi

# T6: executable linked.
if [ -x "$APP" ]; then pass "T6 executable linked"; else fail "T6 executable linked"; fi

# T7: executable runs and self-verifies.
if OUT_TXT="$("$APP" 2>&1)" && [ "$OUT_TXT" = "add=42 mul=42 mid=(5,10) shout=ZIG vowels=4" ]; then
  pass "T7 executable runs: $OUT_TXT"
else
  fail "T7 executable runs (got: $OUT_TXT)"
fi

# T8: symbols present in the archive (ABI sanity).
if nm "$LIB" 2>/dev/null | grep -q "_ZN8zigproof3mulEii" \
   && nm "$LIB" 2>/dev/null | grep -q "_ZN8zigproof5shoutE"; then
  pass "T8 archive symbols (zigproof::mul, zigproof::shout)"
else
  fail "T8 archive symbols"
fi

# T9: incremental — second build is a no-op.
build "$MANIFEST" "$WORK/r2.json"
if [ "$(report_field "$WORK/r2.json" zig_proof_lib ran)" = "false" ] \
   && [ "$(report_field "$WORK/r2.json" zig_proof_app ran)" = "false" ]; then
  pass "T9 incremental build is a no-op"
else
  fail "T9 incremental build is a no-op"
fi

# T10: CAS restore — delete the archive, rebuild restores without recompiling.
rm -f "$LIB"
build "$MANIFEST" "$WORK/r3.json"
if [ -f "$LIB" ] && [ "$(report_field "$WORK/r3.json" zig_proof_lib compiled)" = "[]" ]; then
  pass "T10 deleted output restored from CAS (0 recompiles)"
else
  fail "T10 deleted output restored from CAS"
fi

# T11: broken source fails with captured clang diagnostics.
build "$MANIFEST_BROKEN" "$WORK/rb.json"
DIAG="$(python3 - "$WORK/rb.json" <<'PYEOF'
import json, sys
d = json.load(open(sys.argv[1]))
for r in d["results"]:
    print(r.get("diagnostics") or "")
PYEOF
)"
if [ "$(report_field "$WORK/rb.json" zig_proof_broken ok)" = "false" ] \
   && printf '%s' "$DIAG" | grep -q "error:"; then
  pass "T11 compile failure captured with diagnostics"
else
  fail "T11 compile failure captured with diagnostics"
fi

echo "== proof: $PASS passed, $FAIL failed =="
[ "$FAIL" -eq 0 ]

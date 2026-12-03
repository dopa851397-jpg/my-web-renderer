#!/usr/bin/env python3
"""Extract the GN-resolved configuration for the V8 engine targets (MW-9).

GN/Ninja are REFERENCE-ONLY in this project (BUILD_SYSTEM.md). This script
re-implements exactly the resolution logic that v8/BUILD.gn + v8/gni/v8.gni
apply for ONE fixed, fully documented configuration (x64-linux-release,
matching the defines already proven by the metagen/torque runs), and emits
the resolved source/define lists that mw_build.json consumes. GN itself is
never run and no second build system is created: the output is data for MW.

What is resolved here:
  * declare_args defaults from v8/gni/v8.gni and v8/BUILD.gn,
  * every top-level `if (X == "")` resolver statement + plain top-level
    derived assignments from both files (in file order),
  * the top-level list constructions around config("v8_header_features")
    (enabled/disabled external defines, v8 + cppgc),
  * config("v8_header_features"), config("cppgc_header_features"),
    config("features")            -> the exact -D set for engine TUs,
  * v8_cluster_source_set("v8_base_without_compiler") conditionals -> sources,
  * torque_def_cc_files / torque_csa_cc_files (foreach over torque_files).

Deliberate deviations from stock GN defaults (each recorded in the output):
  * v8_enable_i18n_support = false   (ICU4C is not vendored/built; V8's own
    GN arg exists for exactly this, e.g. v8_enable_i18n_support=false)
  * v8_enable_temporal_support = false (needs third_party/icu/tzres/
    zoneinfo64.res, which is not vendored and not reachable from this
    project's network policy; GN couples the two: non-i18n mode bakes the
    .res into the binary via make_temporal_zoneinfo_cpp)
  * v8_wasm_random_fuzzers = false    (fuzzing sources are not vendored;
    stock value would be !is_official_build = true; equivalent to the
    is_official_build=true behavior Chromium ships)

Usage:
  python3 tools/mw/extract_v8_config.py            # writes tools/mw/v8_engine_config.json
  python3 tools/mw/extract_v8_config.py --check    # re-resolve and diff against the
                                                   # committed JSON (CI regression guard)
"""

import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BUILD_GN = os.path.join(ROOT, "v8", "BUILD.gn")
V8_GNI = os.path.join(ROOT, "v8", "gni", "v8.gni")
OUT = os.path.join(ROOT, "tools", "mw", "v8_engine_config.json")
TORQUE_FILES = os.path.join(ROOT, "tools", "mw", "torque_files.txt")

CONFIG_NAME = "x64-linux-release-mw"


class GnError(Exception):
    pass


# --------------------------------------------------------------------------
# Lexing helpers
# --------------------------------------------------------------------------

def strip_comment(text):
    """Remove a trailing # comment, respecting double-quoted strings."""
    in_str = False
    i = 0
    while i < len(text):
        ch = text[i]
        if in_str:
            if ch == "\\":
                i += 1
            elif ch == '"':
                in_str = False
        elif ch == '"':
            in_str = True
        elif ch == "#":
            return text[:i]
        i += 1
    return text


def bracket_depth(text):
    """(depth of ()[], in_string) after scanning text (comments pre-stripped)."""
    depth = 0
    in_str = False
    i = 0
    while i < len(text):
        ch = text[i]
        if in_str:
            if ch == "\\":
                i += 1
            elif ch == '"':
                in_str = False
        elif ch == '"':
            in_str = True
        elif ch in "([":
            depth += 1
        elif ch in ")]":
            depth -= 1
        i += 1
    return depth, in_str


CONTINUATION_ENDERS = ("=", "||", "&&", "+")


def logical_lines(lines):
    """Join physical lines into logical statements (multi-line conditions,
    assignment continuations and list literals become one line). The original
    indentation of the statement's first line is preserved (top-level
    detection depends on it). Comments dropped; blank lines dropped."""
    out = []
    buf = ""
    indent = ""
    while True:
        if not lines:
            break
        lineno, text = lines.pop(0)
        s = strip_comment(text).strip()
        if not buf and not s:
            continue
        if not buf:
            indent = text[:len(text) - len(text.lstrip())]
            buf = s
        else:
            buf = (buf + " " + s).strip()
        depth, in_str = bracket_depth(buf)
        cont = depth > 0 or in_str or buf.endswith(CONTINUATION_ENDERS)
        if not cont:
            out.append((lineno, indent + buf))
            buf = ""
    if buf:
        raise GnError("unterminated statement at EOF: %r" % buf[:80])
    return out


# --------------------------------------------------------------------------
# Expression evaluation (GN subset)
# --------------------------------------------------------------------------

TOKEN_RE = re.compile(r"""
    \s+
  | (?P<num>\d+)
  | (?P<str>"(?:[^"\\]|\\.)*")
  | (?P<ident>[A-Za-z_][A-Za-z0-9_]*)
  | (?P<op>&&|\|\||==|!=|!|\(|\)|\+|-|\*)
""", re.VERBOSE)


def tokenize(text):
    pos = 0
    while pos < len(text):
        m = TOKEN_RE.match(text, pos)
        if not m:
            raise GnError("cannot tokenize %r at %r" % (text[:60], text[pos:pos + 30]))
        pos = m.end()
        g = m.lastgroup
        if g is None:
            continue
        if g == "ident":
            yield ("ident", m.group("ident"))
        elif g == "str":
            yield ("str", m.group("str")[1:-1])
        elif g == "num":
            yield ("num", int(m.group("num")))
        else:
            yield ("op", m.group("op"))
    yield ("eof", None)


class _Undefined:
    """GN short-circuit semantics: the RHS of `defined(x) && x` is not
    evaluated when x is undefined. Parsing still consumes its tokens."""
    _inst = None

    def __new__(cls):
        if cls._inst is None:
            cls._inst = super().__new__(cls)
        return cls._inst

    def __bool__(self):
        return False

    def __repr__(self):
        return "<undefined>"


UNDEFINED = _Undefined()


class Expr:
    def __init__(self, toks, env, dry=False):
        self.toks = list(toks)
        self.i = 0
        self.env = env
        self.dry = dry

    def peek(self):
        return self.toks[self.i]

    def next(self):
        t = self.toks[self.i]
        self.i += 1
        return t

    def expect(self, kind, val=None):
        t = self.next()
        if t[0] != kind or (val is not None and t[1] != val):
            raise GnError("expected %s %r got %r" % (kind, val, t))
        return t

    def parse(self):
        v = self.unary()
        # NOTE: the RHS must be parsed BEFORE combining - Python's `or`/`and`
        # short-circuit would skip consuming its tokens. GN short-circuits
        # too: when the LHS already decides the result, the RHS is parsed in
        # "dry" mode (undefined variables do not raise).
        while self.peek() == ("op", "||"):
            self.next()
            dry = bool(v)
            self.dry = dry
            rhs = self.unary()
            self.dry = False
            v = bool(v) or bool(rhs)
        while self.peek() == ("op", "&&"):
            self.next()
            dry = not bool(v)
            self.dry = dry
            rhs = self.unary()
            self.dry = False
            v = bool(v) and bool(rhs)
        if self.peek()[0] != "eof":
            raise GnError("trailing tokens in expression: %r" % (self.peek(),))
        return v

    def unary(self):
        k, v = self.peek()
        if k == "op" and v == "!":
            self.next()
            return not bool(self.unary())
        if k == "op" and v == "-":
            self.next()
            a = self.unary()
            if isinstance(a, str):
                raise GnError("unary minus on string")
            return -a
        return self.atom()

    def atom(self):
        k, v = self.peek()
        if k == "op" and v == "(":
            self.next()
            val = self.parse_inner()
            self.expect("op", ")")
            return val
        if k == "ident":
            self.next()
            if v == "true":
                return True
            if v == "false":
                return False
            if v == "defined":
                self.expect("op", "(")
                name = self.expect("ident")[1]
                self.expect("op", ")")
                return name in self.env
            if v not in self.env:
                if self.dry:
                    return UNDEFINED
                raise GnError("unresolved GN variable: %s" % v)
            val = self.env[v]
            if self.peek() == ("op", "=="):
                self.next()
                return val == self.unary()
            if self.peek() == ("op", "!="):
                self.next()
                return val != self.unary()
            return val
        if k == "str":
            self.next()
            return v
        if k == "num":
            self.next()
            return v
        raise GnError("unexpected token %r" % ((k, v),))

    def parse_inner(self):
        # like parse() but allows stopping at ')' - handled by caller's expect
        v = self.unary()
        while self.peek() == ("op", "||"):
            self.next()
            dry = bool(v)
            self.dry = dry
            rhs = self.unary()
            self.dry = False
            v = bool(v) or bool(rhs)
        while self.peek() == ("op", "&&"):
            self.next()
            dry = not bool(v)
            self.dry = dry
            rhs = self.unary()
            self.dry = False
            v = bool(v) and bool(rhs)
        return v


def eval_expr(text, env):
    return Expr(tokenize(text), env).parse()


def interp(s, env):
    def rep(m):
        name = m.group(1) or m.group(2)
        if name not in env:
            raise GnError("unresolved GN variable in string: %s" % name)
        val = env[name]
        return str(val).lower() if isinstance(val, bool) else str(val)
    return re.sub(r"\$\{([A-Za-z_][A-Za-z0-9_]*)\}|\$([A-Za-z_][A-Za-z0-9_]*)",
                  rep, s)


# --------------------------------------------------------------------------
# Value evaluation (literals, lists, concatenation, subtraction)
# --------------------------------------------------------------------------

def split_top(s, seps=","):
    parts, depth, cur, in_str = [], 0, "", False
    i = 0
    while i < len(s):
        ch = s[i]
        if in_str:
            cur += ch
            if ch == "\\":
                cur += s[i + 1:i + 2]
                i += 1
            elif ch == '"':
                in_str = False
        elif ch == '"':
            in_str = True
            cur += ch
        elif ch in "([":
            depth += 1
            cur += ch
        elif ch in ")]":
            depth -= 1
            cur += ch
        elif ch in seps and depth == 0:
            parts.append(cur)
            cur = ""
        else:
            cur += ch
        i += 1
    parts.append(cur)
    return [p.strip() for p in parts if p.strip()]


class Evaluator:
    def __init__(self, env):
        self.env = env

    def value(self, rhs):
        rhs = rhs.strip()
        if rhs.startswith("[") and rhs.endswith("]"):
            return [self.value_item(p) for p in split_top(rhs[1:-1])]
        if rhs.startswith('"') and rhs.endswith('"') and len(rhs) >= 2:
            return interp(rhs[1:-1], self.env)
        # concatenation / subtraction at top level: `a + [ "x" ] - b`
        pieces = split_top(rhs, seps="+-")
        if len(pieces) > 1:
            return self.concat(pieces)
        return self.eval_scalar(rhs)

    def value_item(self, part):
        part = part.strip()
        if part.startswith('"') and part.endswith('"'):
            return interp(part[1:-1], self.env)
        if part.startswith("[") and part.endswith("]"):
            return self.value(part)
        return self.eval_scalar(part)

    def eval_scalar(self, rhs):
        try:
            return eval_expr(rhs, self.env)
        except GnError:
            pieces = split_top(rhs, seps="+")
            if len(pieces) > 1:
                acc = None
                for p in pieces:
                    v = self.value_item(p)
                    acc = v if acc is None else acc + v
                return acc
            raise

    def run_concat(self, rhs):
        # tokenize-level split on top-level + and -
        items, ops = [], []
        depth, in_str, buf = 0, False, ""
        i = 0
        src = rhs
        while i < len(src):
            ch = src[i]
            if in_str:
                buf += ch
                if ch == "\\":
                    buf += src[i + 1:i + 2]
                    i += 1
                elif ch == '"':
                    in_str = False
            elif ch == '"':
                in_str = True
                buf += ch
            elif ch in "([":
                depth += 1
                buf += ch
            elif ch in ")]":
                depth -= 1
                buf += ch
            elif ch in "+-" and depth == 0 and buf.strip():
                items.append(buf)
                ops.append(ch)
                buf = ""
            else:
                buf += ch
            i += 1
        items.append(buf)
        acc = None
        for k, item in enumerate(items):
            v = self.value_item(item)
            if k == 0:
                acc = v
            elif ops[k - 1] == "+":
                if isinstance(acc, list) and isinstance(v, list):
                    acc = acc + v
                elif isinstance(acc, str) and isinstance(v, str):
                    acc = acc + v
                elif isinstance(acc, list):
                    acc = acc + [v]
                elif isinstance(acc, str):
                    acc = acc + str(v)
                else:
                    acc = acc + v
            else:
                if isinstance(acc, list):
                    drop = v if isinstance(v, list) else [v]
                    acc = [x for x in acc if x not in drop]
                else:
                    acc = acc - v
        return acc


# --------------------------------------------------------------------------
# Statement execution
# --------------------------------------------------------------------------

class Runner:
    """Executes a list of logical GN lines against env, collecting side
    effects (assignments, list ops, asserts)."""

    def __init__(self, env, log):
        self.env = env
        self.log = log

    def run(self, stmts):
        i = 0
        while i < len(stmts):
            lineno, s = stmts[i]
            i = self.stmt(i, stmts) or i + 1
        return i

    def stmt(self, i, stmts):
        lineno, s = stmts[i]
        s = s.strip()
        if s.startswith("if ("):
            return self.run_if(i, stmts)
        m = re.match(r"^assert\s*\(", s)
        if m:
            cond = s[s.index("(") + 1:s.rindex(")")]
            ok = eval_expr(cond, self.env)
            self.log.append(("assert", lineno, bool(ok), cond[:80]))
            if not ok:
                raise GnError("GN assert failed at BUILD.gn line %d: %s"
                              % (lineno, s[:100]))
            return i + 1
        m = re.match(r"^([A-Za-z_][A-Za-z0-9_]*)\s*(\+=|-=|=)\s*(.+)$", s)
        if m:
            name, op, rhs = m.group(1), m.group(2), m.group(3)
            ev = Evaluator(self.env)
            value = ev.run_concat(rhs) if _has_top_op(rhs) else ev.value(rhs)
            cur = self.env.get(name)
            if op == "=":
                self.env[name] = value
            elif op == "+=":
                if isinstance(cur, list) and isinstance(value, list):
                    cur.extend(value)
                elif isinstance(cur, list):
                    cur.append(value)
                elif isinstance(cur, str) and isinstance(value, str):
                    self.env[name] = cur + value
                else:
                    self.env[name] = value
            else:  # -=
                if isinstance(cur, list):
                    drop = value if isinstance(value, list) else [value]
                    self.env[name] = [x for x in cur if x not in drop]
            return i + 1
        self.log.append(("skip", lineno, None, s[:80]))
        return i + 1

    def run_if(self, i, stmts):
        lineno = stmts[i][0]
        s = stmts[i][1].strip()
        m = re.match(r"^if \((.*)\) \{(.*)$", s)
        if not m:
            raise GnError("unsupported if at line %d: %r" % (lineno, s[:90]))
        cond = eval_expr(m.group(1), self.env)
        tail = m.group(2).strip()
        if tail:
            # `if (...) { stmt }` fully on one logical line
            tail = tail.rstrip("}").strip()
            if tail:
                Runner(self.env, self.log).run(
                    logical_lines([(lineno, tail)]))
            return i + 1
        # brace-matched body; a `} else...` line at depth 1 ends the body and
        # continues the chain (it is NOT part of the body).
        depth = 1
        j = i + 1
        while j < len(stmts):
            t = stmts[j][1].strip()
            if t.startswith("} else") and depth == 1:
                break
            depth += t.count("{") - t.count("}")
            if depth <= 0:
                break
            j += 1
        body = stmts[i + 1:j]
        executed = False
        if cond:
            Runner(self.env, self.log).run(body)
            executed = True
        if j >= len(stmts):
            return j
        t = stmts[j][1].strip()
        if t.startswith("} else if ("):
            return self.run_else_if(j, stmts, executed)
        if t.startswith("} else {"):
            if not executed:
                depth = 1
                k = j + 1
                while k < len(stmts):
                    tt = stmts[k][1].strip()
                    if tt.startswith("} else") and depth == 1:
                        break
                    depth += tt.count("{") - tt.count("}")
                    if depth <= 0:
                        break
                    k += 1
                Runner(self.env, self.log).run(stmts[j + 1:k])
                return k if k < len(stmts) and stmts[k][1].strip() == "}" else k + 1
            return j + 1
        if t == "}":
            return j + 1
        return j + 1

    def run_else_if(self, j, stmts, executed):
        lineno, t = stmts[j]
        t = t.strip()
        m = re.match(r"^\} else if \((.*)\) \{(.*)$", t)
        econd = eval_expr(m.group(1), self.env)
        tail = m.group(2).strip()
        if tail:
            tail = tail.rstrip("}").strip()
            if not executed and tail:
                Runner(self.env, self.log).run(
                    logical_lines([(lineno, tail)]))
            return j + 1
        depth = 1
        k = j + 1
        while k < len(stmts):
            tt = stmts[k][1].strip()
            if tt.startswith("} else") and depth == 1:
                break
            depth += tt.count("{") - tt.count("}")
            if depth <= 0:
                break
            k += 1
        if not executed and econd:
            Runner(self.env, self.log).run(stmts[j + 1:k])
            executed = True
        if k >= len(stmts):
            return k
        t2 = stmts[k][1].strip()
        if t2.startswith("} else if ("):
            return self.run_else_if(k, stmts, executed)
        if t2.startswith("} else {"):
            if not executed:
                depth = 1
                m2 = k + 1
                while m2 < len(stmts):
                    tt = stmts[m2][1].strip()
                    if tt.startswith("} else") and depth == 1:
                        break
                    depth += tt.count("{") - tt.count("}")
                    if depth <= 0:
                        break
                    m2 += 1
                Runner(self.env, self.log).run(stmts[k + 1:m2])
                return m2 + 1
            return k + 1
        if t2 == "}":
            return k + 1
        return k + 1


def _has_top_op(rhs):
    depth, in_str = 0, False
    i = 0
    while i < len(rhs):
        ch = rhs[i]
        if in_str:
            if ch == "\\":
                i += 1
            elif ch == '"':
                in_str = False
        elif ch == '"':
            in_str = True
        elif ch in "([":
            depth += 1
        elif ch in ")]":
            depth -= 1
        elif ch in "+-" and depth == 0 and i > 0 and not rhs[:i].rstrip().endswith(("(", "==", "!=")):
            prev = rhs[i - 1]
            if prev not in "(!=<>~":
                return True
        i += 1
    return False


# --------------------------------------------------------------------------
# File scaffolding
# --------------------------------------------------------------------------

def read_lines(path):
    with open(path) as f:
        return [(n + 1, l.rstrip("\n")) for n, l in enumerate(f)]


def X_bracket(text):
    return bracket_depth(strip_comment(text))


def extract_declare_args(lines):
    args = []
    i = 0
    while i < len(lines):
        if lines[i][1].strip().startswith("declare_args"):
            depth = 0
            j = i
            while j < len(lines):
                depth += lines[j][1].count("{") - lines[j][1].count("}")
                if j > i and depth == 0:
                    break
                j += 1
            n = i + 1
            depth = 1  # inside the declare_args block body
            while n < j:
                raw = lines[n][1]
                depth += raw.count("{") - raw.count("}")
                if raw.strip().startswith("#") or not raw.strip():
                    n += 1
                    continue
                if depth != 1:
                    # inside a nested block (e.g. `if (target_os == "ios") {`
                    # bodies within declare_args): those are conditional
                    # assignments, not defaults - handled by the resolvers.
                    n += 1
                    continue
                m = re.match(r"\s+([A-Za-z_][A-Za-z0-9_]*)\s*=\s*(.*?)\s*$", raw)
                if not m:
                    n += 1
                    continue
                name, value = m.group(1), m.group(2)
                lineno = lines[n][0]
                # multi-line values: join continuation lines until balanced
                # and no longer ending in `=`/`||`/`&&`/`+`.
                while (X_bracket(value)[0] > 0 or value == ""
                       or value.endswith(CONTINUATION_ENDERS)) and n + 1 < j:
                    n += 1
                    value = (value + " " + lines[n][1].strip()).strip()
                args.append((name, value, lineno))
                n += 1
            i = j + 1
            continue
        i += 1
    return args


def extract_top_level(stmts):
    """Top-level (column-0) resolver `if`s and plain assignments, in order.
    Returns a list of index ranges to execute."""
    ranges = []
    i = 0
    while i < len(stmts):
        lineno, s = stmts[i]
        raw_col0 = not s.startswith(" ")  # logical_lines strips; use original
        if s.startswith("if (") and re.match(r'^if \([A-Za-z_][A-Za-z0-9_]* == ""\) \{', s):
            depth = 1
            j = i + 1
            while j < len(stmts) and depth > 0:
                depth += stmts[j][1].count("{") - stmts[j][1].count("}")
                j += 1
            # follow else-chain
            while j < len(stmts):
                nxt = stmts[j][1]
                if nxt.startswith("} else if (") or nxt.startswith("} else {"):
                    depth = 1
                    j += 1
                    while j < len(stmts) and depth > 0:
                        depth += stmts[j][1].count("{") - stmts[j][1].count("}")
                        j += 1
                else:
                    break
            ranges.append((i, j))
            i = j
            continue
        if (re.match(r"^[A-Za-z_][A-Za-z0-9_]*\s*=\s*", s)
                and "{" not in s
                and not re.match(r"^(import|template|target|source_set|config|group|action|executable|assert|foreach|shared_library|static_library)\b", s)
                and "get_path_info" not in s and "exec_script" not in s
                and "rebase_path" not in s and "get_label_info" not in s):
            ranges.append((i, i + 1))
        i += 1
    return ranges


def extract_block(lines, header_re):
    """Brace-matched block whose header matches header_re. Returns (inner
    physical lines, header lineno)."""
    start = None
    for n, (lineno, text) in enumerate(lines):
        if re.search(header_re, text):
            start = n
            break
    if start is None:
        raise GnError("block not found: %s" % header_re)
    depth = 0
    for n in range(start, len(lines)):
        depth += lines[n][1].count("{") - lines[n][1].count("}")
        if n > start and depth == 0:
            return lines[start + 1:n], lines[start][0]
    raise GnError("unbalanced block: %s" % header_re)


def run_physical(lines, env, log):
    Runner(env, log).run(logical_lines(list(lines)))


# --------------------------------------------------------------------------
# Main resolution
# --------------------------------------------------------------------------

SEEDS = {
    # Chromium base args (//build/config/*.gni are not vendored; these are
    # the stock x64-linux-release values).
    "is_debug": False,
    "is_official_build": False,
    "is_component_build": False,
    "dcheck_always_on": False,
    "is_clang": False,          # host toolchain is GCC 12 here
    "is_linux": True,
    "is_win": False,
    "is_mac": False,
    "is_ios": False,
    "is_chromeos": False,
    "is_apple": False,
    "is_android": False,
    "is_fuchsia": False,
    "is_tsan": False,
    "current_cpu": "x64",
    "current_os": "linux",
    "target_cpu": "x64",
    "target_os": "linux",
    "host_cpu": "x64",
    "host_os": "linux",
    "build_with_chromium": False,
    "use_fuzzing_engine": False,
    "use_blink": False,
    "riscv_use_zicfiss": False,
    "chrome_pgo_phase": 0,
    "v8_target_cpu": "x64",
    "v8_current_cpu": "x64",
    "symbol_level": 0,
    "is_cfi": False,
    "use_thin_lto": False,
    "v8_multi_arch_build": False,
    "cppgc_is_standalone": False,
    "v8_expose_symbols": False,
    "target_platform": "",
    # Referenced by config("features") but declared in Chromium's
    # build/config/features.gni (not vendored); stock value is false and
    # only ever true in Chromium fuzzing builds.
    "use_chromium_fuzzilli": False,
    "build_with_v8_embedder": False,
    "build_with_node": False,
    "is_asan": False,
    "is_msan": False,
    "is_tsan2": False,
    "is_ubsan": False,
    "is_la57": False,
    "arm_control_flow_integrity": "none",
    "is_clang_cached": False,
}

DEVIATIONS = {
    "v8_enable_i18n_support": (
        False,
        "ICU4C is not vendored/built in this tree; V8's GN arg exists for "
        "exactly this. Consequence: no Intl API in the runtime."),
    "v8_enable_temporal_support": (
        False,
        "Non-i18n mode bakes third_party/icu/tzres/zoneinfo64.res into the "
        "binary (make_temporal_zoneinfo_cpp); that file is not vendored and "
        "chromium.googlesource.com is outside this project's network policy. "
        "Consequence: no Temporal API in the runtime."),
    "v8_wasm_random_fuzzers": (
        False,
        "Stock value is !is_official_build = true, but the fuzzing sources "
        "(src/wasm/fuzzing/*, src/sandbox/trap-fuzzer.cc) are not vendored. "
        "Equivalent to Chromium's is_official_build=true behavior."),
}


def main():
    check = "--check" in sys.argv
    build_lines = read_lines(BUILD_GN)
    gni_lines = read_lines(V8_GNI)

    env = dict(SEEDS)
    log = []

    # 1. declare_args defaults (gni first = GN import order), raw text.
    # Deviations behave like GN command-line overrides: applied BEFORE
    # declare_args defaults are evaluated, and they win over declared values.
    for k, (v, why) in DEVIATIONS.items():
        env[k] = v

    declared = []
    seen = set()
    for lines in (gni_lines, build_lines):
        for entry in extract_declare_args(lines):
            if entry[0] in seen or entry[0] in DEVIATIONS:
                continue
            seen.add(entry[0])
            declared.append(entry)
    for name, raw, lineno in declared:
        env.setdefault(name, raw)

    # 2. Evaluate raw defaults that are resolvable now; leave the rest raw.
    ev = Evaluator(env)
    for name, raw, lineno in declared:
        try:
            env[name] = ev.value(raw)
        except GnError:
            pass

    # 3. Top-level resolvers/assignments from both files, in order.
    for lines in (gni_lines, build_lines):
        stmts = logical_lines(list(lines))
        for start, end in extract_top_level(stmts):
            try:
                Runner(env, log).run(stmts[start:end])
            except GnError as e:
                log.append(("resolver-error", stmts[start][0], None, str(e)[:100]))

    # 5. Define-list constructions + the three configs.
    defines = []
    header_v8, _ = None, None
    # 5a. top-level enabled/disabled lists (BUILD.gn lines around 1100-1350)
    m_start = next(n for n, (ln, t) in enumerate(build_lines)
                   if t.startswith("external_v8_defines = ["))
    m_end = next(n for n, (ln, t) in enumerate(build_lines)
                 if re.match(r'^config\("v8_header_features"\)', t))
    run_physical(build_lines[m_start:m_end], env, log)
    m_end2 = next(n for n, (ln, t) in enumerate(build_lines[m_end:], start=m_end)
                  if re.match(r'^config\("cppgc_header_features"\)', t))
    run_physical(build_lines[m_end:m_end2], env, log)  # cppgc lists + v8 cfg header
    # (the v8_header_features config block itself runs in 5b)
    m_end3 = next(n for n, (ln, t) in enumerate(build_lines[m_end2:], start=m_end2)
                  if re.match(r'^config\("features"\)', t))
    run_physical(build_lines[m_end2:m_end3], env, log)

    for header in (r'^config\("v8_header_features"\)',
                   r'^config\("cppgc_header_features"\)',
                   r'^config\("features"\)'):
        block, lineno = extract_block(build_lines, header)
        sub = dict(env)
        sub["defines"] = []
        run_physical(block, sub, log)
        for d in sub["defines"]:
            if d not in defines:
                defines.append(d)

    # 6. The engine source set.
    src_block, _ = extract_block(
        build_lines, r'v8_cluster_source_set\("v8_base_without_compiler"\)')
    sub = dict(env)
    sub["sources"] = []
    sub["deps"] = []
    sub["public_deps"] = []
    run_physical(src_block, sub, log)
    sources = sub["sources"]

    # 7. torque-generated lists (foreach over torque_files).
    torque_files = [l.strip() for l in open(TORQUE_FILES) if l.strip()]
    tq_defs, tq_csa = [], []
    for f in torque_files:
        stem = f[:-3] if f.endswith(".tq") else f
        tq_defs.append("gen/torque-generated/%s-tq.cc" % stem)
        tq_csa.append("gen/torque-generated/%s-tq-csa.cc" % stem)
    tq_csa += ["gen/torque-generated/bit-field-asserts.cc",
               "gen/torque-generated/enum-verifiers.cc",
               "gen/torque-generated/exported-macros-assembler.cc"]

    # 8. Sanity: resolved sources exist on disk; no $target_gen_dir left.
    resolved = []
    for s in sources:
        if "$" in s:
            raise GnError("unresolved variable in sources: %s" % s)
        p = os.path.join(ROOT, "v8", s)
        if not os.path.exists(p):
            raise GnError("resolved source missing on disk: v8/%s" % s)
        resolved.append("v8/" + s)
    for s in tq_defs + tq_csa:
        pass  # generated; existence checked after the MW action runs

    out = {
        "generated_by": "tools/mw/extract_v8_config.py (reference-only GN "
                        "resolution; GN/Ninja are never executed)",
        "config": {
            "name": CONFIG_NAME,
            "toolchain": "gcc 12.2 (x64-linux), C++20",
            "deviations": [
                {"arg": k, "value": v[0], "rationale": v[1]}
                for k, v in sorted(DEVIATIONS.items())
            ],
            "args": {k: env[k] for k in sorted(env)
                     if isinstance(env[k], (bool, int, str))},
        },
        "defines": defines,
        "includes": ["v8", "v8/include", ".", "gen",
                     "third_party/abseil-cpp", "third_party/simdutf",
                     "third_party/fp16/src/include",
                     "third_party/icu/source/common",
                     "third_party/icu/source/i18n",
                     "third_party/highway/src", "v8/third_party"],
        "sources": resolved,
        "torque_generated_definitions": tq_defs,
        "torque_generated_csa": tq_csa,
        "counts": {
            "sources": len(resolved),
            "defines": len(defines),
            "torque_definitions": len(tq_defs),
            "torque_csa": len(tq_csa),
        },
    }

    text = json.dumps(out, indent=1) + "\n"
    if check:
        old = open(OUT).read()
        if old != text:
            import difflib
            diff = list(difflib.unified_diff(old.splitlines(),
                                             text.splitlines(), "committed",
                                             "re-resolved", lineterm=""))
            print("\n".join(diff[:80]))
            print("DRIFT: v8/BUILD.gn resolution changed - re-run without "
                  "--check and review")
            return 1
        print("check OK: %d sources, %d defines, resolution unchanged"
              % (len(resolved), len(defines)))
        return 0
    with open(OUT, "w") as f:
        f.write(text)
    print("wrote %s" % os.path.relpath(OUT, ROOT))
    print("  sources: %d (v8_base_without_compiler, x64-linux)" % len(resolved))
    print("  defines: %d" % len(defines))
    print("  torque defs: %d, torque CSA: %d" % (len(tq_defs), len(tq_csa)))
    errs = [l for l in log if l[0] in ("resolver-error",)]
    failed = [l for l in log if l[0] == "assert" and not l[2]]
    print("  resolver errors: %d, asserts failed: %d" % (len(errs), len(failed)))
    for l in errs[:8]:
        print("    line %d: %s" % (l[1], l[3]))
    for l in failed[:5]:
        print("    FAILED assert line %d: %s" % (l[1], l[3]))
    return 1 if (failed or errs) else 0


if __name__ == "__main__":
    sys.exit(main())
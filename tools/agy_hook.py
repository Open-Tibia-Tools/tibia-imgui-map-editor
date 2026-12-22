#!/usr/bin/env python3
"""Antigravity lifecycle hook handler (v2) for Tibia ImGui Map Editor.
PreToolUse guard + silent PostToolUse tracker + generic semantic Stop gate."""

from __future__ import annotations

import hashlib, json, os, re, subprocess, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC_ROOT = ROOT / "ImguiMapEditor"
CHECK_ARCH = ROOT / "tools" / "check_arch.py"
MAX_ARCH_RETRIES, MAX_AUDITS_PER_WAVE = 2, 2
NONTRIVIAL_FILES_THRESHOLD, NONTRIVIAL_LINES_THRESHOLD = 2, 40
MAX_HEADER_CANDIDATES, MAX_UNREFERENCED_REPORT = 25, 8
TRANSCRIPT_TAIL_BYTES = 250_000
STATE_FILENAME = ".tme_hook_state.json"

CODE_SUFFIXES = (
    ".h", ".hpp", ".cpp", ".c", ".inl", ".inc", ".toml", ".json",
    ".glsl", ".vert", ".frag", ".py", ".ps1", ".bat", ".sh",
    "CMakeLists.txt", "CMakePresets.json",
)
TEST_RELEVANT_SUFFIXES = (".h", ".hpp", ".cpp", ".c", ".inl", ".inc", ".toml", ".py", "CMakeLists.txt")
TEST_CMD_TOKENS = ("ctest", " -test", "pytest", "unittest", "agy_hook.py")
BUILD_CMD_TOKENS = ("build.ps1", "cmake --build", "ninja", "build_ninja.bat")

CPP_KEYWORDS = {
    "alignas", "alignof", "assert", "catch", "class", "const", "constexpr", "consteval", "constinit",
    "decltype", "delete", "default", "dynamic_cast", "explicit", "extern", "false", "final", "float",
    "friend", "inline", "mutable", "namespace", "noexcept", "nullptr", "operator", "override",
    "private", "protected", "public", "reinterpret_cast", "return", "short", "sizeof", "static",
    "static_assert", "static_cast", "struct", "switch", "template", "throw", "typedef", "typename",
    "using", "virtual", "while", "if", "for", "else", "true", "void", "bool", "char", "double",
    "uint8_t", "uint16_t", "uint32_t", "uint64_t", "int8_t", "int16_t", "int32_t", "int64_t",
    "size_t", "string", "vector", "optional", "span", "string_view", "unique_ptr", "shared_ptr",
    "weak_ptr", "function", "pair", "tuple", "array", "unordered_map", "unordered_set", "format",
    "begin", "end", "size", "empty", "clear", "reset", "move", "forward", "swap", "clamp", "nodiscard",
}
METHOD_DECL_RE = re.compile(
    r"(?:^\s*(?:static|virtual|explicit|constexpr|inline|\[\[nodiscard\]\])\s+.*?|^\s*(?:[\w:<>,&*\s]+?)\s+)([A-Za-z_]\w{4,})\s*\("
)
FIELD_DECL_RE = re.compile(r"^\s*(?:bool|int32_t|uint32_t|uint16_t|int|float|double|std::string)\s+([a-z_][a-z0-9_]{3,})\s*(?:=|\{)")
DOCS_MD_RE, ALL_CAPS_RE = re.compile(r"docs/[A-Za-z0-9_./-]+\.md"), re.compile(r"^[A-Z0-9_]+$")
HUNK_RE = re.compile(r"^@@ -\d+(?:,\d+)? \+(\d+)(?:,(\d+))? @@")
ACCESS_LABEL_RE = re.compile(r"^\s*(public|private|protected)\s*:")
CPP_LEX_RE = re.compile(r'R"([^\s()\\]*)\([\s\S]*?\)\1"|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|//[^\n]*|/\*[\s\S]*?\*/')
SCOPE_TOK_RE = re.compile(r"[A-Za-z_]\w*|[{}();<>*&=]")


def sha256_short(text: str, length: int = 16) -> str:
    return hashlib.sha256(text.encode("utf-8", errors="replace")).hexdigest()[:length]

def is_subagent(payload: dict) -> bool:
    r, c = str(payload.get("rootConversationId") or ""), str(payload.get("conversationId") or "")
    return bool(r and c and r != c)

def root_key_for(payload: dict) -> str:
    return str(payload.get("rootConversationId") or payload.get("conversationId") or "default")

def is_code_path(rel_path: str) -> bool:
    return any(rel_path.endswith(suffix) for suffix in CODE_SUFFIXES)


def to_repo_rel(raw_path: str) -> str | None:
    if not raw_path:
        return None
    try:
        cand = Path(raw_path)
        cand = (ROOT / cand).resolve() if not cand.is_absolute() else cand.resolve()
        root_res = ROOT.resolve()
        try:
            return cand.relative_to(root_res).as_posix()
        except ValueError:
            rn, cn = os.path.normcase(str(root_res)), os.path.normcase(str(cand))
            prefix = rn if rn.endswith(os.sep) else rn + os.sep
            return str(cand)[len(prefix):].replace("\\", "/") if cn.startswith(prefix) else None
    except Exception:
        return None


def state_file_for(payload: dict) -> Path | None:
    artifact_dir = payload.get("artifactDirectoryPath")
    if not artifact_dir:
        return None
    adir = Path(artifact_dir)
    root_id, conv_id = str(payload.get("rootConversationId") or ""), str(payload.get("conversationId") or "")
    if is_subagent(payload) and adir.name == conv_id and (adir.parent / root_id).exists():
        adir = adir.parent / root_id
    scratch = adir / "scratch"
    scratch.mkdir(parents=True, exist_ok=True)
    return scratch / STATE_FILENAME


def load_state(path: Path | None) -> dict:
    if not path or not path.exists():
        return {}
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
        return data if isinstance(data, dict) else {}
    except Exception:
        return {}

def save_state(path: Path | None, data: dict) -> None:
    if path:
        try:
            path.write_text(json.dumps(data), encoding="utf-8")
        except Exception:
            pass

def sync_user_input_hash(entry: dict, payload: dict) -> None:
    if raw := str(payload.get("lastUserInput") or ""):
        digest = sha256_short(raw, 16)
        if entry.get("lastUserInputHash") != digest:
            entry["lastUserInputHash"], entry["auditCount"] = digest, 0

def run_git(args: list[str], timeout: int = 5) -> subprocess.CompletedProcess[str] | None:
    try:
        return subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=timeout)
    except Exception:
        return None


def handle_pre_tool_use(payload: dict) -> dict:
    args = (payload.get("toolCall") or {}).get("args") or {}
    norm = str(args.get("Path") or args.get("path") or "").replace("\\", "/").lower()
    if not norm:
        return {}
    if "imguimapeditor/services/brushes/" in norm and norm.endswith("lookuptable.inc"):
        return {"decision": "deny", "reason": "LookupTable.inc files are auto-generated. Edit tools/generate_lookup_tables.py and run it instead."}
    if "/imguimapeditor/ext/" in norm or norm.startswith("imguimapeditor/ext/"):
        return {"decision": "deny", "reason": "ImguiMapEditor/ext/ contains vendored third-party code. Do not edit it directly."}
    return {}


def handle_post_tool_use(payload: dict) -> dict:
    sfile = state_file_for(payload)
    state = load_state(sfile)
    entry = state.setdefault(root_key_for(payload), {})
    seq = int(entry.get("seq", 0)) + 1
    entry["seq"] = seq
    sync_user_input_hash(entry, payload)
    if str(payload.get("error") or "").strip():
        save_state(sfile, state)
        return {}

    tc = payload.get("toolCall") or {}
    name, args = str(tc.get("name") or ""), tc.get("args") or {}
    if name in ("edit_file", "write_file"):
        rel = to_repo_rel(str(args.get("Path") or args.get("path") or ""))
        if rel and is_code_path(rel):
            edited = list(entry.get("editedFiles") or [])
            if rel not in edited:
                edited.append(rel)
            entry["editedFiles"], entry["lastCodeEditSeq"] = edited, seq
    elif name == "run_command":
        cmd = str(args.get("CommandLine") or "").lower()
        res_txt = str(payload.get("result") or "")
        res_low = res_txt.lower()
        is_bg = ("running in the background" in res_low) or ("running as a background task" in res_low)
        if not is_bg and ("command exited with code 0" in res_low or res_txt == ""):
            if "check_arch.py" in cmd: entry["lastArchPassSeq"] = seq
            if any(tok in cmd for tok in TEST_CMD_TOKENS): entry["lastTestPassSeq"] = seq
            if any(tok in cmd for tok in BUILD_CMD_TOKENS): entry["lastBuildPassSeq"] = seq
    elif name == "invoke_subagent" and str(args.get("TypeName") or "") == "plan-auditor":
        entry["lastAuditorInvokedSeq"] = seq

    save_state(sfile, state)
    return {}


def compute_wave_signature_and_size(edited_files: list[str]) -> tuple[str, int]:
    h = hashlib.sha256("\n".join(sorted(edited_files)).encode("utf-8", errors="replace"))
    changed = 0
    if (diff_res := run_git(["diff", "--", *edited_files])) and diff_res.returncode == 0:
        h.update(diff_res.stdout.encode("utf-8", errors="replace"))
    if (numstat := run_git(["diff", "--numstat", "--", *edited_files])) and numstat.returncode == 0:
        for line in numstat.stdout.splitlines():
            changed += sum(int(tok) for tok in line.split("\t")[:2] if tok.isdigit())
    if (untracked := run_git(["ls-files", "--others", "--exclude-standard", "--", *edited_files])) and untracked.returncode == 0:
        for rel in sorted(ln.strip() for ln in untracked.stdout.splitlines() if ln.strip()):
            try:
                content = (ROOT / rel).read_text(encoding="utf-8", errors="replace")
                changed += len(content.splitlines())
                h.update((rel + "\n" + content).encode("utf-8", errors="replace"))
            except Exception:
                pass
    return h.hexdigest()[:16], changed


def strip_cpp_code(text: str) -> str:
    def _repl(m: re.Match[str]) -> str:
        s = m.group(0)
        return re.sub(r"[^\n]", " ", s) if (s[0] in ('"', "'") or s.startswith('R"')) else "\n" * s.count("\n")
    return CPP_LEX_RE.sub(_repl, text)


def compute_public_header_lines(stripped_lines: list[str]) -> set[int]:
    """Return 1-based line numbers in public/namespace declaration scope."""
    public_lines: set[int] = set()
    stack: list[list[object]] = []  # [kind ("type"|"ns"|"block"), access ("public"|"private"), parent_exposed]
    pending: tuple[str, str] | None = None
    in_tmpl, tmpl_angle, paren_depth, skip_kw = False, 0, 0, False

    def is_exposed() -> bool:
        return not stack or (stack[-1][0] != "block" and stack[-1][1] == "public" and bool(stack[-1][2]))

    for lineno, raw_line in enumerate(stripped_lines, start=1):
        code = raw_line.strip()
        if not code or code.startswith("#"):
            continue
        if (am := ACCESS_LABEL_RE.match(code)) and stack and stack[-1][0] == "type" and paren_depth == 0:
            stack[-1][1] = "public" if am.group(1) == "public" else "private"
            code = code[am.end():]
        if is_exposed() and paren_depth == 0:
            public_lines.add(lineno)
        for tok in SCOPE_TOK_RE.findall(code):
            if stack and stack[-1][0] == "block":
                if tok == "{": stack.append(["block", "private", False])
                elif tok == "}": stack.pop()
                continue
            if tok == "(": paren_depth += 1
            elif tok == ")": paren_depth = max(0, paren_depth - 1)
            elif tok == "{":
                kind, acc = pending or ("block", "private")
                stack.append([kind, acc, is_exposed()])
                pending, in_tmpl, tmpl_angle, skip_kw = None, False, 0, False
            elif tok == "}":
                if stack: stack.pop()
                pending, skip_kw = None, False
            elif tok == ";":
                pending, in_tmpl, tmpl_angle, skip_kw = None, False, 0, False
            elif paren_depth > 0: continue
            elif tok == "template": in_tmpl, tmpl_angle = True, 0
            elif in_tmpl and tok == "<": tmpl_angle += 1
            elif in_tmpl and tok == ">":
                tmpl_angle = max(0, tmpl_angle - 1)
                in_tmpl = tmpl_angle > 0
            elif tmpl_angle > 0: continue
            elif tok in ("*", "&", "="): pending = None
            elif skip_kw: skip_kw = False
            elif tok in ("friend", "using"): skip_kw = True
            elif tok == "enum": pending, skip_kw = ("block", "private"), True
            elif tok == "class": pending = ("type", "private")
            elif tok in ("struct", "union"): pending = ("type", "public")
            elif tok == "namespace": pending = ("ns", "private")
            elif pending == ("ns", "private") and (tok[0].isalpha() or tok[0] == "_"): pending = ("ns", "public")
    return public_lines


def extract_candidate_symbols(added_lines: list[str], header_stem: str) -> list[str]:
    found: list[str] = []
    for raw_line in added_lines:
        s = ACCESS_LABEL_RE.sub("", raw_line.strip())
        if not s or s.startswith(("#", "//", "/*", "*", ":", ",", "typedef ", "using ", "friend ")):
            continue
        code = s.split("//", 1)[0].strip()
        if not code or any(t in code for t in ("= delete", "= default", " override", "operator")):
            continue
        if code.startswith(("return ", "if ", "for ", "while ", "switch ", "else ")):
            continue
        if (fm := FIELD_DECL_RE.match(code)):
            sym = fm.group(1)
            if not sym.endswith("_") and sym not in CPP_KEYWORDS and not ALL_CAPS_RE.match(sym):
                found.append(sym)
            continue
        if any(t in code for t in (".", "->", "=")) and not ("(" in code and "=" in code.split("(", 1)[1]):
            continue
        if (mm := METHOD_DECL_RE.match(code)):
            sym = mm.group(1)
            if sym != header_stem and not sym.endswith("_") and sym not in CPP_KEYWORDS and not ALL_CAPS_RE.match(sym) and not sym.startswith("~"):
                found.append(sym)
    return found


def find_unreferenced_new_header_symbols(edited_files: list[str]) -> list[str]:
    headers = [f for f in edited_files if f.startswith("ImguiMapEditor/") and f.endswith(".h") and not f.startswith(("ImguiMapEditor/Tests/", "ImguiMapEditor/ext/"))]
    if not headers:
        return []
    ls = run_git(["ls-files", "--others", "--exclude-standard", "--", *headers])
    untracked = set(ls.stdout.splitlines()) if ls and ls.returncode == 0 else set()
    tracked = [h for h in headers if h not in untracked]
    added_by_hdr: dict[str, list[tuple[int, str]]] = {}
    if tracked and (df := run_git(["diff", "--unified=0", "--", *tracked])) and df.returncode == 0:
        cur, cur_line = "", 0
        for line in df.stdout.splitlines():
            if line.startswith("+++ b/"): cur, cur_line = line[6:].strip(), 0
            elif (hm := HUNK_RE.match(line)) and cur: cur_line = int(hm.group(1))
            elif line.startswith("+") and not line.startswith("+++") and cur and cur_line > 0:
                added_by_hdr.setdefault(cur, []).append((cur_line, line[1:]))
                cur_line += 1
    stripped_by_hdr: dict[str, str] = {}
    public_lines_by_hdr: dict[str, set[int]] = {}
    for hdr in headers:
        try:
            raw_text = (ROOT / hdr).read_text(encoding="utf-8", errors="replace")
        except Exception:
            continue
        stripped_by_hdr[hdr] = strip_cpp_code(raw_text)
        public_lines_by_hdr[hdr] = compute_public_header_lines(stripped_by_hdr[hdr].splitlines())
        if hdr in untracked:
            added_by_hdr[hdr] = list(enumerate(raw_text.splitlines(), start=1))

    candidates, seen = [], set()
    for hdr in headers:
        pub = public_lines_by_hdr.get(hdr, set())
        pub_added = [text for ln, text in added_by_hdr.get(hdr, []) if ln in pub]
        for sym in extract_candidate_symbols(pub_added, Path(hdr).stem):
            if sym not in seen and len(candidates) < MAX_HEADER_CANDIDATES:
                seen.add(sym)
                candidates.append((hdr, sym))
    if not candidates:
        return []

    word_re = re.compile(r"\b(" + "|".join(re.escape(sym) for _, sym in candidates) + r")\b")
    matched: dict[str, set[str]] = {}
    if SRC_ROOT.exists():
        for path in SRC_ROOT.rglob("*"):
            if not path.is_file() or path.suffix not in (".h", ".hpp", ".cpp") or path.relative_to(SRC_ROOT).parts[0] in ("Tests", "ext"):
                continue
            try:
                text = path.read_text(encoding="utf-8", errors="replace")
            except Exception:
                continue
            for hit in word_re.findall(text):
                matched.setdefault(hit, set()).add(path.stem)

    warnings: list[str] = []
    for hdr, sym in candidates:
        if matched.get(sym, set()) - {Path(hdr).stem}:
            continue
        if not (ROOT / hdr).with_suffix(".cpp").exists() and len(re.findall(rf"\b{re.escape(sym)}\b", stripped_by_hdr.get(hdr, ""))) >= 2:
            continue
        warnings.append(f"{hdr}: {sym}")
        if len(warnings) >= MAX_UNREFERENCED_REPORT:
            break
    return warnings


def has_fresh_passing_ctest_log(edited_files: list[str]) -> bool:
    log_path = ROOT / "build-ninja" / "Testing" / "Temporary" / "LastTest.log"
    relevant = [ROOT / f for f in edited_files if any(f.endswith(s) for s in TEST_RELEVANT_SUFFIXES) and (ROOT / f).is_file()]
    if not log_path.is_file() or not relevant:
        return False
    try:
        if log_path.stat().st_mtime < max(p.stat().st_mtime for p in relevant):
            return False
        text = log_path.read_text(encoding="utf-8", errors="replace")
    except Exception:
        return False
    return (("Test Passed" in text) or ("100% tests passed" in text)) and ("Test Failed" not in text) and ("***Failed" not in text)


def extract_recent_plan_context(transcript_path: str | None) -> tuple[list[str], bool]:
    if not transcript_path or not (p := Path(transcript_path)).exists():
        return [], False
    try:
        size = p.stat().st_size
        with p.open("rb") as fh:
            if size > TRANSCRIPT_TAIL_BYTES:
                fh.seek(size - TRANSCRIPT_TAIL_BYTES)
            tail = fh.read().decode("utf-8", errors="replace")
    except Exception:
        return [], False
    docs: list[str] = []
    for match in reversed(DOCS_MD_RE.findall(tail)):
        if match not in docs and (ROOT / match).exists():
            docs.append(match)
            if len(docs) >= 5:
                break
    return list(reversed(docs)), ("exit_plan_mode" in tail)


def format_continue_reason(
    edited_files: list[str], recent_docs: list[str], stale_tests: bool,
    unreferenced: list[str], use_subagent: bool,
) -> str:
    shown = edited_files[:15]
    more = len(edited_files) - len(shown)
    parts = [
        "Pre-stop verification gate (generic semantic v2):",
        f"Edited code files in this wave ({len(edited_files)}): "
        + ", ".join(shown) + (f" (+{more} more)" if more > 0 else ""),
    ]
    if recent_docs:
        parts.append(f"Referenced docs/specs: {', '.join(recent_docs)}")
    if stale_tests:
        parts.append("Signal: code was modified after the last passing build/test command.")
    if unreferenced:
        parts.append("Signal: newly added header symbols with 0 references outside own stem:")
        parts.extend(f"- {item}" for item in unreferenced)
    if use_subagent:
        parts.extend([
            "",
            "This is a non-trivial wave. Before concluding, invoke the independent read-only auditor:",
            '- Call `invoke_subagent` with `TypeName="plan-auditor"`, `Role="Independent Plan Auditor"`, '
            '`Model="Gemini Helium (High)"` (fall back to `"pro"` only if Helium is unavailable).',
            "- Pass the active goal/plan, edited files list, referenced docs, and the signals above.",
            "- Wait for its `VERDICT`. Fix any verified gaps, re-run `python tools/check_arch.py` and relevant `ctest` suites, then conclude.",
        ])
    else:
        parts.extend([
            "",
            "Perform a quick 4-point self-audit before concluding:",
            "1. Plan/request coverage matches the actual edited code.",
            "2. End-to-end wiring is complete (no dead/unwired symbols or missing UI/undo paths).",
            "3. Edge cases and reference parity match exact specifications.",
            "4. Fresh `check_arch.py` and relevant `ctest` checks ran after the final edit.",
        ])
    return "\n".join(parts)


def handle_stop(payload: dict) -> dict:
    reason = str(payload.get("terminationReason") or "")
    if (reason and reason != "NO_TOOL_CALL") or payload.get("fullyIdle") is False or is_subagent(payload):
        return {"decision": "allow"}
    sfile = state_file_for(payload)
    state = load_state(sfile)
    entry = state.setdefault(root_key_for(payload), {})
    sync_user_input_hash(entry, payload)
    edited_files = [f for f in entry.get("editedFiles", []) if isinstance(f, str) and is_code_path(f) and (ROOT / f).exists()]
    if not edited_files:
        return {"decision": "allow"}

    if int(entry.get("lastArchPassSeq", 0)) < int(entry.get("lastCodeEditSeq", 0)) and any(f.startswith(("ImguiMapEditor/", "tools/")) for f in edited_files):
        res = subprocess.run([sys.executable, "-B", str(CHECK_ARCH)], cwd=ROOT, capture_output=True, text=True, timeout=15)
        if res.returncode == 0:
            entry["lastArchPassSeq"] = int(entry.get("seq", 0)) + 1
            entry.pop("archFailSig", None); entry.pop("archFailCount", None)
            save_state(sfile, state)
        else:
            output = (res.stderr or res.stdout).strip()
            sig = sha256_short(output, 12)
            count = int(entry.get("archFailCount", 0)) + 1 if entry.get("archFailSig") == sig else 1
            entry["archFailSig"], entry["archFailCount"] = sig, count
            save_state(sfile, state)
            if count <= MAX_ARCH_RETRIES:
                return {"decision": "continue", "reason": f"Architecture check (`python tools/check_arch.py`) failed before stopping:\n\n{output}\n\nFix these violations before finishing."}

    if payload.get("continuationActive"):
        return {"decision": "allow"}
    wave_sig, changed_lines = compute_wave_signature_and_size(edited_files)
    audited_after_edits = int(entry.get("lastAuditorInvokedSeq", 0)) > int(entry.get("lastCodeEditSeq", 0))
    if audited_after_edits or entry.get("lastAuditedSig") == wave_sig or int(entry.get("auditCount", 0)) >= MAX_AUDITS_PER_WAVE:
        entry["editedFiles"], entry["lastAuditedSig"] = [], wave_sig
        save_state(sfile, state)
        return {"decision": "allow"}

    stale_tests = (
        any(any(f.endswith(s) for s in TEST_RELEVANT_SUFFIXES) for f in edited_files)
        and int(entry.get("lastCodeEditSeq", 0)) > int(entry.get("lastTestPassSeq", 0))
        and not has_fresh_passing_ctest_log(edited_files)
    )
    unreferenced = find_unreferenced_new_header_symbols(edited_files)
    recent_docs, has_active_plan = extract_recent_plan_context(payload.get("transcriptPath"))
    use_subagent = len(edited_files) >= NONTRIVIAL_FILES_THRESHOLD or changed_lines >= NONTRIVIAL_LINES_THRESHOLD or has_active_plan or bool(unreferenced)
    entry["lastAuditedSig"], entry["auditCount"] = wave_sig, int(entry.get("auditCount", 0)) + 1
    save_state(sfile, state)
    return {"decision": "continue", "reason": format_continue_reason(edited_files, recent_docs, stale_tests, unreferenced, use_subagent)}


def main() -> int:
    handlers = {"PreToolUse": handle_pre_tool_use, "PostToolUse": handle_post_tool_use, "Stop": handle_stop}
    try:
        raw = sys.stdin.read().lstrip("\ufeff")
        payload = json.loads(raw) if raw.strip() else {}
        fn = handlers.get(payload.get("hookEventName"))
        result = fn(payload) if fn else {}
    except Exception:
        result = {}
    sys.stdout.write(json.dumps(result))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

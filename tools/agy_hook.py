#!/usr/bin/env python3
"""Antigravity lifecycle hook handler (v3) for Tibia ImGui Map Editor.
SessionStart env check + PreToolUse guards + hooks.md-compliant PostToolUse tracker + artifact-backed Stop gate."""

from __future__ import annotations

import contextlib
import datetime
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Iterator

if os.name == "nt":
    import msvcrt
else:
    import fcntl

ROOT = Path(__file__).resolve().parents[1]
SRC_ROOT = ROOT / "ImguiMapEditor"
CHECK_ARCH = ROOT / "tools" / "check_arch.py"
MAX_ARCH_RETRIES, MAX_AUDITS_PER_WAVE = 2, 2
NONTRIVIAL_FILES_THRESHOLD, NONTRIVIAL_LINES_THRESHOLD = 2, 40
MAX_HEADER_CANDIDATES, MAX_UNREFERENCED_REPORT = 25, 8
TRANSCRIPT_HEAD_BYTES = 32_000
TRANSCRIPT_TAIL_BYTES = 250_000
STATE_FILENAME = ".tme_hook_state.json"
LOCK_FILENAME = ".tme_hook_state.lock"
VERIFY_STAMP_FILENAME = ".tme_last_verify.json"

CODE_SUFFIXES = (
    ".h", ".hpp", ".cpp", ".c", ".inl", ".inc", ".toml", ".json",
    ".glsl", ".hlsl", ".hlsli", ".vert", ".frag", ".py", ".ps1", ".bat", ".sh",
    "CMakeLists.txt", "CMakePresets.json",
)
TEST_RELEVANT_SUFFIXES = (".h", ".hpp", ".cpp", ".c", ".inl", ".inc", ".toml", ".py", "CMakeLists.txt")
PY_TEST_TOKENS = ("test_agy_hook.py", "test_triage.py", "unittest", "pytest")
READONLY_CMD_PREFIXES = (
    "get-content", "select-string", "get-childitem", "test-path", "cat", "type",
    "grep", "rg", "findstr", "echo", "write-host", "head", "tail", "dir", "ls",
    "git diff", "git log", "git show", "git status", "git grep", "git branch",
)
WRITE_CMD_VERBS = ("set-content", "out-file", "add-content", "tee-object", "tee")
SEG_SPLIT_RE = re.compile(r"(?:\r?\n|;|&&|\|\|)+")
PIPE_SPLIT_RE = re.compile(r"(?<!\|)\|(?!\|)")
REDIRECT_RE = re.compile(r"(?<![-=>0-9])>{1,2}(?!&)")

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
DOCS_MD_RE = re.compile(r"(?<![A-Za-z0-9_./-])docs/(?!archive/)[A-Za-z0-9_./-]+\.md")
ALL_CAPS_RE = re.compile(r"^[A-Z0-9_]+$")
HUNK_RE = re.compile(r"^@@ -\d+(?:,\d+)? \+(\d+)(?:,(\d+))? @@")
ACCESS_LABEL_RE = re.compile(r"^\s*(public|private|protected)\s*:")
CPP_LEX_RE = re.compile(r'R"([^\s()\\]*)\([\s\S]*?\)\1"|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|//[^\n]*|/\*[\s\S]*?\*/')
SCOPE_TOK_RE = re.compile(r"[A-Za-z_]\w*|[{}();<>*&=]")
EXIT_PLAN_MODE_CALL_RE = re.compile(r'"(?:name|tool)"\s*:\s*"exit_plan_mode"')
YAML_FRONTMATTER_RE = re.compile(r"\A---\r?\n([\s\S]*?)\r?\n---(?:\r?\n|\Z)")
YAML_STATUS_RE = re.compile(r"^\s*status\s*:\s*['\"]?([A-Za-z_-]+)['\"]?\s*$", re.MULTILINE)
INACTIVE_DOC_STATUSES = {"archived", "superseded", "completed"}
DESTRUCTIVE_GIT_PATTERNS = (
    (re.compile(r"\bgit\s+(?:-[A-Za-z]\s+\S+\s+)*reset\b[^\r\n;|]*--hard\b", re.IGNORECASE), "git reset --hard discards uncommitted work"),
    (re.compile(r"\bgit\s+(?:-[A-Za-z]\s+\S+\s+)*clean\b[^\r\n;|]*(?:\s-[a-z]*f[a-z]*d|\s-[a-z]*d[a-z]*f|\s--force\b)", re.IGNORECASE), "git clean -fd permanently deletes untracked files"),
    (re.compile(r"\bgit\s+(?:-[A-Za-z]\s+\S+\s+)*push\b[^\r\n;|]*(?:--force\b(?!-with-lease)|(?:^|\s)-f(?:\s|$))", re.IGNORECASE), "git push --force can overwrite remote history"),
    (re.compile(r"\bgit\s+(?:-[A-Za-z]\s+\S+\s+)*checkout\b[^\r\n;|]*(?:--\s+)?\.(?:\s|$)", re.IGNORECASE), "git checkout . discards working-tree changes"),
    (re.compile(r"\bgit\s+(?:-[A-Za-z]\s+\S+\s+)*restore\b[^\r\n;|]*(?:--worktree\s+)?\.(?:\s|$)", re.IGNORECASE), "git restore . discards working-tree changes"),
)
QUOTED_LITERAL_RE = re.compile(
    r'@"\r?\n[\s\S]*?\r?\n"@|@\'\r?\n[\s\S]*?\r?\n\'@|"(?:\\.|`\.|""|[^"\\])*"|\'(?:\'\'|[^\'])*\'',
    re.MULTILINE,
)


def sha256_short(text: str, length: int = 16) -> str:
    return hashlib.sha256(text.encode("utf-8", errors="replace")).hexdigest()[:length]


def is_subagent(payload: dict) -> bool:
    r, c = str(payload.get("rootConversationId") or ""), str(payload.get("conversationId") or "")
    return bool(r and c and r != c)


def root_key_for(payload: dict) -> str:
    return str(payload.get("rootConversationId") or payload.get("conversationId") or "default")


def is_code_path(rel_path: str) -> bool:
    return any(rel_path.endswith(suffix) for suffix in CODE_SUFFIXES)


def protected_path_reason(raw_path: str) -> str | None:
    norm = raw_path.replace("\\", "/").strip().strip("\"'").lower()
    if not norm:
        return None
    if "imguimapeditor/services/brushes/" in norm and norm.endswith("lookuptable.inc"):
        return "LookupTable.inc files are auto-generated. Edit tools/generate_lookup_tables.py and run it instead."
    if "/imguimapeditor/ext/" in norm or norm.startswith("imguimapeditor/ext/"):
        return "ImguiMapEditor/ext/ contains vendored third-party code. Do not edit it directly."
    if norm.endswith("imguimapeditor/rendering/resources/shadermetadata.h") or norm == "shadermetadata.h":
        return "ShaderMetadata.h is auto-generated. Edit HLSL under ImguiMapEditor/shaders/src/ and run tools/compile_shaders.py."
    if "/imguimapeditor/shaders/compiled/" in norm or norm.startswith("imguimapeditor/shaders/compiled/"):
        return "ImguiMapEditor/shaders/compiled/ contains auto-generated shader artifacts. Run tools/compile_shaders.py instead."
    return None


def strip_quoted_preserving_len(text: str) -> str:
    """Replace string literals (incl. PS here-strings) with spaces of matching length."""
    def _repl(m: re.Match[str]) -> str:
        return re.sub(r"[^\n]", " ", m.group(0))
    return QUOTED_LITERAL_RE.sub(_repl, text)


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


@contextlib.contextmanager
def file_lock(lock_path: Path, timeout_s: float = 4.0) -> Iterator[None]:
    lock_path.parent.mkdir(parents=True, exist_ok=True)
    fh = lock_path.open("a+b")
    acquired = False
    deadline = time.monotonic() + timeout_s
    try:
        fh.seek(0)
        if os.name == "nt":
            fh.seek(0, os.SEEK_END)
            if fh.tell() == 0:
                fh.write(b"\0")
                fh.flush()
            while True:
                try:
                    fh.seek(0)
                    msvcrt.locking(fh.fileno(), msvcrt.LK_NBLCK, 1)
                    acquired = True
                    break
                except OSError:
                    if time.monotonic() >= deadline:
                        raise
                    time.sleep(0.01)
        else:
            fcntl.flock(fh.fileno(), fcntl.LOCK_EX)
            acquired = True
        yield
    finally:
        if acquired:
            try:
                if os.name == "nt":
                    fh.seek(0)
                    msvcrt.locking(fh.fileno(), msvcrt.LK_UNLCK, 1)
                else:
                    fcntl.flock(fh.fileno(), fcntl.LOCK_UN)
            except OSError:
                pass
        fh.close()


def load_state(path: Path | None) -> dict:
    if not path or not path.exists():
        return {}
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
        return data if isinstance(data, dict) else {}
    except Exception:
        return {}


def save_state_atomic(path: Path | None, data: dict) -> None:
    if not path:
        return
    tmp_path: Path | None = None
    try:
        payload = json.dumps(data, separators=(",", ":"))
        with tempfile.NamedTemporaryFile(
            mode="w", encoding="utf-8", dir=str(path.parent), suffix=".tmp", delete=False
        ) as tf:
            tf.write(payload)
            tf.flush()
            tmp_path = Path(tf.name)
        for attempt in range(10):
            try:
                os.replace(tmp_path, path)
                tmp_path = None
                return
            except PermissionError:
                if attempt == 9:
                    raise
                time.sleep(0.01)
    except Exception:
        pass
    finally:
        if tmp_path is not None and tmp_path.exists():
            try:
                tmp_path.unlink()
            except OSError:
                pass


@contextlib.contextmanager
def locked_state(sfile: Path | None) -> Iterator[dict]:
    if not sfile:
        yield {}
        return
    lock_path = sfile.parent / LOCK_FILENAME
    try:
        with file_lock(lock_path):
            state = load_state(sfile)
            yield state
            save_state_atomic(sfile, state)
    except Exception:
        yield {}


def sync_user_input_hash(entry: dict, payload: dict) -> None:
    if raw := str(payload.get("lastUserInput") or ""):
        digest = sha256_short(raw, 16)
        if entry.get("lastUserInputHash") != digest:
            entry["lastUserInputHash"], entry["auditCount"] = digest, 0


def run_git(args: list[str], timeout: int = 5) -> subprocess.CompletedProcess[str] | None:
    try:
        return subprocess.run(
            ["git", *args], cwd=ROOT, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=timeout
        )
    except Exception:
        return None


def resolve_rme_ref_dir() -> Path | None:
    env_val = os.environ.get("RME_REF_DIR")
    if env_val and Path(env_val).is_dir():
        return Path(env_val).resolve()
    rel = ROOT.parent / "remeres-map-editor-redux"
    if rel.is_dir():
        return rel.resolve()
    res = run_git(["rev-parse", "--git-common-dir"], timeout=2)
    if res and res.returncode == 0 and res.stdout.strip():
        common = Path(res.stdout.strip())
        if not common.is_absolute():
            common = (ROOT / common).resolve()
        if common.name.lower() == ".git":
            sib = common.parent.parent / "remeres-map-editor-redux"
            if sib.is_dir():
                return sib.resolve()
    return None


def find_ccache() -> str | None:
    found = shutil.which("ccache")
    if found:
        return found
    for cand in (
        Path.home() / ".local" / "bin" / "ccache.exe",
        Path.home() / ".local" / "bin" / "ccache",
    ):
        if cand.is_file():
            return str(cand)
    return None


def find_shadercross_quick() -> Path | None:
    for env_var in ("SHADERCROSS", "SHADERCROSS_PATH"):
        val = os.environ.get(env_var)
        if val and Path(val).is_file():
            return Path(val)
    names = ("shadercross.exe", "shadercross") if os.name == "nt" else ("shadercross", "shadercross.exe")
    for bdir in sorted(ROOT.glob("build*")):
        vdir = bdir / "vcpkg_installed"
        if vdir.is_dir():
            for trip in sorted(vdir.iterdir()):
                for n in names:
                    cand = trip / "tools" / "sdl3-shadercross" / n
                    if cand.is_file():
                        return cand
    for n in names:
        if found := shutil.which(n):
            return Path(found)
    return None


def handle_session_start(payload: dict) -> dict:
    has_build = (ROOT / "build-ninja" / "build.ninja").is_file()
    has_cc = (ROOT / "compile_commands.json").is_file()
    ccache = find_ccache()
    shadercross = find_shadercross_quick()
    rme_dir = resolve_rme_ref_dir()
    parts = [
        f"TME env: build-ninja={'ok' if has_build else 'MISSING'}",
        f"compile_commands={'ok' if has_cc else 'MISSING'}",
        f"ccache={'ok' if ccache else 'MISSING'}",
        f"shadercross={'ok' if shadercross else 'missing(manifest-check)'}",
        f"RME_REF_DIR={rme_dir if rme_dir else 'MISSING'}",
    ]
    if os.name == "nt":
        parts.append("shell=PS5.1(use ';' not '&&')")
    if not has_build:
        parts.append("hint: run .\\tools\\bootstrap_worktree.ps1 -BuildCore -MaxParallelJobs 4")

    dirty_files: list[str] = []
    if (st := run_git(["status", "--porcelain", "-uall"], timeout=2)) and st.returncode == 0:
        for line in st.stdout.splitlines():
            if len(line) >= 4:
                dirty_files.append(line[3:].strip().replace("\\", "/"))
    sfile = state_file_for(payload)
    if sfile:
        with locked_state(sfile) as state:
            entry = state.setdefault(root_key_for(payload), {})
            entry["baselineDirtyFiles"] = sorted(set(dirty_files))[:100]

    return {
        "injectSteps": [
            {"systemMessage": {"systemMessage": " | ".join(parts)}}
        ]
    }


def _check_shell_write_to_protected(cmd: str) -> str | None:
    stripped = strip_quoted_preserving_len(cmd)
    # 1. Check redirection targets (> / >>)
    for m in REDIRECT_RE.finditer(stripped):
        tail_orig = cmd[m.end():].lstrip()
        if not tail_orig:
            continue
        if tail_orig.startswith(("&", "$null", "nul", "NUL", "/dev/null")):
            continue
        if tail_orig[0] in ('"', "'"):
            q = tail_orig[0]
            end_q = tail_orig.find(q, 1)
            target = tail_orig[1:end_q] if end_q > 1 else tail_orig[1:]
        else:
            target = re.split(r"[\s;|)&]", tail_orig, maxsplit=1)[0]
        if reason := protected_path_reason(target):
            return reason
    # 2. Check PowerShell/Unix write verbs in each command segment
    for seg in PIPE_SPLIT_RE.split(cmd):
        for sub in SEG_SPLIT_RE.split(seg):
            sub_trim = sub.strip()
            if not sub_trim:
                continue
            low = sub_trim.lower()
            verb_m = re.match(r"^([a-z][a-z0-9_-]*)\b(.*)$", low)
            if not verb_m or verb_m.group(1) not in WRITE_CMD_VERBS:
                continue
            orig_tail = sub_trim[len(verb_m.group(1)):]
            for tok_m in re.finditer(r'"([^"]+)"|\'([^\']+)\'|([^\s;|)]+)', orig_tail):
                tok = tok_m.group(1) or tok_m.group(2) or tok_m.group(3)
                if reason := protected_path_reason(tok):
                    return reason
    return None


def _has_invalid_ps51_chaining(cmd: str) -> bool:
    stripped = strip_quoted_preserving_len(cmd)
    return "&&" in stripped or "||" in stripped


def handle_pre_tool_use(payload: dict) -> dict:
    tc = payload.get("toolCall") or {}
    name = str(tc.get("name") or "")
    args = tc.get("args") or {}

    if name in ("edit_file", "write_file") or (not name and ("Path" in args or "path" in args)):
        raw_path = str(args.get("Path") or args.get("path") or "")
        if reason := protected_path_reason(raw_path):
            return {"decision": "deny", "reason": reason}
        return {}

    if name == "run_command":
        cmd = str(args.get("CommandLine") or "")
        if not cmd:
            return {}
        if reason := _check_shell_write_to_protected(cmd):
            return {"decision": "deny", "reason": f"Blocked shell write to protected path: {reason}"}
        stripped = strip_quoted_preserving_len(cmd)
        for rx, desc in DESTRUCTIVE_GIT_PATTERNS:
            if rx.search(stripped):
                return {"decision": "force_ask", "reason": f"Destructive git command requires confirmation ({desc})."}
        if os.name == "nt" and _has_invalid_ps51_chaining(cmd):
            return {
                "decision": "deny",
                "reason": "Windows PowerShell 5.1 does not support '&&' or '||'. Use ';' and check $LASTEXITCODE (or wrap in cmd /c \"...\").",
            }
    return {}


def _is_actual_py_test_command(cmd: str) -> bool:
    stripped = strip_quoted_preserving_len(cmd)
    for seg in SEG_SPLIT_RE.split(stripped):
        seg_trim = seg.strip().lower()
        if not seg_trim:
            continue
        if any(seg_trim.startswith(prefix) for prefix in READONLY_CMD_PREFIXES):
            continue
        verb_m = re.match(r"^(?:&\s*)?[\"']?[\w./\\:-]*?(python3?|py|pytest)(?:\.exe)?[\"']?\b", seg_trim)
        if not verb_m:
            continue
        # Inspect original matching segment (for script filenames that may not be quoted)
        if any(tok in seg_trim for tok in PY_TEST_TOKENS):
            return True
    return False


def handle_post_tool_use(payload: dict) -> dict:
    sfile = state_file_for(payload)
    tc = payload.get("toolCall") or {}
    name, args = str(tc.get("name") or ""), tc.get("args") or {}
    has_err = bool(str(payload.get("error") or "").strip())
    res_low = str(payload.get("result") or "").lower()
    is_bg = ("running in the background" in res_low) or ("running as a background task" in res_low)

    with locked_state(sfile) as state:
        entry = state.setdefault(root_key_for(payload), {})
        seq = int(entry.get("seq", 0)) + 1
        entry["seq"] = seq
        sync_user_input_hash(entry, payload)
        if has_err:
            return {}

        if name in ("edit_file", "write_file"):
            rel = to_repo_rel(str(args.get("Path") or args.get("path") or ""))
            if rel and is_code_path(rel):
                edited = list(entry.get("editedFiles") or [])
                if rel not in edited:
                    edited.append(rel)
                entry["editedFiles"], entry["lastCodeEditSeq"] = edited, seq
        elif name == "run_command" and not is_bg:
            cmd = str(args.get("CommandLine") or "")
            # Under hooks.md, PostToolUse omits 'result'. Never record build/ctest/arch passes from empty 'result'.
            if _is_actual_py_test_command(cmd):
                entry["lastPyTestSeq"] = seq
        elif name == "invoke_subagent" and str(args.get("TypeName") or "") == "plan-auditor":
            entry["lastAuditorInvokedSeq"] = seq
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
    stack: list[list[object]] = []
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
        if not s or s.startswith(("#", ":", ",", "typedef ", "using ", "friend ")):
            continue
        code = s.strip()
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
    """Advisory check for newly declared public header symbols (includes Tests/, ignores <Stem>*.cpp)."""
    headers = [f for f in edited_files if f.startswith("ImguiMapEditor/") and f.endswith(".h") and not f.startswith(("ImguiMapEditor/Tests/", "ImguiMapEditor/ext/"))]
    if not headers:
        return []
    ls = run_git(["ls-files", "--others", "--exclude-standard", "--", *headers])
    untracked = set(ls.stdout.splitlines()) if ls and ls.returncode == 0 else set()
    tracked = [h for h in headers if h not in untracked]
    added_line_nums: dict[str, set[int]] = {}
    if tracked and (df := run_git(["diff", "--unified=0", "--", *tracked])) and df.returncode == 0:
        cur, cur_line = "", 0
        for line in df.stdout.splitlines():
            if line.startswith("+++ b/"): cur, cur_line = line[6:].strip(), 0
            elif (hm := HUNK_RE.match(line)) and cur: cur_line = int(hm.group(1))
            elif line.startswith("+") and not line.startswith("+++") and cur and cur_line > 0:
                added_line_nums.setdefault(cur, set()).add(cur_line)
                cur_line += 1

    stripped_by_hdr: dict[str, str] = {}
    public_lines_by_hdr: dict[str, set[int]] = {}
    candidates: list[tuple[str, str]] = []
    seen: set[str] = set()
    for hdr in headers:
        try:
            raw_text = (ROOT / hdr).read_text(encoding="utf-8", errors="replace")
        except Exception:
            continue
        stripped = strip_cpp_code(raw_text)
        stripped_lines = stripped.splitlines()
        stripped_by_hdr[hdr] = stripped
        pub = compute_public_header_lines(stripped_lines)
        public_lines_by_hdr[hdr] = pub
        line_nums = set(range(1, len(stripped_lines) + 1)) if hdr in untracked else added_line_nums.get(hdr, set())
        pub_added = [stripped_lines[ln - 1] for ln in sorted(line_nums) if 1 <= ln <= len(stripped_lines) and ln in pub]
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
            if not path.is_file() or path.suffix not in (".h", ".hpp", ".cpp"):
                continue
            rel_parts = path.relative_to(SRC_ROOT).parts
            if rel_parts[0] in ("ext", "build", "build-ninja", "out", "vcpkg_installed"):
                continue
            try:
                text = path.read_text(encoding="utf-8", errors="replace")
            except Exception:
                continue
            for hit in word_re.findall(text):
                matched.setdefault(hit, set()).add(path.stem)

    warnings: list[str] = []
    for hdr, sym in candidates:
        stem = Path(hdr).stem
        # Exclude own stem and <Stem>*.cpp companion implementation units (e.g. WidgetImpl.cpp)
        ext_hits = {
            s for s in matched.get(sym, set())
            if s != stem and not (s.startswith(stem) and not s.endswith(("Test", "Tests", "Smoke")))
        }
        if ext_hits:
            continue
        if not (ROOT / hdr).with_suffix(".cpp").exists() and len(re.findall(rf"\b{re.escape(sym)}\b", stripped_by_hdr.get(hdr, ""))) >= 2:
            continue
        warnings.append(f"{hdr}: {sym}")
        if len(warnings) >= MAX_UNREFERENCED_REPORT:
            break
    return warnings


def _candidate_build_dirs() -> list[Path]:
    dirs = [ROOT / "build-ninja", ROOT / "build", SRC_ROOT / "build"]
    preset_root = SRC_ROOT / "out" / "build"
    if preset_root.is_dir():
        dirs.extend(sorted(p for p in preset_root.iterdir() if p.is_dir()))
    return dirs


def _latest_relevant_mtime(edited_files: list[str]) -> float | None:
    mtimes: list[float] = []
    for f in edited_files:
        if any(f.endswith(s) for s in TEST_RELEVANT_SUFFIXES):
            p = ROOT / f
            if p.is_file():
                mtimes.append(p.stat().st_mtime)
    return max(mtimes) if mtimes else None


def has_fresh_passing_ctest_log(edited_files: list[str]) -> bool:
    newest = _latest_relevant_mtime(edited_files)
    if newest is None:
        return False
    for bdir in _candidate_build_dirs():
        log_path = bdir / "Testing" / "Temporary" / "LastTest.log"
        if not log_path.is_file():
            continue
        try:
            if log_path.stat().st_mtime < newest:
                continue
            text = log_path.read_text(encoding="utf-8", errors="replace")
        except Exception:
            continue
        has_start = bool(re.search(r"^\d+/\d+\s+Testing:|^Start\s+\d+:", text, re.MULTILINE))
        has_pass = ("Test Passed" in text) or ("100% tests passed" in text)
        has_fail = ("Test Failed" in text) or ("***Failed" in text) or ("Errors while running CTest" in text)
        if has_start and has_pass and not has_fail:
            return True
    return False


def has_fresh_verify_stamp(edited_files: list[str]) -> bool:
    newest = _latest_relevant_mtime(edited_files)
    if newest is None:
        return False
    for bdir in _candidate_build_dirs():
        stamp_path = bdir / VERIFY_STAMP_FILENAME
        if not stamp_path.is_file():
            continue
        try:
            data = json.loads(stamp_path.read_text(encoding="utf-8"))
            if data.get("lastTestExitCode") != 0:
                continue
            ts_raw = str(data.get("lastTestTimestamp") or "")
            if not ts_raw:
                continue
            ts = datetime.datetime.fromisoformat(ts_raw.replace("Z", "+00:00")).timestamp()
            if ts < newest:
                continue
            if data.get("allTests") or data.get("testsPassed"):
                return True
        except Exception:
            continue
    return False


def _read_doc_frontmatter_status(doc_path: Path) -> str:
    try:
        head = doc_path.read_text(encoding="utf-8", errors="replace")[:2048]
    except Exception:
        return ""
    if fm := YAML_FRONTMATTER_RE.match(head):
        if sm := YAML_STATUS_RE.search(fm.group(1)):
            return sm.group(1).strip().lower()
    return ""


def _read_transcript_head_and_tail(transcript_path: str | None) -> tuple[str, str]:
    if not transcript_path or not (p := Path(transcript_path)).is_file():
        return "", ""
    try:
        size = p.stat().st_size
        with p.open("rb") as fh:
            head = fh.read(min(size, TRANSCRIPT_HEAD_BYTES)).decode("utf-8", errors="replace")
            fh.seek(max(0, size - TRANSCRIPT_TAIL_BYTES))
            tail = fh.read().decode("utf-8", errors="replace")
        return head, tail
    except Exception:
        return "", ""


def is_swarm_worker_transcript(head: str, tail: str) -> bool:
    combined = head + "\n" + tail
    if "<swarm_worker>" in head:
        return True
    has_swarm_wait = '"name":"swarm_wait"' in combined or '"name": "swarm_wait"' in combined
    has_coord_title = '"action":"title"' in combined or '"action": "title"' in combined
    return has_swarm_wait and not has_coord_title


def extract_recent_plan_context(transcript_path: str | None) -> tuple[list[str], bool, bool]:
    head, tail = _read_transcript_head_and_tail(transcript_path)
    if not head and not tail:
        return [], False, False
    docs: list[str] = []
    for match in reversed(DOCS_MD_RE.findall(tail)):
        if match in docs:
            continue
        doc_path = ROOT / match
        if not doc_path.is_file():
            continue
        if _read_doc_frontmatter_status(doc_path) in INACTIVE_DOC_STATUSES:
            continue
        docs.append(match)
        if len(docs) >= 5:
            break
    has_plan = bool(EXIT_PLAN_MODE_CALL_RE.search(tail))
    swarm_worker = is_swarm_worker_transcript(head, tail)
    return list(reversed(docs)), has_plan, swarm_worker


def format_continue_reason(
    edited_files: list[str],
    recent_docs: list[str],
    stale_tests: bool,
    unreferenced: list[str],
    use_subagent: bool,
) -> str:
    shown = edited_files[:15]
    more = len(edited_files) - len(shown)
    parts = [
        "Pre-stop verification gate (v3):",
        f"Edited code files in this wave ({len(edited_files)}): "
        + ", ".join(shown) + (f" (+{more} more)" if more > 0 else ""),
    ]
    if recent_docs:
        parts.append(f"Referenced active docs: {', '.join(recent_docs)}")
    if stale_tests:
        parts.append("Signal: code was modified after the last verified passing test artifact.")
    if unreferenced:
        parts.append("Advisory: newly added header symbols with 0 references outside own stem family:")
        parts.extend(f"- {item}" for item in unreferenced)
    if use_subagent:
        parts.extend([
            "",
            "This is a non-trivial wave. Before concluding, invoke the independent read-only auditor:",
            '- Call `invoke_subagent` with `TypeName="plan-auditor"`, `Role="Independent Plan Auditor"`.',
            "- Pass the active goal/plan, edited files list, referenced active docs, and the signals above.",
            "- Wait for its `VERDICT`. Fix any verified gaps, re-run `python -B tools/check_arch.py` and relevant `ctest` suites, then conclude.",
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
    # Always honor continuationActive before any retry loop to prevent infinite Stop continuations.
    if payload.get("continuationActive"):
        return {"decision": "allow"}

    sfile = state_file_for(payload)
    with locked_state(sfile) as state:
        entry = state.setdefault(root_key_for(payload), {})
        sync_user_input_hash(entry, payload)
        edited_files = [f for f in entry.get("editedFiles", []) if isinstance(f, str) and is_code_path(f) and (ROOT / f).exists()]
        if not edited_files:
            return {"decision": "allow"}
        last_edit_seq = int(entry.get("lastCodeEditSeq", 0))
        needs_arch = (
            int(entry.get("lastArchPassSeq", 0)) < last_edit_seq
            and any(f.startswith(("ImguiMapEditor/", "tools/")) for f in edited_files)
        )
        arch_fail_edit_seq = int(entry.get("archFailEditSeq", -1))
        arch_fail_count = int(entry.get("archFailCount", 0))

    if needs_arch and CHECK_ARCH.is_file():
        res = subprocess.run(
            [sys.executable, "-B", str(CHECK_ARCH)],
            cwd=ROOT, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30,
        )
        with locked_state(sfile) as state:
            entry = state.setdefault(root_key_for(payload), {})
            if res.returncode == 0:
                new_seq = int(entry.get("seq", 0)) + 1
                entry["seq"] = new_seq
                entry["lastArchPassSeq"] = new_seq
                entry.pop("archFailEditSeq", None)
                entry.pop("archFailCount", None)
            else:
                output = (res.stderr or res.stdout).strip()
                count = (arch_fail_count + 1) if arch_fail_edit_seq == last_edit_seq else 1
                entry["archFailEditSeq"] = last_edit_seq
                entry["archFailCount"] = count
                if count <= MAX_ARCH_RETRIES:
                    return {
                        "decision": "continue",
                        "reason": f"Architecture check (`python -B tools/check_arch.py`) failed before stopping:\n\n{output}\n\nFix these violations before finishing.",
                    }

    wave_sig, changed_lines = compute_wave_signature_and_size(edited_files)
    with locked_state(sfile) as state:
        entry = state.setdefault(root_key_for(payload), {})
        audited_after_edits = int(entry.get("lastAuditorInvokedSeq", 0)) > int(entry.get("lastCodeEditSeq", 0))
        if audited_after_edits or entry.get("lastAuditedSig") == wave_sig or int(entry.get("auditCount", 0)) >= MAX_AUDITS_PER_WAVE:
            entry["editedFiles"], entry["lastAuditedSig"] = [], wave_sig
            return {"decision": "allow"}
        last_py_test_seq = int(entry.get("lastPyTestSeq", 0))
        last_code_seq = int(entry.get("lastCodeEditSeq", 0))

    test_relevant = [f for f in edited_files if any(f.endswith(s) for s in TEST_RELEVANT_SUFFIXES)]
    py_only = bool(test_relevant) and all(f.endswith(".py") for f in test_relevant)
    stale_tests = bool(test_relevant) and not (
        (py_only and last_py_test_seq > last_code_seq)
        or has_fresh_verify_stamp(edited_files)
        or has_fresh_passing_ctest_log(edited_files)
    )
    unreferenced = find_unreferenced_new_header_symbols(edited_files)
    recent_docs, has_active_plan, is_swarm_worker = extract_recent_plan_context(payload.get("transcriptPath"))
    # Unreferenced header symbols are advisory only and never force subagent escalation.
    use_subagent = (not is_swarm_worker) and (
        len(edited_files) >= NONTRIVIAL_FILES_THRESHOLD
        or changed_lines >= NONTRIVIAL_LINES_THRESHOLD
        or has_active_plan
    )
    with locked_state(sfile) as state:
        entry = state.setdefault(root_key_for(payload), {})
        entry["lastAuditedSig"] = wave_sig
        entry["auditCount"] = int(entry.get("auditCount", 0)) + 1
    return {
        "decision": "continue",
        "reason": format_continue_reason(edited_files, recent_docs, stale_tests, unreferenced, use_subagent),
    }


def main() -> int:
    handlers = {
        "SessionStart": handle_session_start,
        "PreToolUse": handle_pre_tool_use,
        "PostToolUse": handle_post_tool_use,
        "Stop": handle_stop,
    }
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

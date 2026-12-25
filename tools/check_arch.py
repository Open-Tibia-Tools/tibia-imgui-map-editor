#!/usr/bin/env python3
"""
Deterministic architecture & repository invariant checker for Tibia ImGui Map Editor.

Used by both CI (.github/workflows/build.yml) and Antigravity hooks (.agents/hooks.json).
Enforces a strict ratchet via optional tools/arch_allowlist.json:
  - New violations always fail.
  - Resolved allowlisted violations also fail until removed from the allowlist.
  - Once all legacy debt is cleared, delete tools/arch_allowlist.json (zero exceptions).
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "ImguiMapEditor"
CMAKE = SRC / "CMakeLists.txt"
ALLOWLIST_PATH = ROOT / "tools" / "arch_allowlist.json"

MAX_FILE_LINES = 750
MAX_RULE_BYTES = 22_000  # Antigravity hard cap is 24,000 bytes
CPP_EXTS = {".h", ".hpp", ".cpp"}
IGNORED_RULE_DIRS = {".git", "ext", "build", "build-ninja", "build-release", "build-windows", "out", "vcproj"}

INCLUDE_RE = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]')
FWD_NAMESPACE_RE = re.compile(
    r'\bnamespace\s+(?:MapEditor::)?(Domain|IO|Services|Rendering|UI|Presentation|Controllers|Application|AppLogic|Brushes)\b'
)
QUALIFIED_OUTER_LAYER_RE = re.compile(
    r'\b(?:MapEditor::)?(Services|IO|Rendering|UI|Presentation|Controllers|Application|AppLogic|Brushes)::'
)
FWD_NAMESPACE_LAYER_MAP: dict[str, str] = {
    "AppLogic": "Application",
}
SAME_CONTROLLER_HEADER_MAP: dict[str, set[str]] = {
    "MapInputBrushFeedback": {"MapInputController"},
    "StartupControllerActions": {"StartupController"},
}
LINE_COMMENT_RE = re.compile(r"//.*$")
BLOCK_COMMENT_RE = re.compile(r"/\*.*?\*/", re.DOTALL)
TODO_RE = re.compile(r"\b(TODO|FIXME)\b(?!\s*\(#\d+\))")

FORBIDDEN_LAYER_EDGES: dict[str, set[str]] = {
    "Domain": {"Services", "IO", "Rendering", "UI", "Presentation", "Controllers", "Application", "Brushes"},
    "IO": {"Services"},
    "Services": {"UI", "Rendering"},
    "Rendering": {"UI", "Presentation"},
    "UI": {"Application", "Presentation"},
}

FORBIDDEN_FWD_LAYER_EDGES: dict[str, set[str]] = {
    "Domain": {"Services", "IO", "Rendering", "UI", "Presentation", "Controllers", "Application", "Brushes"},
    "IO": {"Services"},
    "Services": {"UI", "Rendering"},
    "Rendering": {"UI", "Presentation"},
    "UI": {"Application", "Presentation"},
}


def strip_comments(text: str) -> list[str]:
    without_blocks = BLOCK_COMMENT_RE.sub(lambda m: "\n" * m.group(0).count("\n"), text)
    return [LINE_COMMENT_RE.sub("", line) for line in without_blocks.splitlines()]


def iter_source_files() -> list[Path]:
    files: list[Path] = []
    for path in sorted(SRC.rglob("*")):
        if not path.is_file() or path.suffix not in CPP_EXTS:
            continue
        rel_parts = path.relative_to(SRC).parts
        if "ext" in rel_parts or "out" in rel_parts or "vcpkg_installed" in rel_parts:
            continue
        files.append(path)
    return files


def scan_repo(check_codegen: bool) -> dict[str, object]:
    forbidden_includes: list[str] = []
    rendering_imgui: list[str] = []
    glad_order: list[str] = []
    large_files: dict[str, int] = {}
    missing_cmake: list[str] = []
    hpp_files: list[str] = []
    untracked_todos: list[str] = []
    rule_size_errors: list[str] = []
    codegen_errors: list[str] = []

    cmake_text = CMAKE.read_text(encoding="utf-8", errors="replace").replace("\\", "/")

    for path in iter_source_files():
        rel = path.relative_to(SRC).as_posix()
        parts = rel.split("/")
        layer = parts[0] if len(parts) > 1 else ""
        raw = path.read_text(encoding="utf-8", errors="replace")
        raw_lines = raw.splitlines()
        line_count = len(raw_lines)

        if path.suffix == ".hpp":
            hpp_files.append(rel)

        for idx, raw_line in enumerate(raw_lines, start=1):
            if TODO_RE.search(raw_line):
                untracked_todos.append(f"{rel}:{idx} (use TODO(#issue): or resolve it)")

        if line_count > MAX_FILE_LINES:
            large_files[rel] = line_count

        if path.suffix == ".cpp" and layer != "":
            if layer != "Tests" or path.name.endswith(("Tests.cpp", "Smoke.cpp", "Test.cpp")):
                if rel not in cmake_text:
                    missing_cmake.append(rel)

        glad_line: int | None = None
        glfw_line: int | None = None
        for idx, line in enumerate(strip_comments(raw), start=1):
            if layer in FORBIDDEN_FWD_LAYER_EDGES:
                for ns_match in FWD_NAMESPACE_RE.finditer(line):
                    raw_ns = ns_match.group(1)
                    target_layer = FWD_NAMESPACE_LAYER_MAP.get(raw_ns, raw_ns)
                    if target_layer in FORBIDDEN_FWD_LAYER_EDGES[layer]:
                        forbidden_includes.append(f"{rel} -> namespace {raw_ns}")
            if layer == "Domain":
                for q_match in QUALIFIED_OUTER_LAYER_RE.finditer(line):
                    raw_ns = q_match.group(1)
                    target_layer = FWD_NAMESPACE_LAYER_MAP.get(raw_ns, raw_ns)
                    if target_layer in FORBIDDEN_LAYER_EDGES[layer]:
                        forbidden_includes.append(f"{rel} -> {raw_ns}::")
            m = INCLUDE_RE.match(line)
            if not m:
                continue
            inc = m.group(1).replace("\\", "/")
            if inc.startswith("."):
                try:
                    resolved = (path.parent / inc).resolve().relative_to(SRC.resolve()).as_posix()
                except ValueError:
                    resolved = inc
            elif "/" not in inc and (path.parent / inc).exists():
                try:
                    resolved = (path.parent / inc).resolve().relative_to(SRC.resolve()).as_posix()
                except ValueError:
                    resolved = inc
            else:
                resolved = inc
            inc_layer = resolved.split("/", 1)[0] if "/" in resolved else ""

            if inc == "glad/glad.h" and glad_line is None:
                glad_line = idx
            if inc == "GLFW/glfw3.h" and glfw_line is None:
                glfw_line = idx

            if layer == "Rendering" and (inc == "imgui.h" or inc.endswith("/imgui.h")):
                rendering_imgui.append(rel)

            if layer and resolved in {"Application.h", "Application.cpp"}:
                forbidden_includes.append(f"{rel} -> {resolved}")
                continue

            if layer in FORBIDDEN_LAYER_EDGES and inc_layer in FORBIDDEN_LAYER_EDGES[layer]:
                forbidden_includes.append(f"{rel} -> {resolved}")
                continue

            if layer == "Controllers" and inc_layer == "Controllers":
                allowed_stems = {path.stem} | SAME_CONTROLLER_HEADER_MAP.get(path.stem, set())
                if Path(resolved).stem not in allowed_stems:
                    forbidden_includes.append(f"{rel} -> {resolved}")

        if glad_line is not None and glfw_line is not None and glfw_line < glad_line:
            glad_order.append(f"{rel} (GLFW line {glfw_line} before GLAD line {glad_line})")

    for name in ("AGENTS.md", "GEMINI.md"):
        for path in sorted(ROOT.rglob(name)):
            if any(part in IGNORED_RULE_DIRS for part in path.relative_to(ROOT).parts):
                continue
            size = path.stat().st_size
            if size > MAX_RULE_BYTES:
                rel = path.relative_to(ROOT).as_posix()
                rule_size_errors.append(f"{rel}: {size} bytes (max {MAX_RULE_BYTES})")

    if check_codegen:
        gen = ROOT / "tools" / "generate_lookup_tables.py"
        res = subprocess.run([sys.executable, str(gen), "--check"], capture_output=True, text=True)
        if res.returncode != 0:
            msg = (res.stderr or res.stdout).strip()
            codegen_errors.append(msg or "generate_lookup_tables.py --check failed")

    return {
        "forbidden_includes": sorted(set(forbidden_includes)),
        "rendering_imgui": sorted(set(rendering_imgui)),
        "glad_order": sorted(set(glad_order)),
        "large_files": dict(sorted(large_files.items())),
        "missing_cmake": sorted(set(missing_cmake)),
        "hpp_files": sorted(set(hpp_files)),
        "untracked_todos": sorted(set(untracked_todos)),
        "rule_size_errors": rule_size_errors,
        "codegen_errors": codegen_errors,
    }


def load_allowlist() -> dict[str, object]:
    if not ALLOWLIST_PATH.exists():
        return {}
    return json.loads(ALLOWLIST_PATH.read_text(encoding="utf-8"))


def main() -> int:
    parser = argparse.ArgumentParser(description="Check architecture & repository invariants.")
    parser.add_argument("--no-codegen", action="store_true", help="Skip lookup table regeneration check.")
    parser.add_argument(
        "--generate-allowlist",
        action="store_true",
        help="Write current legacy violations into tools/arch_allowlist.json as a temporary baseline.",
    )
    args = parser.parse_args()

    found = scan_repo(check_codegen=not args.no_codegen)

    if args.generate_allowlist:
        baseline = {
            "_note": "Temporary legacy debt baseline. Do NOT add new entries; remove entries as Phase 4 resolves them, then delete this file.",
            "forbidden_includes": found["forbidden_includes"],
            "rendering_imgui": found["rendering_imgui"],
            "glad_order": found["glad_order"],
            "large_files": found["large_files"],
            "missing_cmake": found["missing_cmake"],
        }
        ALLOWLIST_PATH.write_text(json.dumps(baseline, indent=2) + "\n", encoding="utf-8", newline="\n")
        print(f"Wrote baseline allowlist to {ALLOWLIST_PATH.relative_to(ROOT)}")
        return 0

    allow = load_allowlist()
    errors: list[str] = []

    for key in ("rule_size_errors", "codegen_errors"):
        for item in found[key]:  # type: ignore[index]
            errors.append(f"[{key}] {item}")

    for key in ("forbidden_includes", "rendering_imgui", "glad_order", "missing_cmake", "hpp_files", "untracked_todos"):
        current_set = set(found[key])  # type: ignore[arg-type]
        allowed_set = set(allow.get(key, []))  # type: ignore[arg-type]
        for item in sorted(current_set - allowed_set):
            errors.append(f"[{key}] NEW: {item}")
        for item in sorted(allowed_set - current_set):
            errors.append(f"[{key}] STALE allowlist entry (remove it!): {item}")

    current_large: dict[str, int] = found["large_files"]  # type: ignore[assignment]
    allowed_large: dict[str, int] = allow.get("large_files", {})  # type: ignore[assignment]
    for path, lines in sorted(current_large.items()):
        if path not in allowed_large:
            errors.append(f"[large_files] NEW: {path} ({lines} lines > {MAX_FILE_LINES})")
        elif lines > allowed_large[path]:
            errors.append(f"[large_files] GREW: {path} ({lines} > allowlisted {allowed_large[path]})")
    for path in sorted(set(allowed_large) - set(current_large)):
        errors.append(f"[large_files] STALE allowlist entry (now <= {MAX_FILE_LINES}, remove it!): {path}")

    if errors:
        print(f"Architecture check FAILED ({len(errors)} issue(s)):", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        return 1

    print("OK: Architecture & repository invariants passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""
Deterministic architecture & repository invariant checker for Tibia ImGui Map Editor.

Used by both CI (.github/workflows/build.yml) and Antigravity hooks (.agents/hooks.json).
Enforces strict zero-exception repository and layer-boundary invariants.
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "ImguiMapEditor"
CMAKE = SRC / "CMakeLists.txt"

SOFT_FILE_LINES = 750
MAX_RULE_BYTES = 22_000  # Antigravity hard cap is 24,000 bytes
CPP_EXTS = {".h", ".hpp", ".cpp"}
IGNORED_RULE_DIRS = {".git", "ext", "build", "build-ninja", "build-release", "build-windows", "out", "vcproj"}

INCLUDE_RE = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]')
LAYER_NS_GROUP = r'(Domain|IO|Services|Rendering|UI|Presentation|Controllers|Application|AppLogic|Brushes)'
OUTER_LAYER_NS_GROUP = r'(Services|IO|Rendering|UI|Presentation|Controllers|Application|AppLogic|Brushes)'
FWD_NAMESPACE_RE = re.compile(
    rf'\bnamespace\s+(?:MapEditor::)?{LAYER_NS_GROUP}\b'
)
USING_NAMESPACE_RE = re.compile(
    rf'\busing\s+namespace\s+(?:::)?(?:MapEditor::)?{LAYER_NS_GROUP}\b'
)
NAMESPACE_ALIAS_RE = re.compile(
    rf'\bnamespace\s+[A-Za-z_][A-Za-z0-9_]*\s*=\s*(?:::)?(?:MapEditor::)?{LAYER_NS_GROUP}\b'
)
# Match top-level or MapEditor::-qualified layer namespaces without false-positiving
# on nested sub-namespaces such as Config::Rendering::TILE_SIZE.
QUALIFIED_OUTER_LAYER_RE = re.compile(
    rf'(?:(?<![:\w])|(?<=MapEditor::))(?:MapEditor::)?{OUTER_LAYER_NS_GROUP}::'
)
FWD_TYPE_DECL_RE = re.compile(r'\b(?:class|struct)\s+([A-Za-z_][A-Za-z0-9_]*)\s*;')
CONTROLLERS_NS_OPEN_RE = re.compile(r'\bnamespace\s+(?:MapEditor::)?Controllers\s*\{')
QUALIFIED_CONTROLLER_RE = re.compile(
    r'(?:(?<![:\w])|(?<=MapEditor::))(?:MapEditor::)?Controllers::([A-Za-z_][A-Za-z0-9_]*)'
)
FWD_NAMESPACE_LAYER_MAP: dict[str, str] = {
    "AppLogic": "Application",
}
LINE_COMMENT_RE = re.compile(r"//.*$")
BLOCK_COMMENT_RE = re.compile(r"/\*.*?\*/", re.DOTALL)
TODO_RE = re.compile(r"\b(TODO|FIXME)\b(?!\s*\(#\d+\))")
CPP_NON_CODE_RE = re.compile(
    r"//[^\n]*"
    r"|/\*[\s\S]*?\*/"
    r'|R"([^\s()\\]{0,16})\([\s\S]*?\)\1"'
    r'|"(?:\\[\s\S]|[^"\\\n])*"'
    r"|(?:(?<![0-9A-Fa-f])|(?<=\bu8))'(?:\\(?:x[0-9A-Fa-f]{1,4}|u[0-9A-Fa-f]{4}|U[0-9A-Fa-f]{8}|[0-7]{1,3}|.)|[^'\\\n])'"
)
NARROW_PATH_STRING_RE = re.compile(
    r"(?<!\.)(?:\.|->)\s*(generic_)?string\s*(?:<[^>]*>)?\s*\(\s*\)"
)

FORBIDDEN_LEGACY_INCLUDE_SUFFIXES = (
    "glad/glad.h",
    "GLFW/glfw3.h",
    "nfd.h",
    "nfd.hpp",
    "ImGuiNotify.hpp",
)
SDL_GPU_ALLOWED_LAYERS = {"Rendering", "Platform", "Tests"}
SDL_GPU_RAW_RE = re.compile(
    r"\bSDL_(?:CreateGPU|DestroyGPU|AcquireGPU|WaitAndAcquireGPU|BeginGPU|EndGPU|"
    r"SubmitGPU|WaitForGPU|ClaimWindowForGPU|ReleaseWindowFromGPU|"
    r"GetGPUSwapchain|UploadToGPU|BindGPU|PushGPU|DrawGPU|DispatchGPU)\w*"
    r"|\bSDL_GPU(?:Device|CommandBuffer|RenderPass|CopyPass|Texture|"
    r"Buffer|Sampler|GraphicsPipeline)\b"
)
LEGACY_GL_SYMBOL_RE = re.compile(r"\b(GLuint|SDL_WINDOW_OPENGL|SDL_GL_[A-Za-z0-9_]*)\b")

FORBIDDEN_LAYER_EDGES: dict[str, set[str]] = {
    "Domain": {"Services", "IO", "Rendering", "UI", "Presentation", "Controllers", "Application", "Brushes"},
    "IO": {"Services", "Rendering", "UI", "Presentation", "Controllers", "Application"},
    "Services": {"UI", "Rendering", "Presentation", "Controllers", "Application"},
    "Rendering": {"UI", "Presentation", "Controllers", "Application"},
    "UI": {"Application", "Presentation"},
}

FORBIDDEN_FWD_LAYER_EDGES: dict[str, set[str]] = {
    "Domain": {"Services", "IO", "Rendering", "UI", "Presentation", "Controllers", "Application", "Brushes"},
    "IO": {"Services", "Rendering", "UI", "Presentation", "Controllers", "Application"},
    "Services": {"UI", "Rendering", "Presentation", "Controllers", "Application"},
    "Rendering": {"UI", "Presentation", "Controllers", "Application"},
    "UI": {"Application", "Presentation"},
}


def strip_comments(text: str) -> list[str]:
    without_blocks = BLOCK_COMMENT_RE.sub(lambda m: "\n" * m.group(0).count("\n"), text)
    return [LINE_COMMENT_RE.sub("", line) for line in without_blocks.splitlines()]


def strip_comments_and_strings(text: str) -> str:
    def _replace(match: re.Match[str]) -> str:
        token = match.group(0)
        newlines = "\n" * token.count("\n")
        if token.startswith(("//", "/*")):
            return " " + newlines
        if token.startswith("'"):
            return "''" + newlines
        return '""' + newlines

    return CPP_NON_CODE_RE.sub(_replace, text)


def iter_source_files() -> list[Path]:
    files: list[Path] = []
    for path in sorted(SRC.rglob("*")):
        if not path.is_file() or path.suffix not in CPP_EXTS:
            continue
        rel_parts = path.relative_to(SRC).parts
        if (
            "ext" in rel_parts
            or "imgui" in rel_parts
            or "out" in rel_parts
            or "vcpkg_installed" in rel_parts
        ):
            continue
        files.append(path)
    return files


def iter_namespace_block_bodies(code_only: str, open_re: re.Pattern[str]) -> list[str]:
    bodies: list[str] = []
    for match in open_re.finditer(code_only):
        start = match.end()
        depth = 1
        idx = start
        length = len(code_only)
        while idx < length and depth > 0:
            ch = code_only[idx]
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
            idx += 1
        bodies.append(code_only[start : idx - 1 if depth == 0 else length])
    return bodies


def _check_layer_references(
    rel: str,
    layer: str,
    stem: str,
    code_only: str,
    controller_header_stems: set[str],
    forbidden_includes: list[str],
) -> None:
    if layer in FORBIDDEN_FWD_LAYER_EDGES:
        allowed_forbidden_fwd = FORBIDDEN_FWD_LAYER_EDGES[layer]
        for ns_match in FWD_NAMESPACE_RE.finditer(code_only):
            raw_ns = ns_match.group(1)
            target_layer = FWD_NAMESPACE_LAYER_MAP.get(raw_ns, raw_ns)
            if target_layer in allowed_forbidden_fwd:
                forbidden_includes.append(f"{rel} -> namespace {raw_ns}")

    if layer in FORBIDDEN_LAYER_EDGES:
        forbidden_targets = FORBIDDEN_LAYER_EDGES[layer]
        for q_match in QUALIFIED_OUTER_LAYER_RE.finditer(code_only):
            raw_ns = q_match.group(1)
            target_layer = FWD_NAMESPACE_LAYER_MAP.get(raw_ns, raw_ns)
            if target_layer in forbidden_targets:
                forbidden_includes.append(f"{rel} -> {raw_ns}::")
        for rx, kind in (
            (USING_NAMESPACE_RE, "using namespace"),
            (NAMESPACE_ALIAS_RE, "namespace alias"),
        ):
            for match in rx.finditer(code_only):
                raw_ns = match.group(1)
                target_layer = FWD_NAMESPACE_LAYER_MAP.get(raw_ns, raw_ns)
                if target_layer in forbidden_targets:
                    forbidden_includes.append(f"{rel} -> {kind} {raw_ns}")

    if layer == "Controllers":
        allowed_stems = {stem}
        other_controllers = controller_header_stems - allowed_stems

        for fwd_match in FWD_TYPE_DECL_RE.finditer(code_only):
            decl_name = fwd_match.group(1)
            if decl_name in other_controllers:
                forbidden_includes.append(f"{rel} -> forward decl {decl_name}")

        if other_controllers:
            other_ctrl_re = re.compile(
                r"\b(" + "|".join(re.escape(name) for name in sorted(other_controllers)) + r")\b"
            )
            for ref_match in other_ctrl_re.finditer(code_only):
                forbidden_includes.append(f"{rel} -> {ref_match.group(1)}")

        for body in iter_namespace_block_bodies(code_only, CONTROLLERS_NS_OPEN_RE):
            for fwd_match in FWD_TYPE_DECL_RE.finditer(body):
                decl_name = fwd_match.group(1)
                if decl_name in allowed_stems:
                    continue
                defined_locally = re.search(
                    rf"\b(?:class|struct)\s+{re.escape(decl_name)}\b(?:\s+final)?\s*[:{{]",
                    code_only,
                )
                if not defined_locally:
                    forbidden_includes.append(
                        f"{rel} -> namespace Controllers forward decl {decl_name}"
                    )

        for qual_match in QUALIFIED_CONTROLLER_RE.finditer(code_only):
            member_name = qual_match.group(1)
            if member_name not in allowed_stems and (
                member_name in other_controllers or member_name.endswith("Controller")
            ):
                forbidden_includes.append(f"{rel} -> Controllers::{member_name}")


def scan_repo(check_codegen: bool, check_shaders: bool = True) -> dict[str, object]:
    forbidden_includes: list[str] = []
    sdl_gpu_violations: list[str] = []
    rendering_imgui: list[str] = []
    legacy_gl_symbols: list[str] = []
    large_files: dict[str, int] = {}
    missing_cmake: list[str] = []
    hpp_files: list[str] = []
    untracked_todos: list[str] = []
    narrow_path_string: list[str] = []
    rule_size_errors: list[str] = []
    codegen_errors: list[str] = []

    cmake_raw = CMAKE.read_text(encoding="utf-8", errors="replace").replace("\\", "/")
    cmake_no_comments = "\n".join(
        re.sub(r"#.*$", "", line) for line in cmake_raw.splitlines()
    )
    controllers_dir = SRC / "Controllers"
    controller_header_stems = (
        {p.stem for p in controllers_dir.rglob("*.h") if p.is_file()}
        if controllers_dir.exists()
        else set()
    )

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

        stripped_code = strip_comments_and_strings(raw)
        for match in LEGACY_GL_SYMBOL_RE.finditer(stripped_code):
            line_no = stripped_code.count("\n", 0, match.start()) + 1
            legacy_gl_symbols.append(
                f"{rel}:{line_no} (forbidden legacy GL/SDL_GL symbol '{match.group(1)}')"
            )

        if layer not in SDL_GPU_ALLOWED_LAYERS:
            for match in SDL_GPU_RAW_RE.finditer(stripped_code):
                line_no = stripped_code.count("\n", 0, match.start()) + 1
                sdl_gpu_violations.append(
                    f"{rel}:{line_no} (raw SDL_GPU symbol '{match.group(0)}' only allowed in Rendering/, Platform/, Tests/)"
                )

        code_only = stripped_code if layer != "Tests" else ""
        if layer != "Tests":
            for match in NARROW_PATH_STRING_RE.finditer(code_only):
                line_no = code_only.count("\n", 0, match.start()) + 1
                method = "generic_string" if match.group(1) else "string"
                narrow_path_string.append(
                    f"{rel}:{line_no} (narrow .{method}(); use Utils::fromUtf8Path / Utils::toGenericUtf8Path)"
                )
            _check_layer_references(
                rel, layer, path.stem, code_only, controller_header_stems, forbidden_includes
            )

        if line_count > SOFT_FILE_LINES:
            large_files[rel] = line_count

        if path.suffix == ".cpp" and layer != "":
            if layer != "Tests" or path.name.endswith(("Tests.cpp", "Smoke.cpp", "Test.cpp")):
                if not re.search(
                    rf"(?<![A-Za-z0-9_/.-]){re.escape(rel)}(?![A-Za-z0-9_/.-])",
                    cmake_no_comments,
                ):
                    missing_cmake.append(rel)

        for line_no, line in enumerate(strip_comments(raw), start=1):
            m = INCLUDE_RE.match(line)
            if not m:
                continue
            inc = m.group(1).replace("\\", "/")
            inc_parts = inc.split("/")
            has_parent_rel = ".." in inc_parts
            if has_parent_rel:
                forbidden_includes.append(
                    f"{rel}:{line_no} -> {inc} (forbidden relative parent include)"
                )
            if inc.startswith(".") or has_parent_rel:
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

            if (
                any(
                    inc == suffix or inc.endswith("/" + suffix)
                    for suffix in FORBIDDEN_LEGACY_INCLUDE_SUFFIXES
                )
                or "ImGuiNotify" in inc
            ):
                forbidden_includes.append(f"{rel} -> {inc} (removed legacy dependency)")
                continue

            if inc == "SDL_gpu.h" or inc.endswith("/SDL_gpu.h"):
                if layer not in SDL_GPU_ALLOWED_LAYERS:
                    forbidden_includes.append(
                        f"{rel} -> {inc} (SDL_gpu.h only allowed in Rendering/, Platform/, Tests/)"
                    )
                    continue

            if layer not in SDL_GPU_ALLOWED_LAYERS:
                if inc == "SDL.h" or inc == "SDL3/SDL.h" or inc.startswith("SDL3/"):
                    forbidden_includes.append(
                        f"{rel} -> {inc} (SDL3 headers only allowed in Rendering/, Platform/, Tests/)"
                    )
                    continue

            if layer == "Rendering" and (inc == "imgui.h" or inc.endswith("/imgui.h")):
                rendering_imgui.append(rel)

            if layer and resolved in {"Application.h", "Application.cpp"}:
                forbidden_includes.append(f"{rel} -> {resolved}")
                continue

            if layer in FORBIDDEN_LAYER_EDGES and inc_layer in FORBIDDEN_LAYER_EDGES[layer]:
                forbidden_includes.append(f"{rel} -> {resolved}")
                continue

            if layer == "Controllers" and (
                resolved == "UI/Widgets" or resolved.startswith("UI/Widgets/")
            ):
                forbidden_includes.append(f"{rel} -> {resolved}")
                continue

            if layer == "Controllers" and inc_layer == "Controllers":
                if Path(resolved).stem != path.stem:
                    forbidden_includes.append(f"{rel} -> {resolved}")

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

        if check_shaders:
            shaders = ROOT / "tools" / "compile_shaders.py"
            res = subprocess.run([sys.executable, str(shaders), "--check"], capture_output=True, text=True)
            if res.returncode != 0:
                msg = (res.stderr or res.stdout).strip()
                codegen_errors.append(msg or "compile_shaders.py --check failed")

    return {
        "forbidden_includes": sorted(set(forbidden_includes)),
        "sdl_gpu_violations": sorted(set(sdl_gpu_violations)),
        "rendering_imgui": sorted(set(rendering_imgui)),
        "legacy_gl_symbols": sorted(set(legacy_gl_symbols)),
        "large_files": dict(sorted(large_files.items())),
        "missing_cmake": sorted(set(missing_cmake)),
        "hpp_files": sorted(set(hpp_files)),
        "untracked_todos": sorted(set(untracked_todos)),
        "narrow_path_string": sorted(set(narrow_path_string)),
        "rule_size_errors": rule_size_errors,
        "codegen_errors": codegen_errors,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Check architecture & repository invariants.")
    parser.add_argument("--no-codegen", action="store_true", help="Skip lookup table and shader regeneration checks.")
    parser.add_argument("--skip-shaders", action="store_true", help="Skip compile_shaders.py --check.")
    args = parser.parse_args()

    found = scan_repo(check_codegen=not args.no_codegen, check_shaders=not args.skip_shaders)
    errors: list[str] = []

    for key in (
        "rule_size_errors",
        "codegen_errors",
        "forbidden_includes",
        "sdl_gpu_violations",
        "rendering_imgui",
        "legacy_gl_symbols",
        "missing_cmake",
        "hpp_files",
        "untracked_todos",
        "narrow_path_string",
    ):
        for item in found[key]:  # type: ignore[index]
            errors.append(f"[{key}] {item}")

    warnings: list[str] = []
    current_large: dict[str, int] = found["large_files"]  # type: ignore[assignment]
    for path, lines in sorted(current_large.items()):
        warnings.append(
            f"[large_files] {path} ({lines} lines > {SOFT_FILE_LINES} soft guideline)"
        )

    if warnings:
        print(
            f"WARNING: Architecture soft guideline notice ({len(warnings)} file(s)):"
        )
        for warn in warnings:
            print(f"  - {warn}")

    if errors:
        print(f"Architecture check FAILED ({len(errors)} issue(s)):", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        return 1

    print("OK: Architecture & repository invariants passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

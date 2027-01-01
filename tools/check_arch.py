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
IGNORED_SRC_DIRS = {"ext", "imgui", "out", "vcpkg_installed", "build", "build-ninja", "build-release", "build-windows"}

INCLUDE_RE = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]')
LAYER_NS_GROUP = r'(Domain|IO|Services|Rendering|UI|Presentation|Controllers|Application|AppLogic|Brushes)'
USING_NAMESPACE_RE = re.compile(
    rf'\busing\s+namespace\s+(?:::)?(?:MapEditor::)?{LAYER_NS_GROUP}\b'
)
NAMESPACE_ALIAS_RE = re.compile(
    rf'\bnamespace\s+[A-Za-z_][A-Za-z0-9_]*\s*=\s*(?:::)?(?:MapEditor::)?{LAYER_NS_GROUP}\b'
)
# Match top-level or MapEditor::-qualified layer namespaces without false-positiving
# on nested sub-namespaces such as Config::Rendering::TILE_SIZE.
QUALIFIED_OUTER_LAYER_RE = re.compile(
    rf'(?:(?<![:\w])|(?<=MapEditor::))(?:MapEditor::)?{LAYER_NS_GROUP}::'
)
NAMESPACE_OPEN_TOKEN_RE = re.compile(
    r'(?:\binline\s+)?\bnamespace\s+((?:(?:inline\s+)?[A-Za-z_][A-Za-z0-9_]*)(?:\s*::\s*(?:inline\s+)?[A-Za-z_][A-Za-z0-9_]*)*)\s*\{'
    r'|\{'
    r'|\}'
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
FORMAT_MESSAGE_A_RE = re.compile(r"\bFormatMessageA\b")
BARE_EC_MESSAGE_RE = re.compile(
    r"(?:\b(?:[A-Za-z0-9_]*_)?ec\b|\bstd::generic_category\s*\(\s*\))\s*\.\s*message\s*\("
)
READ_STRING_TO_PATH_RE = re.compile(
    r"\bset(?:Client|CustomItemsDb|CustomItemsXml)Path\s*\(\s*readString\b"
)
RESOLVE_VERSION_DATA_DIR_CALL_RE = re.compile(
    r"(?:\.|->)\s*resolveVersionDataDir\s*\("
)
STRING_EXPR_RE = re.compile(
    r"(?:\.|->)\s*(?:c_str|data|generic_string|string|getDataDirectory)\s*\("
    r"|(?:\.|->)\s*data_directory\b"
    r"|\bstd::(?:string|string_view)\s*\("
    r"|\breadString\s*\("
)
SAFE_PATH_ARG_PREFIX_RE = re.compile(
    r"^(?:(?:MapEditor::)?Utils::toUtf8Path\s*\("
    r"|(?:std::filesystem|fs)::path\s*[\(\{]"
    r"|std::u8string\b"
    r"|u8\""
    r"|\{\s*\})"
)
NARROW_STR_LITERAL_RE = re.compile(
    r'^"(?:\\.|[^"\\])*"$|^R"([^\s()\\]{0,16})\([\s\S]*?\)\1"$'
)
BARE_IDENT_ARG_RE = re.compile(r"^\*?\s*([A-Za-z_][A-Za-z0-9_]*)$")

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

ALL_OUTER_LAYERS: set[str] = {
    "Domain",
    "IO",
    "Services",
    "Rendering",
    "UI",
    "Presentation",
    "Controllers",
    "Application",
    "Brushes",
}

FORBIDDEN_LAYER_EDGES: dict[str, set[str]] = {
    "Core": set(ALL_OUTER_LAYERS),
    "Domain": {"Services", "IO", "Rendering", "UI", "Presentation", "Controllers", "Application", "Brushes"},
    "IO": {"Services", "Rendering", "UI", "Presentation", "Controllers", "Application"},
    "Platform": {"UI", "Presentation", "Controllers", "Application", "Services", "Brushes"},
    "Brushes": {"UI", "Presentation", "Controllers", "Application", "Rendering", "Platform"},
    "Services": {"UI", "Rendering", "Presentation", "Controllers", "Application"},
    "Rendering": {"UI", "Presentation", "Controllers", "Application"},
    "UI": {"Application", "Presentation"},
    "Presentation": {"Application"},
}

FORBIDDEN_FWD_LAYER_EDGES: dict[str, set[str]] = FORBIDDEN_LAYER_EDGES

# Frozen pre-branch ratchet for legacy Core/ dependency-inversion headers that
# forward-declare outer-layer types (never #include, `using namespace`, or alias).
# Do NOT add new entries: all new Core/ contracts (e.g. Core/Feedback/, Core/Jobs/)
# must maintain 100% strict zero-outer-layer isolation.
PRE_EXISTING_CORE_FWD_ALLOWLIST: dict[str, set[str]] = {
    "Core/BrushId.h": {"Brushes"},
    "Core/BrushModeKey.h": {"Application"},
    "Core/OutfitColors.h": {"Rendering"},
    "Core/IActiveSessionProvider.h": {"Services"},
    "Core/ICanvasModeService.h": {"Brushes", "Domain"},
    "Core/IMapBrushFeedbackCoordinator.h": {"Brushes", "Domain", "Services"},
    "Core/IMapDocumentView.h": {"Brushes", "Domain", "Services"},
    "Core/IMapInputHandler.h": {"Domain", "Services"},
    "Core/ISessionHistoryView.h": {"Domain", "Services"},
    "Core/ISessionPasteView.h": {"Domain"},
    "Core/ISessionUiState.h": {"Domain", "Services"},
    "Core/IStartupMapOperations.h": {"Domain"},
    "Core/TeleportPreviewTypes.h": {"Domain"},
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
        if any(part in IGNORED_SRC_DIRS for part in rel_parts):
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


def strip_comments_preserving_strings(text: str) -> str:
    def _replace(match: re.Match[str]) -> str:
        token = match.group(0)
        if token.startswith(("//", "/*")):
            return " " + ("\n" * token.count("\n"))
        return token

    return CPP_NON_CODE_RE.sub(_replace, text)


def _extract_balanced_call_arg(text: str, open_paren_end: int) -> str:
    depth = 1
    idx = open_paren_end
    length = len(text)
    in_str = False
    in_char = False
    escaped = False
    while idx < length and depth > 0:
        ch = text[idx]
        if in_str:
            if escaped:
                escaped = False
            elif ch == "\\":
                escaped = True
            elif ch == '"':
                in_str = False
        elif in_char:
            if escaped:
                escaped = False
            elif ch == "\\":
                escaped = True
            elif ch == "'":
                in_char = False
        else:
            if ch == '"':
                in_str = True
            elif ch == "'":
                in_char = True
            elif ch == "(":
                depth += 1
            elif ch == ")":
                depth -= 1
                if depth == 0:
                    return text[open_paren_end:idx].strip()
        idx += 1
    return text[open_paren_end:].strip()


def _check_resolve_version_data_dir(
    raw_no_comments: str,
    code_only: str,
    rel: str,
    utf8_path_violations: list[str],
) -> None:
    for match in RESOLVE_VERSION_DATA_DIR_CALL_RE.finditer(raw_no_comments):
        arg = _extract_balanced_call_arg(raw_no_comments, match.end())
        if not arg or SAFE_PATH_ARG_PREFIX_RE.match(arg):
            continue
        line_no = raw_no_comments.count("\n", 0, match.start()) + 1
        if NARROW_STR_LITERAL_RE.match(arg):
            has_non_ascii = any(ord(ch) >= 128 for ch in arg) or bool(
                re.search(r"\\(?:x[0-9A-Fa-f]|u[0-9A-Fa-f]{4}|U[0-9A-Fa-f]{8})", arg)
            )
            if has_non_ascii:
                utf8_path_violations.append(
                    f"{rel}:{line_no} (wrap non-ASCII string literal in Utils::toUtf8Path(...) or u8\"...\" when calling resolveVersionDataDir)"
                )
            continue
        if STRING_EXPR_RE.search(arg):
            utf8_path_violations.append(
                f"{rel}:{line_no} (wrap string argument in Utils::toUtf8Path(...) when calling resolveVersionDataDir)"
            )
            continue
        ident_match = BARE_IDENT_ARG_RE.match(arg)
        if ident_match:
            ident = ident_match.group(1)
            string_decl_re = re.compile(
                rf"(?:\bstd::(?:string|string_view)\b"
                rf"|\bstd::optional\s*<\s*std::(?:string|string_view)\s*>"
                rf"|\bchar\s*\*)"
                rf"\s*(?:const\s*)?[&*]?\s*\b{re.escape(ident)}\b"
            )
            if string_decl_re.search(code_only):
                utf8_path_violations.append(
                    f"{rel}:{line_no} (wrap string variable '{ident}' in Utils::toUtf8Path(...) when calling resolveVersionDataDir)"
                )


def iter_declared_layer_namespaces(code_only: str) -> list[str]:
    """Return top-level layer namespace tokens declared in code_only, ignoring
    nested sub-namespaces like MapEditor::Config::Rendering."""
    found: list[str] = []
    brace_stack: list[list[str] | None] = []
    for match in NAMESPACE_OPEN_TOKEN_RE.finditer(code_only):
        ns_spec = match.group(1)
        if ns_spec is not None:
            parts = [
                re.sub(r"^inline\s+", "", part.strip())
                for part in ns_spec.split("::")
                if part.strip()
            ]
            enclosing: list[str] = []
            for frame in brace_stack:
                if frame:
                    enclosing.extend(frame)
            full_parts = enclosing + parts
            brace_stack.append(parts)
            if not full_parts:
                continue
            top = full_parts[1] if (full_parts[0] == "MapEditor" and len(full_parts) >= 2) else full_parts[0]
            if top in ALL_OUTER_LAYERS or top in FWD_NAMESPACE_LAYER_MAP:
                found.append(top)
        elif match.group(0) == "{":
            brace_stack.append(None)
        elif brace_stack:
            brace_stack.pop()
    return found


def _check_layer_references(
    rel: str,
    layer: str,
    stem: str,
    code_only: str,
    controller_header_stems: set[str],
    forbidden_includes: list[str],
) -> None:
    core_fwd_allow = PRE_EXISTING_CORE_FWD_ALLOWLIST.get(rel, set()) if layer == "Core" else set()

    if layer in FORBIDDEN_FWD_LAYER_EDGES:
        allowed_forbidden_fwd = FORBIDDEN_FWD_LAYER_EDGES[layer]
        for raw_ns in iter_declared_layer_namespaces(code_only):
            target_layer = FWD_NAMESPACE_LAYER_MAP.get(raw_ns, raw_ns)
            if target_layer in allowed_forbidden_fwd and target_layer not in core_fwd_allow:
                forbidden_includes.append(f"{rel} -> namespace {raw_ns}")

    if layer in FORBIDDEN_LAYER_EDGES:
        forbidden_targets = FORBIDDEN_LAYER_EDGES[layer]
        fwd_declared_types = (
            {
                m.group(1)
                for m in re.finditer(
                    r"\b(?:class|struct|enum(?:\s+(?:class|struct))?)\s+([A-Za-z_][A-Za-z0-9_]*)\s*(?::[^;{]+)?;",
                    code_only,
                )
            }
            if core_fwd_allow
            else set()
        )
        for q_match in QUALIFIED_OUTER_LAYER_RE.finditer(code_only):
            raw_ns = q_match.group(1)
            target_layer = FWD_NAMESPACE_LAYER_MAP.get(raw_ns, raw_ns)
            if target_layer in forbidden_targets:
                if target_layer in core_fwd_allow:
                    prefix = code_only[max(0, q_match.start() - 32):q_match.start()]
                    if re.search(r"\bnamespace\s+(?:inline\s+)?$", prefix):
                        continue
                    tail = code_only[q_match.end():]
                    sym_match = re.match(
                        r"(?:[A-Za-z_][A-Za-z0-9_]*::)*([A-Za-z_][A-Za-z0-9_]*)",
                        tail,
                    )
                    if sym_match and sym_match.group(1) in fwd_declared_types:
                        continue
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


def scan_repo(
    check_codegen: bool,
    check_shaders: bool = True,
    check_docs: bool = True,
) -> dict[str, object]:
    forbidden_includes: list[str] = []
    sdl_gpu_violations: list[str] = []
    rendering_imgui: list[str] = []
    legacy_gl_symbols: list[str] = []
    large_files: dict[str, int] = {}
    missing_cmake: list[str] = []
    hpp_files: list[str] = []
    untracked_todos: list[str] = []
    narrow_path_string: list[str] = []
    utf8_path_violations: list[str] = []
    rule_size_errors: list[str] = []
    codegen_errors: list[str] = []
    docs_errors: list[str] = []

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
            for match in FORMAT_MESSAGE_A_RE.finditer(code_only):
                line_no = code_only.count("\n", 0, match.start()) + 1
                utf8_path_violations.append(
                    f"{rel}:{line_no} (use FormatMessageW + WideCharToMultiByte(CP_UTF8) instead of FormatMessageA)"
                )
            if rel != "Utils/PathUtf8.cpp":
                for match in BARE_EC_MESSAGE_RE.finditer(code_only):
                    line_no = code_only.count("\n", 0, match.start()) + 1
                    utf8_path_violations.append(
                        f"{rel}:{line_no} (use Utils::formatErrorCode(ec) instead of narrow ec.message())"
                    )
            for match in READ_STRING_TO_PATH_RE.finditer(code_only):
                line_no = code_only.count("\n", 0, match.start()) + 1
                utf8_path_violations.append(
                    f"{rel}:{line_no} (wrap readString(...) in Utils::toUtf8Path(...) before passing to path setter)"
                )
            if "resolveVersionDataDir" in code_only:
                _check_resolve_version_data_dir(
                    strip_comments_preserving_strings(raw),
                    code_only,
                    rel,
                    utf8_path_violations,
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

        docs_script = ROOT / "tools" / "check_docs.py"
        if check_docs and docs_script.is_file():
            res = subprocess.run([sys.executable, "-B", str(docs_script)], cwd=ROOT, capture_output=True, text=True)
            if res.returncode != 0:
                msg = (res.stderr or res.stdout).strip()
                docs_errors.append(msg or "check_docs.py failed")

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
        "utf8_path_violations": sorted(set(utf8_path_violations)),
        "rule_size_errors": rule_size_errors,
        "codegen_errors": codegen_errors,
        "docs_errors": docs_errors,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Check architecture & repository invariants.")
    parser.add_argument("--no-codegen", action="store_true", help="Skip lookup table, shader, and docs checks.")
    parser.add_argument("--skip-shaders", action="store_true", help="Skip compile_shaders.py --check.")
    parser.add_argument("--skip-docs", action="store_true", help="Skip tools/check_docs.py.")
    args = parser.parse_args()

    found = scan_repo(
        check_codegen=not args.no_codegen,
        check_shaders=not args.skip_shaders,
        check_docs=not args.skip_docs,
    )
    errors: list[str] = []

    for key in (
        "rule_size_errors",
        "codegen_errors",
        "docs_errors",
        "forbidden_includes",
        "sdl_gpu_violations",
        "rendering_imgui",
        "legacy_gl_symbols",
        "missing_cmake",
        "hpp_files",
        "untracked_todos",
        "narrow_path_string",
        "utf8_path_violations",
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

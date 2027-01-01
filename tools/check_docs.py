#!/usr/bin/env python3
"""Fast stdlib-only documentation hygiene & path-integrity checker for TIME."""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DOCS_DIR = ROOT / "docs"
ARCHIVE_DIR = DOCS_DIR / "archive"

VALID_STATUSES = {"active", "draft", "superseded", "archived"}
REQUIRED_FRONTMATTER_KEYS = ("status", "doc_kind", "owner", "last_verified_commit")
ALLOW_STALE_MARKER = "check_docs: allow-stale-tokens"

# Repo-relative paths in backticks or markdown links starting with tracked roots.
PATH_RE = re.compile(
    r"(?<![A-Za-z0-9_./:-])((?:ImguiMapEditor|tools|\.agents)/[A-Za-z0-9_./<>*{},-]+)"
)
TRAIL_STRIP = ".,;:)`'\"]"

STALE_TOKEN_RULES: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("OpenGL", re.compile(r"\bOpenGL\b", re.IGNORECASE)),
    ("GLFW", re.compile(r"\bGLFW\b", re.IGNORECASE)),
    ("glad.h", re.compile(r"\bglad\.h\b", re.IGNORECASE)),
    ("ImGuiNotify", re.compile(r"\bImGuiNotify\b")),
    ("glBufferSubData", re.compile(r"\bglBufferSubData\b")),
    ("-LE gl", re.compile(r"-LE\s+gl\b")),
    ("clients_templates.json", re.compile(r"\bclients_templates\.json\b")),
    ("<= 500", re.compile(r"(?:<=|≤)\s*500\b")),
    ("500-line", re.compile(r"\b500[- ]line\b", re.IGNORECASE)),
    ("OtbmVersion::V6", re.compile(r"\bOtbmVersion::V6\b")),
    ("use_attribute_map", re.compile(r"\buse_attribute_map\b")),
)

MACHINE_PATH_RULES: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("E:\\Github", re.compile(r"[Ee]:[\\/]+[Gg]ithub")),
    ("C:\\Users\\", re.compile(r"[Cc]:[\\/]+[Uu]sers[\\/]")),
)

# Clear placeholder examples commonly used in templates/skills.
PLACEHOLDER_FILENAMES = {
    "MyDialog.h",
    "MyDialog.cpp",
    "Foo.h",
    "Foo.cpp",
    "Foo2.cpp",
    "FooOps2.cpp",
    "WidgetImpl.cpp",
}


def is_under(path: Path, parent: Path) -> bool:
    try:
        path.resolve().relative_to(parent.resolve())
        return True
    except ValueError:
        return False


def parse_frontmatter(text: str) -> dict[str, str] | None:
    lines = text.splitlines()
    if not lines or lines[0].strip() != "---":
        return None
    data: dict[str, str] = {}
    for idx in range(1, len(lines)):
        line = lines[idx]
        if line.strip() == "---":
            return data
        if ":" in line and not line.startswith((" ", "\t", "-")):
            key, val = line.split(":", 1)
            data[key.strip()] = val.strip().strip('"').strip("'")
    return None


def iter_doc_files() -> list[Path]:
    result: list[Path] = []
    if DOCS_DIR.is_dir():
        for p in sorted(DOCS_DIR.rglob("*.md")):
            if not is_under(p, ARCHIVE_DIR):
                result.append(p)
    return result


def iter_path_checked_files() -> list[Path]:
    files: list[Path] = []
    for rel in ("README.md", "AGENTS.md"):
        p = ROOT / rel
        if p.is_file():
            files.append(p)
    imgui_dir = ROOT / "ImguiMapEditor"
    if imgui_dir.is_dir():
        for p in sorted(imgui_dir.rglob("AGENTS.md")):
            if not any(part in {"ext", "build", "build-ninja", "out", "vcproj"} for part in p.parts):
                files.append(p)
    agents_dir = ROOT / ".agents"
    if agents_dir.is_dir():
        files.extend(sorted(agents_dir.rglob("*.md")))
    files.extend(iter_doc_files())
    # Deduplicate preserving order
    seen: set[Path] = set()
    unique: list[Path] = []
    for p in files:
        rp = p.resolve()
        if rp not in seen:
            seen.add(rp)
            unique.append(p)
    return unique


def iter_stale_checked_files() -> list[Path]:
    files: list[Path] = []
    readme = ROOT / "README.md"
    if readme.is_file():
        files.append(readme)
    files.extend(iter_doc_files())
    return files


def check_frontmatter(path: Path, errors: list[str]) -> None:
    rel = path.relative_to(ROOT).as_posix()
    text = path.read_text(encoding="utf-8", errors="replace")
    fm = parse_frontmatter(text)
    if fm is None:
        errors.append(f"[frontmatter] {rel}: missing leading YAML frontmatter block")
        return
    for key in REQUIRED_FRONTMATTER_KEYS:
        if not fm.get(key):
            errors.append(f"[frontmatter] {rel}: missing required key '{key}'")
    status = fm.get("status", "")
    if status and status not in VALID_STATUSES:
        errors.append(
            f"[frontmatter] {rel}: invalid status '{status}' (expected {sorted(VALID_STATUSES)})"
        )
    if status in {"superseded", "archived"} and not fm.get("superseded_by"):
        errors.append(
            f"[frontmatter] {rel}: status '{status}' requires 'superseded_by'"
        )


def is_template_or_glob(raw: str) -> bool:
    return any(ch in raw for ch in ("*", "<", ">", "{", "}")) or "..." in raw or raw.endswith("/.")


def check_paths(path: Path, errors: list[str]) -> None:
    rel = path.relative_to(ROOT).as_posix()
    text = path.read_text(encoding="utf-8", errors="replace")
    # Check both inline backtick spans and markdown link targets on every line.
    for lineno, line in enumerate(text.splitlines(), start=1):
        if ALLOW_STALE_MARKER in line:
            continue
        for match in PATH_RE.finditer(line):
            raw = match.group(1).rstrip(TRAIL_STRIP)
            # Strip trailing :line or #L123 suffixes.
            raw = re.sub(r"(?:#L\d+(?:-L?\d+)?|:\d+(?:-\d+)?)$", "", raw)
            if not raw or is_template_or_glob(raw):
                continue
            if raw.endswith("/"):
                # Directory path
                if not (ROOT / raw).exists():
                    errors.append(f"[dead-path] {rel}:{lineno}: {raw}")
                continue
            if "/" in raw and Path(raw).name in PLACEHOLDER_FILENAMES:
                continue
            # Ignore shorthand pairs like Foo.h/.cpp where trailing token is just /.cpp
            if raw.endswith(".h/.cpp") or raw.endswith(".cpp/.h"):
                stem = raw.rsplit(".", 1)[0].rsplit("/", 1)[0]
                if not (ROOT / stem).exists():
                    errors.append(f"[dead-path] {rel}:{lineno}: {raw}")
                continue
            # Only enforce paths that look like concrete files with extension or known dirs.
            target = ROOT / raw
            if not target.exists():
                errors.append(f"[dead-path] {rel}:{lineno}: {raw}")


def check_stale_tokens(path: Path, errors: list[str]) -> None:
    rel = path.relative_to(ROOT).as_posix()
    text = path.read_text(encoding="utf-8", errors="replace")
    for lineno, line in enumerate(text.splitlines(), start=1):
        if ALLOW_STALE_MARKER in line:
            continue
        for label, rx in STALE_TOKEN_RULES:
            if rx.search(line):
                errors.append(f"[stale-token] {rel}:{lineno}: forbidden token '{label}'")
        for label, rx in MACHINE_PATH_RULES:
            if rx.search(line):
                errors.append(f"[machine-path] {rel}:{lineno}: hardcoded path '{label}'")


def main() -> int:
    errors: list[str] = []

    for doc in iter_doc_files():
        check_frontmatter(doc, errors)

    for p in iter_path_checked_files():
        check_paths(p, errors)

    for p in iter_stale_checked_files():
        check_stale_tokens(p, errors)

    if errors:
        for err in errors:
            print(err)
        print(f"check_docs.py FAILED: {len(errors)} issue(s).")
        return 1

    print(
        f"check_docs.py OK: {len(iter_doc_files())} active docs, "
        f"{len(iter_path_checked_files())} path-checked files, 0 issues."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

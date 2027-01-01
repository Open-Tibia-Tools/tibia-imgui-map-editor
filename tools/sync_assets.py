#!/usr/bin/env python3
"""Fast incremental runtime asset sync for Tibia Map Editor.

Syncs bundled data, authoritative templates/shaders/fonts, and UI assets into
the build output directory while preserving file mtimes (shutil.copy2) and
skipping unchanged files via os.scandir stat caches. Never deletes runtime
user-writable files in the destination directory.
"""

from __future__ import annotations

import argparse
import fnmatch
import os
import shutil
from pathlib import Path

MTIME_TOLERANCE_NS = 2_000_000
DATA_EXCLUDE_PATTERNS = (
    "clients_saved.*",
    "clients_templates.json",
    "hotkeys.json",
)


def is_excluded_data_name(name: str) -> bool:
    candidate = name.lower() if os.name == "nt" else name
    for pattern in DATA_EXCLUDE_PATTERNS:
        if fnmatch.fnmatchcase(candidate, pattern):
            return True
    return False


def scan_dst_stats(dst_dir: Path) -> dict[str, tuple[int, int]]:
    stats: dict[str, tuple[int, int]] = {}
    if not dst_dir.is_dir():
        return stats
    with os.scandir(dst_dir) as it:
        for entry in it:
            try:
                if entry.is_file(follow_symlinks=False):
                    st = entry.stat(follow_symlinks=False)
                    stats[entry.name] = (st.st_size, st.st_mtime_ns)
            except OSError:
                continue
    return stats


def copy_if_changed(
    src_file: Path,
    dst_file: Path,
    src_size: int,
    src_mtime_ns: int,
    dst_stats: dict[str, tuple[int, int]] | None = None,
) -> bool:
    if dst_stats is not None:
        existing = dst_stats.get(dst_file.name)
        if existing is not None:
            dst_size, dst_mtime_ns = existing
            if dst_size == src_size and abs(src_mtime_ns - dst_mtime_ns) <= MTIME_TOLERANCE_NS:
                return False
    else:
        try:
            st = os.stat(dst_file, follow_symlinks=False)
            if st.st_size == src_size and abs(src_mtime_ns - st.st_mtime_ns) <= MTIME_TOLERANCE_NS:
                return False
        except OSError:
            pass

    shutil.copy2(src_file, dst_file)
    return True


def sync_tree(
    src_root: Path,
    dst_root: Path,
    *,
    exclude_data: bool = False,
    skip_root_names: frozenset[str] = frozenset(),
) -> int:
    if not src_root.is_dir():
        return 0

    copied = 0
    stack: list[tuple[Path, Path, bool]] = [(src_root, dst_root, True)]
    while stack:
        cur_src, cur_dst, is_root = stack.pop()
        os.makedirs(cur_dst, exist_ok=True)
        dst_stats = scan_dst_stats(cur_dst)

        with os.scandir(cur_src) as it:
            for entry in it:
                name = entry.name
                if exclude_data and is_excluded_data_name(name):
                    continue
                if is_root and name in skip_root_names:
                    continue
                if entry.is_dir(follow_symlinks=False):
                    stack.append((cur_src / name, cur_dst / name, False))
                elif entry.is_file(follow_symlinks=False):
                    st = entry.stat(follow_symlinks=False)
                    if copy_if_changed(
                        cur_src / name,
                        cur_dst / name,
                        st.st_size,
                        st.st_mtime_ns,
                        dst_stats,
                    ):
                        copied += 1
    return copied


def sync_single_file(src_file: Path, dst_file: Path) -> int:
    if not src_file.is_file():
        return 0
    os.makedirs(dst_file.parent, exist_ok=True)
    st = os.stat(src_file, follow_symlinks=False)
    return 1 if copy_if_changed(src_file, dst_file, st.st_size, st.st_mtime_ns) else 0


def touch_stamp(stamp_path: Path) -> None:
    os.makedirs(stamp_path.parent, exist_ok=True)
    stamp_path.touch()


def main() -> int:
    parser = argparse.ArgumentParser(description="Incrementally sync Tibia Map Editor runtime assets.")
    parser.add_argument("--src-dir", required=True, type=Path, help="Path to ImguiMapEditor source directory.")
    parser.add_argument("--dst-dir", required=True, type=Path, help="Destination executable output directory.")
    parser.add_argument("--stamp", type=Path, help="Optional stamp file to touch on completion.")
    parser.add_argument("--data-dir", type=Path, help="Optional override for repository data/ directory.")
    parser.add_argument("--assets-dir", type=Path, help="Optional override for repository assets/ directory.")
    args = parser.parse_args()

    src_dir: Path = args.src_dir
    dst_dir: Path = args.dst_dir
    repo_root = src_dir.parent
    data_dir: Path = args.data_dir if args.data_dir is not None else repo_root / "data"
    assets_dir: Path = args.assets_dir if args.assets_dir is not None else repo_root / "assets"

    copied = 0
    # (a) <repo>/data -> <dst>/data (excluding user-writable config & authoritative overrides)
    if data_dir.is_dir():
        copied += sync_tree(
            data_dir,
            dst_dir / "data",
            exclude_data=True,
            skip_root_names=frozenset({"clients_templates.toml"}),
        )

    # (b) authoritative clients_templates.toml
    copied += sync_single_file(
        src_dir / "clients_templates.toml",
        dst_dir / "data" / "clients_templates.toml",
    )

    # (c) shaders -> <dst>/data/shaders
    copied += sync_tree(src_dir / "shaders", dst_dir / "data" / "shaders")

    # (d) FontAwesome font -> <dst>/data/fonts/fa-solid-900.ttf
    copied += sync_single_file(
        src_dir / "ext" / "fontawesome6" / "fa-solid-900.ttf",
        dst_dir / "data" / "fonts" / "fa-solid-900.ttf",
    )

    # (e) <repo>/assets -> <dst>/assets
    if assets_dir.is_dir():
        copied += sync_tree(assets_dir, dst_dir / "assets")

    if args.stamp is not None:
        touch_stamp(args.stamp)

    if copied > 0:
        print(f"sync_assets.py: copied {copied} file(s).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

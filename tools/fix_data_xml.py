#!/usr/bin/env python3
"""
Lossless XML fixer for bundled Tibia data packs under data/.

Fixes known upstream XML defects in tilesets, items, and brushes without
re-serializing XML trees (preserving comments, text notes, indentation,
attribute order, XML declarations, and original CRLF/LF line endings).

Usage:
  python tools/fix_data_xml.py --check
  python tools/fix_data_xml.py --write
"""

from __future__ import annotations

import argparse
import re
import sys
import xml.etree.ElementTree as ET
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_DATA_DIR = ROOT / "data"
IGNORED_DATA_DIRS = {"fonts", "shaders"}

# Regex helpers for surgical edits
TILESET_OPEN_RE = re.compile(r"<tileset\b([^>]*)>")
ATTR_RE = re.compile(r"""(\b[A-Za-z0-9_:-]+)\s*=\s*(?:"([^"]*)"|'([^']*)')""")
ITE_TAG_RE = re.compile(r"<ite(?=\s)")
BRUSH_ITEM_ONLY_RE = re.compile(
    r"""<brush\b([^>]*\bitem\s*=\s*(["'])(\d+)\2[^>]*)/>"""
)
ITEM_TAG_LINE_RE = re.compile(
    r"""^([ \t]*)<item\b([^>]*?)(/?)>[ \t]*$"""
)
BRUSH_BLOCK_RE = re.compile(
    r"""(<brush\b[^>]*?)(/>|>.*?</brush>)""",
    re.DOTALL | re.IGNORECASE,
)
OPEN_TAG_NAME_RE = re.compile(r"<([A-Za-z0-9_:-]+)\b")


def detect_newline(raw_bytes: bytes) -> str:
    return "\r\n" if b"\r\n" in raw_bytes else "\n"


def get_attrs(attr_text: str) -> dict[str, tuple[str, str]]:
    """Return {attr_name_lower: (original_name, value)}."""
    out: dict[str, tuple[str, str]] = {}
    for m in ATTR_RE.finditer(attr_text):
        val = m.group(2) if m.group(2) is not None else m.group(3)
        out[m.group(1).lower()] = (m.group(1), val)
    return out


def replace_attr_value(tag_text: str, attr_name: str, new_value: str) -> str:
    pattern = re.compile(
        rf"""(\b{re.escape(attr_name)}\s*=\s*)(?:"([^"]*)"|'([^']*)')""",
        re.IGNORECASE,
    )

    def _repl(m: re.Match[str]) -> str:
        quote = '"' if m.group(2) is not None else "'"
        return f"{m.group(1)}{quote}{new_value}{quote}"

    return pattern.sub(_repl, tag_text, count=1)


def is_single_duplicate_digit_typo(bad_id: str, target_id: str) -> bool:
    """True if deleting one digit of a repeated adjacent digit pair yields target_id."""
    if len(bad_id) != len(target_id) + 1:
        return False
    for idx in range(len(bad_id) - 1):
        if bad_id[idx] == bad_id[idx + 1]:
            if bad_id[:idx] + bad_id[idx + 1 :] == target_id:
                return True
    return False


def fix_tileset_xml(path: Path, text: str, nl: str, counts: Counter[str]) -> str:
    # 1. Unnamed <tileset>
    def fix_tileset_open(m: re.Match[str]) -> str:
        attrs = get_attrs(m.group(1))
        name_entry = attrs.get("name")
        if name_entry is None:
            counts["tileset_unnamed"] += 1
            return f'<tileset name="Unnamed {path.stem}"{m.group(1)}>'
        if not name_entry[1].strip():
            counts["tileset_unnamed"] += 1
            return replace_attr_value(m.group(0), name_entry[0], f"Unnamed {path.stem}")
        return m.group(0)

    text = TILESET_OPEN_RE.sub(fix_tileset_open, text, count=1)

    is_raw_borders = (
        path.name.lower() == "borders.xml"
        and path.parent.name.lower() == "raw"
    )

    lines = text.split(nl)
    out_lines: list[str] = []

    for line in lines:
        cur = line

        # 2. <ite ... /> -> <item ... />
        if ITE_TAG_RE.search(cur):
            cur = ITE_TAG_RE.sub("<item", cur)
            counts["tileset_typo_ite_tag"] += 1

        # 3. <brush item="ID" /> (without name) -> <item id="ID" />
        m_bi = BRUSH_ITEM_ONLY_RE.search(cur)
        if m_bi:
            attrs = get_attrs(m_bi.group(1))
            if "name" not in attrs:
                item_id = m_bi.group(3)
                cur = (
                    cur[: m_bi.start()]
                    + f'<item id="{item_id}" />'
                    + cur[m_bi.end() :]
                )
                counts["tileset_brush_item_to_item"] += 1

        # 4-6. Inspect <item ... /> lines
        m_item = ITEM_TAG_LINE_RE.match(cur)
        if m_item:
            indent, attr_text, self_close = m_item.groups()
            attrs = get_attrs(attr_text)

            # 4. toid1="Y" -> toid="Y"
            if "toid1" in attrs and "toid" not in attrs:
                orig_attr = attrs["toid1"][0]
                cur = re.sub(
                    rf"\b{re.escape(orig_attr)}(?=\s*=)",
                    "toid",
                    cur,
                    count=1,
                )
                counts["tileset_typo_toid1"] += 1
                m_item = ITEM_TAG_LINE_RE.match(cur)
                assert m_item is not None
                indent, attr_text, self_close = m_item.groups()
                attrs = get_attrs(attr_text)

            # 5. <item id="X" toid="Y" /> -> <item fromid="X" toid="Y" />
            if "id" in attrs and "toid" in attrs and "fromid" not in attrs:
                orig_id_attr = attrs["id"][0]
                cur = re.sub(
                    rf"\b{re.escape(orig_id_attr)}(?=\s*=)",
                    "fromid",
                    cur,
                    count=1,
                )
                counts["tileset_id_toid_to_fromid"] += 1
                m_item = ITEM_TAG_LINE_RE.match(cur)
                assert m_item is not None
                indent, attr_text, self_close = m_item.groups()
                attrs = get_attrs(attr_text)

            # 6. Inverted fromid > toid
            if "fromid" in attrs and "toid" in attrs:
                f_raw = attrs["fromid"][1].strip()
                t_raw = attrs["toid"][1].strip()
                if f_raw.isdigit() and t_raw.isdigit():
                    fid = int(f_raw)
                    tid = int(t_raw)
                    if fid > tid:
                        if is_raw_borders and fid == 4514 and tid == 4225:
                            cur = replace_attr_value(cur, attrs["toid"][0], "4525")
                            counts["tileset_borders_4514_4225_typo"] += 1
                        elif fid >= 1000 and tid < 100:
                            cur = f'{indent}<item id="{fid}" />'
                            counts["tileset_truncated_toid"] += 1
                        elif (fid - tid) <= 250:
                            # Swap fromid and toid safely via temporary sentinel
                            swapped = replace_attr_value(
                                cur, attrs["fromid"][0], "__SWAP_FROM__"
                            )
                            swapped = replace_attr_value(
                                swapped, attrs["toid"][0], str(fid)
                            )
                            cur = swapped.replace("__SWAP_FROM__", str(tid), 1)
                            counts["tileset_inverted_range_swapped"] += 1
                        else:
                            out_lines.append(f'{indent}<item id="{fid}" />')
                            out_lines.append(f'{indent}<item id="{tid}" />')
                            counts["tileset_huge_inverted_range_split"] += 1
                            continue

        out_lines.append(cur)

    return nl.join(out_lines)


def fix_items_xml(text: str, nl: str, counts: Counter[str]) -> str:
    item_open_re = re.compile(r"<item\b([^>]*)>")

    def fix_open(m: re.Match[str]) -> str:
        full = m.group(0)
        attrs = get_attrs(m.group(1))
        if "fromid" in attrs and "toid" in attrs:
            f_raw = attrs["fromid"][1].strip()
            t_raw = attrs["toid"][1].strip()
            if f_raw.isdigit() and t_raw.isdigit():
                fid = int(f_raw)
                tid = int(t_raw)
                if fid > tid:
                    swapped = replace_attr_value(
                        full, attrs["fromid"][0], "__SWAP_FROM__"
                    )
                    swapped = replace_attr_value(swapped, attrs["toid"][0], str(fid))
                    counts["items_inverted_range_swapped"] += 1
                    return swapped.replace("__SWAP_FROM__", str(tid), 1)
        return full

    return item_open_re.sub(fix_open, text)


def fix_brushes_xml(text: str, nl: str, counts: Counter[str]) -> str:
    # Collect existing brush names (case-insensitive) for unique Unnamed naming
    existing_names: set[str] = set()
    for m in BRUSH_BLOCK_RE.finditer(text):
        attrs = get_attrs(m.group(1)[len("<brush") :])
        if "name" in attrs and attrs["name"][1].strip():
            existing_names.add(attrs["name"][1].strip().lower())

    unnamed_counter = 0

    def next_unnamed(brush_type: str) -> str:
        nonlocal unnamed_counter
        label = brush_type.strip().title() if brush_type.strip() else "Brush"
        while True:
            unnamed_counter += 1
            candidate = f"Unnamed {label} {unnamed_counter}"
            if candidate.lower() not in existing_names:
                existing_names.add(candidate.lower())
                return candidate

    empty_chance_re = re.compile(r"""(<item\b[^>]*\bchance\s*=\s*)(["'])\s*\2""")
    item_id_re = re.compile(r"""(<item\b[^>]*\bid\s*=\s*)(["'])(\d+)\2""")

    def fix_brush_block(m: re.Match[str]) -> str:
        open_prefix = m.group(1)  # "<brush ..."
        rest = m.group(2)  # "/>" or ">...</brush>"
        attr_part = open_prefix[len("<brush") :]
        attrs = get_attrs(attr_part)

        brush_type = attrs["type"][1] if "type" in attrs else ""

        # 1. Unnamed <brush>
        name_entry = attrs.get("name")
        if name_entry is None:
            new_name = next_unnamed(brush_type)
            open_prefix = f'<brush name="{new_name}"{attr_part}'
            counts["brush_unnamed"] += 1
        elif not name_entry[1].strip():
            new_name = next_unnamed(brush_type)
            open_prefix = replace_attr_value(open_prefix, name_entry[0], new_name)
            counts["brush_unnamed"] += 1

        if rest == "/>":
            return open_prefix + rest

        # 2. Empty chance="" on <item ...>
        def fix_chance(cm: re.Match[str]) -> str:
            counts["brush_empty_chance"] += 1
            return f"{cm.group(1)}{cm.group(2)}1{cm.group(2)}"

        rest = empty_chance_re.sub(fix_chance, rest)

        # 3. Out-of-uint16-range item id typo when brush has a valid server_lookid
        #    (e.g. rafzan statue 200237 -> 20237 in 1290..1330, or -> 17957 in 1525-CrystalServer)
        if "server_lookid" in attrs:
            look_raw = attrs["server_lookid"][1].strip()
            if look_raw.isdigit() and 0 < int(look_raw) <= 65535:
                existing_item_ids = {im.group(3) for im in item_id_re.finditer(rest)}
                look_used = look_raw in existing_item_ids

                def fix_item_id(im: re.Match[str]) -> str:
                    nonlocal look_used
                    raw_id = im.group(3)
                    if int(raw_id) > 65535 and (
                        is_single_duplicate_digit_typo(raw_id, look_raw)
                        or not look_used
                    ):
                        counts["brush_item_id_digit_typo"] += 1
                        look_used = True
                        return f"{im.group(1)}{im.group(2)}{look_raw}{im.group(2)}"
                    return im.group(0)

                rest = item_id_re.sub(fix_item_id, rest)

        # 4. Mismatched type="carpet" / type="table" with only <alternate> children
        lower_type = brush_type.strip().lower()
        if lower_type in ("carpet", "table"):
            inner_tags = {t.lower() for t in OPEN_TAG_NAME_RE.findall(rest)}
            if "alternate" in inner_tags and lower_type not in inner_tags:
                open_prefix = replace_attr_value(
                    open_prefix, attrs["type"][0], "doodad"
                )
                counts["brush_alternate_type_to_doodad"] += 1

        return open_prefix + rest

    return BRUSH_BLOCK_RE.sub(fix_brush_block, text)


def iter_version_dirs(data_dir: Path) -> list[Path]:
    dirs: list[Path] = []
    for entry in sorted(data_dir.iterdir()):
        if entry.is_dir() and entry.name not in IGNORED_DATA_DIRS:
            dirs.append(entry)
    return dirs


def process_file(
    path: Path, kind: str, write: bool, counts: Counter[str]
) -> tuple[bool, int]:
    raw_bytes = path.read_bytes()
    nl = detect_newline(raw_bytes)
    text = raw_bytes.decode("utf-8")

    before = counts.copy()
    if kind == "tileset":
        updated = fix_tileset_xml(path, text, nl, counts)
    elif kind == "items":
        updated = fix_items_xml(text, nl, counts)
    elif kind == "brushes":
        updated = fix_brushes_xml(text, nl, counts)
    else:
        return False, 0

    delta = sum((counts - before).values())
    changed = updated != text
    if changed:
        # Validate XML parseability before writing
        try:
            ET.fromstring(updated.encode("utf-8"))
        except ET.ParseError as exc:
            raise RuntimeError(
                f"Post-fix XML parse failed for {path}: {exc}"
            ) from exc
        if write:
            path.write_bytes(updated.encode("utf-8"))
    return changed, delta


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Sweep and fix XML defects in bundled data/ packs."
    )
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument(
        "--check",
        action="store_true",
        help="Check for fixable XML defects and exit non-zero if any exist.",
    )
    mode.add_argument(
        "--write",
        action="store_true",
        help="Apply surgical lossless XML fixes in place.",
    )
    parser.add_argument(
        "--data-dir",
        type=Path,
        default=DEFAULT_DATA_DIR,
        help="Path to data/ directory (default: <repo>/data).",
    )
    args = parser.parse_args()

    data_dir: Path = args.data_dir
    if not data_dir.is_dir():
        print(f"ERROR: data directory not found: {data_dir}", file=sys.stderr)
        return 2

    counts: Counter[str] = Counter()
    changed_files: list[Path] = []
    scanned = 0

    for ver_dir in iter_version_dirs(data_dir):
        tilesets_dir = ver_dir / "tilesets"
        if tilesets_dir.is_dir():
            for xml_path in sorted(tilesets_dir.rglob("*.xml")):
                scanned += 1
                changed, _ = process_file(xml_path, "tileset", args.write, counts)
                if changed:
                    changed_files.append(xml_path)

        items_dir = ver_dir / "items"
        if items_dir.is_dir():
            for xml_path in sorted(items_dir.glob("*.xml")):
                scanned += 1
                changed, _ = process_file(xml_path, "items", args.write, counts)
                if changed:
                    changed_files.append(xml_path)

        brushes_dir = ver_dir / "brushes"
        if brushes_dir.is_dir():
            for xml_path in sorted(brushes_dir.glob("*.xml")):
                scanned += 1
                changed, _ = process_file(xml_path, "brushes", args.write, counts)
                if changed:
                    changed_files.append(xml_path)

    total_fixes = sum(counts.values())
    if args.check:
        if total_fixes > 0:
            print(
                f"FAIL: Found {total_fixes} fixable XML issue(s) across "
                f"{len(changed_files)} file(s) (scanned {scanned}):",
                file=sys.stderr,
            )
            for rule, cnt in sorted(counts.items()):
                print(f"  - {rule}: {cnt}", file=sys.stderr)
            return 1
        print(f"OK: 0 fixable XML issues across {scanned} files.")
        return 0

    print(
        f"Applied {total_fixes} fix(es) across {len(changed_files)} file(s) "
        f"(scanned {scanned}):"
    )
    for rule, cnt in sorted(counts.items()):
        print(f"  - {rule}: {cnt}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

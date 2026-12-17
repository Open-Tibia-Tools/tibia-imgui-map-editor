#!/usr/bin/env python3
"""
Antigravity lifecycle hook handler for Tibia ImGui Map Editor.
Reads camelCase JSON payload from stdin, writes strict camelCase JSON to stdout.
"""

from __future__ import annotations

import hashlib
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CHECK_ARCH = ROOT / "tools" / "check_arch.py"
MAX_RETRIES_PER_SIGNATURE = 2
RELEVANT_SUFFIXES = (".h", ".hpp", ".cpp", ".inc", ".md", ".py", "CMakeLists.txt")


def handle_pre_tool_use(payload: dict) -> dict:
    tool_call = payload.get("toolCall") or {}
    args = tool_call.get("args") or {}
    raw_path = args.get("Path") or args.get("path") or ""
    if not raw_path:
        return {}

    norm = str(raw_path).replace("\\", "/").lower()
    if "imguimapeditor/services/brushes/" in norm and norm.endswith("lookuptable.inc"):
        return {
            "decision": "deny",
            "reason": (
                "LookupTable.inc files are auto-generated. Edit tools/generate_lookup_tables.py "
                "and run `python tools/generate_lookup_tables.py` instead."
            ),
        }
    if "/imguimapeditor/ext/" in norm or norm.startswith("imguimapeditor/ext/"):
        return {
            "decision": "deny",
            "reason": "ImguiMapEditor/ext/ contains vendored third-party code. Do not edit it directly.",
        }
    return {}


def has_relevant_changes() -> bool:
    res = subprocess.run(
        ["git", "status", "--porcelain"],
        cwd=ROOT,
        capture_output=True,
        text=True,
        timeout=5,
    )
    if res.returncode != 0:
        return False
    for line in res.stdout.splitlines():
        path = line[3:].strip()
        if any(path.endswith(suffix) for suffix in RELEVANT_SUFFIXES):
            return True
    return False


def state_file_for(payload: dict) -> Path | None:
    artifact_dir = payload.get("artifactDirectoryPath")
    if not artifact_dir:
        return None
    scratch = Path(artifact_dir) / "scratch"
    scratch.mkdir(parents=True, exist_ok=True)
    return scratch / ".arch_hook_state.json"


def load_state(path: Path | None) -> dict:
    if not path or not path.exists():
        return {}
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except Exception:
        return {}


def save_state(path: Path | None, data: dict) -> None:
    if not path:
        return
    try:
        path.write_text(json.dumps(data), encoding="utf-8")
    except Exception:
        pass


def handle_post_invocation(payload: dict) -> dict:
    if not has_relevant_changes():
        return {}

    res = subprocess.run(
        [sys.executable, str(CHECK_ARCH)],
        cwd=ROOT,
        capture_output=True,
        text=True,
        timeout=15,
    )
    conv_id = str(payload.get("conversationId") or "default")
    sfile = state_file_for(payload)
    state = load_state(sfile)

    if res.returncode == 0:
        if conv_id in state:
            state.pop(conv_id, None)
            save_state(sfile, state)
        return {}

    output = (res.stderr or res.stdout).strip()
    sig = hashlib.sha256(output.encode("utf-8", errors="replace")).hexdigest()[:12]
    entry = state.get(conv_id) or {}
    count = int(entry.get("count", 0)) + 1 if entry.get("sig") == sig else 1
    state[conv_id] = {"sig": sig, "count": count}
    save_state(sfile, state)

    if count > MAX_RETRIES_PER_SIGNATURE:
        return {}

    return {
        "injectSteps": [
            {
                "systemMessage": {
                    "systemMessage": (
                        "Automatic architecture check (`python tools/check_arch.py`) failed after your edits:\n\n"
                        f"{output}\n\n"
                        "Please fix these violations before finishing."
                    )
                }
            }
        ],
        "terminationBehavior": "force_continue",
    }


def main() -> int:
    try:
        raw = sys.stdin.read().lstrip("\ufeff")
        payload = json.loads(raw) if raw.strip() else {}
        event = payload.get("hookEventName")
        if event == "PreToolUse":
            result = handle_pre_tool_use(payload)
        elif event == "PostInvocation":
            result = handle_post_invocation(payload)
        else:
            result = {}
    except Exception:
        result = {}

    sys.stdout.write(json.dumps(result))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

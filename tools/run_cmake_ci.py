#!/usr/bin/env python3
"""Run a CMake command in CI with vcpkg YAML/cache dump suppression and strict network retries.

Usage:
    python3 -B tools/run_cmake_ci.py [--retries N] [--build-dir DIR] -- cmake ...
"""

from __future__ import annotations

import argparse
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path
from typing import Callable, Optional, Sequence, TextIO

_NOISY_LOG_SUFFIXES = (
    "CMakeConfigureLog.yaml.log",
    "CMakeCache.txt.log",
)

_GROUP_OPEN_RE = re.compile(r"^(?:::group::|##\[group\])(.*)$")
_GROUP_CLOSE_RE = re.compile(r"^(?:::endgroup::|##\[endgroup\])$")
_DETAILS_OPEN_RE = re.compile(r"^<details>\s*<summary>(.*?)</summary>\s*$", re.IGNORECASE)
_DETAILS_CLOSE_RE = re.compile(r"^</details>\s*$", re.IGNORECASE)

_NON_ERROR_METADATA_RE = re.compile(r"(?:^|\s)package ABI:\s*[0-9a-fA-F]{16,}\b")
_PURE_HEX_LINE_RE = re.compile(r"^[0-9a-fA-F]{32,}$")

_TRANSIENT_NETWORK_PATTERNS = (
    re.compile(r"\bHTTP(?:/\d(?:\.\d)?)?\s+(?:502|503|504|618)\b", re.IGNORECASE),
    re.compile(r"\bstatus(?:\s+code)?[:\s]+(?:502|503|504|618)\b", re.IGNORECASE),
    re.compile(
        r"The requested URL returned error:\s*(?:502|503|504|618)\b",
        re.IGNORECASE,
    ),
    re.compile(
        r"\b(?:"
        r"Connection timed out|"
        r"Operation timed out|"
        r"timed out after|"
        r"Connection reset by peer|"
        r"Recv failure:\s*Connection was reset|"
        r"Temporary failure in name resolution|"
        r"Failed to connect to|"
        r"SSL_ERROR_SYSCALL|"
        r"TLS connect error"
        r")\b",
        re.IGNORECASE,
    ),
)


def _is_noisy_log_title(title: str) -> bool:
    return title.strip().endswith(_NOISY_LOG_SUFFIXES)


def is_transient_network_error(line: str) -> bool:
    """Return True only for genuine HTTP/network failures, never ABI hashes or timestamps."""
    stripped = line.strip()
    if not stripped:
        return False
    if _NON_ERROR_METADATA_RE.search(stripped) or _PURE_HEX_LINE_RE.match(stripped):
        return False
    return any(pattern.search(stripped) for pattern in _TRANSIENT_NETWORK_PATTERNS)


def stream_and_filter(
    lines: Sequence[str] | TextIO,
    out_stream: TextIO,
    build_dir: str,
) -> bool:
    """Stream lines to out_stream while suppressing noisy vcpkg configure/cache dumps.

    Returns True if any non-suppressed line matched a transient network error.
    """
    suppress_mode: Optional[str] = None
    suppress_title = ""
    suppressed_lines = 0
    transient_error_seen = False

    def emit_suppressed_summary() -> None:
        nonlocal suppress_mode, suppress_title, suppressed_lines
        out_stream.write(
            f"[run_cmake_ci] Suppressed {suppressed_lines} lines of {suppress_title} "
            f"(full log in {build_dir}/vcpkg-manifest-install.log)\n"
        )
        out_stream.flush()
        suppress_mode = None
        suppress_title = ""
        suppressed_lines = 0

    for raw_line in lines:
        line = raw_line if raw_line.endswith("\n") else f"{raw_line}\n"
        stripped = line.rstrip("\r\n").strip()

        if suppress_mode == "group":
            if _GROUP_CLOSE_RE.match(stripped):
                emit_suppressed_summary()
            else:
                suppressed_lines += 1
            continue

        if suppress_mode == "details":
            if _DETAILS_CLOSE_RE.match(stripped):
                emit_suppressed_summary()
            else:
                suppressed_lines += 1
            continue

        group_match = _GROUP_OPEN_RE.match(stripped)
        if group_match and _is_noisy_log_title(group_match.group(1)):
            suppress_mode = "group"
            suppress_title = group_match.group(1).strip()
            suppressed_lines = 0
            continue

        details_match = _DETAILS_OPEN_RE.match(stripped)
        if details_match and _is_noisy_log_title(details_match.group(1)):
            suppress_mode = "details"
            suppress_title = details_match.group(1).strip()
            suppressed_lines = 0
            continue

        if is_transient_network_error(stripped):
            transient_error_seen = True

        out_stream.write(line)
        out_stream.flush()

    if suppress_mode is not None:
        emit_suppressed_summary()

    return transient_error_seen


def _clean_cmake_cache(build_dir: Path) -> None:
    cache_file = build_dir / "CMakeCache.txt"
    if cache_file.exists():
        cache_file.unlink()
    cmake_files_dir = build_dir / "CMakeFiles"
    if cmake_files_dir.exists():
        shutil.rmtree(cmake_files_dir)


def run_cmake_with_retries(
    cmd: Sequence[str],
    *,
    retries: int = 1,
    build_dir: str = "build",
    out_stream: Optional[TextIO] = None,
    sleep_fn: Callable[[float], None] = time.sleep,
) -> int:
    """Execute cmd with log filtering and bounded retries for transient network errors."""
    if not cmd:
        raise ValueError("Missing command to execute after '--'.")
    if retries < 1:
        raise ValueError("--retries must be >= 1.")

    stream = out_stream if out_stream is not None else sys.stdout
    build_path = Path(build_dir)

    for attempt in range(1, retries + 1):
        if attempt > 1:
            _clean_cmake_cache(build_path)

        proc = subprocess.Popen(
            list(cmd),
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            encoding="utf-8",
            errors="replace",
        )
        assert proc.stdout is not None
        try:
            transient_error_seen = stream_and_filter(proc.stdout, stream, build_dir)
        finally:
            proc.stdout.close()
        rc = proc.wait()

        if rc == 0:
            return 0

        if not transient_error_seen:
            stream.write(
                "::error::CMake configure failed with a non-transient error; not retrying.\n"
            )
            stream.flush()
            return rc

        if attempt >= retries:
            stream.write(f"::error::CMake configure failed after {retries} attempts.\n")
            stream.flush()
            return rc

        delay_s = attempt * 10
        stream.write(
            f"[run_cmake_ci] Transient network error during CMake configure "
            f"(attempt {attempt}/{retries}); retrying in {delay_s}s...\n"
        )
        stream.flush()
        sleep_fn(delay_s)

    return 1


def parse_args(argv: Sequence[str]) -> tuple[argparse.Namespace, list[str]]:
    if "--" in argv:
        sep = argv.index("--")
        tool_argv = list(argv[:sep])
        cmd = list(argv[sep + 1 :])
    else:
        tool_argv = list(argv)
        cmd = []

    parser = argparse.ArgumentParser(
        description="Run CMake in CI while suppressing noisy vcpkg logs and retrying transient network errors."
    )
    parser.add_argument(
        "--retries",
        type=int,
        default=1,
        help="Maximum number of attempts on transient network errors (default: 1).",
    )
    parser.add_argument(
        "--build-dir",
        default="build",
        help="CMake build directory whose cache is cleared before retry (default: build).",
    )
    args = parser.parse_args(tool_argv)
    if not cmd:
        parser.error("Provide the CMake command after '--'.")
    return args, cmd


def main(argv: Optional[Sequence[str]] = None) -> int:
    args, cmd = parse_args(list(sys.argv[1:] if argv is None else argv))
    return run_cmake_with_retries(
        cmd,
        retries=args.retries,
        build_dir=args.build_dir,
    )


if __name__ == "__main__":
    raise SystemExit(main())

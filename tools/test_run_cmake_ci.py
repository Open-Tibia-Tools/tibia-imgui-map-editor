#!/usr/bin/env python3
"""Unit tests for tools/run_cmake_ci.py."""

from __future__ import annotations

import io
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run_cmake_ci  # noqa: E402


class RunCmakeCiTests(unittest.TestCase):
    def test_suppresses_noisy_group_and_details_while_keeping_error_logs(self) -> None:
        sample_lines = [
            "Building sdl3[core,wayland]:x64-linux@3.4.22...\n",
            "::group::config-x64-linux-rel-CMakeConfigureLog.yaml.log\n",
            "kind: 'try_compile-v1'\n",
            "  - cmTC_12345\n",
            "  - Package failed probe\n",
            "::endgroup::\n",
            "<details><summary>/work/vcpkg/buildtrees/sdl3/config-x64-linux-out.log</summary>\n",
            "-- Package 'egl' not found\n",
            "CMake Error at cmake/macros.cmake:433 (message):\n",
            "  Couldn't find dependency package for WAYLAND.\n",
            "</details>\n",
            "<details><summary>/work/vcpkg/buildtrees/sdl3/config-x64-linux-dbg-CMakeCache.txt.log</summary>\n",
            "CMAKE_BUILD_TYPE:STRING=Debug\n",
            "SDL_WAYLAND:BOOL=ON\n",
            "</details>\n",
            "##[group]config-x64-linux-dbg-CMakeConfigureLog.yaml.log\n",
            "huge yaml probe 1\n",
            "##[endgroup]\n",
            "-- Running vcpkg install - failed\n",
        ]
        out = io.StringIO()
        transient = run_cmake_ci.stream_and_filter(sample_lines, out, "build")
        text = out.getvalue()

        self.assertFalse(transient)
        self.assertIn("-- Package 'egl' not found", text)
        self.assertIn("Couldn't find dependency package for WAYLAND.", text)
        self.assertIn(
            "[run_cmake_ci] Suppressed 3 lines of config-x64-linux-rel-CMakeConfigureLog.yaml.log "
            "(full log in build/vcpkg-manifest-install.log)",
            text,
        )
        self.assertIn(
            "[run_cmake_ci] Suppressed 2 lines of "
            "/work/vcpkg/buildtrees/sdl3/config-x64-linux-dbg-CMakeCache.txt.log "
            "(full log in build/vcpkg-manifest-install.log)",
            text,
        )
        self.assertIn(
            "[run_cmake_ci] Suppressed 1 lines of config-x64-linux-dbg-CMakeConfigureLog.yaml.log "
            "(full log in build/vcpkg-manifest-install.log)",
            text,
        )
        self.assertNotIn("cmTC_12345", text)
        self.assertNotIn("CMAKE_BUILD_TYPE:STRING=Debug", text)
        self.assertNotIn("huge yaml probe 1", text)

    def test_abi_hashes_and_timestamps_do_not_trigger_retry(self) -> None:
        false_positive_lines = [
            "sdl3[core,wayland]:x64-linux@3.4.22 package ABI: 86890ed3760618502503504e80adc900f2",
            "2027-01-01T19:14:31.5028453Z -- Package 'egl' not found",
            "86890ed3760618502503504e80adc900f286890ed3760618502503504e80adc900f2",
            "Line 618: CMake Error: missing wayland package 503",
        ]
        for line in false_positive_lines:
            self.assertFalse(run_cmake_ci.is_transient_network_error(line), msg=line)

        with tempfile.TemporaryDirectory() as tmp:
            build_dir = Path(tmp) / "build"
            build_dir.mkdir()
            (build_dir / "CMakeCache.txt").write_text("dummy", encoding="utf-8")
            script = (
                "import sys; "
                "print('sdl3 package ABI: 86890ed3760618502503504e80adc900f2'); "
                "print('2027-01-01T19:14:31.5028453Z -- Package egl not found'); "
                "sys.exit(1)"
            )
            out = io.StringIO()
            sleep_mock = mock.Mock()
            rc = run_cmake_ci.run_cmake_with_retries(
                [sys.executable, "-c", script],
                retries=3,
                build_dir=str(build_dir),
                out_stream=out,
                sleep_fn=sleep_mock,
            )
            self.assertEqual(rc, 1)
            sleep_mock.assert_not_called()
            self.assertTrue((build_dir / "CMakeCache.txt").exists())
            self.assertIn("non-transient error; not retrying.", out.getvalue())

    def test_real_transient_errors_match_and_retry_cleans_cache(self) -> None:
        true_positive_lines = [
            "curl: (22) The requested URL returned error: 503",
            "curl: (22) The requested URL returned error: 502",
            "curl: (22) The requested URL returned error: 504",
            "error: download failed: HTTP/2 618",
            "HTTP 503 Service Unavailable",
            "HTTP/1.1 502 Bad Gateway",
            "status code: 618",
            "Connection reset by peer",
            "curl: (56) Recv failure: Connection was reset",
            "Temporary failure in name resolution",
            "Operation timed out",
            "Connection timed out",
            "Failed to connect to github.com port 443",
            "OpenSSL SSL_ERROR_SYSCALL",
            "TLS connect error",
        ]
        for line in true_positive_lines:
            self.assertTrue(run_cmake_ci.is_transient_network_error(line), msg=line)

        with tempfile.TemporaryDirectory() as tmp:
            build_dir = Path(tmp) / "build"
            cmake_files = build_dir / "CMakeFiles"
            cmake_files.mkdir(parents=True)
            cache_file = build_dir / "CMakeCache.txt"
            cache_file.write_text("stale", encoding="utf-8")
            marker = Path(tmp) / "attempt.txt"

            script = (
                "import pathlib, sys; "
                f"m = pathlib.Path({str(marker)!r}); "
                "n = int(m.read_text()) if m.exists() else 0; "
                "m.write_text(str(n + 1)); "
                f"assert n == 0 or (not pathlib.Path({str(cache_file)!r}).exists() and not pathlib.Path({str(cmake_files)!r}).exists()); "
                "print('HTTP/2 618' if n == 0 else 'configure succeeded'); "
                "sys.exit(1 if n == 0 else 0)"
            )
            out = io.StringIO()
            sleep_mock = mock.Mock()
            rc = run_cmake_ci.run_cmake_with_retries(
                [sys.executable, "-c", script],
                retries=3,
                build_dir=str(build_dir),
                out_stream=out,
                sleep_fn=sleep_mock,
            )
            self.assertEqual(rc, 0)
            self.assertEqual(marker.read_text(encoding="utf-8"), "2")
            sleep_mock.assert_called_once_with(10)
            self.assertFalse(cache_file.exists())
            self.assertFalse(cmake_files.exists())
            self.assertIn("retrying in 10s", out.getvalue())
            self.assertIn("configure succeeded", out.getvalue())

    def test_transient_error_exhausting_retries_exits_nonzero(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            build_dir = Path(tmp) / "build"
            build_dir.mkdir()
            out = io.StringIO()
            sleep_mock = mock.Mock()
            rc = run_cmake_ci.run_cmake_with_retries(
                [
                    sys.executable,
                    "-c",
                    "import sys; print('curl: (22) The requested URL returned error: 503'); sys.exit(2)",
                ],
                retries=2,
                build_dir=str(build_dir),
                out_stream=out,
                sleep_fn=sleep_mock,
            )
            self.assertEqual(rc, 2)
            sleep_mock.assert_called_once_with(10)
            self.assertIn("failed after 2 attempts.", out.getvalue())

    def test_transient_error_inside_suppressed_yaml_block_is_ignored(self) -> None:
        sample_lines = [
            "::group::config-x64-linux-rel-CMakeConfigureLog.yaml.log\n",
            "HTTP/2 618\n",
            "::endgroup::\n",
            "CMake Error: missing libegl-dev\n",
        ]
        out = io.StringIO()
        self.assertFalse(run_cmake_ci.stream_and_filter(sample_lines, out, "build"))


if __name__ == "__main__":
    unittest.main()

#!/usr/bin/env python3
"""Standalone unit & concurrency tests for tools/agy_hook.py (v3, isolated in temp dirs)."""

from __future__ import annotations

import concurrent.futures
import datetime
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import agy_hook


class AgyHookTestBase(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name) / "repo"
        self.src = self.root / "ImguiMapEditor"
        self.artifact_root = Path(self._tmp.name) / "brain"
        self.root_conv, self.sub_conv = "conv-root-1", "conv-sub-2"
        (self.artifact_root / self.root_conv).mkdir(parents=True)
        (self.artifact_root / self.sub_conv).mkdir(parents=True)
        self.src.mkdir(parents=True)
        (self.root / "tools").mkdir(parents=True)
        self.fake_check_arch = self.root / "tools" / "check_arch.py"
        self.fake_check_arch.write_text("import sys; sys.exit(0)\n", encoding="utf-8")
        self._git("init")
        self._git("config", "user.email", "test@example.com")
        self._git("config", "user.name", "Test")
        self._patches = [
            mock.patch.object(agy_hook, "ROOT", self.root),
            mock.patch.object(agy_hook, "SRC_ROOT", self.src),
            mock.patch.object(agy_hook, "CHECK_ARCH", self.fake_check_arch),
        ]
        for p in self._patches:
            p.start()

    def tearDown(self) -> None:
        for p in reversed(self._patches):
            p.stop()
        self._tmp.cleanup()

    def _git(self, *args: str) -> None:
        subprocess.run(["git", *args], cwd=self.root, check=True, capture_output=True, text=True)

    def _payload(self, subagent: bool = False, user_input: str = "task-1") -> dict:
        conv = self.sub_conv if subagent else self.root_conv
        return {
            "rootConversationId": self.root_conv,
            "conversationId": conv,
            "artifactDirectoryPath": str(self.artifact_root / conv),
            "lastUserInput": user_input,
        }

    def _state(self) -> dict:
        sf = self.artifact_root / self.root_conv / "scratch" / agy_hook.STATE_FILENAME
        return json.loads(sf.read_text(encoding="utf-8")).get(self.root_conv, {}) if sf.exists() else {}

    def _post_edit(self, rel: str, subagent: bool = False, user_input: str = "task-1") -> None:
        p = self._payload(subagent=subagent, user_input=user_input)
        p["toolCall"] = {"name": "edit_file", "args": {"Path": str(self.root / rel)}}
        agy_hook.handle_post_tool_use(p)

    def _post_cmd(self, cmd: str, result: str | None = None, error: str = "", subagent: bool = False) -> None:
        p = self._payload(subagent=subagent)
        p["toolCall"] = {"name": "run_command", "args": {"CommandLine": cmd}}
        if result is not None:
            p["result"] = result
        if error:
            p["error"] = error
        agy_hook.handle_post_tool_use(p)

    def _post_auditor(self, error: str = "") -> None:
        p = self._payload(subagent=False)
        p["toolCall"] = {"name": "invoke_subagent", "args": {"TypeName": "plan-auditor"}}
        if error:
            p["error"] = error
        agy_hook.handle_post_tool_use(p)

    def _stop(
        self,
        user_input: str = "task-1",
        continuation_active: bool = False,
        transcript_path: Path | None = None,
    ) -> dict:
        p = self._payload(subagent=False, user_input=user_input)
        p["terminationReason"] = "NO_TOOL_CALL"
        p["fullyIdle"] = True
        p["continuationActive"] = continuation_active
        if transcript_path is not None:
            p["transcriptPath"] = str(transcript_path)
        return agy_hook.handle_stop(p)


class TestSessionStartAndPreToolUse(AgyHookTestBase):
    def test_session_start_schema_and_baseline_snapshot(self) -> None:
        (self.src / "Dirty.cpp").write_text("int d = 1;\n", encoding="utf-8")
        res = agy_hook.handle_session_start(self._payload())
        self.assertIn("injectSteps", res)
        self.assertEqual(len(res["injectSteps"]), 1)
        msg = res["injectSteps"][0]["systemMessage"]["systemMessage"]
        self.assertIn("build-ninja=MISSING", msg)
        self.assertIn("compile_commands=MISSING", msg)
        self.assertIn("ImguiMapEditor/Dirty.cpp", self._state().get("baselineDirtyFiles", []))

    def test_denies_lookup_tables_ext_and_shader_outputs(self) -> None:
        for bad in (
            r"E:\repo\ImguiMapEditor\Services\Brushes\WallLookupTable.inc",
            "ImguiMapEditor/Services/Brushes/BorderLookupTable.inc",
            "ImguiMapEditor/ext/imguinotify/ImGuiNotify.hpp",
            "/abs/ImguiMapEditor/ext/stb/stb_image.h",
            "ImguiMapEditor/Rendering/Resources/ShaderMetadata.h",
            r"ImguiMapEditor\shaders\compiled\spv\tile_batch.vert.spv",
            "ImguiMapEditor/shaders/compiled/manifest.json",
        ):
            out = agy_hook.handle_pre_tool_use({"toolCall": {"name": "edit_file", "args": {"Path": bad}}})
            self.assertEqual(out.get("decision"), "deny", f"Expected deny for {bad}")
        for ok in ("ImguiMapEditor/Brushes/BrushController.cpp", "ImguiMapEditor/shaders/src/tile_batch.vert.hlsl", ""):
            self.assertEqual(agy_hook.handle_pre_tool_use({"toolCall": {"name": "edit_file", "args": {"Path": ok}}}), {})

    def test_run_command_blocks_shell_writes_to_protected_paths(self) -> None:
        for bad_cmd in (
            'Set-Content "ImguiMapEditor/Services/Brushes/BorderLookupTable.inc" foo',
            "echo hi > ImguiMapEditor/Rendering/Resources/ShaderMetadata.h",
            "Out-File -FilePath ImguiMapEditor/shaders/compiled/spv/tile_batch.vert.spv",
            "echo x | tee ImguiMapEditor/ext/stb/stb_image.h",
        ):
            out = agy_hook.handle_pre_tool_use({"toolCall": {"name": "run_command", "args": {"CommandLine": bad_cmd}}})
            self.assertEqual(out.get("decision"), "deny", f"Expected deny for {bad_cmd}")
        # Read-only commands and redirect to $null stay allowed
        for ok_cmd in (
            "Get-Content ImguiMapEditor/Rendering/Resources/ShaderMetadata.h",
            "python -B tools/compile_shaders.py 2>&1",
            "echo ok > $null",
        ):
            self.assertEqual(agy_hook.handle_pre_tool_use({"toolCall": {"name": "run_command", "args": {"CommandLine": ok_cmd}}}), {})

    def test_run_command_force_asks_on_destructive_git(self) -> None:
        for bad_cmd in (
            "git reset --hard HEAD~2",
            "git clean -fdx",
            "git push --force origin main",
            "git push -f origin feat",
            "git checkout -- .",
            "git restore .",
        ):
            out = agy_hook.handle_pre_tool_use({"toolCall": {"name": "run_command", "args": {"CommandLine": bad_cmd}}})
            self.assertEqual(out.get("decision"), "force_ask", f"Expected force_ask for {bad_cmd}")
        # Safe git commands & quoted mentions stay allowed
        for ok_cmd in (
            "git push --force-with-lease origin feat",
            'git commit -m "never run git reset --hard"',
            "git status --short",
        ):
            self.assertEqual(agy_hook.handle_pre_tool_use({"toolCall": {"name": "run_command", "args": {"CommandLine": ok_cmd}}}), {})

    def test_run_command_denies_unquoted_ps51_chaining_on_windows(self) -> None:
        with mock.patch.object(os, "name", "nt"):
            self.assertEqual(
                agy_hook.handle_pre_tool_use({"toolCall": {"name": "run_command", "args": {"CommandLine": "dir && echo hi"}}})["decision"],
                "deny",
            )
            self.assertEqual(
                agy_hook.handle_pre_tool_use({"toolCall": {"name": "run_command", "args": {"CommandLine": "dir || echo fail"}}})["decision"],
                "deny",
            )
            # Quoted inside cmd /c or python -c or PS here-string stays allowed
            for ok in (
                'cmd /c "dir && echo hi"',
                'python -B -c "print(1 and 2)"',
                "dir; if ($LASTEXITCODE -eq 0) { echo ok }",
            ):
                self.assertEqual(agy_hook.handle_pre_tool_use({"toolCall": {"name": "run_command", "args": {"CommandLine": ok}}}), {})
            # Unquoted && outside cmd /c still denied
            self.assertEqual(
                agy_hook.handle_pre_tool_use({"toolCall": {"name": "run_command", "args": {"CommandLine": "cmd /c dir && echo hi"}}})["decision"],
                "deny",
            )


class TestPostToolUseContractAndConcurrency(AgyHookTestBase):
    def test_missing_result_does_not_falsely_record_pass(self) -> None:
        f = self.src / "Tile.cpp"
        f.write_text("int a = 1;\n", encoding="utf-8")
        self._post_edit("ImguiMapEditor/Tile.cpp")
        # Exact hooks.md contract: no 'result', no 'error'
        self._post_cmd("ctest --test-dir build-ninja --output-on-failure")
        self._post_cmd("python -B tools/check_arch.py")
        self._post_cmd(r".\tools\build.ps1 -App")
        st = self._state()
        self.assertNotIn("lastTestPassSeq", st)
        self.assertNotIn("lastArchPassSeq", st)
        self.assertNotIn("lastBuildPassSeq", st)
        res = self._stop()
        self.assertEqual(res["decision"], "continue")
        self.assertIn("last verified passing test artifact", res["reason"])

    def test_readonly_commands_and_background_tasks_ignored(self) -> None:
        py = self.root / "tools" / "foo.py"
        py.write_text("x = 1\n", encoding="utf-8")
        self._post_edit("tools/foo.py")
        self._post_cmd("git diff tools/agy_hook.py")
        self._post_cmd("Get-Content tools/test_agy_hook.py")
        self._post_cmd("python -B tools/test_agy_hook.py", result="Tool is running as a background task")
        self.assertNotIn("lastPyTestSeq", self._state())
        # Real python test invocation clears py-only stale_tests
        self._post_cmd("python3 -B tools/test_agy_hook.py")
        self.assertIn("lastPyTestSeq", self._state())
        res = self._stop()
        self.assertEqual(res["decision"], "continue")
        self.assertNotIn("last verified passing test artifact", res["reason"])

    def test_concurrent_post_tool_use_preserves_all_12_edits(self) -> None:
        # Subprocess uses real repo ROOT, so pass real repo-relative paths (read-only; PostToolUse never writes them)
        real_root = TOOLS_DIR.parent
        files = [
            "ImguiMapEditor/Core/Config.h",
            "ImguiMapEditor/Core/BrushId.h",
            "ImguiMapEditor/Core/ThemeType.h",
            "ImguiMapEditor/Domain/Tile.cpp",
            "ImguiMapEditor/Domain/Item.cpp",
            "ImguiMapEditor/Domain/Chunk.cpp",
            "ImguiMapEditor/Domain/ChunkedMap.cpp",
            "ImguiMapEditor/Domain/CopyBuffer.cpp",
            "ImguiMapEditor/Domain/MapInstance.cpp",
            "ImguiMapEditor/Domain/TileExtraData.cpp",
            "ImguiMapEditor/Domain/TileItemStack.cpp",
            "ImguiMapEditor/Domain/HouseMetrics.cpp",
        ]
        hook_script = TOOLS_DIR / "agy_hook.py"
        adir = self.artifact_root / self.root_conv

        def fire(idx_rel: tuple[int, str]) -> int:
            idx, rel = idx_rel
            payload = {
                "hookEventName": "PostToolUse",
                "rootConversationId": self.root_conv,
                "conversationId": f"sub-{idx}",
                "artifactDirectoryPath": str(adir),
                "lastUserInput": "parallel wave",
                "stepIdx": idx,
                "toolCall": {"id": f"tc-{idx}", "name": "edit_file", "args": {"Path": str(real_root / rel)}},
            }
            p = subprocess.run(
                [sys.executable, "-B", str(hook_script)],
                input=json.dumps(payload),
                capture_output=True,
                text=True,
                timeout=15,
            )
            return p.returncode

        with concurrent.futures.ThreadPoolExecutor(max_workers=12) as ex:
            rcs = list(ex.map(fire, enumerate(files)))
        self.assertEqual(rcs, [0] * 12)
        st = self._state()
        self.assertEqual(st.get("seq"), 12)
        self.assertEqual(len(st.get("editedFiles", [])), 12)


class TestStopGateV3(AgyHookTestBase):
    def test_continuation_active_short_circuits_before_arch_retry(self) -> None:
        (self.src / "Bad.cpp").write_text("int bad;\n", encoding="utf-8")
        self.fake_check_arch.write_text("import sys; print('ARCH FAIL'); sys.exit(1)\n", encoding="utf-8")
        self._post_edit("ImguiMapEditor/Bad.cpp")
        self.assertEqual(self._stop(continuation_active=True), {"decision": "allow"})

    def test_arch_retry_cap_keyed_on_edit_seq_not_stderr_hash(self) -> None:
        (self.src / "Err.cpp").write_text("int e;\n", encoding="utf-8")
        counter = self.root / "cnt.txt"
        counter.write_text("0", encoding="utf-8")
        self.fake_check_arch.write_text(
            "from pathlib import Path; import sys\n"
            f"p = Path(r'{counter}')\n"
            "n = int(p.read_text()) + 1; p.write_text(str(n))\n"
            "print(f'dynamic failure #{n}'); sys.exit(1)\n",
            encoding="utf-8",
        )
        self._post_edit("ImguiMapEditor/Err.cpp")
        self.assertEqual(self._stop()["decision"], "continue")
        self.assertEqual(self._stop()["decision"], "continue")
        # 3rd attempt with DIFFERENT stderr output still stops retrying on same edit seq
        res = self._stop()
        self.assertNotIn("Architecture check", res.get("reason", ""))

    def test_proactive_auditor_and_max_audits_cap(self) -> None:
        f = self.src / "Foo.cpp"
        f.write_text("int a = 1;\n", encoding="utf-8")
        self._post_edit("ImguiMapEditor/Foo.cpp", subagent=True)
        self._post_auditor()
        self.assertEqual(self._stop(), {"decision": "allow"})

        for i in range(1, agy_hook.MAX_AUDITS_PER_WAVE + 1):
            f.write_text(f"int a = {i + 1};\n", encoding="utf-8")
            self._post_edit("ImguiMapEditor/Foo.cpp", subagent=True)
            self.assertEqual(self._stop()["decision"], "continue")
        f.write_text("int a = 99;\n", encoding="utf-8")
        self._post_edit("ImguiMapEditor/Foo.cpp", subagent=True)
        self.assertEqual(self._stop(), {"decision": "allow"})

    def test_last_test_log_requires_start_line_and_supports_preset_dirs(self) -> None:
        cpp = self.src / "Baz.cpp"
        cpp.write_text("int z = 1;\n", encoding="utf-8")
        preset_log = self.src / "out" / "build" / "x64-Release" / "Testing" / "Temporary" / "LastTest.log"
        preset_log.parent.mkdir(parents=True)
        fresh_t = cpp.stat().st_mtime + 5.0

        # No Start line -> False
        preset_log.write_text("Test Passed.\n", encoding="utf-8")
        os.utime(preset_log, (fresh_t, fresh_t))
        self.assertFalse(agy_hook.has_fresh_passing_ctest_log(["ImguiMapEditor/Baz.cpp"]))

        # Failure marker -> False
        preset_log.write_text("1/1 Testing: Smoke\nTest Failed.\n", encoding="utf-8")
        os.utime(preset_log, (fresh_t, fresh_t))
        self.assertFalse(agy_hook.has_fresh_passing_ctest_log(["ImguiMapEditor/Baz.cpp"]))

        # Valid preset log -> True
        preset_log.write_text("Start 1: Smoke\nTest Passed.\nEnd testing\n", encoding="utf-8")
        os.utime(preset_log, (fresh_t, fresh_t))
        self.assertTrue(agy_hook.has_fresh_passing_ctest_log(["ImguiMapEditor/Baz.cpp"]))

    def test_verify_stamp_clears_stale_tests(self) -> None:
        cpp = self.src / "Stamped.cpp"
        cpp.write_text("int s = 1;\n", encoding="utf-8")
        stamp = self.root / "build-ninja" / agy_hook.VERIFY_STAMP_FILENAME
        stamp.parent.mkdir(parents=True)
        future_iso = (datetime.datetime.now(datetime.timezone.utc) + datetime.timedelta(seconds=30)).isoformat()
        stamp.write_text(
            json.dumps({"lastTestExitCode": 0, "lastTestTimestamp": future_iso, "testsPassed": ["BrushSmoke"]}),
            encoding="utf-8",
        )
        self._post_edit("ImguiMapEditor/Stamped.cpp")
        res = self._stop()
        self.assertEqual(res["decision"], "continue")
        self.assertNotIn("last verified passing test artifact", res["reason"])

    def test_transcript_excludes_archive_inactive_status_and_quoted_exit_plan_mode(self) -> None:
        (self.root / "docs" / "archive" / "old").mkdir(parents=True)
        (self.root / "docs" / "parity").mkdir(parents=True)
        (self.root / "docs" / "archive" / "old" / "dead.md").write_text("old", encoding="utf-8")
        (self.root / "docs" / "sup.md").write_text("---\nstatus: superseded\n---\nold\n", encoding="utf-8")
        (self.root / "docs" / "parity" / "live.md").write_text("---\nstatus: active\n---\nok\n", encoding="utf-8")
        tr = self.root / "transcript.jsonl"
        tr.write_text(
            json.dumps({
                "msg": "docs/archive/old/dead.md docs/sup.md docs/parity/live.md quoted exit_plan_mode",
            }) + "\n",
            encoding="utf-8",
        )
        docs, has_plan, is_swarm = agy_hook.extract_recent_plan_context(str(tr))
        self.assertEqual(docs, ["docs/parity/live.md"])
        self.assertFalse(has_plan)
        self.assertFalse(is_swarm)

        # Real JSON tool call marker sets has_plan=True; swarm_wait without title sets is_swarm=True
        tr2 = self.root / "transcript2.jsonl"
        tr2.write_text('{"name":"exit_plan_mode"}\n{"name":"swarm_wait"}\n', encoding="utf-8")
        _, has_plan2, is_swarm2 = agy_hook.extract_recent_plan_context(str(tr2))
        self.assertTrue(has_plan2)
        self.assertTrue(is_swarm2)

    def test_swarm_worker_and_no_helium_override_in_prompt(self) -> None:
        (self.src / "A.cpp").write_text("int a;\n", encoding="utf-8")
        (self.src / "B.cpp").write_text("int b;\n", encoding="utf-8")
        self._post_edit("ImguiMapEditor/A.cpp")
        self._post_edit("ImguiMapEditor/B.cpp")
        swarm_tr = self.root / "swarm.jsonl"
        swarm_tr.write_text("<swarm_worker>\n", encoding="utf-8")
        res_swarm = self._stop(transcript_path=swarm_tr)
        self.assertIn("4-point self-audit", res_swarm["reason"])
        self.assertNotIn("invoke_subagent", res_swarm["reason"])

        # Main session prompt uses plan-auditor without hardcoded Gemini Helium override
        (self.src / "A.cpp").write_text("int a = 2;\n", encoding="utf-8")
        self._post_edit("ImguiMapEditor/A.cpp", user_input="task-2")
        res_main = self._stop(user_input="task-2")
        self.assertIn('TypeName="plan-auditor"', res_main["reason"])
        self.assertNotIn("Gemini Helium", res_main["reason"])

    def test_header_symbol_check_includes_tests_strips_comments_and_ignores_impl_companion(self) -> None:
        ui = self.src / "UI"
        tests = self.src / "Tests"
        ui.mkdir(parents=True)
        tests.mkdir(parents=True)
        (ui / "Sample.h").write_text(
            "namespace MapEditor::UI {\n"
            "class Sample {\n"
            "public:\n"
            "  void testOnlyHelper();\n"
            "  void deadCompanionMethod();\n"
            "  void deadPublicMethod();\n"
            "};\n"
            "}\n",
            encoding="utf-8",
        )
        (tests / "SampleTests.cpp").write_text("void t(Sample &s) { s.testOnlyHelper(); }\n", encoding="utf-8")
        (ui / "SampleImpl.cpp").write_text("void Sample::deadCompanionMethod() {}\n", encoding="utf-8")
        warnings = agy_hook.find_unreferenced_new_header_symbols(["ImguiMapEditor/UI/Sample.h"])
        self.assertEqual(
            warnings,
            [
                "ImguiMapEditor/UI/Sample.h: deadCompanionMethod",
                "ImguiMapEditor/UI/Sample.h: deadPublicMethod",
            ],
        )

    def test_unreferenced_symbol_is_advisory_not_subagent_trigger(self) -> None:
        hdr = self.src / "Solo.h"
        hdr.write_text("class Solo {\npublic:\n  void orphanMethod();\n};\n", encoding="utf-8")
        self._post_edit("ImguiMapEditor/Solo.h")
        res = self._stop()
        self.assertEqual(res["decision"], "continue")
        self.assertIn("Advisory:", res["reason"])
        self.assertIn("4-point self-audit", res["reason"])
        self.assertNotIn("invoke_subagent", res["reason"])

    def test_cli_main_handles_bom_and_invalid_json(self) -> None:
        hook_script = TOOLS_DIR / "agy_hook.py"
        p_bom = subprocess.run([sys.executable, "-B", str(hook_script)], input=b"\xef\xbb\xbf{}", capture_output=True, timeout=10)
        self.assertEqual(p_bom.returncode, 0)
        self.assertEqual(p_bom.stdout.decode(), "{}")
        p_bad = subprocess.run([sys.executable, "-B", str(hook_script)], input=b"{bad", capture_output=True, timeout=10)
        self.assertEqual(p_bad.returncode, 0)
        self.assertEqual(p_bad.stdout.decode(), "{}")


if __name__ == "__main__":
    unittest.main()

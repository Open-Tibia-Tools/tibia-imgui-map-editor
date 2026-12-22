#!/usr/bin/env python3
"""Standalone unit tests for tools/agy_hook.py (isolated in temp dirs)."""

from __future__ import annotations

import os, subprocess, sys, tempfile, unittest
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
        for p in self._patches: p.start()

    def tearDown(self) -> None:
        for p in reversed(self._patches): p.stop()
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

    def _post_edit(self, rel: str, subagent: bool = False, user_input: str = "task-1") -> None:
        p = self._payload(subagent=subagent, user_input=user_input)
        p["toolCall"] = {"name": "edit_file", "args": {"Path": str(self.root / rel)}}
        agy_hook.handle_post_tool_use(p)

    def _post_cmd(self, cmd: str, result: str = "Command exited with code 0.", subagent: bool = False) -> None:
        p = self._payload(subagent=subagent)
        p["toolCall"] = {"name": "run_command", "args": {"CommandLine": cmd}}
        p["result"] = result
        agy_hook.handle_post_tool_use(p)

    def _post_auditor(self, error: str = "") -> None:
        p = self._payload(subagent=False)
        p["toolCall"] = {"name": "invoke_subagent", "args": {"TypeName": "plan-auditor"}}
        if error:
            p["error"] = error
        agy_hook.handle_post_tool_use(p)

    def _stop(self, user_input: str = "task-1") -> dict:
        p = self._payload(subagent=False, user_input=user_input)
        p["terminationReason"], p["fullyIdle"] = "NO_TOOL_CALL", True
        return agy_hook.handle_stop(p)


class TestPreToolUseGuards(AgyHookTestBase):
    def test_denies_lookup_tables_and_ext_allows_normal(self) -> None:
        for bad in (
            r"E:\repo\ImguiMapEditor\Services\Brushes\WallLookupTable.inc",
            "ImguiMapEditor/Services/Brushes/BorderLookupTable.inc",
            "ImguiMapEditor/ext/imguinotify/ImGuiNotify.hpp",
            "/abs/ImguiMapEditor/ext/stb/stb_image.h",
        ):
            self.assertEqual(agy_hook.handle_pre_tool_use({"toolCall": {"args": {"Path": bad}}}).get("decision"), "deny")
        for ok in ("ImguiMapEditor/Brushes/BrushController.cpp", "tools/agy_hook.py", ""):
            self.assertEqual(agy_hook.handle_pre_tool_use({"toolCall": {"args": {"Path": ok}}}), {})


class TestStopLoopAndAuditTracking(AgyHookTestBase):
    def test_proactive_auditor_allows_stop_without_loop(self) -> None:
        f = self.src / "Foo.cpp"
        f.write_text("int a = 1;\n", encoding="utf-8")
        self._post_edit("ImguiMapEditor/Foo.cpp", subagent=True)
        self._post_cmd("python tools/check_arch.py", subagent=True)
        self._post_cmd("ctest --test-dir build-ninja", subagent=True)
        self._post_auditor()
        self.assertEqual(self._stop(), {"decision": "allow"})

        # Failed auditor must NOT satisfy audited_after_edits after a new edit
        f.write_text("int a = 2;\n", encoding="utf-8")
        self._post_edit("ImguiMapEditor/Foo.cpp", subagent=True)
        self._post_auditor(error="subagent timeout")
        self.assertEqual(self._stop().get("decision"), "continue")
        # Stopping again on the same wave signature allows without looping
        self.assertEqual(self._stop(), {"decision": "allow"})

    def test_max_audits_per_wave_hard_cap(self) -> None:
        f = self.src / "Cap.cpp"
        for i in range(1, agy_hook.MAX_AUDITS_PER_WAVE + 1):
            f.write_text(f"int v = {i};\n", encoding="utf-8")
            self._post_edit("ImguiMapEditor/Cap.cpp")
            self.assertEqual(self._stop().get("decision"), "continue")
        # Next edit hits MAX_AUDITS_PER_WAVE upper bound and allows cleanly
        f.write_text("int v = 99;\n", encoding="utf-8")
        self._post_edit("ImguiMapEditor/Cap.cpp")
        self.assertEqual(self._stop(), {"decision": "allow"})


class TestSubagentAndCtestLogTracking(AgyHookTestBase):
    def test_subagent_run_command_clears_stale_tests(self) -> None:
        bar = self.src / "Bar.cpp"
        bar.write_text("int b = 1;\n", encoding="utf-8")
        self._post_edit("ImguiMapEditor/Bar.cpp", subagent=True)
        # Background task notice must NOT count as a completed pass
        self._post_cmd("ctest --test-dir build-ninja", result="Tool is running as a background task", subagent=True)
        res1 = self._stop()
        self.assertEqual(res1.get("decision"), "continue")
        self.assertIn("code was modified after the last passing build/test", res1["reason"])

        # Subagent passing ctest + check_arch symmetrically clears stale_tests
        bar.write_text("int b = 2;\n", encoding="utf-8")
        self._post_edit("ImguiMapEditor/Bar.cpp", subagent=True)
        self._post_cmd("python tools/check_arch.py", subagent=True)
        self._post_cmd("ctest --test-dir build-ninja", subagent=True)
        res2 = self._stop()
        self.assertEqual(res2.get("decision"), "continue")
        self.assertNotIn("code was modified after the last passing build/test", res2["reason"])

    def test_last_test_log_fallback_handles_mtime_and_failures(self) -> None:
        cpp = self.src / "Baz.cpp"
        cpp.write_text("int z = 1;\n", encoding="utf-8")
        log = self.root / "build-ninja" / "Testing" / "Temporary" / "LastTest.log"
        log.parent.mkdir(parents=True)
        self.assertFalse(agy_hook.has_fresh_passing_ctest_log(["ImguiMapEditor/Baz.cpp"]))

        # Stale mtime -> False
        log.write_text("Test Passed.\n", encoding="utf-8")
        old_t = cpp.stat().st_mtime - 10.0
        os.utime(log, (old_t, old_t))
        self.assertFalse(agy_hook.has_fresh_passing_ctest_log(["ImguiMapEditor/Baz.cpp"]))

        # Fresh mtime with failure marker -> False
        log.write_text("Test Passed.\nTest Failed.\n", encoding="utf-8")
        fresh_t = cpp.stat().st_mtime + 5.0
        os.utime(log, (fresh_t, fresh_t))
        self.assertFalse(agy_hook.has_fresh_passing_ctest_log(["ImguiMapEditor/Baz.cpp"]))

        # Fresh mtime with passing run -> True & suppresses stale_tests in handle_stop
        log.write_text("Start 1: Smoke\nTest Passed.\nEnd testing\n", encoding="utf-8")
        os.utime(log, (fresh_t, fresh_t))
        self.assertTrue(agy_hook.has_fresh_passing_ctest_log(["ImguiMapEditor/Baz.cpp"]))
        self._post_edit("ImguiMapEditor/Baz.cpp", subagent=True)
        res = self._stop()
        self.assertEqual(res.get("decision"), "continue")
        self.assertNotIn("code was modified after the last passing build/test", res["reason"])


class TestHeaderSymbolScopeFiltering(AgyHookTestBase):
    def test_private_members_and_header_only_helpers_not_flagged(self) -> None:
        ui = self.src / "UI"
        ui.mkdir(parents=True)
        hdr, cpp, caller = ui / "SampleDialog.h", ui / "SampleDialog.cpp", ui / "Caller.cpp"
        hdr.write_text("class SampleDialog {\npublic:\n  void existingApi();\n};\n", encoding="utf-8")
        cpp.write_text('#include "SampleDialog.h"\nvoid SampleDialog::existingApi() {}\n', encoding="utf-8")
        caller.write_text('#include "SampleDialog.h"\nvoid run(SampleDialog &d) { d.openDialog(); }\n', encoding="utf-8")
        self._git("add", ".")
        self._git("commit", "-m", "init")

        hdr.write_text(
            "namespace MapEditor::UI {\n"
            "class SampleDialog {\n"
            "  void implicitPrivateMethod();\n"
            "  int implicit_secret = 0;\n"
            "public:\n"
            "  void existingApi();\n"
            "  void openDialog();\n"
            "  void deadPublicMethod();\n"
            "  void multiLineMethod(\n"
            "      bool param_with_default = true);\n"
            "  int inlineGetter() const {\n"
            "    int local_variable = 0;\n"
            "    return local_variable;\n"
            "  }\n"
            "  bool trailing_member_ = false;\n"
            "protected:\n"
            "  void protectedHook();\n"
            "private:\n"
            "  template <class T>\n"
            "  void privateTemplate(T val);\n"
            "  struct PrivateNode { int internal_val = 0; };\n"
            "  void privateHelper();\n"
            "  std::string pending_close_title_;\n"
            "  int private_plain_count = 0;\n"
            "};\n"
            "struct PublicConfig {\n"
            "  int unused_limit = 5;\n"
            "private:\n"
            "  int hidden_limit = 9;\n"
            "};\n"
            "} // namespace\n",
            encoding="utf-8",
        )
        # Untracked header-only file (no sibling .cpp)
        (ui / "HeaderOnlyUtil.h").write_text(
            "namespace MapEditor::UI {\n"
            "inline void internalHelper() {}\n"
            "inline void publicEntry() { internalHelper(); }\n"
            "inline void orphanHeaderApi() {}\n"
            "}\n",
            encoding="utf-8",
        )
        caller.write_text(
            '#include "SampleDialog.h"\n'
            "void run(SampleDialog &d) { d.openDialog(); d.multiLineMethod(); d.inlineGetter(); MapEditor::UI::publicEntry(); }\n",
            encoding="utf-8",
        )
        warnings = agy_hook.find_unreferenced_new_header_symbols([
            "ImguiMapEditor/UI/SampleDialog.h",
            "ImguiMapEditor/UI/HeaderOnlyUtil.h",
        ])
        self.assertEqual(
            warnings,
            [
                "ImguiMapEditor/UI/SampleDialog.h: deadPublicMethod",
                "ImguiMapEditor/UI/SampleDialog.h: unused_limit",
                "ImguiMapEditor/UI/HeaderOnlyUtil.h: orphanHeaderApi",
            ],
        )


if __name__ == "__main__":
    unittest.main()

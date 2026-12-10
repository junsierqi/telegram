"""Dependency contracts and execution boundaries for the validator sweep."""

from __future__ import annotations

import argparse
import ast
import contextlib
import io
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts import _sweep_validators as sweep


def required_options(path: Path) -> set[str]:
    options = set()
    for node in ast.walk(ast.parse(path.read_text(encoding="utf-8-sig"))):
        if not isinstance(node, ast.Call) or not isinstance(node.func, ast.Attribute):
            continue
        if node.func.attr != "add_argument":
            continue
        required = any(
            keyword.arg == "required" and isinstance(keyword.value, ast.Constant)
            and keyword.value.value is True for keyword in node.keywords
        )
        if required:
            options.update(
                value.value for value in node.args
                if isinstance(value, ast.Constant) and isinstance(value.value, str)
                and value.value.startswith("--")
            )
    return options


class ValidatorSweepTest(unittest.TestCase):
    def setUp(self) -> None:
        self.temporary = tempfile.TemporaryDirectory(prefix="validator-sweep-test-")
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name).resolve()
        self.args = argparse.Namespace(
            build_dir=[self.root], qt_bin=self.root / "qt", reference_root=self.root / "ref",
            typing_renderer=self.root / "renderer", evidence_root=self.root / "evidence",
        )

    def binary(self, stem: str, relative: str = "") -> Path:
        suffix = ".exe" if sys.platform == "win32" else ""
        path = self.root / relative / (stem + suffix)
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"declared filesystem fixture; never executed")
        return path

    def plan(self, name: str, **kwargs) -> sweep.ValidationPlan:
        return sweep.plan_validator(
            sweep.REPO / "scripts" / name, self.args, [self.root], {}, **kwargs
        )

    def test_every_actual_required_cli_option_is_routed(self) -> None:
        # Independently derive requirements from consumers, not the routing table.
        stems = set(sweep.BINARY_ARGUMENTS.values())
        for mapping in sweep.EXECUTABLE_ARGUMENTS.values():
            stems.update(mapping.values())
        for stem in stems:
            self.binary(stem)
        checked = 0
        for path in sorted((sweep.REPO / "scripts").glob("validate_*.py")):
            required = required_options(path)
            if not required:
                continue
            plan = self.plan(path.name, platform="win32")
            with self.subTest(consumer=path.name):
                self.assertFalse(plan.skip)
                self.assertFalse(required - set(plan.command), required - set(plan.command))
                accepted = {
                    argument.value
                    for node in ast.walk(ast.parse(path.read_text(encoding="utf-8-sig")))
                    if isinstance(node, ast.Call) and isinstance(node.func, ast.Attribute)
                    and node.func.attr == "add_argument"
                    for argument in node.args
                    if isinstance(argument, ast.Constant) and isinstance(argument.value, str)
                    and argument.value.startswith("--")
                }
                supplied = {value for value in plan.command if value.startswith("--")}
                self.assertFalse(supplied - accepted, supplied - accepted)
                for option in required:
                    value = plan.command[plan.command.index(option) + 1]
                    self.assertFalse(value.startswith("--"), (option, value))
                checked += 1
        self.assertGreater(checked, 50)

    def test_executable_targets_exist_in_actual_cmake(self) -> None:
        targets = set()
        paths = list((sweep.REPO / "client").rglob("CMakeLists.txt"))
        paths += list((sweep.REPO / "client/cmake").glob("*.cmake"))
        for path in paths:
            targets.update(re.findall(r"add_executable\(\s*([\w_]+)", path.read_text()))
        routed = set(sweep.BINARY_ARGUMENTS.values())
        for mapping in sweep.EXECUTABLE_ARGUMENTS.values():
            routed.update(mapping.values())
        self.assertFalse(routed - targets, routed - targets)

    def test_flat_nested_and_standalone_outputs(self) -> None:
        for relative in ("", "Release", "client/src/Release", "client/src/core/Debug"):
            with self.subTest(relative=relative):
                binary = self.binary("owned_test", relative)
                self.assertEqual(sweep.find_built_binary("owned_test", [binary.parent]), binary)
                self.assertEqual(sweep.find_built_binary("owned_test", [self.root]), binary)
                binary.unlink()

    def test_explicit_root_does_not_fall_back_to_other_builds_or_override(self) -> None:
        outside = self.binary("core_service_chain_test", "other")
        self.assertIsNone(sweep.find_built_binary("core_service_chain_test", [self.root / "empty"]))
        plan = sweep.plan_validator(
            sweep.REPO / "scripts/validate_core_service_chain.py", self.args,
            [self.root / "empty"], {"TELEGRAM_CORE_SERVICE_CHAIN_BINARY": str(outside)},
        )
        self.assertIn("SKIP_NO_BINARY", plan.skip)
        self.args.build_dir = []
        plan = sweep.plan_validator(
            sweep.REPO / "scripts/validate_core_service_chain.py", self.args, [],
            {"TELEGRAM_CORE_SERVICE_CHAIN_BINARY": str(outside)},
        )
        self.assertIn(str(outside), plan.command)

    def test_missing_companion_qt_reference_and_platform_are_explicit_skips(self) -> None:
        self.binary("app_desktop")
        self.assertIn("call_control_test", self.plan("validate_desktop_call_authorization.py").skip)
        self.args.qt_bin = None
        self.assertIn("SKIP_NO_QT", self.plan("validate_desktop_account_runtime.py").skip)
        self.args.reference_root = None
        self.assertIn("SKIP_NO_REFERENCE", self.plan("validate_desktop_keys_legend.py").skip)
        self.assertIn(
            "SKIP_PLATFORM", self.plan("validate_desktop_account_runtime.py", platform="linux").skip
        )
        self.assertIn(
            "SKIP_PLATFORM", self.plan("validate_desktop_cache_storage.py", platform="linux").skip
        )
        self.assertIn("SKIP_EXTERNAL", self.plan("validate_postgres_repository.py").skip)

    def test_evidence_paths_are_separate_and_readiness_uses_actual_source(self) -> None:
        self.binary("contact_details_test")
        first = self.plan("validate_contact_details_sdk.py")
        second = self.plan("validate_attachment_fixture_ready.py")
        first_path = first.command[first.command.index("--evidence-dir") + 1]
        second_path = second.command[second.command.index("--evidence-dir") + 1]
        self.assertNotEqual(first_path, second_path)
        self.assertEqual(second.command[second.command.index("--source") + 1], str(sweep.REPO))
        self.assertFalse(self.args.evidence_root.exists())

    def test_dry_plan_runs_nothing_and_uses_qt_environment(self) -> None:
        qt = self.root / "qt"
        qt.mkdir()
        binary = self.binary("app_desktop")
        output = self.root / "plan.json"
        evidence = self.root / "uncreated-evidence"
        with patch.dict(os.environ, {"TELEGRAM_QT_BIN": str(qt)}), \
                patch.object(sweep.subprocess, "run", side_effect=AssertionError("unexpected run")), \
                contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(sweep.main([
                "--only", "validate_desktop_account_runtime.py", "--build-dir", str(self.root),
                "--evidence-root", str(evidence), "--plan-json", str(output),
            ]), 0)
        plan = json.loads(output.read_text())
        self.assertEqual(len(plan), 1)
        if sys.platform == "win32":
            self.assertIn(str(qt), plan[0]["command"])
            self.assertIn(str(binary), plan[0]["command"])
        else:
            self.assertIn("SKIP_PLATFORM", plan[0]["skip"])
        self.assertFalse(evidence.exists())

    def test_unknown_selection_and_existing_evidence_are_rejected(self) -> None:
        with contextlib.redirect_stderr(io.StringIO()):
            with self.assertRaises(SystemExit) as error:
                sweep.main(["--only", "nonexistent.py"])
            self.assertEqual(error.exception.code, 2)
            with self.assertRaises(SystemExit) as error:
                sweep.main(["--only", "validate_ci_workflow.py", "--evidence-root", str(self.root)])
            self.assertEqual(error.exception.code, 2)

    def test_selected_execution_runs_only_the_named_script(self) -> None:
        scripts = self.root / "scripts"
        scripts.mkdir()
        marker = self.root / "executed"
        (scripts / "validate_selected.py").write_text(
            f"from pathlib import Path\nPath({str(marker)!r}).write_text('selected')\n",
            encoding="utf-8",
        )
        (scripts / "validate_other.py").write_text("raise RuntimeError('must not run')\n")
        with patch.object(sweep, "REPO", self.root), contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(sweep.main([
                "--only", "validate_selected.py", "--build-dir", str(self.root),
            ]), 0)
        self.assertEqual(marker.read_text(), "selected")

    def test_explicit_build_clears_inherited_core_override_for_optional_consumers(self) -> None:
        with patch.dict(os.environ, {"TELEGRAM_CORE_SERVICE_CHAIN_BINARY": "other-build"}), \
                patch.object(sweep, "run_plans", return_value=0) as run:
            self.assertEqual(sweep.main([
                "--only", "validate_call_busy.py", "--build-dir", str(self.root),
            ]), 0)
        self.assertNotIn("TELEGRAM_CORE_SERVICE_CHAIN_BINARY", run.call_args.args[1])

    def test_real_subprocess_failure_is_not_hidden_by_pass_or_skip(self) -> None:
        good = self.root / "good.py"
        good.write_text('print("fixture success")\n', encoding="utf-8")
        bad = self.root / "bad.py"
        bad.write_text('import sys\nprint("fixture failure 中文")\nsys.exit(7)\n', encoding="utf-8")
        plans = [
            sweep.ValidationPlan("good.py", (sys.executable, str(good))),
            sweep.ValidationPlan("bad.py", (sys.executable, str(bad))),
            sweep.ValidationPlan("absent.py", skip="SKIP_NO_BINARY (declared fixture)"),
        ]
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            result = sweep.run_plans(plans, {**os.environ, "PYTHONIOENCODING": "utf-8"})
        self.assertEqual(result, 1)
        self.assertIn("rc=7", output.getvalue())
        self.assertIn("fixture failure 中文", output.getvalue())
        self.assertIn("1 passed | 1 failed | 1 skipped", output.getvalue())

    def test_timeouts_keep_original_limits_and_failure_status(self) -> None:
        plan = sweep.ValidationPlan("validate_desktop_preview_ui.py", ("fixture",))
        with patch.object(sweep.subprocess, "run", side_effect=subprocess.TimeoutExpired("fixture", 750)) as run, \
                contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(sweep.run_plans([plan], {}), 1)
        self.assertEqual(run.call_args.kwargs["timeout"], 750)
        self.assertEqual(sweep.COMMAND_TIMEOUTS["validate_desktop_ui_workflows.py"], 660)

    def test_import_has_no_execution_or_output(self) -> None:
        result = subprocess.run(
            [sys.executable, "-c", "from scripts import _sweep_validators"],
            cwd=sweep.REPO, capture_output=True, text=True, timeout=20, check=False,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "")
        self.assertEqual(result.stderr, "")


if __name__ == "__main__":
    unittest.main()

"""Dependency contracts and execution boundaries for the validator sweep."""

from __future__ import annotations

import argparse
import hashlib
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
from scripts import merge_validator_shards as merge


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
            source_manifest=None,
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
            platforms = sweep.NEEDS_PLATFORM.get(path.name, {"win32"})
            platform = "win32" if "win32" in platforms else sorted(platforms)[0]
            plan = self.plan(path.name, platform=platform)
            with self.subTest(consumer=path.name):
                if path.name in sweep.EXTERNAL_ONLY:
                    self.assertIn("SKIP_EXTERNAL", plan.skip)
                    self.assertFalse(plan.command)
                    continue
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
        routed.update(sweep.OPTIONAL_BINARY_ARGUMENTS.values())
        for mapping in sweep.EXECUTABLE_ARGUMENTS.values():
            routed.update(mapping.values())
        self.assertFalse(routed - targets, routed - targets)

    def test_business_bot_chats_retains_api_checks_and_adds_present_sdk(self) -> None:
        name = "validate_business_bot_chats.py"
        without = self.plan(name)
        self.assertFalse(without.skip)
        self.assertNotIn("--sdk", without.command)
        self.assertIn("--evidence-dir", without.command)
        self.assertEqual(
            without.command[without.command.index("--evidence-dir") + 1],
            str(self.args.evidence_root / "validate_business_bot_chats"),
        )
        binary = self.binary("business_bot_chats_sdk_test")
        present = self.plan(name)
        self.assertFalse(present.skip)
        self.assertIn("--sdk", present.command)
        self.assertEqual(present.command[present.command.index("--sdk") + 1], str(binary.resolve()))
        self.assertNotIn("--binary", present.command)
        self.assertNotIn("--qt-bin", present.command)

    def test_optional_sdk_does_not_skip_real_service_checks(self) -> None:
        for name, target in sweep.OPTIONAL_BINARY_ARGUMENTS.items():
            with self.subTest(consumer=name):
                without_sdk = self.plan(name)
                self.assertFalse(without_sdk.skip)
                self.assertNotIn("--binary", without_sdk.command)
                binary = self.binary(target)
                with_sdk = self.plan(name)
                self.assertEqual(with_sdk.command[with_sdk.command.index("--binary") + 1], str(binary))
                binary.unlink()

    def test_result_report_keeps_failure_logs_and_skips_separate(self) -> None:
        good = self.root / "good.py"
        good.write_text('print("real owned child success")\n')
        bad = self.root / "bad.py"
        bad.write_text('import sys\nprint("owned failure details", file=sys.stderr)\nsys.exit(7)\n')
        report = self.root / "results.json"
        plans = [sweep.ValidationPlan("good.py", (sys.executable, str(good))),
                 sweep.ValidationPlan("bad.py", (sys.executable, str(bad))),
                 sweep.ValidationPlan("missing.py", skip="SKIP_NO_BINARY (owned fixture)")]
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(sweep.run_plans(plans, os.environ.copy(), result_path=report), 1)
        result = json.loads(report.read_text())
        self.assertTrue(result["completed"])
        self.assertEqual((result["passed"], result["failed"], result["skipped"]), (1, 1, 1))
        failure = result["results"][1]
        self.assertEqual(failure["returncode"], 7)
        self.assertIn("owned failure details", Path(failure["stderr"]).read_text())
        self.assertEqual(result["results"][2]["reason"], plans[2].skip)

    def test_source_manifest_routes_only_to_existing_consumers(self) -> None:
        manifest = self.root / "source.json"
        manifest.write_text('{"frozen_inputs": {}}\n', encoding="utf-8")
        self.args.source_manifest = manifest
        routed = set()
        for path in (sweep.REPO / "scripts").glob("validate_*.py"):
            plan = self.plan(path.name)
            if "--source-manifest" in plan.command:
                routed.add(path.name)
                self.assertEqual(plan.command[plan.command.index("--source-manifest") + 1], str(manifest))
        self.assertEqual(routed, {
            "validate_media_album_uploads.py", "validate_scheduled_media_albums.py",
        })

    def test_missing_source_manifest_is_rejected(self) -> None:
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as error:
            sweep.main(["--only", "validate_ci_workflow.py",
                        "--source-manifest", str(self.root / "missing.json")])
        self.assertEqual(error.exception.code, 2)

    def test_scheduled_splits_selects_native_only_with_binary_and_qt(self) -> None:
        name = "validate_scheduled_photo_splits.py"
        self.args.qt_bin = None
        without_both = self.plan(name)
        self.assertFalse(without_both.skip)
        self.assertIn("--api-only", without_both.command)
        binary = self.binary("app_desktop")
        without_qt = self.plan(name)
        self.assertIn("--api-only", without_qt.command)
        self.assertNotIn("--binary", without_qt.command)
        self.assertNotIn(str(binary), without_qt.command)
        self.args.qt_bin = self.root / "qt"
        native = self.plan(name)
        self.assertFalse(native.skip)
        self.assertNotIn("--api-only", native.command)
        self.assertEqual(native.command[native.command.index("--binary") + 1], str(binary))
        self.assertEqual(native.command[native.command.index("--qt-bin") + 1], str(self.args.qt_bin))
        binary.unlink()
        without_binary = self.plan(name)
        self.assertIn("--api-only", without_binary.command)
        self.assertNotIn("--qt-bin", without_binary.command)

    def test_result_report_survives_interruption_and_preserves_timeout_output(self) -> None:
        report = self.root / "interrupted.json"
        timeout = subprocess.TimeoutExpired(["owned"], 200, output=b"partial output", stderr=b"partial error")
        plans = [sweep.ValidationPlan("timeout.py", ("owned",)),
                 sweep.ValidationPlan("interrupted.py", ("owned",))]
        with patch.object(sweep, "_run_validator", side_effect=[timeout, KeyboardInterrupt]), \
                contextlib.redirect_stdout(io.StringIO()), self.assertRaises(KeyboardInterrupt):
            sweep.run_plans(plans, {}, result_path=report)
        result = json.loads(report.read_text())
        self.assertFalse(result["completed"])
        self.assertEqual(result["failed"], 1)
        self.assertEqual(Path(result["results"][0]["stdout"]).read_text(), "partial output")
        self.assertEqual(Path(result["results"][0]["stderr"]).read_text(), "partial error")

    def test_sdk_only_optional_cli_consumers_require_actual_binary(self) -> None:
        names = (
            "validate_call_replacement.py",
            "validate_conference_invitation_replacement.py",
            "validate_conference_replacement.py",
        )
        for name in names:
            with self.subTest(name=name):
                self.assertIn("SKIP_NO_BINARY", self.plan(name).skip)
        binary = self.binary("core_service_chain_test")
        for name in names:
            with self.subTest(name=name):
                plan = self.plan(name)
                self.assertFalse(plan.skip)
                self.assertEqual(plan.command[plan.command.index("--binary") + 1], str(binary))

    def test_flat_nested_and_standalone_outputs(self) -> None:
        for relative in ("", "Release", "client/src/Release", "client/src/core/Debug"):
            with self.subTest(relative=relative):
                binary = self.binary("owned_test", relative)
                self.assertEqual(sweep.find_built_binary("owned_test", [binary.parent]), binary)
                self.assertEqual(sweep.find_built_binary("owned_test", [self.root]), binary)
                binary.unlink()

    def bundle(self, stem: str, relative: str = "") -> Path:
        path = self.root / relative / (stem + ".app") / "Contents" / "MacOS" / stem
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"declared macOS bundle fixture; never executed")
        return path

    def test_darwin_bundle_flat_config_and_nested_outputs(self) -> None:
        with patch.object(sweep.sys, "platform", "darwin"):
            for relative in (
                "", "Release", "Debug", "client/src", "client/src/Release", "client/src/core/Debug",
            ):
                with self.subTest(relative=relative):
                    binary = self.bundle("owned_test", relative)
                    self.assertEqual(sweep.find_built_binary("owned_test", [self.root]), binary)
                    self.assertEqual(sweep.find_built_binary("owned_test", [binary.parents[3]]), binary)
                    binary.unlink()

    def test_darwin_bundle_requires_matching_inner_file(self) -> None:
        with patch.object(sweep.sys, "platform", "darwin"):
            inner = self.root / "owned_test.app/Contents/MacOS/owned_test"
            inner.mkdir(parents=True)
            self.assertIsNone(sweep.find_built_binary("owned_test", [self.root]))
            inner.rmdir()
            inner.with_name("wrong_test").write_bytes(b"wrong inner name; never executed")
            self.assertIsNone(sweep.find_built_binary("owned_test", [self.root]))
            outside = self.bundle("owned_test", "outside")
            self.assertIsNone(sweep.find_built_binary("owned_test", [self.root]))
            self.assertEqual(sweep.find_built_binary("owned_test", [outside.parents[3]]), outside)

    def test_darwin_bundle_and_flat_choose_newest_inner_file(self) -> None:
        with patch.object(sweep.sys, "platform", "darwin"):
            flat = self.binary("owned_test")
            bundle = self.bundle("owned_test")
            stamp = 1_700_000_000_000_000_000
            os.utime(flat, ns=(stamp, stamp))
            os.utime(bundle, ns=(stamp + 10_000_000, stamp + 10_000_000))
            self.assertEqual(sweep.find_built_binary("owned_test", [self.root]), bundle)
            os.utime(flat, ns=(stamp + 20_000_000, stamp + 20_000_000))
            self.assertEqual(sweep.find_built_binary("owned_test", [self.root]), flat)
            os.utime(bundle, ns=(stamp + 20_000_000, stamp + 20_000_000))
            self.assertEqual(sweep.find_built_binary("owned_test", [self.root]), flat)

    def test_windows_and_linux_keep_flat_binary_contract(self) -> None:
        for platform in ("win32", "linux"):
            with self.subTest(platform=platform), patch.object(sweep.sys, "platform", platform):
                self.bundle("owned_test")
                self.assertIsNone(sweep.find_built_binary("owned_test", [self.root]))
                flat = self.binary("owned_test")
                self.assertEqual(sweep.find_built_binary("owned_test", [self.root]), flat)
                flat.unlink()

    def test_darwin_required_desktop_consumer_uses_bundle(self) -> None:
        with patch.object(sweep.sys, "platform", "darwin"):
            binary = self.bundle("app_desktop", "client/src")
            plan = self.plan("validate_desktop_ui_workflows.py", platform="darwin")
            self.assertFalse(plan.skip)
            self.assertEqual(plan.command[plan.command.index("--binary") + 1], str(binary))
            self.assertNotIn("--require-native-audio", plan.command)
            binary.unlink()
            self.assertIn(
                "SKIP_NO_BINARY (app_desktop)",
                self.plan("validate_desktop_ui_workflows.py", platform="darwin").skip,
            )

    def test_darwin_optional_desktop_consumer_uses_bundle(self) -> None:
        with patch.object(sweep.sys, "platform", "darwin"):
            self.binary("business_links_test")
            binary = self.bundle("app_desktop", "client/src")
            plan = self.plan("validate_business_qr_sharing.py", platform="darwin")
            self.assertFalse(plan.skip)
            self.assertEqual(plan.command[plan.command.index("--desktop-binary") + 1], str(binary))
            binary.unlink()
            plan = self.plan("validate_business_qr_sharing.py", platform="darwin")
            self.assertFalse(plan.skip)
            self.assertNotIn("--desktop-binary", plan.command)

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
        self.binary("call_control_test")
        self.assertIn("call_authorization_test", self.plan("validate_desktop_call_authorization.py").skip)
        controller = self.binary("call_authorization_test")
        authorization = self.plan("validate_desktop_call_authorization.py")
        self.assertFalse(authorization.skip)
        self.assertEqual(
            authorization.command[authorization.command.index("--controller-binary") + 1],
            str(controller),
        )
        self.args.qt_bin = None
        self.assertIn("SKIP_NO_QT", self.plan("validate_desktop_account_runtime.py", platform="win32").skip)
        self.args.reference_root = None
        self.assertIn("SKIP_NO_REFERENCE", self.plan("validate_desktop_keys_legend.py").skip)
        self.assertIn(
            "SKIP_PLATFORM", self.plan("validate_desktop_account_runtime.py", platform="linux").skip
        )
        self.assertIn(
            "SKIP_PLATFORM", self.plan("validate_desktop_cache_storage.py", platform="linux").skip
        )
        self.assertIn("SKIP_EXTERNAL", self.plan("validate_postgres_repository.py").skip)
        self.assertIn(
            "SKIP_PLATFORM", self.plan("validate_windows_native_diagnostics.py", platform="linux").skip
        )
        self.assertIn(
            "SKIP_NO_QT", self.plan("validate_windows_native_diagnostics.py", platform="win32").skip
        )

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
        with patch.dict(os.environ, {"TELEGRAM_CORE_SERVICE_CHAIN_BINARY": "other-build",
                                     "TELEGRAM_NOTIFICATION_TONES_TEST_BINARY": "other-tone-build"}), \
                patch.object(sweep, "run_plans", return_value=0) as run:
            self.assertEqual(sweep.main([
                "--only", "validate_call_busy.py", "--build-dir", str(self.root),
            ]), 0)
        self.assertNotIn("TELEGRAM_CORE_SERVICE_CHAIN_BINARY", run.call_args.args[1])
        self.assertNotIn("TELEGRAM_NOTIFICATION_TONES_TEST_BINARY", run.call_args.args[1])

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
        with patch.object(sweep, "_run_validator", side_effect=subprocess.TimeoutExpired("fixture", 750)) as run, \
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

    def test_portable_tls_requires_platform_binary_qt_and_evidence(self) -> None:
        for name, target in (("validate_portable_tls.py", "portable_tls_test"),
                             ("validate_desktop_tls_runtime.py", "app_desktop")):
            self.assertIn("SKIP_PLATFORM", self.plan(name, platform="win32").skip)
            self.assertIn("SKIP_NO_BINARY", self.plan(name, platform="linux").skip)
            binary = self.binary(target)
            for platform in ("linux", "darwin"):
                plan = self.plan(name, platform=platform)
                self.assertFalse(plan.skip)
                self.assertEqual(plan.command[plan.command.index("--binary") + 1], str(binary))
                self.assertEqual(plan.command[plan.command.index("--evidence-dir") + 1],
                                 str(self.args.evidence_root / Path(name).stem))
                self.assertNotIn("--tls-insecure", plan.command)
            if target == "app_desktop":
                self.args.qt_bin = None
                self.assertIn("SKIP_NO_QT", self.plan(name, platform="linux").skip)
            binary.unlink()


    def test_story_management_api_runs_without_optional_sdk(self) -> None:
        name = "validate_story_management.py"
        self.args.qt_bin = None
        plan = self.plan(name)
        self.assertFalse(plan.skip)
        self.assertNotIn("--binary", plan.command)
        self.assertIn("--evidence-dir", plan.command)
        binary = self.binary("story_management_test")
        plan = self.plan(name)
        self.assertFalse(plan.skip)
        self.assertEqual(plan.command[plan.command.index("--binary") + 1], str(binary))
        self.assertNotIn("--qt-bin", plan.command)

    def test_story_archive_api_and_native_routes(self) -> None:
        api = self.plan("validate_story_archive.py")
        self.assertFalse(api.skip)
        self.assertNotIn("--binary", api.command)
        self.assertIn("--evidence-dir", api.command)
        name = "validate_desktop_story_archive.py"
        self.assertIn("SKIP_NO_BINARY", self.plan(name).skip)
        binary = self.binary("app_desktop")
        for platform in ("win32", "linux", "darwin"):
            plan = self.plan(name, platform=platform)
            self.assertFalse(plan.skip)
            self.assertEqual(plan.command[plan.command.index("--binary") + 1], str(binary))
            self.assertIn("--qt-bin", plan.command)
            self.assertEqual(plan.command[plan.command.index("--case") + 1], "post")
        self.args.qt_bin = None
        self.assertIn("SKIP_NO_QT", self.plan(name).skip)

    def test_story_recent_api_and_native_routes(self) -> None:
        api = self.plan("validate_story_recent.py")
        self.assertFalse(api.skip)
        self.assertNotIn("--binary", api.command)
        self.assertIn("--evidence-dir", api.command)
        name = "validate_desktop_story_recent.py"
        self.assertIn("SKIP_NO_BINARY", self.plan(name).skip)
        binary = self.binary("app_desktop")
        for platform in ("win32", "linux", "darwin"):
            plan = self.plan(name, platform=platform)
            self.assertFalse(plan.skip)
            self.assertEqual(plan.command[plan.command.index("--binary") + 1], str(binary))
            self.assertIn("--qt-bin", plan.command)
            self.assertEqual(plan.command[plan.command.index("--case") + 1], "photo")
        self.args.qt_bin = None
        self.assertIn("SKIP_NO_QT", self.plan(name).skip)

    def test_story_albums_api_and_native_routes(self) -> None:
        api = self.plan("validate_story_album_reorder.py")
        self.assertFalse(api.skip)
        self.assertNotIn("--binary", api.command)
        self.assertIn("--evidence-dir", api.command)
        name = "validate_desktop_story_albums.py"
        self.assertIn("SKIP_NO_BINARY", self.plan(name).skip)
        binary = self.binary("app_desktop")
        for platform in ("win32", "linux", "darwin"):
            plan = self.plan(name, platform=platform)
            self.assertFalse(plan.skip)
            self.assertEqual(plan.command[plan.command.index("--binary") + 1], str(binary))
            self.assertIn("--qt-bin", plan.command)
            self.assertEqual(plan.command[plan.command.index("--case") + 1], "tabs")
        self.args.qt_bin = None
        self.assertIn("SKIP_NO_QT", self.plan(name).skip)

    def test_album_reorder_optional_core_binary(self) -> None:
        name = "validate_story_album_reorder.py"
        self.assertNotIn("--binary", self.plan(name).command)
        binary = self.binary("story_albums_test")
        plan = self.plan(name)
        self.assertFalse(plan.skip)
        self.assertEqual(plan.command[plan.command.index("--binary") + 1], str(binary))

    def test_story_management_native_never_falls_back_to_api_only(self) -> None:
        name = "validate_desktop_story_management.py"
        self.assertIn("SKIP_NO_BINARY", self.plan(name).skip)
        binary = self.binary("app_desktop")
        for platform in ("win32", "linux", "darwin"):
            plan = self.plan(name, platform=platform)
            self.assertFalse(plan.skip)
            self.assertEqual(plan.command[plan.command.index("--binary") + 1], str(binary))
            self.assertEqual(plan.command[plan.command.index("--qt-bin") + 1], str(self.args.qt_bin))
            self.assertEqual(plan.command[plan.command.index("--evidence-dir") + 1],
                             str(self.args.evidence_root / "validate_desktop_story_management"))
            self.assertEqual(plan.command[plan.command.index("--case") + 1], "delete")
            self.assertNotIn("--api-only", plan.command)
        self.args.qt_bin = None
        self.assertIn("SKIP_NO_QT", self.plan(name).skip)


    def test_story_pins_run_real_api_without_qt_and_use_optional_sdk(self) -> None:
        name = "validate_story_pinning.py"
        self.args.qt_bin = None
        plan = self.plan(name)
        self.assertFalse(plan.skip)
        self.assertNotIn("--binary", plan.command)
        self.assertIn("--evidence-dir", plan.command)
        binary = self.binary("story_management_test")
        for platform in ("win32", "linux", "darwin"):
            plan = self.plan(name, platform=platform)
            self.assertFalse(plan.skip)
            self.assertEqual(plan.command[plan.command.index("--binary") + 1], str(binary))
            self.assertNotIn("--qt-bin", plan.command)


class ValidatorShardTest(unittest.TestCase):
    def setUp(self) -> None:
        self.temporary = tempfile.TemporaryDirectory(prefix="validator-shard-test-")
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.input = self.root / "input"
        self.output = self.root / "output"
        self.names = sorted(["validate_a.py", "validate_b.py", "validate_z.py",
            "validate_desktop_photo_album_forward_batches.py", "validate_message_forward_outbox.py"])
        self.plans = [sweep.ValidationPlan(name, ("owned-command", name), "owned skip" if name == "validate_a.py" else "")
                      for name in self.names]
        self.partitions = sweep.partition_plans(self.plans, 3)

    def fixture(self, present: tuple[int, ...] = (0, 1, 2), failed: str | None = None) -> list[Path]:
        paths = []
        for index in present:
            artifact = self.input / ("shard-" + str(index))
            result = artifact / "artifacts/platform-results.json"
            result.parent.mkdir(parents=True)
            selected = [plan.name for plan in self.partitions[index]]
            rows = [{"name": name, "status": "skipped" if name == "validate_a.py" else "failed" if name == failed else "passed",
                     "command": ["owned-command", name], "returncode": 1 if name == failed else 0}
                    for name in selected]
            rows = [{"name": row["name"], "status": "skipped", "reason": "owned skip"}
                    if row["status"] == "skipped" else row for row in rows]
            scope = {"schema": "validator-sweep-shard/v1", "index": index, "count": 3,
                "full_names": self.names, "selected_names": selected, "only": [],
                "source_head": "owned-fixture-head", "platform": "darwin", "architecture": "x86_64",
                "sweep_sha256": hashlib.sha256(Path(sweep.__file__).read_bytes()).hexdigest()}
            document = {"completed": True, "planned": len(rows), "passed": sum(row["status"] == "passed" for row in rows),
                "failed": sum(row["status"] == "failed" for row in rows), "skipped": sum(row["status"] == "skipped" for row in rows),
                "results": rows, "shard": scope}
            result.write_text(json.dumps(document))
            for name in selected:
                if name == "validate_a.py":
                    continue
                evidence = artifact / "artifacts/platform-sweep" / Path(name).stem
                evidence.mkdir(parents=True)
                (evidence / "owned.txt").write_text(name)
                logs = artifact / "artifacts/platform-results-logs"
                logs.mkdir(parents=True, exist_ok=True)
                (logs / (Path(name).stem + ".stdout.log")).write_text(name)
            paths.append(result)
        return paths

    def merge(self) -> dict:
        return merge.merge_shards(self.input, self.output, count=3,
            source_head="owned-fixture-head", names=self.names, platform_name="darwin", architecture="x86_64")

    def test_partition_preserves_every_original_plan_once(self) -> None:
        flattened = [plan for shard in self.partitions for plan in shard]
        self.assertCountEqual([plan.name for plan in flattened], self.names)
        self.assertEqual(len(flattened), len(self.names))
        self.assertTrue(all(any(plan is original for original in self.plans) for plan in flattened))
        self.assertIs(sweep.partition_plans(self.plans, 1)[0], self.plans)
        by_name = {plan.name: index for index, shard in enumerate(self.partitions) for plan in shard}
        self.assertNotEqual(by_name["validate_desktop_photo_album_forward_batches.py"],
                            by_name["validate_message_forward_outbox.py"])

    def test_partition_does_not_depend_on_dependency_skips(self) -> None:
        missing = [sweep.ValidationPlan(plan.name, (), "SKIP_NO_BINARY") for plan in self.plans]
        self.assertEqual([[plan.name for plan in shard] for shard in sweep.partition_plans(missing, 3)],
                         [[plan.name for plan in shard] for shard in self.partitions])

    def test_partition_rejects_bad_count_and_duplicate_inventory(self) -> None:
        with self.assertRaises(ValueError):
            sweep.partition_plans(self.plans, 0)
        with self.assertRaises(ValueError):
            sweep.partition_plans([self.plans[0], self.plans[0]], 3)

    def test_merge_preserves_complete_coverage_logs_and_evidence(self) -> None:
        self.fixture()
        report = self.merge()
        self.assertTrue(report["completed"])
        self.assertEqual((report["planned"], report["passed"], report["failed"], report["skipped"]), (5, 4, 0, 1))
        self.assertEqual([row["name"] for row in report["results"]], self.names)
        self.assertEqual(next(row for row in report["results"] if row["name"] == "validate_a.py")["reason"], "owned skip")
        for name in self.names:
            if name == "validate_a.py":
                continue
            self.assertEqual((self.output / "artifacts/platform-sweep" / Path(name).stem / "owned.txt").read_text(), name)
            self.assertEqual((self.output / "artifacts/platform-results-logs" / (Path(name).stem + ".stdout.log")).read_text(), name)

    def test_merge_retains_failed_validator(self) -> None:
        self.fixture(failed="validate_b.py")
        report = self.merge()
        self.assertTrue(report["completed"])
        self.assertEqual(report["failed"], 1)
        self.assertEqual(next(row for row in report["results"] if row["name"] == "validate_b.py")["returncode"], 1)

    def test_missing_shard_cannot_be_complete(self) -> None:
        self.fixture(present=(0, 2))
        report = self.merge()
        self.assertFalse(report["completed"])
        self.assertEqual(report["planned"], len(self.names))
        self.assertEqual(report["shards"]["missing_shards"], [1])

    def test_incomplete_shard_cannot_be_complete(self) -> None:
        paths = self.fixture()
        path = next(path for path in paths if json.loads(path.read_text())["results"])
        document = json.loads(path.read_text())
        removed = document["results"].pop()
        document[removed["status"]] -= 1
        document["completed"] = False
        path.write_text(json.dumps(document))
        self.assertFalse(self.merge()["completed"])

    def test_merge_rejects_wrong_source_and_inventory(self) -> None:
        paths = self.fixture()
        document = json.loads(paths[0].read_text())
        document["shard"]["source_head"] = "another-source"
        paths[0].write_text(json.dumps(document))
        with self.assertRaises(ValueError):
            self.merge()

    def test_merge_rejects_modified_inventory(self) -> None:
        paths = self.fixture()
        document = json.loads(paths[0].read_text())
        document["shard"]["full_names"].pop()
        paths[0].write_text(json.dumps(document))
        with self.assertRaises(ValueError):
            self.merge()

    def test_merge_rejects_mixed_architecture(self) -> None:
        paths = self.fixture()
        document = json.loads(paths[0].read_text())
        document["shard"]["architecture"] = "arm64"
        paths[0].write_text(json.dumps(document))
        with self.assertRaises(ValueError):
            self.merge()

    def test_default_result_schema_and_skip_remain_unchanged(self) -> None:
        result = self.root / "legacy-result.json"
        with contextlib.redirect_stdout(io.StringIO()), patch.object(sweep, "_run_validator") as run:
            self.assertEqual(sweep.run_plans([sweep.ValidationPlan("validate_a.py", skip="owned skip")], {}, result), 0)
        run.assert_not_called()
        document = json.loads(result.read_text())
        self.assertEqual(set(document), {"completed", "planned", "passed", "failed", "skipped", "results"})
        self.assertEqual((document["passed"], document["skipped"]), (0, 1))
        self.assertEqual(document["results"][0]["reason"], "owned skip")

    def test_bad_cli_shard_options_fail_before_creating_evidence(self) -> None:
        for options in (("--shard-count", "0"), ("--shard-count", "3", "--shard-index", "3"),
                        ("--shard-count", "3", "--shard-index", "-1")):
            evidence = self.root / "must-not-create"
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as failure:
                sweep.main([*options, "--evidence-root", str(evidence)])
            self.assertEqual(failure.exception.code, 2)
            self.assertFalse(evidence.exists())

    def test_merge_rejects_duplicate_shard(self) -> None:
        paths = self.fixture()
        document = json.loads(paths[1].read_text())
        document["shard"]["index"] = 0
        paths[1].write_text(json.dumps(document))
        with self.assertRaises(ValueError):
            self.merge()

    def test_merge_rejects_false_counters(self) -> None:
        paths = self.fixture()
        document = json.loads(paths[0].read_text())
        document["passed"] += 1
        paths[0].write_text(json.dumps(document))
        with self.assertRaises(ValueError):
            self.merge()

    def test_aggregate_output_cannot_recurse_into_its_inputs(self) -> None:
        self.fixture()
        self.output = self.input / "recursive-output"
        with self.assertRaises(ValueError):
            self.merge()


if __name__ == "__main__":
    unittest.main()

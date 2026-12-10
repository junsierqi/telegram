"""Run available validate_*.py checks with explicit dependency and evidence routing.

Use --only for selected checks or --plan-json to inspect commands without running
them. Missing dependencies are reported as skips, separately from passing checks.
"""
from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import uuid
from dataclasses import dataclass
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent

EXTERNAL_ONLY = {
    "validate_docker_deploy.py",
    "validate_postgres_backup_restore.py",
    "validate_postgres_repository.py",
    "validate_tls_proxy_smoke.py",
}

SOURCE_REFERENCE = {
    "validate_desktop_business_catalog.py",
    "validate_desktop_business_hours.py",
    "validate_desktop_keys_legend.py",
    "validate_desktop_premium_catalog.py",
}

REFERENCE_RENDERER = "validate_desktop_native_typing.py"

BINARY_ARGUMENTS = {
    "validate_account_session.py": "account_session_test",
    "validate_archive_search.py": "archive_search_test",
    "validate_archive_windows.py": "app_desktop",
    "validate_call_messages.py": "call_message_test",
    "validate_channel_creation.py": "app_desktop",
    "validate_contact_details_sdk.py": "contact_details_test",
    "validate_contact_selection_sdk.py": "contact_selection_test",
    "validate_core_service_chain.py": "core_service_chain_test",
    "validate_cpp_chat_e2e.py": "app_chat",
    "validate_cpp_remote_session.py": "remote_session_smoke",
    "validate_cpp_tls_client.py": "app_chat",
    "validate_desktop_account_recovery.py": "app_desktop",
    "validate_desktop_account_runtime.py": "app_desktop",
    "validate_desktop_account_sign_out.py": "app_desktop",
    "validate_desktop_cache_storage.py": "app_desktop",
    "validate_desktop_call_authorization.py": "app_desktop",
    "validate_desktop_call_history.py": "app_desktop",
    "validate_desktop_call_messages.py": "app_desktop",
    "validate_desktop_cold_session_end.py": "app_desktop",
    "validate_desktop_contact_selection.py": "app_desktop",
    "validate_desktop_contact_stories.py": "app_desktop",
    "validate_desktop_contact_updates.py": "app_desktop",
    "validate_desktop_conversation_calls.py": "app_desktop",
    "validate_desktop_custom_notification_tones.py": "app_desktop",
    "validate_desktop_download.py": "staged_attachment_download_test",
    "validate_desktop_download_transfer.py": "app_desktop",
    "validate_desktop_folder_badges.py": "app_desktop",
    "validate_desktop_gif_runtime.py": "app_desktop",
    "validate_desktop_group_pins.py": "app_desktop",
    "validate_desktop_gui_smoke.py": "app_desktop",
    "validate_desktop_interface_scale.py": "app_desktop",
    "validate_desktop_message_anchor.py": "app_desktop",
    "validate_desktop_message_deletion.py": "app_desktop",
    "validate_desktop_notification_activity.py": "app_desktop",
    "validate_desktop_notification_rules.py": "app_desktop",
    "validate_desktop_notification_sound.py": "app_desktop",
    "validate_desktop_notification_tones.py": "app_desktop",
    "validate_desktop_notification_volume.py": "app_desktop",
    "validate_desktop_pinned_messages.py": "app_desktop",
    "validate_desktop_prepared_archive.py": "app_desktop_prepared_archive_test",
    "validate_desktop_preview_ui.py": "app_desktop",
    "validate_desktop_private_pins.py": "app_desktop",
    "validate_desktop_reaction_settings.py": "app_desktop",
    "validate_desktop_recurring_schedule.py": "app_desktop",
    "validate_desktop_saved_groups.py": "app_desktop",
    "validate_desktop_scheduled_snapshot.py": "app_desktop",
    "validate_desktop_secondary_sign_in.py": "app_desktop",
    "validate_desktop_smoke.py": "app_desktop",
    "validate_desktop_support_chat.py": "app_desktop",
    "validate_desktop_text_outbox.py": "app_desktop",
    "validate_desktop_two_client_flow.py": "app_desktop",
    "validate_desktop_ui_workflows.py": "app_desktop",
    "validate_group_pin_notify_sdk.py": "group_pin_notify_test",
    "validate_message_media_read_sdk.py": "message_media_read_test",
    "validate_message_mentions_sdk.py": "message_mentions_transport_test",
    "validate_message_pin_scope_sdk.py": "message_pin_scope_test",
    "validate_message_pins_sdk.py": "pinned_messages_test",
    "validate_mobile_request_lifecycle.py": "mobile_request_lifecycle_test",
    "validate_notification_tones.py": "notification_tones_test",
    "validate_preview_document_media.py": "app_desktop",
    "validate_profile_stories.py": "app_desktop",
    "validate_session_call_settings_sdk.py": "session_call_settings_test",
    "validate_session_resume.py": "session_resume_test",
    "validate_support_chat.py": "support_chat_test",
    "validate_user_avatar_sdk.py": "user_avatar_test",
}

# Additional executables use their validators' established option names.
EXECUTABLE_ARGUMENTS = {
    "validate_desktop_call_authorization.py": {"--controller-binary": "call_control_test"},
    "validate_recurring_schedule.py": {"--sdk-binary": "recurring_schedule_test"},
    "validate_text_outbox.py": {"--executable": "text_outbox_test"},
    "validate_text_send_sdk.py": {"--executable": "text_send_operation_test"},
}

EVIDENCE_ARGUMENTS = {
    "validate_archive_windows.py": "--evidence-dir",
    "validate_attachment_fixture_ready.py": "--evidence-dir",
    "validate_channel_creation.py": "--evidence-dir",
    "validate_contact_details_sdk.py": "--evidence-dir",
    "validate_contact_selection_sdk.py": "--evidence-dir",
    "validate_desktop_account_runtime.py": "--evidence-dir",
    "validate_desktop_cache_storage.py": "--evidence-dir",
    "validate_desktop_call_authorization.py": "--evidence-dir",
    "validate_desktop_contact_selection.py": "--evidence-dir",
    "validate_desktop_contact_stories.py": "--evidence-dir",
    "validate_desktop_contact_updates.py": "--evidence-dir",
    "validate_desktop_conversation_calls.py": "--evidence-dir",
    "validate_desktop_download.py": "--evidence-dir",
    "validate_desktop_download_transfer.py": "--evidence-dir",
    "validate_desktop_folder_badges.py": "--evidence-dir",
    "validate_desktop_gif_runtime.py": "--evidence-dir",
    "validate_desktop_group_pins.py": "--evidence-dir",
    "validate_desktop_pinned_messages.py": "--evidence",
    "validate_desktop_private_pins.py": "--evidence-dir",
    "validate_desktop_recurring_schedule.py": "--evidence-dir",
    "validate_desktop_saved_groups.py": "--evidence-dir",
    "validate_desktop_scheduled_snapshot.py": "--evidence-dir",
    "validate_desktop_text_outbox.py": "--evidence-dir",
    "validate_group_pin_notify_sdk.py": "--evidence-dir",
    "validate_message_media_read_sdk.py": "--evidence-dir",
    "validate_message_pin_scope_sdk.py": "--evidence-dir",
    "validate_message_pins_sdk.py": "--evidence",
    "validate_message_send_idempotency.py": "--evidence-dir",
    "validate_profile_stories.py": "--evidence-dir",
    "validate_recurring_schedule.py": "--evidence-dir",
    "validate_session_call_settings_sdk.py": "--evidence-dir",
    "validate_text_outbox.py": "--evidence-dir",
    "validate_user_avatar.py": "--evidence-dir",
    "validate_user_avatar_sdk.py": "--evidence-dir",
}

REQUIRED_QT = {
    "validate_archive_windows.py",
    "validate_channel_creation.py",
    "validate_desktop_account_runtime.py",
    "validate_desktop_cache_storage.py",
    "validate_desktop_call_authorization.py",
    "validate_desktop_contact_selection.py",
    "validate_desktop_contact_stories.py",
    "validate_desktop_contact_updates.py",
    "validate_desktop_conversation_calls.py",
    "validate_desktop_download_transfer.py",
    "validate_desktop_folder_badges.py",
    "validate_desktop_gif_runtime.py",
    "validate_desktop_group_pins.py",
    "validate_desktop_private_pins.py",
    "validate_desktop_recurring_schedule.py",
    "validate_desktop_saved_groups.py",
    "validate_desktop_scheduled_snapshot.py",
    "validate_desktop_text_outbox.py",
    "validate_profile_stories.py",
}

QT_ARGUMENTS = {
    "validate_archive_windows.py",
    "validate_channel_creation.py",
    "validate_desktop_account_recovery.py",
    "validate_desktop_account_runtime.py",
    "validate_desktop_account_sign_out.py",
    "validate_desktop_cache_storage.py",
    "validate_desktop_call_authorization.py",
    "validate_desktop_call_history.py",
    "validate_desktop_call_messages.py",
    "validate_desktop_cold_session_end.py",
    "validate_desktop_contact_selection.py",
    "validate_desktop_contact_stories.py",
    "validate_desktop_contact_updates.py",
    "validate_desktop_conversation_calls.py",
    "validate_desktop_custom_notification_tones.py",
    "validate_desktop_download_transfer.py",
    "validate_desktop_folder_badges.py",
    "validate_desktop_gif_runtime.py",
    "validate_desktop_group_pins.py",
    "validate_desktop_gui_smoke.py",
    "validate_desktop_interface_scale.py",
    "validate_desktop_message_anchor.py",
    "validate_desktop_message_deletion.py",
    "validate_desktop_native_typing.py",
    "validate_desktop_notification_activity.py",
    "validate_desktop_notification_rules.py",
    "validate_desktop_notification_sound.py",
    "validate_desktop_notification_tones.py",
    "validate_desktop_notification_volume.py",
    "validate_desktop_prepared_archive.py",
    "validate_desktop_preview_ui.py",
    "validate_desktop_private_pins.py",
    "validate_desktop_reaction_settings.py",
    "validate_desktop_recurring_schedule.py",
    "validate_desktop_saved_groups.py",
    "validate_desktop_scheduled_snapshot.py",
    "validate_desktop_secondary_sign_in.py",
    "validate_desktop_support_chat.py",
    "validate_desktop_text_outbox.py",
    "validate_desktop_ui_workflows.py",
    "validate_preview_document_media.py",
    "validate_profile_stories.py",
}

COMMAND_TIMEOUTS = {
    "validate_desktop_preview_ui.py": 750,
    "validate_desktop_ui_workflows.py": 660,
}

# These validators' default paths require Windows plugins, DLLs or protected storage.
NEEDS_PLATFORM = {
    "validate_archive_windows.py": {"win32"},
    "validate_channel_creation.py": {"win32"},
    "validate_cpp_tls_client.py": {"win32"},
    "validate_desktop_account_recovery.py": {"win32"},
    "validate_desktop_account_runtime.py": {"win32"},
    "validate_desktop_cache_storage.py": {"win32"},
    "validate_desktop_contact_selection.py": {"win32"},
    "validate_desktop_contact_stories.py": {"win32"},
    "validate_desktop_contact_updates.py": {"win32"},
    "validate_desktop_download_transfer.py": {"win32"},
    "validate_desktop_folder_badges.py": {"win32"},
    "validate_desktop_gif_runtime.py": {"win32"},
    "validate_desktop_pinned_messages.py": {"win32"},
    "validate_desktop_recurring_schedule.py": {"win32"},
    "validate_desktop_saved_groups.py": {"win32"},
    "validate_desktop_scheduled_snapshot.py": {"win32"},
    "validate_profile_stories.py": {"win32"},
    "validate_windows_installer.py": {"win32"},
}


@dataclass(frozen=True)
class ValidationPlan:
    name: str
    command: tuple[str, ...] = ()
    skip: str = ""


def find_built_binary(stem: str, roots: list[Path]) -> Path | None:
    filename = stem + (".exe" if sys.platform == "win32" else "")
    candidates = []
    for root in roots:
        for config in ("Release", "Debug", ""):
            candidates.append(root / config / filename)
            for directory in ("", "core"):
                candidates.append(root / "client" / "src" / directory / config / filename)
    return max(
        (path for path in candidates if path.is_file()),
        key=lambda path: path.stat().st_mtime_ns,
        default=None,
    )


def plan_validator(
    path: Path,
    args: argparse.Namespace,
    roots: list[Path],
    env: dict[str, str],
    platform: str = sys.platform,
) -> ValidationPlan:
    name = path.name
    if name in EXTERNAL_ONLY:
        return ValidationPlan(name, skip="SKIP_EXTERNAL")
    platforms = NEEDS_PLATFORM.get(name)
    if platforms and platform not in platforms:
        return ValidationPlan(name, skip=f"SKIP_PLATFORM ({platform} not in {sorted(platforms)})")
    command = [sys.executable, str(path)]
    executables = dict(EXECUTABLE_ARGUMENTS.get(name, {}))
    if name in BINARY_ARGUMENTS:
        executables["--binary"] = BINARY_ARGUMENTS[name]
    for option, stem in executables.items():
        binary = find_built_binary(stem, roots)
        if stem == "core_service_chain_test" and not args.build_dir:
            configured = env.get("TELEGRAM_CORE_SERVICE_CHAIN_BINARY")
            if configured:
                binary = (REPO / configured).resolve()
        if not binary or not binary.is_file():
            return ValidationPlan(name, skip=f"SKIP_NO_BINARY ({stem})")
        command.extend((option, str(binary.resolve())))
    if name in REQUIRED_QT and args.qt_bin is None:
        return ValidationPlan(name, skip="SKIP_NO_QT (use --qt-bin or TELEGRAM_QT_BIN)")
    if name in QT_ARGUMENTS and args.qt_bin:
        command.extend(("--qt-bin", str(args.qt_bin)))
    if name in SOURCE_REFERENCE:
        if not args.reference_root:
            return ValidationPlan(name, skip="SKIP_NO_REFERENCE (use --reference-root)")
        command.extend(("--reference-root", str(args.reference_root)))
    if name == REFERENCE_RENDERER:
        if not args.typing_renderer:
            return ValidationPlan(name, skip="SKIP_REFERENCE_RENDERER (use --typing-renderer)")
        command.extend((
            "--reference-root", str(args.reference_root),
            "--lib-ui-root", str(args.reference_root / "Telegram/lib_ui"),
            "--renderer", str(args.typing_renderer),
            "--verify-only",
        ))
    if name == "validate_attachment_fixture_ready.py":
        command.extend(("--source", str(REPO)))
    evidence_option = EVIDENCE_ARGUMENTS.get(name)
    if evidence_option:
        command.extend((evidence_option, str(args.evidence_root / path.stem)))
    return ValidationPlan(name, tuple(command))


def run_plans(plans: list[ValidationPlan], env: dict[str, str]) -> int:
    passed = failed = skipped = 0
    fail_names = []
    print(f"running {len(plans)} validators (skipping {len(EXTERNAL_ONLY)} external-only)")
    print("-" * 78)
    for plan in plans:
        if plan.skip:
            print(f"[--] {plan.name:46s} {plan.skip}")
            skipped += 1
            continue
        try:
            result = subprocess.run(
                plan.command, cwd=str(REPO), env=env,
                capture_output=True, text=True, check=False,
                timeout=COMMAND_TIMEOUTS.get(plan.name, 200),
                encoding="utf-8", errors="replace",
            )
            output = result.stdout.strip().splitlines()
            last = output[-1] if output else ""
            if result.returncode == 0:
                print(f"[OK] {plan.name:46s} {last[:50]}")
                passed += 1
            else:
                print(f"[!!] {plan.name:46s} rc={result.returncode}  {last[:50]}")
                for label, content in (("stdout", result.stdout), ("stderr", result.stderr)):
                    if content:
                        print(f"    --- {label} ---")
                        for line in content.rstrip().splitlines():
                            print(f"    {line}")
                failed += 1
                fail_names.append(plan.name)
        except (OSError, subprocess.SubprocessError) as error:
            print(f"[!!] {plan.name:46s} ERROR  {error}")
            failed += 1
            fail_names.append(plan.name)
    print("-" * 78)
    print(f"summary: {passed} passed | {failed} failed | {skipped} skipped")
    if fail_names:
        print("failures:", ", ".join(fail_names))
    return 1 if failed else 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, action="append", default=[],
                        help="Search this build directory; can be repeated")
    parser.add_argument("--qt-bin", type=Path,
                        default=os.environ.get("TELEGRAM_QT_BIN") or None)
    parser.add_argument("--reference-root", type=Path)
    parser.add_argument("--typing-renderer", type=Path)
    parser.add_argument("--only", action="append", default=[], metavar="VALIDATOR.py",
                        help="Run only this exact validator filename; can be repeated")
    parser.add_argument("--evidence-root", type=Path,
                        help="New directory for this run's per-validator evidence")
    parser.add_argument("--plan-json", type=Path,
                        help="Write commands/skips to this file without running checks")
    args = parser.parse_args(argv)
    for directory in args.build_dir:
        if not directory.is_dir():
            parser.error(f"--build-dir is not a directory: {directory}")
    for option in ("qt_bin", "reference_root"):
        directory = getattr(args, option)
        if directory is not None:
            directory = Path(directory).resolve()
            if not directory.is_dir():
                parser.error(f"--{option.replace('_', '-')} is not a directory: {directory}")
            setattr(args, option, directory)
    if args.typing_renderer:
        args.typing_renderer = args.typing_renderer.resolve()
        if not args.typing_renderer.is_file():
            parser.error(f"--typing-renderer is not an executable file: {args.typing_renderer}")
        if not args.reference_root or not (args.reference_root / "Telegram/lib_ui").is_dir():
            parser.error("--typing-renderer requires --reference-root with Telegram/lib_ui")
    roots = (
        [directory.resolve() for directory in args.build_dir] if args.build_dir
        else sorted(path for path in REPO.glob("build*") if path.is_dir())
    )
    scripts = sorted((REPO / "scripts").glob("validate_*.py"))
    unknown = set(args.only) - {path.name for path in scripts}
    if unknown:
        parser.error(f"Unknown validator filenames: {', '.join(sorted(unknown))}")
    if args.only:
        scripts = [path for path in scripts if path.name in args.only]
    args.evidence_root = (
        args.evidence_root or REPO / "artifacts" / "validator-sweep" / uuid.uuid4().hex
    ).resolve()
    if args.evidence_root.exists():
        parser.error(f"Evidence root already exists: {args.evidence_root}")
    env = os.environ.copy()
    if args.build_dir:
        # Optional SDK checks also consume this variable inside their own
        # parsers; an explicit build selection must not inherit another build.
        env.pop("TELEGRAM_CORE_SERVICE_CHAIN_BINARY", None)
    if args.qt_bin:
        env["TELEGRAM_QT_BIN"] = str(args.qt_bin)
        env["PATH"] = os.pathsep.join((str(args.qt_bin), env.get("PATH", "")))
    # Piped Windows stdio otherwise falls back to the locale codec. Preserve
    # actual check failures even when their output contains Unicode.
    env["PYTHONIOENCODING"] = "utf-8"
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="replace")
    plans = [plan_validator(path, args, roots, env) for path in scripts]
    if args.plan_json:
        args.plan_json.parent.mkdir(parents=True, exist_ok=True)
        args.plan_json.write_text(json.dumps([
            {"name": plan.name, "command": list(plan.command), "skip": plan.skip}
            for plan in plans
        ], indent=2) + "\n", encoding="utf-8")
        print(f"Planned {len(plans)} validators; no checks executed: {args.plan_json}")
        return 0
    if any(EVIDENCE_ARGUMENTS.get(plan.name) for plan in plans if not plan.skip):
        args.evidence_root.mkdir(parents=True, exist_ok=False)
    return run_plans(plans, env)


if __name__ == "__main__":
    sys.exit(main())

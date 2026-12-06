"""One-shot helper to run every validate_*.py and summarise results.

Run without arguments for the current checkout's available checks. Pass
--build-dir to select the tested build, --qt-bin for its runtime, and
--reference-root for checks that consume an upstream checkout.
"""
from __future__ import annotations

import argparse
import glob
import os
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent

EXTERNAL_ONLY = {
    "validate_docker_deploy.py",
    "validate_postgres_repository.py",
    "validate_postgres_backup_restore.py",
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
    "validate_core_service_chain.py": "core_service_chain_test",
    "validate_call_messages.py": "call_message_test",
    "validate_cpp_chat_e2e.py": "app_chat",
    "validate_cpp_remote_session.py": "remote_session_smoke",
    "validate_cpp_tls_client.py": "app_chat",
    "validate_desktop_gui_smoke.py": "app_desktop",
    "validate_desktop_prepared_archive.py": "app_desktop_prepared_archive_test",
    "validate_desktop_preview_ui.py": "app_desktop",
    "validate_desktop_smoke.py": "app_desktop",
    "validate_desktop_two_client_flow.py": "app_desktop",
    "validate_desktop_ui_workflows.py": "app_desktop",
    "validate_desktop_call_history.py": "app_desktop",
    "validate_desktop_call_messages.py": "app_desktop",
    "validate_desktop_interface_scale.py": "app_desktop",
    "validate_preview_document_media.py": "app_desktop",
    "validate_support_chat.py": "support_chat_test",
    "validate_desktop_support_chat.py": "app_desktop",
    "validate_desktop_notification_sound.py": "app_desktop",
    "validate_desktop_notification_rules.py": "app_desktop",
    "validate_desktop_notification_tones.py": "app_desktop",
    "validate_desktop_custom_notification_tones.py": "app_desktop",
    "validate_notification_tones.py": "notification_tones_test",
    "validate_desktop_notification_volume.py": "app_desktop",
    "validate_desktop_reaction_settings.py": "app_desktop",
    "validate_desktop_notification_activity.py": "app_desktop",
    "validate_desktop_secondary_sign_in.py": "app_desktop",
    "validate_desktop_account_sign_out.py": "app_desktop",
    "validate_desktop_account_recovery.py": "app_desktop",
    "validate_session_resume.py": "session_resume_test",
    "validate_desktop_message_anchor.py": "app_desktop",
    "validate_desktop_message_deletion.py": "app_desktop",
    "validate_desktop_cold_session_end.py": "app_desktop",
    "validate_mobile_request_lifecycle.py": "mobile_request_lifecycle_test",
}

COMMAND_TIMEOUTS = {
    "validate_desktop_preview_ui.py": 750,
    "validate_desktop_ui_workflows.py": 660,
}

# Validator -> sys.platform values it can actually run on. Anything outside
# the listed platforms is skipped with SKIP_PLATFORM. C++ TLS uses Schannel,
# which is Windows-only, so cpp_tls_client only meaningfully runs on win32
# (or via WSL interop when a Windows .exe happens to be present, which the
# harness still treats as Windows runtime).
NEEDS_PLATFORM = {
    "validate_desktop_account_recovery.py": {"win32"},
    "validate_cpp_tls_client.py": {"win32"},
    "validate_windows_installer.py": {"win32"},
}


def find_built_binary(stem: str, roots: list[Path]) -> Path | None:
    filename = stem + (".exe" if sys.platform == "win32" else "")
    candidates = [root / "client" / "src" / directory / config / filename
                  for root in roots for directory in ("", "core") for config in ("Release", "Debug", "")]
    return max((path for path in candidates if path.is_file()),
               key=lambda path: path.stat().st_mtime_ns, default=None)


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--build-dir", type=Path, action="append", default=[],
                    help="Search this build directory for validator binaries; can be repeated")
parser.add_argument("--qt-bin", type=Path)
parser.add_argument("--reference-root", type=Path)
parser.add_argument("--typing-renderer", type=Path, help="Built renderer for native typing reference cases")
args = parser.parse_args()
for directory in args.build_dir:
    if not directory.is_dir():
        parser.error(f"--build-dir is not a directory: {directory}")
for option in ("qt_bin", "reference_root"):
    directory = getattr(args, option)
    if directory is not None and not directory.is_dir():
        parser.error(f"--{option.replace('_', '-')} is not a directory: {directory}")
if args.typing_renderer and not args.typing_renderer.is_file():
    parser.error(f"--typing-renderer is not an executable file: {args.typing_renderer}")
if args.typing_renderer and (
    not args.reference_root or not (args.reference_root / "Telegram/lib_ui").is_dir()
):
    parser.error("--typing-renderer requires --reference-root with the Telegram/lib_ui checkout")
roots = ([directory.resolve() for directory in args.build_dir] if args.build_dir
         else sorted(path for path in REPO.glob("build*") if path.is_dir()))
env = os.environ.copy()
if args.qt_bin:
    env["TELEGRAM_QT_BIN"] = str(args.qt_bin.resolve())
if env.get("TELEGRAM_QT_BIN"):
    env["PATH"] = os.pathsep.join((env["TELEGRAM_QT_BIN"], env.get("PATH", "")))
# Force UTF-8 in the spawned validators' stdio. Otherwise Windows defaults
# to cp1252 (because subprocess.run(...) sets stdout to a pipe, and Python
# falls back to locale.getpreferredencoding() when stdout is not a tty).
# A single non-ASCII char in a print() then crashes the validator with
# UnicodeEncodeError — exactly how validate_two_fa.py failed in CI.
env["PYTHONIOENCODING"] = "utf-8"

# Same problem on the parent side: when we re-print captured stdout below
# (the on-failure dump), Python encodes via the harness's stdout codec.
# On Windows CI that's cp1252 and any U+2192 etc. would crash THIS script.
# Reconfigure to UTF-8 with errors="replace" so a stray byte never masks
# the actual validator failure with a harness traceback.
if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    sys.stderr.reconfigure(encoding="utf-8", errors="replace")

scripts = sorted(glob.glob(str(REPO / "scripts" / "validate_*.py")))
passed = 0
failed = 0
skipped = 0
fail_names: list[str] = []

print(f"running {len(scripts)} validators (skipping {len(EXTERNAL_ONLY)} external-only)")
print("-" * 78)
for path in scripts:
    name = Path(path).name
    if name in EXTERNAL_ONLY:
        print(f"[--] {name:46s} SKIP_EXTERNAL")
        skipped += 1
        continue
    command = [sys.executable, path]
    stem = BINARY_ARGUMENTS.get(name)
    if stem:
        binary = find_built_binary(stem, roots)
        if stem == "core_service_chain_test" and not args.build_dir:
            configured_core = env.get("TELEGRAM_CORE_SERVICE_CHAIN_BINARY")
            if configured_core:
                binary = (REPO / configured_core).resolve()
        if not binary or not binary.is_file():
            print(f"[--] {name:46s} SKIP_NO_BINARY ({stem})")
            skipped += 1
            continue
        command.extend(("--binary", str(binary)))
    if name in SOURCE_REFERENCE:
        if not args.reference_root:
            print(f"[--] {name:46s} SKIP_NO_REFERENCE (use --reference-root)")
            skipped += 1
            continue
        command.extend(("--reference-root", str(args.reference_root.resolve())))
    if name == REFERENCE_RENDERER:
        if not args.typing_renderer:
            print(f"[--] {name:46s} SKIP_REFERENCE_RENDERER (use --typing-renderer)")
            skipped += 1
            continue
        command.extend((
            "--reference-root", str(args.reference_root.resolve()),
            "--lib-ui-root", str((args.reference_root / "Telegram/lib_ui").resolve()),
            "--renderer", str(args.typing_renderer.resolve()),
            "--verify-only",
        ))
        if args.qt_bin:
            command.extend(("--qt-bin", str(args.qt_bin.resolve())))
    needed_platform = NEEDS_PLATFORM.get(name)
    if needed_platform and sys.platform not in needed_platform:
        print(f"[--] {name:46s} SKIP_PLATFORM ({sys.platform} not in {sorted(needed_platform)})")
        skipped += 1
        continue
    try:
        r = subprocess.run(
            command,
            cwd=str(REPO), env=env,
            capture_output=True, text=True, timeout=COMMAND_TIMEOUTS.get(name, 200),
            encoding="utf-8", errors="replace",
        )
        out = r.stdout.strip().splitlines()
        last = out[-1] if out else ""
        if r.returncode == 0:
            print(f"[OK] {name:46s} {last[:50]}")
            passed += 1
        else:
            print(f"[!!] {name:46s} rc={r.returncode}  {last[:50]}")
            # Surface the full stdout + stderr on failure so CI logs show
            # the actual exception/traceback. The 50-char last-line summary
            # above hides everything before it (e.g. validate_two_fa.py's
            # per-scenario [FAIL] line + traceback).
            if r.stdout:
                print("    --- stdout ---")
                for line in r.stdout.rstrip().splitlines():
                    print(f"    {line}")
            if r.stderr:
                print("    --- stderr ---")
                for line in r.stderr.rstrip().splitlines():
                    print(f"    {line}")
            failed += 1
            fail_names.append(name)
    except Exception as e:
        print(f"[!!] {name:46s} ERROR  {str(e)[:50]}")
        failed += 1
        fail_names.append(name)

print("-" * 78)
print(f"summary: {passed} passed | {failed} failed | {skipped} skipped")
if fail_names:
    print("failures:", ", ".join(fail_names))
sys.exit(0 if failed == 0 else 1)

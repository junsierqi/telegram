"""Static checks on .github/workflows/ci.yml.

Runs locally (and in CI itself) to make sure the workflow stays parseable
and keeps the configured build and validation jobs wired.
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
WORKFLOW = REPO / ".github" / "workflows" / "ci.yml"

SCENARIOS: list[tuple[str, callable]] = []


def scenario(name):
    def deco(fn):
        SCENARIOS.append((name, fn))
        return fn
    return deco


def _load() -> dict:
    try:
        import yaml  # noqa: F401
    except ImportError:
        # Tolerate environments without PyYAML — fall back to a string scan.
        return {"_raw": WORKFLOW.read_text(encoding="utf-8")}
    import yaml as y
    return y.safe_load(WORKFLOW.read_text(encoding="utf-8"))


@scenario("workflow_file_exists_and_parses")
def _t1():
    assert WORKFLOW.exists(), f"missing {WORKFLOW}"
    doc = _load()
    if "_raw" in doc:
        # No PyYAML — minimal sanity.
        for needle in ("name:", "on:", "jobs:"):
            assert needle in doc["_raw"], f"workflow missing top-level: {needle}"
        return
    assert "jobs" in doc, "workflow has no jobs"
    assert "on" in doc or True in doc, "workflow has no triggers"  # 'on' parses as bool True


@scenario("workflow_has_expected_jobs")
def _t2():
    doc = _load()
    text = doc.get("_raw") or WORKFLOW.read_text(encoding="utf-8")
    for job in ("validators:", "linux-cpp:", "linux-desktop:", "macos-build:",
                "windows-build:", "android-build:", "postgres-service:"):
        assert job in text, f"workflow missing job: {job}"


@scenario("workflow_invokes_sweep_validators")
def _t3():
    text = (_load().get("_raw") or WORKFLOW.read_text(encoding="utf-8"))
    assert "scripts/_sweep_validators.py" in text, \
        "workflow should run the central validator sweep"


@scenario("workflow_builds_portable_cpp_targets")
def _t4():
    text = (_load().get("_raw") or WORKFLOW.read_text(encoding="utf-8"))
    for target in ("client_core", "chat_store_core_test", "core_service_chain_test",
                   "json_parser_test", "app_desktop_store_test",
                   "remote_session_smoke", "app_chat", "telegram_like_client"):
        assert target in text, f"linux-cpp job should build {target}"
    assert "-DCMAKE_DISABLE_FIND_PACKAGE_Qt6=TRUE" in text, "portable build must disable Qt discovery"


@scenario("workflow_runs_cpp_test_binaries_inline")
def _t5():
    text = (_load().get("_raw") or WORKFLOW.read_text(encoding="utf-8"))
    for needle in ("./build-linux/client/src/json_parser_test",
                   "./build-linux/client/src/app_desktop_store_test",
                   "./build-linux/client/src/chat_store_core_test"):
        assert needle in text, f"linux-cpp job should execute {needle}"
    assert "TELEGRAM_CORE_SERVICE_CHAIN_BINARY:" in text, "validator sweep must use the built C++ service-chain test"


@scenario("workflow_concurrency_cancels_in_progress")
def _t6():
    text = (_load().get("_raw") or WORKFLOW.read_text(encoding="utf-8"))
    assert "concurrency:" in text, "workflow should declare a concurrency group"
    assert "cancel-in-progress: true" in text, \
        "concurrency should cancel old runs when new commits land"


@scenario("sweep_skips_cpp_validators_when_no_binary")
def _t7():
    sweep = (REPO / "scripts" / "_sweep_validators.py").read_text(encoding="utf-8")
    assert "BINARY_ARGUMENTS" in sweep, "sweep should pass resolved binaries to C++ validators"
    assert "SKIP_NO_BINARY" in sweep, "sweep should report SKIP_NO_BINARY when binaries absent"


@scenario("platform_jobs_pin_and_verify_acceptance_qt")
def _t8():
    text = WORKFLOW.read_text(encoding="utf-8")
    for job, following in (("linux-desktop", "macos-build"), ("macos-build", "windows-build")):
        block = text.split(f"  {job}:\n", 1)[1].split(f"  {following}:\n", 1)[0]
        assert 'version: "6.11.3"' in block, f"{job} must pin acceptance Qt"
        assert 'setup-python: false' in block, f"{job} installer must keep the configured Python"
        assert 'qmake -query QT_VERSION' in block, f"{job} must check installed Qt"
        assert '--gui-smoke' in block, f"{job} must run the compiled desktop"
        assert '[qt-version] compile=6.11.3 runtime=6.11.3' in block, f"{job} must check loaded Qt"
        assert 'set -o pipefail' in block, f"{job} build/runtime logs must retain exit status"
        assert 'if: always()' in block and 'actions/upload-artifact@v4' in block
        assert 'brew install qt@6' not in block and 'qt6-base-dev' not in block


@scenario("linux_service_dependencies_precede_cpp_integration")
def _t9():
    text = WORKFLOW.read_text(encoding="utf-8")
    block = text.split("  linux-cpp:\n", 1)[1].split("  linux-desktop:\n", 1)[0]
    assert block.index('pip install --upgrade pip cryptography') < block.index('python scripts/validate_mark_all_read.py')


@scenario("service_sweep_retains_per_consumer_results")
def _t10():
    text = WORKFLOW.read_text(encoding="utf-8")
    block = text.split("  validators:\n", 1)[1].split("  linux-cpp:\n", 1)[0]
    assert '--result-json artifacts/service-results.json' in block
    assert 'artifacts/service-results-logs' in block
    assert 'if: always()' in block


@scenario("windows_qt_installer_supports_compiler_specific_metadata")
def _t11():
    text = WORKFLOW.read_text(encoding="utf-8")
    block = text.split("  windows-build:\n", 1)[1].split("  android-build:\n", 1)[0]
    assert 'python-version: "3.12"' in block
    assert 'setup-python: false' in block
    assert 'aqtsource: git+https://github.com/miurahr/aqtinstall.git@4c759852b1108cc801d8e24979136b895b5155d4' in block
    assert 'arch: win64_msvc2022_64' in block
    assert 'runs-on: windows-2022' in block, "VS17 generator requires the VS2022 runner"


@scenario("workflow_executes_native_compression_and_service_sdk")
def _t12():
    text = WORKFLOW.read_text(encoding="utf-8")
    for job, following in (("linux-cpp", "linux-desktop"), ("linux-desktop", "macos-build"),
                           ("macos-build", "windows-build"), ("windows-build", "android-build")):
        block = text.split(f"  {job}:\n", 1)[1].split(f"  {following}:\n", 1)[0]
        assert "service_commands_test" in block and "validate_service_commands.py" in block
        if job != "linux-cpp":
            assert "lottie_animation_test" in block and "validate_desktop_prepared_archive.py" in block
            assert "lottie-frames" in block and "archive-fixtures" in block


@scenario("owned_postgres_job_runs_real_repository_and_story_checks")
def _t13():
    text = WORKFLOW.read_text(encoding="utf-8")
    block = text.split("  postgres-service:\n", 1)[1]
    # Preserve the original three gates as their own acceptance boundary. The
    # additive Story management gate, including its actual DSN, is checked by _t21.
    management_name = "Verify atomic Story management with owned PostgreSQL"
    block = re.sub(r"(?ms)^      - name: " + re.escape(management_name)
                   + r"\n.*?(?=^      - |\Z)", "", block)
    for command in ("python scripts/validate_postgres_repository.py",
                    'python scripts/validate_story_read_state.py --pg-dsn "$TELEGRAM_TEST_PG_DSN"'):
        assert command in block, f"physical PostgreSQL job must execute {command}"
    assert "postgres:16-alpine" in block
    assert "job.services.postgres.ports[5432]" in block
    assert "pg_isready" in block
    assert '"psycopg[binary]>=3.2,<4"' in block
    assert block.count("set -o pipefail") == 3
    assert "tee artifacts/postgres/repository.log" in block
    assert "tee artifacts/postgres/story.log" in block
    assert "if: always()" in block and "actions/upload-artifact@v4" in block
    doc = _load()
    if "_raw" not in doc:
        job = doc["jobs"]["postgres-service"]
        assert job["services"]["postgres"]["ports"] == ["5432/tcp"]
        assert "TELEGRAM_TEST_PG_DSN" not in job.get("env", {})
        checks = [step for step in job["steps"] if "scripts/validate_" in step.get("run", "")
                  and step.get("name") != management_name]
        assert len(checks) == 3
        for step in checks:
            assert "job.services.postgres.ports[5432]" in step["env"]["TELEGRAM_TEST_PG_DSN"]


def _job_step(job: str, name: str) -> str:
    text = WORKFLOW.read_text(encoding="utf-8")
    block = text.split(f"  {job}:\n", 1)[1]
    block = re.split(r"\n  [a-z][a-z0-9-]*:\n", block, maxsplit=1)[0]
    marker = f"      - name: {name}\n"
    assert marker in block, f"{job} missing step: {name}"
    step = block.split(marker, 1)[1].split("\n      - ", 1)[0]
    return "\n".join(line for line in step.splitlines() if not line.lstrip().startswith("#"))


@scenario("language_jobs_build_and_execute_sdk_and_native_checks")
def _t14():
    standalone = _job_step("linux-cpp", "Build standalone client_core")
    assert "language_pack_sdk_test" in standalone.split("--target", 1)[1].split()
    sdk = _job_step("linux-cpp", "Verify language packs through the standalone Qt-free SDK")
    assert "python scripts/validate_language_packs.py --binary build-core/language_pack_sdk_test" in sdk
    assert "--evidence-dir artifacts/linux-language-sdk" in sdk
    for job, build, app in (
        ("linux-desktop", "build-linux", "app_desktop"),
        ("macos-build", "build-macos", "app_desktop.app/Contents/MacOS/app_desktop"),
        ("windows-build", "build", "app_desktop.exe"),
    ):
        build_step = "Build all targets" if job == "windows-build" else (
            "Build Qt desktop + mobile + portable targets"
        )
        targets = _job_step(job, build_step).split("--target", 1)[1].split()
        for target in ("language_pack_sdk_test", "language_resources_test"):
            assert target in targets, f"{job} build must include {target}"
        if job == "windows-build":
            native = _job_step(job, "Verify dark native language workflows")
            assert native.count("python scripts\\validate_desktop_language_packs.py") == 3
            assert native.count("--binary build\\client\\src\\Release\\app_desktop.exe") == 3
            assert native.count("--resources-binary build\\client\\src\\Release\\language_resources_test.exe") == 3
            assert native.count('--qt-bin "%QT_ROOT_DIR%\\bin"') == 3
            assert "--case tags --theme dark" in native
            assert "--case update --storage sqlite --theme dark" in native
            assert ("--case plurals --theme dark --evidence-dir "
                    "artifacts\\windows-language-extra\\plurals-dark || exit /b 1") in native
            assert native.count("|| exit /b 1") == 3
            assert "--evidence-root" not in native
            sweep = _job_step(job, "Validator sweep with built binaries")
            assert "python scripts\\_sweep_validators.py --build-dir build" in sweep
            assert "--evidence-root artifacts\\windows-sweep" in sweep
            assert "--result-json artifacts\\windows-results.json" in sweep
            continue
        native = _job_step(job, "Verify language SDK and native language workflows")
        assert "set -o pipefail" in native
        assert "QT_QPA_PLATFORM: offscreen" in native
        assert f"python scripts/validate_language_packs.py --binary {build}/client/src/core/language_pack_sdk_test" in native
        assert f"language_native=(python scripts/validate_desktop_language_packs.py --binary {build}/client/src/{app}" in native
        assert f'--resources-binary {build}/client/src/language_resources_test --qt-bin "$QT_ROOT_DIR/bin")' in native
        for arguments in (
            "--evidence-dir artifacts/platform-language/native",
            "--case tags --theme dark --evidence-dir artifacts/platform-language/tags-dark",
            "--case update --storage sqlite --theme dark --evidence-dir artifacts/platform-language/update-dark",
            "--case plurals --theme dark --evidence-dir artifacts/platform-language/plurals-dark",
        ):
            assert f'"${{language_native[@]}}" {arguments} 2>&1 | tee ' in native
        assert ("--case plurals --theme dark --evidence-dir artifacts/platform-language/plurals-dark "
                "2>&1 | tee platform-language-plurals-dark.log") in native


@scenario("language_jobs_retain_failure_evidence")
def _t15():
    for job, name, path in (
        ("linux-cpp", "Retain standalone language SDK evidence", "artifacts/linux-language-sdk"),
        ("linux-desktop", "Retain Linux build and runtime evidence", "artifacts/platform-language"),
        ("macos-build", "Retain macOS build and runtime evidence", "artifacts/platform-language"),
        ("windows-build", "Retain Windows validator results", "artifacts/windows-language-extra"),
    ):
        step = _job_step(job, name)
        assert "if: always()" in step, f"{job} must retain language failures"
        assert "uses: actions/upload-artifact@v4" in step
        assert path in step, f"{job} must retain {path}"
        if job in ("linux-desktop", "macos-build"):
            assert "platform-*.log" in step
        if job == "windows-build":
            for evidence in ("windows-sweep", "windows-results.json", "windows-results-logs"):
                assert f"artifacts/{evidence}" in step


@scenario("windows_original_fault_probes_keep_independent_failures")
def _t16():
    cases = (
        ("Probe original video forwarding exit",
         r"python scripts\validate_desktop_photo_album_forward_batches.py",
         (r'--qt-bin "%QT_ROOT_DIR%\bin"', "--case video-files", "--theme light",
          "--platform offscreen", r"--evidence-dir artifacts\windows-native-probes\video-files")),
        ("Probe original pinned startup", r"python scripts\validate_desktop_pinned_messages.py",
         (r'--qt-bin "%QT_ROOT_DIR%\bin"', "--store sqlite", "--mode normal",
          r"--evidence artifacts\windows-native-probes\pinned")),
    )
    for name, command, arguments in cases:
        step = _job_step("windows-build", name)
        assert "if: success() || failure()" in step, f"{name} must run after the other probe fails"
        assert "shell: cmd" in step and command in step
        assert r"--binary build\client\src\Release\app_desktop.exe" in step
        assert "|| exit /b 1" in step, f"{name} must preserve its nonzero exit"
        for argument in arguments:
            assert argument in step, f"{name} missing original selection: {argument}"
        for forbidden in ("continue-on-error:", "|| exit /b 0", "--silent", "--scheduled",
                          "--without-comment", "--timeout"):
            assert forbidden not in step, f"{name} must not alter the original workflow: {forbidden}"


@scenario("windows_probe_evidence_precedes_full_regression_after_failure")
def _t17():
    text = WORKFLOW.read_text(encoding="utf-8")
    block = text.split("  windows-build:\n", 1)[1]
    block = re.split(r"\n  [a-z][a-z0-9-]*:\n", block, maxsplit=1)[0]
    names = (
        "Build all targets", "Verify dark native language workflows",
        "Probe original video forwarding exit", "Probe original pinned startup",
        "Retain early Windows native stack evidence", "Validator sweep with built binaries",
        "Retain Windows validator results",
    )
    positions = [block.index(f"      - name: {name}\n") for name in names]
    assert positions == sorted(positions), "Earlier native gates, independent probes, early upload and full sweep order changed"
    evidence = _job_step("windows-build", names[4])
    assert "if: always()" in evidence and "uses: actions/upload-artifact@v4" in evidence
    assert "name: windows-native-diagnostic-probes" in evidence
    paths = evidence.split("path: |", 1)[1].split("if-no-files-found:", 1)[0]
    assert {line.strip() for line in paths.splitlines() if line.strip()} == {
        "artifacts/windows-native-probes/**/*.log",
        "artifacts/windows-native-probes/**/*-status.json",
    }, "Early diagnostic artifact must contain only logs and process status"
    sweep = _job_step("windows-build", names[5])
    assert "if: success() || failure()" in sweep, "Full sweep must run even after a probe fails"
    assert "continue-on-error:" not in sweep and "|| exit /b 0" not in sweep
    assert "--evidence-root artifacts\\windows-sweep --result-json artifacts\\windows-results.json" in sweep


@scenario("owned_postgres_backup_uses_explicit_fresh_database_wrapper")
def _t18():
    step = _job_step("postgres-service", "Verify isolated PostgreSQL backup and restore")
    assert "if: success() || failure()" in step
    assert "job.services.postgres.ports[5432]" in step
    assert "TELEGRAM_TEST_PG_DSN:" in step
    assert "set -o pipefail" in step
    assert "python scripts/test_owned_postgres_backup.py" in step
    assert ("python scripts/validate_owned_postgres_backup.py --owned-instance "
            "--evidence-dir artifacts/postgres/backup-restore 2>&1 | tee artifacts/postgres/backup-restore.log") in step
    assert "continue-on-error:" not in step and "|| true" not in step
    assert "python scripts/validate_postgres_backup_restore.py" not in step
    evidence = _job_step("postgres-service", "Retain physical PostgreSQL results")
    assert "if: always()" in evidence and "path: artifacts/postgres" in evidence


@scenario("portable_tls_has_real_standalone_and_native_platform_acceptance")
def _t19():
    standalone = _job_step("linux-cpp", "Build standalone client_core")
    assert "portable_tls_test" in standalone
    assert "-DCMAKE_DISABLE_FIND_PACKAGE_Qt6=TRUE" in standalone
    assert "libssl-dev" in _job_step("linux-cpp", "Install build deps")
    run = _job_step("linux-cpp", "Verify standalone portable TLS against the real Python service")
    assert ("python scripts/validate_portable_tls.py --binary build-core/portable_tls_test "
            "--evidence-dir artifacts/linux-portable-tls") in run
    retained = _job_step("linux-cpp", "Retain standalone portable TLS evidence")
    assert "if: always()" in retained and "path: artifacts/linux-portable-tls" in retained
    for job, build, binary in (
        ("linux-desktop", "build-linux", "build-linux/client/src/app_desktop"),
        ("macos-build", "build-macos", "build-macos/client/src/app_desktop.app/Contents/MacOS/app_desktop"),
    ):
        step = _job_step(job, "Verify portable and native TLS against the real Python service")
        assert "set -o pipefail" in step and "QT_QPA_PLATFORM: offscreen" in step
        assert (f"python scripts/validate_portable_tls.py --binary {build}/client/src/core/portable_tls_test "
                "--evidence-dir artifacts/platform-tls/core") in step
        assert (f"python scripts/validate_desktop_tls_runtime.py --binary {binary} "
                '--qt-bin "$QT_ROOT_DIR/bin" --evidence-dir artifacts/platform-tls/native') in step
        assert "portable_tls_test" in _job_step(job, "Build Qt desktop + mobile + portable targets")
        retained = _job_step(job, "Retain Linux build and runtime evidence" if job == "linux-desktop"
                             else "Retain macOS build and runtime evidence")
        assert "if: always()" in retained and "artifacts/platform-tls" in retained
        for forbidden in ("continue-on-error:", "|| true", "--tls-insecure"):
            assert forbidden not in step
    assert "brew install openssl@3" in _job_step("macos-build", "Install portable TLS dependency")
    assert '-DOPENSSL_ROOT_DIR="$(brew --prefix openssl@3)"' in _job_step("macos-build", "Configure")


@scenario("windows_audio_lifetime_trials_preserve_original_baselines_and_failures")
def _t20():
    text = WORKFLOW.read_text(encoding="utf-8")
    block = text.split("  windows-build:\n", 1)[1]
    block = re.split(r"\n  [a-z][a-z0-9-]*:\n", block, maxsplit=1)[0]
    names = (
        "Probe original video forwarding exit", "Probe original pinned startup",
        "Probe video with main-thread COM lifetime", "Probe video with main-thread audio provider",
        "Retain early Windows native stack evidence", "Validator sweep with built binaries",
    )
    positions = [block.index(f"      - name: {name}\n") for name in names]
    assert positions == sorted(positions), "Audio trials must follow baselines and precede early upload/full sweep"
    assert block.count("TELEGRAM_NATIVE_AUDIO_LIFETIME_CONTROL:") == 2
    for name in names[:2]:
        assert "TELEGRAM_NATIVE_AUDIO_LIFETIME_CONTROL" not in _job_step("windows-build", name)
    for name, selection in zip(names[2:4], ("main-apartment", "main-provider")):
        step = _job_step("windows-build", name)
        assert "if: success() || failure()" in step and "shell: cmd" in step
        assert f"TELEGRAM_NATIVE_AUDIO_LIFETIME_CONTROL: {selection}" in step
        assert r"python scripts\validate_desktop_photo_album_forward_batches.py" in step
        assert r"--binary build\client\src\Release\app_desktop.exe" in step
        assert r'--qt-bin "%QT_ROOT_DIR%\bin"' in step
        assert "--case video-files --theme light --platform offscreen" in step
        assert rf"--evidence-dir artifacts\windows-native-probes\audio-{selection}" in step
        assert "|| exit /b 1" in step
        for forbidden in ("continue-on-error:", "|| exit /b 0", "--timeout", "--silent", "--scheduled",
                          "--without-comment", "QT_FFMPEG_DECODING_HW_DEVICE_TYPES", "QT_MEDIA_BACKEND"):
            assert forbidden not in step, f"Trial must preserve original workflow: {forbidden}"


@scenario("story_management_runs_real_sdk_native_and_owned_pg_with_retained_evidence")
def _t21():
    def command(step: str, prefix: str) -> str:
        active = [line.strip().removeprefix("run: ") for line in step.splitlines()]
        matches = [line for line in active if line.startswith(prefix)]
        assert len(matches) == 1, f"Missing or ambiguous active Story command: {prefix}"
        return matches[0]

    standalone = _job_step("linux-cpp", "Build standalone client_core")
    assert "story_management_test" in standalone and "-DCMAKE_DISABLE_FIND_PACKAGE_Qt6=TRUE" in standalone
    sdk = _job_step("linux-cpp", "Verify standalone atomic Story management")
    line = command(sdk, "python scripts/validate_story_management.py ")
    assert "--binary build-core/story_management_test" in line
    assert "--evidence-dir artifacts/linux-story-management" in line
    retained = _job_step("linux-cpp", "Retain standalone Story management evidence")
    assert "if: always()" in retained and "path: artifacts/linux-story-management" in retained
    for job, build, binary, retained_name in (
        ("linux-desktop", "build-linux", "build-linux/client/src/app_desktop", "Retain Linux build and runtime evidence"),
        ("macos-build", "build-macos", "build-macos/client/src/app_desktop.app/Contents/MacOS/app_desktop",
         "Retain macOS build and runtime evidence"),
    ):
        assert "story_management_test" in _job_step(job, "Build Qt desktop + mobile + portable targets")
        sdk = _job_step(job, "Verify atomic Story management through SDK")
        native = _job_step(job, "Verify atomic Story management through native UI")
        assert "if: success() || failure()" in sdk and "if: success() || failure()" in native
        assert "set -o pipefail" in sdk and "set -o pipefail" in native
        sdk_line = command(sdk, "python scripts/validate_story_management.py ")
        native_line = command(native, "python scripts/validate_desktop_story_management.py ")
        assert f"--binary {build}/client/src/core/story_management_test" in sdk_line
        assert "--evidence-dir artifacts/platform-story-management/sdk" in sdk_line
        assert "| tee platform-story-management-sdk.log" in sdk_line
        assert f"--binary {binary}" in native_line and '--qt-bin "$QT_ROOT_DIR/bin"' in native_line
        assert "--expected-qt-version 6.11.3 --platform offscreen" in native_line
        assert "--evidence-dir artifacts/platform-story-management/native" in native_line
        assert "| tee platform-story-management-native.log" in native_line
        retained = _job_step(job, retained_name)
        assert "if: always()" in retained and "artifacts/platform-story-management" in retained
        for step in (sdk, native):
            for forbidden in ("continue-on-error:", "|| true", "if: false", "--api-only", "--case", "--storage", "--theme"):
                assert forbidden not in step, f"Story matrix/failure propagation was weakened: {forbidden}"
    assert "story_management_test" in _job_step("windows-build", "Build all targets")
    for name, script, binary, suffix in (
        ("Verify atomic Story management through SDK", "validate_story_management.py",
         r"build\client\src\core\Release\story_management_test.exe", "sdk"),
        ("Verify atomic Story management through native UI", "validate_desktop_story_management.py",
         r"build\client\src\Release\app_desktop.exe", "native"),
    ):
        step = _job_step("windows-build", name)
        assert "if: success() || failure()" in step and "shell: cmd" in step
        line = command(step, "python scripts\\" + script + " ")
        assert "--binary " + binary in line and rf"--evidence-dir artifacts\windows-story-management\{suffix}" in line
        assert line.endswith("|| exit /b 1")
        if suffix == "native":
            assert '--qt-bin "%QT_ROOT_DIR%\\bin"' in line
            assert "--expected-qt-version 6.11.3 --platform offscreen" in line
        for forbidden in ("continue-on-error:", "|| exit /b 0", "if: false", "--api-only", "--case", "--storage", "--theme"):
            assert forbidden not in step
    retained = _job_step("windows-build", "Retain Windows Story management evidence")
    assert "if: always()" in retained and "path: artifacts/windows-story-management" in retained
    text = WORKFLOW.read_text(encoding="utf-8").split("  windows-build:\n", 1)[1]
    assert text.index("      - name: Retain Windows Story management evidence\n") < text.index(
        "      - name: Validator sweep with built binaries\n")
    pg = _job_step("postgres-service", "Verify atomic Story management with owned PostgreSQL")
    assert "if: success() || failure()" in pg and "set -o pipefail" in pg
    assert "job.services.postgres.ports[5432]" in pg
    line = command(pg, "python scripts/validate_story_management.py ")
    assert '--pg-dsn "$TELEGRAM_TEST_PG_DSN"' in line
    assert "--evidence-dir artifacts/postgres/story-management" in line and "| tee artifacts/postgres/story-management.log" in line
    assert "continue-on-error:" not in pg and "|| true" not in pg


@scenario("profile_story_pins_use_real_core_owned_pg_and_full_native_matrix")
def _t22():
    standalone = _job_step("linux-cpp", "Verify standalone profile Story pins")
    assert "run: python scripts/validate_story_pinning.py --binary build-core/story_management_test" in standalone
    assert "--evidence-dir artifacts/linux-story-management/pins" in standalone
    for job, build in (("linux-desktop", "build-linux"), ("macos-build", "build-macos")):
        step = _job_step(job, "Verify atomic Story management through SDK")
        active = [line.strip() for line in step.splitlines()
                  if line.strip().startswith("python scripts/validate_story_pinning.py ")]
        assert len(active) == 1
        assert f"--binary {build}/client/src/core/story_management_test" in active[0]
        assert "--evidence-dir artifacts/platform-story-management/pin-sdk" in active[0]
        assert "| tee platform-story-pins-sdk.log" in active[0]
        assert "set -o pipefail" in step and "if: success() || failure()" in step
        native = _job_step(job, "Verify atomic Story management through native UI")
        assert all(value not in native for value in ("--case", "--storage", "--theme", "--api-only"))
    windows = _job_step("windows-build", "Verify atomic Story management through SDK")
    active = [line.strip() for line in windows.splitlines()
              if line.strip().startswith("python scripts\\validate_story_pinning.py ")]
    assert len(active) == 1 and active[0].endswith("|| exit /b 1")
    assert r"--binary build\client\src\core\Release\story_management_test.exe" in active[0]
    assert r"--evidence-dir artifacts\windows-story-management\pin-sdk" in active[0]
    pg = _job_step("postgres-service", "Verify atomic Story management with owned PostgreSQL")
    active = [line.strip() for line in pg.splitlines()
              if line.strip().startswith("python scripts/validate_story_pinning.py ")]
    assert len(active) == 1 and '--pg-dsn "$TELEGRAM_TEST_PG_DSN"' in active[0]
    assert "--evidence-dir artifacts/postgres/story-pins" in active[0]
    assert "| tee artifacts/postgres/story-pins.log" in active[0] and "set -o pipefail" in pg
    for step in (standalone, windows, pg):
        assert all(value not in step for value in ("continue-on-error:", "|| exit /b 0", "|| true", "if: false"))


@scenario("own_story_archive_uses_full_native_matrix_and_owned_postgres")
def _t23():
    for job, binary, retained_name in (
        ("linux-desktop", "build-linux/client/src/app_desktop", "Retain Linux build and runtime evidence"),
        ("macos-build", "build-macos/client/src/app_desktop.app/Contents/MacOS/app_desktop",
         "Retain macOS build and runtime evidence"),
        ("windows-build", r"build\client\src\Release\app_desktop.exe", "Retain Windows Story management evidence"),
    ):
        step = _job_step(job, "Verify real Story archive through native UI")
        assert "if: success() || failure()" in step
        separator = "\\" if job == "windows-build" else "/"
        commands = [line.strip() for line in step.splitlines()
                    if line.strip().startswith("python scripts" + separator + "validate_desktop_story_archive.py ")]
        assert len(commands) == 1 and "--binary " + binary in commands[0]
        assert "--expected-qt-version 6.11.3 --platform offscreen" in commands[0]
        if job == "windows-build":
            assert "shell: cmd" in step and commands[0].endswith("|| exit /b 1")
            assert r'--qt-bin "%QT_ROOT_DIR%\bin"' in commands[0]
            assert r"--evidence-dir artifacts\windows-story-management\archive-native" in commands[0]
        else:
            assert "set -o pipefail" in step and '--qt-bin "$QT_ROOT_DIR/bin"' in commands[0]
            assert "--evidence-dir artifacts/platform-story-management/archive-native" in commands[0]
            assert "| tee platform-story-archive-native.log" in commands[0]
        for forbidden in ("continue-on-error:", "|| true", "|| exit /b 0", "if: false", "--case", "--storage", "--theme", "--api-only"):
            assert forbidden not in step, f"Archive failure/matrix was weakened: {forbidden}"
        retained = _job_step(job, retained_name)
        assert "if: always()" in retained
        artifact_root = "artifacts/windows-story-management" if job == "windows-build" else "artifacts/platform-story-management"
        assert artifact_root in retained
    pg = _job_step("postgres-service", "Verify atomic Story management with owned PostgreSQL")
    commands = [line.strip() for line in pg.splitlines()
                if line.strip().startswith("python scripts/validate_story_archive.py ")]
    assert len(commands) == 1 and '--pg-dsn "$TELEGRAM_TEST_PG_DSN"' in commands[0]
    assert "--evidence-dir artifacts/postgres/story-archive" in commands[0]
    assert "| tee artifacts/postgres/story-archive.log" in commands[0]
    assert "set -o pipefail" in pg and "if: success() || failure()" in pg
    assert "continue-on-error:" not in pg and "|| true" not in pg

@scenario("own_story_recent_uses_full_native_matrix_and_owned_postgres")
def _t24():
    for job, binary, retained_name in (
        ("linux-desktop", "build-linux/client/src/app_desktop", "Retain Linux build and runtime evidence"),
        ("macos-build", "build-macos/client/src/app_desktop.app/Contents/MacOS/app_desktop",
         "Retain macOS build and runtime evidence"),
        ("windows-build", r"build\client\src\Release\app_desktop.exe", "Retain Windows Story management evidence"),
    ):
        step = _job_step(job, "Verify real Story recent through native UI")
        assert "if: success() || failure()" in step
        separator = "\\" if job == "windows-build" else "/"
        commands = [line.strip() for line in step.splitlines()
                    if line.strip().startswith("python scripts" + separator + "validate_desktop_story_recent.py ")]
        assert len(commands) == 1 and "--binary " + binary in commands[0]
        assert "--expected-qt-version 6.11.3 --platform offscreen" in commands[0]
        if job == "windows-build":
            assert "shell: cmd" in step and commands[0].endswith("|| exit /b 1")
            assert r'--qt-bin "%QT_ROOT_DIR%\bin"' in commands[0]
            assert r"--evidence-dir artifacts\windows-story-management\recent-native" in commands[0]
        else:
            assert "set -o pipefail" in step and '--qt-bin "$QT_ROOT_DIR/bin"' in commands[0]
            assert "--evidence-dir artifacts/platform-story-management/recent-native" in commands[0]
            assert "| tee platform-story-recent-native.log" in commands[0]
        for forbidden in ("continue-on-error:", "|| true", "|| exit /b 0", "if: false", "--case", "--storage", "--theme", "--api-only"):
            assert forbidden not in step, f"Recent failure/matrix was weakened: {forbidden}"
        retained = _job_step(job, retained_name)
        assert "if: always()" in retained
        artifact_root = "artifacts/windows-story-management" if job == "windows-build" else "artifacts/platform-story-management"
        assert artifact_root in retained
    pg = _job_step("postgres-service", "Verify atomic Story management with owned PostgreSQL")
    commands = [line.strip() for line in pg.splitlines()
                if line.strip().startswith("python scripts/validate_story_recent.py ")]
    assert len(commands) == 1 and '--pg-dsn "$TELEGRAM_TEST_PG_DSN"' in commands[0]
    assert "--evidence-dir artifacts/postgres/story-recent" in commands[0]
    assert "| tee artifacts/postgres/story-recent.log" in commands[0]
    assert "set -o pipefail" in pg and "if: success() || failure()" in pg
    assert "continue-on-error:" not in pg and "|| true" not in pg

@scenario("own_story_albums_uses_full_native_matrix_and_owned_postgres")
def _t25():
    for job, binary, retained_name in (
        ("linux-desktop", "build-linux/client/src/app_desktop", "Retain Linux build and runtime evidence"),
        ("macos-build", "build-macos/client/src/app_desktop.app/Contents/MacOS/app_desktop",
         "Retain macOS build and runtime evidence"),
        ("windows-build", r"build\client\src\Release\app_desktop.exe", "Retain Windows Story management evidence"),
    ):
        step = _job_step(job, "Verify real Story albums through native UI")
        assert "if: success() || failure()" in step
        separator = "\\" if job == "windows-build" else "/"
        commands = [line.strip() for line in step.splitlines()
                    if line.strip().startswith("python scripts" + separator + "validate_desktop_story_albums.py ")]
        assert len(commands) == 1 and "--binary " + binary in commands[0]
        assert "--expected-qt-version 6.11.3 --platform offscreen" in commands[0]
        if job == "windows-build":
            assert "shell: cmd" in step and commands[0].endswith("|| exit /b 1")
            assert r'--qt-bin "%QT_ROOT_DIR%\bin"' in commands[0]
            assert r"--evidence-dir artifacts\windows-story-management\albums-native" in commands[0]
        else:
            assert "set -o pipefail" in step and '--qt-bin "$QT_ROOT_DIR/bin"' in commands[0]
            assert "--evidence-dir artifacts/platform-story-management/albums-native" in commands[0]
            assert "| tee platform-story-albums-native.log" in commands[0]
        for forbidden in ("continue-on-error:", "|| true", "|| exit /b 0", "if: false", "--case", "--storage", "--theme", "--api-only"):
            assert forbidden not in step, f"Album failure/matrix was weakened: {forbidden}"
        retained = _job_step(job, retained_name)
        assert "if: always()" in retained
        artifact_root = "artifacts/windows-story-management" if job == "windows-build" else "artifacts/platform-story-management"
        assert artifact_root in retained
        sdk = _job_step(job, "Verify real Story album reorder through Core")
        sdk_binary = (r"build\client\src\core\Release\story_albums_test.exe" if job == "windows-build"
                      else "build-linux/client/src/core/story_albums_test" if job == "linux-desktop"
                      else "build-macos/client/src/core/story_albums_test")
        sdk_commands = [line.strip() for line in sdk.splitlines()
                        if line.strip().startswith("python scripts" + separator + "validate_story_album_reorder.py ")]
        assert len(sdk_commands) == 1 and "--binary " + sdk_binary in sdk_commands[0]
        assert "if: success() || failure()" in sdk
        for forbidden in ("continue-on-error:", "|| true", "|| exit /b 0", "if: false", "--api-only"):
            assert forbidden not in sdk, f"Album Core failure was weakened: {forbidden}"
        if job == "windows-build":
            assert "shell: cmd" in sdk and sdk_commands[0].endswith("|| exit /b 1")
            assert r"--evidence-dir artifacts\windows-story-management\albums-sdk" in sdk_commands[0]
        else:
            assert "set -o pipefail" in sdk
            assert "--evidence-dir artifacts/platform-story-management/albums-sdk" in sdk_commands[0]
            assert "| tee platform-story-albums-sdk.log" in sdk_commands[0]
    pg = _job_step("postgres-service", "Verify atomic Story management with owned PostgreSQL")
    commands = [line.strip() for line in pg.splitlines()
                if line.strip().startswith("python scripts/validate_story_album_reorder.py ")]
    assert len(commands) == 1 and '--pg-dsn "$TELEGRAM_TEST_PG_DSN"' in commands[0]
    assert "--evidence-dir artifacts/postgres/story-album-reorder" in commands[0]
    assert "| tee artifacts/postgres/story-album-reorder.log" in commands[0]
    assert "set -o pipefail" in pg and "if: success() || failure()" in pg
    assert "continue-on-error:" not in pg and "|| true" not in pg


@scenario("intel_sweep_partitions_preserve_full_acceptance")
def _intel_sweep_partitions():
    raw = WORKFLOW.read_text(encoding="utf-8")
    mac = raw.split("  macos-build:", 1)[1].split("  windows-build:", 1)[0]
    entries = re.findall(r"- runner: (\S+)\n            arch: (\S+)\n            sweep_index: (\d+)\n            sweep_count: (\d+)", mac)
    assert entries == [("macos-15-intel", "x86_64", str(index), "3") for index in range(3)] + [
        ("macos-latest", "arm64", "0", "1")]
    step = _job_step("macos-build", "Validator sweep with built binaries")
    assert '--shard-index "${{ matrix.sweep_index }}" --shard-count "${{ matrix.sweep_count }}"' in step
    for forbidden in ("continue-on-error:", "|| true", "--only", "--case", "--storage", "--theme"):
        assert forbidden not in step
    assert "format('-shard-{0}', matrix.sweep_index)" in _job_step("macos-build", "Retain macOS validator results")
    aggregate = raw.split("  macos-intel-results:", 1)[1]
    assert "needs: macos-build" in aggregate and "if: always()" in aggregate
    assert "macos-validator-results-x86_64-shard-*" in aggregate
    assert '--count 3 --source-head "$GITHUB_SHA" --platform darwin --architecture x86_64' in aggregate
    assert "name: macos-validator-results-x86_64" in aggregate
    assert "continue-on-error:" not in aggregate and "|| true" not in aggregate
    assert "Check validator partition and aggregation contracts" in raw


@scenario("foreign_native_conference_media_is_built_and_executed")
def _foreign_native_conference_media():
    for job, build in (("linux-desktop", "build-linux"), ("macos-build", "build-macos")):
        step = _job_step(job, "Verify native conference media transport")
        assert "if: success() || failure()" in step
        assert "QT_QPA_PLATFORM: offscreen" in step and "set -o pipefail" in step
        assert (f"cmake --build {build} --parallel 2 --target core_service_chain_test conference_media_test "
                "2>&1 | tee platform-conference-media-build.log") in step
        assert (f"python scripts/validate_conference_media.py --binary {build}/client/src/core_service_chain_test "
                f"--native-binary {build}/client/src/conference_media_test 2>&1 | tee platform-conference-media.log") in step
        for forbidden in ("continue-on-error:", "|| true", "if: false", "--api-only"):
            assert forbidden not in step, f"Native media execution was weakened: {forbidden}"


def main() -> int:
    failed = 0
    for name, fn in SCENARIOS:
        try:
            fn()
            print(f"[ok ] {name}")
        except AssertionError as e:
            print(f"[FAIL] {name}: {e}")
            failed += 1
    total = len(SCENARIOS)
    print(f"passed {total - failed}/{total}")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())

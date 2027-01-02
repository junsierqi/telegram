"""Verify native interface language resources, scoped failures and actual process restart."""
from __future__ import annotations

import argparse
from contextlib import contextmanager
from copy import deepcopy
import ctypes
import errno
from ctypes import wintypes
import hashlib
import json
import os
from pathlib import Path
import signal
import ssl
import subprocess
import sys
import threading
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts import validate_language_packs as language
from scripts._sweep_validators import _stop_validator
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_channel_service import snapshot
from server.server.app import create_app
from server.server.protocol import MessageType as T
from server.server.services.language_packs import LanguagePacksService, read_language_packs

CASES = (
    "success", "english", "empty", "cancel", "directory-failure", "pack-failure",
    "inconsistent", "save-failure", "restart-failure", "closed", "covered", "stale",
    "directory-closed",
    "update", "update-base", "update-full", "update-current", "update-failure", "update-future",
    "tags", "plurals",
)
PUBLIC_CASES = (
    "public-success", "public-default-closed", "public-directory-closed",
    "public-closed", "public-stale", "public-config-changed", "public-legacy",
)
DEFAULT_RETURN_CASES = (
    "public-default-return", "public-default-return-cancel", "public-default-return-save-failure",
    "public-default-return-restart-failure", "public-default-return-closed",
    "public-default-return-stale", "public-default-return-covered",
)
CASES += PUBLIC_CASES + DEFAULT_RETURN_CASES


def publication() -> dict:
    value = language.publication()
    value["packs"][1]["strings"].update({
        "lng_menu_settings": "设置", "lng_settings_my_account": "我的账户",
        "lng_settings_section_notify": "通知和声音", "lng_settings_section_privacy": "隐私和安全",
        "lng_settings_section_chat_settings": "聊天设置", "lng_settings_section_filters": "文件夹",
        "lng_settings_advanced": "高级", "lng_settings_section_devices": "扬声器和摄像头",
        "lng_settings_power_menu": "电量和动画", "lng_box_ok": "确定",
        "lng_sure_save_language": "Telegram 将重新启动以更改语言",
        "lng_languages": "可用语言", "lng_participant_filter": "搜索语言",
        "lng_start_msgs": "开始聊天",
        "lng_intro_backend_about": "连接到你选择的消息服务器。\n你的账号和聊天记录保存在所选后端。",
    })
    return value


SUGGESTION_CASES = (
    "public-suggestion", "public-suggestion-cancel", "public-suggestion-covered",
    "public-suggestion-closed", "public-suggestion-stale", "public-suggestion-config-changed",
    "public-suggestion-save-failure", "public-suggestion-restart-failure",
    "public-suggestion-empty", "public-suggestion-private", "public-suggestion-priority",
    "public-suggestion-directory-closed", "public-suggestion-pack-closed", "public-suggestion-legacy",
)
CASES += SUGGESTION_CASES

NOTIFICATION_CASES = (
    "notifications", "notifications-base", "notifications-fallback", "notifications-empty",
)
CASES += NOTIFICATION_CASES
# Deliberately distinct owned test strings, not a shipped translation catalogue.
NOTIFICATION_CAPTIONS = {
    "lng_settings_section_notify": [
        "Notifications and Sounds",
        "通知设置：1"
    ],
    "lng_settings_notify_global": [
        "Global settings",
        "通知设置：2"
    ],
    "lng_settings_desktop_notify": [
        "Desktop notifications",
        "通知设置：3"
    ],
    "lng_settings_master_volume_notifications": [
        "Volume",
        "通知设置：4"
    ],
    "lng_settings_sound_allowed": [
        "Allow sound",
        "通知设置：5"
    ],
    "lng_settings_alert_windows": [
        "Flash the taskbar icon",
        "通知设置：6"
    ],
    "lng_settings_notify_title": [
        "Notifications for chats",
        "通知设置：7"
    ],
    "lng_settings_badge_title": [
        "Badge counter",
        "通知设置：8"
    ],
    "lng_settings_include_muted": [
        "Include muted chats in unread count",
        "通知设置：9"
    ],
    "lng_settings_include_muted_folders": [
        "Include muted chats in folder counters",
        "通知设置：10"
    ],
    "lng_settings_count_unread": [
        "Count unread messages",
        "通知设置：11"
    ],
    "lng_settings_events_title": [
        "Events",
        "通知设置：12"
    ],
    "lng_settings_events_joined": [
        "Contact joined Telegram",
        "通知设置：13"
    ],
    "lng_settings_events_pinned": [
        "Pinned messages",
        "通知设置：14"
    ],
    "lng_settings_notifications_calls_title": [
        "Calls",
        "通知设置：15"
    ]
}

MEDIA_CASES = ("media", "media-base", "media-fallback", "media-empty")
CASES += MEDIA_CASES
MEDIA_CAPTIONS = {
    "lng_settings_section_devices": [
        "Speakers and Camera",
        "扬声器和摄像头"
    ],
    "lng_settings_call_section_output": [
        "Speakers and headphones",
        "扬声器与耳机"
    ],
    "lng_settings_call_section_input": [
        "Microphone",
        "麦克风"
    ],
    "lng_settings_devices_calls": [
        "Calls and video chats",
        "通话和视频聊天"
    ],
    "lng_settings_devices_calls_same": [
        "Use the same devices for calls",
        "通话使用相同设备"
    ],
    "lng_settings_call_camera": [
        "Camera",
        "摄像头"
    ],
    "lng_settings_call_input_device": [
        "Input device",
        "输入设备"
    ],
    "lng_settings_call_output_device": [
        "Output device",
        "输出设备"
    ],
    "lng_settings_call_device_default": [
        "Default",
        "默认"
    ],
    "lng_settings_devices_inactive": [
        "Unavailable",
        "不可用"
    ],
    "lng_box_ok": [
        "OK",
        "确定"
    ],
    "lng_settings_call_section_other": [
        "Other settings",
        "其他设置"
    ],
    "lng_settings_call_accept_calls": [
        "Accept calls on this device",
        "允许此设备接听通话"
    ],
    "lng_settings_call_open_system_prefs": [
        "Open system sound preferences",
        "打开系统声音设置"
    ]
}


CHAT_SETTINGS_CASES = (
    "chat-settings", "chat-settings-base", "chat-settings-fallback", "chat-settings-empty",
)
CASES += CHAT_SETTINGS_CASES

# Distinct operator-owned fixture captions, not a shipped translation catalogue.
CHAT_SETTINGS_CAPTIONS = {
    "lng_settings_section_chat_settings": [
        "Chat Settings",
        "聊天设置：1"
    ],
    "lng_settings_themes": [
        "Color theme",
        "聊天设置：2"
    ],
    "lng_settings_section_background": [
        "Chat background",
        "聊天设置：3"
    ],
    "lng_settings_bg_from_gallery": [
        "Choose from Gallery",
        "聊天设置：4"
    ],
    "lng_settings_bg_from_file": [
        "Choose from File",
        "聊天设置：5"
    ],
    "lng_settings_bg_tile": [
        "Tile background",
        "聊天设置：6"
    ],
    "lng_settings_stickers_emoji": [
        "Stickers and Emoji",
        "聊天设置：7"
    ],
    "lng_settings_messages": [
        "Messages",
        "聊天设置：8"
    ],
    "lng_settings_send_enter": [
        "Send with Enter",
        "聊天设置：9"
    ],
    "lng_settings_send_ctrlenter": [
        "Send with Ctrl+Enter",
        "聊天设置：10"
    ],
    "lng_settings_chat_quick_action_reply": [
        "Reply with double click",
        "聊天设置：11"
    ],
    "lng_settings_chat_quick_action_react": [
        "Send reaction with double click",
        "聊天设置：12"
    ],
    "lng_settings_shortcuts": [
        "Keyboard shortcuts",
        "聊天设置：13"
    ]
}


@contextmanager
def suggestion_service(folder: Path, ui: Path, storage: str, case: str, source: Path,
                       witness: dict, tls_files: tuple[Path, Path] | None = None):
    root = folder / "owned-suggestion"
    root.mkdir()
    codes = ("en",) if case == "public-suggestion-private" else ("en", "zh-CN")
    hint = "" if case == "public-suggestion-empty" else "zh-CN"
    options = {"db_file": str(root / "state.sqlite3")} if storage == "sqlite" else {
        "state_file": str(root / "state.json")}
    held = case in {"public-suggestion-directory-closed", "public-suggestion-pack-closed"}
    if not held and case != "public-suggestion-legacy":
        original = language.entrypoint.cli_command

        def command(path: Path, backend: str, port: int = 0) -> list[str]:
            result = original(path, backend, port) + ["--language-packs-file", str(source),
                "--suggested-language-code", hint]
            for code in codes:
                result += ["--public-language-code", code]
            if tls_files:
                result += ["--tls-cert-file", str(tls_files[0]), "--tls-key-file", str(tls_files[1])]
            return result

        with patch.object(language.entrypoint, "cli_command", command), language.entrypoint.cli_server(
            root, folder, case + "-" + storage, storage, None, no_seed=True,
        ) as (child, address):
            witness.update(service_kind="actual-no-seed-main-cli", service_pid=child.pid)
            yield address
        assert child.poll() is not None
        return
    assert tls_files is None, "Owned response gates use the existing plain local TCP fixture"
    app = create_app(seed_defaults=False, language_packs=read_language_packs(source),
                     public_language_codes=codes, suggested_language_code=hint, **options)
    app.state.save_runtime_state()
    dispatch = app.dispatch
    release = threading.Event()

    def observed(message, **arguments):
        response = dispatch(message, **arguments)
        kind = message.get("type")
        operation = ("suggestion" if kind == T.PUBLIC_LANGUAGE_SUGGESTION_GET_REQUEST else
                     "pack" if kind == T.PUBLIC_LANGUAGE_PACK_GET_REQUEST else "")
        if not operation:
            return response
        witness["operations"].append(operation)
        assert message.get("actor_user_id") == message.get("session_id") == ""
        assert not app.state.users and not app.state.sessions
        if case == "public-suggestion-legacy" and operation == "suggestion":
            if not witness["injected"]:
                witness["injected"].append("legacy-suggestion")
            return {**response, "type": "error", "payload": {
                "code": "unsupported_provider", "message": "Owned legacy suggestion API"}}
        should_hold = (case == "public-suggestion-directory-closed" and operation == "suggestion"
                       or case == "public-suggestion-pack-closed" and operation == "pack"
                       and message.get("payload", {}).get("language_code") == "zh-CN")
        if should_hold and not witness["injected"]:
            witness["injected"].append(operation)
            (ui / "language-suggestion-held").write_text("held", encoding="utf-8")
            deadline = time.monotonic() + 35
            while not release.is_set() and not (ui / "language-suggestion-release").exists():
                assert time.monotonic() < deadline, "Owned suggestion response gate timed out"
                release.wait(.005)
        return response

    witness["service_kind"] = "production-no-seed-factory-with-owned-response-control"
    with patch.object(app, "dispatch", observed), local_server(app) as address:
        try:
            yield address
        finally:
            release.set()


def verify_suggestion_case(binary: Path, evidence: Path, storage: str, case: str,
                           theme: str, environment: dict, expected_qt: str,
                           tls_files: tuple[Path, Path] | None = None) -> dict:
    folder = evidence / (storage + "-" + case + "-" + theme)
    ui = folder / "ui"
    ui.mkdir(parents=True)
    preferences = ui / "Telegram-like"
    preferences.mkdir()
    (preferences / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n",
        encoding="utf-8")
    (ui / "language-case").write_text(case, encoding="utf-8")
    value = publication()
    caption = "继续使用简体中文"
    value["packs"][1]["strings"]["lng_switch_to_this"] = caption
    (ui / "language-suggestion-caption").write_text(caption, encoding="utf-8")
    source = folder / "owned-suggestion-publication.json"
    source.write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding="utf-8")
    source_hash = hashlib.sha256(source.read_bytes()).hexdigest()
    english = {"action": "Start Messaging", "description":
               "Connect to your messaging server.\nYour account and chats stay with the selected backend."}
    chinese = {"action": "开始聊天", "description":
               "连接到你选择的消息服务器。\n你的账号和聊天记录保存在所选后端。"}
    initial = chinese if case == "public-suggestion-priority" else english
    (ui / "language-intro-expected.json").write_text(
        json.dumps({"initial": initial, "restart": chinese}, ensure_ascii=False), encoding="utf-8")
    witness = {"operations": [], "injected": []}
    cache = ui / "language-resources.json"
    with suggestion_service(folder, ui, storage, case, source, witness, tls_files) as address:
        if case == "public-suggestion-priority":
            with Peer(address) as guest:
                if tls_files:
                    guest.stream.close()
                    context = ssl.create_default_context(cafile=str(tls_files[0]))
                    guest.socket = context.wrap_socket(guest.socket, server_hostname="localhost")
                    guest.stream = guest.socket.makefile("rwb")
                expected = LanguagePacksService(read_language_packs(source), suggested_language_code="zh-CN")
                language.public_resources(guest, expected)
                packs = []
                for item in expected.languages()["languages"]:
                    pack = guest.request(T.PUBLIC_LANGUAGE_PACK_GET_REQUEST, {"language_code": item["language_code"]})
                    packs.append({**pack["payload"]["language"], "strings": pack["payload"]["strings"]})
            identity = ["project", address[0], address[1], bool(tls_files), False, "localhost" if tls_files else ""]
            publisher = hashlib.sha256(json.dumps(identity, separators=(",", ":")).encode()).hexdigest()
            cache.write_text(json.dumps({"version": 1, "publisher": publisher,
                                        "language_code": "zh-CN", "packs": packs}, ensure_ascii=False), encoding="utf-8")
        before = cache.read_bytes() if cache.exists() else None
        report = run_native(binary, ui, address, environment, public_access=True, tls=bool(tls_files))
        success = case == "public-suggestion"
        assert (report["restart"] is not None) == success
        expected_code = "zh-CN" if success or case == "public-suggestion-priority" else "en"
        observations = [report["parent"]] + ([report["restart"]["observation"]] if success else [])
        for observation in observations:
            assert observation["compiled_qt"] == observation["runtime_qt"] == expected_qt
            assert observation["scenario"] == case and observation["language_code"] == expected_code
            assert observation["authenticated"] is False and observation["guest_entry_exercised"]
            assert observation["actor_user_id"] == observation["session_id"] == "" and observation["pending_requests"] == 0
        if success:
            saved = json.loads(cache.read_text(encoding="utf-8"))
            assert saved["language_code"] == "zh-CN" and len(saved["packs"]) == 2
            assert (ui / "language-suggestion-cached-restart.png").is_file()
        else:
            assert (cache.read_bytes() if cache.exists() else None) == before
        if case in {"public-suggestion-directory-closed", "public-suggestion-pack-closed", "public-suggestion-legacy"}:
            assert len(witness["injected"]) == 1
        if case == "public-suggestion-pack-closed":
            assert witness["operations"].count("pack") == 1, "Closed suggestion continued its base-language download"
    durable = folder / "owned-suggestion"
    options = {"db_file": str(durable / "state.sqlite3")} if storage == "sqlite" else {"state_file": str(durable / "state.json")}
    restored = create_app(seed_defaults=False, **options)
    assert not restored.state.users and not restored.state.sessions
    assert hashlib.sha256(source.read_bytes()).hexdigest() == source_hash
    proof = {"passed": True, "case": case, "storage": storage, "theme": theme,
             "report": report, "witness": witness, "publication_sha256": source_hash,
             "durable_zero_accounts_sessions_reloaded": True, "configured_hint_only": True,
             "boundary": "Actual primary guest Main/Core/Python; healthy actual no-seed CLI and real replacement. "
             "Named frontend/response controls preserve original deadlines. Owned translations only; no full language/stage acceptance."}
    (folder / "verification.json").write_text(json.dumps(proof, indent=2), encoding="utf-8")
    return proof


class RestartChild:
    """Only observe/stop this fixture's recorded replacement executable and scope."""

    def __init__(self, pid: int, binary: Path, folder: Path, started: float):
        self.pid = pid
        self.binary = binary.resolve()
        self.folder = folder.resolve()
        self.handle = None
        self.kernel = None
        if sys.platform == "win32":
            kernel = ctypes.WinDLL("kernel32", use_last_error=True)
            kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
            kernel.OpenProcess.restype = wintypes.HANDLE
            kernel.QueryFullProcessImageNameW.argtypes = [
                wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD),
            ]
            kernel.QueryFullProcessImageNameW.restype = wintypes.BOOL
            kernel.GetProcessTimes.argtypes = [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4
            kernel.GetProcessTimes.restype = wintypes.BOOL
            kernel.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
            kernel.GetExitCodeProcess.restype = wintypes.BOOL
            kernel.TerminateProcess.argtypes = [wintypes.HANDLE, wintypes.UINT]
            kernel.TerminateProcess.restype = wintypes.BOOL
            kernel.CloseHandle.argtypes = [wintypes.HANDLE]
            kernel.CloseHandle.restype = wintypes.BOOL
            handle = kernel.OpenProcess(0x1000 | 0x100000 | 1, False, pid)
            if handle:
                name = ctypes.create_unicode_buffer(32768)
                size = wintypes.DWORD(len(name))
                times = [wintypes.FILETIME() for _ in range(4)]
                try:
                    assert kernel.QueryFullProcessImageNameW(handle, 0, name, ctypes.byref(size))
                    assert Path(name.value).resolve() == self.binary, "Replacement image differs"
                    assert kernel.GetProcessTimes(handle, *[ctypes.byref(item) for item in times])
                    stamp = (times[0].dwHighDateTime << 32) | times[0].dwLowDateTime
                    assert stamp / 10_000_000 - 11_644_473_600 >= started - 2
                except BaseException:
                    kernel.CloseHandle(handle)
                    raise
                self.handle = handle
            self.kernel = kernel
        elif self.alive():
            self._verify_posix_scope()

    def _verify_posix_scope(self) -> None:
        result = subprocess.run(
            ["ps", "-ww", "-p", str(self.pid), "-o", "args="], capture_output=True, text=True, check=True,
        )
        assert str(self.binary) in result.stdout and str(self.folder) in result.stdout
        assert "--ui-language-packs-smoke" in result.stdout, "Replacement scope differs"

    def alive(self) -> bool:
        if self.kernel is not None:
            if not self.handle:
                return False
            code = wintypes.DWORD()
            assert self.kernel.GetExitCodeProcess(self.handle, ctypes.byref(code))
            return code.value == 259
        try:
            os.kill(self.pid, 0)
            return True
        except ProcessLookupError:
            return False

    def exit_code(self) -> int | None:
        if self.kernel is not None and self.handle:
            code = wintypes.DWORD()
            assert self.kernel.GetExitCodeProcess(self.handle, ctypes.byref(code))
            return code.value
        return None

    def close(self) -> None:
        try:
            if self.alive():
                if self.kernel is not None:
                    assert self.kernel.TerminateProcess(self.handle, 1)
                else:
                    self._verify_posix_scope()
                    os.kill(self.pid, signal.SIGKILL)
        finally:
            if self.handle:
                self.kernel.CloseHandle(self.handle)
                self.handle = None


@contextmanager
def public_service(folder: Path, ui: Path, storage: str, case: str, source: Path, witness: dict,
                   tls_files: tuple[Path, Path] | None = None):
    root = folder / "owned-public"
    root.mkdir()
    options = ({"db_file": str(root / "state.sqlite3")} if storage == "sqlite"
               else {"state_file": str(root / "state.json")})
    codes = () if case == "public-default-closed" else ("en", "zh-CN")
    app = create_app(language_packs=read_language_packs(source), public_language_codes=codes,
                     seed_defaults=False, **options)
    app.state.save_runtime_state()
    if case in {"public-success", "public-default-closed", "public-legacy"} or case in DEFAULT_RETURN_CASES:
        evidence = folder / "main-evidence"
        evidence.mkdir()
        original = language.entrypoint.cli_command

        def command(path: Path, backend: str, port: int = 0) -> list[str]:
            result = original(path, backend, port) + ["--language-packs-file", str(source)]
            if tls_files:
                result += ["--tls-cert-file", str(tls_files[0]), "--tls-key-file", str(tls_files[1])]
            for code in codes:
                result += ["--public-language-code", code]
            return result

        with patch.object(language.entrypoint, "cli_command", command), language.entrypoint.cli_server(
            root, evidence, case, storage, None, no_seed=True,
        ) as (child, address):
            witness["service_kind"] = "actual-no-seed-main-cli"
            witness["service_pid"] = child.pid
            witness["verified_tls"] = bool(tls_files)
            yield address
        assert child.poll() is not None
        return

    original = app.dispatch
    release = threading.Event()
    witness["service_kind"] = "production-no-seed-factory-with-owned-held-response"

    def dispatch(message, **arguments):
        response = original(message, **arguments)
        kind = message.get("type")
        operation = ("public-directory" if kind == T.PUBLIC_LANGUAGES_GET_REQUEST else
                     "public-pack" if kind == T.PUBLIC_LANGUAGE_PACK_GET_REQUEST else "")
        if not operation:
            return response
        assert message.get("session_id") == message.get("actor_user_id") == ""
        assert not app.state.users and not app.state.sessions
        assert response["type"] == ("public_languages" if operation == "public-directory"
                                     else "public_language_pack")
        witness["operations"].append(operation)
        if witness["injected"]:
            return response
        if (case == "public-directory-closed" and operation == "public-directory"
                or case in {"public-closed", "public-stale", "public-config-changed"}
                and operation == "public-pack"):
            name = "language-directory" if operation == "public-directory" else "language-pack"
            witness["injected"].append(operation)
            (ui / (name + "-held")).write_text("held", encoding="utf-8")
            deadline = time.monotonic() + 35
            while not release.is_set() and not (ui / (name + "-release")).exists():
                assert time.monotonic() < deadline, "Owned public language gate timed out"
                release.wait(.005)
        return response

    with patch.object(app, "dispatch", dispatch), local_server(app) as address:
        try:
            yield address
        finally:
            release.set()


@contextmanager
def service(folder: Path, ui: Path, storage: str, case: str, source: Path, witness: dict,
            tls_files: tuple[Path, Path] | None = None):
    if tls_files and case not in {"public-success", "public-default-closed", "public-legacy"}:
        raise ValueError("Owned TLS native runs require the actual no-seed main CLI public workflow")
    if case in PUBLIC_CASES:
        with public_service(folder, ui, storage, case, source, witness, tls_files) as address:
            yield address
        return
    if case in {"success", "english", "empty", "plurals"}:
        root = folder / "owned-main"
        root.mkdir()
        evidence = folder / "main-evidence"
        evidence.mkdir()
        with language.language_cli(root, evidence, case, storage, source, by_env=False) as (child, address):
            witness["service_kind"] = "actual-main-cli"
            witness["service_pid"] = child.pid
            yield address
        assert child.poll() is not None
        return
    options = ({"db_file": str(folder / "owned.sqlite3")} if storage == "sqlite" else
               {"state_file": str(folder / "owned-state.json")})
    app = create_app(language_packs=read_language_packs(source), **options)
    if case == "tags":
        # Explicit owned account entitlement fixture; production permissions still gate the actual UI.
        app.state.account_features.setdefault("u_alice", {})["premium"] = True
    original = app.dispatch
    ui_session = ""
    release = threading.Event()
    witness["service_kind"] = ("production-factory-with-operation-witness" if case in {
        "update", "update-base", "update-full", "update-current", "update-future", "tags",
    } else "production-factory-with-explicit-response-fixture")
    if case == "tags":
        witness["account_fixture"] = "Owned Alice Premium entitlement; no response or production ACL bypass"

    def held(name: str) -> None:
        (ui / (name + "-held")).write_text("held", encoding="utf-8")
        deadline = time.monotonic() + 35
        while not release.is_set() and not (ui / (name + "-release")).exists():
            assert time.monotonic() < deadline, "Owned language response gate timed out"
            release.wait(.005)

    def dispatch(message, **arguments):
        nonlocal ui_session
        response = original(message, **arguments)
        kind = message.get("type")
        if kind == "login_request" and message.get("payload", {}).get("device_id") == "language-packs-desktop":
            assert response["type"] == "login_response"
            ui_session = response["payload"]["session_id"]
        if not ui_session or message.get("session_id") != ui_session:
            return response
        operation = ("directory" if kind == T.LANGUAGES_GET_REQUEST else
                     "pack" if kind == T.LANGUAGE_PACK_GET_REQUEST else
                     "difference" if kind == T.LANGUAGE_PACK_DIFFERENCE_REQUEST else "")
        if not operation:
            return response
        witness["operations"].append(operation)
        expected = {"directory": "languages", "pack": "language_pack",
                    "difference": "language_pack_difference"}[operation]
        assert response["type"] == expected, "Production language request failed before fixture"
        if witness["injected"]:
            return response
        if case == "update-failure" and operation == "difference":
            response = deepcopy(response)
            response["payload"]["from_version"] = 1
            witness["injected"].append("difference-wrong-baseline")
            return response
        if (case == "directory-failure" and operation == "directory"
                or case == "pack-failure" and operation == "pack"):
            witness["injected"].append(operation)
            response = deepcopy(response)
            response["type"] = "error"
            response["payload"] = {"code": "unknown", "message": "Owned language read failure"}
        elif case == "inconsistent" and operation == "pack":
            witness["injected"].append(operation)
            response = deepcopy(response)
            response["payload"]["language"]["version"] += 1
        elif case in {"closed", "covered", "stale"} and operation == "pack":
            witness["injected"].append(operation)
            held("language-pack")
        elif case == "directory-closed" and operation == "directory":
            witness["injected"].append(operation)
            held("language-directory")
        return response

    with patch.object(app, "dispatch", dispatch), local_server(app) as address:
        try:
            yield address
        finally:
            release.set()


def read_restart_request(path: Path, observations: dict[str, int]) -> dict | None:
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except PermissionError as error:
        if (sys.platform != "win32" or (error.errno != errno.EACCES
                and getattr(error, "winerror", None) not in {5, 32, 33})):
            raise
        observations["windows_permission_denials"] += 1
        return None


def verify_restart_file_observation(evidence: Path) -> None:
    path = evidence / "restart-reader-controls-input.json"
    value = {"parent_pid": 7, "child_pid": 9}
    data = json.dumps(value)
    path.write_text(data, encoding="utf-8")
    observations = {"windows_permission_denials": 0}
    real_lock = sys.platform == "win32"
    if real_lock:
        kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD,
                                      ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
        kernel.CreateFileW.restype = wintypes.HANDLE
        kernel.CloseHandle.argtypes = [wintypes.HANDLE]
        kernel.CloseHandle.restype = wintypes.BOOL
        handle = kernel.CreateFileW(str(path), 0x80000000, 0, None, 3, 0x80, None)
        assert handle not in (None, ctypes.c_void_p(-1).value), "Owned file-lock fixture did not open"
        try:
            assert read_restart_request(path, observations) is None
        finally:
            assert kernel.CloseHandle(handle)
    else:
        with patch.object(sys, "platform", "win32"), patch.object(
                Path, "read_text", side_effect=PermissionError(errno.EACCES, "Owned sharing fixture")):
            assert read_restart_request(path, observations) is None
    assert observations["windows_permission_denials"] == 1
    assert read_restart_request(path, observations) == value
    for platform, error in (("linux", PermissionError(errno.EACCES, "Owned unexpected permission")),
                            (sys.platform, OSError(errno.EIO, "Owned unexpected IO"))):
        with patch.object(sys, "platform", platform), patch.object(Path, "read_text", side_effect=error):
            try:
                read_restart_request(path, observations)
            except type(error):
                pass
            else:
                raise AssertionError("Unexpected IO/POSIX permission was ignored")
    path.write_text("{", encoding="utf-8")
    try:
        read_restart_request(path, observations)
    except json.JSONDecodeError:
        pass
    else:
        raise AssertionError("Malformed restart JSON was ignored")
    path.write_text(data, encoding="utf-8")
    assert path.read_text(encoding="utf-8") == data and observations["windows_permission_denials"] == 1
    (evidence / "restart-reader-controls.json").write_text(json.dumps({
        "passed": True, "real_owned_windows_lock": real_lock,
        "synthetic_windows_lock_on_other_platform": not real_lock,
        "controls": ["owned read denial", "read after release", "unexpected POSIX permission", "unexpected IO", "malformed JSON"],
        "parent_timeout_unchanged": 90, "replacement_timeout_unchanged": 90,
        "boundary": "Owned file observation fixture, not actual native/service acceptance; original deadlines and process identity checks retained.",
    }, indent=2) + "\n", encoding="utf-8")
    print("[ok ] owned restart-file lock/release and unexpected IO/POSIX/JSON controls", flush=True)


def run_native(binary: Path, ui: Path, address: tuple[str, int], environment: dict, *,
               public_access: bool = False, tls: bool = False) -> dict:
    command = [str(binary), "--ui-language-packs-smoke", "--host", address[0],
               "--port", str(address[1])]
    if tls:
        command += ["--tls", "--tls-server-name", "localhost"]
    if not public_access:
        command += ["--user", "alice", "--password", "alice_pw", "--device", "language-packs-desktop",
                    "--conversation", "conv_alice_bob"]
    command += ["--cache-file", "", "--smoke-save-dir", str(ui)]
    replacement = None
    started = time.time()
    request = ui / "language-restart-request.json"
    observations = {"windows_permission_denials": 0}
    log = ui / "native-parent.log"
    with log.open("wb") as stream:
        child = subprocess.Popen(command, cwd=ROOT, env=environment, stdout=stream, stderr=subprocess.STDOUT)
        deadline = time.monotonic() + 90
        try:
            while True:
                if request.exists() and replacement is None:
                    intent = read_restart_request(request, observations)
                    if intent is not None:
                        assert intent["parent_pid"] == child.pid and intent["child_pid"] != child.pid
                        replacement = RestartChild(int(intent["child_pid"]), binary, ui, started)
                if child.poll() is not None:
                    break
                assert time.monotonic() < deadline, "Owned native language parent exceeded 90 seconds"
                time.sleep(.02)
            if request.exists() and replacement is None:
                intent = read_restart_request(request, observations)
                while intent is None:
                    assert time.monotonic() < deadline, "Owned native restart information exceeded original parent deadline"
                    time.sleep(.02)
                    intent = read_restart_request(request, observations)
                assert intent["parent_pid"] == child.pid and intent["child_pid"] != child.pid
                replacement = RestartChild(int(intent["child_pid"]), binary, ui, started)
            assert child.returncode == 0, "Actual language parent failed; see native-parent.log"
            parent = json.loads((ui / "language-parent-result.json").read_text(encoding="utf-8"))
            assert parent["passed"] and parent["pid"] == child.pid and parent["pending_requests"] == 0
            report = {"parent": parent, "parent_exit": child.returncode, "restart": None,
                      "restart_file_observations": observations}
            if public_access:
                assert not any(flag in command for flag in ("--user", "--password", "--device", "--conversation"))
                report["public_command"] = command
                report["credentials_omitted"] = True
            if replacement is not None:
                completed = ui / "language-restart-result.json"
                deadline = time.monotonic() + 90
                while not completed.exists() or replacement.alive():
                    failed = ui / "language-failed.json"
                    assert not failed.exists(), "Actual replacement failed; see language-failed.json"
                    assert time.monotonic() < deadline, "Owned native language replacement exceeded 90 seconds"
                    if not replacement.alive() and not completed.exists():
                        raise AssertionError("Replacement exited without a successful UI/cache observation")
                    time.sleep(.02)
                restarted = json.loads(completed.read_text(encoding="utf-8"))
                phase = json.loads((ui / "language-restart-phase.json").read_text(encoding="utf-8"))
                assert restarted["passed"] and restarted["pid"] == replacement.pid
                assert restarted["parent_pid"] == child.pid and restarted["nonce"] == phase["nonce"]
                assert restarted["language_code"] == parent["language_code"]
                assert restarted["cache_sha256"] == parent["cache_sha256"]
                assert restarted["pending_requests"] == 0
                exit_code = replacement.exit_code()
                if sys.platform == "win32":
                    assert exit_code == 0, "Actual replacement returned a failing Windows process status"
                report["restart"] = {"observation": restarted, "exit_code": exit_code,
                                     "process_gone": True}
            return report
        finally:
            if child.poll() is None:
                _stop_validator(child)
                child.wait(timeout=15)
            if replacement is not None:
                replacement.close()


def verify_default_return_case(binary: Path, evidence: Path, storage: str, case: str,
                               theme: str, environment: dict, expected_qt: str,
                               tls_files: tuple[Path, Path] | None = None) -> dict:
    folder = evidence / (storage + "-" + case + "-" + theme)
    ui = folder / "ui"
    ui.mkdir(parents=True)
    preferences = ui / "Telegram-like"
    preferences.mkdir()
    (preferences / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n",
        encoding="utf-8",
    )
    (ui / "language-case").write_text(case, encoding="utf-8")
    value = publication()
    value["packs"][1]["strings"]["lng_switch_to_this"] = "Owned translated switch caption"
    source = folder / "owned-publication.json"
    source.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    source_hash = hashlib.sha256(source.read_bytes()).hexdigest()
    chinese = {"action": "开始聊天", "description": "连接到你选择的消息服务器。\n你的账号和聊天记录保存在所选后端。"}
    english = {"action": "Start Messaging", "description": "Connect to your messaging server.\nYour account and chats stay with the selected backend."}
    (ui / "language-intro-expected.json").write_text(
        json.dumps({"initial": chinese, "restart": english}, ensure_ascii=False), encoding="utf-8",
    )
    witness = {"operations": [], "injected": []}
    with public_service(folder, ui, storage, case, source, witness, tls_files) as address:
        with Peer(address) as guest:
            if tls_files:
                guest.stream.close()
                context = ssl.create_default_context(cafile=str(tls_files[0]))
                guest.socket = context.wrap_socket(guest.socket, server_hostname="localhost")
                guest.stream = guest.socket.makefile("rwb")
            expected = LanguagePacksService(read_language_packs(source)).public_subset(("en", "zh-CN"))
            language.public_resources(guest, expected)
            packs = []
            for item in expected.languages()["languages"]:
                response = guest.request(T.PUBLIC_LANGUAGE_PACK_GET_REQUEST, {"language_code": item["language_code"]})
                assert response["type"] == "public_language_pack" and response["payload"] == expected.get(item["language_code"])
                assert response["actor_user_id"] == response["session_id"] == ""
                packs.append({**response["payload"]["language"], "strings": response["payload"]["strings"]})
        identity = ["project", address[0], address[1], bool(tls_files), False,
                    str(tls_files[0]) if tls_files else ""]
        publisher = hashlib.sha256(json.dumps(identity, separators=(",", ":")).encode()).hexdigest()
        cached = {"version": 1, "publisher": publisher, "language_code": "zh-CN", "packs": packs}
        cache = ui / "language-resources.json"
        cache.write_text(json.dumps(cached, ensure_ascii=False), encoding="utf-8")
        before = cache.read_bytes()
        report = run_native(binary, ui, address, environment, public_access=True, tls=bool(tls_files))
        success = case == "public-default-return"
        assert (report["restart"] is not None) == success
        for observation in (report["parent"], *([report["restart"]["observation"]] if success else [])):
            assert observation["compiled_qt"] == observation["runtime_qt"] == expected_qt
            assert observation["scenario"] == case and observation["authenticated"] is False
            assert observation["guest_entry_exercised"] and observation["actor_user_id"] == observation["session_id"] == ""
            assert observation["pending_requests"] == 0
            assert observation["language_code"] == ("en" if success else "zh-CN")
        if success:
            saved = json.loads(cache.read_text(encoding="utf-8"))
            assert saved["language_code"] == "en" and saved["publisher"] == "" and saved["packs"] == []
            assert (ui / "language-default-cached-restart.png").is_file()
        else:
            assert cache.read_bytes() == before
        phases = ("initial", "restart") if success else ("initial",)
        for phase in phases:
            intro = json.loads((ui / ("language-intro-" + phase + ".json")).read_text(encoding="utf-8"))
            assert intro["passed"] and intro["phase"] == phase
            wanted = chinese if phase == "initial" else english
            assert intro["description"] == wanted["description"] and intro["action"] == wanted["action"]
        assert (ui / "language-default-return.png").is_file()
        glyphs = json.loads((ui / "language-glyphs-default-return.json").read_text(encoding="utf-8"))
        assert glyphs["renderable"] and glyphs["missing_count"] == 0 and glyphs["glyph_count"] > 0
    durable = folder / "owned-public"
    options = ({"db_file": str(durable / "state.sqlite3")} if storage == "sqlite" else {"state_file": str(durable / "state.json")})
    restored = create_app(seed_defaults=False, **options)
    assert not restored.state.users and not restored.state.sessions
    assert hashlib.sha256(source.read_bytes()).hexdigest() == source_hash
    proof = {"passed": True, "storage": storage, "case": case, "theme": theme,
        "report": report, "witness": witness, "publication_sha256": source_hash,
        "prior_cache_from_real_public_tcp": True, "durable_zero_accounts_sessions_reloaded": True,
        "frontend_fault_control": None if success else case,
        "boundary": "Actual guest UI, Qt-free model, verified public CLI resources and durable local cache. Healthy real replacement; named frontend failure controls. No guessed suggestion, shipped translation, external provider or full stage acceptance."}
    (folder / "verification.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
    return proof


def verify_case(binary: Path, evidence: Path, storage: str, case: str,
                theme: str, environment: dict, expected_qt: str,
                tls_files: tuple[Path, Path] | None = None) -> dict:
    if case in SUGGESTION_CASES:
        return verify_suggestion_case(binary, evidence, storage, case, theme,
                                      environment, expected_qt, tls_files)
    if case in DEFAULT_RETURN_CASES:
        return verify_default_return_case(binary, evidence, storage, case, theme,
                                          environment, expected_qt, tls_files)
    public_access = case in PUBLIC_CASES
    folder = evidence / (storage + "-" + case + "-" + theme)
    ui = folder / "ui"
    ui.mkdir(parents=True)
    preferences = ui / "Telegram-like"
    preferences.mkdir()
    (preferences / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n",
        encoding="utf-8",
    )
    (ui / "language-case").write_text(case, encoding="utf-8")
    value = publication()
    if case in CHAT_SETTINGS_CASES:
        english = {key: captions[0] for key, captions in CHAT_SETTINGS_CAPTIONS.items()}
        translated = {key: captions[1] for key, captions in CHAT_SETTINGS_CAPTIONS.items()}
        for pack in value["packs"]:
            for key in CHAT_SETTINGS_CAPTIONS:
                pack["strings"].pop(key, None)
        expected_chat = english if case == "chat-settings-fallback" else translated.copy()
        if case != "chat-settings-fallback":
            target = value["packs"][0 if case == "chat-settings-base" else 1]["strings"]
            target.update(translated)
            if case == "chat-settings-empty":
                for key in ("lng_settings_themes", "lng_settings_send_enter"):
                    target[key] = ""
                    expected_chat[key] = ""
        (ui / "language-chat-settings-expected.json").write_text(
            json.dumps(expected_chat, ensure_ascii=False, indent=2), encoding="utf-8",
        )

    if case in NOTIFICATION_CASES:
        english = {key: captions[0] for key, captions in NOTIFICATION_CAPTIONS.items()}
        translated = {key: captions[1] for key, captions in NOTIFICATION_CAPTIONS.items()}
        for pack in value["packs"]:
            for key in NOTIFICATION_CAPTIONS:
                pack["strings"].pop(key, None)
        expected_notifications = english if case == "notifications-fallback" else translated.copy()
        if case != "notifications-fallback":
            target = value["packs"][0 if case == "notifications-base" else 1]["strings"]
            target.update(translated)
            if case == "notifications-empty":
                for key in ("lng_settings_notify_global", "lng_settings_desktop_notify"):
                    target[key] = ""
                    expected_notifications[key] = ""
        (ui / "language-notifications-expected.json").write_text(
            json.dumps(expected_notifications, ensure_ascii=False, indent=2), encoding="utf-8",
        )

    if case in MEDIA_CASES:
        english = {key: captions[0] for key, captions in MEDIA_CAPTIONS.items()}
        translated = {key: captions[1] for key, captions in MEDIA_CAPTIONS.items()}
        for pack in value["packs"]:
            for key in MEDIA_CAPTIONS:
                pack["strings"].pop(key, None)
        expected_media = english if case == "media-fallback" else translated.copy()
        if case != "media-fallback":
            target = value["packs"][0 if case == "media-base" else 1]["strings"]
            target.update(translated)
            if case == "media-empty":
                for key in ("lng_settings_call_section_output", "lng_settings_devices_calls_same"):
                    target[key] = ""
                    expected_media[key] = ""
        (ui / "language-media-expected.json").write_text(
            json.dumps(expected_media, ensure_ascii=False, indent=2), encoding="utf-8",
        )
    if case == "public-legacy":
        for pack in value["packs"]:
            pack["strings"].pop("lng_languages", None)
            pack["strings"].pop("lng_participant_filter", None)
            pack["strings"].pop("lng_start_msgs", None)
            pack["strings"].pop("lng_intro_backend_about", None)
    intro_english = {
        "action": "Start Messaging",
        "description": "Connect to your messaging server.\n"
                       "Your account and chats stay with the selected backend.",
    }
    intro_expected = {
        "initial": intro_english,
        "restart": intro_english if case == "public-legacy" else {
            "action": "开始聊天",
            "description": "连接到你选择的消息服务器。\n你的账号和聊天记录保存在所选后端。",
        },
    }
    if public_access:
        (ui / "language-intro-expected.json").write_text(
            json.dumps(intro_expected, ensure_ascii=False), encoding="utf-8",
        )
    if case == "plurals":
        # Owned catalogue deliberately separates displayed language from the descriptor's rules.
        selected = value["packs"][1]
        selected["plural_code"] = "ru"
        selected["strings"].update({
            "lng_chat_status_members#one": "{count} 位成员（单数）",
            "lng_chat_status_members#few": "{count} 位成员",
            "lng_chat_status_members#many": "成员总计 {count}",
            "lng_chat_status_members#other": "其他成员 {count}",
            "lng_chat_status_subscribers#one": "{count} 位订阅者",
            "lng_chat_status_subscribers#few": "订阅者少数 {count}",
            "lng_chat_status_subscribers#other": "其他订阅者 {count}",
        })
    if case == "tags":
        strings = value["packs"][1]["strings"]
        value["packs"][0]["strings"].update({
            "lng_fixture_tag_bad": "Base {name}",
            "lng_fixture_tag_repeat": "Bad {unexpected}",
            "lng_fixture_tag_base_empty": "",
            "lng_fixture_tag_selected_empty": "Base {name}",
        })
        strings.update({
            "lng_hours_next_day": "次日 {time}",
            "lng_mediaview_date_time": "时间:{time} 日期:{date}",
            "lng_month_day": "{day}/{month}",
            "lng_month_day_year": "{day}/{month}/{year}",
            "lng_fixture_tag_bad": "Bad {unexpected}",
            "lng_fixture_tag_repeat": "{name}{name}",
            "lng_fixture_tag_omit": "Fixed",
            "lng_fixture_tag_data": "{name} / Value",
            "lng_fixture_tag_base_empty": "Bad {unexpected}",
            "lng_fixture_tag_selected_empty": "",
        })
        strings.update({"lng_month" + str(month) + "_small": "Invalid {time}" for month in range(1, 13)})
    if case == "empty":
        value["packs"] = []
    source = folder / "owned-publication.json"
    source.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    source_hash = hashlib.sha256(source.read_bytes()).hexdigest()
    witness = {"operations": [], "injected": []}
    try:
        with service(folder, ui, storage, case, source, witness, tls_files) as address:
            plural_peers = []
            if case == "plurals":
                with Peer(address) as owner:
                    owner.login("alice")
                    for kind, participants, title, expected in (
                        ("group", ["u_bob"], "Owned plural group", "2 位成员"),
                        ("channel", [], "Owned plural channel", "1 位订阅者"),
                    ):
                        created = owner.request(T.CONVERSATION_CREATE, {
                            "peer_kind": kind, "participant_user_ids": participants, "title": title,
                        })
                        assert created["type"] == "conversation_updated"
                        peer = created["payload"]
                        assert peer["peer_kind"] == kind and peer["title"] == title
                        assert set(peer["participant_user_ids"]) == {owner.actor, *participants}
                        plural_peers.append({
                            "conversation_id": peer["conversation_id"], "peer_kind": kind,
                            "participant_user_ids": peer["participant_user_ids"],
                            "title": title, "expected": expected,
                        })
                (ui / "language-plural-peers.json").write_text(
                    json.dumps(plural_peers, ensure_ascii=False), encoding="utf-8",
                )
            if case == "english" or case.startswith("update"):
                identity = ["project", address[0], address[1], False, False, ""]
                publisher = hashlib.sha256(json.dumps(identity, separators=(",", ":")).encode()).hexdigest()
                saved = [{key: deepcopy(item[key]) for key in item if key != "history"}
                         for item in value["packs"]]
                if case in {"update", "update-full", "update-failure"}:
                    saved[1] = deepcopy(value["packs"][1]["history"][0])
                elif case == "update-base":
                    saved[0] = deepcopy(value["packs"][0]["history"][0])
                elif case == "update-future":
                    saved[1]["version"] += 1
                if case == "update-full":
                    saved[1]["version"] = 1
                cached = {"version": 1, "publisher": publisher, "language_code": "zh-CN",
                          "packs": saved}
                (ui / "language-resources.json").write_text(
                    json.dumps(cached, ensure_ascii=False), encoding="utf-8",
                )
            report = run_native(binary, ui, address, environment, public_access=public_access,
                                tls=bool(tls_files))
            for observation in (report["parent"],
                                *([report["restart"]["observation"]] if report["restart"] else [])):
                assert observation["compiled_qt"] == observation["runtime_qt"] == expected_qt
                assert observation["scenario"] == case
                if public_access:
                    assert observation["authenticated"] is False and observation["guest_entry_exercised"]
                    assert observation["actor_user_id"] == observation["session_id"] == ""
            if public_access:
                assert (ui / "language-guest-entry.png").is_file(), "Actual visible guest entry capture missing"
                phases = ("initial", "restart") if report["restart"] else ("initial",)
                for phase in phases:
                    intro = json.loads((ui / f"language-intro-{phase}.json").read_text(encoding="utf-8"))
                    assert intro["passed"] and intro["phase"] == phase
                    assert intro["description_key"] == "lng_intro_backend_about"
                    assert intro["action_key"] == "lng_start_msgs"
                    assert intro["description"] == intro_expected[phase]["description"]
                    assert intro["action"] == intro_expected[phase]["action"]
                    assert (ui / f"language-intro-{phase}.png").is_file()
                    for kind in ("description", "action"):
                        glyphs = json.loads((ui / f"language-intro-glyphs-{phase}-{kind}.json")
                                           .read_text(encoding="utf-8"))
                        assert glyphs["renderable"] and glyphs["glyph_count"] > 0
                        assert glyphs["missing_count"] == 0 and glyphs["families"]
            if case in {
                "success", "english", "update", "update-base", "update-full", "tags", "plurals",
                "public-success", "public-legacy",
                *MEDIA_CASES, *NOTIFICATION_CASES, *CHAT_SETTINGS_CASES,
            }:
                assert report["restart"] is not None, "Actual replacement observation missing"
                expected = "en" if case == "english" else "zh-CN"
                assert report["parent"]["language_code"] == expected
                assert (ui / "language-cached-restart.png").is_file()
                binding = json.loads((ui / "language-caption-binding.json").read_text(encoding="utf-8"))
                legacy = case == "public-legacy"
                expected_title = "Language" if expected == "en" else "语言" if legacy else "可用语言"
                expected_search = "Search" if expected == "en" or legacy else "搜索语言"
                assert binding["title_key"] == "lng_languages" and binding["title"] == expected_title
                assert binding["search_key"] == "lng_participant_filter" and binding["search"] == expected_search
                assert binding["accessible_name"] == expected_search and binding["legacy_catalogue"] == legacy
                search_glyphs = json.loads((ui / "language-control-glyphs-search.json").read_text(encoding="utf-8"))
                assert search_glyphs["renderable"] and search_glyphs["missing_count"] == 0
                assert search_glyphs["glyph_count"] > 0 and search_glyphs["text"] == expected_search
                witness["caption_binding"] = binding
                if not public_access:
                    assert (ui / "language-settings-restart.png").is_file()
                if case == "tags":
                    tags = json.loads((ui / "language-tags-witness.json").read_text(encoding="utf-8"))
                    assert tags["passed"] and tags["service_available"]
                    assert (ui / "language-business-date-tags.png").is_file()
                if case in CHAT_SETTINGS_CASES:
                    chat = json.loads(
                        (ui / "language-chat-settings-witness.json").read_text(encoding="utf-8"))
                    expected_chat = json.loads(
                        (ui / "language-chat-settings-expected.json").read_text(encoding="utf-8"))
                    assert chat["passed"] and chat["source_key_count"] == 13
                    assert chat["preference_identity_preserved"] and chat["cache_unchanged"]
                    assert chat["gallery_still_disabled"] and chat["owned_background_tile_disabled"]
                    assert {row["key"] for row in chat["captions"]} == set(expected_chat)
                    for row in chat["captions"]:
                        assert row["text"] == expected_chat[row["key"]]
                        assert row["explicit_empty"] == (row["text"] == "") and row["glyphs_renderable"]
                    assert (ui / "language-chat-settings-top.png").is_file()
                    assert (ui / "language-chat-settings-messages.png").is_file()
                if case in NOTIFICATION_CASES:
                    notifications = json.loads(
                        (ui / "language-notifications-witness.json").read_text(encoding="utf-8"))
                    expected_notifications = json.loads(
                        (ui / "language-notifications-expected.json").read_text(encoding="utf-8"))
                    assert notifications["passed"] and notifications["real_service_folder"]
                    assert notifications["preference_identity_preserved"] and notifications["cache_unchanged"]
                    assert not notifications["system_volume_changed"]
                    assert notifications["preview_capability_still_disabled"]
                    if not notifications["volume_supported"]:
                        expected_notifications.pop("lng_settings_master_volume_notifications")
                    assert notifications["source_key_count"] == len(expected_notifications)
                    assert {row["key"] for row in notifications["captions"]} == set(expected_notifications)
                    for row in notifications["captions"]:
                        assert row["text"] == expected_notifications[row["key"]]
                        assert row["explicit_empty"] == (row["text"] == "") and row["glyphs_renderable"]
                    assert (ui / "language-notifications-settings.png").is_file()
                    witness["notification_source_bindings"] = notifications
                if case in MEDIA_CASES:
                    media = json.loads(
                        (ui / "language-media-witness.json").read_text(encoding="utf-8"))
                    expected_media = json.loads(
                        (ui / "language-media-expected.json").read_text(encoding="utf-8"))
                    assert media["passed"] and media["source_key_count"] == 14
                    assert media["explicit_hardware_fixture"] and not media["hardware_acceptance"]
                    assert media["cache_unchanged"] and media["reopened_selection"]
                    assert media["device_id"] == "preview-headphones"
                    assert media["device_name"] == "USB & DAC"
                    assert {row["key"] for row in media["captions"]} == set(expected_media)
                    for row in media["captions"]:
                        assert row["text"] == expected_media[row["key"]]
                        assert row["explicit_empty"] == (row["text"] == "") and row["glyphs_renderable"]
                    for capture in ("settings", "device-picker", "device-unavailable",
                                    "device-reconnected", "call-overrides"):
                        assert (ui / ("language-media-" + capture + ".png")).is_file()
                    witness["media_source_bindings"] = media
            else:
                assert report["restart"] is None, "Failed or cancelled choice launched a replacement"
                assert report["parent"]["language_code"] == ("zh-CN" if case.startswith("update") else "en")
            if public_access:
                codes = () if case == "public-default-closed" else ("en", "zh-CN")
                expected = LanguagePacksService(read_language_packs(source)).public_subset(codes)
                with Peer(address) as guest:
                    if tls_files:
                        guest.stream.close()
                        context = ssl.create_default_context(cafile=str(tls_files[0]))
                        guest.socket = context.wrap_socket(guest.socket, server_hostname="localhost")
                        guest.stream = guest.socket.makefile("rwb")
                    language.public_resources(guest, expected)
            else:
                with Peer(address) as owner:
                    owner.login("alice")
                    actual = language.directory(owner)
                    assert actual["languages"] == [
                        {key: item[key] for key in ("language_code", "base_language_code", "plural_code",
                                                   "name", "native_name", "version")}
                        for item in value["packs"]
                    ], "Native choice changed the publication source"
                    if case == "plurals":
                        plural_ui = json.loads((ui / "language-plural-witness.json").read_text(encoding="utf-8"))
                        assert plural_ui["passed"] and plural_ui["plural_code"] == "ru"
                        assert plural_ui["language_code"] == "zh-CN" and len(plural_ui["rows"]) == 2
                        for peer, rendered in zip(plural_peers, plural_ui["rows"], strict=True):
                            actual_peer = snapshot(owner, peer["conversation_id"])
                            assert actual_peer["peer_kind"] == peer["peer_kind"]
                            assert set(actual_peer["participant_user_ids"]) == set(peer["participant_user_ids"])
                            assert rendered["conversation_id"] == peer["conversation_id"]
                            assert rendered["text"] == peer["expected"] and rendered["glyphs_renderable"]
                            assert rendered["count"] == len(actual_peer["participant_user_ids"])
                            assert (ui / rendered["capture"]).is_file()
                        witness["plural_peers"] = plural_peers
        if public_access:
            durable = folder / "owned-public"
            options = ({"db_file": str(durable / "state.sqlite3")} if storage == "sqlite"
                       else {"state_file": str(durable / "state.json")})
            restored = create_app(seed_defaults=False, **options)
            assert not restored.state.users and not restored.state.sessions
            witness["durable_zero_accounts_sessions_reloaded"] = True
            assert all(operation.startswith("public-") for operation in witness["operations"])
        if case == "plurals":
            durable = folder / "owned-main"
            options = ({"db_file": str(durable / "state.sqlite3")} if storage == "sqlite"
                       else {"state_file": str(durable / "state.json")})
            restored = create_app(language_packs=read_language_packs(source), **options)
            for peer in plural_peers:
                actual_peer = restored.state.conversations[peer["conversation_id"]]
                assert actual_peer.peer_kind == peer["peer_kind"] and actual_peer.title == peer["title"]
                assert set(actual_peer.participant_user_ids) == set(peer["participant_user_ids"])
            witness["durable_plural_memberships_reloaded"] = True
        faults = {"directory-failure", "pack-failure", "inconsistent", "closed", "covered",
                  "stale", "directory-closed", "update-failure", "public-directory-closed",
                  "public-closed", "public-stale", "public-config-changed"}
        assert len(witness["injected"]) == (1 if case in faults else 0)
        if case in {"update", "update-base", "update-full", "update-failure"}:
            assert "difference" in witness["operations"], "Native update did not use the actual difference API"
        if case in {"update-current", "update-future"}:
            assert "difference" not in witness["operations"] and "pack" not in witness["operations"]
        assert hashlib.sha256(source.read_bytes()).hexdigest() == source_hash
        proof = {"passed": True, "storage": storage, "case": case, "theme": theme,
                 "report": report, "witness": witness, "publication_sha256": source_hash,
                 "boundary": "Actual native UI/Core/production TCP and durable local resources. "
                 "Positive cases use actual main CLI; failures use production factory with named "
                 "response/held-request fixtures. Actual separate process restore, not a property-only "
                 "restart. Windows replacement exit status observed through owned handle; detached "
                 "POSIX exit status may be unavailable. Test translations are fixtures; not a shipped "
                 "catalogue, full translated UI, platform/system or stage acceptance."}
        (folder / "verification.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
        print("[ok ] native language", storage, case, theme, flush=True)
        return proof
    finally:
        (folder / "response-witness.json").write_text(
            json.dumps(witness, indent=2) + "\n", encoding="utf-8",
        )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--resources-binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, default=os.environ.get("TELEGRAM_QT_BIN"))
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--case", choices=(*CASES, "all"), default="all")
    parser.add_argument("--storage", choices=("json", "sqlite", "all"), default="all")
    parser.add_argument("--theme", choices=("light", "dark", "all"), default="all")
    args = parser.parse_args()
    binary = args.binary.resolve(strict=True)
    resources_binary = args.resources_binary.resolve(strict=True)
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    verify_restart_file_observation(evidence)
    environment = {key: value for key, value in os.environ.items()
                   if not key.upper().startswith(("QT_", "QML_", "TELEGRAM_"))}
    environment.update(QT_QPA_PLATFORM="offscreen", QT_SCALE_FACTOR="1", PYTHONIOENCODING="utf-8")
    if sys.platform == "win32":
        # Offscreen uses the generic font database; bundled Open Sans alone has no Han glyphs.
        fonts = Path(os.environ.get("SystemRoot", "C:/Windows")) / "Fonts"
        assert fonts.is_dir(), "Windows system font directory unavailable"
        environment["QT_QPA_FONTDIR"] = str(fonts)
    if args.qt_bin:
        qt_bin = args.qt_bin.resolve(strict=True)
        environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
        environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
        environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    names = [
        "client/cmake/DesktopApplication.cmake",
        "client/src/app_desktop/localization/language_resources.h",
        "client/src/app_desktop/localization/language_resources.cpp",
        "client/src/app_desktop/localization/intro_language_suggestion_controller.h",
        "client/src/app_desktop/localization/intro_language_suggestion_controller.cpp",
        "client/src/app_desktop/main.cpp", "client/src/app_desktop/desktop_premium.cpp",
        "client/src/app_desktop/desktop_business.cpp",
        "client/src/app_desktop/tests/language_resources_test.cpp",
        "client/src/app_desktop/tests/language_packs_smoke.h",
        "client/src/app_desktop/tests/language_packs_smoke.cpp",
        "client/src/localization/language_pack.h", "client/src/localization/language_pack.cpp",
        "client/src/backend/backend_models.h", "client/src/backend/chat_backend.h",
        "client/src/transport/control_plane_client.h", "client/src/transport/language_pack_client.cpp",
    ]
    assert all((ROOT / name).stat().st_mtime_ns <= binary.stat().st_mtime_ns
               for name in names), "Rebuild native language inputs"
    hashes = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in names}
    programs = {str(path): hashlib.sha256(path.read_bytes()).hexdigest()
                for path in (binary, resources_binary)}
    cache_log = evidence / "original-cache-controls.log"
    with cache_log.open("xb") as stream:
        cache = subprocess.run([str(resources_binary)], cwd=ROOT, env=environment,
                               stdout=stream, stderr=subprocess.STDOUT, timeout=30)
    assert cache.returncode == 0, "Actual project cache controls failed"
    expected = "compile=" + args.expected_qt_version + " runtime=" + args.expected_qt_version
    assert expected in cache_log.read_text(encoding="utf-8")
    rows = []
    for storage in ("json", "sqlite") if args.storage == "all" else (args.storage,):
        for case in CASES if args.case == "all" else (args.case,):
            themes = ("light", "dark") if args.theme == "all" and case in {"success", "public-success", *CHAT_SETTINGS_CASES} else (
                "light" if args.theme == "all" else args.theme,
            )
            for theme in themes:
                rows.append(verify_case(binary, evidence, storage, case, theme,
                                        environment, args.expected_qt_version))
                (evidence / "progress.json").write_text(
                    json.dumps({"completed": False, "rows": rows}, indent=2) + "\n", encoding="utf-8",
                )
    assert all(hashlib.sha256((ROOT / name).read_bytes()).hexdigest() == value
               for name, value in hashes.items())
    assert all(hashlib.sha256(Path(path).read_bytes()).hexdigest() == value
               for path, value in programs.items())
    (evidence / "verification.json").write_text(json.dumps({
        "passed": True, "completed": True, "source_sha256": hashes, "programs": programs,
        "rows": rows, "cache_controls_exit": cache.returncode,
        "offscreen_font_directory": environment.get("QT_QPA_FONTDIR"),
        "full_language_accepted": False, "stages_accepted": False,
    }, indent=2) + "\n", encoding="utf-8")
    print("[ok ] actual native language resources and scoped process recovery checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

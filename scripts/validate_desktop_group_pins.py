"""Verify actual desktop group pin confirmations with the durable TCP service."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import threading
from pathlib import Path
from tempfile import TemporaryDirectory
from typing import Any

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer

INPUTS = ('client/src/app_desktop/main.cpp', 'client/cmake/DesktopApplication.cmake', 'client/src/app_desktop/bubble_list_view.h', 'client/src/app_desktop/bubble_list_view.cpp', 'client/src/app_desktop/history/pin_service_text.h', 'client/src/app_desktop/history/pin_service_text.cpp', 'client/src/app_desktop/notifications/actor_policy_cache.h', 'client/src/app_desktop/notifications/actor_policy_cache.cpp', 'client/src/app_desktop/tests/group_pin_smoke.h', 'client/src/app_desktop/tests/group_pin_smoke.cpp', 'client/src/app_desktop/tests/pin_notification_policy_test.cpp', 'scripts/validate_desktop_group_pins.py')


def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def policy_binary_path(binary: Path) -> Path:
    directory = binary.parent
    if (sys.platform == "darwin" and directory.name == "MacOS"
            and directory.parent.name == "Contents" and directory.parent.parent.suffix == ".app"):
        directory = directory.parent.parent.parent
    suffix = ".exe" if sys.platform == "win32" else ""
    return directory / ("pin_notification_policy_test" + suffix)


def native_case(binary: Path, qt_bin: Path, evidence: Path, storage_kind: str, theme: str, mode: str) -> None:
    evidence.mkdir(parents=True, exist_ok=False)
    before = {name: digest(ROOT / name) for name in INPUTS}
    assert all((ROOT / name).stat().st_mtime_ns <= binary.stat().st_mtime_ns for name in INPUTS)
    binary_before = digest(binary)
    requests: list[dict[str, Any]] = []
    injected = threading.Event()
    with TemporaryDirectory(prefix="desktop-group-pins-") as temporary:
        folder = Path(temporary)
        capture = folder / "ui"
        capture.mkdir()
        storage = {"db_file" if storage_kind == "sqlite" else "state_file": str(folder / "state")}
        app = ServerApplication(**storage)
        original_dispatch = app.dispatch

        def dispatch(request: dict[str, Any], **options: Any) -> dict[str, Any]:
            kind = request.get("type", "")
            if kind in ("message_pin", "message_pin_notify_request", "notification_actor_policy_request"):
                requests.append({"type": kind, **request["payload"]})
            if mode == "denied" and kind == "message_pin_notify_request" and not injected.is_set():
                injected.set()
                response = original_dispatch({**request, "type": "owned_denied_group_pin"}, **options)
                response["payload"] = {
                    "code": "conversation_permission_denied", "message": "Owned first group pin rejection",
                }
                return response
            return original_dispatch(request, **options)

        app.dispatch = dispatch
        def output_log(output: str) -> None:
            safe = re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", output)
            (evidence / "workflow-output.log").write_text(safe, encoding="utf-8")

        with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
            if mode == "drop":
                original_handler = server.RequestHandlerClass

                class Stream:
                    def __init__(self, stream: Any) -> None:
                        self.stream = stream

                    def write(self, frame: bytes) -> int:
                        response = json.loads(frame)
                        if (not injected.is_set() and response.get("type") == "message_pin_updated"
                                and response.get("correlation_id", "").startswith("rpc_")):
                            injected.set()
                            return len(frame)
                        return self.stream.write(frame)

                    def __getattr__(self, name: str) -> Any:
                        return getattr(self.stream, name)

                class Handler(original_handler):
                    def setup(self) -> None:
                        super().setup()
                        self.wfile = Stream(self.wfile)

                server.RequestHandlerClass = Handler
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            values = dict(os.environ)
            values.update(
                QT_QPA_PLATFORM="offscreen", QT_QPA_FONTDIR="C:/Windows/Fonts", QT_SCALE_FACTOR="1",
                TELEGRAM_LIKE_THEME=theme, PATH=str(qt_bin) + os.pathsep + values.get("PATH", ""),
                QT_PLUGIN_PATH=str(qt_bin.parent / "plugins"),
                QT_QPA_PLATFORM_PLUGIN_PATH=str(qt_bin.parent / "plugins/platforms"),
            )
            try:
                policy_binary = policy_binary_path(binary)
                assert policy_binary.is_file()
                component = subprocess.run([str(policy_binary), str(server.server_address[1])],
                                           cwd=ROOT, capture_output=True, text=True, encoding="utf-8",
                                           errors="replace", timeout=120, env=values, check=False)
                (evidence / "policy-component.log").write_text(component.stdout + component.stderr, encoding="utf-8")
                assert component.returncode == 0, "Actual Qt actor policy component failed"
                command = [str(binary), "--ui-group-pin-smoke", "--host", server.server_address[0],
                           "--port", str(server.server_address[1]), "--user", "alice", "--password", "alice_pw",
                           "--device", "group-pin-desktop", "--conversation", "conv_alice_bob",
                           "--cache-file", "", "--smoke-save-dir", str(capture)]
                result = subprocess.run(command, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                        text=True, encoding="utf-8", errors="replace", timeout=120,
                                        env=values, check=False)
                output_log(result.stdout)
            except subprocess.TimeoutExpired as error:
                raw = error.stdout or b""
                output_log(raw.decode("utf-8", errors="replace") if isinstance(raw, bytes) else raw)
                raise AssertionError("Actual group pin process exceeded original120seconds") from error
            finally:
                for path in capture.iterdir():
                    if path.is_file():
                        shutil.copy2(path, evidence / path.name)
                server.shutdown()
                thread.join(5)
                assert not thread.is_alive(), "Owned group pin service failed to stop"
        assert result.returncode == 0, f"Actual desktop group pin failed; see {evidence}"
        assert "[ok] actual group pin modal/quiet/notify/cancel/epoch/covered/retry/service links" in result.stdout
        version = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", result.stdout)
        assert version and version.group(1) == version.group(2) == "6.11.3"
        assert mode == "normal" or injected.is_set(), "Native reply fixture was not exercised"
        restored = ServerApplication(**storage)
        group = next(peer for peer in restored.state.conversations.values() if peer.title == "Actual desktop group pins")
        actions = [row for row in group.messages if row.get("pin_action")]
        assert len(actions) == 6
        assert [row["pin_action"]["notify_members"] for row in actions] == [False, True, True, True, False, False]
        assert all(row["silent"] is (not row["pin_action"]["notify_members"]) for row in actions)
        choices = [row["notify_members"] for row in requests if row["type"] == "message_pin_notify_request"]
        assert choices == ([False] if mode == "denied" else []) + [False, True, True, True, True, False, False]
        assert [row["pinned"] for row in requests if row["type"] == "message_pin"] == [False]
        assert any(row["type"] == "notification_actor_policy_request" for row in requests)
        assert before == {name: digest(ROOT / name) for name in INPUTS} and binary_before == digest(binary)
        (evidence / "manifest.json").write_text(json.dumps({
            "result": "PASS", "storage": storage_kind, "theme": theme, "mode": mode,
            "requests": requests, "binary_sha256": binary_before,
            "validation_type": "real-product-path; first denied/dropped response explicitly fixture-only",
            "boundary": "Actual Root native group controls/service row links/quiet and loud pin/mirror,"
                        " local pinned preference and real hidden sender mute, async policy and notification banner,"
                        " TCP JSON/SQLite and fresh durable reload. Modal epoch injection is fixture-only."
                        " No old/unloaded/multiple pin or full-page/independent process/live PostgreSQL acceptance.",
        }, indent=2), encoding="utf-8")
    print("[ok] actual desktop group pin", storage_kind, theme, mode, flush=True)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, default=Path("C:/Qt/6.11.3/msvc2022_64/bin"))
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--mode", choices=("normal", "drop", "denied"))
    parser.add_argument("--storage", choices=("json", "sqlite", "both"), default="both")
    args = parser.parse_args()
    for storage, theme in (("sqlite", "light"), ("json", "dark")):
        if args.storage != "both" and storage != args.storage:
            continue
        for mode in (args.mode,) if args.mode else ("normal", "drop", "denied"):
            native_case(args.binary.resolve(strict=True), args.qt_bin,
                        args.evidence_dir / (storage + "-" + theme + "-" + mode), storage, theme, mode)


if __name__ == "__main__":
    main()

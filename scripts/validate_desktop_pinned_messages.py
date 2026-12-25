"""Run real Qt pinned history through the durable service without changing the user preview."""
from __future__ import annotations

import argparse
import base64
import hashlib
import io
import json
import math
import os
import re
import shutil
import subprocess
import sys
import threading
import time
import wave
from pathlib import Path
from tempfile import TemporaryDirectory
from typing import Any

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer
from scripts.validate_desktop_saved_groups import contact_photo_png
from scripts.validate_group_pin_notifications import send
from scripts.validate_message_pins import set_pin
from scripts.validation_media import upload_document
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType
from server.server.services.group_policy import GroupPermission


def native_case(binary: Path, evidence: Path, store: str, theme: str, mode: str,
                qt_bin: Path | None = None) -> None:
    if qt_bin is None:
        qt_bin = Path(os.environ.get("TELEGRAM_QT_BIN", "C:/Qt/6.11.3/msvc2022_64/bin"))
    qt_bin = qt_bin.resolve()
    plugins = qt_bin.parent / "plugins"
    assert qt_bin.is_dir(), f"Qt bin directory missing: {qt_bin}"
    assert (plugins / "platforms").is_dir(), f"Qt platform plugin directory missing: {plugins}"
    evidence.mkdir(parents=True, exist_ok=False)
    names = subprocess.check_output(["git", "ls-files", "client", "server", "shared", "scripts"], cwd=ROOT,
                                    text=True).splitlines()
    names += [str(path.relative_to(ROOT)).replace("\\", "/") for path in (ROOT / "client/src/app_desktop/history").glob("pinned_messages*")]
    before = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in names}
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    requests: list[dict[str, Any]] = []
    injected = threading.Event()
    with TemporaryDirectory(prefix="desktop-pinned-history-") as temporary:
        directory = Path(temporary)
        capture = directory / "frames"
        capture.mkdir()
        storage = {"state_file" if store == "json" else "db_file": str(directory / "state")}
        app = ServerApplication(**storage)
        dispatch = app.dispatch

        def observed(request: dict[str, Any], **options: Any) -> dict[str, Any]:
            if request.get("type", "").startswith("message_pin"):
                requests.append({"type": request["type"], "payload": request.get("payload", {})})
            if mode == "conflict" and request.get("type") == "message_pins_clear_request" and not injected.is_set():
                injected.set()
                conversation = request["payload"]["conversation_id"]
                target = next(row for row in app.state.conversations[conversation].messages
                              if row.get("text") == "native pin source 79")
                app.chat_service.set_pin(conversation_id=conversation, actor_user_id="u_alice",
                                         message_id=target["message_id"], pinned=True)
            return dispatch(request, **options)

        app.dispatch = observed
        with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
            if mode == "drop":
                original_handler = server.RequestHandlerClass

                class Stream:
                    def __init__(self, stream: Any) -> None:
                        self.stream = stream

                    def write(self, frame: bytes) -> int:
                        response = json.loads(frame)
                        if (not injected.is_set() and response.get("type") == "message_pins_clear_response"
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
            worker = threading.Thread(target=server.serve_forever, daemon=True)
            worker.start()
            try:
                with Peer(server.server_address) as alice:
                    alice.login("alice")
                    conversation = alice.request(MessageType.CONVERSATION_CREATE, {
                        "title": "Actual pinned history", "participant_user_ids": ["u_bob"],
                    })["payload"]["conversation_id"]
                    stream = io.BytesIO()
                    with wave.open(stream, "wb") as audio:
                        audio.setnchannels(1)
                        audio.setsampwidth(2)
                        audio.setframerate(8000)
                        audio.writeframes(b"".join(
                            int(100 * math.sin(frame * math.tau * 220 / 8000)).to_bytes(2, "little", signed=True)
                            for frame in range(8000 * 20)))
                    for index in range(80):
                        # Respect the unchanged production message-send bucket.
                        time.sleep(0.21)
                        if index == 20:
                            image = contact_photo_png((38, 137, 191))
                            uploaded = alice.request(MessageType.MESSAGE_SEND_ATTACHMENT, {
                                "conversation_id": conversation, "caption": f"native pin source {index}",
                                "filename": "pinned-source.png", "mime_type": "image/png",
                                "size_bytes": len(base64.b64decode(image)), "content_b64": image,
                            })
                            assert uploaded["type"] == "message_deliver", uploaded.get("payload")
                            message = uploaded["payload"]["message_id"]
                        elif index in (10, 30):
                            uploaded = upload_document(alice, conversation_id=conversation,
                                filename="pinned-voice.wav", mime_type="audio/wav", contents=stream.getvalue(),
                                document={"kind": "voice", "duration_ms": 20_000})
                            message = uploaded["message_id"]
                            edited = alice.request(MessageType.MESSAGE_EDIT, {
                                "conversation_id": conversation, "message_id": message,
                                "text": f"native pin source {index}",
                            })
                            assert edited["type"] == "message_edited", edited.get("payload")
                        else:
                            message = send(alice, conversation, f"native pin source {index}")
                        if index in (0, 10, 20, 30, 40):
                            set_pin(alice, conversation, message)
                    if mode == "readonly":
                        policy = alice.request(MessageType.GROUP_POLICY_REQUEST, {"conversation_id": conversation})["payload"]
                        result = alice.request(MessageType.GROUP_POLICY_REQUEST, {
                            "conversation_id": conversation, "allowed": int(policy["allowed"] & ~GroupPermission.PIN),
                            "slowmode_seconds": policy["slowmode_seconds"], "revision": policy["revision"],
                        })
                        assert result["type"] == "group_policy_response"
                environment = dict(os.environ)
                environment.update(QT_QPA_PLATFORM="offscreen", QT_QPA_FONTDIR="C:/Windows/Fonts", QT_SCALE_FACTOR="1",
                                   TELEGRAM_LIKE_THEME=theme, PATH=str(qt_bin) + os.pathsep + environment.get("PATH", ""),
                                   QT_PLUGIN_PATH=str(plugins), QT_QPA_PLATFORM_PLUGIN_PATH=str(plugins / "platforms"))
                user = "bob" if mode == "readonly" else "alice"
                command = [str(binary), "--ui-pinned-messages-smoke", "--host", server.server_address[0],
                           "--port", str(server.server_address[1]), "--user", user, "--password", user + "_pw",
                           "--device", "pinned-messages-desktop", "--conversation", conversation,
                           "--cache-file", "", "--smoke-save-dir", str(capture)]
                started = time.monotonic()
                status = {"exit": None, "windows_exit_hex": None, "timed_out": False,
                          "timeout_seconds": 120, "launch_error": None}
                try:
                    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, encoding="utf-8",
                                            errors="replace", env=environment, timeout=120, check=False)
                    status["exit"] = result.returncode
                    if sys.platform == "win32":
                        status["windows_exit_hex"] = f"0x{result.returncode & 0xFFFFFFFF:08X}"
                except subprocess.TimeoutExpired as error:
                    status["timed_out"] = True
                    partial = "".join(value.decode("utf-8", errors="replace") if isinstance(value, bytes)
                                      else value or "" for value in (error.stdout, error.stderr))
                    partial = re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", partial)
                    (evidence / "workflow-output.log").write_text(partial, encoding="utf-8")
                    raise
                except OSError as error:
                    status["launch_error"] = {"type": type(error).__name__, "errno": error.errno,
                                              "winerror": getattr(error, "winerror", None)}
                    raise
                finally:
                    status["elapsed_seconds"] = time.monotonic() - started
                    (evidence / "workflow-status.json").write_text(
                        json.dumps(status, indent=2) + "\n", encoding="utf-8")
                output = re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", result.stdout + result.stderr)
                (evidence / "workflow-output.log").write_text(output, encoding="utf-8")
                assert result.returncode == 0, f"Actual pinned history failed with exit={result.returncode}; see {evidence}"
                assert "[ok] actual pinned messages count/cycle/unloaded/search/old/clear-or-hide" in output
                assert "compile=6.11.3 runtime=6.11.3" in output
                assert mode not in ("drop", "conflict") or injected.is_set()
            finally:
                for path in capture.iterdir():
                    if path.is_file():
                        shutil.copy2(path, evidence / path.name)
                server.shutdown()
                worker.join(timeout=5)
                assert not worker.is_alive()
        restored = ServerApplication(**storage)
        stored = restored.state.conversations[conversation]
        assert sum(bool(row.get("pinned")) for row in stored.messages) == (6 if mode == "readonly" else 0)
        actions = [row["pin_action"] for row in stored.messages if row.get("pin_action")]
        target = stored.messages[79 if mode == "readonly" else 5]["message_id"]
        assert actions == [{"message_id": target, "notify_members": True}]
        for index in (10, 30):
            voice = stored.messages[index]
            assert voice["document_media"]["kind"] == "voice"
            assert voice.get("media_read_user_ids", []) == (["u_bob"] if mode == "readonly" else [])
        assert any(row.get("forwarded_from_conversation_id") == conversation
                   and row.get("forwarded_from_message_id") == stored.messages[0]["message_id"]
                   for row in stored.messages)
        assert any(row["type"] == "message_pins_request" and row["payload"].get("sender_user_id") == "u_bob" for row in requests)
        assert any(row["type"] == "message_pins_request" and row["payload"].get("around_created_at_ms", 0) > 0 for row in requests)
        assert before == {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in names}
        assert hashlib.sha256(binary.read_bytes()).hexdigest() == binary_hash
        (evidence / "manifest.json").write_text(json.dumps({
            "result": "PASS", "store": store, "theme": theme, "mode": mode, "requests": requests,
            "binary_sha256": binary_hash, "process_timeout_seconds": 120, "native_wait_ms": 10000,
            "qt_bin": str(qt_bin), "qt_plugin_path": str(plugins),
            "qt_platform_plugin_path": str(plugins / "platforms"),
            "boundary": "real-product-path Qt Widgets and native mouse/TCP/durable reload; dropped acknowledgment is fixture-only; no physical Windows or pixel-equivalence claim",
        }, indent=2), encoding="utf-8")
    print("[ok] actual pinned history", store, theme, mode, flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path,
                        default=Path(os.environ.get("TELEGRAM_QT_BIN", "C:/Qt/6.11.3/msvc2022_64/bin")))
    parser.add_argument("--evidence", type=Path, required=True)
    parser.add_argument("--mode", choices=("normal", "drop", "readonly", "conflict"))
    parser.add_argument("--store", choices=("json", "sqlite"))
    arguments = parser.parse_args()
    for storage, appearance in (("sqlite", "light"), ("json", "dark")):
        if arguments.store and arguments.store != storage:
            continue
        for case in (arguments.mode,) if arguments.mode else ("normal", "drop", "readonly", "conflict"):
            native_case(arguments.binary.resolve(strict=True), arguments.evidence / (storage + "-" + case),
                        storage, appearance, case, arguments.qt_bin)

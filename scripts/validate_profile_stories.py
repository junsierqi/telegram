"""Check actual My Profile explicit refresh against owned TCP/SQLite Stories.

Only an old completed reply/error and periodic timer are controlled fixtures.
Photos and remote mutations use real service requests; no production data is mocked.
"""
from __future__ import annotations

import argparse
import base64
import hashlib
import json
import os
import re
import subprocess
import sys
import threading
import time
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer
from scripts.validate_stories import png
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import ErrorCode, MessageType, ServiceError


def run_case(args: argparse.Namespace, mode: str) -> dict:
    evidence = args.evidence_dir.resolve() / (args.theme + "-" + mode)
    evidence.mkdir(parents=True, exist_ok=False)
    database = evidence / "service.sqlite3"
    app = ServerApplication(db_file=str(database), attachment_dir=str(evidence / "media"))
    parameters = {"content_b64": base64.b64encode(png()).decode("ascii"),
                  "caption": "Owned original profile snapshot", "audience": "only_me",
                  "duration_hours": 24, "on_profile": True}
    server = ThreadedControlPlaneServer(("127.0.0.1", 0), app)
    server_thread = threading.Thread(target=server.serve_forever, daemon=True)
    server_thread.start()
    stopped = threading.Event()
    lock = threading.Lock()
    held = False
    desktop_session = ""
    followups = 0
    profile_queries = []
    remote_failures = []
    original_ids = []
    updated_ids = []
    dispatch = app.dispatch

    def observed_dispatch(message: dict, **kwargs) -> dict:
        nonlocal held, desktop_session, followups
        response = dispatch(message, **kwargs)
        if (message.get("type") == MessageType.LOGIN_REQUEST.value
                and message.get("payload", {}).get("device_id") == "profile-stories-native"
                and response.get("type") == "login_response"):
            desktop_session = response["payload"]["session_id"]
        payload = message.get("payload", {})
        is_list = (message.get("type") == MessageType.STORY_LIST_REQUEST.value
                   and payload.get("owner_user_id") == "u_alice"
                   and payload.get("section") == "profile")
        if is_list and desktop_session and message.get("session_id") == desktop_session:
            with lock:
                profile_queries.append(payload.get("before", ""))
        is_photo = (message.get("type") == MessageType.STORY_PHOTO_REQUEST.value
                    and payload.get("story_id") in original_ids and not payload.get("mark_viewed"))
        if (not desktop_session or message.get("session_id") != desktop_session
                or not (is_list or is_photo) or not (evidence / "profile-refresh-arm").exists()):
            return response
        with lock:
            if held:
                followups += int(is_list)
                return response
            if (mode == "media") != is_photo:
                return response
            held = True
        if is_list:
            assert response["type"] == "story_list_response"
            assert {item["story_id"] for item in response["payload"]["stories"]} == set(original_ids)
        else:
            assert response["type"] == "story_photo_response"
        (evidence / "profile-refresh-held").write_text("ready", encoding="utf-8")
        deadline = time.monotonic() + 2.5
        while not (evidence / "profile-refresh-release").exists():
            if stopped.wait(.005) or time.monotonic() > deadline:
                raise TimeoutError("Owned profile snapshot was not released within RPC deadline")
        (evidence / "profile-refresh-released").write_text("ready", encoding="utf-8")
        if mode == "failure":
            return app._error_response(correlation_id=message["correlation_id"],
                session_id=message["session_id"], actor_user_id=message["actor_user_id"],
                message=ServiceError(ErrorCode.UNKNOWN, "Owned obsolete profile failure."))
        return response

    def mutate() -> None:
        try:
            while not (evidence / "profile-mutate").exists():
                if stopped.wait(.005):
                    return
            with Peer(server.server_address) as owner:
                owner.login("alice")
                for identifier in (() if mode == "pagination" else original_ids):
                    result = owner.request(MessageType.STORY_MANAGE_REQUEST,
                                           {"story_id": identifier, "operation": "delete"})
                    assert result["type"] == "story_updated" and result["payload"]["removed"]
                result = owner.request(MessageType.STORY_PUBLISH_REQUEST,
                    {**parameters, "caption": "Current durable profile snapshot"})
                assert result["type"] == "story_updated"
                updated_ids.append(result["payload"]["story_id"])
                (evidence / "profile-mutation-done").write_text("ready", encoding="utf-8")
        except (AssertionError, KeyError, OSError, ValueError) as error:
            remote_failures.append(type(error).__name__ + ": " + str(error))

    remote = None
    try:
        with Peer(server.server_address) as owner:
            owner.login("alice")
            for _ in range(51 if mode == "pagination" else 2):
                result = owner.request(MessageType.STORY_PUBLISH_REQUEST, parameters)
                assert result["type"] == "story_updated"
                original_ids.append(result["payload"]["story_id"])
        (evidence / "profile-stories-input.json").write_text(json.dumps({"case": "refresh" if mode == "media" else mode,
            "response_phase": "photo" if mode == "media" else "list"}), encoding="utf-8")
        preferences = evidence / "Telegram-like"
        preferences.mkdir()
        (preferences / "app_desktop_workflow_test.ini").write_text(
            "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n",
            encoding="utf-8")
        environment = dict(os.environ)
        environment["XDG_CONFIG_HOME"] = str(evidence)
        environment["PATH"] = str(args.qt_bin.resolve()) + os.pathsep + environment.get("PATH", "")
        environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins/platforms")
        environment["QT_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins")
        environment["QT_QPA_PLATFORM"] = args.platform
        environment["QT_SCALE_FACTOR"] = "1"
        environment.pop("QT_SCREEN_SCALE_FACTORS", None)
        remote = threading.Thread(target=mutate, daemon=True)
        remote.start()
        try:
            with patch.object(app, "dispatch", side_effect=observed_dispatch):
                result = subprocess.run([str(args.binary.resolve()), "--ui-profile-stories-smoke",
                    "--host", "127.0.0.1", "--port", str(server.server_address[1]),
                    "--user", "alice", "--password", "alice_pw", "--device", "profile-stories-native",
                    "--cache-file", "", "--smoke-save-dir", str(evidence)], cwd=ROOT, env=environment,
                    capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60,
                    check=False)
        except subprocess.TimeoutExpired as error:
            output = "".join(stream.decode("utf-8", errors="replace") if isinstance(stream, bytes)
                             else stream or "" for stream in (error.stdout, error.stderr))
            (evidence / "desktop.log").write_text(output, encoding="utf-8")
            (evidence / "exit-timeout.json").write_text(json.dumps({
                "failure": "timeout", "app_timeout_seconds": 60,
                "boundary": "Owned test child failed its unchanged deadline; not a pass."}), encoding="utf-8")
            raise
        (evidence / "desktop.log").write_text(result.stdout + result.stderr, encoding="utf-8")
        print(result.stdout + result.stderr, end="", flush=True)
        assert result.returncode == 0, (mode, result.returncode)
        qt = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", result.stdout)
        assert qt and qt.groups() == (args.expected_qt_version, args.expected_qt_version)
        assert not remote_failures, remote_failures
        if mode == "pagination":
            assert not held and any(profile_queries) and profile_queries.count("") >= 2
        else:
            assert held and followups == (0 if mode == "close" else 1), followups
        expected_ids = set(updated_ids + (original_ids if mode == "pagination" else []))
        assert len(updated_ids) == 1 and set(app.state.stories) == expected_ids
        restored = ServerApplication(db_file=str(database), attachment_dir=str(evidence / "media"))
        assert set(restored.state.stories) == expected_ids
        story = restored.state.stories[updated_ids[0]]
        assert story.caption == "Current durable profile snapshot" and story.on_profile
        assert story.audience == "only_me" and story.owner_user_id == "u_alice"
        with Peer(server.server_address) as foreign:
            foreign.login("bob")
            result = foreign.request(MessageType.STORY_LIST_REQUEST,
                                     {"owner_user_id": "u_alice", "section": "profile"})
            assert result["type"] == "story_list_response" and not result["payload"]["stories"]
        proof = {"case": mode, "theme": args.theme, "platform": args.platform,
                 "validation_type": "real-product-path", "qt": list(qt.groups()),
                 "followup_requests": followups, "profile_query_cursors": profile_queries, "sqlite_reload": True,
                 "private_audience_preserved": True,
                 "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
                 "boundary": "Actual Main/controller/SDK/TCP/SQLite. Old reply/error held and periodic timer stopped only to isolate manual refresh. Successful publication/deletion and returned data are real. No full-page/native-audio acceptance inference."}
        (evidence / "verification.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
        return proof
    finally:
        stopped.set()
        if remote is not None:
            remote.join(5)
            assert not remote.is_alive(), "Owned mutation thread did not stop"
        server.shutdown()
        server.server_close()
        server_thread.join(5)
        assert not server_thread.is_alive(), "Owned profile server did not stop"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--platform", choices=("windows", "offscreen"),
                        default="windows" if sys.platform == "win32" else "offscreen")
    parser.add_argument("--case", choices=("refresh", "media", "failure", "close", "pagination"), action="append")
    args = parser.parse_args()
    assert args.binary.is_file() and (args.qt_bin / "Qt6Core.dll").is_file()
    cases = args.case or ("refresh", "media", "failure", "close", "pagination")
    for mode in cases:
        run_case(args, mode)
    print(f"[ok] {len(cases)} actual profile explicit-refresh workflows", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

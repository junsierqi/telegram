"""Verify current native Quick Reaction controls against an owned Python service."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_connection_resume import Peer, local_server, send
from scripts.validate_desktop_reaction_settings import check_account_switch
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType, ServiceError

CASES = ("success", "save-failure", "get-failure", "closed", "covered", "stale", "late",
         "conflict", "preclosed", "precovered")
GET = MessageType.FAVORITE_REACTION_SETTINGS_GET_REQUEST
UPDATE = MessageType.FAVORITE_REACTION_SETTINGS_UPDATE_REQUEST


def verify(binary: Path, qt_bin: Path | None, evidence: Path, scenario: str,
           theme: str, storage_kind: str, expected_qt: str | None) -> None:
    inputs = ["client/src/app_desktop/main.cpp", "client/cmake/DesktopApplication.cmake",
              "client/src/app_desktop/settings/favorite_reaction_controller.cpp",
              "client/src/app_desktop/settings/favorite_reaction_controller.h",
              "client/src/app_desktop/tests/favorite_reaction_smoke.cpp",
              "client/src/app_desktop/tests/favorite_reaction_smoke.h",
              "client/src/transport/favorite_reaction_client.cpp",
              "client/src/backend/favorite_reaction.h", "client/src/backend/chat_backend.h",
              "client/src/transport/control_plane_client.h"]
    assert all((ROOT / name).stat().st_mtime_ns <= binary.stat().st_mtime_ns for name in inputs), \
        "Rebuild current favorite inputs"
    hashes = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in inputs}
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    evidence.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix="desktop-favorite-reaction-") as temporary:
        folder = Path(temporary)
        capture = folder / "ui"
        capture.mkdir()
        preferences = capture / "Telegram-like"
        preferences.mkdir()
        (preferences / "app_desktop_workflow_test.ini").write_text(
            "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n",
            encoding="utf-8")
        (capture / "favorite-case").write_text(scenario, encoding="utf-8")
        storage = ({"state_file": str(folder / "service.json")} if storage_kind == "json"
                   else {"db_file": str(folder / "service.sqlite3")})
        app = ServerApplication(**storage)
        original_dispatch = app.dispatch
        ui_session = ""
        requests = []
        switched_logins = []
        held = False
        failed = False
        release = threading.Event()
        message_id = ""

        def wait_release(marker: str) -> None:
            (capture / (marker + "-held")).write_text("ready", encoding="utf-8")
            deadline = time.monotonic() + 35
            while not release.is_set() and not (capture / (marker + "-release")).exists():
                if time.monotonic() > deadline:
                    raise TimeoutError("Owned favorite gate " + marker)
                release.wait(.005)

        def observed_dispatch(message, **options):
            nonlocal ui_session, held, failed
            owned = ui_session and message.get("session_id") == ui_session
            kind = message.get("type")
            if owned and kind == UPDATE:
                requests.append(message["payload"])
                if scenario in ("closed", "covered", "stale") and not held:
                    held = True
                    wait_release("favorite-save")
                if scenario == "save-failure" and not failed:
                    original_save = app.state.save_runtime_state

                    def fail_changed_state():
                        nonlocal failed
                        if app.favorite_reactions.get("u_alice")["revision"]:
                            failed = True
                            raise OSError("Owned favorite persistence failure")
                        original_save()

                    with patch.object(app.state, "save_runtime_state", side_effect=fail_changed_state):
                        return original_dispatch(message, **options)
            if owned and kind == GET and scenario == "get-failure" and not failed:
                failed = True
                with patch.object(app.favorite_reactions, "get", side_effect=ServiceError(
                        ErrorCode.UNKNOWN, "Owned initial favorite load failure")):
                    return original_dispatch(message, **options)
            response = original_dispatch(message, **options)
            if owned and kind == GET and scenario == "late" and not held:
                held = True
                wait_release("favorite-get")
            if kind == "login_request" and message.get("payload", {}).get("device_id") == "favorite-desktop":
                assert response["type"] == "login_response"
                ui_session = response["payload"]["session_id"]
            if kind == "login_request" and message.get("payload", {}).get("device_id") == "favorite-stale-bob":
                assert response["type"] == "login_response"
                switched_logins.append(response["payload"]["user_id"])
            if owned and kind == MessageType.MESSAGE_REACTION:
                assert message["payload"]["message_id"] == message_id
                assert message["payload"]["emoji"] == "sad"
                assert response["type"] == "message_reaction_updated"
                (capture / "favorite-message-received").write_text("ready", encoding="utf-8")
            return response

        app.dispatch = observed_dispatch
        environment = os.environ.copy()
        environment.update({"QT_QPA_PLATFORM": "offscreen", "QT_SCALE_FACTOR": "1"})
        if qt_bin is not None:
            environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
            environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
            environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
        simple = scenario in ("closed", "covered", "stale", "late", "preclosed", "precovered")
        with local_server(app) as address, Peer(address) as owner:
            owner.login("alice")
            message_id = send(owner, "favorite real consumer")["message_id"]

            def run_child(label: str) -> str:
                command = [str(binary.resolve()), "--ui-favorite-reaction-smoke", "--host", address[0],
                           "--port", str(address[1]), "--user", "alice", "--password", "alice_pw",
                           "--device", "favorite-desktop", "--conversation", "conv_alice_bob",
                           "--cache-file", "", "--smoke-save-dir", str(capture)]
                log = evidence / (label + ".log")
                failure = None
                with log.open("xb") as output:
                    child = subprocess.Popen(command, env=environment, stdout=output, stderr=subprocess.STDOUT)
                    try:
                        if label == "initial" and (not simple or scenario == "late"):
                            if scenario == "conflict":
                                wait_marker(child, capture / "favorite-conflict-ready")
                                # This owned delivery fixture withholds the competing push only.
                                with patch.object(app, "_fanout_to_users"):
                                    response = owner.request(UPDATE, {"revision": 0, "emoji": "heart"})
                                assert response["type"] == "favorite_reaction_settings_response"
                                (capture / "favorite-conflict-released").write_text("ready", encoding="utf-8")
                            wait_marker(child, capture / "favorite-remote-ready")
                            revision = app.favorite_reactions.get("u_alice")["revision"]
                            response = owner.request(UPDATE, {"revision": revision, "emoji": "sad"})
                            assert response["type"] == "favorite_reaction_settings_response"
                        assert child.wait(timeout=75) == 0, "Actual favorite desktop process failed"
                    except (AssertionError, OSError, subprocess.SubprocessError) as error:
                        failure = error
                    finally:
                        release.set()
                        if child.poll() is None:
                            child.terminate()
                            child.wait(timeout=15)
                text = re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>",
                              log.read_text(encoding="utf-8", errors="replace"))
                log.write_text(text, encoding="utf-8")
                for picture in capture.glob("*.png"):
                    shutil.copy2(picture, evidence / (label + "-" + picture.name))
                witness = capture / "favorite-account-switch.json"
                if witness.exists():
                    shutil.copy2(witness, evidence / witness.name)
                if failure is not None:
                    print(text[-6500:])
                    raise failure
                assert (capture / "favorite-ui-passed").exists()
                versions = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", text)
                assert versions and versions[1] == versions[2]
                if expected_qt is not None:
                    assert versions[1] == expected_qt
                return versions[1]

            qt_version = run_child("initial")
            if not simple:
                release.clear()
                capture = folder / "cold-client"
                capture.mkdir()
                cold_preferences = capture / "Telegram-like"
                cold_preferences.mkdir()
                (cold_preferences / "app_desktop_workflow_test.ini").write_text(
                    "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n",
                    encoding="utf-8")
                (capture / "favorite-case").write_text("restored", encoding="utf-8")
                run_child("cold-client")
        restored = ServerApplication(**storage)
        expected = ({"revision": 0, "emoji": None} if scenario in ("preclosed", "precovered")
                    else {"revision": 1, "emoji": "sad" if scenario == "late" else "fire"} if simple
                    else {"revision": 3 if scenario == "conflict" else 2, "emoji": "sad"})
        assert restored.favorite_reactions.get("u_alice") == expected
        assert restored.favorite_reactions.get("u_bob") == {"revision": 0, "emoji": None}
        assert failed == (scenario in ("save-failure", "get-failure"))
        assert len(requests) == (0 if scenario in ("preclosed", "precovered", "late") else
                                 2 if scenario in ("conflict", "save-failure") else 1)
        if scenario == "stale":
            witness = json.loads((evidence / "favorite-account-switch.json").read_text(encoding="utf-8"))
            check_account_switch(witness, switched_logins)
        else:
            assert not switched_logins
        assert hashes == {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in inputs}
        assert binary_hash == hashlib.sha256(binary.read_bytes()).hexdigest()
        (evidence / "verification.json").write_text(json.dumps({
            "case": scenario, "theme": theme, "storage": storage_kind, "source_sha256": hashes,
            "binary_sha256": binary_hash, "request_count": len(requests), "reopened": expected,
            "compiled_runtime_qt": qt_version, "cold_client": not simple,
            "boundary": "Owned native/SDK/real TCP with declared delay/error/delivery fixtures. No whole-page pixel, physical system or whole-stage acceptance.",
        }, indent=2) + "\n", encoding="utf-8")
    print("[ok] actual native favorite reaction", scenario, theme, storage_kind)


def wait_marker(child: subprocess.Popen, marker: Path) -> None:
    deadline = time.monotonic() + 65
    while not marker.exists():
        assert child.poll() is None, "Desktop exited before actual favorite marker"
        assert time.monotonic() < deadline, "Native favorite marker timed out"
        time.sleep(.005)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, default=os.environ.get("TELEGRAM_QT_BIN"))
    parser.add_argument("--expected-qt-version")
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--case", choices=(*CASES, "all"), default="all")
    parser.add_argument("--theme", choices=("light", "dark", "all"), default="all")
    parser.add_argument("--storage", choices=("json", "sqlite", "all"), default="all")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="favorite-native-evidence-") as temporary:
        destination = args.evidence_dir or Path(temporary)
        for storage in ("json", "sqlite") if args.storage == "all" else (args.storage,):
            for theme in ("light", "dark") if args.theme == "all" else (args.theme,):
                for scenario in CASES if args.case == "all" else (args.case,):
                    verify(args.binary, args.qt_bin, destination / storage / theme / scenario,
                           scenario, theme, storage, args.expected_qt_version)


if __name__ == "__main__":
    main()

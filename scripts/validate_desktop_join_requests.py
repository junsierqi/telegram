"""Real native group/channel join requests against owned durable TCP services."""

from __future__ import annotations

import argparse
from copy import deepcopy
from dataclasses import replace
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_join_requests import make_fixture, request
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(binary: Path, qt_bin: Path, evidence: Path, storage: dict[str, str],
           theme: str, expected_qt: str) -> None:
    evidence.mkdir(parents=True, exist_ok=False)
    app = ServerApplication(**storage)
    names = ("carol", "frank", *(f"joiner{i:02d}" for i in range(22)))
    fixtures = {
        "group": make_fixture(app, "group", owner="bob", manager="alice", requesters=names),
        "channel": make_fixture(app, "channel", owner="bob", manager="alice",
                                requesters=("carol", "frank")),
    }
    (evidence / "join-fixture.json").write_text(json.dumps({
        kind: {"id": data["conversation_id"],
               "applicants": [{"id": data["users"][name]} for name in data["requesters"]]}
        for kind, data in fixtures.items()
    }), encoding="utf-8")
    preferences = evidence / "Telegram-like"
    preferences.mkdir()
    (preferences / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n",
        encoding="utf-8",
    )
    stop = threading.Event()
    lock = threading.Lock()
    failures: list[str] = []
    controls = {"kind": "group", "next": None, "held": None, "fail": False}
    releases: list[threading.Event] = []
    counts = {"reads": 0, "held": 0, "delayed": 0, "save_failures": 0}
    attempts: dict[tuple[str, str], int] = {}
    successes: dict[tuple[str, str], int] = {}
    original_list = app.chat_service.list_join_requests
    original_resolve = app.chat_service.resolve_join_request

    def listed(conversation_id: str, actor: str):
        result = original_list(conversation_id, actor)
        with lock:
            counts["reads"] += 1
            selected = fixtures[controls["kind"]]["conversation_id"]
            pending = controls["next"] if actor == "u_alice" and conversation_id == selected else None
            if pending:
                controls["next"] = None
        if pending:
            ticket, mode, release = pending
            (evidence / f"control-{ticket}.entered").write_text("entered", encoding="utf-8")
            if mode == "delay-next":
                time.sleep(0.5)
                counts["delayed"] += 1
            else:
                # Explicit response-only fault fixture; durable data remains canonical.
                result = replace(result, requests=[
                    replace(row, display_name="Late source account") for row in result.requests
                ])
                if not release.wait(6):
                    raise AssertionError("Owned held response was not released")
                counts["held"] += 1
            (evidence / f"control-{ticket}.delivered").write_text("delivered", encoding="utf-8")
        return result

    def resolved(conversation_id: str, actor: str, user_id: str, approved: bool):
        key = (conversation_id, user_id)
        with lock:
            attempts[key] = attempts.get(key, 0) + 1
            fail = controls["fail"] and actor == "u_alice"
            if fail:
                controls["fail"] = False
        if fail:
            record = app.state.conversations[conversation_id]
            before = deepcopy((record.join_requests, record.participant_user_ids, record.change_seq))
            try:
                with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned join save fault")):
                    return original_resolve(conversation_id, actor, user_id, approved)
            finally:
                assert (record.join_requests, record.participant_user_ids, record.change_seq) == before
                counts["save_failures"] += 1
        result = original_resolve(conversation_id, actor, user_id, approved)
        with lock:
            successes[key] = successes.get(key, 0) + 1
        return result

    app.chat_service.list_join_requests = listed
    app.chat_service.resolve_join_request = resolved

    def control(endpoint: tuple[str, int]) -> None:
        ticket = 1
        while not stop.wait(0.01):
            path = evidence / f"control-{ticket}.request"
            try:
                if not path.exists():
                    continue
                action = path.read_text(encoding="utf-8")
            except PermissionError:
                continue
            outcome = "ok"
            try:
                if action in ("select-group", "select-channel"):
                    with lock:
                        controls["kind"] = action.removeprefix("select-")
                elif action in ("delay-next", "hold-next"):
                    release = threading.Event()
                    releases.append(release)
                    with lock:
                        assert controls["next"] is None
                        controls["next"] = (ticket, action, release)
                        controls["held"] = release
                elif action == "release":
                    with lock:
                        release = controls["held"]
                    assert release is not None
                    release.set()
                elif action == "fail-next":
                    with lock:
                        controls["fail"] = True
                elif action == "revoke-group":
                    with Peer(endpoint) as owner:
                        owner.login("bob")
                        request(owner, MessageType.CONVERSATION_ROLE_UPDATE_REQUEST, {
                            "conversation_id": fixtures["group"]["conversation_id"],
                            "target_user_id": "u_alice", "role": "member",
                        }, "conversation_updated")
                elif action == "request-channel":
                    with Peer(endpoint) as applicant:
                        applicant.login("frank")
                        response = request(applicant, MessageType.INVITE_LINK_REDEEM_REQUEST,
                            {"token": fixtures["channel"]["token"]}, "invite_link_redeem_response")
                        assert response["status"] == "pending"
                else:
                    raise AssertionError("Unknown owned native control")
            except Exception as error:
                failures.append(type(error).__name__)
                outcome = "error"
            temporary = evidence / f"control-{ticket}.result.tmp"
            temporary.write_text(outcome, encoding="utf-8")
            temporary.replace(evidence / f"control-{ticket}.result")
            ticket += 1

    environment = dict(os.environ)
    environment.setdefault("QT_QPA_PLATFORM", "offscreen")
    environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
    environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
    environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    environment["QT_ENABLE_HIGHDPI_SCALING"] = "0"
    environment["QT_FONT_DPI"] = "96"
    with local_server(app) as endpoint:
        worker = threading.Thread(target=control, args=(endpoint,))
        worker.start()
        command = [str(binary.resolve()), "--ui-join-requests-smoke", "--host", endpoint[0],
                   "--port", str(endpoint[1]), "--user", "alice", "--password", "alice_pw",
                   "--device", "join-requests-native", "--cache-file", "",
                   "--smoke-save-dir", str(evidence.resolve())]
        try:
            result = subprocess.run(command, env=environment, capture_output=True, text=True,
                                    encoding="utf-8", errors="replace", timeout=120, check=False)
            output = result.stdout + result.stderr
            (evidence / "desktop.log").write_text(output, encoding="utf-8")
            assert result.returncode == 0, output[-4000:]
            assert f"[qt-version] compile={expected_qt} runtime={expected_qt}" in output
        except subprocess.TimeoutExpired as error:
            output = "".join(value.decode("utf-8", errors="replace") if isinstance(value, bytes)
                             else value or "" for value in (error.stdout, error.stderr))
            (evidence / "desktop-timeout.log").write_text(output, encoding="utf-8")
            raise
        finally:
            stop.set()
            for release in releases:
                release.set()
            worker.join(timeout=10)
        assert not worker.is_alive() and not failures, failures
    assert counts["delayed"] == 1 and counts["held"] == 4 and counts["save_failures"] == 1, counts
    for kind, data in fixtures.items():
        for name in data["requesters"]:
            key = (data["conversation_id"], data["users"][name])
            assert successes.get(key) == 1, (kind, name, successes.get(key))
            assert attempts[key] == (2 if kind == "group" and name == "frank" else 1)
    restored = ServerApplication(**storage)
    for state in (app.state, restored.state):
        for kind, data in fixtures.items():
            record = state.conversations[data["conversation_id"]]
            carol = data["users"]["carol"]
            frank = data["users"]["frank"]
            assert record.participant_user_ids.count(carol) == 1
            assert all(data["users"][name] not in record.participant_user_ids
                       for name in data["requesters"] if name != "carol")
            assert set(record.join_requests) == ({frank} if kind == "channel" else set())
            assert record.roles.get("u_alice", "member") == ("admin" if kind == "channel" else "member")
    witness = json.loads((evidence / "native-join-witness.json").read_text(encoding="utf-8"))
    assert witness["passed"] and witness["source_actor_retained"] and witness["actual_account_replacement"]
    assert witness["late_hidden_window_discarded"]
    assert witness.get("new_discard_or_retirement_per_operation") is True
    for name in ("group-list", "save-failure", "group-empty", "permission-loss", "channel-list", "replaced-account"):
        assert (evidence / (name + ".png")).stat().st_size > 0
    (evidence / "verification.json").write_text(json.dumps(dict(
        passed=True, theme=theme, qt_version=expected_qt, counts=counts,
        real_tcp=True, native_witness=witness, durable_reload=True,
        explicit_owned_fault_fixtures=True, physical_ui_verified=False, stages_complete=False,
    ), indent=2), encoding="utf-8")
    print("[ok] real native join requests, authority, rollback/retry, responsive UI and stale scopes")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--expected-qt-version", default="6.11.3")
    args = parser.parse_args()
    for label in ("json", "sqlite"):
        with tempfile.TemporaryDirectory(prefix="desktop-join-owned-") as directory:
            storage = {"state_file" if label == "json" else "db_file": str(Path(directory) / "service.data")}
            verify(args.binary, args.qt_bin, args.evidence_dir / label, storage,
                   args.theme, args.expected_qt_version)


if __name__ == "__main__":
    main()

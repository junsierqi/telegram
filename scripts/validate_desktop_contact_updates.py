"""Actual desktop contact updates from a second owned device, with durable state checks."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import time
from copy import deepcopy
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import local_server
from scripts.validate_contact_batch import Peer, durable_state, seed_users, state_view
from scripts.validate_contact_selection_sdk import seed_contacts
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType, ServiceError


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--platform", choices=("windows", "offscreen"), default="windows")
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--read-failure", action="store_true")
    parser.add_argument("--presence", action="store_true")
    args = parser.parse_args()
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    database = evidence / "service.sqlite3"
    assert not database.exists(), "Use fresh evidence; existing test data is preserved"
    app = ServerApplication(db_file=str(database))
    ids = seed_users(app)
    mutations = []
    failed_reads = [0]
    directory_reads = [0]
    initial_reads: list[int] = []
    close_read_markers: list[int] = []
    presence_queries: list[dict] = []
    original_dispatch = app.dispatch

    def dispatch(message: dict, **kwargs) -> dict:
        kind = message.get("type")
        if kind == MessageType.CONTACT_LIST_REQUEST:
            directory_reads[0] += 1
        if (
            kind == MessageType.HEARTBEAT_PING
            and mutations
            and message.get("session_id") == mutations[0][2]
        ):
            close_read_markers.append(directory_reads[0])
        mutation = kind in (
            MessageType.CONTACT_ADD,
            MessageType.CONTACT_EDIT,
            MessageType.CONTACT_REMOVE,
            MessageType.CONTACT_REMOVE_MANY,
        )
        if mutation:
            if not mutations:
                initial_reads.append(directory_reads[0])
            # Arm before dispatch/fanout so a fast receiver cannot outrun this fixture.
            mutations.append((kind, message["actor_user_id"], message["session_id"]))
        if (
            args.read_failure
            and kind == MessageType.CONTACT_LIST_REQUEST
            and mutations
            and not failed_reads[0]
        ):
            failed_reads[0] += 1
            return app._error_response(
                correlation_id=message["correlation_id"],
                session_id=message["session_id"],
                actor_user_id=message["actor_user_id"],
                message=ServiceError(ErrorCode.UNKNOWN, "Owned directory read failure"),
            )
        response = original_dispatch(message, **kwargs)
        if kind == MessageType.PRESENCE_QUERY_REQUEST and response["type"] == "presence_query_response":
            presence_queries.append(deepcopy(response["payload"]))
        if mutation:
            assert response["type"] == "contact_list_response"
        return response

    with local_server(app) as address:
        seed_contacts(app, address, ids)
        with Peer(address) as foreign:
            foreign.login("bob")
            assert (
                foreign.request(
                    MessageType.CONTACT_ADD,
                    {
                        "target_user_id": ids["alice"],
                        "display_name": "Foreign alias",
                        "note": {"text": "Foreign private note"},
                    },
                )["type"]
                == "contact_list_response"
            )
        if args.presence:
            with Peer(address) as owner:
                owner.login("alice")
                for name, alias in (("bob", "Zulu Bob"), ("carol", "Alpha Carol")):
                    assert owner.request(MessageType.CONTACT_EDIT, {
                        "target_user_id": ids[name], "display_name": alias,
                    })["type"] == "contact_list_response"
            app.presence_service.privacy.update(ids["dana"], {"audience": "nobody", "revision": 0})
            # Owned scenario timestamps only; native requests run the actual privacy service.
            with app.state.persistence_guard():
                for session in app.state.sessions.values():
                    for name, seconds in (("bob", 120), ("carol", 7200), ("dana", 4 * 86400)):
                        if session.user_id == ids[name]:
                            session.last_seen_at = time.time() - seconds
                app.state.save_runtime_state()
        before = deepcopy(state_view(app))
        config = {
            **ids,
            "case": "remote-updates",
            "host": address[0],
            "port": address[1],
            "read_failure": args.read_failure,
            "presence_checks": args.presence,
        }
        (evidence / "contact-selection-input.json").write_text(json.dumps(config), encoding="utf-8")
        preferences = evidence / "Telegram-like"
        preferences.mkdir(exist_ok=True)
        (preferences / "app_desktop_workflow_test.ini").write_text(
            "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n",
            encoding="utf-8",
        )
        env = os.environ.copy()
        env["PATH"] = str(args.qt_bin) + os.pathsep + env.get("PATH", "")
        env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins/platforms")
        env["QT_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins")
        env["QML_IMPORT_PATH"] = str(args.qt_bin.parent / "qml")
        env["QT_QPA_PLATFORM"] = args.platform
        env["QT_FORCE_STDERR_LOGGING"] = "1"
        env["QT_SCALE_FACTOR"] = "1"
        env.pop("QT_SCREEN_SCALE_FACTORS", None)
        command = [
            str(args.binary.resolve()),
            "--ui-contact-selection-smoke",
            "--host",
            str(address[0]),
            "--port",
            str(address[1]),
            "--user",
            "alice",
            "--password",
            "alice_pw",
            "--device",
            "contact-updates-desktop",
            "--conversation",
            "conv_alice_bob",
            "--cache-file",
            "",
            "--smoke-save-dir",
            str(evidence),
        ]
        with patch.object(app, "dispatch", side_effect=dispatch):
            result = subprocess.run(
                command,
                cwd=ROOT,
                env=env,
                text=True,
                encoding="utf-8",
                errors="replace",
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                timeout=75,
                check=False,
            )
        (evidence / "desktop.log").write_text(result.stdout, encoding="utf-8")
        assert result.returncode == 0, result.stdout[-5000:]
        qt = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", result.stdout)
        assert qt and qt.groups() == (args.expected_qt_version, args.expected_qt_version)
        assert [kind for kind, _, _ in mutations] == [
            MessageType.CONTACT_EDIT,
            MessageType.CONTACT_REMOVE_MANY,
            MessageType.CONTACT_EDIT,
            MessageType.CONTACT_REMOVE,
            MessageType.CONTACT_ADD,
        ]
        sessions = app.state.sessions_for_user(ids["alice"])
        (primary,) = [entry for entry in sessions if entry.device_id == "contact-updates-desktop"]
        (remote,) = [
            entry for entry in sessions if entry.device_id == "contact-update-remote-device"
        ]
        assert primary.session_id != remote.session_id
        assert all(
            actor == ids["alice"] and session == remote.session_id
            for _, actor, session in mutations
        )
        contacts = app.contacts_service.list(ids["alice"])
        assert {entry.user_id for entry in contacts} == {ids["bob"], ids["dana"]}
        (bob,) = [entry for entry in contacts if entry.user_id == ids["bob"]]
        (dana,) = [entry for entry in contacts if entry.user_id == ids["dana"]]
        assert bob.display_name == "After page close" and not bob.note
        assert dana.note == before[2][ids["alice"]][ids["dana"]]
        for index, mapping in enumerate(state_view(app)):
            assert mapping.get(ids["bob"]) == before[index].get(ids["bob"]), (
                "Unrelated owner data changed"
            )
        if args.presence:
            projected = [item for response in presence_queries for item in response["users"]]
            assert any(item["user_id"] == ids["bob"] and not item["online"]
                       and item["last_seen_at_ms"] > 0 for item in projected)
            assert any(item["user_id"] == ids["carol"] and not item["online"]
                       and item["last_seen_at_ms"] > 0 for item in projected)
            assert any(item["user_id"] == ids["dana"] and item["approximate"] == "week"
                       and not item["online"] and item["last_seen_at_ms"] == 0 for item in projected)
        assert failed_reads[0] == int(args.read_failure), (
            "Owned directory failure fixture did not run"
        )

        assert len(initial_reads) == 1 and initial_reads[0] > 0
        assert directory_reads[0] - initial_reads[0] == 5 + int(args.read_failure), (
            "A remote notification was lost or caused duplicate directory reads",
            directory_reads[0],
            initial_reads[0],
        )
        assert len(close_read_markers) == 2 and close_read_markers[0] == close_read_markers[1], (
            "Closing Contacts issued an extra directory request",
            close_read_markers,
        )
        persisted = durable_state(state_view(app))
    restarted = ServerApplication(db_file=str(database))
    assert durable_state(state_view(restarted)) == persisted
    (evidence / "verification.json").write_text(
        json.dumps(
            {
                "platform": args.platform,
                "theme": args.theme,
                "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
                "distinct_owner_sessions": True,
                "remote_mutations": len(mutations),
                "durable_reload": True,
                "read_failure_injected": bool(failed_reads[0]),
                "actual_presence_checked": args.presence,
                "actual_presence_query_count": len(presence_queries),
                "notification_read_delta": directory_reads[0] - initial_reads[0],
                "close_read_delta": close_read_markers[1] - close_read_markers[0],
            },
            indent=2,
        )
        + "\n",
        encoding="utf-8",
    )
    print(
        "Real second-device desktop Contacts/header/selection/busy/close and SQLite reload passed"
    )


if __name__ == "__main__":
    main()

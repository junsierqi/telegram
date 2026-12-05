"""Real Qt-free archive search against owned service processes and SQLite."""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from unittest.mock import patch

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO))

from scripts.validate_connection_resume import Peer, local_server, process_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.state import (
    ConversationHistoryView,
    ConversationRecord,
    InMemoryState,
)


def seed_archive_search_fixture(state: InMemoryState) -> None:
    """Provide owned input data, including stale archive and per-user history state."""

    def message(identifier: str, **extra: object) -> dict:
        return {
            "message_id": identifier,
            "sender_user_id": "u_bob",
            "text": "archive-scope " + identifier,
            "created_at_ms": 1000,
            **extra,
        }

    state.conversations["conv_alice_bob"].messages = [
        message(f"unarchived_{index}") for index in range(4)
    ]
    state.conversations["archive_scope_visible"] = ConversationRecord(
        conversation_id="archive_scope_visible",
        participant_user_ids=["u_alice", "u_bob"],
        title="Archived scope fixture",
        messages=[
            message("archive_first"),
            message("archive_second", text="archive-scope Unicode café 中文"),
            message("archive_hidden"),
            message("archive_deleted", deleted=True),
            message(
                "archive_scheduled",
                scheduled=True,
                scheduled_at_ms=int(time.time() * 1000) + 86400000,
            ),
        ],
    )
    state.conversations["archive_scope_private"] = ConversationRecord(
        conversation_id="archive_scope_private",
        participant_user_ids=["u_bob"],
        messages=[message("archive_private")],
    )
    state.conversations["archive_scope_cleared"] = ConversationRecord(
        conversation_id="archive_scope_cleared",
        participant_user_ids=["u_alice", "u_bob"],
        messages=[message("archive_cleared")],
    )
    state.history_views[("u_alice", "archive_scope_visible")] = ConversationHistoryView(
        "u_alice", "archive_scope_visible", 1, False, {"archive_hidden"}
    )
    state.history_views[("u_alice", "archive_scope_cleared")] = ConversationHistoryView(
        "u_alice", "archive_scope_cleared", 1, True, {"archive_cleared"}
    )
    state.archived_conversations["u_alice"] = {
        "archive_scope_visible",
        "archive_scope_private",
        "archive_scope_cleared",
    }
    state.archived_conversations["u_bob"] = {"conv_alice_bob"}


def verify_unconfirmed_scope(binary: Path) -> int:
    app = ServerApplication()
    seed_archive_search_fixture(app.state)
    dispatch = app.dispatch
    cases = 0
    for marker in (None, False, "true", 1):
        observed = []

        def old_decoder(message, *, business_replies=None, marker=marker, observed=observed):
            forwarded = dict(message)
            forwarded["payload"] = dict(message.get("payload", {}))
            scoped = forwarded["payload"].pop("archived_only", None) is True
            response = dispatch(forwarded, business_replies=business_replies)
            if scoped:
                observed.append(True)
                if marker is not None:
                    response["payload"]["archived_only"] = marker
            return response

        with patch.object(app, "dispatch", old_decoder), local_server(app) as address:
            result = subprocess.run(
                [str(binary.resolve()), address[0], str(address[1]), "unconfirmed"],
                cwd=REPO,
                capture_output=True,
                text=True,
                timeout=20,
                check=False,
            )
            assert result.returncode == 0 and observed, result.stderr
        cases += 1
    return cases


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", required=True, type=Path)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    if not args.binary.is_file():
        parser.error("The selected archive_search_test executable is missing")
    checks = []
    with tempfile.TemporaryDirectory(prefix="archive-search-scope-") as temporary:
        directory = Path(temporary)
        app = ServerApplication(db_file=str(directory / "fixture.sqlite"))
        seed_archive_search_fixture(app.state)
        app.state.save_runtime_state()
        del app
        process_ids = []
        for phase in ("initial", "restarted"):
            with process_server(directory) as (address, process_id):
                process_ids.append(process_id)
                result = subprocess.run(
                    [str(args.binary.resolve()), address[0], str(address[1])],
                    cwd=REPO,
                    capture_output=True,
                    text=True,
                    timeout=25,
                    check=False,
                )
                print(result.stdout, end="")
                if result.stderr:
                    print(result.stderr, end="", file=sys.stderr)
                assert result.returncode == 0, (
                    "The actual SDK archive-search probe failed"
                )
                checks.append({"phase": phase, "return_code": result.returncode})
                with Peer(address) as alice:
                    alice.login("alice")
                    for value in (None, 0, 1, "false", [], {}):
                        response = alice.request(
                            MessageType.MESSAGE_SEARCH_REQUEST,
                            {
                                "query": "archive-scope",
                                "archived_only": value,
                            },
                        )
                        assert (
                            response["type"] == "error"
                            and response["payload"]["code"] == "invalid_input_payload"
                        )
        assert process_ids[0] != process_ids[1], "The service process was not replaced"
        restored = InMemoryState(
            db_file=str(directory / "fixture.sqlite"), seed_defaults=False
        )
        assert "archive_scope_visible" in restored.archived_conversations["u_alice"]
        assert restored.archived_conversations["u_bob"] == {"conv_alice_bob"}
        assert restored.history_views[
            ("u_alice", "archive_scope_visible")
        ].hidden_message_ids == {"archive_hidden"}
        assert len(restored.conversations["archive_scope_visible"].messages) == 5
    unconfirmed_cases = verify_unconfirmed_scope(args.binary)
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=False)
        (args.evidence_dir / "result.json").write_text(
            json.dumps(
                {
                    "checks": checks,
                    "service_process_replaced": True,
                    "sqlite_reload": True,
                    "strict_invalid_values": 6,
                    "unconfirmed_scope_cases": unconfirmed_cases,
                    "boundary": "Filtered SDK/service pages, not native UI acceptance",
                },
                indent=2,
            )
            + "\n",
            encoding="utf-8",
        )
    print(
        "[ok] Actual SDK archive pages, actor/history boundaries, strict scope and service-process/SQLite restart"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

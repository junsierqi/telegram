"""Verify durable reaction toggles, failed-save rollback and recipient events over TCP."""
from __future__ import annotations

from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
from pathlib import Path
import sys
import tempfile
import threading
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType

CONVERSATION = "conv_alice_bob"


def verify(**storage) -> None:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        sent = alice.request(MessageType.MESSAGE_SEND, {
            "conversation_id": CONVERSATION, "text": "Owned durable reaction workflow",
        })
        assert sent["type"] == "message_deliver"
        message_id = sent["payload"]["message_id"]
        payload = {"conversation_id": CONVERSATION, "message_id": message_id, "emoji": "+1"}

        def current():
            return app.state.conversations[CONVERSATION]

        def message():
            return next(item for item in current().messages if item["message_id"] == message_id)

        def stored():
            return ServerApplication(**storage).state.conversations[CONVERSATION]

        def flush(peer: Peer) -> list[dict]:
            response = peer.request(MessageType.NOTIFICATION_RULES_GET_REQUEST, {})
            assert response["type"] == "notification_rules_response"
            events = [item for item in peer.pending if item["type"] == "message_reaction_updated"
                      and item["payload"]["message_id"] == message_id]
            peer.pending.clear()
            return events

        def toggle(peer: Peer, emoji: str = "+1") -> dict:
            response = peer.request(MessageType.MESSAGE_REACTION, {**payload, "emoji": emoji})
            assert response["type"] == "message_reaction_updated", response
            assert response["payload"]["actor_user_id"] == peer.actor
            assert response["payload"]["message_id"] == message_id
            return response["payload"]

        toggle(bob)
        toggle(bob, "heart")
        assert message()["reactions"] == {"+1": ["u_bob"], "heart": ["u_bob"]}
        flush(alice)
        flush(bob)
        for removing in (False, True):
            before = deepcopy(current())
            durable_before = deepcopy(stored())
            calls = []

            def fail_changed_state():
                assert current() != before, "Failure fixture ran before the reaction mutation"
                calls.append(True)
                raise OSError("Owned reaction persistence failure")

            with patch.object(app.state, "save_runtime_state", side_effect=fail_changed_state):
                failed = alice.request(MessageType.MESSAGE_REACTION, payload)
            assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"
            assert calls == [True], "Failed toggle retried or skipped actual persistence"
            assert current() == before, "Failed add/remove leaked memory, change cursor or log"
            assert stored() == durable_before, "Failed add/remove changed durable conversation"
            assert not flush(bob), "Failed reaction reached another device"
            retried = toggle(alice)
            expected = {"+1": ["u_bob"] if removing else ["u_alice", "u_bob"], "heart": ["u_bob"]}
            assert message()["reactions"] == expected, "Retry inverted the failed user intent"
            assert current().change_seq == before.change_seq + 1
            events = flush(bob)
            assert len(events) == 1 and events[0]["payload"] == retried
            reloaded = stored()
            assert reloaded.messages == current().messages
            assert (reloaded.change_seq, reloaded.changes) == (current().change_seq, current().changes)
        toggle(bob)
        toggle(bob, "heart")
        assert message()["reactions"] == {}, "Successful last reaction removal retained an empty member list"
        flush(alice)
        flush(bob)

        # Independent real connections race adds/removals on the same nested emoji list.
        sequence = current().change_seq
        with ThreadPoolExecutor(max_workers=2) as workers:
            for _ in range(4):
                for expected in (["u_alice", "u_bob"], []):
                    barrier = threading.Barrier(2)

                    def concurrent(peer: Peer):
                        barrier.wait(timeout=10)
                        return toggle(peer, "concurrent")

                    jobs = [workers.submit(concurrent, peer) for peer in (alice, bob)]
                    for job in jobs:
                        job.result(timeout=20)
                    assert message()["reactions"].get("concurrent", []) == expected
        assert current().change_seq == sequence + 16, "Concurrent toggles lost or duplicated change versions"
        assert stored().messages == current().messages
        flush(alice)
        flush(bob)

        before = deepcopy(current())
        for emoji in ("", " " * 3, "x" * 17):
            rejected = alice.request(MessageType.MESSAGE_REACTION, {**payload, "emoji": emoji})
            assert rejected["type"] == "error" and rejected["payload"]["code"] == "empty_message"
        rejected = alice.request(MessageType.MESSAGE_REACTION, {**payload, "message_id": "missing-message"})
        assert rejected["type"] == "error" and rejected["payload"]["code"] == "unknown_message"
        assert current() == before and not flush(bob), "Rejected reaction mutated or emitted state"

        owned = alice.request(MessageType.CONVERSATION_CREATE, {
            "title": "Owned reaction permissions", "peer_kind": "channel", "participant_user_ids": [],
        })
        assert owned["type"] == "conversation_updated"
        private_id = owned["payload"]["conversation_id"]
        posted = alice.request(MessageType.MESSAGE_SEND, {"conversation_id": private_id, "text": "Owned post"})
        assert posted["type"] == "message_deliver"
        denied = bob.request(MessageType.MESSAGE_REACTION, {
            "conversation_id": private_id, "message_id": posted["payload"]["message_id"], "emoji": "+1",
        })
        assert denied["type"] == "error" and denied["payload"]["code"] == "conversation_access_denied"
        deleted = alice.request(MessageType.MESSAGE_DELETE, {
            "conversation_id": CONVERSATION, "message_id": message_id,
        })
        assert deleted["type"] == "message_deleted"
        rejected = alice.request(MessageType.MESSAGE_REACTION, payload)
        assert rejected["type"] == "error" and rejected["payload"]["code"] == "message_already_deleted"
        assert message()["reactions"] == {}
        assert stored().messages == current().messages
    print("[ok] actual TCP reaction add/remove rollback, no fanout, retry, concurrency and reload")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="telegram-message-reactions-") as temporary:
        root = Path(temporary)
        for label, key, suffix in (("JSON", "state_file", ".json"), ("SQLite", "db_file", ".sqlite3")):
            verify(**{key: str(root / ("reactions" + suffix))})
            print("[ok]", label, "reaction durable transaction")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

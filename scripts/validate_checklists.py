"""Exercise native checklist requests against a disposable TCP service."""
from __future__ import annotations

import sys
import tempfile
import time
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(**storage):
    app = ServerApplication(**storage)
    app.state.account_features["u_alice"] = {"premium": True}
    app.state.save_runtime_state()
    chat = "conv_alice_bob"
    form = {"conversation_id": chat, "title": "Release checklist", "tasks": ["Build", "Test"],
            "allow_mark": True, "allow_add": False}
    create, get, update = (MessageType.CHECKLIST_CREATE_REQUEST, MessageType.CHECKLIST_GET_REQUEST,
                           MessageType.CHECKLIST_UPDATE_REQUEST)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert bob.request(create, form)["payload"]["code"] == "conversation_permission_denied"
        assert alice.request(create, {**form, "title": " " * 33 + "x"})["payload"]["code"] == "invalid_input_payload"
        created = alice.request(create, form)["payload"]
        address = {"conversation_id": chat, "message_id": created["message_id"]}
        initial = bob.request(get, address)["payload"]["checklist"]
        assert initial["revision"] == 1 and len(initial["tasks"]) == 2
        assert any(frame["type"] == "message_deliver" and frame["payload"]["message_id"] == address["message_id"]
                   for frame in bob.pending)
        add = {**address, "revision": 1, "new_task": "Review"}
        assert bob.request(update, add)["payload"]["code"] == "conversation_permission_denied"
        mark = {**address, "revision": 1, "task_id": 1, "done": True}
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("write failed")):
            assert bob.request(update, mark)["type"] == "error"
        restored = alice.request(get, address)["payload"]["checklist"]
        assert restored == initial
        checked = bob.request(update, mark)["payload"]["checklist"]
        assert checked["revision"] == 2 and checked["tasks"][0]["done_by"] == "u_bob"
        assert alice.request(update, add)["payload"]["code"] == "checklist_conflict"
        assert any(frame["type"] == "checklist_updated" and frame["payload"]["checklist"]["revision"] == 2
                   for frame in alice.pending)
        appended = alice.request(update, {**add, "revision": 2})["payload"]["checklist"]
        assert [task["task_id"] for task in appended["tasks"]] == [1, 2, 3]
        assert appended["revision"] == 3 and appended["tasks"][2]["text"] == "Review"
        scheduled = alice.request(create, {**form, "title": "Scheduled checklist",
                                  "silent": True, "scheduled_at_ms": int(time.time() * 1000) + 120_000})["payload"]
        queued = {"conversation_id": chat, "message_id": scheduled["message_id"]}
        assert scheduled["scheduled"] and scheduled["silent"]
        assert bob.request(get, queued)["payload"]["code"] == "unknown_message"

    reloaded = ServerApplication(**storage)
    with local_server(reloaded) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert bob.request(get, address)["payload"]["checklist"] == appended
        sent = reloaded.chat_service.send_scheduled_now(chat, queued["message_id"], "u_alice")
        assert sent.silent and sent.checklist.tasks[1].text == "Test"
        assert bob.request(get, queued)["payload"]["checklist"]["tasks"][0]["text"] == "Build"
        assert any(frame["type"] == "message_deliver" and frame["payload"]["message_id"] == queued["message_id"]
                   and frame["payload"]["checklist"]["tasks"][1]["text"] == "Test" for frame in bob.pending)
        reloaded.chat_service.update_conversation_history(chat, "u_bob", False, False)
        assert bob.request(get, address)["payload"]["code"] == "unknown_message"


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="telegram-checklists-") as directory:
        verify(db_file=str(Path(directory) / "checklists.sqlite"))
        print("[ok ] SQLite checklist creation, permissions, revisions, rollback, collaboration, scheduling and restart")
        verify(state_file=str(Path(directory) / "checklists.json"))
        print("[ok ] JSON checklist creation, permissions, revisions, rollback, collaboration, scheduling and restart")

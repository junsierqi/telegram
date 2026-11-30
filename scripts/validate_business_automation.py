"""Exercise stored Business automation and real deliveries over TCP."""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import time
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.services.business_automation import DAY_MS


def verify(**storage):
    app = ServerApplication(**storage)
    app.state.account_features["u_alice"] = {"premium": True}
    get = MessageType.BUSINESS_AUTOMATION_GET_REQUEST
    update = MessageType.BUSINESS_AUTOMATION_UPDATE_REQUEST
    shortcut = MessageType.QUICK_REPLY_UPDATE_REQUEST
    send = MessageType.MESSAGE_SEND
    target = {"conversation_id": "conv_alice_bob"}
    hello_id = "local:00000000-0000-4000-a000-000000000071"
    away_id = "local:00000000-0000-4000-a000-000000000072"
    formatting = {"spans": [{"offset": 0, "length": 5, "tags": "**"}], "blocks": []}
    now = int(time.time() * 1000)
    app.state.conversations[target["conversation_id"]].messages.clear()
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as companion:
        alice.login("alice")
        bob.login("bob")
        companion.login("alice")
        greeting = {"kind": "greeting"}
        away = {"kind": "away"}
        initial = alice.request(get, greeting)["payload"]
        rule = {**initial["rule"], "enabled": True, "template_id": hello_id, "all_except": False,
                "include_users": ["u_bob"]}
        request = {**greeting, "revision": 0, "rule": rule}
        error(bob, update, request, "conversation_permission_denied")
        error(alice, update, request, "quick_reply_not_found")
        for identifier, name, content in ((hello_id, "hello", "Hello customer"), (away_id, "away", "Away today")):
            alice.request(shortcut, {"operation": "create", "id": identifier, "revision": 1, "name": name, "text": content,
                                     "formatting": formatting})
        error(alice, update, {**request, "rule": {**rule, "days": 2}}, "invalid_input_payload")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("test disk failure")):
            error(alice, update, request, "unknown")
        assert alice.request(get, greeting)["payload"] == initial
        saved = alice.request(update, request)["payload"]
        assert saved["revision"] == 1 and saved["template_available"]
        assert companion.request(get, greeting)["payload"] == saved
        assert any(frame["type"] == "business_automation_changed" and frame["payload"] == saved for frame in companion.pending)
        error(companion, update, request, "business_automation_conflict")
        assert bob.request(get, greeting)["payload"]["rule"]["template_id"] == ""

        def transcripts():
            return list(app.state.conversations[target["conversation_id"]].messages)

        with patch.object(app.chat_service, "_now_ms", return_value=now):
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("test disk failure")):
                error(bob, send, {**target, "text": "Failed before commit"}, "unknown")
            assert transcripts() == []
            sent = bob.request(send, {**target, "text": "First question"})["payload"]
        rows = transcripts()
        assert [item["text"] for item in rows] == ["First question", "Hello customer"]
        assert rows[-1]["business_reply"] == "greeting"
        assert not any(frame["type"] == "message_deliver" for frame in bob.pending)
        assert alice.expect_delivery(sent["message_id"])["text"] == "First question"
        assert alice.expect_delivery(rows[-1]["message_id"])["text"] == "Hello customer"
        delivered = bob.expect_delivery(rows[-1]["message_id"])
        assert delivered["sender_user_id"] == "u_alice" and delivered["formatting"] == formatting

        with patch.object(app.chat_service, "_now_ms", return_value=now + 60_000):
            bob.request(send, {**target, "text": "Follow-up"})
        assert len(transcripts()) == 3
        away_initial = alice.request(get, away)["payload"]
        away_rule = {**away_initial["rule"], "enabled": True, "template_id": away_id,
                     "offline_only": True, "schedule": "custom", "from_ms": now + 120_000,
                     "until_ms": now + 3 * DAY_MS}
        away_request = {**away, "revision": 0, "rule": away_rule}
        error(alice, update, {**away_request, "rule": {**away_rule, "schedule": "outside_hours"}}, "invalid_input_payload")
        assert alice.request(update, away_request)["payload"]["revision"] == 1
        with patch.object(app.chat_service, "_now_ms", return_value=now + 180_000):
            bob.request(send, {**target, "text": "While the business is online"})
        assert len(transcripts()) == 4
        with patch.object(app.chat_service, "_is_online", return_value=False):
            with patch.object(app.chat_service, "_now_ms", return_value=now + 240_000):
                scheduled = bob.request(send, {**target, "text": "Scheduled question",
                                                "scheduled_at_ms": now + 300_000})["payload"]
                assert scheduled["scheduled"] and len(transcripts()) == 5
                bob.request(MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST,
                            {**target, "message_id": scheduled["message_id"]})
                away_message = transcripts()[-1]
                assert away_message["business_reply"] == "away" and away_message["text"] == "Away today"
                assert alice.expect_delivery(away_message["message_id"])["text"] == "Away today"
                bob.request(send, {**target, "text": "Do not send a second away reply today"})
        assert len(transcripts()) == 7

    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert alice.request(get, greeting)["payload"] == saved
        with patch.object(app.chat_service, "_is_online", return_value=False):
            with patch.object(app.chat_service, "_now_ms", return_value=now + 600_000):
                bob.request(send, {**target, "text": "Restart retains the away cooldown"})
                assert len(app.state.conversations[target["conversation_id"]].messages) == 8
            with patch.object(app.chat_service, "_now_ms", return_value=now + 2 * DAY_MS):
                bob.request(send, {**target, "text": "Allowed again tomorrow"})
                assert app.state.conversations[target["conversation_id"]].messages[-1]["business_reply"] == "away"
        alice.request(shortcut, {"operation": "delete", "id": away_id, "revision": 2})
        assert not alice.request(get, away)["payload"]["template_available"]
        assert app.account_lifecycle_service.delete("u_bob", password="bob_pw")
        after = alice.request(get, greeting)["payload"]
        assert after["revision"] == 2 and after["rule"]["include_users"] == []


if __name__ == "__main__":
    with TemporaryDirectory(prefix="business-automation-") as tmp:
        verify(db_file=str(Path(tmp) / "automation.sqlite"))
        verify(state_file=str(Path(tmp) / "automation.json"))
    print("[ok] SQLite and JSON business automation, recipient settings, atomic replies, cooldown and restart")

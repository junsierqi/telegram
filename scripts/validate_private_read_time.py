"""Check timestamp accounting and disclosure on the real private chat protocol."""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import time
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server, send
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.services.chat import PRIVATE_READ_TIME_WINDOW_MS


def verify(**storage):
    clock = [time.time()]
    options = {**storage, "clock": lambda: clock[0]}
    app = ServerApplication(**options)
    app.auth_service.register(username="charlie", password="charlie_pw",
                              display_name="Stranger", device_id="private-read-time-fixture")
    get = MessageType.PRIVATE_READ_TIME_REQUEST
    update = MessageType.PRESENCE_PRIVACY_UPDATE_REQUEST
    unavailable = {"state": "unavailable", "read_at_ms": 0}
    hidden = {"state": "hidden", "read_at_ms": 0}

    def locator(message):
        return {"conversation_id": "conv_alice_bob", "message_id": message["message_id"]}

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as charlie:
        alice.login("alice")
        bob.login("bob")
        charlie.login("charlie")
        first_message = send(alice, "First receipt")
        second_message = send(alice, "Second receipt")
        first, second = locator(first_message), locator(second_message)
        clock[0] = max(clock[0], first_message["created_at_ms"] / 1000,
                       second_message["created_at_ms"] / 1000)
        assert alice.request(get, first)["payload"] == unavailable
        assert charlie.request(get, first)["type"] == "error"
        assert bob.request(get, first)["payload"] == unavailable
        clock[0] += 2
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("disk")):
            error(bob, MessageType.MESSAGE_READ, second, "unknown")
        assert alice.request(get, first)["payload"] == unavailable
        assert "u_bob" not in app.state.conversations["conv_alice_bob"].read_markers
        read_at = int(clock[0] * 1000)
        assert bob.request(MessageType.MESSAGE_READ, second)["payload"]["last_read_message_id"] == second["message_id"]
        visible = {"state": "available", "read_at_ms": read_at}
        assert alice.request(get, first)["payload"] == visible
        assert alice.request(get, second)["payload"] == visible
        update_push = next(e for e in reversed(alice.pending) if e["type"] == "message_read_update")
        assert "read_at_ms" not in update_push["payload"] and update_push["payload"]["last_read_message_id"] == second["message_id"]
        clock[0] += 2
        bob.request(MessageType.MESSAGE_READ, first)
        assert alice.request(get, first)["payload"] == visible

        bob.request(update, {"revision": 0, "audience": "nobody"})
        assert alice.request(get, first)["payload"] == visible
        error(bob, update, {"revision": 1, "audience": "nobody", "hide_read_time": "true"}, "invalid_input_payload")
        bob.request(update, {"revision": 1, "audience": "nobody", "hide_read_time": True})
        assert alice.request(get, first)["payload"] == hidden
        app.state.account_features[alice.actor] = {"premium": True}
        assert alice.request(get, first)["payload"] == hidden
        app.state.account_features[alice.actor] = {}
        bob.request(update, {"revision": 2, "audience": "nobody", "always": [alice.actor], "hide_read_time": True})
        assert alice.request(get, first)["payload"] == visible
        alice.request(update, {"revision": 0, "audience": "nobody", "hide_read_time": True})
        assert alice.request(get, first)["payload"] == hidden
        app.state.account_features[alice.actor] = {"premium": True}
        assert alice.request(get, first)["payload"] == visible
        alice.request(update, {"revision": 1, "audience": "everybody", "hide_read_time": False})
        bob.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": alice.actor})
        assert alice.request(get, first)["payload"] == hidden
        bob.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": alice.actor})
    app = ServerApplication(**options)
    with local_server(app) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        assert alice.request(get, first)["payload"] == visible
        clock[0] += PRIVATE_READ_TIME_WINDOW_MS / 1000
        assert alice.request(get, first)["payload"] == unavailable


if __name__ == "__main__":
    with TemporaryDirectory(prefix="read-time-") as tmp:
        verify(db_file=str(Path(tmp) / "read-time.sqlite"))
        verify(state_file=str(Path(tmp) / "read-time.json"))
    print("[ok] exact read times, read marks, rollback, private visibility, expiry and restart")

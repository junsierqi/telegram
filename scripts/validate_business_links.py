"""Verify Business link lifecycle and access through the TCP service."""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(**storage):
    app = ServerApplication(**storage)
    app.state.account_features["u_alice"] = {"premium": True}
    get = MessageType.BUSINESS_LINKS_GET_REQUEST
    mutate = MessageType.BUSINESS_LINK_MUTATE_REQUEST
    resolve = MessageType.BUSINESS_LINK_RESOLVE_REQUEST
    formatting = {"spans": [{"offset": 2, "length": 5, "tags": "**"}], "blocks": []}
    create = {"operation": "create", "revision": 0, "title": "Business inquiry", "text": "👋Hello there",
              "formatting": formatting}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as second:
        alice.login("alice")
        bob.login("bob")
        second.login("alice")
        error(bob, mutate, create, "conversation_permission_denied")
        error(alice, mutate, {**create, "formatting": {"spans": [{"offset": 1, "length": 2, "tags": "**"}]}},
              "invalid_input_payload")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("write failure")):
            error(alice, mutate, create, "unknown")
        assert alice.request(get, {})["payload"]["links"] == []
        saved = alice.request(mutate, create)["payload"]
        link, = saved["links"]
        assert saved["revision"] == 1 and link["title"] == create["title"] and link["formatting"] == formatting
        assert link["url"] == "telegram-like://business/" + link["id"] and link["clicks"] == 0
        assert second.request(get, {})["payload"] == saved
        assert any(event["type"] == "business_links_changed" and event["payload"] == saved for event in second.pending)
        error(second, mutate, create, "business_link_conflict")
        assert bob.request(get, {})["payload"]["links"] == []
        target = {"id": link["id"]}
        error(bob, resolve, {"id": "not a link"}, "business_link_missing")
        alice.request(resolve, target)
        assert alice.request(get, {})["payload"]["links"][0]["clicks"] == 0
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("write failure")):
            error(bob, resolve, target, "unknown")
        assert bob.request(resolve, target)["payload"] == {
            "target_user_id": "u_alice", "text": create["text"], "formatting": formatting,
        }
        assert alice.request(get, {})["payload"]["links"][0]["clicks"] == 1
        assert alice.request(get, {})["payload"]["revision"] == 1
        app.block_mute_service.block("u_alice", "u_bob")
        error(bob, resolve, target, "business_link_missing")
        app.block_mute_service.unblock("u_alice", "u_bob")
        app.state.account_features["u_bob"] = {"premium": True}
        error(bob, mutate, {**target, "operation": "delete", "revision": 0}, "business_link_missing")
        updated = alice.request(mutate, {**create, **target, "operation": "update", "revision": 1,
                                        "title": "Edited inquiry"})["payload"]
        assert updated["revision"] == 2 and updated["links"][0]["clicks"] == 1
        latest = alice.request(mutate, {**create, "revision": 2, "title": "Newest"})["payload"]
        assert [row["title"] for row in latest["links"]] == ["Newest", "Edited inquiry"]
    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert alice.request(get, {})["payload"] == latest
        assert bob.request(resolve, target)["payload"]["text"] == create["text"]
        assert alice.request(mutate, {**target, "operation": "delete", "revision": 3})["payload"]["revision"] == 4
        error(bob, resolve, target, "business_link_missing")
        app.account_lifecycle_service.delete("u_alice", password="alice_pw")
        error(bob, resolve, {"id": latest["links"][0]["id"]}, "business_link_missing")


if __name__ == "__main__":
    with TemporaryDirectory(prefix="business-links-") as tmp:
        verify(db_file=str(Path(tmp) / "links.sqlite"))
        verify(state_file=str(Path(tmp) / "links.json"))
    print("[ok] SQLite and JSON Business links, owner scope, formatting, click rollback, revocation and restart")

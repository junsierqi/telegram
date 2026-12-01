"""Exercise account-owned GIF copies, authorization and durable state over TCP."""
from __future__ import annotations

import base64
import json
from pathlib import Path
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType, make_envelope
from server.server.services.attachment_store import AttachmentBlobStore


GIF = base64.b64decode("R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7")
QUERY = MessageType.GIF_CATALOG_REQUEST
ITEM = MessageType.GIF_CATALOG_ITEM_REQUEST
SAVE = MessageType.GIF_LIBRARY_UPDATE_REQUEST
FETCH = MessageType.ATTACHMENT_FETCH_REQUEST


def query(peer: Peer, text: str = "", offset: str = "") -> dict:
    response = peer.request(QUERY, {"actor": peer.actor, "query": text, "offset": offset})
    assert response["type"] == "gif_catalog_response", response["payload"]
    return response["payload"]


def action(peer: Peer, snapshot: dict, identifier: str, enabled: bool) -> dict:
    return {"actor": peer.actor, "scope": snapshot["scope"], "revision": snapshot["revision"],
            "id": identifier, "saved": enabled}


def publish(peer: Peer, filename: str = "cat.gif") -> str:
    response = peer.request(MessageType.MESSAGE_SEND_ATTACHMENT, {
        "conversation_id": "conv_alice_bob", "caption": filename, "filename": filename,
        "mime_type": "image/gif", "content_b64": base64.b64encode(GIF).decode(), "size_bytes": len(GIF),
    })
    assert response["type"] == "message_deliver", response["payload"]
    return response["payload"]["attachment_id"]


def verify(attachment_dir: str, **storage: str) -> None:
    app = ServerApplication(attachment_dir=attachment_dir, **storage)
    app.rate_limiter.configure("message_send_attachment", rate=1000.0, burst=1000)
    app.auth_service.register(username="gif_outsider", password="gif_outsider_pw",
                              display_name="GIF outsider", device_id="gif-outsider")
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as outsider:
        alice.login("alice")
        bob.login("bob")
        outsider.login("gif_outsider")
        initial = query(alice)
        assert initial["revision"] == 1 and initial["items"] == [] and initial["next_offset"] == ""
        error(alice, QUERY, {"actor": "u_bob"}, "session_actor_mismatch")
        alice.sequence += 1
        invalid_unicode = app.dispatch({
            **make_envelope(QUERY, correlation_id="gif-invalid-unicode", session_id=alice.credential,
                            actor_user_id=alice.actor, sequence=alice.sequence),
            "payload": {"actor": "u_alice", "query": "\ud800"},
        })
        assert invalid_unicode["type"] == "error"
        assert invalid_unicode["payload"]["code"] == "invalid_input_payload"
        error(alice, QUERY, {"actor": "u_alice", "query": "\U0001f600" * 1025}, "invalid_input_payload")
        original = publish(bob)
        source = query(alice, "cat")["items"]
        assert len(source) == 1 and source[0]["id"] == original and not source[0]["saved"]
        assert query(outsider, "cat")["items"] == []
        lookup = alice.request(ITEM, action(alice, initial, original, True))
        assert lookup["type"] == "gif_catalog_item_response" and lookup["payload"]["items"] == source
        error(alice, SAVE, {**action(alice, initial, original, True), "revision": True}, "gif_library_conflict")
        error(alice, SAVE, {**action(alice, initial, original, True), "saved": "yes"}, "invalid_input_payload")
        error(alice, SAVE, {**action(alice, initial, original, True), "scope": "another-account"}, "gif_library_conflict")
        error(outsider, SAVE, action(outsider, query(outsider), original, True), "unknown_attachment")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failure")):
            error(alice, SAVE, action(alice, initial, original, True), "unknown")
        assert query(alice) == initial and not list(Path(attachment_dir).glob("saved_gif_*.bin"))
        saved = alice.request(SAVE, action(alice, initial, original, True))
        assert saved["type"] == "gif_library_update_response" and saved["payload"]["revision"] == 2
        library = query(alice)
        assert len(library["items"]) == 1 and library["items"][0]["saved"]
        selected = library["items"][0]
        copied_id = selected["attachment_id"]
        assert copied_id != original and selected["id"] == copied_id
        copy = alice.request(FETCH, {"attachment_id": copied_id})
        assert copy["type"] == "attachment_fetch_response" and base64.b64decode(copy["payload"]["content_b64"]) == GIF
        assert copy["payload"]["uploader_user_id"] == "u_alice"
        exported = app.account_lifecycle_service.export("u_alice")["saved_gifs"]
        assert len(exported) == 1 and exported[0]["id"] == copied_id
        assert exported[0]["sha256"] and not {"storage_key", "content_b64"} & exported[0].keys()
        assert app.account_lifecycle_service.export("u_bob")["saved_gifs"] == []
        archive = alice.request(MessageType.ACCOUNT_ARCHIVE_INDEX_REQUEST, {
            "after_chat_id": "", "include_chats": False, "sections": ["other"],
        })
        assert archive["type"] == "account_archive_index_response", archive["payload"]
        metadata = json.loads(archive["payload"]["metadata_json"])
        assert metadata["saved_gifs"] == exported
        assert query(bob)["items"] == []
        error(bob, FETCH, {"attachment_id": copied_id}, "unknown_attachment")
        error(outsider, FETCH, {"attachment_id": copied_id}, "unknown_attachment")
        error(alice, SAVE, action(alice, initial, original, False), "gif_library_conflict")
        duplicate = alice.request(SAVE, action(alice, library, original, True))["payload"]
        assert not duplicate["changed"] and duplicate["revision"] == 2
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failure")):
            error(alice, SAVE, action(alice, library, copied_id, False), "unknown")
        assert query(alice) == library and alice.request(FETCH, {"attachment_id": copied_id})["type"] == "attachment_fetch_response"
        for position in range(32):
            publish(alice, f"page-{position}.gif")
        first = query(alice, "page-")
        assert len(first["items"]) == 30 and first["next_offset"]
        second = query(alice, "page-", first["next_offset"])
        assert len(second["items"]) == 2 and not second["next_offset"]
        assert not {item["id"] for item in first["items"]} & {item["id"] for item in second["items"]}
        error(bob, QUERY, {"actor": "u_bob", "query": "page-", "offset": first["next_offset"]}, "gif_library_conflict")
        error(alice, QUERY, {"actor": "u_alice", "query": "different", "offset": first["next_offset"]}, "gif_library_conflict")
        error(alice, QUERY, {"actor": "u_alice", "query": "page-", "offset": "!bad"}, "gif_library_conflict")
        other_source = first["items"][0]["id"]
        with patch("server.server.services.gif_library.MAX_SAVED_GIFS", 1):
            error(alice, SAVE, action(alice, library, other_source, True), "gif_library_limit")
        # The author can delete a source message without deleting another account's saved copy.
        source_message = next(message for message in app.state.conversations["conv_alice_bob"].messages
                              if message.get("attachment_id") == original)
        app.chat_service.delete_message(conversation_id="conv_alice_bob", actor_user_id="u_bob",
                                        message_id=source_message["message_id"])
        assert query(alice, "cat")["items"] == [selected]
        assert alice.request(FETCH, {"attachment_id": copied_id})["type"] == "attachment_fetch_response"
        key = app.state.gif_libraries["u_alice"].items[0].storage_key
        (Path(attachment_dir) / key).write_bytes(b"fixture corrupted blob")
        error(alice, FETCH, {"attachment_id": copied_id}, "unknown_attachment")
        AttachmentBlobStore(attachment_dir).put(copied_id, GIF)

    restored = ServerApplication(attachment_dir=attachment_dir, **storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert query(alice) == library
        assert alice.request(FETCH, {"attachment_id": copied_id})["type"] == "attachment_fetch_response"
        assert query(bob)["items"] == []
        error(bob, FETCH, {"attachment_id": copied_id}, "unknown_attachment")
        assert alice.request(SAVE, action(alice, library, copied_id, False))["type"] == "gif_library_update_response"
        assert query(alice)["items"] == [] and query(alice)["revision"] == 3
        error(alice, FETCH, {"attachment_id": copied_id}, "unknown_attachment")
        assert not (Path(attachment_dir) / key).exists()
    assert ServerApplication(attachment_dir=attachment_dir, **storage).state.gif_libraries["u_alice"].revision == 3
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        source_id = publish(bob, "account-cleanup.gif")
        for peer in (alice, bob):
            assert peer.request(SAVE, action(peer, query(peer), source_id, True))["type"] == "gif_library_update_response"
        alice_id = query(alice)["items"][0]["id"]
        bob_id = query(bob)["items"][0]["id"]
        alice_key = restored.state.gif_libraries["u_alice"].items[0].storage_key
        bob_key = restored.state.gif_libraries["u_bob"].items[0].storage_key
        with patch.object(restored.state, "save_runtime_state", side_effect=OSError("fixture delete failure")):
            try:
                restored.account_lifecycle_service.delete("u_alice", password="alice_pw")
            except Exception:
                pass
            else:
                raise AssertionError("account deletion did not report its persistence failure")
        assert query(alice)["items"][0]["id"] == alice_id
        assert (Path(attachment_dir) / alice_key).exists()
        restored.account_lifecycle_service.delete("u_alice", password="alice_pw")
        assert "u_alice" not in restored.state.gif_libraries
        assert not (Path(attachment_dir) / alice_key).exists()
        assert (Path(attachment_dir) / bob_key).exists()
        assert bob.request(FETCH, {"attachment_id": bob_id})["type"] == "attachment_fetch_response"
    final = ServerApplication(attachment_dir=attachment_dir, **storage)
    assert "u_alice" not in final.state.gif_libraries
    assert final.state.gif_libraries["u_bob"].items[0].gif_id == bob_id


def check_atomic_blob_replace() -> None:
    with tempfile.TemporaryDirectory(prefix="gif-blob-atomic-") as temporary:
        store = AttachmentBlobStore(temporary)
        key = store.put("original", b"before")
        with patch("server.server.services.attachment_store.os.replace", side_effect=OSError("fixture replace failure")):
            try:
                store.put("original", b"after")
            except OSError:
                pass
            else:
                raise AssertionError("the forced blob replacement failure was ignored")
        assert store.get(key) == b"before" and not list(Path(temporary).glob("*.tmp"))


def check_inline_gif_copy() -> None:
    with tempfile.TemporaryDirectory(prefix="gif-library-inline-") as temporary:
        state_file = str(Path(temporary) / "state.json")
        app = ServerApplication(state_file=state_file)
        with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
            alice.login("alice")
            bob.login("bob")
            original = publish(bob)
            response = alice.request(SAVE, action(alice, query(alice), original, True))
            assert response["type"] == "gif_library_update_response"
            copied_id = query(alice)["items"][0]["id"]
            saved = app.state.gif_libraries["u_alice"].items[0]
            assert saved.content_b64 and not saved.storage_key
        restored = ServerApplication(state_file=state_file)
        with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
            alice.login("alice")
            bob.login("bob")
            response = alice.request(FETCH, {"attachment_id": copied_id})
            assert response["type"] == "attachment_fetch_response"
            assert base64.b64decode(response["payload"]["content_b64"]) == GIF
            error(bob, FETCH, {"attachment_id": copied_id}, "unknown_attachment")


if __name__ == "__main__":
    check_atomic_blob_replace()
    check_inline_gif_copy()
    for mode in ("sqlite", "json"):
        with tempfile.TemporaryDirectory(prefix=f"gif-library-{mode}-") as temporary:
            root = Path(temporary)
            storage = {"db_file": str(root / "state.sqlite")} if mode == "sqlite" else {"state_file": str(root / "state.json")}
            verify(attachment_dir=str(root / "blobs"), **storage)
            print(f"[ok ] {mode} GIF ownership, copies, conflicts, pagination, rollback and restart")

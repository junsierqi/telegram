"""Exercise private template Add to GIFs through the actual account library over TCP."""
from __future__ import annotations

import base64
from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
from pathlib import Path
import sys
import tempfile
import threading
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, drop_first_reply, local_server, process_server
from scripts.validate_gif_library import GIF, FETCH, ITEM, SAVE, action, query
from scripts.validate_recurring_schedule import VIDEO_BASE64
from scripts.validation_media import upload_document
from server.server.app import ServerApplication
from server.server.protocol import MessageType


UPDATE = MessageType.QUICK_REPLY_UPDATE_REQUEST
GET = MessageType.QUICK_REPLY_GET_REQUEST


def create_template(peer: Peer, *, video: bool = False) -> tuple[dict, dict, bytes]:
    contents = base64.b64decode(VIDEO_BASE64) if video else GIF
    source = upload_document(peer, conversation_id="conv_alice_bob",
        filename="private-library.mp4" if video else "private-library.gif",
        mime_type="video/mp4" if video else "image/gif", contents=contents,
        document={"kind": "animation", "width": 16 if video else 1,
                  "height": 16 if video else 1, "duration_ms": 1000 if video else 0})
    created = peer.request(UPDATE, {
        "id": "local:27600000-0000-4000-8000-00000000000" + ("2" if video else "1"),
        "operation": "create", "revision": 1, "name": "private_video" if video else "private_gif",
        "text": "Independent template caption", "gif_id": source["attachment_id"],
    })
    assert created["type"] == "quick_reply_response", created
    reply = created["payload"]
    item = reply["messages"][0]["gif"]
    assert item["id"].startswith("quick_reply_media_") and not item["saved"]
    assert peer.request(MessageType.MESSAGE_DELETE, {
        "conversation_id": "conv_alice_bob", "message_id": source["message_id"],
    })["type"] == "message_deleted"
    return reply, item, contents


def assert_body(peer: Peer, identifier: str, contents: bytes) -> None:
    response = peer.request(FETCH, {"attachment_id": identifier})
    assert response["type"] == "attachment_fetch_response", response
    body = response["payload"]
    assert body["attachment_id"] == identifier and body["size_bytes"] == len(contents)
    assert base64.b64decode(body["content_b64"], validate=True) == contents


def save_private(peer: Peer, reply: dict, item: dict, contents: bytes) -> str:
    initial = query(peer)
    assert item["id"] not in {candidate["id"] for candidate in query(peer, "private-library")["items"]}, \
        "Private sources leaked into search"
    looked_up = peer.request(ITEM, action(peer, initial, item["id"], True))
    assert looked_up["type"] == "gif_catalog_item_response" and looked_up["payload"]["items"] == [item]
    saved = peer.request(SAVE, action(peer, initial, item["id"], True))
    assert saved["type"] == "gif_library_update_response" and saved["payload"]["changed"], saved
    current = query(peer)
    copy = current["items"][0]
    assert current["revision"] == initial["revision"] + 1 and len(current["items"]) == len(initial["items"]) + 1
    assert copy["saved"] and copy["id"].startswith("saved_gif_") and copy["id"] != item["id"]
    assert copy["attachment_id"] == copy["id"]
    for key in ("filename", "mime_type", "document_media"):
        assert copy[key] == item[key]
    assert_body(peer, copy["id"], contents)
    repeated = peer.request(SAVE, action(peer, current, item["id"], True))
    assert repeated["type"] == "gif_library_update_response" and not repeated["payload"]["changed"]
    assert query(peer) == current
    assert peer.request(GET, {"id": reply["id"]})["payload"] == reply
    error(peer, SAVE, action(peer, initial, item["id"], True), "gif_library_conflict")
    return copy["id"]


def remove_template(peer: Peer, reply: dict, item: dict) -> None:
    removed = peer.request(UPDATE, {"id": reply["id"], "revision": reply["revision"], "operation": "delete"})
    assert removed["type"] == "quick_reply_response" and removed["payload"]["deleted"]
    error(peer, FETCH, {"attachment_id": item["id"]}, "unknown_attachment")
    error(peer, ITEM, action(peer, query(peer), item["id"], True), "unknown_attachment")


def verify(*, attachment_dir: str | None = None, **storage: str) -> None:
    app = ServerApplication(attachment_dir=attachment_dir, **storage)
    app.state.account_features["u_alice"] = {"premium": True}
    saved_items = []
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        for video in (False, True):
            reply, item, contents = create_template(alice, video=video)
            initial = query(alice)
            error(bob, ITEM, action(bob, query(bob), item["id"], True), "unknown_attachment")
            error(bob, SAVE, action(bob, query(bob), item["id"], True), "unknown_attachment")
            asset = app.state.account_features[alice.actor]["quick_reply_media"][item["id"]]
            for kind in ("photo", "file"):
                with patch.dict(asset, kind=kind):
                    error(alice, ITEM, action(alice, initial, item["id"], True), "unknown_attachment")
                    error(alice, SAVE, action(alice, initial, item["id"], True), "unknown_attachment")
            with patch.dict(asset, sha256="0" * 64):
                error(alice, SAVE, action(alice, initial, item["id"], True), "unknown_attachment")
            with patch("server.server.services.gif_library.MAX_SAVED_GIFS", len(initial["items"])):
                error(alice, SAVE, action(alice, initial, item["id"], True), "gif_library_limit")
            before = deepcopy(app.state.gif_libraries)
            files = set(Path(attachment_dir).glob("saved_gif_*.bin")) if attachment_dir else set()
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("declared library save fault")):
                error(alice, SAVE, action(alice, initial, item["id"], True), "unknown")
            assert app.state.gif_libraries == before and query(alice) == initial
            assert not attachment_dir or set(Path(attachment_dir).glob("saved_gif_*.bin")) == files
            copy_id = save_private(alice, reply, item, contents)
            error(bob, FETCH, {"attachment_id": copy_id}, "unknown_attachment")
            remove_template(alice, reply, item)
            assert_body(alice, copy_id, contents)
            saved_items.append((copy_id, contents))
    restored = ServerApplication(attachment_dir=attachment_dir, **storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert len(query(alice)["items"]) == 2
        for copy_id, contents in saved_items:
            assert_body(alice, copy_id, contents)
            error(bob, FETCH, {"attachment_id": copy_id}, "unknown_attachment")
        # A new private template can read the saved copy after the original private asset was revoked.
        recreated = alice.request(UPDATE, {
            "id": "local:27600000-0000-4000-8000-000000000003", "operation": "create",
            "revision": 1, "name": "from_saved", "text": "", "gif_id": saved_items[0][0],
        })
        assert recreated["type"] == "quick_reply_response", recreated
        assert_body(alice, recreated["payload"]["messages"][0]["gif"]["id"], saved_items[0][1])


def verify_process_restart() -> None:
    with tempfile.TemporaryDirectory(prefix="template-gif-library-process-") as temporary:
        directory = Path(temporary)
        with process_server(directory, premium_users=("u_alice",)) as (endpoint, old_pid):
            with Peer(endpoint) as alice:
                alice.login("alice")
                reply, item, contents = create_template(alice)
                copy_id = save_private(alice, reply, item, contents)
                remove_template(alice, reply, item)
        with process_server(directory) as (endpoint, new_pid):
            assert old_pid != new_pid
            with Peer(endpoint) as alice, Peer(endpoint) as bob:
                alice.login("alice")
                bob.login("bob")
                assert query(alice)["items"][0]["id"] == copy_id
                assert_body(alice, copy_id, contents)
                error(alice, FETCH, {"attachment_id": item["id"]}, "unknown_attachment")
                error(bob, FETCH, {"attachment_id": copy_id}, "unknown_attachment")
        print(f"[ok ] private GIF library actual service process restart {old_pid}->{new_pid}")


def verify_uncertain_ack_and_source_removal() -> None:
    with tempfile.TemporaryDirectory(prefix="template-gif-library-races-") as temporary:
        app = ServerApplication(db_file=str(Path(temporary) / "state.sqlite"),
                                attachment_dir=str(Path(temporary) / "blobs"))
        app.state.account_features["u_alice"] = {"premium": True}
        armed = threading.Event()
        dropped = []

        def configure(server) -> None:
            nonlocal dropped
            dropped = drop_first_reply(server, lambda frame: (
                armed.is_set() and frame.get("type") == "gif_library_update_response"
                and frame["payload"]["changed"]
            ), "user_id")

        with local_server(app, configure) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as second:
            alice.login("alice")
            second.login("alice")
            reply, item, contents = create_template(alice)
            initial = query(alice)
            armed.set()
            alice.socket.settimeout(0.5)
            try:
                alice.request(SAVE, action(alice, initial, item["id"], True))
            except TimeoutError:
                pass
            else:
                raise AssertionError("The declared lost-ACK fault did not suppress the actual response")
            armed.clear()
            assert dropped == [second.actor]
            current = query(second)
            assert current["revision"] == initial["revision"] + 1 and len(current["items"]) == 1
            copy_id = current["items"][0]["id"]
            repeated = second.request(SAVE, action(second, current, item["id"], True))
            assert not repeated["payload"]["changed"] and query(second) == current
            remove_template(second, reply, item)
            assert_body(second, copy_id, contents)
        # A real template deletion must wait while the independent copy transaction owns the source.
        with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as second:
            alice.login("alice")
            second.login("alice")
            reply, item, contents = create_template(alice, video=True)
            initial = query(alice)
            staged = threading.Event()
            release = threading.Event()
            original_put = app.gif_library._blobs.put

            def blocked_put(identifier: str, body: bytes) -> str:
                if identifier.startswith("saved_gif_"):
                    staged.set()
                    assert release.wait(5), "The owned saved-GIF barrier timed out"
                return original_put(identifier, body)

            with patch.object(app.gif_library._blobs, "put", side_effect=blocked_put), \
                    ThreadPoolExecutor(max_workers=2) as executor:
                saving = executor.submit(alice.request, SAVE, action(alice, initial, item["id"], True))
                try:
                    assert staged.wait(5), "The actual saved-copy transaction did not start"
                    deleting = executor.submit(second.request, UPDATE, {
                        "id": reply["id"], "revision": reply["revision"], "operation": "delete",
                    })
                    try:
                        deleting.result(timeout=0.15)
                    except TimeoutError:
                        pass
                    else:
                        raise AssertionError("Template deletion raced the protected source-copy transaction")
                finally:
                    release.set()
                assert saving.result(timeout=5)["type"] == "gif_library_update_response"
                assert deleting.result(timeout=5)["payload"]["deleted"]
            assert_body(alice, query(alice)["items"][0]["id"], contents)
            error(alice, FETCH, {"attachment_id": item["id"]}, "unknown_attachment")
        print("[ok ] actual lost ACK/current-state retry no-op and concurrent template source removal")


if __name__ == "__main__":
    for mode in ("json", "sqlite", "sqlite-blob"):
        with tempfile.TemporaryDirectory(prefix=f"template-gif-library-{mode}-") as temporary:
            root = Path(temporary)
            storage = {"state_file": str(root / "state.json")} if mode == "json" else {"db_file": str(root / "state.sqlite")}
            verify(attachment_dir=str(root / "blobs") if mode == "sqlite-blob" else None, **storage)
            print(f"[ok ] {mode} private GIF/GIFV ownership/kind/integrity/quota/rollback/repeat/copy/source removal/reload")
    verify_process_restart()
    verify_uncertain_ack_and_source_removal()

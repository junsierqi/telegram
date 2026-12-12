"""Real TCP private template ranges; no file-template UI acceptance claim."""
from __future__ import annotations

import base64
from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
from pathlib import Path
import sys
import tempfile
import threading
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_gif_library import GIF
from scripts.validate_template_photo_uploads import PHOTO, upload_photo
from scripts.validation_media import upload_document
from server.server.app import ServerApplication
from server.server.protocol import MAX_ATTACHMENT_DOWNLOAD_CHUNK_BYTES, MessageType


def chunk(peer: Peer, identifier: str, offset: int = 0, limit: int = 17) -> dict:
    return peer.request(MessageType.ATTACHMENT_FETCH_CHUNK_REQUEST, {
        "attachment_id": identifier, "offset_bytes": offset, "limit_bytes": limit,
    })


def expect_error(response: dict, code: str) -> None:
    assert response["type"] == "error" and response["payload"]["code"] == code, response.get("payload")


def verify_bytes(peer: Peer, asset: dict, contents: bytes) -> None:
    for offset, limit in ((0, 1), (1, 2), (2, 7), (5, 17), (len(contents) - 1, 17),
                          (len(contents), 1), (0, MAX_ATTACHMENT_DOWNLOAD_CHUNK_BYTES)):
        response = chunk(peer, asset["id"], offset, limit)
        assert response["type"] == "attachment_fetch_chunk_response", response.get("payload")
        payload = response["payload"]
        expected = contents[offset:offset + limit]
        assert payload == {
            "attachment_id": asset["id"], "conversation_id": "", "uploader_user_id": peer.actor,
            "filename": asset["filename"], "mime_type": asset["mime_type"],
            "size_bytes": len(contents), "offset_bytes": offset,
            "complete": offset + len(expected) == len(contents),
            "content_b64": base64.b64encode(expected).decode("ascii"),
        }, payload


def verify_corruption(app: ServerApplication, alice: Peer, asset: dict, contents: bytes) -> None:
    stored = app.state.account_features[alice.actor]["quick_reply_media"][asset["id"]]
    original = deepcopy(stored)
    path = None
    if stored["storage_key"]:
        path = app.quick_reply_media._blobs._root_dir / stored["storage_key"]
    try:
        for invalid in (None, True, -1, "wrong"):
            stored["size_bytes"] = invalid
            expect_error(chunk(alice, asset["id"]), "unknown_attachment")
        stored.update(original)
        if path is not None:
            path.write_bytes(contents[:3])
            expect_error(chunk(alice, asset["id"]), "unknown_attachment")
            path.unlink()
            expect_error(chunk(alice, asset["id"]), "unknown_attachment")
        else:
            for encoded in ("!" * len(stored["content_b64"]), stored["content_b64"][:-4]):
                stored["content_b64"] = encoded
                expect_error(chunk(alice, asset["id"]), "unknown_attachment")
        damaged = bytes([contents[0] ^ 1]) + contents[1:]
        if path is not None:
            path.write_bytes(damaged)
        else:
            stored["content_b64"] = base64.b64encode(damaged).decode("ascii")
        # A bounded range is not a whole-object hash proof. The old verified
        # full read must still reject equal-size corruption.
        response = chunk(alice, asset["id"])
        assert response["type"] == "attachment_fetch_chunk_response", response
        assert base64.b64decode(response["payload"]["content_b64"]) == damaged[:17]
        expect_error(alice.request(MessageType.ATTACHMENT_FETCH_REQUEST,
            {"attachment_id": asset["id"]}), "unknown_attachment")
    finally:
        stored.clear()
        stored.update(original)
        if path is not None:
            path.write_bytes(contents)
    verify_bytes(alice, asset, contents)


def verify(**storage: str) -> None:
    from scripts.validate_template_file_uploads import CONTENTS, upload_file

    app = ServerApplication(**storage)
    app.state.account_features["u_alice"] = {"premium": True}
    mutation = {"id": "local:27000000-0000-4000-8000-000000000003",
                "operation": "create", "revision": 1, "name": "private_ranges", "text": ""}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        photo_reply = upload_photo(alice, mutation, "range.photo")
        photo = photo_reply["messages"][0]["photo"]
        source = upload_document(alice, conversation_id="conv_alice_bob", filename="range.gif",
            mime_type="image/gif", contents=GIF,
            document={"kind": "animation", "width": 1, "height": 1, "duration_ms": 0})
        created = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {**mutation,
            "id": "local:27000000-0000-4000-8000-000000000004", "name": "private_gif_ranges",
            "gif_id": source["attachment_id"]})
        assert created["type"] == "quick_reply_response", created
        gif_reply = created["payload"]
        gif = gif_reply["messages"][0]["gif"]
        file_reply = upload_file(alice, {**mutation,
            "id": "local:27000000-0000-4000-8000-000000000005", "name": "private_file_ranges"}, "range.file")
        file = file_reply["messages"][0]["file"]
        before = deepcopy(app.state.account_features)
        rows = {identifier: len(peer.messages) for identifier, peer in app.state.conversations.items()}
        # Both legacy GIF assets (no kind) and photo assets use the same route.
        assert "kind" not in app.state.account_features[alice.actor]["quick_reply_media"][gif["id"]]
        with (patch.object(app.quick_reply_media._blobs, "get", side_effect=AssertionError("Full blob read")),
              patch.object(app.quick_reply_media._blobs, "get_verified",
                           side_effect=AssertionError("Full verified read"))):
            for asset, contents in ((photo, PHOTO), (gif, GIF), (file, CONTENTS)):
                verify_bytes(alice, asset, contents)
                expect_error(chunk(bob, asset["id"]), "unknown_attachment")
                expect_error(chunk(alice, asset["id"], len(contents) + 1), "invalid_attachment_payload")
            for offset, limit in ((-1, 17), (True, 17), ("0", 17), (0, 0),
                                  (0, True), (0, MAX_ATTACHMENT_DOWNLOAD_CHUNK_BYTES + 1)):
                expect_error(chunk(alice, photo["id"], offset, limit), "invalid_attachment_payload")
        assert app.state.account_features == before
        assert {identifier: len(peer.messages) for identifier, peer in app.state.conversations.items()} == rows
        verify_corruption(app, alice, photo, PHOTO)
        verify_corruption(app, alice, gif, GIF)
        verify_corruption(app, alice, file, CONTENTS)
        app.state.save_runtime_state()

    restored = ServerApplication(**storage)
    with (local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob,
          Peer(endpoint) as removing):
        alice.login("alice")
        bob.login("bob")
        removing.login("alice")
        verify_bytes(alice, photo, PHOTO)
        verify_bytes(alice, gif, GIF)
        verify_bytes(alice, file, CONTENTS)
        expect_error(chunk(bob, photo["id"]), "unknown_attachment")
        # Sharing a reference keeps the private asset alive until the last one.
        shared = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "id": mutation["id"], "revision": photo_reply["revision"], "operation": "append",
            "photo_id": photo["id"], "text": "shared reference"})
        assert shared["type"] == "quick_reply_response", shared
        removed = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "id": mutation["id"], "revision": shared["payload"]["revision"], "operation": "remove",
            "message_id": photo_reply["messages"][0]["id"]})
        assert removed["type"] == "quick_reply_response", removed
        verify_bytes(alice, photo, PHOTO)
        entered, release, deleting = threading.Event(), threading.Event(), threading.Event()
        original_read = restored.quick_reply_media._blobs.read_range
        original_dispatch = restored.dispatch

        def held_read(**kwargs) -> bytes:
            entered.set()
            assert release.wait(3), "Private read was not released"
            return original_read(**kwargs)

        def remove_last() -> dict:
            return removing.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
                "id": mutation["id"], "revision": removed["payload"]["revision"], "operation": "delete"})

        def observed_dispatch(message: dict, **kwargs) -> dict:
            if message.get("type") == MessageType.QUICK_REPLY_UPDATE_REQUEST.value:
                deleting.set()
            return original_dispatch(message, **kwargs)

        with ThreadPoolExecutor(max_workers=2) as executor:
            with (patch.object(restored.quick_reply_media._blobs, "read_range", side_effect=held_read),
                  patch.object(restored, "dispatch", side_effect=observed_dispatch)):
                reading = executor.submit(chunk, alice, photo["id"])
                try:
                    assert entered.wait(2)
                    deletion = executor.submit(remove_last)
                    assert deleting.wait(2)
                    try:
                        deletion.result(timeout=0.15)
                    except TimeoutError:
                        assert not deletion.done()
                    else:
                        raise AssertionError("Removal bypassed the current guarded private read")
                finally:
                    release.set()
                assert reading.result(timeout=3)["type"] == "attachment_fetch_chunk_response"
                assert deletion.result(timeout=3)["type"] == "quick_reply_response"
        expect_error(chunk(alice, photo["id"]), "unknown_attachment")
        expect_error(chunk(alice, photo["id"], len(PHOTO)), "unknown_attachment")
        verify_bytes(alice, gif, GIF)
        verify_bytes(alice, file, CONTENTS)
        if storage.get("attachment_dir"):
            assert not (Path(storage["attachment_dir"]) / (photo["id"] + ".bin")).exists()
        print("[ok] private photo/legacy GIF/file ranges, ACL, corruption, durable refs and guarded last-ref removal")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="template-media-ranges-") as directory:
        root = Path(directory)
        verify(state_file=str(root / "ranges.json"))
        verify(db_file=str(root / "ranges.sqlite"))
        verify(db_file=str(root / "blobs.sqlite"), attachment_dir=str(root / "blobs"))
    print("passed 3/3 storage modes; actual TCP/restore, declared bytes/fault fixtures; file templates remain open")

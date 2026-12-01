"""Exercise sticker publication, account libraries and source authorization."""
from __future__ import annotations

import base64
import json
from pathlib import Path
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_channel_service import error
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType, ServiceError
from server.server.services.attachment_store import AttachmentBlobStore
from server.server.services.sticker_library import StickerLibraryService


WEBP = base64.b64decode("UklGRi4AAABXRUJQVlA4TCIAAAAvP8APEA8wKGM+UPMf8FDTtgFT/qQDoOuN6P8EyB/guAMF")
DOCUMENT = {
    "kind": "sticker", "width": 64, "height": 64, "duration_ms": 0,
    "sticker": {"format": "webp", "set_kind": "regular", "set_id": "caller_supplied",
                "alt": "smile", "premium": False, "text_color": False},
}


def rejected(operation, code: ErrorCode) -> None:
    try:
        operation()
    except ServiceError as error:
        assert error.code == code, (error.code, code)
    else:
        raise AssertionError(f"operation did not reject with {code}")


def upload_sticker(
    bob: Peer, *, filename: str = "smile.webp", mime_type: str = "image/webp",
    contents: bytes = WEBP, document: dict | None = None,
) -> dict:
    initialized = bob.request(MessageType.ATTACHMENT_UPLOAD_INIT_CONFIGURED_REQUEST, {
        "conversation_id": "conv_alice_bob", "filename": filename,
        "mime_type": mime_type, "total_size_bytes": len(contents),
        "options": {"document_media": document if document is not None else DOCUMENT},
    })
    assert initialized["type"] == "attachment_upload_init_response", initialized["payload"]
    upload_id = initialized["payload"]["upload_id"]
    chunk = bob.request(MessageType.ATTACHMENT_UPLOAD_CHUNK_REQUEST, {
        "upload_id": upload_id, "sequence": 0, "content_b64": base64.b64encode(contents).decode(),
    })
    assert chunk["type"] == "attachment_upload_chunk_ack", chunk["payload"]
    sent = bob.request(MessageType.ATTACHMENT_UPLOAD_COMPLETE_REQUEST, {"upload_id": upload_id, "caption": ""})
    assert sent["type"] == "message_deliver", sent["payload"]
    return sent["payload"]


def verify(attachment_dir: str, **storage: str) -> None:
    app = ServerApplication(attachment_dir=attachment_dir, **storage)
    blobs = AttachmentBlobStore(attachment_dir)
    service = StickerLibraryService(app.state, blobs, app.chat_service)
    assert service.query("u_alice")["groups"] == [], "an empty account must expose an empty sticker directory"
    registered = app.auth_service.register(username="sticker_outsider", password="sticker_outsider_pw",
                                           display_name="Sticker outsider", device_id="sticker-outsider")
    outsider = registered["user_id"]
    with local_server(app) as endpoint, Peer(endpoint) as bob:
        bob.login("bob")
        uploaded = upload_sticker(bob)
        source_id = uploaded["attachment_id"]
        source_message = uploaded["message_id"]
    rejected(lambda: service.publish_set(outsider, "Forbidden", "forbidden", [source_id]),
             ErrorCode.UNKNOWN_ATTACHMENT)
    photos, _, _ = app.chat_service.shared_media_page(user_id="u_alice", conversation_id="conv_alice_bob")
    assert all(item.attachment_id != source_id for item in photos), "a sticker appeared in shared photos/videos"
    rejected(lambda: service.publish_set("u_bob", "\ud800", "invalid_title", [source_id]),
             ErrorCode.INVALID_INPUT_PAYLOAD)
    with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture publication failure")):
        rejected(lambda: service.publish_set("u_bob", "Failed", "failed_pack", [source_id]), ErrorCode.UNKNOWN)
    assert not app.state.sticker_catalog.assets and not list(Path(attachment_dir).glob("sticker_asset_*.bin"))
    published = service.publish_set("u_bob", "Smile pack", "smile_pack", [source_id])
    page = service.query("u_alice", "smile")
    pack, = [group for group in page["groups"] if group["kind"] == "pack"]
    item, = pack["items"]
    identifier = item["id"]
    assert item["document_media"]["sticker"]["set_id"] == published["set_id"] != "caller_supplied"
    assert not item["favorite"] and base64.b64decode(service.fetch(outsider, identifier).content_b64) == WEBP
    rejected(lambda: service.update("u_alice", page["scope"], True, identifier, "favorite", True),
             ErrorCode.STICKER_LIBRARY_CONFLICT)
    rejected(lambda: service.update(outsider, page["scope"], page["revision"], identifier, "favorite", True),
             ErrorCode.STICKER_LIBRARY_CONFLICT)
    with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture favorite failure")):
        rejected(lambda: service.update("u_alice", page["scope"], page["revision"], identifier, "favorite", True),
                 ErrorCode.UNKNOWN)
    assert all(not group["items"] for group in service.query("u_alice")["groups"])
    assert not app.state.sticker_libraries
    service.update("u_alice", page["scope"], page["revision"], identifier, "favorite", True)
    alice = service.query("u_alice")
    assert alice["groups"][0]["items"][0]["favorite"]
    rejected(lambda: service.item("u_alice", page["scope"], page["revision"], identifier),
             ErrorCode.STICKER_LIBRARY_CONFLICT)
    bob_page = service.query("u_bob")
    service.update("u_bob", bob_page["scope"], bob_page["revision"], published["set_id"], "install", True)
    bob_page = service.query("u_bob")
    assert any(group["installed"] for group in bob_page["groups"])
    service.update("u_alice", alice["scope"], alice["revision"], identifier, "record_recent", True)
    exported = app.account_lifecycle_service.archive_metadata("u_alice")["sticker_library"]
    assert exported["favorite_ids"] == [identifier] and exported["recent_ids"] == [identifier]
    assert exported["assets"][0]["sha256"]
    assert not {"storage_key", "content_b64"} & exported["assets"][0].keys()
    exported["assets"][0]["document_media"]["sticker"]["alt"] = "mutated export"
    assert app.state.sticker_catalog.assets[identifier].document_media["sticker"]["alt"] == "smile"
    assert app.account_lifecycle_service.archive_metadata(outsider)["sticker_library"]["assets"] == []
    bob_export = app.account_lifecycle_service.archive_metadata("u_bob")["sticker_library"]
    assert bob_export["installed_set_ids"] == [published["set_id"]]
    assert bob_export["published_set_ids"] == [published["set_id"]]
    app.chat_service.delete_message(conversation_id="conv_alice_bob", actor_user_id="u_bob", message_id=source_message)
    assert base64.b64decode(service.fetch("u_alice", identifier).content_b64) == WEBP
    rejected(lambda: service.withdraw_set("u_alice", published["set_id"], 1),
             ErrorCode.CONVERSATION_PERMISSION_DENIED)
    with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture withdrawal failure")):
        rejected(lambda: service.withdraw_set("u_bob", published["set_id"], 1), ErrorCode.UNKNOWN)
    assert published["set_id"] in app.state.sticker_catalog.sets
    service.withdraw_set("u_bob", published["set_id"], 1)
    assert service.fetch("u_alice", identifier)
    rejected(lambda: service.fetch(outsider, identifier), ErrorCode.UNKNOWN_ATTACHMENT)
    assert not app.state.sticker_libraries["u_bob"].installed_set_ids
    restored = ServerApplication(attachment_dir=attachment_dir, **storage)
    service = StickerLibraryService(restored.state, blobs, restored.chat_service)
    assert base64.b64decode(service.fetch("u_alice", identifier).content_b64) == WEBP
    alice = service.query("u_alice")
    restored_export = restored.account_lifecycle_service.archive_metadata("u_alice")["sticker_library"]
    assert restored_export["favorite_ids"] == [identifier] and restored_export["recent_ids"] == [identifier]
    assert restored_export["sets"] == [] and restored_export["assets"][0]["id"] == identifier
    service.update("u_alice", alice["scope"], alice["revision"], identifier, "favorite", False)
    assert service.fetch("u_alice", identifier), "recent selection must retain the withdrawn asset"
    alice = service.query("u_alice")
    service.update("u_alice", alice["scope"], alice["revision"], identifier, "remove_recent", False)
    rejected(lambda: service.fetch("u_alice", identifier), ErrorCode.UNKNOWN_ATTACHMENT)
    assert not list(Path(attachment_dir).glob("sticker_asset_*.bin"))
    assert not ServerApplication(attachment_dir=attachment_dir, **storage).state.sticker_catalog.assets
    assert service.query("u_alice")["groups"] == [], "removed favorites and recents must not leave empty headers"
    verify_wire(restored)


def verify_wire(app: ServerApplication) -> None:
    with (local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob,
          Peer(endpoint) as observer, Peer(endpoint) as outsider):
        alice.login("alice")
        bob.login("bob")
        outsider.login("sticker_outsider")
        logged_in = observer.request(MessageType.LOGIN_REQUEST, {
            "username": "alice", "password": "alice_pw", "device_id": "sticker-second-device",
        })
        assert logged_in["type"] == "login_response"
        observer.actor = logged_in["payload"]["user_id"]
        observer.credential = logged_in["payload"]["session_id"]

        def query(peer: Peer, text: str = "", offset: str = "") -> dict:
            response = peer.request(MessageType.STICKER_CATALOG_REQUEST, {
                "actor": peer.actor, "query": text, "offset": offset,
            })
            assert response["type"] == "sticker_catalog_response", response["payload"]
            return response["payload"]

        def action(page: dict, identifier: str, operation: str, enabled: bool) -> dict:
            return {"actor": "u_alice", "scope": page["scope"], "revision": page["revision"],
                    "id": identifier, "operation": operation, "enabled": enabled}

        def update(page: dict, identifier: str, operation: str, enabled: bool) -> dict:
            response = alice.request(MessageType.STICKER_LIBRARY_UPDATE_REQUEST,
                                     action(page, identifier, operation, enabled))
            assert response["type"] == "sticker_library_update_response", response["payload"]
            assert response["payload"]["operation"] == operation
            return response["payload"]

        error(alice, MessageType.STICKER_CATALOG_REQUEST, {"actor": "u_bob"}, "session_actor_mismatch")
        source = upload_sticker(bob)
        published = bob.request(MessageType.STICKER_SET_PUBLISH_REQUEST, {
            "actor": "u_bob", "title": "Wire pack", "short_name": "wire_pack",
            "attachment_ids": [source["attachment_id"]],
        })
        assert published["type"] == "sticker_set_publish_response", published["payload"]
        set_id = published["payload"]["set_id"]
        page = query(alice, "Wire")
        pack, = [group for group in page["groups"] if group["kind"] == "pack"]
        item, = pack["items"]
        identifier = item["id"]
        query(observer)
        assert any(frame["type"] == "sticker_catalog_changed" for frame in observer.pending)
        error(alice, MessageType.STICKER_LIBRARY_UPDATE_REQUEST,
              {**action(page, identifier, "favorite", True), "actor": "u_bob"}, "session_actor_mismatch")
        error(alice, MessageType.STICKER_LIBRARY_UPDATE_REQUEST,
              {**action(page, identifier, "favorite", True), "revision": True}, "sticker_library_conflict")
        assert update(page, identifier, "favorite", True)["changed"]
        error(alice, MessageType.STICKER_CATALOG_ITEM_REQUEST,
              action(page, identifier, "favorite", True), "sticker_library_conflict")
        synced = query(observer)
        assert synced["groups"][0]["items"][0]["favorite"]
        assert any(frame["type"] == "sticker_library_changed" for frame in observer.pending)
        fetched = outsider.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": identifier})
        assert fetched["type"] == "attachment_fetch_response", fetched["payload"]
        assert base64.b64decode(fetched["payload"]["content_b64"]) == WEBP
        page = query(alice)
        update(page, identifier, "record_recent", True)
        exported = alice.request(MessageType.ACCOUNT_EXPORT_REQUEST, {})
        assert exported["type"] == "account_export_response", exported["payload"]
        assert exported["payload"]["sticker_library"]["favorite_ids"] == [identifier]
        archived = alice.request(MessageType.ACCOUNT_ARCHIVE_INDEX_REQUEST, {
            "after_chat_id": "", "include_chats": False, "sections": ["other"],
        })
        assert archived["type"] == "account_archive_index_response", archived["payload"]
        metadata = json.loads(archived["payload"]["metadata_json"])
        assert metadata["sticker_library"]["recent_ids"] == [identifier]
        assert metadata["saved_gifs"] == []
        assert not {"storage_key", "content_b64"} & metadata["sticker_library"]["assets"][0].keys()
        profile_only = alice.request(MessageType.ACCOUNT_ARCHIVE_INDEX_REQUEST, {
            "after_chat_id": "", "include_chats": False, "sections": ["profile"],
        })
        assert "sticker_library" not in json.loads(profile_only["payload"]["metadata_json"])
        withdrawn = bob.request(MessageType.STICKER_SET_WITHDRAW_REQUEST, {
            "actor": "u_bob", "set_id": set_id, "revision": 1,
        })
        assert withdrawn["type"] == "sticker_set_withdraw_response", withdrawn["payload"]
        error(outsider, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": identifier}, "unknown_attachment")
        fetched = alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": identifier})
        assert fetched["type"] == "attachment_fetch_response"
        page = query(alice)
        update(page, identifier, "favorite", False)
        page = query(alice)
        update(page, identifier, "remove_recent", False)
        error(alice, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": identifier}, "unknown_attachment")
        created = []
        for position in range(21):
            published = bob.request(MessageType.STICKER_SET_PUBLISH_REQUEST, {
                "actor": "u_bob", "title": f"Wire page {position}", "short_name": f"wire_page_{position}",
                "attachment_ids": [source["attachment_id"]],
            })
            assert published["type"] == "sticker_set_publish_response", published["payload"]
            created.append(published["payload"]["set_id"])
        first = query(alice, "Wire page")
        assert len([group for group in first["groups"] if group["kind"] == "pack"]) == 20
        assert first["next_offset"]
        second = query(alice, "Wire page", first["next_offset"])
        assert len(second["groups"]) == 1 and not second["next_offset"]
        assert not {group["id"] for group in first["groups"]} & {group["id"] for group in second["groups"]}
        error(observer, MessageType.STICKER_CATALOG_REQUEST, {
            "actor": observer.actor, "query": "Different", "offset": first["next_offset"],
        }, "sticker_library_conflict")
        error(bob, MessageType.STICKER_CATALOG_REQUEST, {
            "actor": bob.actor, "query": "Wire page", "offset": first["next_offset"],
        }, "sticker_library_conflict")
        for identifier in created:
            assert bob.request(MessageType.STICKER_SET_WITHDRAW_REQUEST, {
                "actor": "u_bob", "set_id": identifier, "revision": 1,
            })["type"] == "sticker_set_withdraw_response"


def check_inline_storage() -> None:
    with tempfile.TemporaryDirectory(prefix="sticker-inline-") as temporary:
        state_file = str(Path(temporary) / "state.json")
        app = ServerApplication(state_file=state_file)
        with local_server(app) as endpoint, Peer(endpoint) as bob, Peer(endpoint) as alice:
            bob.login("bob")
            alice.login("alice")
            source = upload_sticker(bob)
            published = bob.request(MessageType.STICKER_SET_PUBLISH_REQUEST, {
                "actor": bob.actor, "title": "Inline sticker", "short_name": "inline_sticker",
                "attachment_ids": [source["attachment_id"]],
            })
            assert published["type"] == "sticker_set_publish_response"
            page = alice.request(MessageType.STICKER_CATALOG_REQUEST, {
                "actor": alice.actor, "set_id": published["payload"]["set_id"],
            })["payload"]
            identifier = page["groups"][0]["items"][0]["id"]
            response = alice.request(MessageType.STICKER_LIBRARY_UPDATE_REQUEST, {
                "actor": alice.actor, "scope": page["scope"], "revision": page["revision"],
                "id": identifier, "operation": "favorite", "enabled": True,
            })
            assert response["type"] == "sticker_library_update_response"
            asset = app.state.sticker_catalog.assets[identifier]
            assert asset.content_b64 and not asset.storage_key
        restored = ServerApplication(state_file=state_file)
        with local_server(restored) as endpoint, Peer(endpoint) as alice:
            alice.login("alice")
            response = alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": identifier})
            assert response["type"] == "attachment_fetch_response"
            assert base64.b64decode(response["payload"]["content_b64"]) == WEBP


if __name__ == "__main__":
    check_inline_storage()
    for mode in ("sqlite", "json"):
        with tempfile.TemporaryDirectory(prefix=f"sticker-service-{mode}-") as temporary:
            root = Path(temporary)
            storage = {"db_file": str(root / "state.sqlite")} if mode == "sqlite" else {"state_file": str(root / "state.json")}
            verify(attachment_dir=str(root / "blobs"), **storage)
            print(f"[ok ] {mode} sticker publication, permissions, library rollback, withdrawal and restart")

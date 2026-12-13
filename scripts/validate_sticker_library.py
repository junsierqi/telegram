"""Exercise sticker publication, account libraries and source authorization."""
from __future__ import annotations

import base64
from copy import deepcopy
import json
from pathlib import Path
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_channel_service import error
from scripts.validation_media import upload_document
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
    return upload_document(bob, conversation_id="conv_alice_bob", filename=filename,
        mime_type=mime_type, contents=contents, document=document if document is not None else DOCUMENT)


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


def verify_custom_documents(attachment_dir: str = "", **storage: str) -> None:
    app = ServerApplication(attachment_dir=attachment_dir, **storage)
    app.auth_service.register(username="custom_outsider", password="custom_outsider_pw",
                              display_name="Custom outsider", device_id="custom-outsider")
    custom_document = deepcopy(DOCUMENT)
    custom_document["sticker"].update(set_kind="custom_emoji", text_color=True)
    with (local_server(app) as endpoint, Peer(endpoint) as bob, Peer(endpoint) as alice,
          Peer(endpoint) as outsider):
        bob.login("bob")
        alice.login("alice")
        outsider.login("custom_outsider")

        def query(kind: object = "custom_emoji", **fields: str) -> dict:
            response = alice.request(MessageType.STICKER_CATALOG_REQUEST, {
                "actor": alice.actor, "set_kind": kind, **fields,
            })
            assert response["type"] == "sticker_catalog_response", response
            return response["payload"]

        def publish(title: str, short_name: str, identifiers: list[str]) -> dict:
            return bob.request(MessageType.STICKER_SET_PUBLISH_REQUEST, {
                "actor": bob.actor, "title": title, "short_name": short_name,
                "attachment_ids": identifiers,
            })

        def action(identifier: str, operation: str, enabled: bool) -> dict:
            page = query()
            response = alice.request(MessageType.STICKER_LIBRARY_UPDATE_REQUEST, {
                "actor": alice.actor, "scope": page["scope"], "revision": page["revision"],
                "id": identifier, "operation": operation, "enabled": enabled,
            })
            assert response["type"] == "sticker_library_update_response", response
            return response["payload"]

        def identifiers(page: dict) -> set[str]:
            return {item["id"] for group in page["groups"] for item in group["items"]}

        regular_source = upload_sticker(bob)
        custom_source = upload_sticker(bob, document=custom_document)
        custom_sources = [custom_source["attachment_id"]]
        for filename, mime_type, sticker_format in (
            ("moving_square.tgs", "application/x-tgsticker", "tgs"),
            ("transparent.webm", "video/webm", "webm"),
        ):
            document = deepcopy(custom_document)
            document["duration_ms"] = 1000
            document["sticker"]["format"] = sticker_format
            uploaded = upload_sticker(
                bob, filename=filename, mime_type=mime_type, document=document,
                contents=(Path(__file__).resolve().parent.parent
                          / "client/src/animation/tests/fixtures" / filename).read_bytes(),
            )
            custom_sources.append(uploaded["attachment_id"])
        masks_document = deepcopy(DOCUMENT)
        masks_document["sticker"]["set_kind"] = "masks"
        masks_source = upload_sticker(bob, document=masks_document)
        for value in (None, True, [], {}, "masks", "CUSTOM_EMOJI", ""):
            error(alice, MessageType.STICKER_CATALOG_REQUEST, {
                "actor": alice.actor, "set_kind": value,
            }, "invalid_input_payload")
        error(outsider, MessageType.STICKER_CATALOG_REQUEST, {
            "actor": alice.actor, "set_kind": "custom_emoji",
        }, "session_actor_mismatch")
        error(outsider, MessageType.STICKER_SET_PUBLISH_REQUEST, {
            "actor": outsider.actor, "title": "Forbidden", "short_name": "custom_forbidden",
            "attachment_ids": [custom_source["attachment_id"]],
        }, "unknown_attachment")
        before = deepcopy(app.state.sticker_catalog)
        for title, sources in (("Mixed", [custom_source, regular_source]),
                               ("Masks", [masks_source])):
            rejected_publish = publish(title, "custom_" + title.lower(),
                                       [source["attachment_id"] for source in sources])
            assert rejected_publish["type"] == "error", rejected_publish
            assert rejected_publish["payload"]["code"] == "invalid_attachment_payload"
            assert app.state.sticker_catalog == before
            if attachment_dir:
                assert not list(Path(attachment_dir).glob("sticker_asset_*.bin"))
        bob.pending.clear()
        alice.pending.clear()
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("custom publish failure")):
            failed = publish("Failed", "custom_failed", [custom_source["attachment_id"]])
        assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"
        assert app.state.sticker_catalog == before
        assert not query()["groups"], "drain the observing socket before checking failure notices"
        assert not any(frame["type"] == "sticker_catalog_changed" for frame in alice.pending)
        if attachment_dir:
            assert not list(Path(attachment_dir).glob("sticker_asset_*.bin"))
        regular = publish("Same lookup regular", "custom_regular", [regular_source["attachment_id"]])
        assert regular["type"] == "sticker_set_publish_response", regular
        custom = publish("Same lookup custom", "custom_documents", custom_sources)
        assert custom["type"] == "sticker_set_publish_response", custom
        custom_set = custom["payload"]["set_id"]
        custom_page = query(query="Same lookup")
        custom_items = [item for group in custom_page["groups"] for item in group["items"]]
        assert {item["document_media"]["sticker"]["format"] for item in custom_items} == {"webp", "tgs", "webm"}
        custom_item = next(item for item in custom_items if item["mime_type"] == "image/webp")
        custom_id = custom_item["id"]
        assert custom_item["document_media"]["sticker"]["text_color"]
        assert custom_item["document_media"]["sticker"]["set_id"] == custom_set
        app.state.account_features[alice.actor] = {"premium": True, "other": "Preserved"}
        error(alice, MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "id": "local:a0000000-0000-4000-a000-000000000287", "operation": "create", "revision": 1,
            "name": "custom_rejected", "sticker_id": custom_id,
        }, "invalid_input_payload")
        assert app.state.account_features[alice.actor] == {"premium": True, "other": "Preserved"}
        regular_page = query("regular", query="Same lookup")
        assert custom_id not in identifiers(regular_page) and identifiers(regular_page)
        omitted = alice.request(MessageType.STICKER_CATALOG_REQUEST, {
            "actor": alice.actor, "query": "Same lookup",
        })
        assert omitted["payload"] == regular_page
        assert custom_page["scope"] == regular_page["scope"] + ":custom_emoji"
        assert query("regular", set_id=custom_set)["groups"] == []
        fetched = outsider.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": custom_id})
        assert base64.b64decode(fetched["payload"]["content_b64"]) == WEBP
        for item in custom_items:
            response = outsider.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": item["id"]})
            original = WEBP if item["mime_type"] == "image/webp" else (
                Path(__file__).resolve().parent.parent / "client/src/animation/tests/fixtures"
                / ("moving_square.tgs" if item["mime_type"] == "application/x-tgsticker" else "transparent.webm")
            ).read_bytes()
            assert base64.b64decode(response["payload"]["content_b64"]) == original
        for operation in ("favorite", "record_recent"):
            action(custom_id, operation, True)
        action(custom_set, "install", True)
        custom_page = query()
        assert {group["kind"] for group in custom_page["groups"]} == {"favorites", "recent", "pack"}
        assert custom_id not in identifiers(query("regular"))
        item = alice.request(MessageType.STICKER_CATALOG_ITEM_REQUEST, {
            "actor": alice.actor, "scope": custom_page["scope"], "revision": custom_page["revision"],
            "id": custom_id,
        })
        assert item["type"] == "sticker_catalog_item_response"
        assert item["payload"]["item"] == (custom_item | {"favorite": True})
        saved_library = deepcopy(app.state.sticker_libraries)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("custom favorite failure")):
            error(alice, MessageType.STICKER_LIBRARY_UPDATE_REQUEST, {
                "actor": alice.actor, "scope": custom_page["scope"], "revision": custom_page["revision"],
                "id": custom_id, "operation": "favorite", "enabled": False,
            }, "unknown")
        assert app.state.sticker_libraries == saved_library
        created = []
        for position in range(21):
            published = publish(f"Custom page {position}", f"custom_page_{position}",
                                [custom_source["attachment_id"]])
            assert published["type"] == "sticker_set_publish_response", published
            created.append(published["payload"]["set_id"])
        first = query(query="Custom page")
        assert len(first["groups"]) == 20 and first["next_offset"]
        second = query(query="Custom page", offset=first["next_offset"])
        assert len(second["groups"]) == 1 and not second["next_offset"]
        assert not identifiers(first) & identifiers(second)
        error(alice, MessageType.STICKER_CATALOG_REQUEST, {
            "actor": alice.actor, "query": "Custom page", "offset": first["next_offset"],
        }, "sticker_library_conflict")
        error(outsider, MessageType.STICKER_CATALOG_REQUEST, {
            "actor": outsider.actor, "set_kind": "custom_emoji", "query": "Custom page",
            "offset": first["next_offset"],
        }, "sticker_library_conflict")
        for set_id in created:
            assert bob.request(MessageType.STICKER_SET_WITHDRAW_REQUEST, {
                "actor": bob.actor, "set_id": set_id, "revision": 1,
            })["type"] == "sticker_set_withdraw_response"
        exported = app.account_lifecycle_service.archive_metadata(alice.actor)["sticker_library"]
        assert any(asset["id"] == custom_id for asset in exported["assets"])
    restored = ServerApplication(attachment_dir=attachment_dir, **storage)
    custom_page = restored.sticker_library.query("u_alice", set_kind="custom_emoji")
    assert custom_id in identifiers(custom_page)
    assert custom_id not in identifiers(restored.sticker_library.query("u_alice"))
    restored.sticker_library.withdraw_set("u_bob", custom_set, 1)
    rejected(lambda: restored.sticker_library.fetch(outsider.actor, custom_id), ErrorCode.UNKNOWN_ATTACHMENT)
    assert base64.b64decode(restored.sticker_library.fetch("u_alice", custom_id).content_b64) == WEBP
    for operation in ("favorite", "remove_recent"):
        page = restored.sticker_library.query("u_alice", set_kind="custom_emoji")
        restored.sticker_library.update("u_alice", page["scope"], page["revision"], custom_id, operation, False)
    rejected(lambda: restored.sticker_library.fetch("u_alice", custom_id), ErrorCode.UNKNOWN_ATTACHMENT)
    assert custom_id not in ServerApplication(attachment_dir=attachment_dir, **storage).state.sticker_catalog.assets


if __name__ == "__main__":
    check_inline_storage()
    with tempfile.TemporaryDirectory(prefix="custom-emoji-inline-") as temporary:
        verify_custom_documents(state_file=str(Path(temporary) / "state.json"))
        print("[ok ] inline custom documents and immutable verified fetch/reload")
    for mode in ("sqlite", "json"):
        with tempfile.TemporaryDirectory(prefix=f"sticker-service-{mode}-") as temporary:
            root = Path(temporary)
            storage = {"db_file": str(root / "state.sqlite")} if mode == "sqlite" else {"state_file": str(root / "state.json")}
            verify(attachment_dir=str(root / "blobs"), **storage)
            print(f"[ok ] {mode} sticker publication, permissions, library rollback, withdrawal and restart")
        with tempfile.TemporaryDirectory(prefix=f"custom-emoji-{mode}-") as temporary:
            root = Path(temporary)
            storage = {"db_file": str(root / "state.sqlite")} if mode == "sqlite" else {"state_file": str(root / "state.json")}
            verify_custom_documents(attachment_dir=str(root / "blobs"), **storage)
            print(f"[ok ] {mode} custom documents, isolated regular defaults/cursors, ACL/rollback/reload/withdraw")

"""Exercise private account status writes, expiry and recovery through TCP."""
from __future__ import annotations

import base64
import json
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
from pathlib import Path
from threading import Event
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_channel_service import error
from scripts.validate_sticker_library import DOCUMENT, WEBP, rejected, upload_sticker
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType
from server.server.state import ConversationRecord
from server.server.services.emoji_status import EmojiStatusCatalogConfig


def publish_status_documents(publisher: Peer, reader: Peer,
                             short_name: str = "status_documents", *, count: int = 3,
                             title: str = "Status documents") -> list[dict]:
    assert 1 <= count <= 120
    sources = []
    formats = (
        ("smile.webp", "image/webp", "webp", "\U0001f319"),
        ("moving_square.tgs", "application/x-tgsticker", "tgs", "\u2615"),
        ("transparent.webm", "video/webm", "webm", "\U0001f4bc"),
    )
    for index in range(count):
        filename, mime, sticker_format, alt = formats[index % len(formats)]
        document = deepcopy(DOCUMENT)
        document["sticker"].update(set_kind="custom_emoji", format=sticker_format,
                                   alt=alt, text_color=sticker_format == "tgs")
        contents = WEBP if sticker_format == "webp" else (
            Path(__file__).resolve().parents[1] / "client/src/animation/tests/fixtures" / filename
        ).read_bytes()
        uploaded = upload_sticker(publisher, filename=filename if index < 3 else f"{index}-{filename}", mime_type=mime,
                                   contents=contents, document=document)
        sources.append(uploaded["attachment_id"])
    published = publisher.request(MessageType.STICKER_SET_PUBLISH_REQUEST, {
        "actor": publisher.actor, "title": title, "short_name": short_name,
        "attachment_ids": sources,
    })
    assert published["type"] == "sticker_set_publish_response", published
    page = reader.request(MessageType.STICKER_CATALOG_REQUEST, {
        "actor": reader.actor, "set_kind": "custom_emoji", "set_id": published["payload"]["set_id"],
    })
    assert page["type"] == "sticker_catalog_response", page
    items = page["payload"]["groups"][0]["items"]
    assert [item["document_media"]["sticker"]["format"] for item in items] == [
        formats[index % len(formats)][2] for index in range(count)
    ]
    return items


def verify_documents(**storage: str) -> None:
    now = 1_800_000_000
    app = ServerApplication(clock=lambda: now, **storage)
    app.state.account_features["u_alice"] = {"premium": True, "preserved": "Owner setting"}
    app.state.account_features["u_bob"] = {"premium": False, "foreign": "Peer setting"}
    outsider_id = app.auth_service.register(
        username="status_outsider", password="status_outsider_pw", display_name="Status outsider",
        device_id="status-outsider",
    )["user_id"]
    # A group-only relationship must not become the private-profile grant.
    app.state.conversations["status-only-group"] = ConversationRecord(
        "status-only-group", ["u_alice", outsider_id], peer_kind="group",
    )
    get, set_status = MessageType.EMOJI_STATUS_GET_REQUEST, MessageType.EMOJI_STATUS_DOCUMENT_SET_REQUEST
    details = MessageType.PEER_PROFILE_DETAILS_REQUEST
    private_peer = {"conversation_id": "conv_alice_bob"}
    with (local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob,
          Peer(endpoint) as observer, Peer(endpoint) as outsider):
        alice.login("alice")
        bob.login("bob")
        outsider.login("status_outsider")
        logged_in = observer.request(MessageType.LOGIN_REQUEST, {
            "username": "alice", "password": "alice_pw", "device_id": "document-status-observer",
        })["payload"]
        observer.credential, observer.actor = logged_in["session_id"], logged_in["user_id"]
        items = publish_status_documents(bob, alice)
        identifiers = [item["id"] for item in items]
        pack_id = items[0]["document_media"]["sticker"]["set_id"]
        regular_source = upload_sticker(bob)
        regular = app.sticker_library.publish_set("u_bob", "Regular status refusal", "status_regular",
                                                   [regular_source["attachment_id"]])
        regular_id = app.sticker_library.query("u_alice", set_id=regular["set_id"])["groups"][0]["items"][0]["id"]
        before = deepcopy(app.state.account_features)
        error(alice, MessageType.EMOJI_STATUS_SET_REQUEST,
              {"document_id": identifiers[0], "revision": 0}, "invalid_input_payload")
        for invalid in (None, True, [], {}, 1, "\0", "x" * 513):
            error(alice, set_status, {"document_id": invalid, "revision": 0}, "invalid_input_payload")
        for request, code in (
            ({"document_id": "sticker_asset_missing", "revision": 0}, "unknown_attachment"),
            ({"document_id": regular_id, "revision": 0}, "invalid_input_payload"),
            ({"document_id": identifiers[0], "text": "\U0001f319", "revision": 0}, "invalid_input_payload"),
            ({"document_id": identifiers[0], "duration_seconds": True, "revision": 0}, "invalid_input_payload"),
        ):
            error(alice, set_status, request, code)
        error(bob, set_status, {"document_id": identifiers[0], "revision": 0}, "conversation_permission_denied")
        forged = alice.request(set_status, {"document_id": identifiers[0], "revision": 0}, actor=bob.actor)
        assert forged["type"] == "error" and forged["payload"]["code"] == "session_actor_mismatch"
        assert app.state.account_features == before

        def choose(identifier: str, seconds: int = 0) -> dict:
            current = alice.request(get, {})["payload"]
            response = alice.request(set_status, {
                "document_id": identifier, "duration_seconds": seconds, "revision": current["revision"],
            })
            assert response["type"] == "emoji_status_response", response
            return response["payload"]

        regular_scope = app.sticker_library.query("u_alice")["scope"]
        old_custom = app.sticker_library.query("u_alice", set_kind="custom_emoji")
        for position, item in enumerate(items):
            status = choose(item["id"], 900)
            assert status["revision"] == position + 1 and status["document"] == item
            assert status["text"] == item["document_media"]["sticker"]["alt"]
            assert status["expires_at_ms"] == (now + 900) * 1000
            assert observer.request(get, {})["payload"] == status
            public = bob.request(details, private_peer)["payload"]["emoji_status"]
            assert public == {key: value for key, value in status.items() if key not in ("revision", "premium")}
        assert app.sticker_library.query("u_alice")["scope"] == regular_scope
        error(alice, MessageType.STICKER_CATALOG_ITEM_REQUEST, {
            "actor": alice.actor, "scope": old_custom["scope"], "revision": old_custom["revision"],
            "id": identifiers[0],
        }, "sticker_library_conflict")
        status = choose(identifiers[0])
        assert app.state.account_features[alice.actor]["emoji_status_recent"] == [
            identifiers[0], identifiers[2], identifiers[1],
        ]
        page = app.sticker_library.query(alice.actor, set_kind="custom_emoji")
        favorite = alice.request(MessageType.STICKER_LIBRARY_UPDATE_REQUEST, {
            "actor": alice.actor, "scope": page["scope"], "revision": page["revision"],
            "id": identifiers[0], "operation": "favorite", "enabled": True,
        })
        assert favorite["type"] == "sticker_library_update_response"
        assert not alice.request(get, {})["payload"]["document"]["favorite"]
        assert not bob.request(details, private_peer)["payload"]["emoji_status"]["document"]["favorite"]
        assert bob.request(MessageType.STICKER_SET_WITHDRAW_REQUEST, {
            "actor": bob.actor, "set_id": pack_id, "revision": 1,
        })["type"] == "sticker_set_withdraw_response"
        for item in items:
            fetched = alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": item["id"]})
            assert fetched["type"] == "attachment_fetch_response"
            assert len(base64.b64decode(fetched["payload"]["content_b64"])) == item["size_bytes"]
            rejected(lambda: app.sticker_library.fetch_template(alice.actor, item["id"]), ErrorCode.UNKNOWN_ATTACHMENT)
        assert bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": identifiers[0]})["type"] == "attachment_fetch_response"
        for peer, identifier in ((bob, identifiers[1]), (outsider, identifiers[0])):
            error(peer, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": identifier}, "unknown_attachment")
        for operation in (MessageType.BLOCK_USER_REQUEST, MessageType.UNBLOCK_USER_REQUEST):
            blocked = operation == MessageType.BLOCK_USER_REQUEST
            assert alice.request(operation, {"target_user_id": bob.actor})["type"] != "error"
            if blocked:
                error(bob, details, private_peer, "blocked_by_recipient")
                error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": identifiers[0]}, "unknown_attachment")
            else:
                assert bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": identifiers[0]})["type"] == "attachment_fetch_response"
        with app.state.account_settings_lock:
            app.state.account_features[alice.actor] = {**app.state.account_features[alice.actor], "premium": False}
        assert bob.request(details, private_peer)["payload"]["emoji_status"] == {"text": "", "expires_at_ms": 0}
        error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": identifiers[0]}, "unknown_attachment")
        current = alice.request(get, {})["payload"]
        cleared = alice.request(MessageType.EMOJI_STATUS_SET_REQUEST,
                                {"text": "", "revision": current["revision"]})
        assert cleared["type"] == "emoji_status_response" and "document" not in cleared["payload"]
        with app.state.account_settings_lock:
            app.state.account_features[alice.actor] = {**app.state.account_features[alice.actor], "premium": True}
        timed = choose(identifiers[0], 5)
        now += 6
        expired = alice.request(get, {})["payload"]
        assert expired == {"text": "", "expires_at_ms": 0, "revision": timed["revision"], "premium": True}
        assert bob.request(details, private_peer)["payload"]["emoji_status"] == {"text": "", "expires_at_ms": 0}
        error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": identifiers[0]}, "unknown_attachment")
        permanent = choose(identifiers[0])
        committed = deepcopy(app.state.account_features)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("No-op must not save")):
            assert choose(identifiers[0]) == permanent
        assert app.state.account_features == committed
        legacy = alice.request(MessageType.ACCOUNT_FEATURES_UPDATE_REQUEST, {"emoji_status": "\U0001f319"})
        assert legacy["type"] == "account_features_response"
        unicode = alice.request(get, {})["payload"]
        assert "document" not in unicode and unicode["revision"] == permanent["revision"] + 1
        assert unicode["text"] == permanent["text"], "same-alt Unicode must still replace document identity"
        error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": identifiers[0]}, "unknown_attachment")
        assert alice.request(MessageType.EMOJI_STATUS_SET_REQUEST,
                             {"text": "", "revision": unicode["revision"]})["type"] == "emoji_status_response"
        assert not alice.request(MessageType.ACCOUNT_FEATURES_GET_REQUEST, {})["payload"]["emoji_status"]
        recent = app.sticker_library.query(alice.actor, set_kind="custom_emoji")
        assert {item["id"] for group in recent["groups"] if group["kind"] == "recent" for item in group["items"]} == set(identifiers)
        exported = app.account_lifecycle_service.archive_metadata(alice.actor)
        assert exported["profile"]["emoji_status"]["recent_document_ids"] == [identifiers[0], identifiers[2], identifiers[1]]
        assert set(identifiers) <= {asset["id"] for asset in exported["sticker_library"]["assets"]}
        foreign = app.account_lifecycle_service.archive_metadata(bob.actor)
        assert not set(identifiers) & {asset["id"] for asset in foreign["sticker_library"]["assets"]}
        assert app.state.account_features[bob.actor] == before[bob.actor]
        assert app.state.account_features[alice.actor]["preserved"] == "Owner setting"
    restored = ServerApplication(clock=lambda: now, **storage)
    assert restored.state.account_features == app.state.account_features
    for identifier in identifiers:
        assert restored.sticker_library.fetch("u_alice", identifier)
    restored.account_lifecycle_service.delete("u_alice", password="alice_pw")
    assert not set(identifiers) & restored.state.sticker_catalog.assets.keys()
    assert not set(identifiers) & ServerApplication(clock=lambda: now, **storage).state.sticker_catalog.assets.keys()
    print("[ok ] real document status WebP/TGS/WebM, identity/permissions/peer media/expiry/clear/legacy/MRU/export/delete")


def verify_document_recent_removal(**storage: str) -> None:
    now = 1_800_000_000
    app = ServerApplication(clock=lambda: now, **storage)
    app.state.account_features["u_alice"] = {"premium": True, "preserved": "Recent owner"}
    app.state.account_features["u_bob"] = {"premium": True, "foreign": "Recent peer"}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        items = publish_status_documents(bob, alice, "recent_remove_documents")
        for revision, item in enumerate(items):
            assert alice.request(MessageType.EMOJI_STATUS_DOCUMENT_SET_REQUEST, {
                "document_id": item["id"], "revision": revision,
            })["type"] == "emoji_status_response"
        assert bob.request(MessageType.EMOJI_STATUS_DOCUMENT_SET_REQUEST, {
            "document_id": items[1]["id"], "revision": 0,
        })["type"] == "emoji_status_response"
        pack = items[0]["document_media"]["sticker"]["set_id"]
        assert bob.request(MessageType.STICKER_SET_WITHDRAW_REQUEST, {
            "actor": bob.actor, "set_id": pack, "revision": 1,
        })["type"] == "sticker_set_withdraw_response"

        def page(peer: Peer = alice, kind: str = "custom_emoji") -> dict:
            return peer.request(MessageType.STICKER_CATALOG_REQUEST, {
                "actor": peer.actor, "set_kind": kind,
            })["payload"]

        def act(identifier: str, operation: str = "remove_recent", enabled: bool = False,
                peer: Peer = alice, kind: str = "custom_emoji") -> dict:
            current = page(peer, kind)
            response = peer.request(MessageType.STICKER_LIBRARY_UPDATE_REQUEST, {
                "actor": peer.actor, "scope": current["scope"], "revision": current["revision"],
                "id": identifier, "operation": operation, "enabled": enabled,
            })
            assert response["type"] == "sticker_library_update_response", response
            return response["payload"]

        first, second, current_id = [item["id"] for item in items]
        original = deepcopy(app.state.account_features)
        assert not act(first, kind="regular")["changed"]
        assert app.state.account_features == original, "Regular scope erased status history"
        stale = page()
        error(alice, MessageType.STICKER_LIBRARY_UPDATE_REQUEST, {
            "actor": bob.actor, "scope": stale["scope"], "revision": stale["revision"],
            "id": first, "operation": "remove_recent", "enabled": False,
        }, "session_actor_mismatch")
        assert alice.request(MessageType.EMOJI_STATUS_DOCUMENT_SET_REQUEST, {
            "document_id": current_id, "duration_seconds": 900, "revision": 3,
        })["type"] == "emoji_status_response"
        error(alice, MessageType.STICKER_LIBRARY_UPDATE_REQUEST, {
            "actor": alice.actor, "scope": stale["scope"], "revision": stale["revision"],
            "id": first, "operation": "remove_recent", "enabled": False,
        }, "sticker_library_conflict")
        assert act(first, "favorite", True)["changed"]
        assert act(first, "record_recent", True)["changed"]
        canonical = alice.request(MessageType.EMOJI_STATUS_GET_REQUEST, {})["payload"]
        previous = page()
        original_save = app.state.save_runtime_state
        with patch.object(app.state, "save_runtime_state", wraps=original_save) as saved:
            result = act(first)
            assert saved.call_count == 1, "Two histories and references must share one save"
        assert result["changed"] and result["revision"] == previous["revision"] + 1
        assert app.state.account_features[alice.actor]["emoji_status_recent"] == [current_id, second]
        assert first not in app.state.sticker_libraries[alice.actor].recent_ids
        assert alice.request(MessageType.EMOJI_STATUS_GET_REQUEST, {})["payload"] == canonical
        assert app.sticker_library.fetch(alice.actor, first), "Favorite reference lost its bytes"
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("No-op must not save")):
            assert not act(first)["changed"]
        first_asset = deepcopy(app.state.sticker_catalog.assets[first])
        assert act(first, "favorite", False)["changed"]
        assert first not in app.state.sticker_catalog.assets
        if first_asset.storage_key:
            assert not (Path(storage["attachment_dir"]) / first_asset.storage_key).exists()
        assert act(second)["changed"]
        assert second in app.state.sticker_catalog.assets, "Other owner's status reference was pruned"
        app.state.account_features[alice.actor]["premium"] = False
        before_current = deepcopy(app.state.account_features[alice.actor]["emoji_status_v2"])
        assert act(current_id)["changed"], "Owned history removal must remain available without Premium"
        assert app.state.account_features[alice.actor]["emoji_status_v2"] == before_current
        assert app.state.account_features[alice.actor]["emoji_status_recent"] == []
        assert app.sticker_library.fetch(alice.actor, current_id), "Active status lost its independent reference"
        exported = app.account_lifecycle_service.archive_metadata(alice.actor)
        assert exported["profile"]["emoji_status"]["current"]["document_id"] == current_id
        assert exported["profile"]["emoji_status"]["recent_document_ids"] == []
        assert app.state.account_features[alice.actor]["preserved"] == "Recent owner"
        assert app.state.account_features[bob.actor]["foreign"] == "Recent peer"
    restored = ServerApplication(clock=lambda: now, **storage)
    assert restored.state.account_features == app.state.account_features
    assert restored.state.sticker_libraries == app.state.sticker_libraries
    assert restored.state.sticker_catalog == app.state.sticker_catalog
    restored.account_lifecycle_service.delete("u_alice", password="alice_pw")
    assert current_id not in restored.state.sticker_catalog.assets
    assert second in restored.state.sticker_catalog.assets
    last_asset = deepcopy(restored.state.sticker_catalog.assets[second])
    with local_server(restored) as endpoint, Peer(endpoint) as bob:
        bob.login("bob")
        current = bob.request(MessageType.EMOJI_STATUS_GET_REQUEST, {})["payload"]
        assert bob.request(MessageType.EMOJI_STATUS_SET_REQUEST, {
            "revision": current["revision"],
        })["type"] == "emoji_status_response"
        page = restored.sticker_library.query(bob.actor, set_kind="custom_emoji")
        original_save = restored.state.save_runtime_state
        with patch.object(restored.state, "save_runtime_state", wraps=original_save) as saved:
            removed = bob.request(MessageType.STICKER_LIBRARY_UPDATE_REQUEST, {
                "actor": bob.actor, "scope": page["scope"], "revision": page["revision"],
                "id": second, "operation": "remove_recent", "enabled": False,
            })
            assert removed["type"] == "sticker_library_update_response", removed
            assert removed["payload"]["changed"] and saved.call_count == 1
        empty = restored.sticker_library.query(bob.actor, set_kind="custom_emoji")
        assert not empty["groups"] and empty["scope"] != page["scope"]
        error(bob, MessageType.STICKER_LIBRARY_UPDATE_REQUEST, {
            "actor": bob.actor, "scope": page["scope"], "revision": empty["revision"],
            "id": second, "operation": "remove_recent", "enabled": False,
        }, "sticker_library_conflict")
    assert second not in restored.state.sticker_catalog.assets
    if last_asset.storage_key:
        assert not (Path(storage["attachment_dir"]) / last_asset.storage_key).exists()
    assert "emoji_status" not in restored.account_lifecycle_service.archive_metadata("u_bob")["profile"]
    restored.account_lifecycle_service.delete("u_bob", password="bob_pw")
    assert not restored.state.sticker_catalog.assets
    assert not ServerApplication(clock=lambda: now, **storage).state.sticker_catalog.assets
    print("[ok ] merged recent removal, exact one save/no-op/scopes/current/favorite/other owner/export/delete")


def verify_document_recent_snapshot(**storage: str) -> None:
    now = 1_800_000_000
    app = ServerApplication(clock=lambda: now, **storage)
    app.state.account_features["u_alice"] = {"premium": True, "preserved": "Snapshot recent"}
    staged, release, snapshot_started, snapshot_finished = Event(), Event(), Event(), Event()
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        items = publish_status_documents(bob, alice, "recent_snapshot_documents")
        for revision, item in enumerate(items):
            assert alice.request(MessageType.EMOJI_STATUS_DOCUMENT_SET_REQUEST, {
                "document_id": item["id"], "revision": revision,
            })["type"] == "emoji_status_response"
        assert bob.request(MessageType.STICKER_SET_WITHDRAW_REQUEST, {
            "actor": bob.actor, "set_id": items[0]["document_media"]["sticker"]["set_id"], "revision": 1,
        })["type"] == "sticker_set_withdraw_response"
        page = app.sticker_library.query(alice.actor, set_kind="custom_emoji")
        identifier = items[0]["id"]
        request = {"actor": alice.actor, "scope": page["scope"], "revision": page["revision"],
                   "id": identifier, "operation": "remove_recent", "enabled": False}
        before_features = deepcopy(app.state.account_features)
        before_libraries = deepcopy(app.state.sticker_libraries)
        before_catalog = deepcopy(app.state.sticker_catalog)
        asset = before_catalog.assets[identifier]
        original_save = app.state.save_runtime_state

        def failed_save() -> None:
            assert identifier not in app.state.account_features[alice.actor]["emoji_status_recent"]
            assert identifier not in app.state.sticker_catalog.assets
            assert app.state.sticker_libraries[alice.actor].revision == page["revision"] + 1
            staged.set()
            assert release.wait(5), "Recent removal save fault was not released"
            raise OSError("Owned status recent removal persistence interruption")

        def independent_snapshot() -> None:
            snapshot_started.set()
            try:
                with app.state.persistence_guard():
                    app.state.users[bob.actor].bio = "Committed beside failed recent removal"
                    original_save()
            finally:
                snapshot_finished.set()

        with (ThreadPoolExecutor(1) as writers, ThreadPoolExecutor(1) as snapshots,
              patch.object(app.state, "save_runtime_state", side_effect=failed_save)):
            failing = writers.submit(alice.request, MessageType.STICKER_LIBRARY_UPDATE_REQUEST, request)
            saved = None
            try:
                assert staged.wait(5)
                saved = snapshots.submit(independent_snapshot)
                assert snapshot_started.wait(5)
                snapshot_early = snapshot_finished.wait(.2)
            finally:
                release.set()
            assert failing.result(5)["payload"]["code"] == "unknown"
            assert saved is not None
            saved.result(5)
        assert not snapshot_early
        for actual in (app, ServerApplication(clock=lambda: now, **storage)):
            assert actual.state.account_features == before_features
            assert actual.state.sticker_libraries == before_libraries
            assert actual.state.sticker_catalog == before_catalog
            assert actual.state.users[bob.actor].bio == "Committed beside failed recent removal"
            assert actual.sticker_library.fetch(alice.actor, identifier)
        with patch.object(app.state, "save_runtime_state", wraps=original_save) as saved:
            result = alice.request(MessageType.STICKER_LIBRARY_UPDATE_REQUEST, request)
            assert result["type"] == "sticker_library_update_response", result
            assert result["payload"]["changed"] and saved.call_count == 1
        assert identifier not in app.state.sticker_catalog.assets
        if asset.storage_key:
            assert not (Path(storage["attachment_dir"]) / asset.storage_key).exists()
        restored = ServerApplication(clock=lambda: now, **storage)
        assert restored.state.account_features == app.state.account_features
        assert restored.state.sticker_libraries == app.state.sticker_libraries
        assert restored.state.sticker_catalog == app.state.sticker_catalog
        assert app.state.account_features[alice.actor]["emoji_status_v2"] == before_features[alice.actor]["emoji_status_v2"]
    print("[ok ] recent feature/library/catalogue rollback, blocked independent snapshot and one-save durable retry")


def verify_document_eviction(**storage: str) -> None:
    now = 1_800_000_000
    app = ServerApplication(clock=lambda: now, **storage)
    app.state.account_features["u_alice"] = {"premium": True, "preserved": "Eviction owner"}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        get, set_status = MessageType.EMOJI_STATUS_GET_REQUEST, MessageType.EMOJI_STATUS_DOCUMENT_SET_REQUEST

        def choose(identifier: str) -> dict:
            revision = alice.request(get, {})["payload"]["revision"]
            return alice.request(set_status, {"document_id": identifier, "revision": revision})

        initial = publish_status_documents(bob, alice)
        for item in initial:
            assert choose(item["id"])["type"] == "emoji_status_response"
        assert bob.request(MessageType.STICKER_SET_WITHDRAW_REQUEST, {
            "actor": bob.actor, "set_id": initial[0]["document_media"]["sticker"]["set_id"], "revision": 1,
        })["type"] == "sticker_set_withdraw_response"
        document = deepcopy(DOCUMENT)
        document["sticker"].update(set_kind="custom_emoji", alt="\U0001f319")
        source = upload_sticker(bob, document=document)
        created = []
        for number in range(38):
            response = bob.request(MessageType.STICKER_SET_PUBLISH_REQUEST, {
                "actor": bob.actor, "title": f"Status history {number}",
                "short_name": f"status_history_{number}", "attachment_ids": [source["attachment_id"]],
            })
            assert response["type"] == "sticker_set_publish_response", response
            set_id = response["payload"]["set_id"]
            page = app.sticker_library.query(alice.actor, set_id=set_id, set_kind="custom_emoji")
            created.append((set_id, page["groups"][0]["items"][0]["id"]))
        for _, identifier in created[:-1]:
            assert choose(identifier)["type"] == "emoji_status_response"
        assert len(app.state.account_features[alice.actor]["emoji_status_recent"]) == 40
        oldest = initial[0]["id"]
        old_asset = app.state.sticker_catalog.assets[oldest]
        before_features = deepcopy(app.state.account_features)
        before_catalog = deepcopy(app.state.sticker_catalog)
        original_save = app.state.save_runtime_state
        revision = alice.request(get, {})["payload"]["revision"]
        request = {"document_id": created[-1][1], "revision": revision}
        staged, release, snapshot_started, snapshot_finished = Event(), Event(), Event(), Event()

        def failed_save() -> None:
            assert oldest not in app.state.sticker_catalog.assets
            staged.set()
            assert release.wait(5), "Status eviction fault was not released"
            raise OSError("Status reference eviction save failure")

        def independent_snapshot() -> None:
            snapshot_started.set()
            try:
                with app.state.persistence_guard():
                    app.state.users[bob.actor].bio = "Committed beside a failed status eviction"
                    original_save()
            finally:
                snapshot_finished.set()

        with (ThreadPoolExecutor(1) as writers, ThreadPoolExecutor(1) as snapshots,
              patch.object(app.state, "save_runtime_state", side_effect=failed_save)):
            failing = writers.submit(alice.request, set_status, request)
            saved = None
            try:
                assert staged.wait(5)
                saved = snapshots.submit(independent_snapshot)
                assert snapshot_started.wait(5)
                snapshot_early = snapshot_finished.wait(.2)
            finally:
                release.set()
                failed = failing.result(timeout=8)
                if saved is not None:
                    saved.result(timeout=8)
        assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"
        assert not snapshot_early
        assert app.state.account_features == before_features and app.state.sticker_catalog == before_catalog
        if old_asset.storage_key:
            assert (Path(storage["attachment_dir"]) / old_asset.storage_key).is_file()
        restored = ServerApplication(clock=lambda: now, **storage)
        assert restored.state.account_features == before_features
        assert restored.state.sticker_catalog == before_catalog
        assert restored.state.users[bob.actor].bio == "Committed beside a failed status eviction"
        with patch.object(app.state, "save_runtime_state", wraps=original_save) as committed_save:
            assert alice.request(set_status, request)["type"] == "emoji_status_response"
            assert committed_save.call_count == 1, "Status and reference pruning must use one save"
        assert oldest not in app.state.sticker_catalog.assets
        if old_asset.storage_key:
            assert not (Path(storage["attachment_dir"]) / old_asset.storage_key).exists()
        error(alice, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": oldest}, "unknown_attachment")
        for set_id, _ in created:
            assert bob.request(MessageType.STICKER_SET_WITHDRAW_REQUEST, {
                "actor": bob.actor, "set_id": set_id, "revision": 1,
            })["type"] == "sticker_set_withdraw_response"
        recent = app.state.account_features[alice.actor]["emoji_status_recent"]
        assert len(recent) == 40 and set(recent) == app.state.sticker_catalog.assets.keys()
        assert recent[0] == created[-1][1] and oldest not in recent
    restored = ServerApplication(clock=lambda: now, **storage)
    assert len(restored.state.account_features["u_alice"]["emoji_status_recent"]) == 40
    restored.account_lifecycle_service.delete("u_alice", password="alice_pw")
    assert not restored.state.sticker_catalog.assets
    assert not ServerApplication(clock=lambda: now, **storage).state.sticker_catalog.assets
    print("[ok ] bounded40 document recent eviction, one-save reference/catalogue rollback, blocked snapshot, retry and file cleanup")


def verify(**storage):
    now = 1_800_000_000
    app = ServerApplication(clock=lambda: now, **storage)
    app.state.account_features["u_alice"] = {"premium": True}
    get, set_status = MessageType.EMOJI_STATUS_GET_REQUEST, MessageType.EMOJI_STATUS_SET_REQUEST
    peer_details = MessageType.PEER_PROFILE_DETAILS_REQUEST
    peer = {"conversation_id": "conv_alice_bob"}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as second_device:
        alice.login("alice")
        bob.login("bob")
        second = second_device.request(MessageType.LOGIN_REQUEST, {
            "username": "alice", "password": "alice_pw", "device_id": "status-alice-device",
        })["payload"]
        second_device.credential, second_device.actor = second["session_id"], second["user_id"]
        request = {"text": "🌙", "duration_seconds": 900, "revision": 0}
        assert bob.request(set_status, request)["payload"]["code"] == "conversation_permission_denied"
        assert alice.request(set_status, {**request, "text": "plain text"})["payload"]["code"] == "invalid_input_payload"
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("no storage")):
            assert alice.request(set_status, request)["type"] == "error"
        initial = alice.request(get, {})["payload"]
        assert not initial["text"] and initial["revision"] == 0
        assert not bob.request(peer_details, peer)["payload"]["emoji_status"]["text"]
        assert not any(frame["type"] == "peer_emoji_status_changed" for frame in bob.pending)
        result = alice.request(set_status, request)["payload"]
        assert result == {"text": "🌙", "expires_at_ms": (now + 900) * 1000, "premium": True, "revision": 1}
        assert second_device.request(get, {})["payload"] == result
        published = bob.request(peer_details, peer)["payload"]["emoji_status"]
        assert published == {"text": "🌙", "expires_at_ms": (now + 900) * 1000}
        event, = [frame for frame in bob.pending if frame["type"] == "peer_emoji_status_changed"]
        assert event["session_id"] == bob.credential and event["actor_user_id"] == alice.actor
        assert event["payload"] == {"user_id": alice.actor}
        assert alice.request(peer_details, peer)["payload"]["emoji_status"] == {"text": "", "expires_at_ms": 0}
        assert any(frame["type"] == "emoji_status_changed" and frame["payload"] == result for frame in second_device.pending)
        assert second_device.request(set_status, request)["payload"]["code"] == "emoji_status_conflict"

    now += 901
    restored = ServerApplication(clock=lambda: now, **storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        expired = alice.request(get, {})["payload"]
        assert expired == {"text": "", "expires_at_ms": 0, "premium": True, "revision": 1}
        assert bob.request(peer_details, peer)["payload"]["emoji_status"] == {"text": "", "expires_at_ms": 0}
        permanent = alice.request(set_status, {"text": "☕", "revision": 1})["payload"]
        assert permanent["text"] == "☕" and permanent["expires_at_ms"] == 0 and permanent["revision"] == 2
        assert bob.request(peer_details, peer)["payload"]["emoji_status"] == {"text": "☕", "expires_at_ms": 0}
        cleared = alice.request(set_status, {"text": "", "revision": 2})["payload"]
        assert not cleared["text"] and cleared["revision"] == 3
        assert bob.request(peer_details, peer)["payload"]["emoji_status"] == {"text": "", "expires_at_ms": 0}


def verify_snapshot(storage: dict[str, str], operation: str, documents: bool = False) -> None:
    now = 1_800_000_000
    app = ServerApplication(clock=lambda: now, **storage)
    app.state.account_features["u_alice"] = {"premium": True, "last_story_title": "Preserved status preference"}
    get = MessageType.EMOJI_STATUS_GET_REQUEST
    set_status = (MessageType.EMOJI_STATUS_DOCUMENT_SET_REQUEST if documents and operation != "clear"
                  else MessageType.EMOJI_STATUS_SET_REQUEST)
    details = MessageType.PEER_PROFILE_DETAILS_REQUEST
    peer = {"conversation_id": "conv_alice_bob"}
    staged, release, snapshot_started, snapshot_finished = Event(), Event(), Event(), Event()
    original_save = app.state.save_runtime_state
    marker = "Independent committed emoji status snapshot"

    def sign_in_second(device: Peer) -> None:
        response = device.request(MessageType.LOGIN_REQUEST, {
            "username": "alice", "password": "alice_pw", "device_id": "status-snapshot-observer",
        })
        assert response["type"] == "login_response"
        device.credential = response["payload"]["session_id"]
        device.actor = response["payload"]["user_id"]

    def status_events(device: Peer) -> list[dict]:
        events = [frame for frame in device.pending
                  if frame["type"] in ("emoji_status_changed", "peer_emoji_status_changed")]
        device.pending.clear()
        return events

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as observer:
        alice.login("alice")
        bob.login("bob")
        sign_in_second(observer)
        choices = publish_status_documents(bob, alice) if documents else []
        if operation != "set":
            initial_request = {
                "text": "🌙", "duration_seconds": 900, "revision": 0,
            }
            if documents:
                initial_request.update(text="", document_id=choices[0]["id"])
            initial_type = MessageType.EMOJI_STATUS_DOCUMENT_SET_REQUEST if documents else set_status
            assert alice.request(initial_type, initial_request)["type"] == "emoji_status_response"
        initial = observer.request(get, {})["payload"]
        public = bob.request(details, peer)["payload"]["emoji_status"]
        status_events(observer)
        status_events(bob)
        before = deepcopy(app.state.account_features[alice.actor])
        foreign_before = deepcopy(app.state.account_features.get(bob.actor))
        request = {"text": "" if operation == "clear" else "☕",
                   "duration_seconds": 0 if operation == "clear" else 3600,
                   "revision": initial["revision"]}
        selected = choices[0 if operation == "set" else 1] if documents and operation != "clear" else None
        if selected:
            request.update(text="", document_id=selected["id"])

        def failed_save() -> None:
            assert app.state.account_features[alice.actor] != before, "The status write was not staged"
            staged.set()
            assert release.wait(5), "The failed status write was not released"
            raise OSError("Owned emoji status persistence failure")

        def snapshot() -> None:
            snapshot_started.set()
            try:
                with app.state.persistence_guard():
                    app.state.users[bob.actor].bio = marker
                    original_save()
            finally:
                snapshot_finished.set()

        with (
            ThreadPoolExecutor(1, thread_name_prefix="status-request") as writers,
            ThreadPoolExecutor(1, thread_name_prefix="status-snapshot") as snapshots,
            patch.object(app.state, "save_runtime_state", side_effect=failed_save),
        ):
            failing = writers.submit(alice.request, set_status, request)
            saved = None
            try:
                assert staged.wait(5), "The actual status API did not reach its staged save"
                saved = snapshots.submit(snapshot)
                assert snapshot_started.wait(5), "The independent status snapshot did not start"
                snapshot_early = snapshot_finished.wait(.2)
            finally:
                release.set()
                failed = failing.result(timeout=8)
                if saved is not None:
                    saved.result(timeout=8)
            assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"

        restored = ServerApplication(clock=lambda: now, **storage)
        live = deepcopy(app.state.account_features[alice.actor])
        durable = deepcopy(restored.state.account_features[alice.actor])
        print("[emoji snapshot] " + json.dumps({
            "operation": operation, "snapshot_early": snapshot_early,
            "before": before, "live": live, "durable": durable,
        }, sort_keys=True))
        assert live == before, "Failed status write changed the live account features"
        assert durable == before, "Failed emoji status survived independent durable snapshot"
        assert not snapshot_early, "Independent snapshot bypassed the pending status transaction"
        assert restored.state.users[bob.actor].bio == marker
        assert restored.state.account_features.get(bob.actor) == foreign_before
        assert restored.emoji_status.get(alice.actor, now * 1000) == initial
        assert restored.emoji_status.published(alice.actor, now * 1000) == public
        assert observer.request(get, {})["payload"] == initial
        assert bob.request(details, peer)["payload"]["emoji_status"] == public
        assert not status_events(observer) and not status_events(bob), "Failed status write sent a success push"

    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as observer:
        alice.login("alice")
        bob.login("bob")
        sign_in_second(observer)
        assert observer.request(get, {})["payload"] == initial
        assert bob.request(details, peer)["payload"]["emoji_status"] == public
        status_events(observer)
        status_events(bob)
        retried = alice.request(set_status, request)
        assert retried["type"] == "emoji_status_response", "The actual status retry failed"
        result = retried["payload"]
        expires = (now + request["duration_seconds"]) * 1000 if request["duration_seconds"] else 0
        expected = {"text": selected["document_media"]["sticker"]["alt"] if selected else request["text"],
                    "expires_at_ms": expires, "revision": initial["revision"] + 1, "premium": True}
        if selected:
            expected["document"] = selected
        assert result == expected
        assert observer.request(get, {})["payload"] == result
        expected_public = {
            "text": result["text"], "expires_at_ms": result["expires_at_ms"],
        }
        if selected:
            expected_public["document"] = selected
        assert bob.request(details, peer)["payload"]["emoji_status"] == expected_public
        own_event, = status_events(observer)
        peer_event, = status_events(bob)
        assert own_event["type"] == "emoji_status_changed" and own_event["payload"] == result
        assert own_event["session_id"] == observer.credential and own_event["actor_user_id"] == alice.actor
        assert peer_event["type"] == "peer_emoji_status_changed" and peer_event["payload"] == {"user_id": alice.actor}
        assert peer_event["session_id"] == bob.credential and peer_event["actor_user_id"] == alice.actor
        assert alice.request(set_status, request)["payload"]["code"] == "emoji_status_conflict"
        assert observer.request(get, {})["payload"] == result
        assert bob.request(details, peer)["payload"]["emoji_status"]["text"] == result["text"]
        assert not status_events(observer) and not status_events(bob), "Conflicting status retry sent success"
        committed = deepcopy(restored.state.account_features[alice.actor])
        assert committed["premium"] is True and committed["last_story_title"] == before["last_story_title"]
        reloaded = ServerApplication(clock=lambda: now, **storage)
        assert reloaded.state.account_features[alice.actor] == committed
        assert reloaded.state.account_features.get(bob.actor) == foreign_before
        assert reloaded.state.users[bob.actor].bio == marker
    print(f"[ok ] {'document ' if documents else ''}{operation}: status snapshot rollback, durable retry and scoped owner/peer pushes")


def status_events(peer: Peer) -> list[dict]:
    events = [frame for frame in peer.pending
              if frame["type"] in ("emoji_status_changed", "peer_emoji_status_changed")]
    peer.pending.clear()
    return events


def login_status_observer(peer: Peer) -> None:
    response = peer.request(MessageType.LOGIN_REQUEST, {
        "username": "alice", "password": "alice_pw", "device_id": "legacy-status-observer",
    })
    assert response["type"] == "login_response"
    peer.credential = response["payload"]["session_id"]
    peer.actor = response["payload"]["user_id"]


def verify_status_notices(observer: Peer, bob: Peer, alice: Peer, expected: dict) -> None:
    assert observer.request(MessageType.EMOJI_STATUS_GET_REQUEST, {})["payload"] == expected
    public = bob.request(MessageType.PEER_PROFILE_DETAILS_REQUEST, {
        "conversation_id": "conv_alice_bob",
    })["payload"]["emoji_status"]
    assert public == {"text": expected["text"], "expires_at_ms": expected["expires_at_ms"]}
    own, = status_events(observer)
    peer, = status_events(bob)
    assert own["type"] == "emoji_status_changed" and own["payload"] == expected
    assert own["session_id"] == observer.credential and own["actor_user_id"] == alice.actor
    assert peer["type"] == "peer_emoji_status_changed"
    assert peer["payload"] == {"user_id": alice.actor}
    assert peer["session_id"] == bob.credential and peer["actor_user_id"] == alice.actor


def verify_legacy_api(storage: dict[str, str]) -> None:
    now = 1_800_000_000
    app = ServerApplication(clock=lambda: now, **storage)
    app.state.account_features["u_alice"] = {
        "premium": True, "gifts_available": 2, "last_story_title": "Preserved legacy preference",
    }
    app.state.account_features["u_bob"] = {"premium": False, "foreign_preference": "Preserved"}
    get = MessageType.EMOJI_STATUS_GET_REQUEST
    update = MessageType.EMOJI_STATUS_SET_REQUEST
    old_get = MessageType.ACCOUNT_FEATURES_GET_REQUEST
    old_update = MessageType.ACCOUNT_FEATURES_UPDATE_REQUEST
    peer_details = MessageType.PEER_PROFILE_DETAILS_REQUEST
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as observer:
        alice.login("alice")
        bob.login("bob")
        login_status_observer(observer)
        foreign = deepcopy(app.state.account_features[bob.actor])
        denied = bob.request(old_update, {"emoji_status": "\U0001f319", "story_title": "Must not save"})
        print("[legacy permission] " + json.dumps({"type": denied["type"], "payload": denied["payload"]}))
        assert denied["type"] == "error" and denied["payload"]["code"] == "conversation_permission_denied"
        assert app.state.account_features[bob.actor] == foreign
        assert not bob.request(get, {})["payload"]["text"]
        observer.request(get, {})
        bob.request(peer_details, {"conversation_id": "conv_alice_bob"})
        status_events(observer)
        status_events(bob)

        saved = alice.request(old_update, {"emoji_status": "  \U0001f319  "})
        assert saved["type"] == "account_features_response"
        result = alice.request(get, {})["payload"]
        assert result == {"text": "\U0001f319", "expires_at_ms": 0, "premium": True, "revision": 1}
        assert saved["payload"]["emoji_status"] == result["text"]
        assert alice.request(old_get, {})["payload"]["emoji_status"] == result["text"]
        verify_status_notices(observer, bob, alice, result)

        assert alice.request(old_update, {"emoji_status": "\U0001f319"})["payload"] == saved["payload"]
        assert observer.request(get, {})["payload"] == result
        bob.request(peer_details, {"conversation_id": "conv_alice_bob"})
        assert not status_events(observer) and not status_events(bob), "Legacy no-op sent status notices"
        timed = alice.request(update, {"text": "\u2615", "duration_seconds": 900, "revision": 1})["payload"]
        assert timed["revision"] == 2 and timed["expires_at_ms"] == (now + 900) * 1000
        assert alice.request(old_get, {})["payload"]["emoji_status"] == "\u2615"
        verify_status_notices(observer, bob, alice, timed)

        now += 901
        expired = alice.request(get, {})["payload"]
        assert expired == {"text": "", "expires_at_ms": 0, "premium": True, "revision": 2}
        assert alice.request(old_get, {})["payload"]["emoji_status"] == ""
        stored = deepcopy(app.state.account_features[alice.actor]["emoji_status_v2"])
        metadata = alice.request(old_update, {
            "emoji_status": "   ", "story_title": "Legacy metadata", "story_text": "Kept status",
            "gift_title": "Fixture metadata", "gift_recipient_user_id": bob.actor,
        })["payload"]
        assert metadata["stories_count"] == 1 and metadata["gifts_available"] == 1
        assert metadata["last_story_title"] == "Legacy metadata" and metadata["emoji_status"] == ""
        assert app.state.account_features[alice.actor]["emoji_status_v2"] == stored
        assert observer.request(get, {})["payload"] == expired
        bob.request(peer_details, {"conversation_id": "conv_alice_bob"})
        assert not status_events(observer) and not status_events(bob)

        canonical_before = deepcopy(app.state.account_features)
        for text in ("plain status", "\U0001f319" * 17, None, False, 42, [], {}):
            invalid = alice.request(old_update, {
                "emoji_status": text, "story_title": "Must not save", "gift_title": "Must not consume",
            })
            assert invalid["type"] == "error" and invalid["payload"]["code"] == "invalid_input_payload"
            assert app.state.account_features == canonical_before
        forged = alice.request(old_update, {"emoji_status": "\U0001f525"}, actor=bob.actor)
        assert forged["type"] == "error" and app.state.account_features == canonical_before
        observer.request(get, {})
        bob.request(peer_details, {"conversation_id": "conv_alice_bob"})
        assert not status_events(observer) and not status_events(bob)

        assert alice.request(old_update, {"emoji_status": "\U0001f525"})["payload"]["emoji_status"] == "\U0001f525"
        permanent = alice.request(get, {})["payload"]
        assert permanent == {"text": "\U0001f525", "expires_at_ms": 0, "premium": True, "revision": 3}
        verify_status_notices(observer, bob, alice, permanent)
        cleared = alice.request(update, {"text": "", "revision": 3})["payload"]
        assert not cleared["text"] and cleared["revision"] == 4
        assert app.state.account_features[alice.actor]["emoji_status"] == "\U0001f525"
        assert alice.request(old_get, {})["payload"]["emoji_status"] == ""
        verify_status_notices(observer, bob, alice, cleared)
        assert alice.request(old_update, {"emoji_status": "\u2615"})["payload"]["emoji_status"] == "\u2615"
        final = alice.request(get, {})["payload"]
        assert final == {"text": "\u2615", "expires_at_ms": 0, "premium": True, "revision": 5}
        verify_status_notices(observer, bob, alice, final)
        committed = deepcopy(app.state.account_features)

    restored = ServerApplication(clock=lambda: now, **storage)
    assert restored.state.account_features == committed
    assert restored.state.account_features[bob.actor] == foreign
    with local_server(restored) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        assert alice.request(get, {})["payload"] == final
        response = alice.request(old_get, {})["payload"]
        assert response["emoji_status"] == final["text"] and response["stories_count"] == 1
    print("[ok ] legacy/new authority, permission, wire fields, empty/no-op, expiry/clear, reload and scoped notices")


def verify_legacy_fallback(storage: dict[str, str], raw: str) -> None:
    now = 1_800_000_000
    app = ServerApplication(clock=lambda: now, **storage)
    app.state.account_features["u_alice"] = {"premium": True, "emoji_status": raw, "other": "Preserved"}
    get = MessageType.EMOJI_STATUS_GET_REQUEST
    old_get = MessageType.ACCOUNT_FEATURES_GET_REQUEST
    with local_server(app) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        expected = raw if raw == "\U0001f319" else ""
        initial = alice.request(get, {})["payload"]
        assert initial["text"] == expected and initial["revision"] == 0
        assert alice.request(old_get, {})["payload"]["emoji_status"] == expected
        cleared = alice.request(MessageType.EMOJI_STATUS_SET_REQUEST, {"text": "", "revision": 0})["payload"]
        assert not cleared["text"] and cleared["revision"] == (1 if expected else 0)
        assert alice.request(old_get, {})["payload"]["emoji_status"] == ""
        assert app.state.account_features[alice.actor]["emoji_status"] == raw
        assert app.state.account_features[alice.actor]["other"] == "Preserved"
        committed = deepcopy(app.state.account_features)
    restored = ServerApplication(clock=lambda: now, **storage)
    assert restored.state.account_features == committed
    assert restored.emoji_status.get("u_alice", now * 1000) == cleared
    assert restored._account_features_payload("u_alice").emoji_status == ""
    print("[ok ] valid/invalid historical legacy fallback and canonical clear without destructive migration")


def verify_legacy_atomic(storage: dict[str, str]) -> None:
    now = 1_800_000_000
    app = ServerApplication(clock=lambda: now, **storage)
    app.state.account_features["u_alice"] = {"premium": True, "gifts_available": 2, "other": "Preserved"}
    app.state.account_features["u_bob"] = {"premium": False, "foreign": "Preserved"}
    get = MessageType.EMOJI_STATUS_GET_REQUEST
    old_get = MessageType.ACCOUNT_FEATURES_GET_REQUEST
    old_update = MessageType.ACCOUNT_FEATURES_UPDATE_REQUEST
    details = MessageType.PEER_PROFILE_DETAILS_REQUEST
    peer = {"conversation_id": "conv_alice_bob"}
    marker = "Legacy mixed atomic snapshot"
    request = {"emoji_status": "\u2615", "story_title": marker, "story_text": "One transaction",
               "gift_title": "Fixture metadata", "gift_recipient_user_id": "u_bob"}
    staged, release, snapshot_started, snapshot_finished, reader_started = (Event() for _ in range(5))
    original_save = app.state.save_runtime_state
    business_saves: list[dict] = []
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as observer:
        alice.login("alice")
        bob.login("bob")
        login_status_observer(observer)
        initial = alice.request(MessageType.EMOJI_STATUS_SET_REQUEST, {
            "text": "\U0001f319", "duration_seconds": 900, "revision": 0,
        })["payload"]
        observer.request(get, {})
        bob.request(details, peer)
        status_events(observer)
        status_events(bob)
        original_projection = observer.request(old_get, {})["payload"]
        before = deepcopy(app.state.account_features[alice.actor])
        foreign = deepcopy(app.state.account_features[bob.actor])

        def failed_save() -> None:
            features = app.state.account_features[alice.actor]
            if (features.get("last_story_title") == marker
                    or features.get("emoji_status_v2", {}).get("text") == "\u2615"):
                business_saves.append(deepcopy(features))
            if features.get("last_story_title") == marker:
                staged.set()
                assert release.wait(5), "Mixed legacy save was not released"
                raise OSError("Owned mixed legacy persistence failure")
            original_save()

        def snapshot() -> None:
            snapshot_started.set()
            with app.state.persistence_guard():
                app.state.users[bob.actor].bio = marker
                original_save()
            snapshot_finished.set()

        def read_projection() -> dict:
            reader_started.set()
            return observer.request(old_get, {})

        with ThreadPoolExecutor(3) as pool, patch.object(app.state, "save_runtime_state", side_effect=failed_save):
            writing = pool.submit(alice.request, old_update, request)
            reading = saved = None
            try:
                assert staged.wait(5), "Mixed legacy API did not reach its staged save"
                reading = pool.submit(read_projection)
                saved = pool.submit(snapshot)
                assert reader_started.wait(5) and snapshot_started.wait(5)
                snapshot_early = snapshot_finished.wait(.2)
                reader_early = reading.done()
            finally:
                release.set()
                failed = writing.result(timeout=8)
                projection = reading.result(timeout=8) if reading else None
                if saved:
                    saved.result(timeout=8)
            assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"
        assert len(business_saves) == 1, "Legacy mixed update committed status separately"
        assert not snapshot_early and not reader_early
        assert projection and projection["payload"] == original_projection
        assert app.state.account_features[alice.actor] == before
        assert app.state.account_features[bob.actor] == foreign
        assert observer.request(get, {})["payload"] == initial
        bob.request(details, peer)
        assert not status_events(observer) and not status_events(bob)

    restored = ServerApplication(clock=lambda: now, **storage)
    assert restored.state.account_features["u_alice"] == before
    assert restored.state.account_features["u_bob"] == foreign
    assert restored.state.users["u_bob"].bio == marker
    assert restored.emoji_status.get("u_alice", now * 1000) == initial
    committed_save = restored.state.save_runtime_state
    retry_saves: list[dict] = []

    def count_save() -> None:
        if restored.state.account_features["u_alice"].get("last_story_title") == marker:
            retry_saves.append(deepcopy(restored.state.account_features["u_alice"]))
        committed_save()

    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as observer:
        alice.login("alice")
        bob.login("bob")
        login_status_observer(observer)
        observer.request(get, {})
        bob.request(details, peer)
        status_events(observer)
        status_events(bob)
        with patch.object(restored.state, "save_runtime_state", side_effect=count_save):
            retried = alice.request(old_update, request)
        assert retried["type"] == "account_features_response" and len(retry_saves) == 1
        assert retried["payload"]["stories_count"] == 1 and retried["payload"]["gifts_available"] == 1
        result = alice.request(get, {})["payload"]
        assert result == {"text": "\u2615", "expires_at_ms": 0, "premium": True, "revision": 2}
        assert retried["payload"]["emoji_status"] == result["text"]
        verify_status_notices(observer, bob, alice, result)
        committed = deepcopy(restored.state.account_features)
    reloaded = ServerApplication(clock=lambda: now, **storage)
    assert reloaded.state.account_features == committed
    assert reloaded.state.account_features["u_bob"] == foreign
    assert reloaded.state.users["u_bob"].bio == marker
    print("[ok ] legacy single mixed save, blocked reader/snapshot, exact rollback/reload and atomic retry notices")


def verify_duration_contract(storage: dict[str, str]) -> None:
    now = 1_800_000_000
    app = ServerApplication(clock=lambda: now, **storage)
    app.state.account_features["u_alice"] = {"premium": True}
    get = MessageType.EMOJI_STATUS_GET_REQUEST
    set_status = MessageType.EMOJI_STATUS_SET_REQUEST
    durations = (900, 1800, 3600, 7200, 10800, 14400, 28800, 43200,
                 86400, 172800, 259200, 604800, 1209600, 2678400, 5356800, 8035200)
    with local_server(app) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        for revision, seconds in enumerate(durations):
            response = alice.request(set_status, {
                "text": "\U0001f319", "duration_seconds": seconds, "revision": revision,
            })
            assert response["type"] == "emoji_status_response"
            assert response["payload"] == {
                "text": "\U0001f319", "expires_at_ms": (now + seconds) * 1000,
                "premium": True, "revision": revision + 1,
            }
            restored = ServerApplication(clock=lambda: now, **storage)
            assert restored.emoji_status.get(alice.actor, now * 1000) == response["payload"]
        committed = deepcopy(app.state.account_features)
        canonical = alice.request(get, {})["payload"]
        for seconds in (-1, True, 1.5, "7200", 8035201):
            invalid = alice.request(set_status, {
                "text": "\U0001f319", "duration_seconds": seconds, "revision": 16,
            })
            assert invalid["type"] == "error"
            assert invalid["payload"]["code"] == "invalid_input_payload"
            assert alice.request(get, {})["payload"] == canonical
            assert app.state.account_features == committed
            restored = ServerApplication(clock=lambda: now, **storage)
            assert restored.state.account_features == committed
        assert alice.request(set_status, {
            "text": "", "duration_seconds": 7200, "revision": 16,
        })["payload"]["code"] == "invalid_input_payload"
        assert app.state.account_features == committed
        restored = ServerApplication(clock=lambda: now, **storage)
        assert restored.state.account_features == committed
        assert alice.request(get, {})["payload"] == canonical
    print("[ok ] all16 source durations, exact expiry/reload and atomic invalid duration refusal")


def verify_source_catalog_atomic(**storage: str) -> None:
    now = 1_800_000_000
    config = EmojiStatusCatalogConfig(owner_user_id="u_bob", default_set_short_name="atomic_sources")
    app = ServerApplication(clock=lambda: now, emoji_status_catalog=config, **storage)
    app.state.account_features["u_alice"] = {"premium": True}
    staged, release, reading, finished = Event(), Event(), Event(), Event()
    read = MessageType.EMOJI_STATUS_CATALOG_REQUEST
    with (local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob,
          Peer(endpoint) as observer):
        alice.login("alice")
        bob.login("bob")
        session = observer.request(MessageType.LOGIN_REQUEST, {
            "username": "alice", "password": "alice_pw", "device_id": "atomic-source-reader",
        })["payload"]
        observer.credential, observer.actor = session["session_id"], session["user_id"]
        items = publish_status_documents(bob, alice, "atomic_sources")
        before = alice.request(read, {})["payload"]
        committed = deepcopy(app.state.account_features)
        original_save = app.state.save_runtime_state

        def failed_save() -> None:
            assert app.state.account_features["u_alice"]["emoji_status_v2"]["revision"] == 1
            staged.set()
            assert release.wait(5), "Atomic source save fault was not released"
            raise OSError("Owned source catalogue persistence interruption")

        def read_catalog() -> dict:
            reading.set()
            try:
                return observer.request(read, {})
            finally:
                finished.set()

        request = {"document_id": items[0]["id"], "revision": 0}
        with ThreadPoolExecutor(2) as pool, patch.object(app.state, "save_runtime_state", side_effect=failed_save):
            writer = pool.submit(alice.request, MessageType.EMOJI_STATUS_DOCUMENT_SET_REQUEST, request)
            reader = None
            try:
                assert staged.wait(5)
                reader = pool.submit(read_catalog)
                assert reading.wait(5)
                assert not finished.wait(.2)
            finally:
                release.set()
            assert writer.result(5)["payload"]["code"] == "unknown"
            assert reader is not None and reader.result(5)["payload"] == before
        assert app.state.account_features == committed
        restored = ServerApplication(clock=lambda: now, emoji_status_catalog=config, **storage)
        assert restored.emoji_status.catalog("u_alice", now * 1000) == before
        with patch.object(app.state, "save_runtime_state", wraps=original_save) as saved:
            assert alice.request(MessageType.EMOJI_STATUS_DOCUMENT_SET_REQUEST, request)["type"] == "emoji_status_response"
            assert saved.call_count == 1
        after = observer.request(read, {})["payload"]
        assert after["status"]["revision"] == 1
        assert after["current_item"] == after["recent"][0] == after["default"][0]
        restored = ServerApplication(clock=lambda: now, emoji_status_catalog=config, **storage)
        assert restored.emoji_status.catalog("u_alice", now * 1000) == after
    print("[ok ] source catalogue blocks staged status/Recent write, exact failed rollback/reload, one-save retry")


def verify_source_catalog(**storage: str) -> None:
    now = 1_800_000_000
    config = EmojiStatusCatalogConfig(owner_user_id="u_bob", default_set_short_name="Source_symbols",
                                    colored_set_short_name="source_symbols")
    assert config.default_set_short_name == "source_symbols"
    for options in ({"default_set_short_name": "source_symbols"}, {"owner_user_id": None},
                    {"owner_user_id": "u_bob", "colored_set_short_name": "bad/name"},
                    {"owner_user_id": "u_bob", "default_set_short_name": True}):
        try:
            EmojiStatusCatalogConfig(**options)
        except ValueError:
            pass
        else:
            raise AssertionError("Invalid trusted source configuration accepted")
    app = ServerApplication(clock=lambda: now, emoji_status_catalog=config, **storage)
    app.state.account_features["u_alice"] = {"premium": True, "preserved": "Source owner"}
    read = MessageType.EMOJI_STATUS_CATALOG_REQUEST
    with (local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob,
          Peer(endpoint) as stranger):
        alice.login("alice")
        bob.login("bob")
        before = deepcopy(app.state.account_features)
        with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as saved:
            empty = alice.request(read, {})["payload"]
            assert not empty["colored"] and not empty["default"] and not empty["recent"]
            assert empty["current_item"] is None and saved.call_count == 0
        assert app.state.account_features == before
        assert stranger.request(read, {})["type"] == "error"
        error(alice, read, {"actor": "u_bob"}, "conversation_permission_denied")
        for invalid in (True, 1, None, [], {}):
            error(alice, read, {"actor": invalid}, "invalid_input_payload")
        items = publish_status_documents(bob, alice, "source_symbols", count=9, title="Source symbols")
        identifiers = [item["id"] for item in items]
        page = alice.request(read, {})["payload"]
        assert page["colored"] == page["default"] == items
        assert not page["recent"] and page["current_item"] is None
        # A publication alone does not grant the publisher an operator role.
        unconfigured = ServerApplication(clock=lambda: now, **storage)
        assert not unconfigured.emoji_status.catalog("u_alice", now * 1000)["default"]
        foreign = ServerApplication(clock=lambda: now, emoji_status_catalog=EmojiStatusCatalogConfig(
            owner_user_id="u_alice", default_set_short_name="source_symbols"), **storage)
        assert not foreign.emoji_status.catalog("u_alice", now * 1000)["default"]
        regular_source = upload_sticker(bob)
        app.sticker_library.publish_set("u_bob", "Regular source", "regular_source",
                                       [regular_source["attachment_id"]])
        regular = ServerApplication(clock=lambda: now, emoji_status_catalog=EmojiStatusCatalogConfig(
            owner_user_id="u_bob", default_set_short_name="regular_source"), **storage)
        assert not regular.emoji_status.catalog("u_alice", now * 1000)["default"]
        page = alice.request(read, {})["payload"]
        assert alice.request(MessageType.STICKER_LIBRARY_UPDATE_REQUEST, {
            "actor": alice.actor, "scope": page["scope"], "revision": page["revision"],
            "id": identifiers[0], "operation": "favorite", "enabled": True,
        })["type"] == "sticker_library_update_response"
        assert not alice.request(read, {})["payload"]["recent"]
        result = alice.request(MessageType.EMOJI_STATUS_DOCUMENT_SET_REQUEST, {
            "document_id": identifiers[0], "revision": 0,
        })
        assert result["type"] == "emoji_status_response", result
        chosen = alice.request(read, {})["payload"]
        assert [item["id"] for item in chosen["recent"]] == [identifiers[0]]
        assert chosen["current_item"] == chosen["recent"][0] == chosen["default"][0]
        assert chosen["current_item"]["favorite"] and not chosen["status"]["document"]["favorite"]
        assert not bob.request(read, {})["payload"]["recent"]
        restored = ServerApplication(clock=lambda: now, emoji_status_catalog=config, **storage)
        assert restored.emoji_status.catalog("u_alice", now * 1000) == chosen
        assert bob.request(MessageType.STICKER_SET_WITHDRAW_REQUEST, {
            "actor": bob.actor, "set_id": items[0]["document_media"]["sticker"]["set_id"], "revision": 1,
        })["type"] == "sticker_set_withdraw_response"
        withdrawn = alice.request(read, {})["payload"]
        assert not withdrawn["colored"] and not withdrawn["default"]
        assert withdrawn["recent"] == chosen["recent"]
        assert withdrawn["current_item"] == chosen["current_item"]
        fetched = alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": identifiers[0]})
        assert fetched["type"] == "attachment_fetch_response"
        assert len(base64.b64decode(fetched["payload"]["content_b64"])) == items[0]["size_bytes"]
        restored = ServerApplication(clock=lambda: now, emoji_status_catalog=config, **storage)
        assert restored.emoji_status.catalog("u_alice", now * 1000) == withdrawn
        assert restored.state.account_features["u_alice"]["preserved"] == "Source owner"
    print("[ok ] trusted source config/auth/order/favorite privacy/status-only Recent/withdrawal/durable bytes")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="telegram-emoji-status-") as directory:
        verify(db_file=str(Path(directory) / "status.sqlite"))
        print("[ok ] SQLite entitlement, validation, device updates, rollback, expiry and clearing")
        verify(state_file=str(Path(directory) / "status.json"))
        print("[ok ] JSON entitlement, validation, device updates, rollback, expiry and clearing")
        for operation in ("set", "replace", "clear"):
            verify_snapshot({"db_file": str(Path(directory) / f"{operation}.sqlite")}, operation)
            verify_snapshot({"state_file": str(Path(directory) / f"{operation}.json")}, operation)
        verify_duration_contract({"db_file": str(Path(directory) / "durations.sqlite")})
        verify_duration_contract({"state_file": str(Path(directory) / "durations.json")})
        verify_legacy_api({"db_file": str(Path(directory) / "legacy.sqlite")})
        verify_legacy_api({"state_file": str(Path(directory) / "legacy.json")})
        verify_legacy_atomic({"db_file": str(Path(directory) / "legacy-atomic.sqlite")})
        verify_legacy_atomic({"state_file": str(Path(directory) / "legacy-atomic.json")})
        for kind, raw in (("valid", "\U0001f319"), ("invalid", "plain status")):
            verify_legacy_fallback({"db_file": str(Path(directory) / f"fallback-{kind}.sqlite")}, raw)
            verify_legacy_fallback({"state_file": str(Path(directory) / f"fallback-{kind}.json")}, raw)
        verify_documents(state_file=str(Path(directory) / "documents-inline.json"))
        verify_document_recent_removal(state_file=str(Path(directory) / "recent-inline.json"))
        for kind in ("sqlite", "json"):
            suffix = "sqlite" if kind == "sqlite" else "json"
            key = "db_file" if kind == "sqlite" else "state_file"
            verify_source_catalog(**{key: str(Path(directory) / f"source-catalog.{suffix}"),
                                      "attachment_dir": str(Path(directory) / f"source-catalog-{kind}-media")})
            verify_source_catalog_atomic(**{key: str(Path(directory) / f"source-atomic.{suffix}"),
                                             "attachment_dir": str(Path(directory) / f"source-atomic-{kind}-media")})
            verify_documents(**{key: str(Path(directory) / f"documents.{suffix}"),
                                "attachment_dir": str(Path(directory) / f"documents-{kind}-media")})
            verify_document_eviction(**{key: str(Path(directory) / f"eviction.{suffix}"),
                                       "attachment_dir": str(Path(directory) / f"eviction-{kind}-media")})
            verify_document_recent_removal(**{key: str(Path(directory) / f"recent-remove.{suffix}"),
                                             "attachment_dir": str(Path(directory) / f"recent-remove-{kind}-media")})
            verify_document_recent_snapshot(**{key: str(Path(directory) / f"recent-snapshot.{suffix}"),
                                              "attachment_dir": str(Path(directory) / f"recent-snapshot-{kind}-media")})
            for operation in ("set", "replace", "clear"):
                verify_snapshot({key: str(Path(directory) / f"document-{operation}.{suffix}")}, operation, True)

"""Real delegated static main/public photos, privacy and durable authority."""
from __future__ import annotations

import argparse
import base64
from copy import deepcopy
from dataclasses import asdict
import hashlib
import json
import multiprocessing
from pathlib import Path
import struct
import sys
import threading
from unittest.mock import patch
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_business_bot_chats import CHAT, connect, get, update
from scripts.validate_business_bot_execution import child_service, connections, fixture, incoming
from scripts.validate_business_bot_name import sdk_run
from scripts.validate_business_bots import error, payload
from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType

SET_PHOTO = MessageType.BUSINESS_BOT_SET_PHOTO_REQUEST
RESPONSE = "business_bot_set_photo_response"


def photo_png(red: int = 21, green: int = 32, blue: int = 173) -> bytes:
    def chunk(name: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))
    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", struct.pack(">IIBBBBB", 32, 32, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress((b"\x00" + bytes([red, green, blue]) * 32) * 32))
            + chunk(b"IEND", b""))


def intent(connection: dict, image: bytes = b"") -> dict:
    return {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
            "content_b64": base64.b64encode(image).decode("ascii")}


def photo_state(app: ServerApplication) -> dict:
    return deepcopy({"users": {key: asdict(value) for key, value in app.state.users.items()},
                     "blobs": app.state.avatar_blobs, "features": app.state.account_features,
                     "account_settings": app.state.account_settings})


def sdk(endpoint: tuple, binary: Path | None, directory: Path, connection: dict,
        name: str, image: bytes = b"", **extra) -> None:
    path = directory / (name + ".png")
    if image:
        path.write_bytes(image)
    sdk_run(binary, endpoint, directory, {"mode": "set-photo", "owner_user_id": "u_alice",
        "connection_id": connection["connection_id"], "png_file": str(path.resolve()) if image else "",
        **extra}, name)


def malformed_acks(app, endpoint: tuple, directory: Path, binary: Path | None,
                   connection: dict, *, public_photo: bool = False) -> int:
    route = MessageType.BUSINESS_BOT_SET_PUBLIC_PHOTO_REQUEST if public_photo else SET_PHOTO
    expected_response = "business_bot_set_public_photo_response" if public_photo else RESPONSE
    if binary is None:
        return 0
    original = app.dispatch
    cases = [("payload", key, value) for key, value in [
        ("bot_user_id", "u_bob"), ("owner_user_id", "u_bob"), ("connection_id", "stale"),
        ("configuration_revision", 0), ("configuration_revision", 2),
        ("execution_permissions", 1), ("execution_permissions", 128),
        ("execution_permissions", 257), ("changed", 1), ("photo_ids", ["private"]),
        ("current_photo_id", "private"), ("content_b64", "private")]]
    cases += [("envelope", "actor_user_id", "u_bob"), ("envelope", "session_id", "foreign"),
              ("envelope", "type", "profile_response")]
    if public_photo:
        cases += [("envelope", "type", "business_bot_set_photo_response"),
                  ("payload", "is_public", False)]
    for index, (scope, key, value) in enumerate(cases):
        seen = []
        def corrupted(message, **kwargs):
            response = original(message, **kwargs)
            if message.get("type") == route.value:
                assert response["type"] == expected_response and not response["payload"]["changed"]
                response = deepcopy(response)
                (response["payload"] if scope == "payload" else response)[key] = value
                seen.append(True)
            return response
        before = photo_state(app)
        with patch.object(app, "dispatch", corrupted):
            sdk(endpoint, binary, directory, connection, "malformed-" + str(index),
                expected_error="bad_response",
                mode="set-public-photo" if public_photo else "set-photo")
        assert seen == [True] and photo_state(app) == before
    return len(cases)


def restart(options: dict, registrations: tuple, connection: dict, expected: dict) -> None:
    context = multiprocessing.get_context("spawn")
    ready, release = context.Queue(), context.Event()
    process = context.Process(target=child_service, args=(options, registrations, ready, release))
    process.start()
    try:
        started = ready.get(timeout=15)
        with Peer(started["endpoint"]) as owner, Peer(started["endpoint"]) as bot:
            owner.login("alice")
            bot.login("studio")
            assert payload(owner.request(MessageType.PROFILE_PHOTOS_GET_REQUEST, {}),
                           "profile_photos_response") == expected
            assert connections(bot)["connections"][0]["connection_id"] == connection["connection_id"]
            assert payload(bot.request(SET_PHOTO, intent(connection)), RESPONSE)["changed"]
    finally:
        release.set()
        process.join(15)
    assert process.exitcode == 0
    restored = ServerApplication(**options, business_bot_registrations=registrations,
                                 business_bot_execution_enabled=True)
    assert restored.chat_service.profile_photos("u_alice")["current_photo_id"] == ""
    assert not any(photo.user_id == "u_alice" for photo in restored.state.avatar_blobs.values())


def check_store(label: str, directory: Path, binary: Path | None) -> dict:
    directory.mkdir()
    options = {} if label == "memory" else {
        "state_file" if label == "json" else "db_file": str(directory / ("state.json" if label == "json" else "state.sqlite3"))}
    app, registrations, identities = fixture(options)
    image, previous = photo_png(205, 45, 70), photo_png(20, 170, 110)
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot, Peer(endpoint) as bob:
        owner.login("alice")
        bot.login("studio")
        bob.login("bob")
        connect(owner, identities["studio"], permissions=129)
        connection = connections(bot)["connections"][0]
        assert connection["execution_permissions"] == 129 and get(owner)["execution_permissions"] == 1
        before = photo_state(app)
        malformed = malformed_acks(app, endpoint, directory, binary, connection)
        assert photo_state(app) == before
        with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as save:
            assert not payload(bot.request(SET_PHOTO, intent(connection)), RESPONSE)["changed"]
            assert save.call_count == 0
        for value in [None, 1, [], "!bad-base64!", base64.b64encode(b"not png").decode()]:
            error(bot.request(SET_PHOTO, {**intent(connection), "content_b64": value}), "invalid_attachment_payload")
        error(bot.request(SET_PHOTO, {**intent(connection), "is_public": True}))
        assert photo_state(app) == before
        error(owner.request(SET_PHOTO, intent(connection, image)), "conversation_permission_denied")
        error(bob.request(SET_PHOTO, intent(connection, image)), "conversation_permission_denied")
        before = photo_state(app)
        for context in (patch.object(app.business_bots, "execution_enabled", False),
                        patch.dict(app.state.account_features["u_alice"], {"premium": False}),
                        patch.dict(app.business_bots._registrations, {}, clear=True)):
            with context:
                error(bot.request(SET_PHOTO, intent(connection, image)), "conversation_permission_denied")
            assert photo_state(app) == before
        original_id = payload(owner.request(MessageType.AVATAR_UPLOAD_REQUEST,
            {"content_b64": base64.b64encode(previous).decode()}), "avatar_upload_response")["avatar_attachment_id"]
        before = photo_state(app)
        for data in [image, b""]:
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned photo fault")):
                error(bot.request(SET_PHOTO, intent(connection, data)), "unknown")
            assert photo_state(app) == before
        with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as save:
            changed = payload(bot.request(SET_PHOTO, intent(connection, image)), RESPONSE)
            assert save.call_count == 1 and changed["changed"]
        assert set(changed) == {"bot_user_id", "owner_user_id", "connection_id",
                                "configuration_revision", "execution_permissions", "changed"}
        new_id = app.state.users["u_alice"].avatar_attachment_id
        assert new_id != original_id and app.state.avatar_blobs[new_id].content_b64 == intent(connection, image)["content_b64"]
        assert app.chat_service.profile_photos("u_alice")["photo_ids"] == [new_id, original_id]
        owner.request(MessageType.PROFILE_PHOTOS_GET_REQUEST, {})
        assert any(event["type"] == "peer_profile_photo_changed"
                   and event["payload"] == {"user_id": "u_alice"} for event in owner.pending)
        # Default policy denies a Bot prior/main-photo reads despite write authority.
        assert payload(bot.request(MessageType.USER_AVATAR_GET_REQUEST, {"user_id": "u_alice"}), "user_avatar_response")["avatar_attachment_id"] == ""
        assert payload(bot.request(MessageType.PROFILE_PHOTOS_GET_REQUEST, {}), "profile_photos_response")["photo_ids"] == []
        privacy = payload(owner.request(MessageType.PROFILE_PHOTO_PRIVACY_GET_REQUEST, {}),
                          "profile_photo_privacy_response")
        visible = payload(owner.request(MessageType.PROFILE_PHOTO_PRIVACY_UPDATE_REQUEST,
            {"revision": privacy["revision"], "audience": "everybody"}), "profile_photo_privacy_response")
        bob.request(MessageType.USER_AVATAR_GET_REQUEST, {"user_id": "u_alice"})
        bob.pending.clear()
        assert payload(bot.request(SET_PHOTO, intent(connection)), RESPONSE)["changed"]
        assert app.state.users["u_alice"].avatar_attachment_id == original_id
        assert new_id not in app.state.avatar_blobs and original_id in app.state.avatar_blobs
        assert payload(bob.request(MessageType.USER_AVATAR_GET_REQUEST, {"user_id": "u_alice"}),
                       "user_avatar_response")["avatar_attachment_id"] == original_id
        assert any(event["type"] == "peer_profile_photo_changed"
                   and event["payload"] == {"user_id": "u_alice"} for event in bob.pending)
        error(bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": new_id}),
              "unknown_attachment")
        payload(owner.request(MessageType.PROFILE_PHOTO_PRIVACY_UPDATE_REQUEST,
            {"revision": visible["revision"], "audience": "nobody"}), "profile_photo_privacy_response")
        error(bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": original_id}),
              "attachment_access_denied")
        assert payload(bot.request(SET_PHOTO, intent(connection)), RESPONSE)["changed"]
        assert not app.chat_service.profile_photos("u_alice")["photo_ids"]
        sdk(endpoint, binary, directory, connection, "sdk-set", image)
        if binary:
            assert app.state.avatar_blobs[app.state.users["u_alice"].avatar_attachment_id].content_b64 == intent(connection, image)["content_b64"]
            sdk(endpoint, binary, directory, connection, "sdk-remove")
            sdk(endpoint, binary, directory, connection, "sdk-noop", expected_changed=0)
        # Message pause and recipient exclusion do not grant or revoke global128.
        incoming(bob, "Owned recent message")
        connect(owner, identities["studio"], permissions=131)
        payload(update(owner, get(owner), "pause"), "business_bot_chat_response")
        connection = connections(bot)["connections"][0]
        payload(bot.request(SET_PHOTO, intent(connection, image)), RESPONSE)
        connect(owner, identities["studio"], permissions=129,
            recipients={"all_except": True, "include_types": [], "include_users": [],
                        "exclude_types": [], "exclude_users": ["u_bob"]})
        connection = connections(bot)["connections"][0]
        payload(bot.request(SET_PHOTO, intent(connection)), RESPONSE)
        for owner_id, cid in [("u_bob", connection["connection_id"]), ("u_alice", "stale")]:
            error(bot.request(SET_PHOTO, {**intent(connection, image), "owner_user_id": owner_id,
                                        "connection_id": cid}), "conversation_permission_denied")
        for feature, value in [("premium", False), ("premium", True)]:
            app.state.account_features["u_alice"][feature] = value
            if not value:
                before = photo_state(app)
                error(bot.request(SET_PHOTO, intent(connection, image)), "conversation_permission_denied")
                assert photo_state(app) == before
        old = connection
        connect(owner, identities["studio"], permissions=1)
        before = photo_state(app)
        error(bot.request(SET_PHOTO, intent(old, image)), "conversation_permission_denied")
        error(bot.request(SET_PHOTO, intent(connections(bot)["connections"][0], image)), "conversation_permission_denied")
        assert photo_state(app) == before
        connect(owner, identities["studio"], permissions=129)
        connection = connections(bot)["connections"][0]
        payload(bot.request(SET_PHOTO, intent(connection, image)), RESPONSE)
        expected = app.chat_service.profile_photos("u_alice")
    if options:
        restart(options, registrations, connection, expected)
    return {"store": label, "history_fallback_bytes_rollback_noop": True,
            "malformed_acks": malformed, "durable_new_process": bool(options),
            "minimal129_pause_exclusion_independent": True, "private_history_not_granted": True}


def check_legacy() -> list[int]:
    app, _, identities = fixture({})
    seen = []
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot:
        owner.login("alice")
        bot.login("studio")
        for ceiling in (3, 7, 15, 31, 63, 127):
            connect(owner, identities["studio"], permissions=255)
            app.state.account_features["u_alice"]["business_bot_runtime"]["activation_permissions"] = ceiling
            app.state.save_runtime_state()
            before = photo_state(app)
            assert connections(bot)["connections"][0]["execution_permissions"] == ceiling
            connect(owner, identities["studio"], permissions=255)
            assert photo_state(app) == before
            connection = connections(bot)["connections"][0]
            error(bot.request(SET_PHOTO, intent(connection, photo_png())), "conversation_permission_denied")
            error(bot.request(MessageType.BUSINESS_BOT_SET_PUBLIC_PHOTO_REQUEST,
                              intent(connection, photo_png())), "conversation_permission_denied")
            assert photo_state(app) == before
            # Internal restrictive cleanup cannot silently activate a new right.
            payload(update(owner, get(owner), "remove"), "business_bot_chat_response")
            assert app.state.account_features["u_alice"]["business_bot_runtime"]["activation_permissions"] == ceiling
            connect(owner, identities["studio"], permissions=129)
            assert app.state.account_features["u_alice"]["business_bot_runtime"]["activation_permissions"] == 511
            seen.append(ceiling)
    return seen


def check_authority_race(*, public_photo: bool = False) -> dict:
    route = MessageType.BUSINESS_BOT_SET_PUBLIC_PHOTO_REQUEST if public_photo else SET_PHOTO
    response_name = "business_bot_set_public_photo_response" if public_photo else RESPONSE
    app, _, identities = fixture({})
    entered, release, attempted, revoked = (threading.Event() for _ in range(4))
    save, dispatch = app.state.save_runtime_state, app.dispatch
    errors, results = [], {}
    def held_save():
        if not entered.is_set():
            entered.set()
            assert release.wait(10), "Owned photo save not released"
        save()
    def traced(message, **kwargs):
        if message.get("type") == MessageType.BUSINESS_BOTS_UPDATE_REQUEST.value:
            attempted.set()
        return dispatch(message, **kwargs)
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot:
        owner.login("alice")
        bot.login("studio")
        connect(owner, identities["studio"], permissions=129)
        connection = connections(bot)["connections"][0]
        current = payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))
        def write():
            try:
                results["photo"] = payload(bot.request(route, intent(connection, photo_png())), response_name)
            except BaseException as exc:
                errors.append(repr(exc))
        def revoke():
            try:
                desired = deepcopy(current["configuration"])
                desired["permissions"] = 1
                results["revoke"] = payload(owner.request(MessageType.BUSINESS_BOTS_UPDATE_REQUEST,
                    {"revision": current["revision"], "configuration": desired}))
                revoked.set()
            except BaseException as exc:
                errors.append(repr(exc))
        with patch.object(app.state, "save_runtime_state", held_save), patch.object(app, "dispatch", traced):
            writer = threading.Thread(target=write)
            revoker = threading.Thread(target=revoke)
            writer.start()
            try:
                assert entered.wait(5)
                revoker.start()
                assert attempted.wait(5) and not revoked.wait(.1)
            finally:
                release.set()
                writer.join(10)
                if revoker.ident:
                    revoker.join(10)
        assert not writer.is_alive() and not revoker.is_alive() and not errors, errors
        assert results["photo"]["changed"] and revoked.is_set()
        before = photo_state(app)
        error(bot.request(route, intent(connection, photo_png())), "conversation_permission_denied")
        assert photo_state(app) == before
    return {"held_save_serializes_revoke": True, "old_cid_denied_unchanged": True}


def restart_public(options: dict, registrations: tuple, connection: dict,
                   expected_rule: dict, expected_main: dict, image: bytes,
                   binary: Path | None, directory: Path) -> None:
    context = multiprocessing.get_context("spawn")
    ready, release = context.Queue(), context.Event()
    process = context.Process(target=child_service, args=(options, registrations, ready, release))
    process.start()
    try:
        address = ready.get(timeout=10)
        assert address["pid"] == process.pid != multiprocessing.current_process().pid
        endpoint = tuple(address["endpoint"])
        with Peer(endpoint) as owner, Peer(endpoint) as bot, Peer(endpoint) as bob:
            owner.login("alice")
            bot.login("studio")
            bob.login("bob")
            assert payload(owner.request(MessageType.PROFILE_PHOTO_PRIVACY_GET_REQUEST, {}),
                           "profile_photo_privacy_response") == expected_rule
            assert payload(owner.request(MessageType.PROFILE_PHOTOS_GET_REQUEST, {}),
                           "profile_photos_response") == expected_main
            visible = payload(bob.request(MessageType.USER_AVATAR_GET_REQUEST, {"user_id": "u_alice"}),
                              "user_avatar_response")["avatar_attachment_id"]
            assert visible == expected_rule["public_avatar_attachment_id"]
            fetched = payload(bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                         {"attachment_id": visible}), "attachment_fetch_response")
            assert base64.b64decode(fetched["content_b64"]) == image
            if binary:
                sdk(endpoint, binary, directory, connection, "public-child-remove",
                    mode="set-public-photo")
            else:
                assert payload(bot.request(MessageType.BUSINESS_BOT_SET_PUBLIC_PHOTO_REQUEST,
                                           intent(connection)),
                               "business_bot_set_public_photo_response")["changed"]
            cleared = payload(owner.request(MessageType.PROFILE_PHOTO_PRIVACY_GET_REQUEST, {}),
                              "profile_photo_privacy_response")
            assert not cleared["public_avatar_attachment_id"]
    finally:
        release.set()
        process.join(15)
    assert process.exitcode == 0
    restored = ServerApplication(**options, business_bot_registrations=registrations,
                                 business_bot_execution_enabled=True)
    assert restored.chat_service.profile_photos("u_alice") == expected_main
    assert restored.chat_service.profile_photo_privacy.get("u_alice") == cleared
    assert visible not in restored.state.avatar_blobs


def check_public_store(label: str, directory: Path, binary: Path | None) -> dict:
    directory.mkdir()
    options = {} if label == "memory" else {
        "state_file" if label == "json" else "db_file": str(
            directory / ("state.json" if label == "json" else "state.sqlite3"))}
    app, registrations, identities = fixture(options)
    route = MessageType.BUSINESS_BOT_SET_PUBLIC_PHOTO_REQUEST
    response = "business_bot_set_public_photo_response"
    privacy_get = MessageType.PROFILE_PHOTO_PRIVACY_GET_REQUEST
    privacy_update = MessageType.PROFILE_PHOTO_PRIVACY_UPDATE_REQUEST
    red, blue, green = photo_png(205, 45, 70), photo_png(30, 85, 210), photo_png(20, 170, 110)
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot, Peer(endpoint) as bob:
        owner.login("alice")
        bot.login("studio")
        bob.login("bob")
        connect(owner, identities["studio"], permissions=129)
        connection = connections(bot)["connections"][0]
        assert connection["execution_permissions"] == 129
        groups = []
        for title in ("Public preserved allow group", "Public preserved deny group"):
            groups.append(payload(owner.request(MessageType.CONVERSATION_CREATE, {
                "title": title, "peer_kind": "group", "participant_user_ids": [bob.actor],
            }), "conversation_updated")["conversation_id"])
        current = payload(owner.request(privacy_get, {}), "profile_photo_privacy_response")
        rule = payload(owner.request(privacy_update, {
            "revision": current["revision"], "audience": "contacts",
            "always": [identities["studio_extra"]], "never": [bob.actor],
            "always_group_ids": groups[:1], "never_group_ids": groups[1:],
        }), "profile_photo_privacy_response")
        for image in (red, green):
            payload(owner.request(MessageType.AVATAR_UPLOAD_REQUEST, {
                "content_b64": base64.b64encode(image).decode("ascii"),
            }), "avatar_upload_response")
        main = app.chat_service.profile_photos("u_alice")
        main_users = deepcopy(app.state.users)
        invariant = {key: value for key, value in rule.items()
                     if key not in ("revision", "public_avatar_attachment_id")}

        def assert_main_and_rules() -> dict:
            assert app.chat_service.profile_photos("u_alice") == main
            assert app.state.users == main_users
            saved = payload(owner.request(privacy_get, {}), "profile_photo_privacy_response")
            assert {key: saved[key] for key in invariant} == invariant
            return saved

        malformed = malformed_acks(app, endpoint, directory, binary, connection, public_photo=True)
        before = photo_state(app)
        for actor in (owner, bob):
            error(actor.request(route, intent(connection, red)), "conversation_permission_denied")
        for context in (patch.object(app.business_bots, "execution_enabled", False),
                        patch.dict(app.state.account_features["u_alice"], {"premium": False}),
                        patch.dict(app.business_bots._registrations, {}, clear=True)):
            with context:
                error(bot.request(route, intent(connection, red)), "conversation_permission_denied")
            assert photo_state(app) == before
        runtime = app.state.account_features["u_alice"]["business_bot_runtime"]
        for ceiling in (3, 7, 15, 31, 63, 127):
            with patch.dict(runtime, {"activation_permissions": ceiling}):
                old = photo_state(app)
                error(bot.request(route, intent(connection, red)), "conversation_permission_denied")
                assert photo_state(app) == old
        for value in (None, 1, [], "!base64!", base64.b64encode(b"not PNG").decode()):
            error(bot.request(route, {**intent(connection), "content_b64": value}),
                  "invalid_attachment_payload")
        error(bot.request(route, {**intent(connection, red), "is_public": True}))
        assert photo_state(app) == before
        with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as save:
            assert not payload(bot.request(route, intent(connection)), response)["changed"]
            assert save.call_count == 0
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned public fault")):
            error(bot.request(route, intent(connection, red)), "unknown")
        assert photo_state(app) == before
        with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as save:
            ack = payload(bot.request(route, intent(connection, red)), response)
            assert save.call_count == 1 and ack["changed"]
        assert set(ack) == {"bot_user_id", "owner_user_id", "connection_id",
                            "configuration_revision", "execution_permissions", "changed"}
        saved = assert_main_and_rules()
        first = saved["public_avatar_attachment_id"]
        assert first and first not in main["photo_ids"]
        assert any(event["type"] == "profile_photo_privacy_changed" and event["payload"] == saved
                   for event in owner.pending)
        assert not any(event["type"] == "profile_photo_privacy_changed" for event in bot.pending)
        error(owner.request(privacy_update, rule), "profile_photo_privacy_conflict")
        visible = payload(bob.request(MessageType.USER_AVATAR_GET_REQUEST, {"user_id": "u_alice"}),
                          "user_avatar_response")["avatar_attachment_id"]
        assert visible == first
        assert payload(bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": first}),
                       "attachment_fetch_response")["content_b64"] == base64.b64encode(red).decode()
        error(bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                          {"attachment_id": main["current_photo_id"]}), "attachment_access_denied")
        if binary:
            sdk(endpoint, binary, directory, connection, "public-blue", blue, mode="set-public-photo")
        else:
            payload(bot.request(route, intent(connection, blue)), response)
        saved = assert_main_and_rules()
        second = saved["public_avatar_attachment_id"]
        assert second != first and first not in app.state.avatar_blobs
        error(owner.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": first}),
              "unknown_attachment")
        visible_rule = payload(owner.request(privacy_update, {
            **saved, "audience": "everybody", "never": [], "never_group_ids": [],
        }), "profile_photo_privacy_response")
        payload(bot.request(route, intent(connection, red)), response)
        visible_saved = payload(owner.request(privacy_get, {}), "profile_photo_privacy_response")
        assert {key: visible_saved[key] for key in invariant} == {
            key: visible_rule[key] for key in invariant}
        assert app.chat_service.profile_photos("u_alice") == main and app.state.users == main_users
        assert payload(bob.request(MessageType.USER_AVATAR_GET_REQUEST, {"user_id": "u_alice"}),
                       "user_avatar_response")["avatar_attachment_id"] == main["current_photo_id"]
        assert payload(bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                   {"attachment_id": main["current_photo_id"]}),
                       "attachment_fetch_response")["content_b64"] == base64.b64encode(green).decode()
        assert second not in app.state.avatar_blobs
        second = visible_saved["public_avatar_attachment_id"]
        payload(owner.request(privacy_update, {**visible_saved, **invariant}),
                "profile_photo_privacy_response")
        assert_main_and_rules()
        for blocker, target in ((bob, owner), (owner, bob)):
            payload(blocker.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": target.actor}),
                    "block_user_ack")
            assert not payload(bob.request(MessageType.USER_AVATAR_GET_REQUEST,
                                           {"user_id": "u_alice"}),
                               "user_avatar_response")["avatar_attachment_id"]
            error(bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": second}),
                  "attachment_access_denied")
            payload(blocker.request(MessageType.UNBLOCK_USER_REQUEST,
                                    {"target_user_id": target.actor}), "block_user_ack")
        before = photo_state(app)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned public remove fault")):
            error(bot.request(route, intent(connection)), "unknown")
        assert photo_state(app) == before
        assert payload(bot.request(route, intent(connection)), response)["changed"]
        cleared = assert_main_and_rules()
        assert not cleared["public_avatar_attachment_id"] and second not in app.state.avatar_blobs
        with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as save:
            assert not payload(bot.request(route, intent(connection)), response)["changed"]
            assert save.call_count == 0
        if binary:
            sdk(endpoint, binary, directory, connection, "public-noop", mode="set-public-photo",
                expected_changed=0)
        assert not payload(bob.request(MessageType.USER_AVATAR_GET_REQUEST, {"user_id": "u_alice"}),
                           "user_avatar_response")["avatar_attachment_id"]
        payload(bot.request(route, intent(connection, blue)), response)
        final_rule = assert_main_and_rules()
    if options:
        restart_public(options, registrations, connection, final_rule, main, blue, binary, directory)
    return {"store": label, "public_only_rule_main_history_rollback": True,
            "groups_and_direct_exceptions_preserved": True, "both_block_directions": True,
            "owner_only_privacy_snapshot": True, "legacy_ceilings_denied": [3, 7, 15, 31, 63, 127],
            "malformed_acks": malformed, "new_process": bool(options)}


def check_public_lost_ack(binary: Path | None, directory: Path) -> dict:
    if binary is None:
        return {"verified": False, "reason": "Requires freshly built typed Core SDK"}
    directory.mkdir()
    app, _, identities = fixture({})
    dropped, observed = [], []
    armed = threading.Event()
    original = app.dispatch
    def configure(server):
        dropped.append(drop_first_reply(server, lambda response: armed.is_set()
            and response.get("type") == "business_bot_set_public_photo_response", "connection_id"))
    def traced(message, **kwargs):
        if armed.is_set() and message.get("type") == "business_bot_set_public_photo_request":
            observed.append(deepcopy(message["payload"]))
        return original(message, **kwargs)
    with local_server(app, configure) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot:
        owner.login("alice")
        bot.login("studio")
        connect(owner, identities["studio"], permissions=129)
        connection = connections(bot)["connections"][0]
        payload(owner.request(MessageType.AVATAR_UPLOAD_REQUEST,
            {"content_b64": intent(connection, photo_png(20, 170, 110))["content_b64"]}),
            "avatar_upload_response")
        main = app.chat_service.profile_photos("u_alice")
        payload(bot.request(MessageType.BUSINESS_BOT_SET_PUBLIC_PHOTO_REQUEST,
                            intent(connection, photo_png())), "business_bot_set_public_photo_response")
        before = app.chat_service.profile_photo_privacy.get("u_alice")
        with patch.object(app, "dispatch", traced):
            armed.set()
            sdk(endpoint, binary, directory, connection, "lost-public-remove-ack",
                mode="set-public-photo", expected_error="transport_error")
        after = app.chat_service.profile_photo_privacy.get("u_alice")
        assert dropped == [[connection["connection_id"]]] and len(observed) == 1
        assert not after["public_avatar_attachment_id"] and after["revision"] == before["revision"] + 1
        assert before["public_avatar_attachment_id"] not in app.state.avatar_blobs
        assert app.chat_service.profile_photos("u_alice") == main
    return {"verified": True, "requests": 1, "main_unchanged": True, "uncertain_ack_not_retried": True}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path)
    args = parser.parse_args()
    args.evidence_dir.mkdir(parents=True, exist_ok=False)
    proof = {"stores": [], "public_stores": []}
    for label in ("memory", "json", "sqlite"):
        proof["stores"].append(check_store(label, args.evidence_dir / label, args.sdk_binary))
        print("[ok] actual static main Bot photo", label, flush=True)
    for label in ("memory", "json", "sqlite"):
        proof["public_stores"].append(check_public_store(
            label, args.evidence_dir / ("public-" + label), args.sdk_binary))
        print("[ok] actual static public Bot photo", label, flush=True)
    proof["legacy"] = check_legacy()
    proof["authority_race"] = check_authority_race()
    proof["public_authority_race"] = check_authority_race(public_photo=True)
    proof["public_lost_ack"] = check_public_lost_ack(
        args.sdk_binary, args.evidence_dir / "public-lost-ack")
    proof["sdk_sha256"] = hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest() if args.sdk_binary else None
    (args.evidence_dir / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()

"""Real owned Business QR photo authority, receipts, persistence and native sharing."""
from __future__ import annotations

import argparse
import base64
from contextlib import ExitStack
from copy import deepcopy
import json
import os
import shutil
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_business_link_sharing import create_link
from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_desktop_story_album_sharing import cache_replacement_fault
from scripts.validate_server_entrypoint import cli_server
from scripts.validate_story_album_sharing import entitlement_fixture, target
from scripts.validate_story_management import request
from scripts.validation_media import upload_document
from server.server.app import ServerApplication
from server.server.protocol import MessageType as T
from server.server.services.group_policy import GroupPermission

PNG = base64.b64decode("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+aN1kAAAAASUVORK5CYII=")


def preflight(peer: Peer, targets: list[dict], url: str, **options) -> list[dict]:
    payload = {"targets": targets, "filename": "qr-code.png", "mime_type": "image/png",
               "size_bytes": len(PNG), "caption": url, **options}
    return request(peer, T.MESSAGE_PHOTO_PREFLIGHT_REQUEST, payload,
                   "message_photo_preflight_response")["checks"]


def verify_authority(app: ServerApplication, alice: Peer, bob: Peer, url: str) -> int:
    count = 0

    def checked(peer: Peer, recipient: dict, code: str = "", **options) -> None:
        nonlocal count
        before = deepcopy((app.state.conversations, app.state.message_send_receipts, app.state.attachments))
        with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("Photo preflight saved")):
            row, = preflight(peer, [recipient], url, **options)
        assert row["allowed"] == (not code) and row["error_code"] == code, row
        assert row["conversation_id"] == recipient.get("conversation_id", "")
        assert row["target_user_id"] == recipient.get("target_user_id", "")
        assert before == (app.state.conversations, app.state.message_send_receipts, app.state.attachments)
        count += 1

    checked(alice, target("conv_alice_bob"))
    checked(alice, target(user=alice.actor), comment="\U0001f680Hello",
            formatting={"spans": [{"offset": 2, "length": 5, "tags": "**"}], "blocks": []})
    unknown = app.auth_service.register(username="qrnewtarget", password="qrnewtarget_pw",
        display_name="QR target", device_id="owned-qr-target")["user_id"]
    checked(alice, target(user=unknown))
    assert app.chat_service._direct_conversation(alice.actor, unknown) is None
    request(bob, T.BLOCK_USER_REQUEST, {"target_user_id": alice.actor}, "block_user_ack")
    checked(alice, target("conv_alice_bob"), "blocked_by_recipient")
    request(bob, T.UNBLOCK_USER_REQUEST, {"target_user_id": alice.actor}, "block_user_ack")
    group = request(alice, T.CONVERSATION_CREATE, {"peer_kind": "group", "title": "QR photo policy",
        "participant_user_ids": [bob.actor]}, "conversation_updated")
    group_id = group["conversation_id"]
    policy = group["group_policy"]

    def update(allowed: int, slowmode: int = 0) -> None:
        nonlocal policy
        policy = request(alice, T.GROUP_POLICY_REQUEST, {"conversation_id": group_id,
            "revision": policy["revision"], "allowed": allowed, "slowmode_seconds": slowmode},
            "group_policy_response")

    update(policy["allowed"] & ~int(GroupPermission.TEXT))
    checked(bob, target(group_id))
    checked(bob, target(group_id), "group_send_forbidden", comment="Separate comment")
    checked(alice, target(group_id), comment="Owner exemption")
    update((policy["allowed"] | int(GroupPermission.TEXT)) & ~int(GroupPermission.PHOTO))
    checked(bob, target(group_id), "group_send_forbidden")
    update(policy["allowed"] | int(GroupPermission.PHOTO), 10)
    checked(bob, target(group_id))
    checked(bob, target(group_id), "group_slow_mode", comment="Two messages")
    checked(bob, target(group_id), "group_slow_mode", comment="Two scheduled messages",
            scheduled_at_ms=int(time.time() * 1000) + 60000)
    checked(alice, target(group_id), comment="Owner exemption", scheduled_at_ms=int(time.time() * 1000) + 60000)
    request(bob, T.MESSAGE_SEND, {"conversation_id": group_id, "text": "Actual interval predecessor"}, "message_deliver")
    checked(bob, target(group_id), "group_slow_mode")
    channel = request(alice, T.CONVERSATION_CREATE, {"peer_kind": "channel", "title": "QR channel"},
                      "conversation_updated")["conversation_id"]
    checked(bob, target(channel), "conversation_access_denied")
    request(alice, T.CONVERSATION_ADD_PARTICIPANT, {"conversation_id": channel, "user_id": bob.actor}, "conversation_updated")
    checked(bob, target(channel), "channel_post_forbidden")
    request(alice, T.CONVERSATION_ROLE_UPDATE_REQUEST, {"conversation_id": channel,
        "target_user_id": bob.actor, "role": "admin"}, "conversation_updated")
    checked(bob, target(channel), comment="Admin photo/comment")
    payload = {"targets": [target("conv_alice_bob")], "filename": "qr-code.png", "mime_type": "image/png",
               "size_bytes": len(PNG), "caption": url}
    for change in ({"targets": []}, {"targets": [target("conv_alice_bob")] * 2},
                   {"targets": [{"conversation_id": "conv_alice_bob", "target_user_id": bob.actor}]},
                   {"size_bytes": True}, {"scheduled_at_ms": 1.5}, {"silent": 1},
                   {"comment": " "}, {"formatting": {"spans": [{"offset": 0, "length": 1, "tags": "**"}]}}):
        error(alice, T.MESSAGE_PHOTO_PREFLIGHT_REQUEST, {**payload, **change}, "invalid_input_payload"
              if "formatting" not in change else "invalid_registration_payload")
        count += 1
    return count


def verify_delivery(alice: Peer, bob: Peer, url: str, suffix: str) -> dict:
    room = "conv_alice_bob"
    draft = "Keep independent QR composer"
    request(alice, T.FORMATTED_DRAFT_SAVE_REQUEST, {"conversation_id": room, "text": draft,
        "formatting": {"spans": [], "blocks": []}}, "draft_save_response")
    row, = preflight(alice, [target(room)], url, comment="Original QR comment")
    assert row["allowed"]
    comment_payload = {"conversation_id": room, "request_id": "qr-comment-" + suffix,
                       "text": "Original QR comment", "formatting": {"spans": [], "blocks": []},
                       "clear_draft": False, "silent": True}
    first = request(alice, T.MESSAGE_SEND_FORMATTED, comment_payload, "message_deliver")
    replay = request(alice, T.MESSAGE_SEND_FORMATTED, comment_payload, "message_deliver")
    assert first["message_id"] == replay["message_id"]
    kwargs = dict(conversation_id=room, filename="qr-code.png", mime_type="image/png", contents=PNG,
                  caption=url, options={"clear_draft": False, "silent": True}, request_id="qr-photo-" + suffix)
    photo = upload_document(alice, **kwargs)
    retried = upload_document(alice, **kwargs)
    assert photo["message_id"] == retried["message_id"] and photo["attachment_id"] == retried["attachment_id"]
    assert photo["text"] == url and photo["mime_type"] == "image/png"
    fetched = request(bob, T.ATTACHMENT_FETCH_REQUEST, {"attachment_id": photo["attachment_id"]}, "attachment_fetch_response")
    assert base64.b64decode(fetched["content_b64"]) == PNG
    drafts = request(alice, T.DRAFT_LIST_REQUEST, {}, "draft_list_response")["drafts"]
    assert any(value["conversation_id"] == room and value["text"] == draft for value in drafts)
    source = request(alice, T.BUSINESS_LINKS_GET_REQUEST, {}, "business_links_response")
    assert source["links"][0]["clicks"] == 0
    return {"comment_id": first["message_id"], "photo_id": photo["message_id"], "url": url,
            "photo_bytes": len(PNG), "separate_comment": True, "draft_preserved": True}


def verify_storage(storage: dict, label: str) -> dict:
    app = ServerApplication(**storage)
    entitlement_fixture(app, "u_alice", True)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        link = create_link(alice)
        checks = verify_authority(app, alice, bob, link["url"])
        result = verify_delivery(alice, bob, link["url"], label)
        ordered = [row["message_id"] for row in app.state.conversations["conv_alice_bob"].messages]
        assert ordered.index(result["comment_id"]) < ordered.index(result["photo_id"])
    restored = ServerApplication(**storage)
    ordered = [row["message_id"] for row in restored.state.conversations["conv_alice_bob"].messages]
    assert ordered.count(result["comment_id"]) == ordered.count(result["photo_id"]) == 1
    saved_photo = next(row for row in restored.state.conversations["conv_alice_bob"].messages
                       if row["message_id"] == result["photo_id"])
    with local_server(restored) as endpoint, Peer(endpoint) as recipient:
        recipient.login("bob")
        fetched = request(recipient, T.ATTACHMENT_FETCH_REQUEST,
            {"attachment_id": saved_photo["attachment_id"]}, "attachment_fetch_response")
        assert base64.b64decode(fetched["content_b64"]) == PNG
    result["png_fetched_after_service_reload"] = True
    result["read_only_policy_checks"] = checks
    return result


NATIVE_CASES = (
    "photo", "comment", "rich", "markdown", "silent", "schedule", "reminder", "cancel",
    "photo-denied", "text-denied", "slowmode", "prepare-close", "source-close",
    "prepare-covered", "switch-before", "source-deleted", "cache-failure", "fanout-failure",
    "fanout", "comment-loss", "photo-loss", "recovery-comment", "recovery-photo",
    "send-close", "send-switch", "remove-comment", "remove-photo",
)


def run_native(args: argparse.Namespace, folder: Path, storage: str, theme: str, mode: str) -> dict:
    folder.mkdir(parents=True, exist_ok=False)
    cache = folder / "cache" / "owned-business-qr-cache"
    cache.parent.mkdir()
    prepare_controls = {"prepare-close", "source-close", "prepare-covered", "switch-before"}
    cache_controls = {"cache-failure", "fanout-failure"}
    removed = mode in {"remove-comment", "remove-photo"}
    loss_controls = {"comment-loss", "photo-loss", "recovery-comment", "recovery-photo", "remove-comment", "remove-photo"}
    hold_send = mode in loss_controls | {"fanout", "send-close", "send-switch"}
    denied = mode in prepare_controls | cache_controls | {
        "cancel", "photo-denied", "text-denied", "slowmode", "source-deleted",
    }
    observations: list[dict] = []
    fixture = {"held": [], "errors": [], "cache_fault": None, "admissions": []}
    stopped = threading.Event()
    dispatch_lock = threading.RLock()
    faults = ExitStack()

    def wait_file(name: str, seconds: float = 2.5) -> None:
        deadline = time.monotonic() + seconds
        while not (folder / name).is_file():
            if stopped.wait(.005) or time.monotonic() >= deadline:
                raise TimeoutError("Owned QR hold missing: " + name)

    def configure(server) -> None:
        if mode in loss_controls:
            photo = mode in {"photo-loss", "recovery-photo"}

            def matches(frame: dict) -> bool:
                correlation = frame.get("correlation_id", "")
                payload = frame.get("payload", {})
                return bool(correlation) and not correlation.startswith("push_") and (
                    frame.get("type") == "message_deliver"
                    and (payload.get("filename") == "qr-code.png" if photo else (
                        payload.get("text") == "Original QR comment" and not payload.get("attachment_id")))
                )

            original_dropped = drop_first_reply(server, matches, "message_id")
            fixture["dropped"] = original_dropped

    with tempfile.TemporaryDirectory(prefix="native-business-qr-") as temporary:
        root = Path(temporary)
        options = {"state_file" if storage == "json" else "db_file": str(root / storage)}
        app = ServerApplication(**options)
        entitlement_fixture(app, "u_alice", True)
        with local_server(app, configure=configure) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
            alice.login("alice")
            bob.login("bob")
            link = create_link(alice)
            recipient = "conv_alice_bob"
            if mode in {"photo-denied", "text-denied", "slowmode"}:
                group = request(bob, T.CONVERSATION_CREATE, {
                    "peer_kind": "group", "title": "Native QR policy", "participant_user_ids": [alice.actor],
                }, "conversation_updated")
                recipient = group["conversation_id"]
                allowed = group["group_policy"]["allowed"]
                if mode == "photo-denied":
                    allowed &= ~int(GroupPermission.PHOTO)
                if mode == "text-denied":
                    allowed &= ~int(GroupPermission.TEXT)
                request(bob, T.GROUP_POLICY_REQUEST, {
                    "conversation_id": recipient, "revision": group["group_policy"]["revision"],
                    "allowed": allowed, "slowmode_seconds": 10 if mode == "slowmode" else 0,
                }, "group_policy_response")
            recipients = [recipient]
            if mode in {"reminder", "fanout", "fanout-failure"}:
                saved = request(alice, T.CONVERSATION_OPEN_DIRECT_REQUEST, {
                    "target_user_id": alice.actor,
                }, "conversation_updated")["conversation_id"]
                if mode == "reminder":
                    recipient = saved
                    recipients = [saved]
                else:
                    recipients.append(saved)
            for conversation in recipients:
                request(alice, T.FORMATTED_DRAFT_SAVE_REQUEST, {
                    "conversation_id": conversation, "text": "Keep native QR draft",
                    "formatting": {"spans": [], "blocks": []},
                }, "draft_save_response")
            original_dispatch = app.dispatch
            watched = {
                T.MESSAGE_PHOTO_PREFLIGHT_REQUEST.value, T.MESSAGE_SEND.value, T.MESSAGE_SEND_FORMATTED.value,
                T.ATTACHMENT_UPLOAD_INIT_ONCE_REQUEST.value, T.ATTACHMENT_UPLOAD_COMPLETE_ONCE_REQUEST.value,
                T.CONVERSATION_OPEN_DIRECT_REQUEST.value, T.BUSINESS_LINKS_GET_REQUEST.value,
            }
            preflights = 0
            source_deleted = False
            cache_before = None
            blocked_cache = None

            def dispatch(message: dict, **kwargs) -> dict:
                nonlocal preflights, source_deleted, cache_before, blocked_cache
                kind = message.get("type")
                payload = message.get("payload", {})
                prepare_hold = False
                try:
                    if mode == "source-deleted" and preflights and not source_deleted and (
                        kind == T.BUSINESS_LINKS_GET_REQUEST.value
                    ):
                        source_deleted = True
                        with Peer(endpoint) as owner:
                            owner.login("alice")
                            current = request(owner, T.BUSINESS_LINKS_GET_REQUEST, {}, "business_links_response")
                            request(owner, T.BUSINESS_LINK_MUTATE_REQUEST, {
                                "operation": "delete", "id": link["id"], "revision": current["revision"],
                            }, "business_links_response")
                        fixture["source_deleted"] = True
                    with dispatch_lock:
                        started_dispatch = time.monotonic()
                        result = original_dispatch(message, **kwargs)
                        dispatch_ms = (time.monotonic() - started_dispatch) * 1000
                        if kind in watched:
                            observations.append({"type": kind, "actor": message.get("actor_user_id"),
                                "payload": deepcopy(payload), "response_type": result.get("type"),
                                "response": deepcopy(result.get("payload", {})), "dispatch_ms": dispatch_ms})
                        if kind == T.MESSAGE_PHOTO_PREFLIGHT_REQUEST.value:
                            preflights += 1
                            if preflights == 2:
                                prepare_hold = mode in prepare_controls
                                if mode in cache_controls:
                                    paths = list(cache.parent.glob(cache.name + ".*.json"))
                                    assert len(paths) == 1, paths
                                    blocked_cache = paths[0]
                                    cache_before = blocked_cache.read_bytes()
                                    bodies = Path(str(blocked_cache) + ".pending-media")
                                    bodies.mkdir(exist_ok=True)
                                    sentinel = bodies / "owned-unknown-existing.bin"
                                    sentinel.write_bytes(b"Existing caller-unrelated body must survive refused admission")
                                    fixture["prior_body_files"] = {
                                        str(path.relative_to(bodies)): path.read_bytes().hex() for path in bodies.rglob("*") if path.is_file()
                                    }
                                    faults.enter_context(cache_replacement_fault(blocked_cache, folder))
                                    fixture["cache_fault"] = str(blocked_cache)
                    # Never hold the service lock: the real account switch needs its own login/sync.
                    if prepare_hold:
                        fixture["held"].append("original-preparation-response")
                        (folder / "qr-preflight-held").write_text("ready", encoding="utf-8")
                        wait_file("qr-release-held")
                    if hold_send and kind in {T.MESSAGE_SEND.value, T.MESSAGE_SEND_FORMATTED.value} and (
                        payload.get("text") == "Original QR comment" and not (folder / "qr-admission-observed").exists()
                    ):
                        fixture["held"].append("committed-original-comment")
                        (folder / "qr-send-held").write_text("ready", encoding="utf-8")
                        wait_file("qr-admission-observed")
                        original = json.loads((folder / "qr-operations-first.json").read_text(encoding="utf-8"))
                        assert len(original["originals"]) == len(recipients)
                        pending = list(cache.parent.glob("*.pending-media/*/send-*.bin"))
                        expected = {"send-" + row["body_key"] + ".bin" for row in original["originals"]}
                        assert {path.name for path in pending if path.is_file()} == expected, (pending, expected)
                        assert all(path.stat().st_size > 0 for path in pending)
                        assert len(list(cache.parent.glob(cache.name + ".*.json"))) == 1
                        fixture["admissions"].append(original)
                        if mode in {"send-switch", "send-close"}:
                            wait_file("qr-release-held")
                    return result
                except Exception as failure:
                    fixture["errors"].append(type(failure).__name__ + ": " + str(failure))
                    raise

            app.dispatch = dispatch
            input_path = folder / "business-qr-input.json"
            settings = {
                "case": mode, "url": link["url"], "recipient_key": "c:" + recipient,
                "recipient_keys": ["c:" + value for value in recipients],
                "hold_send": hold_send, "expected_photos": len(recipients),
            }
            settings_folder = folder / "Telegram-like"
            settings_folder.mkdir()
            (settings_folder / "app_desktop_workflow_test.ini").write_text(
                "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n", encoding="utf-8")
            env = {key: value for key, value in os.environ.items()
                   if not key.upper().startswith(("QT_", "QML_", "TELEGRAM_"))}
            env.update(XDG_CONFIG_HOME=str(folder), QT_QPA_PLATFORM=args.platform, QT_SCALE_FACTOR="1",
                QT_PLUGIN_PATH=str(args.qt_bin.parent / "plugins"),
                QT_QPA_PLATFORM_PLUGIN_PATH=str(args.qt_bin.parent / "plugins/platforms"))
            env["TELEGRAM_RPC_DIAGNOSTICS"] = "1"
            env["PATH"] = str(args.qt_bin.resolve()) + os.pathsep + env.get("PATH", "")
            if os.name == "nt" and args.platform == "offscreen":
                env["QT_QPA_FONTDIR"] = str(Path(env.get("SystemRoot", "C:/Windows")) / "Fonts")
            command = [str(args.desktop_binary.resolve()), "--ui-business-qr-sharing-smoke",
                "--host", endpoint[0], "--port", str(endpoint[1]), "--user", "alice", "--password", "alice_pw",
                "--device", "owned-native-qr", "--cache-file", str(cache), "--smoke-save-dir", str(folder)]
            phases = (("first", "restore-removed") if removed
                      else ("first", "restore") if mode.startswith("recovery-") else ("",))
            statuses = []
            try:
                for phase in phases:
                    settings["phase"] = phase
                    input_path.write_text(json.dumps(settings), encoding="utf-8")
                    started = time.monotonic()
                    suffix = "-" + phase if phase else ""
                    status = {"command": command, "exit": None, "owned_cache_base": str(cache), "phase": phase}
                    try:
                        result = subprocess.run(command, env=env, cwd=ROOT, capture_output=True,
                            text=True, encoding="utf-8", errors="replace", timeout=60)
                        (folder / ("original" + suffix + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
                        status.update(exit=result.returncode, seconds=time.monotonic() - started)
                    except subprocess.TimeoutExpired as failure:
                        status.update(timed_out=True, seconds=time.monotonic() - started)
                        raw = b"".join(value if isinstance(value, bytes) else (value or "").encode("utf-8")
                                       for value in (failure.stdout, failure.stderr))
                        (folder / ("original" + suffix + ".log")).write_bytes(raw)
                        raise
                    finally:
                        statuses.append(status)
                        (folder / ("original-status" + suffix + ".json")).write_text(json.dumps(status, indent=2), encoding="utf-8")
                    assert status["exit"] == 0, (folder / ("original" + suffix + ".log")).read_text(encoding="utf-8")[-3500:]
                    if phase == "first":
                        assert (folder / "qr-operations-failed.json").is_file()
                        retained = folder / "cache-after-first"
                        shutil.copytree(cache.parent, retained)
                assert not fixture["errors"], fixture["errors"]
                if mode in cache_controls:
                    assert blocked_cache and blocked_cache.read_bytes() == cache_before
                    assert (folder / "qr-refusal-observed").is_file()
                    bodies = Path(str(blocked_cache) + ".pending-media")
                    assert {str(path.relative_to(bodies)): path.read_bytes().hex() for path in bodies.rglob("*") if path.is_file()} == fixture["prior_body_files"]
            finally:
                stopped.set()
                faults.close()
                (folder / "observations.json").write_text(json.dumps(observations, indent=2), encoding="utf-8")
                (folder / "fixture.json").write_text(json.dumps(fixture, indent=2), encoding="utf-8")
            photos = [(conversation_id, row) for conversation_id, room in app.state.conversations.items() for row in room.messages
                      if row.get("sender_user_id") == "u_alice"
                      and (attachment := app.state.attachments.get(row.get("attachment_id")))
                      and attachment.filename == "qr-code.png"]
            assert len(photos) == (0 if denied or removed else len(recipients)), photos
            sends = [row for row in observations if row["type"] in {T.MESSAGE_SEND.value, T.MESSAGE_SEND_FORMATTED.value}
                     and row["payload"].get("text") in {"Original QR comment", "Hello", "\U0001f680Hello"}]
            if denied:
                assert not sends and not app.state.message_send_receipts
                assert not any(row["type"] == T.ATTACHMENT_UPLOAD_INIT_ONCE_REQUEST.value for row in observations)
            for conversation, photo in photos:
                attachment = app.state.attachments[photo["attachment_id"]]
                assert attachment.mime_type == "image/png"
                assert photo["text"] == link["url"] and photo.get("silent", False) == (mode == "silent")
                assert bool(photo.get("scheduled_at_ms")) == (mode in {"schedule", "reminder"})
                if mode not in {"schedule", "reminder"}:
                    receiver = alice if conversation != "conv_alice_bob" else bob
                    fetched = request(receiver, T.ATTACHMENT_FETCH_REQUEST, {"attachment_id": photo["attachment_id"]},
                                      "attachment_fetch_response")
                    assert base64.b64decode(fetched["content_b64"]) == (folder / "qr-frozen.png").read_bytes()
                rows = app.state.conversations[conversation].messages
                index = rows.index(photo)
                if mode != "photo":
                    comment = rows[index - 1]
                    expected = "\U0001f680Hello" if mode == "rich" else "Hello" if mode == "markdown" else "Original QR comment"
                    assert comment["text"] == expected, comment
                    assert not comment.get("attachment_id")
                    if mode in {"rich", "markdown"}:
                        assert comment["formatting"]["spans"] == [{"offset": 2 if mode == "rich" else 0, "length": 5, "tags": "**"}]
                    assert sum(row.get("text") == expected and not row.get("attachment_id") for row in rows) == 1
            if mode in loss_controls:
                assert len(fixture["dropped"]) == 1
                first = json.loads((folder / "qr-operations-first.json").read_text(encoding="utf-8"))
                if mode.startswith("recovery-"):
                    restored = json.loads((folder / "qr-operations-restore.json").read_text(encoding="utf-8"))
                    assert first["client_pid"] != restored["client_pid"]
                    original, = first["originals"]
                    replay, = restored["originals"]
                    for field in ("local_message_id", "request_id", "body_key", "comment_request_id", "comment_local_message_id"):
                        assert original[field] == replay[field]
                if removed:
                    removal = json.loads((folder / "qr-removal-observed.json").read_text(encoding="utf-8"))
                    restarted = json.loads((folder / "qr-removal-restored.json").read_text(encoding="utf-8"))
                    assert removal["originals_removed"] and restarted["originals_removed"]
                    assert removal["client_pid"] == first["client_pid"] != restarted["client_pid"]
                    assert removal["scope"] == first["scope"] == restarted["scope"]
                    assert removal["actor"] == restarted["actor"] == "u_alice"
                    assert len(removal["cache_sha256"]) == len(restarted["cache_sha256"]) == 64
                    assert len(sends) == 1 and len(app.state.message_send_receipts) == 1
                    assert not any(row["type"] == T.ATTACHMENT_UPLOAD_INIT_ONCE_REQUEST.value for row in observations)
                    assert not list(cache.parent.glob("*.pending-media/*/send-*.bin"))
                elif mode in {"photo-loss", "recovery-photo"}:
                    assert len(sends) == 1, sends
                else:
                    assert len(sends) == 2 and sends[0]["payload"]["request_id"] == sends[1]["payload"]["request_id"]
                    assert sends[0]["response"]["message_id"] == sends[1]["response"]["message_id"]
            if mode == "send-switch":
                switch = json.loads((folder / "qr-account-switch.json").read_text(encoding="utf-8"))
                assert switch["source_actor"] == "u_alice" and switch["target_actor"] == "u_bob"
                assert all(switch[key] for key in ("provider_changed", "generation_changed", "source_retained", "independent_store", "canonical_target"))
            drafts = request(alice, T.DRAFT_LIST_REQUEST, {}, "draft_list_response")["drafts"]
            for conversation in recipients:
                assert any(row["conversation_id"] == conversation and row["text"] == "Keep native QR draft" for row in drafts)
            current = request(alice, T.BUSINESS_LINKS_GET_REQUEST, {}, "business_links_response")
            if mode == "source-deleted":
                assert not current["links"] and fixture["source_deleted"]
            else:
                assert current["links"][0]["clicks"] == 0
            restored = ServerApplication(**options)
            assert set(restored.state.message_send_receipts) == set(app.state.message_send_receipts)
            return {"case": mode, "storage": storage, "theme": theme, "passed": True,
                    "photo_count": len(photos), "original_exits": [row["exit"] for row in statuses],
                    "boundary": "Actual named owned native workflow; raw screenshots require separate inspection."}


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--sdk-binary", "--binary", dest="sdk_binary", type=Path)
    parser.add_argument("--core-binary", type=Path)
    parser.add_argument("--desktop-binary", type=Path)
    parser.add_argument("--qt-bin", type=Path)
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--native-only", action="store_true")
    parser.add_argument("--case", choices=("all", *NATIVE_CASES), default="all")
    parser.add_argument("--storage", choices=("both", "json", "sqlite"), default="both")
    parser.add_argument("--theme", choices=("both", "light", "dark"), default="both")
    parser.add_argument("--old-cache-reader", type=Path)
    parser.add_argument("--pg-dsn", default="")
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    evidence = (args.evidence_dir or Path(tempfile.mkdtemp(prefix="business-qr-evidence-"))).resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    results = {}
    if args.desktop_binary:
        assert args.qt_bin and args.qt_bin.is_dir()
        results["native"] = []
        for storage in ("json", "sqlite") if args.storage == "both" else (args.storage,):
            for theme in ("light", "dark") if args.theme == "both" else (args.theme,):
                for mode in NATIVE_CASES if args.case == "all" else (args.case,):
                    results["native"].append(run_native(args, evidence / (storage + "-" + theme + "-" + mode),
                                                        storage, theme, mode))
                    (evidence / "native-progress.json").write_text(json.dumps(results["native"], indent=2), encoding="utf-8")
                    print("[ok] actual native QR " + storage + " " + theme + " " + mode, flush=True)
        if args.native_only:
            (evidence / "native-proof.json").write_text(json.dumps(results, indent=2), encoding="utf-8")
            return 0
    with tempfile.TemporaryDirectory(prefix="business-qr-service-") as temporary:
        folder = Path(temporary)
        for kind in ("json", "sqlite"):
            results[kind] = verify_storage({"state_file" if kind == "json" else "db_file": str(folder / kind)}, kind)
            cli_root = folder / ("cli-" + kind)
            cli_root.mkdir()
            prepared = ServerApplication(**{"state_file" if kind == "json" else "db_file": str(
                cli_root / ("state.json" if kind == "json" else "state.sqlite3"))})
            entitlement_fixture(prepared, "u_alice", True)
            with local_server(prepared) as endpoint, Peer(endpoint) as alice:
                alice.login("alice")
                link = create_link(alice)
            with cli_server(cli_root, evidence, "qr-" + kind, kind, None) as (_, endpoint):
                with Peer(endpoint) as alice, Peer(endpoint) as bob:
                    alice.login("alice")
                    bob.login("bob")
                    results[kind]["cli"] = verify_delivery(alice, bob, link["url"], "cli-" + kind)
            print("[ok] actual QR photo service/CLI " + kind, flush=True)
        if args.pg_dsn:
            from scripts.validate_message_send_idempotency import disposable_pg_schema
            with disposable_pg_schema(args.pg_dsn) as dsn:
                results["postgres"] = verify_storage({"pg_dsn": dsn}, "postgres")
        if args.core_binary:
            result = subprocess.run([str(args.core_binary.resolve()), str(evidence)], capture_output=True, text=True, timeout=120)
            (evidence / "core.log").write_text(result.stdout + result.stderr, encoding="utf-8")
            assert result.returncode == 0, result.stdout + result.stderr
            if args.old_cache_reader:
                for name, expected in (("ordinary", "accept"), ("dependent", "refuse")):
                    result = subprocess.run([str(args.old_cache_reader.resolve()), str(evidence / (name + ".json")), expected],
                                            capture_output=True, text=True, timeout=120)
                    (evidence / ("old-reader-" + name + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
                    assert result.returncode == 0, result.stdout + result.stderr
        if args.sdk_binary:
            results["sdk"] = []
            cases = ("actual", "wrong-actor", "wrong-session", "missing-context", "wrong-type",
                     "missing-checks", "reordered", "partial", "allowed-type", "mixed-error", "unsupported")
            for case in cases:
                app = ServerApplication()
                entitlement_fixture(app, "u_alice", True)
                with local_server(app) as endpoint, Peer(endpoint) as alice:
                    alice.login("alice")
                    create_link(alice)
                    original_dispatch = app.dispatch

                    def dispatch(message: dict, **kwargs) -> dict:
                        result = original_dispatch(message, **kwargs)
                        if message.get("type") != T.MESSAGE_PHOTO_PREFLIGHT_REQUEST.value:
                            return result
                        if case == "wrong-actor":
                            result["actor_user_id"] = "u_bob"
                        elif case == "wrong-session":
                            result["session_id"] = "other-session"
                        elif case == "missing-context":
                            result.pop("actor_user_id", None)
                        elif case == "wrong-type":
                            result["type"] = "message_text_preflight_response"
                        elif case == "missing-checks":
                            result["payload"].pop("checks", None)
                        elif case == "reordered":
                            result["payload"]["checks"].reverse()
                        elif case == "partial":
                            result["payload"]["checks"].pop()
                        elif case == "allowed-type":
                            result["payload"]["checks"][1]["allowed"] = 1
                        elif case == "mixed-error":
                            result["payload"]["checks"][1]["error_code"] = "unexpected"
                        elif case == "unsupported":
                            result["type"] = "error"
                            result["payload"] = {"code": "unsupported", "message": "Old provider"}
                        return result

                    app.dispatch = dispatch
                    mode = "photo-preflight" if case == "actual" else "photo-unsupported" if case == "unsupported" else "photo-malformed"
                    result = subprocess.run([str(args.sdk_binary.resolve()), endpoint[0], str(endpoint[1]), mode],
                                            capture_output=True, text=True, timeout=120)
                    (evidence / ("sdk-" + case + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
                    results["sdk"].append({"case": case, "exit": result.returncode,
                        "validation_type": "real-product-path" if case == "actual" else "fixture-only"})
                    (evidence / "sdk-progress.json").write_text(json.dumps(results["sdk"], indent=2), encoding="utf-8")
                    assert result.returncode == 0 and "[ok] actual Qt-free QR photo preflight" in result.stdout, case
    (evidence / "proof.json").write_text(json.dumps({"passed": True, "results": results,
        "core_skipped": args.core_binary is None, "sdk_skipped": args.sdk_binary is None,
        "postgres_skipped": not args.pg_dsn, "native_ui_verified": args.desktop_binary is not None,
        "boundary": "Named actual owned API/Core and requested native cases only; personal raw image inspection and whole stages remain separate."}, indent=2), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

"""Exercise real album sharing policy, rich text and durable independent sends.

Premium entitlement is explicitly owned fixture setup, not payment/enrollment.
Read-only save/rate sentinels observe actual authenticated TCP operations.
"""
from __future__ import annotations

import argparse
from copy import deepcopy
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_server_entrypoint import cli_server
from scripts.validate_stories import png
from scripts.validate_story_album_links import create_album, get_link, publish, resolve
from scripts.validate_story_management import request
from server.server.app import ServerApplication
from server.server.protocol import MessageType as T
from server.server.services.group_policy import GroupPermission


def target(conversation: str = "", user: str = "") -> dict:
    return {"conversation_id": conversation, "target_user_id": user}


def preflight(peer: Peer, targets: list[dict], text: str = "Owned independent message", **options) -> list[dict]:
    result = request(peer, T.MESSAGE_TEXT_PREFLIGHT_REQUEST,
        {"targets": targets, "text": text, "clear_draft": False, **options}, "message_text_preflight_response")
    rows = result["checks"]
    assert len(rows) == len(targets)
    assert [(row["conversation_id"], row["target_user_id"]) for row in rows] == [
        (item.get("conversation_id", ""), item.get("target_user_id", "")) for item in targets
    ]
    for row in rows:
        assert type(row["allowed"]) is bool
        assert isinstance(row["error_code"], str) and isinstance(row["error_message"], str)
        assert row["allowed"] == (not row["error_code"])
    return rows


def checked(peer: Peer, destination: dict, code: str = "", **options) -> dict:
    row, = preflight(peer, [destination], **options)
    assert row["error_code"] == code and row["allowed"] == (not code), row
    return row


def entitlement_fixture(app: ServerApplication, actor: str, premium: bool) -> None:
    """Owned prerequisite only; existing public privacy/role APIs are still exercised."""
    with app.state.account_settings_lock, app.state.persistence_guard():
        app.state.account_features[actor] = {**app.state.account_features.get(actor, {}), "premium": premium}
        app.state.save_runtime_state()


def domain_snapshot(app: ServerApplication) -> tuple:
    return tuple(deepcopy(getattr(app.state, name)) for name in (
        "conversations", "contacts", "drafts", "message_send_receipts", "history_views",
        "account_settings", "account_features", "blocked_users", "stories", "story_read_boundaries",
    ))


def rich_message(url: str) -> tuple[str, dict]:
    comment = "\U0001f680 Bold\nQuote"
    prefix = len(url) + 1  # Canonical album URLs are ASCII; offsets are UTF-16 units.
    return url + "\n" + comment, {
        "spans": [{"offset": prefix + 3, "length": 4, "tags": "**"}],
        "blocks": [{"position": prefix + 8, "length": 5, "tag": ">", "quote_id": 3}],
    }


def verify(storage: dict, media: Path) -> dict:
    app = ServerApplication(**storage, attachment_dir=str(media))
    registered = app.auth_service.register(username="sharetarget", password="sharetarget_pw",
        display_name="Owned contact-only target", device_id="share-preflight-target")
    missing_chat_user = registered["user_id"]
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as contact:
        alice.login("alice")
        bob.login("bob")
        contact.login("sharetarget")
        album = create_album(alice, [publish(alice)])
        link = get_link(alice, album["album_id"])
        own = request(alice, T.STORY_ALBUMS_REQUEST, {}, "story_albums_response")
        foreign = request(bob, T.STORY_ALBUMS_REQUEST, {"owner_user_id": alice.actor}, "story_albums_response")
        assert own["can_share"] and foreign["can_share"] and not foreign["can_edit"]
        before = domain_snapshot(app)
        with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("Read-only preflight saved")) as save:
            with patch.object(app, "_rate_check", wraps=app._rate_check) as rate:
                rows = preflight(alice, [target("conv_alice_bob"), target(user=alice.actor),
                                         target(user=missing_chat_user)], link["url"])
                assert all(row["allowed"] for row in rows)
                assert request(alice, T.STORY_ALBUMS_REQUEST, {}, "story_albums_response") == own
                save.assert_not_called()
                rate.assert_not_called()
        assert domain_snapshot(app) == before
        assert not any(missing_chat_user in row.participant_user_ids for row in app.state.conversations.values())
        checked(alice, target("missing-conversation"), "unknown_conversation")
        checked(alice, target(user="missing-user"), "unknown_user")

        request(bob, T.BLOCK_USER_REQUEST, {"target_user_id": alice.actor}, "block_user_ack")
        checked(alice, target("conv_alice_bob"), "blocked_by_recipient")
        checked(alice, target(user=bob.actor), "blocked_by_recipient")
        request(bob, T.UNBLOCK_USER_REQUEST, {"target_user_id": alice.actor}, "block_user_ack")
        request(alice, T.BLOCK_USER_REQUEST, {"target_user_id": bob.actor}, "block_user_ack")
        # The picker filters an actor's own block list; global delivery policy is unchanged.
        checked(alice, target(user=bob.actor))
        blocked = request(alice, T.BLOCKED_USERS_LIST_REQUEST, {}, "blocked_users_list_response")
        assert any(row["user_id"] == bob.actor for row in blocked["blocked"])
        request(alice, T.UNBLOCK_USER_REQUEST, {"target_user_id": bob.actor}, "block_user_ack")

        entitlement_fixture(app, missing_chat_user, True)
        privacy = request(contact, T.MESSAGE_PRIVACY_UPDATE_REQUEST,
            {"audience": "contacts_or_premium", "revision": 0}, "message_privacy_response")
        assert privacy["revision"] == 1
        checked(alice, target(user=missing_chat_user), "messages_restricted")
        request(contact, T.CONTACT_ADD, {"target_user_id": alice.actor}, "contact_list_response")
        checked(alice, target(user=missing_chat_user))
        request(contact, T.CONTACT_REMOVE, {"target_user_id": alice.actor}, "contact_list_response")
        checked(alice, target(user=missing_chat_user), "messages_restricted")
        entitlement_fixture(app, alice.actor, True)
        checked(alice, target(user=missing_chat_user))
        entitlement_fixture(app, alice.actor, False)
        checked(alice, target(user=missing_chat_user), "messages_restricted")
        direct = request(contact, T.CONVERSATION_OPEN_DIRECT_REQUEST,
            {"target_user_id": alice.actor}, "conversation_updated")
        request(contact, T.MESSAGE_SEND, {"conversation_id": direct["conversation_id"],
            "text": "An actual invitation from the recipient"}, "message_deliver")
        checked(alice, target(user=missing_chat_user))
        checked(alice, target(direct["conversation_id"]))
        request(contact, T.ACCOUNT_DELETE_REQUEST, {"password": "sharetarget_pw"}, "account_delete_response")
        checked(alice, target(user=missing_chat_user), "unknown_user")
        checked(alice, target(direct["conversation_id"]), "unknown_user")

        group = request(alice, T.CONVERSATION_CREATE,
            {"peer_kind": "group", "title": "Owned share policy", "participant_user_ids": [bob.actor]},
            "conversation_updated")
        group_id = group["conversation_id"]
        policy = group["group_policy"]
        policy = request(alice, T.GROUP_POLICY_REQUEST, {"conversation_id": group_id,
            "revision": policy["revision"], "allowed": policy["allowed"] & ~int(GroupPermission.TEXT),
            "slowmode_seconds": 0}, "group_policy_response")
        checked(bob, target(group_id), "group_send_forbidden")
        checked(alice, target(group_id))
        policy = request(alice, T.GROUP_POLICY_REQUEST, {"conversation_id": group_id,
            "revision": policy["revision"], "allowed": policy["allowed"] | int(GroupPermission.TEXT),
            "slowmode_seconds": 10}, "group_policy_response")
        checked(bob, target(group_id))
        request(bob, T.MESSAGE_SEND, {"conversation_id": group_id, "text": "Actual slow-mode predecessor"},
                "message_deliver")
        checked(bob, target(group_id), "group_slow_mode")
        checked(bob, target(group_id), scheduled_at_ms=int(time.time() * 1000) + 60_000)
        checked(bob, target(group_id), "schedule_repeat_premium_required",
            scheduled_at_ms=int(time.time() * 1000) + 60_000, schedule_repeat_period=86400)

        channel = request(alice, T.CONVERSATION_CREATE,
            {"peer_kind": "channel", "title": "Owned share channel"}, "conversation_updated")
        channel_id = channel["conversation_id"]
        checked(bob, target(channel_id), "conversation_access_denied")
        request(alice, T.CONVERSATION_ADD_PARTICIPANT, {"conversation_id": channel_id, "user_id": bob.actor},
                "conversation_updated")
        checked(bob, target(channel_id), "channel_post_forbidden")
        request(alice, T.CONVERSATION_ROLE_UPDATE_REQUEST,
            {"conversation_id": channel_id, "target_user_id": bob.actor, "role": "admin"}, "conversation_updated")
        checked(bob, target(channel_id))

        valid = {"targets": [target("conv_alice_bob")], "text": "Valid original", "clear_draft": False}
        for malformed in (None, [], [{}], [target("conv_alice_bob", bob.actor)], [target(user=[])],
                          [target(user="x\0y")], [target("conv_alice_bob")] * 2,
                          [target("conv_alice_bob")] * 101, [{"conversation_id": "x", "unknown": "y"}]):
            error(alice, T.MESSAGE_TEXT_PREFLIGHT_REQUEST, {**valid, "targets": malformed}, "invalid_input_payload")
        for change in ({"text": " "}, {"scheduled_at_ms": True}, {"silent": "yes"},
                       {"clear_draft": 1}, {"schedule_repeat_period": 1}):
            error(alice, T.MESSAGE_TEXT_PREFLIGHT_REQUEST, {**valid, **change}, "invalid_input_payload")
        for change in ({"text": "x" * 4097}, {"formatting": []}, {"formatting": {"spans": [False]}}):
            error(alice, T.MESSAGE_TEXT_PREFLIGHT_REQUEST, {**valid, **change}, "invalid_registration_payload")
        assert alice.request(T.MESSAGE_TEXT_PREFLIGHT_REQUEST, valid, actor=bob.actor)["payload"]["code"] == "session_actor_mismatch"
        assert alice.request(T.MESSAGE_TEXT_PREFLIGHT_REQUEST, valid, credential="")["payload"]["code"] == "invalid_session"

        saved = request(alice, T.CONVERSATION_OPEN_DIRECT_REQUEST,
            {"target_user_id": alice.actor}, "conversation_updated")["conversation_id"]
        drafts = {}
        for cid in ("conv_alice_bob", saved):
            request(alice, T.FORMATTED_DRAFT_SAVE_REQUEST, {"conversation_id": cid,
                "text": "Independent draft " + cid, "formatting": {"spans": [], "blocks": []}},
                "draft_save_response")
            drafts[cid] = deepcopy(app.drafts_service.get(alice.actor, cid))
        text, formatting = rich_message(link["url"])
        sent = []
        assert all(row["allowed"] for row in preflight(alice,
            [target("conv_alice_bob"), target(saved)], text, formatting=formatting))
        for cid in ("conv_alice_bob", saved):
            message = {"conversation_id": cid, "text": text, "formatting": formatting,
                       "request_id": "owned-share-" + cid, "clear_draft": False, "silent": cid == saved}
            delivered = request(alice, T.MESSAGE_SEND_FORMATTED, message, "message_deliver")
            assert delivered["text"] == text and delivered["formatting"] == formatting
            assert request(alice, T.MESSAGE_SEND_FORMATTED, message, "message_deliver")["message_id"] == delivered["message_id"]
            assert app.drafts_service.get(alice.actor, cid) == drafts[cid]
            sent.append(message)
        expected = resolve(bob, link["url"])
    restored = ServerApplication(**storage, attachment_dir=str(media))
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert resolve(bob, link["url"]) == expected
        for message in sent:
            replay = request(alice, T.MESSAGE_SEND_FORMATTED, message, "message_deliver")
            assert replay["replayed"]
            assert restored.drafts_service.get(alice.actor, message["conversation_id"]) == drafts[message["conversation_id"]]
    return dict(passed=True, real_tcp=True, read_only=True, no_send_quota=True, typed_targets=True,
        contact_only_no_open=True, entitlement_fixture=True, message_privacy=True, group_policy_slowmode=True,
        channel_role=True, blocks=True, rich_utf16=True, independent_drafts=True, idempotent_reload=True,
        native_ui_accepted=False)


def verify_cli(root: Path, evidence: Path, kind: str) -> dict:
    root.mkdir()
    original = None
    pids = []
    for index in range(2):
        with cli_server(root, evidence, kind + "-share-" + str(index), kind, None) as (process, endpoint):
            pids.append(process.pid)
            with Peer(endpoint) as alice:
                alice.login("alice")
                if original is None:
                    album = create_album(alice, [publish(alice)])
                    url = get_link(alice, album["album_id"])["url"]
                    text, formatting = rich_message(url)
                    original = {"conversation_id": "conv_alice_bob", "text": text,
                        "formatting": formatting, "request_id": "owned-share-cli", "clear_draft": False}
                    request(alice, T.FORMATTED_DRAFT_SAVE_REQUEST, {"conversation_id": "conv_alice_bob",
                        "text": "CLI independent draft", "formatting": {"spans": [], "blocks": []}}, "draft_save_response")
                checked(alice, target("conv_alice_bob"), text=original["text"], formatting=original["formatting"])
                result = request(alice, T.MESSAGE_SEND_FORMATTED, original, "message_deliver")
                if index:
                    assert result["replayed"]
                drafts = request(alice, T.DRAFT_LIST_REQUEST, {}, "draft_list_response")["drafts"]
                assert any(row["conversation_id"] == "conv_alice_bob"
                           and row["text"] == "CLI independent draft" for row in drafts)
        assert process.poll() is not None
    assert pids[0] != pids[1]
    return dict(passed=True, owned_pids=pids, stopped=True, public_cli_replacement=True,
                stable_original_request=True, independent_draft=True)


def verify_sdk(binary: Path, root: Path, evidence: Path) -> dict:
    cases = [
        ("real", "share-preflight", None),
        ("checks-type", "share-preflight-malformed", lambda p: p.update(checks={})),
        ("missing-row", "share-preflight-malformed", lambda p: p["checks"].pop()),
        ("extra-row", "share-preflight-malformed", lambda p: p["checks"].append(deepcopy(p["checks"][-1]))),
        ("row-order", "share-preflight-malformed", lambda p: p["checks"].reverse()),
        ("duplicate-row", "share-preflight-malformed", lambda p: p["checks"].__setitem__(1, deepcopy(p["checks"][0]))),
        ("conversation-binding", "share-preflight-malformed", lambda p: p["checks"][0].update(conversation_id="wrong-chat")),
        ("user-binding", "share-preflight-malformed", lambda p: p["checks"][1].update(target_user_id="u_bob")),
        ("missing-target", "share-preflight-malformed", lambda p: p["checks"][0].pop("target_user_id")),
        ("allowed-type", "share-preflight-malformed", lambda p: p["checks"][0].update(allowed=1)),
        ("missing-allowed", "share-preflight-malformed", lambda p: p["checks"][0].pop("allowed")),
        ("success-error", "share-preflight-malformed", lambda p: p["checks"][0].update(error_code="unknown")),
        ("failure-no-error", "share-preflight-malformed", lambda p: p["checks"][2].update(error_code="", error_message="")),
        ("error-code-type", "share-preflight-malformed", lambda p: p["checks"][2].update(error_code=False)),
        ("error-message-type", "share-preflight-malformed", lambda p: p["checks"][2].update(error_message={})),
        ("missing-error", "share-preflight-malformed", lambda p: p["checks"][2].pop("error_message")),
        ("capability-type", "share-capability-malformed", lambda p: p.update(can_share="true")),
        ("capability-null", "share-capability-malformed", lambda p: p.update(can_share=None)),
        ("capability-array", "share-capability-malformed", lambda p: p.update(can_share=[])),
        ("capability-legacy", "share-capability-compatible", lambda p: p.pop("can_share")),
    ]
    photo = root / "sdk-photo.png"
    photo.write_bytes(png())
    rows = []
    for label, mode, change in cases:
        app = ServerApplication(db_file=str(root / ("sdk-" + label + ".sqlite")),
                                attachment_dir=str(root / ("sdk-media-" + label)))
        user = app.auth_service.register(username="sharetarget", password="sharetarget_pw",
            display_name="Owned SDK policy target", device_id="sdk-policy-target")["user_id"]
        entitlement_fixture(app, user, True)
        app.chat_service.update_message_privacy(user, {"audience": "contacts_or_premium", "revision": 0})
        original = app.dispatch
        observed = []
        preflights = []

        def dispatch(message: dict, **kwargs) -> dict:
            is_preflight = message.get("type") == T.MESSAGE_TEXT_PREFLIGHT_REQUEST.value
            if is_preflight:
                before = domain_snapshot(app)
                with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("SDK preflight wrote")) as save:
                    with patch.object(app, "_rate_check", wraps=app._rate_check) as rate:
                        response = original(message, **kwargs)
                        save.assert_not_called()
                        rate.assert_not_called()
                assert before == domain_snapshot(app)
                assert response["type"] == "message_text_preflight_response"
                assert message["payload"]["clear_draft"] is False
                assert message["payload"]["formatting"]["spans"][0]["length"] == 4
                preflights.append(True)
            else:
                response = original(message, **kwargs)
            altered = is_preflight if mode == "share-preflight-malformed" else (
                mode.startswith("share-capability-") and response.get("type") == "story_albums_response")
            if altered and change is not None:
                response = deepcopy(response)
                change(response["payload"])
                observed.append(label)
            return response

        app.dispatch = dispatch
        with local_server(app) as endpoint:
            command = [str(binary.resolve()), endpoint[0], str(endpoint[1]), str(photo), mode, user]
            result = subprocess.run(command, capture_output=True, text=True, timeout=60)
        log = evidence / ("sdk-" + label + ".log")
        log.write_text(result.stdout + result.stderr, encoding="utf-8")
        assert result.returncode == 0, label + ": " + result.stdout + result.stderr
        assert observed == ([] if label == "real" else [label])
        assert len(preflights) == (0 if mode.startswith("share-capability-") else 1)
        rows.append(dict(case=label, exit=result.returncode, log=str(log),
            validation_type="fixture-only" if change is not None else "real-product-path"))
    return dict(passed=True, compiled_core=True, cases=rows,
        boundary="Current actual SDK uses authenticated real album publication and policy checks. Premium prerequisite and named altered replies are fixtures; no payment/enrollment or native presentation acceptance.")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--pg-dsn")
    parser.add_argument("--binary", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="album-sharing-") as temporary:
        root = Path(temporary)
        evidence = args.evidence_dir.resolve() if args.evidence_dir else root / "evidence"
        evidence.mkdir(parents=True, exist_ok=True)
        results = {}
        for kind in ("json", "sqlite"):
            results[kind] = verify({"state_file" if kind == "json" else "db_file": str(root / ("state." + kind))},
                                   root / ("media-" + kind))
            results[kind]["cli"] = verify_cli(root / ("cli-" + kind), evidence, kind)
            print("[ok] real TCP " + kind + " sharing policy/readonly/rich/draft/receipt/restart", flush=True)
        if args.pg_dsn:
            from scripts.validate_message_send_idempotency import disposable_pg_schema

            with disposable_pg_schema(args.pg_dsn) as dsn:
                results["postgres"] = verify({"pg_dsn": dsn}, root / "media-postgres")
            print("[ok] physical PostgreSQL sharing policy/draft/receipt reload", flush=True)
        if args.binary:
            results["compiled_core"] = verify_sdk(args.binary, root, evidence)
            print("[ok] actual typed sharing SDK/policy and named response fixtures", flush=True)
        (evidence / "verification.json").write_text(json.dumps(dict(passed=True, results=results,
            physical_postgresql=bool(args.pg_dsn), compiled_core=bool(args.binary), native_ui_accepted=False,
            boundary="Actual authenticated service/TCP and durability; Premium entitlement is owned fixture setup. Current typed Core/native UI/outbox/changed-page/platform/full-stage acceptance remains separate."), indent=2) + "\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

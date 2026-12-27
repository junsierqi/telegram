"""Verify authenticated public-name album links against real service/storage.

Public-name crowding and legacy identities are owned fixture setup. Only the
explicit compiled-client malformed-response cases replace production replies.
Native Share presentation and desktop outbox acceptance are separate work.
"""
from __future__ import annotations

import argparse
import base64
from copy import deepcopy
from dataclasses import replace
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_server_entrypoint import cli_server
from scripts.validate_stories import png
from scripts.validate_story_management import request
from server.server.app import ServerApplication
from server.server.protocol import MessageType as T

LEGACY_PUBLIC_USERNAMES = ("1_legacy.a-b", "_legacy.a-b")
PROFILE_FIRST = "\U0001f680" * 64
PROFILE_LAST = "\U0001f31f" * 64
PROFILE_FULL = PROFILE_FIRST + " " + PROFILE_LAST


def set_profile_boundary(app: ServerApplication) -> None:
    name = app.auth_service.update_name_parts("u_alice", PROFILE_FIRST, PROFILE_LAST)
    assert name.public_display_name == PROFILE_FULL and len(PROFILE_FULL.encode("utf-8")) == 513


def register_legacy_owners(app: ServerApplication) -> None:
    """Use real Auth validation/persistence for the existing public login namespace."""
    for username in LEGACY_PUBLIC_USERNAMES:
        app.auth_service.register(username=username, password=username + "_pw",
            display_name="Owned established public name", device_id="owned-legacy-" + username)


def verify_legacy_public_names(endpoint: tuple[str, int]) -> list[dict]:
    rows = []
    with Peer(endpoint) as bob:
        bob.login("bob")
        for username in LEGACY_PUBLIC_USERNAMES:
            with Peer(endpoint) as owner:
                owner.login(username)
                album = create_album(owner, [publish(owner)])
                link = get_link(owner, album["album_id"])
                assert link["url"] == "telegram-like://user/" + username + "/a/" + album["album_id"]
                opened = resolve(bob, link["url"])
                assert opened["owner_user_id"] == owner.actor
                assert opened["album"]["album_id"] == album["album_id"]
                assert opened["album"]["title"] == album["title"]
                assert [item["story_id"] for item in opened["album"]["stories"]] == [
                    item["story_id"] for item in album["stories"]
                ]
                assert all(item["audience"] == "" and item["view_count"] == -1
                           for item in opened["album"]["stories"])
                rows.append(opened)
    return rows


def publish(peer: Peer, audience: str = "public", *, video: bool = False) -> str:
    content = (ROOT / "scripts/fixtures/story-blue.mp4").read_bytes() if video else png()
    return request(peer, T.STORY_PUBLISH_REQUEST, {
        "caption": "Owned link clip" if video else "Owned link photo", "audience": audience,
        "selected_user_ids": ["u_bob"] if audience == "selected" else [], "on_profile": True,
        "content_b64": base64.b64encode(content).decode("ascii"),
        "mime_type": "video/mp4" if video else "image/png",
    }, "story_updated")["story_id"]


def create_album(peer: Peer, ids: list[str], title: str = "Shared album") -> dict:
    current = request(peer, T.STORY_ALBUMS_REQUEST, {}, "story_albums_response")
    updated = request(peer, T.STORY_ALBUM_MUTATE_REQUEST, {
        "operation": "create", "title": title, "story_ids": ids, "revision": current["revision"],
    }, "story_albums_response")
    return updated["albums"][-1]


def get_link(peer: Peer, album_id: str, owner: str = "") -> dict:
    return request(peer, T.STORY_ALBUM_LINK_REQUEST, {
        "owner_user_id": owner, "album_id": album_id,
    }, "story_album_link_response")


def resolve(peer: Peer, url: str) -> dict:
    return request(peer, T.STORY_ALBUM_RESOLVE_REQUEST, {"url": url}, "story_album_link_response")


def read_state(app: ServerApplication) -> tuple:
    return (deepcopy(app.state.stories), deepcopy(app.state.story_read_boundaries),
            deepcopy(app.state.account_features))


def verify(storage: dict, media: Path, *, crowded_names: bool = False) -> dict:
    app = ServerApplication(**storage, attachment_dir=str(media))
    app.auth_service.register(username="album_reader", password="album_reader_pw",
                              display_name="Album reader", device_id="owned-link-reader")
    register_legacy_owners(app)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as reader:
        alice.login("alice")
        bob.login("bob")
        reader.login("album_reader")
        profile = request(alice, T.PROFILE_NAME_PARTS_UPDATE_REQUEST, {
            "first_name": PROFILE_FIRST, "last_name": PROFILE_LAST,
        }, "profile_response")
        assert profile["display_name"] == PROFILE_FULL
        photo = publish(alice)
        private = publish(alice, "only_me")
        clip = publish(alice, "selected", video=True)
        album = create_album(alice, [clip, private, photo])
        album_id = album["album_id"]
        own = get_link(alice, album_id)
        assert own["album"] == album and own["owner_user_id"] == alice.actor
        assert own["url"] == "telegram-like://user/alice/a/" + album_id
        assert own["owner_name"] == app.state.users[alice.actor].public_display_name == PROFILE_FULL
        foreign = resolve(bob, own["url"])
        assert [row["story_id"] for row in foreign["album"]["stories"]] == [clip, photo]
        assert foreign == get_link(bob, album_id, alice.actor)
        assert all(row["audience"] == "" and row["view_count"] == -1
                   for row in foreign["album"]["stories"])
        outsider = resolve(reader, own["url"])
        assert [row["story_id"] for row in outsider["album"]["stories"]] == [photo]
        empty = create_album(alice, [], "Empty album")
        assert get_link(alice, empty["album_id"])["album"]["stories"] == []
        error(bob, T.STORY_ALBUM_RESOLVE_REQUEST,
              {"url": get_link(alice, empty["album_id"])["url"]}, "unknown_message")
        secret = create_album(alice, [private], "Private album")
        secret_link = get_link(alice, secret["album_id"])["url"]
        error(bob, T.STORY_ALBUM_RESOLVE_REQUEST, {"url": secret_link}, "unknown_message")
        before = read_state(app)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("read-only sentinel")) as save:
            assert resolve(alice, own["url"]) == own
            assert resolve(bob, own["url"]) == foreign
            assert get_link(bob, album_id, alice.actor) == foreign
            for story_id, expected in ((clip, (ROOT / "scripts/fixtures/story-blue.mp4").read_bytes()),
                                       (photo, png())):
                fetched = request(bob, T.STORY_MEDIA_REQUEST, {
                    "story_id": story_id, "mark_viewed": False,
                }, "story_media_response")
                assert base64.b64decode(fetched["content_b64"]) == expected
            save.assert_not_called()
        assert read_state(app) == before
        # These are explicit historical-identity fixtures, not a phone/email
        # registration or verification claim. The real authenticated reader is unchanged.
        private_email = "private-album-owner@example.test"
        hidden_identity = replace(app.state.users[alice.actor], username="email:" + private_email,
                                  email=private_email, profile_username=None)
        with patch.dict(app.state.users, {alice.actor: hidden_identity}):
            error(alice, T.STORY_ALBUM_LINK_REQUEST, {"album_id": album_id}, "unknown_message")
            error(bob, T.STORY_ALBUM_RESOLVE_REQUEST, {"url": own["url"]}, "unknown_message")
        phone = "+15550102020"
        private_id = "u_phone_" + phone[1:]
        legacy = replace(app.state.users[alice.actor], user_id=private_id, username="phone:" + phone,
                         profile_username="legacy_album_public", display_name=phone,
                         first_name=None, last_name=None)
        with patch.dict(app.state.users, {private_id: legacy}):
            error(bob, T.STORY_ALBUM_LINK_REQUEST,
                  {"owner_user_id": private_id, "album_id": album_id}, "unknown_message")
            error(bob, T.STORY_ALBUM_RESOLVE_REQUEST,
                  {"url": "telegram-like://user/legacy_album_public/a/" + album_id}, "unknown_message")
        for payload in ({"album_id": []}, {"owner_user_id": [], "album_id": album_id},
                        {"album_id": "album_" + "f" * 31}, {"album_id": ""}):
            error(alice, T.STORY_ALBUM_LINK_REQUEST, payload, "invalid_input_payload")
        for value in (None, [], 3, "x" * 129):
            error(bob, T.STORY_ALBUM_RESOLVE_REQUEST, {"url": value}, "invalid_input_payload")
        for value in (own["url"] + "/", own["url"] + "?bypass=1", own["url"] + "#view",
                      own["url"].replace("alice", "ali"), own["url"].replace("alice", "u_alice"),
                      own["url"].replace("telegram-like", "https"),
                      own["url"].replace("/user/", "/user/alice@")):
            error(bob, T.STORY_ALBUM_RESOLVE_REQUEST, {"url": value}, "unknown_message")
        denied = bob.request(T.STORY_ALBUM_RESOLVE_REQUEST, {"url": own["url"]}, actor=alice.actor)
        assert denied["type"] == "error" and denied["payload"]["code"] == "session_actor_mismatch"
        denied = bob.request(T.STORY_ALBUM_RESOLVE_REQUEST, {"url": own["url"]}, credential="")
        assert denied["type"] == "error" and denied["payload"]["code"] == "invalid_session"
        for blocker, blocked in ((alice, bob), (bob, alice)):
            request(blocker, T.BLOCK_USER_REQUEST, {"target_user_id": blocked.actor}, "block_user_ack")
            error(bob, T.STORY_ALBUM_RESOLVE_REQUEST, {"url": own["url"]}, "unknown_message")
            error(bob, T.STORY_ALBUM_LINK_REQUEST,
                  {"owner_user_id": alice.actor, "album_id": album_id}, "unknown_message")
            request(blocker, T.UNBLOCK_USER_REQUEST, {"target_user_id": blocked.actor}, "block_user_ack")
        request(alice, T.PROFILE_USERNAME_UPDATE_REQUEST, {"username": "albumpubliczz"}, "profile_response")
        renamed = get_link(alice, album_id)
        error(bob, T.STORY_ALBUM_RESOLVE_REQUEST, {"url": own["url"]}, "unknown_message")
        assert resolve(bob, renamed["url"])["album"] == foreign["album"]
        if crowded_names:
            for index in range(51):
                registered = app.auth_service.register(username="aaa_album" + str(index),
                    password="owned_album_password", display_name="Owned public-name fixture",
                    device_id="owned-public-name-" + str(index))
                app.auth_service.update_profile_username(registered["user_id"], "albumpublic" + str(index))
            search = request(bob, T.USER_SEARCH_REQUEST, {"query": "@albumpublic", "limit": 50},
                             "user_search_response")
            assert len(search["results"]) == 50
            assert all(row["user_id"] != alice.actor for row in search["results"])
            assert resolve(bob, renamed["url"])["owner_user_id"] == alice.actor
        request(alice, T.PROFILE_USERNAME_UPDATE_REQUEST, {"username": ""}, "profile_response")
        error(alice, T.STORY_ALBUM_LINK_REQUEST, {"album_id": album_id}, "unknown_message")
        error(bob, T.STORY_ALBUM_RESOLVE_REQUEST, {"url": renamed["url"]}, "unknown_message")
        request(alice, T.PROFILE_USERNAME_UPDATE_REQUEST, {"username": "albumpubliczz"}, "profile_response")
        request(alice, T.STORY_MANAGE_REQUEST, {"story_id": clip, "operation": "remove_from_profile"}, "story_updated")
        assert [row["story_id"] for row in resolve(bob, renamed["url"])["album"]["stories"]] == [photo]
        request(alice, T.STORY_MANAGE_REQUEST, {"story_id": photo, "operation": "remove_from_profile"}, "story_updated")
        error(bob, T.STORY_ALBUM_RESOLVE_REQUEST, {"url": renamed["url"]}, "unknown_message")
        request(alice, T.STORY_MANAGE_REQUEST, {"story_id": photo, "operation": "add_to_profile"}, "story_updated")
        current = request(alice, T.STORY_ALBUMS_REQUEST, {}, "story_albums_response")
        request(alice, T.STORY_ALBUM_MUTATE_REQUEST, {"operation": "delete", "album_id": empty["album_id"],
            "revision": current["revision"]}, "story_albums_response")
        error(alice, T.STORY_ALBUM_LINK_REQUEST, {"album_id": empty["album_id"]}, "unknown_message")
        request(alice, T.FORMATTED_DRAFT_SAVE_REQUEST, {
            "conversation_id": "conv_alice_bob", "text": "Independent composer draft",
            "formatting": {"spans": [], "blocks": []},
        }, "draft_save_response")
        draft = deepcopy(app.drafts_service.get(alice.actor, "conv_alice_bob"))
        text = renamed["url"] + "\nAlbum comment"
        send = {"conversation_id": "conv_alice_bob", "text": text,
                "request_id": "owned-album-share", "clear_draft": False}
        sent = request(alice, T.MESSAGE_SEND, send, "message_deliver")
        assert request(alice, T.MESSAGE_SEND, send, "message_deliver")["message_id"] == sent["message_id"]
        assert bob.expect_delivery(sent["message_id"])["text"] == text
        assert app.drafts_service.get(alice.actor, "conv_alice_bob") == draft
        expected = resolve(bob, renamed["url"])
        legacy_results = verify_legacy_public_names(endpoint)
    restored = ServerApplication(**storage, attachment_dir=str(media))
    with local_server(restored) as endpoint, Peer(endpoint) as bob:
        bob.login("bob")
        assert resolve(bob, renamed["url"]) == expected
        for item in legacy_results:
            assert resolve(bob, item["url"]) == item
    assert restored.drafts_service.get("u_alice", "conv_alice_bob") == draft
    return dict(passed=True, real_tcp=True, read_only=True, exact_names=True,
        crowded_prefix_fixture=crowded_names, public_private_selected=True, blocked_both_directions=True,
        historical_private_identity_fixture=True,
        existing_public_login_namespace=True, legacy_name_cases=len(legacy_results),
        profile_name_parts_boundary=True, full_public_name_utf8_bytes=len(PROFILE_FULL.encode("utf-8")),
        media_sha256=hashlib.sha256(png()).hexdigest(), idempotent_text=True, clear_draft_false=True,
        durable_reload=True, native_share_ui_accepted=False)


def verify_cli(root: Path, evidence: Path, kind: str) -> dict:
    root.mkdir()
    expected = None
    pids = []
    for index in range(2):
        with cli_server(root, evidence, kind + "-links-" + str(index), kind, None) as (process, endpoint):
            pids.append(process.pid)
            with Peer(endpoint) as alice, Peer(endpoint) as bob:
                alice.login("alice")
                bob.login("bob")
                if expected is None:
                    album = create_album(alice, [publish(alice)])
                    expected = resolve(bob, get_link(alice, album["album_id"])["url"])
                else:
                    assert resolve(bob, expected["url"]) == expected
        assert process.poll() is not None
    assert len(set(pids)) == 2
    return dict(passed=True, owned_pids=pids, stopped=True, public_cli_replacement=True)


def verify_sdk_rejections(binary: Path, root: Path, evidence: Path) -> dict:
    cases = (
        ("url-scheme", "get", lambda p: p.update(url="https://example.test/album")),
        ("owner-binding", "get", lambda p: p.update(owner_user_id="u_bob")),
        ("owner-name-type", "get", lambda p: p.update(owner_name=False)),
        ("owner-name-size", "get", lambda p: p.update(owner_name="x" * 514)),
        ("album-binding", "get", lambda p: p["album"].update(album_id="album_" + "f" * 32)),
        ("title-type", "get", lambda p: p["album"].update(title=True)),
        ("members-type", "get", lambda p: p["album"].update(stories={})),
        ("duplicate-member", "get", lambda p: p["album"]["stories"].append(p["album"]["stories"][0])),
        ("member-owner", "get", lambda p: p["album"]["stories"][0].update(owner_user_id="u_bob")),
        ("member-flag", "get", lambda p: p["album"]["stories"][0].update(on_profile="false")),
        ("member-text", "get", lambda p: p["album"]["stories"][0].update(caption=None)),
        ("member-mime", "get", lambda p: p["album"]["stories"][0].update(mime_type="video/unknown")),
        ("member-clock", "get", lambda p: p["album"]["stories"][0].update(created_at_ms=1.5)),
        ("member-count", "get", lambda p: p["album"]["stories"][0].update(view_count="1")),
        ("member-id", "get", lambda p: p["album"]["stories"][0].update(story_id="story_" + "z" * 32)),
        ("resolve-url", "resolve", lambda p: p.update(url=p["url"].replace("/alice/", "/bob/"))),
        ("foreign-empty", "resolve", lambda p: p["album"].update(stories=[])),
        ("foreign-hidden", "resolve", lambda p: p["album"]["stories"][0].update(on_profile=False)),
        ("foreign-metrics", "resolve", lambda p: p["album"]["stories"][0].update(view_count=3)),
        ("foreign-audience", "resolve", lambda p: p["album"]["stories"][0].update(audience="only_me")),
    )
    photo = root / "sdk-rejection-photo.png"
    photo.write_bytes(png())
    rows = []
    for label, operation, mutate in cases:
        app = ServerApplication(db_file=str(root / ("sdk-" + label + ".sqlite")),
                                attachment_dir=str(root / ("sdk-media-" + label)))
        set_profile_boundary(app)
        original = app.dispatch
        observed = []
        target = T.STORY_ALBUM_LINK_REQUEST if operation == "get" else T.STORY_ALBUM_RESOLVE_REQUEST

        def dispatch(message: dict, **kwargs) -> dict:
            response = original(message, **kwargs)
            if (message.get("type") == target.value
                    and response.get("type") == T.STORY_ALBUM_LINK_RESPONSE.value):
                response = deepcopy(response)
                mutate(response["payload"])
                observed.append(label)
            return response

        app.dispatch = dispatch
        mode = "links-malformed" if operation == "get" else "links-resolve-malformed"
        with local_server(app) as endpoint:
            result = subprocess.run([str(binary.resolve()), endpoint[0], str(endpoint[1]), str(photo), mode],
                                    capture_output=True, text=True, timeout=60)
        log = evidence / ("sdk-reject-" + label + ".log")
        log.write_text(result.stdout + result.stderr, encoding="utf-8")
        assert result.returncode == 0, label + ": " + result.stdout + result.stderr
        assert observed == [label]
        rows.append(dict(case=label, exit=result.returncode, log=str(log), fixture_only=True))
    return dict(passed=True, validation_type="fixture-only", compiled_core=True, cases=rows,
        boundary="Only named replies changed after actual authenticated service publication; malformed replies are not production behavior or independent permission evidence.")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--pg-dsn")
    parser.add_argument("--binary", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="story-album-links-") as temporary:
        root = Path(temporary)
        evidence = args.evidence_dir.resolve() if args.evidence_dir else root / "evidence"
        evidence.mkdir(parents=True, exist_ok=True)
        results = {}
        for kind in ("json", "sqlite"):
            results[kind] = verify({"state_file" if kind == "json" else "db_file": str(root / ("state." + kind))},
                                   root / ("media-" + kind), crowded_names=kind == "json")
            results[kind]["cli"] = verify_cli(root / ("cli-" + kind), evidence, kind)
            print("[ok] real TCP " + kind + " album links/visibility/media/draft/durable reload/CLI restart", flush=True)
        if args.pg_dsn:
            from scripts.validate_message_send_idempotency import disposable_pg_schema

            with disposable_pg_schema(args.pg_dsn) as dsn:
                results["postgres"] = verify({"pg_dsn": dsn}, root / "media-postgres")
            print("[ok] physical PostgreSQL album link projection/reload; owned schema cleaned", flush=True)
        if args.binary:
            app = ServerApplication(db_file=str(root / "sdk.sqlite"), attachment_dir=str(root / "sdk-media"))
            register_legacy_owners(app)
            set_profile_boundary(app)
            photo = root / "photo.png"
            photo.write_bytes(png())
            with local_server(app) as endpoint:
                process = subprocess.run([str(args.binary.resolve()), endpoint[0], str(endpoint[1]), str(photo), "links"],
                    capture_output=True, text=True, timeout=60)
            (evidence / "sdk-links.log").write_text(process.stdout + process.stderr, encoding="utf-8")
            assert process.returncode == 0, process.stdout + process.stderr
            results["compiled_core"] = dict(passed=True, exit=process.returncode)
            results["malformed_replies"] = verify_sdk_rejections(args.binary, root, evidence)
        (evidence / "verification.json").write_text(json.dumps(dict(passed=True, results=results,
            physical_postgresql=bool(args.pg_dsn), compiled_core=bool(args.binary),
            boundary="Actual TCP/durable domain and optional typed Core; native Share/outbox/receiver UI, exact hosted platforms and entire stages remain open."), indent=2) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

"""Verify viewer-specific avatar metadata without creating a conversation."""
from __future__ import annotations

import argparse
from copy import deepcopy
import json
from pathlib import Path
import sys
import tempfile
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import AVATAR_FIXTURE, error
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def domain_snapshot(app: ServerApplication) -> tuple[Any, ...]:
    return deepcopy((
        app.state.conversations,
        app.state.contacts,
        app.state.avatar_blobs,
        {user: (record.avatar_attachment_id, record.profile_photos)
         for user, record in app.state.users.items()},
    ))


def avatar(app: ServerApplication, peer: Peer, user: str, **extra: Any) -> str:
    before = domain_snapshot(app)
    result = peer.request(MessageType.USER_AVATAR_GET_REQUEST, {"user_id": user, **extra})
    assert result["type"] == "user_avatar_response", result
    assert set(result["payload"]) == {"user_id", "avatar_attachment_id"}, result
    assert result["payload"]["user_id"] == user
    assert isinstance(result["payload"]["avatar_attachment_id"], str)
    assert domain_snapshot(app) == before, "Avatar lookup changed durable domain data"
    return result["payload"]["avatar_attachment_id"]


def privacy(peer: Peer, audience: str, *, always: list[str] | None = None,
            never: list[str] | None = None, public: str | None = None) -> dict[str, Any]:
    current = peer.request(MessageType.PROFILE_PHOTO_PRIVACY_GET_REQUEST, {})
    assert current["type"] == "profile_photo_privacy_response", current
    update: dict[str, Any] = {
        "revision": current["payload"]["revision"], "audience": audience,
        "always": always or [], "never": never or [],
        "always_group_ids": [], "never_group_ids": [],
    }
    if public is not None:
        update["public_photo_content_b64"] = public
    result = peer.request(MessageType.PROFILE_PHOTO_PRIVACY_UPDATE_REQUEST, update)
    assert result["type"] == "profile_photo_privacy_response", result
    return result["payload"]


def bytes_for(peer: Peer, photo: str) -> None:
    result = peer.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": photo})
    assert result["type"] == "attachment_fetch_response", result
    assert result["payload"]["content_b64"] == AVATAR_FIXTURE
    assert result["payload"]["mime_type"] == "image/png"


def verify(storage: dict[str, str]) -> dict[str, Any]:
    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bob, Peer(endpoint) as alice:
        created = owner.request(MessageType.REGISTER_REQUEST, {
            "username": "avatar_owner", "password": "avatar_owner_pw",
            "display_name": "Avatar Owner", "device_id": "avatar-owner-register",
        })
        assert created["type"] == "register_response", created
        owner.login("avatar_owner")
        bob.login("bob")
        alice.login("alice")
        owner_id = owner.actor
        assert all(owner_id not in item.participant_user_ids for item in app.state.conversations.values())
        uploaded = owner.request(MessageType.AVATAR_UPLOAD_REQUEST, {"content_b64": AVATAR_FIXTURE})
        assert uploaded["type"] == "avatar_upload_response", uploaded
        primary = uploaded["payload"]["avatar_attachment_id"]
        assert avatar(app, owner, owner_id) == primary
        assert avatar(app, bob, owner_id) == ""
        assert avatar(app, alice, owner_id) == ""
        error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": primary}, "attachment_access_denied")

        # A caller cannot select the visibility identity in the request body.
        assert avatar(app, bob, owner_id, viewer_user_id=owner_id, actor_user_id=owner_id) == ""
        for invalid in (None, True, False, 0, 1.5, [], {}, "", "x" * 129):
            error(bob, MessageType.USER_AVATAR_GET_REQUEST, {"user_id": invalid}, "invalid_input_payload")
        error(bob, MessageType.USER_AVATAR_GET_REQUEST, {}, "invalid_input_payload")
        assert avatar(app, bob, "x" * 128) == ""
        assert avatar(app, bob, "unknown-user") == ""
        assert avatar(app, bob, "conv_alice_bob") == ""
        with Peer(endpoint) as unauthenticated:
            denied = unauthenticated.request(MessageType.USER_AVATAR_GET_REQUEST, {"user_id": owner_id})
            assert denied["type"] == "error" and "avatar_attachment_id" not in denied["payload"], denied

        privacy(owner, "everybody")
        assert avatar(app, bob, owner_id) == primary
        assert avatar(app, alice, owner_id) == primary
        bytes_for(bob, primary)
        assert all(owner_id not in item.participant_user_ids for item in app.state.conversations.values())

        privacy(owner, "contacts")
        added = bob.request(MessageType.CONTACT_ADD, {"target_user_id": owner_id})
        assert added["type"] == "contact_list_response", added
        assert avatar(app, bob, owner_id) == "", "Viewer adding owner changed the owner's audience"
        added = owner.request(MessageType.CONTACT_ADD, {"target_user_id": bob.actor})
        assert added["type"] == "contact_list_response", added
        assert avatar(app, bob, owner_id) == primary
        assert avatar(app, alice, owner_id) == ""
        removed = owner.request(MessageType.CONTACT_REMOVE, {"target_user_id": bob.actor})
        assert removed["type"] == "contact_list_response", removed
        assert avatar(app, bob, owner_id) == ""
        error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": primary}, "attachment_access_denied")

        privacy(owner, "nobody", always=[bob.actor])
        assert avatar(app, bob, owner_id) == primary
        assert avatar(app, alice, owner_id) == ""
        privacy(owner, "everybody", never=[bob.actor])
        assert avatar(app, bob, owner_id) == ""
        assert avatar(app, alice, owner_id) == primary
        privacy(owner, "nobody")
        assert avatar(app, bob, owner_id) == ""
        error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": primary}, "attachment_access_denied")

        public = privacy(owner, "nobody", public=AVATAR_FIXTURE)["public_avatar_attachment_id"]
        assert public and public != primary
        assert avatar(app, owner, owner_id) == primary
        assert avatar(app, bob, owner_id) == public
        assert avatar(app, alice, owner_id) == public
        bytes_for(bob, public)
        error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": primary}, "attachment_access_denied")
        for blocker, target in ((owner, bob.actor), (bob, owner_id)):
            blocked = blocker.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": target})
            assert blocked["type"] == "block_user_ack", blocked
            assert avatar(app, bob, owner_id) == ""
            error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": public}, "attachment_access_denied")
            unblocked = blocker.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": target})
            assert unblocked["type"] == "block_user_ack", unblocked
            assert avatar(app, bob, owner_id) == public

    # Only one live application owns the persisted state during each phase.
    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bob, Peer(endpoint) as alice:
        owner.login("avatar_owner")
        bob.login("bob")
        alice.login("alice")
        assert owner.actor == owner_id
        assert avatar(restored, owner, owner_id) == primary
        assert avatar(restored, bob, owner_id) == public
        assert avatar(restored, alice, owner_id) == public
        bytes_for(bob, public)
        error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": primary}, "attachment_access_denied")
        deleted = owner.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "avatar_owner_pw"})
        assert deleted["type"] != "error" and owner_id not in restored.state.users, deleted
        assert primary not in restored.state.avatar_blobs and public not in restored.state.avatar_blobs
        assert avatar(restored, bob, owner_id) == ""
        assert avatar(restored, alice, owner_id) == ""
        error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": public}, "unknown_attachment")

    deleted_state = ServerApplication(**storage)
    with local_server(deleted_state) as endpoint, Peer(endpoint) as bob:
        bob.login("bob")
        assert avatar(deleted_state, bob, owner_id) == ""
        assert all(owner_id not in item.participant_user_ids for item in deleted_state.state.conversations.values())
    return {
        "self_and_foreign_without_chat": True, "strict_identity_and_session": True,
        "contacts_direction_and_exceptions": True, "public_fallback_and_bilateral_blocks": True,
        "current_bytes_and_revocation": True, "no_domain_mutation": True,
        "reload_and_deleted_target": True, "unavailable_has_no_identity_oracle": True,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    cases = []
    with tempfile.TemporaryDirectory(prefix="user-avatar-") as directory:
        for mode, key, extension in (("json", "state_file", "json"), ("sqlite", "db_file", "sqlite3")):
            storage = {key: str(Path(directory) / ("state." + extension)),
                       "attachment_dir": str(Path(directory) / (mode + "-attachments"))}
            proof = verify(storage)
            cases.append({"storage": mode, "return_code": 0, "proof": proof})
            (evidence / "verification.json").write_text(json.dumps({"cases": cases}, indent=2) + "\n", encoding="utf-8")
            print("[ok] actual TCP user avatar metadata/privacy/read-only/reload", mode, flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

"""Validate the existing attachment-based profile and group photo routes."""
from __future__ import annotations

import base64
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from server.server.app import ServerApplication  # noqa: E402
from server.server.protocol import MessageType, make_envelope  # noqa: E402
from scripts.validate_stories import png  # noqa: E402


def _login(app, user, pw, dev, seq):
    resp = app.dispatch({
        **make_envelope(MessageType.LOGIN_REQUEST, correlation_id=f"corr_l_{seq}", sequence=seq),
        "payload": {"username": user, "password": pw, "device_id": dev},
    })
    assert resp["type"] == "login_response", resp
    return resp["payload"]


def _set_profile_avatar(app, sess, attachment_id, seq):
    return app.dispatch({
        **make_envelope(MessageType.PROFILE_AVATAR_UPDATE_REQUEST,
                        correlation_id=f"corr_pa_{seq}",
                        session_id=sess["session_id"],
                        actor_user_id=sess["user_id"], sequence=seq),
        "payload": {"avatar_attachment_id": attachment_id},
    })


def _set_conv_avatar(app, sess, conv, attachment_id, seq):
    return app.dispatch({
        **make_envelope(MessageType.CONVERSATION_AVATAR_UPDATE_REQUEST,
                        correlation_id=f"corr_ca_{seq}",
                        session_id=sess["session_id"],
                        actor_user_id=sess["user_id"], sequence=seq),
        "payload": {"conversation_id": conv, "avatar_attachment_id": attachment_id},
    })


def _profile(app, sess, seq):
    return app.dispatch({
        **make_envelope(MessageType.PROFILE_GET_REQUEST,
                        correlation_id=f"corr_pr_{seq}",
                        session_id=sess["session_id"],
                        actor_user_id=sess["user_id"], sequence=seq),
        "payload": {},
    })


def _sync(app, sess, seq):
    return app.dispatch({
        **make_envelope(MessageType.CONVERSATION_SYNC,
                        correlation_id=f"corr_sync_{seq}",
                        session_id=sess["session_id"],
                        actor_user_id=sess["user_id"], sequence=seq),
        "payload": {"cursors": {}, "versions": {},
                    "history_limits": {}, "before_message_ids": {}},
    })


def _conv_in_sync(sync_resp, conv_id):
    for c in sync_resp["payload"]["conversations"]:
        if c["conversation_id"] == conv_id:
            return c
    return None


def _create_group(app, session, sequence):
    response = app.dispatch({
        **make_envelope(MessageType.CONVERSATION_CREATE, correlation_id=f"avatar_group_{sequence}",
                        session_id=session["session_id"], actor_user_id=session["user_id"], sequence=sequence),
        "payload": {"title": "Avatar fixture group", "participant_user_ids": ["u_bob"]},
    })
    assert response["type"] == "conversation_updated"
    return response["payload"]["conversation_id"]


def _upload_image(app, session, conversation, sequence):
    image = png()
    response = app.dispatch({
        **make_envelope(MessageType.MESSAGE_SEND_ATTACHMENT, correlation_id=f"avatar_image_{sequence}",
                        session_id=session["session_id"], actor_user_id=session["user_id"], sequence=sequence),
        "payload": {"conversation_id": conversation, "filename": "avatar.png", "mime_type": "image/png",
                    "size_bytes": len(image), "content_b64": base64.b64encode(image).decode("ascii")},
    })
    assert response["type"] == "message_deliver", response["payload"].get("code")
    return response["payload"]["attachment_id"]


def scenario_profile_avatar_round_trip():
    print("[scenario] profile avatar set + clear via profile_response")
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_a", 1)
    image = _upload_image(app, alice, "conv_alice_bob", 2)
    r = _set_profile_avatar(app, alice, image, 3)
    assert r["type"] == "profile_avatar_update_response"
    assert r["payload"] == {"user_id": "u_alice", "avatar_attachment_id": image}
    p = _profile(app, alice, 4)
    assert p["payload"]["avatar_attachment_id"] == image
    # Clear it.
    r2 = _set_profile_avatar(app, alice, "", 5)
    assert r2["payload"]["avatar_attachment_id"] == ""
    p2 = _profile(app, alice, 6)
    assert p2["payload"]["avatar_attachment_id"] == ""
    print("[ok ] profile avatar set + clear round-trip")


def scenario_conversation_avatar_round_trip():
    print("[scenario] conversation avatar set + clear via sync")
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_a", 1)
    group = _create_group(app, alice, 2)
    image = _upload_image(app, alice, group, 3)
    r = _set_conv_avatar(app, alice, group, image, 4)
    assert r["type"] == "conversation_avatar_update_response"
    assert r["payload"]["avatar_attachment_id"] == image
    sync = _sync(app, alice, 5)
    conv = _conv_in_sync(sync, group)
    assert conv is not None and conv["avatar_attachment_id"] == image
    # Clear.
    _set_conv_avatar(app, alice, group, "", 6)
    sync2 = _sync(app, alice, 7)
    assert _conv_in_sync(sync2, group)["avatar_attachment_id"] == ""
    print("[ok ] group avatar set + clear surfaces in sync")


def scenario_conv_avatar_non_participant():
    print("[scenario] non-participant updating group avatar -> CONVERSATION_ACCESS_DENIED")
    app = ServerApplication()
    reg = app.dispatch({
        **make_envelope(MessageType.REGISTER_REQUEST, correlation_id="corr_reg", sequence=1),
        "payload": {"username": "carol", "password": "carol_pw",
                    "display_name": "Carol", "device_id": "dev_c"},
    })
    carol = reg["payload"]
    alice = _login(app, "alice", "alice_pw", "dev_a", 2)
    create = app.dispatch({
        **make_envelope(MessageType.CONVERSATION_CREATE,
                        correlation_id="corr_cc",
                        session_id=carol["session_id"],
                        actor_user_id=carol["user_id"], sequence=3),
        "payload": {"participant_user_ids": ["u_bob"], "title": "carol+bob"},
    })
    cb_id = create["payload"]["conversation_id"]
    r = _set_conv_avatar(app, alice, cb_id, "sneaky", 4)
    assert r["type"] == "error" and r["payload"]["code"] == "conversation_access_denied", r
    print("[ok ] non-participant avatar update rejected")


def scenario_conv_avatar_unknown():
    print("[scenario] avatar update on unknown conversation -> UNKNOWN_CONVERSATION")
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_a", 1)
    r = _set_conv_avatar(app, alice, "conv_does_not_exist", "att_x", 2)
    assert r["type"] == "error" and r["payload"]["code"] == "unknown_conversation", r
    print("[ok ] unknown conversation rejected")


def scenario_avatars_survive_reload():
    with tempfile.TemporaryDirectory(prefix="avatar-reload-") as directory:
        for options in (
            {"state_file": str(Path(directory) / "state.json")},
            {"db_file": str(Path(directory) / "state.sqlite")},
        ):
            app = ServerApplication(**options)
            alice = _login(app, "alice", "alice_pw", "avatars-alice", 1)
            group = _create_group(app, alice, 2)
            profile_photo = _upload_image(app, alice, "conv_alice_bob", 3)
            group_photo = _upload_image(app, alice, group, 4)
            assert _set_profile_avatar(app, alice, profile_photo, 5)["type"] == "profile_avatar_update_response"
            assert _set_conv_avatar(app, alice, group, group_photo, 6)["type"] == "conversation_avatar_update_response"

            restored = ServerApplication(**options)
            assert _profile(restored, alice, 7)["payload"]["avatar_attachment_id"] == profile_photo
            assert _conv_in_sync(_sync(restored, alice, 8), group)["avatar_attachment_id"] == group_photo
            assert _set_profile_avatar(restored, alice, "", 9)["type"] == "profile_avatar_update_response"
            assert _set_conv_avatar(restored, alice, group, "", 10)["type"] == "conversation_avatar_update_response"

            cleared = ServerApplication(**options)
            assert _profile(cleared, alice, 11)["payload"]["avatar_attachment_id"] == ""
            assert _conv_in_sync(_sync(cleared, alice, 12), group)["avatar_attachment_id"] == ""
    print("[ok ] profile and conversation avatar references survive reload and clear")


def main() -> int:
    scenarios = [
        scenario_profile_avatar_round_trip,
        scenario_conversation_avatar_round_trip,
        scenario_conv_avatar_non_participant,
        scenario_conv_avatar_unknown,
        scenario_avatars_survive_reload,
    ]
    for s in scenarios:
        s()
    print(f"\nAll {len(scenarios)}/{len(scenarios)} scenarios passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

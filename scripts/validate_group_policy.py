"""Exercise group member permissions through the real TCP server."""
import base64
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import error, snapshot
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_stories import png
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.services.group_policy import GroupPermission


def check_group_policy(**storage):
    app = ServerApplication(**storage)
    policy = MessageType.GROUP_POLICY_REQUEST
    change_profile = MessageType.GROUP_PROFILE_UPDATE_REQUEST
    send = MessageType.MESSAGE_SEND
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        created = alice.request(MessageType.CONVERSATION_CREATE, {
            "title": "Group policy fixture", "participant_user_ids": ["u_bob"],
        })["payload"]
        cid = created["conversation_id"]
        target = {"conversation_id": cid}
        profile = {**target, "title": "Renamed group", "description": "Shared project notes", "version": created["version"]}
        error(bob, change_profile, profile, "conversation_permission_denied")
        photo = {**target, "content_b64": base64.b64encode(png()).decode("ascii")}
        error(bob, MessageType.AVATAR_UPLOAD_REQUEST, photo, "conversation_permission_denied")
        error(alice, change_profile, {**profile, "title": " "}, "invalid_group_profile")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
            error(alice, change_profile, profile, "unknown")
        assert snapshot(bob, cid)["title"] == created["title"]
        changed = alice.request(change_profile, profile)["payload"]
        assert changed["title"] == profile["title"] and changed["channel_description"] == profile["description"]
        assert snapshot(bob, cid)["title"] == profile["title"]
        assert any(frame["type"] == "conversation_updated" and frame["payload"]["title"] == profile["title"]
                   for frame in bob.pending)
        error(alice, change_profile, profile, "group_profile_conflict")
        default = bob.request(policy, target)["payload"]
        assert default == created["group_policy"] and default["revision"] == 0
        assert not default["allowed"] & GroupPermission.ADD_MEMBERS
        assert default["allowed"] & GroupPermission.VIDEO_NOTE
        wanted = {**target, "allowed": int(GroupPermission.TEXT | GroupPermission.FILE),
                  "slowmode_seconds": 10, "revision": 0}
        error(bob, policy, wanted, "conversation_permission_denied")
        error(alice, policy, {**wanted, "slowmode_seconds": 23}, "invalid_group_policy")
        error(alice, policy, {**wanted, "allowed": 1 << 22}, "invalid_group_policy")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
            error(alice, policy, wanted, "unknown")
        assert bob.request(policy, target)["payload"] == default

        saved = alice.request(policy, wanted)["payload"]
        assert saved["revision"] == 1 and saved["allowed"] == wanted["allowed"]
        assert snapshot(bob, cid)["group_policy"] == saved
        assert any(frame["type"] == "conversation_updated" and frame["payload"]["group_policy"] == saved
                   for frame in bob.pending)
        error(alice, policy, wanted, "group_policy_conflict")
        assert alice.request(policy, {**wanted, "revision": 1})["payload"] == saved

        first = bob.request(send, {**target, "text": "One allowed member message"})
        assert first["type"] == "message_deliver"
        message_id = first["payload"]["message_id"]
        error(bob, send, {**target, "text": "Too soon"}, "group_slow_mode")
        error(bob, MessageType.MESSAGE_PIN, {**target, "message_id": message_id}, "conversation_permission_denied")
        assert alice.request(MessageType.MESSAGE_PIN, {**target, "message_id": message_id})["type"] == "message_pin_updated"
        error(bob, MessageType.POLL_CREATE_REQUEST, {**target, "question": "A poll", "options": ["A", "B"]},
              "group_send_forbidden")
        error(bob, MessageType.MESSAGE_SEND_ATTACHMENT, {
            **target, "filename": "a.png", "mime_type": "image/png", "size_bytes": 1, "content_b64": "YQ==",
        }, "group_send_forbidden")
        assert alice.request(send, {**target, "text": "Owner bypasses slow mode"})["type"] == "message_deliver"
        with patch.object(app.chat_service, "_now_ms", return_value=first["payload"]["created_at_ms"] + 11_000):
            assert bob.request(send, {**target, "text": "Allowed after delay"})["type"] == "message_deliver"
        alice.request(policy, {**wanted, "revision": 1, "allowed": wanted["allowed"] | int(GroupPermission.CHANGE_INFO)})
        latest = snapshot(bob, cid)
        member_profile = {**target, "title": "Changed by a member", "description": "Member change", "version": latest["version"]}
        assert bob.request(change_profile, member_profile)["payload"]["title"] == member_profile["title"]
        photo_result = bob.request(MessageType.AVATAR_UPLOAD_REQUEST, photo)
        assert photo_result["type"] == "avatar_upload_response" and photo_result["payload"]["avatar_attachment_id"]
        saved = alice.request(policy, {**wanted, "revision": 2})["payload"]
        member_profile["version"] = snapshot(bob, cid)["version"]
        error(bob, change_profile, member_profile, "conversation_permission_denied")
        error(bob, MessageType.AVATAR_UPLOAD_REQUEST, {**photo, "content_b64": ""}, "conversation_permission_denied")
    if storage:
        app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as bob:
        bob.login("bob")
        assert bob.request(policy, target)["payload"] == saved
        assert snapshot(bob, cid)["group_policy"]["slowmode_seconds"] == 10
        assert snapshot(bob, cid)["title"] == member_profile["title"]
        assert snapshot(bob, cid)["channel_description"] == member_profile["description"]
        assert snapshot(bob, cid)["avatar_attachment_id"] == photo_result["payload"]["avatar_attachment_id"]


def check_group_video_notes(**storage):
    app = ServerApplication(**storage)
    policy = MessageType.GROUP_POLICY_REQUEST
    send_attachment = MessageType.MESSAGE_SEND_ATTACHMENT
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        groups = [alice.request(MessageType.CONVERSATION_CREATE, {
            "title": title, "participant_user_ids": ["u_bob"],
        })["payload"] for title in ("Legacy allowed video", "Legacy denied video")]
        for group, allowed in zip(groups, (GroupPermission.VIDEO, GroupPermission.FILE)):
            app.state.conversations[group["conversation_id"]].group_policy = {
                "allowed": int(allowed), "slowmode_seconds": 0, "revision": 1,
            }
        app.state.save_runtime_state()
    if storage:
        app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        target = {"conversation_id": groups[0]["conversation_id"]}
        denied = {"conversation_id": groups[1]["conversation_id"]}
        previous = bob.request(policy, target)["payload"]
        assert previous["allowed"] == int(GroupPermission.VIDEO | GroupPermission.VIDEO_NOTE)
        assert not bob.request(policy, denied)["payload"]["allowed"] & (GroupPermission.VIDEO | GroupPermission.VIDEO_NOTE)
        note = {**target, "filename": "video-message.mp4", "mime_type": "video/mp4", "size_bytes": 1, "content_b64": "YQ=="}
        ordinary = {**note, "filename": "clip.mp4"}
        assert bob.request(send_attachment, note)["type"] == "message_deliver"
        error(bob, send_attachment, {**note, **denied}, "group_send_forbidden")
        saved = alice.request(policy, {**target, "allowed": int(GroupPermission.VIDEO),
                                       "slowmode_seconds": 0, "revision": previous["revision"]})["payload"]
        error(bob, send_attachment, note, "group_send_forbidden")
        assert bob.request(send_attachment, ordinary)["type"] == "message_deliver"
        complete = MessageType.ATTACHMENT_UPLOAD_COMPLETE_REQUEST

        def prepare_typed_clip(conversation, kind):
            upload = bob.request(MessageType.ATTACHMENT_UPLOAD_INIT_CONFIGURED_REQUEST, {
                **conversation, "filename": "clip.mp4", "mime_type": "video/mp4", "total_size_bytes": 1,
                "options": {"document_media": {"kind": kind}},
            })["payload"]["upload_id"]
            assert bob.request(MessageType.ATTACHMENT_UPLOAD_CHUNK_REQUEST, {
                "upload_id": upload, "sequence": 0, "content_b64": "YQ==",
            })["type"] == "attachment_upload_chunk_ack"
            return {"upload_id": upload, "caption": ""}

        error(bob, complete, prepare_typed_clip(target, "animation"), "group_send_forbidden")
        error(bob, complete, prepare_typed_clip(target, "file"), "group_send_forbidden")
        file_only = bob.request(complete, prepare_typed_clip(denied, "file"))
        assert file_only["type"] == "message_deliver"
        assert file_only["payload"]["document_media"]["kind"] == "file"
        updated = alice.request(policy, {**target, "allowed": int(GroupPermission.VIDEO | GroupPermission.FILE),
                                         "slowmode_seconds": 0, "revision": saved["revision"]})["payload"]
        as_file = bob.request(complete, prepare_typed_clip(target, "file"))
        assert as_file["type"] == "message_deliver" and as_file["payload"]["document_media"]["kind"] == "file"
        saved = alice.request(policy, {**target, "allowed": int(GroupPermission.VIDEO),
                                       "slowmode_seconds": 0, "revision": updated["revision"]})["payload"]
    if storage:
        app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert bob.request(policy, target)["payload"] == saved
        error(bob, send_attachment, note, "group_send_forbidden")
        alice.request(policy, {**target, "allowed": int(GroupPermission.VIDEO_NOTE), "slowmode_seconds": 0,
                               "revision": saved["revision"]})
        error(bob, send_attachment, ordinary, "group_send_forbidden")
        assert bob.request(send_attachment, note)["type"] == "message_deliver"


def check_group_poll_photo(**storage):
    app = ServerApplication(**storage)
    create = MessageType.POLL_CREATE_CONFIGURED_REQUEST
    policy = MessageType.GROUP_POLICY_REQUEST
    photo = base64.b64encode(png()).decode("ascii")
    blob_dir = Path(storage["attachment_dir"]) if storage.get("attachment_dir") else None

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        group = alice.request(MessageType.CONVERSATION_CREATE, {
            "title": "Poll photo fixture", "participant_user_ids": ["u_bob"],
        })["payload"]
        target = {"conversation_id": group["conversation_id"]}
        request = {**target, "question": "Vote on this photo?", "options": ["Yes", "No"],
                   "settings": {"option_photos_b64": ["", photo]}, "photo_b64": photo}
        option_only = {**request, "photo_b64": ""}
        error(bob, create, {**request, "photo_b64": "invalid!"}, "invalid_attachment_payload")
        error(bob, create, {**request, "settings": {"option_photos_b64": [photo]}}, "invalid_attachment_payload")
        error(bob, create, {**request, "settings": {"option_photos_b64": ["", "invalid!"]}}, "invalid_attachment_payload")
        before = set(app.state.attachments)
        for revision, allowed in enumerate((GroupPermission.PHOTO, GroupPermission.POLL)):
            alice.request(policy, {**target, "allowed": int(allowed), "revision": revision, "slowmode_seconds": 0})
            error(bob, create, request, "group_send_forbidden")
            error(bob, create, option_only, "group_send_forbidden")
        alice.request(policy, {**target, "allowed": int(GroupPermission.POLL | GroupPermission.PHOTO),
                               "revision": 2, "slowmode_seconds": 0})
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
            error(bob, create, request, "unknown")
        assert set(app.state.attachments) == before
        if blob_dir is not None:
            assert not list(blob_dir.glob("*.bin"))
        created = bob.request(create, request)
        assert created["type"] == "poll_updated", created
        row = created["payload"]
        assert row["filename"] == "poll-photo.png" and row["mime_type"] == "image/png"
        empty, option_id = row["poll"]["option_photo_ids"]
        assert not empty and option_id and option_id != row["attachment_id"]
        if blob_dir is not None:
            attachment = app.state.attachments[row["attachment_id"]]
            assert attachment.content_b64 == "" and (blob_dir / attachment.storage_key).read_bytes() == png()
        vote = alice.request(MessageType.POLL_VOTE_REQUEST, {**target, "message_id": row["message_id"],
                                                            "option_indices": [1]})
        assert vote["payload"]["poll"]["my_choices"] == [1]
        assert vote["payload"]["poll"]["option_photo_ids"] == ["", option_id]
        assert any(frame["type"] == "poll_updated" and frame["payload"].get("attachment_id") == row["attachment_id"]
                   for frame in alice.pending)
        fetch = {"attachment_id": row["attachment_id"]}
        option_fetch = {"attachment_id": option_id}
        assert alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, fetch)["payload"]["content_b64"] == photo
        assert alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, option_fetch)["payload"]["content_b64"] == photo

        extra = bob.request(create, {**option_only, "question": "Photo removal test"})["payload"]
        extra_photo = extra["poll"]["option_photo_ids"][1]
        delete = {**target, "message_id": extra["message_id"]}
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
            error(bob, MessageType.MESSAGE_DELETE, delete, "unknown")
        assert extra_photo in app.state.attachments
        assert bob.request(MessageType.MESSAGE_DELETE, delete)["type"] == "message_deleted"
        error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": extra_photo}, "unknown_attachment")
        if blob_dir is not None:
            assert not (blob_dir / f"{extra_photo}.bin").exists()

        quiz_settings = {"correct_options": [1], "explanation": "Private feedback", "explanation_photo_b64": photo}
        quiz_request = {**target, "question": "Find the correct option", "options": ["First", "Second"],
                        "settings": quiz_settings}
        error(bob, create, {**quiz_request, "settings": {"explanation_photo_b64": photo}}, "invalid_input_payload")
        created_quiz = bob.request(create, quiz_request)
        assert created_quiz["type"] == "poll_updated"
        quiz = created_quiz["payload"]
        explanation_id = quiz["poll"]["explanation_photo_id"]
        quiz_target = {**target, "message_id": quiz["message_id"]}
        feedback_file = {"attachment_id": explanation_id}
        assert explanation_id
        before_vote = alice.request(MessageType.POLL_GET_REQUEST, quiz_target)["payload"]["poll"]
        assert not before_vote["explanation_photo_id"] and not before_vote["explanation"]
        assert any(event["type"] == "poll_updated" and event["payload"]["message_id"] == quiz["message_id"]
                   and not event["payload"]["poll"]["explanation_photo_id"] for event in alice.pending)
        error(alice, MessageType.ATTACHMENT_FETCH_REQUEST, feedback_file, "attachment_access_denied")
        feedback = alice.request(MessageType.POLL_VOTE_REQUEST, {**quiz_target, "option_indices": [1]})
        assert feedback["payload"]["poll"]["explanation_photo_id"] == explanation_id
        assert alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, feedback_file)["payload"]["content_b64"] == photo

    with local_server(ServerApplication(**storage)) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        restored = next(item for item in snapshot(alice, target["conversation_id"])["messages"]
                        if item["message_id"] == row["message_id"])
        assert restored["attachment_id"] == row["attachment_id"] and restored["poll"]["options"][1]["vote_count"] == 1
        assert restored["poll"]["option_photo_ids"] == ["", option_id]
        assert bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, fetch)["payload"]["content_b64"] == photo
        assert bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, option_fetch)["payload"]["content_b64"] == photo
        assert alice.request(MessageType.POLL_GET_REQUEST, quiz_target)["payload"]["poll"]["explanation_photo_id"] == explanation_id
        assert alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, feedback_file)["payload"]["content_b64"] == photo
        left = bob.request(MessageType.CONVERSATION_LEAVE_REQUEST, {**target, "confirmed": True})
        assert left["type"] == "conversation_updated" and not left["payload"]["participant_user_ids"], left
        error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, fetch, "attachment_access_denied")
        error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, option_fetch, "attachment_access_denied")


if __name__ == "__main__":
    with TemporaryDirectory(prefix="group-policy-") as temp:
        check_group_policy(db_file=str(Path(temp) / "groups.sqlite"))
        check_group_policy(state_file=str(Path(temp) / "groups.json"))
        check_group_video_notes(db_file=str(Path(temp) / "group-video.sqlite"))
        check_group_video_notes(state_file=str(Path(temp) / "group-video.json"))
        check_group_poll_photo(db_file=str(Path(temp) / "group-poll-photo.sqlite"),
                               attachment_dir=str(Path(temp) / "poll-photo-blobs"))
        check_group_poll_photo(state_file=str(Path(temp) / "group-poll-photo.json"))
    print("[ok] group permissions, profile editing, conflict, slow mode, live fanout and storage reload")
    print("[ok] legacy video permissions, independent video notes and storage reload")
    print("[ok] poll photo permission intersection, rollback, live delivery, voting and storage reload")

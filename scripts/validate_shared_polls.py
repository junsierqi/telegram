"""Verify shared poll forwards over real TCP, durable stores and current local authority."""
from __future__ import annotations

import json
import sys
import tempfile
from copy import deepcopy
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_direct_conversations import open_chat
from scripts.validate_message_deletion import login
from scripts.validate_saved_message_groups import expect
from server.server.app import ServerApplication
from server.server.notification_activity import activity_records
from server.server.protocol import MessageType

POLL_PHOTO = (
    "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+jZ1s"
    "AAAAASUVORK5CYII="
)
SECOND_OPTION_PHOTO = (
    "iVBORw0KGgoAAAANSUhEUgAAAAMAAAACCAYAAACddGYaAAAAEUlEQVR4nGMQSbn0H4YZkDkAqMsN"
    "t6hxGWIAAAAASUVORK5CYII="
)


def error(peer: Peer, operation: MessageType, payload: dict, code: str) -> None:
    response = peer.request(operation, payload)
    assert response["type"] == "error" and response["payload"]["code"] == code, response


def get_poll(peer: Peer, conversation: str, message: str) -> dict:
    return expect(peer, MessageType.POLL_GET_REQUEST, {
        "conversation_id": conversation, "message_id": message,
    }, "poll_updated")["poll"]


def forward(peer: Peer, source: str, message: str, target: str, key: str) -> dict:
    return expect(peer, MessageType.MESSAGE_FORWARD, {
        "source_conversation_id": source, "source_message_id": message,
        "target_conversation_id": target, "request_id": key,
    }, "message_deliver")


def vote(peer: Peer, conversation: str, message: str, choices: list[int]) -> dict:
    return expect(peer, MessageType.POLL_VOTE_REQUEST, {
        "conversation_id": conversation, "message_id": message, "option_indices": choices,
    }, "poll_updated")["poll"]


def source_message(app: ServerApplication, conversation: str, identifier: str) -> dict:
    return next(item for item in app.state.conversations[conversation].messages
                if item["message_id"] == identifier)


def verify(kind: str, directory: Path) -> None:
    now = 1_800_000_000
    storage = {"state_file" if kind == "json" else "db_file": str(directory / ("shared." + kind))}
    app = ServerApplication(clock=lambda: now, **storage)
    chat = "conv_alice_bob"
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as other_bob:
        login(alice, "alice", "shared-owner")
        login(bob, "bob", "shared-voter")
        login(other_bob, "bob", "shared-second-device")
        own = open_chat(bob, bob.actor)["conversation_id"]
        created = expect(alice, MessageType.POLL_CREATE_CONFIGURED_REQUEST, {
            "conversation_id": chat, "question": "One vote across copies?", "options": ["A", "B"],
            "multiple_choice": False, "settings": {"shuffle_options": True},
        }, "poll_updated")
        original_id = created["message_id"]
        assert created["poll"]["can_close"] is True
        copied = forward(bob, chat, original_id, own, "shared-poll-copy")
        copy_id = copied["message_id"]
        assert copied["poll"]["total_voters"] == 0
        assert copied["poll"]["can_close"] is False
        original = source_message(app, chat, original_id)
        copy = source_message(app, own, copy_id)
        identifier = original["poll_id"]
        assert copy["poll_id"] == identifier and original["poll"] is copy["poll"]
        assert len(app.state.poll_records) == 1
        assert "poll_id" not in json.dumps(copied) and "poll_forwarded" not in json.dumps(copied)
        error(alice, MessageType.POLL_GET_REQUEST, {
            "conversation_id": own, "message_id": copy_id,
        }, "conversation_access_denied")
        order = get_poll(bob, chat, original_id)["option_order"]
        assert get_poll(bob, own, copy_id)["option_order"] == order
        error(bob, MessageType.POLL_CLOSE_REQUEST, {
            "conversation_id": own, "message_id": copy_id,
        }, "poll_close_denied")
        get_poll(alice, chat, original_id)
        get_poll(other_bob, own, copy_id)
        for peer in (alice, bob, other_bob):
            peer.pending.clear()
        sequences = {key: app.state.conversations[key].change_seq for key in (chat, own)}
        voted = vote(bob, own, copy_id, [0])
        assert voted["total_voters"] == 1 and voted["my_choices"] == [0]
        assert get_poll(alice, chat, original_id)["total_voters"] == 1
        assert get_poll(bob, chat, original_id)["my_choices"] == [0]
        assert get_poll(other_bob, own, copy_id)["my_choices"] == [0]
        for key, previous in sequences.items():
            conversation = app.state.conversations[key]
            assert conversation.change_seq > previous
            expected_id = original_id if key == chat else copy_id
            assert any(change["kind"] == "poll_updated" and change["message_id"] == expected_id
                       for change in conversation.changes if change["version"] > previous)
        origin_updates = [item["payload"] for item in bob.pending if item["type"] == "poll_updated"]
        assert any(item["conversation_id"] == chat and item["message_id"] == original_id
                   and item["poll"]["my_choices"] == [0] for item in origin_updates)
        other_updates = [item["payload"] for item in other_bob.pending if item["type"] == "poll_updated"]
        assert {item["conversation_id"] for item in other_updates} >= {chat, own}
        assert all(item["poll"]["my_choices"] == [0] for item in other_updates)
        assert all(not item["payload"]["poll"]["my_choices"] for item in alice.pending
                   if item["type"] == "poll_updated")
        changed = vote(bob, chat, original_id, [1])
        assert changed["total_voters"] == 1
        assert get_poll(bob, own, copy_id)["options"][1]["vote_count"] == 1
        before = {key: (app.state.conversations[key].change_seq,
                        deepcopy(app.state.conversations[key].changes)) for key in (chat, own)}
        baseline = deepcopy(original["poll"])
        with patch.object(app.state, "_write_runtime_state", side_effect=OSError("fixture shared vote failure")):
            error(bob, MessageType.POLL_VOTE_REQUEST, {
                "conversation_id": own, "message_id": copy_id, "option_indices": [0],
            }, "unknown")
        assert original["poll"] is copy["poll"] and original["poll"] == baseline
        for key, previous in before.items():
            conversation = app.state.conversations[key]
            assert (conversation.change_seq, conversation.changes) == previous
        receipt_count = len(app.state.message_send_receipts)
        with patch.object(app.state, "_write_runtime_state", side_effect=OSError("fixture shared forward failure")):
            error(bob, MessageType.MESSAGE_FORWARD, {
                "source_conversation_id": chat, "source_message_id": original_id,
                "target_conversation_id": own, "request_id": "shared-failed-copy",
            }, "unknown")
        assert len(app.state.message_send_receipts) == receipt_count
        assert len(app.state.poll_records) == 1
        replayed = forward(bob, chat, original_id, own, "shared-poll-copy")
        assert replayed["message_id"] == copy_id and replayed["poll"]["options"][1]["vote_count"] == 1

        # A forwarding sender cannot expose creator-only quiz feedback or media.
        quiz = expect(alice, MessageType.POLL_CREATE_CONFIGURED_REQUEST, {
            "conversation_id": chat, "question": "Shared quiz?", "options": ["Right", "Wrong"],
            "multiple_choice": False, "photo_b64": POLL_PHOTO,
            "settings": {"correct_options": [0], "explanation": "Private feedback",
                         "explanation_photo_b64": POLL_PHOTO, "option_photos_b64": [POLL_PHOTO, ""]},
        }, "poll_updated")
        quiz_copy = forward(bob, chat, quiz["message_id"], own, "shared-quiz-copy")
        assert not quiz_copy["poll"]["correct_options"] and not quiz_copy["poll"]["explanation"]
        explanation_photo = quiz["poll"]["explanation_photo_id"]
        option_photo = quiz["poll"]["option_photo_ids"][0]
        error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {
            "attachment_id": explanation_photo,
        }, "attachment_access_denied")
        assert expect(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {
            "attachment_id": option_photo,
        }, "attachment_fetch_response")["content_b64"] == POLL_PHOTO
        captionless = expect(bob, MessageType.MESSAGE_FORWARD, {
            "source_conversation_id": chat, "source_message_id": quiz["message_id"],
            "target_conversation_id": own, "request_id": "quiz-without-attribution",
            "drop_author": True, "drop_media_captions": True,
        }, "message_deliver")
        assert captionless["text"] == "Shared quiz?" and captionless["poll"]
        alice_own = open_chat(alice, alice.actor)["conversation_id"]
        creator_copy = forward(alice, chat, quiz["message_id"], alice_own, "shared-quiz-owner-copy")
        assert creator_copy["poll"]["correct_options"] == [0]
        assert creator_copy["poll"]["can_close"] is False
        error(alice, MessageType.POLL_CLOSE_REQUEST, {
            "conversation_id": alice_own, "message_id": creator_copy["message_id"],
        }, "poll_close_denied")
        get_poll(bob, chat, quiz["message_id"])
        bob.pending.clear()
        # An author-forwarded payload itself contains feedback; each receiver is reprojected.
        forwarded_by_author = forward(alice, alice_own, creator_copy["message_id"], chat, "author-quiz-to-peer")
        assert forwarded_by_author["poll"]["correct_options"] == [0]
        get_poll(bob, chat, forwarded_by_author["message_id"])
        deliveries = [item["payload"] for item in bob.pending if item["type"] == "message_deliver"
                      and item["payload"]["message_id"] == forwarded_by_author["message_id"]]
        assert len(deliveries) == 1 and not deliveries[0]["poll"]["correct_options"]
        assert not deliveries[0]["poll"]["explanation"]
        assert vote(bob, own, quiz_copy["message_id"], [1])["correct_options"] == [0]
        assert get_poll(bob, chat, quiz["message_id"])["correct_options"] == [0]
        expect(alice, MessageType.MESSAGE_DELETE, {
            "conversation_id": chat, "message_id": quiz["message_id"],
        }, "message_deleted")
        for attachment_id in (option_photo, explanation_photo, quiz["attachment_id"]):
            assert expect(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {
                "attachment_id": attachment_id,
            }, "attachment_fetch_response")["content_b64"] == POLL_PHOTO

        # A public-voter poll cannot enter a broadcast channel via forwarding.
        channel = expect(alice, MessageType.CONVERSATION_CREATE, {
            "peer_kind": "channel", "title": "Shared poll broadcast",
        }, "conversation_updated")["conversation_id"]
        public = expect(alice, MessageType.POLL_CREATE_CONFIGURED_REQUEST, {
            "conversation_id": chat, "question": "Public?", "options": ["A", "B"],
            "multiple_choice": False, "settings": {"public_votes": True},
        }, "poll_updated")
        public_copy = forward(bob, chat, public["message_id"], own, "shared-public-copy")
        public_original = source_message(app, chat, public["message_id"])
        with patch.object(app.state, "_write_runtime_state", side_effect=OSError("fixture public vote failure")):
            error(bob, MessageType.POLL_VOTE_REQUEST, {
                "conversation_id": own, "message_id": public_copy["message_id"], "option_indices": [0],
            }, "unknown")
        assert not list(activity_records(public_original)) and not public_original["poll"]["votes"]
        assert vote(bob, own, public_copy["message_id"], [0])["total_voters"] == 1
        assert any(item.actor_user_id == bob.actor and item.kind == "poll_vote"
                   for item in activity_records(public_original)), "Original author lost its public-vote activity"
        voters = expect(bob, MessageType.POLL_VOTERS_REQUEST, {
            "conversation_id": own, "message_id": public_copy["message_id"], "option": 0,
            "offset": 0, "limit": 10, "revision": 0,
        }, "poll_voters_response")
        assert voters["total"] == 1 and len(voters["voters"]) == 1
        error(alice, MessageType.MESSAGE_FORWARD, {
            "source_conversation_id": chat, "source_message_id": public["message_id"],
            "target_conversation_id": channel, "request_id": "public-poll-channel-denied",
        }, "conversation_permission_denied")

        moderated = expect(alice, MessageType.CONVERSATION_CREATE, {
            "peer_kind": "channel", "title": "Original poll post permissions",
            "participant_user_ids": [bob.actor],
        }, "conversation_updated")["conversation_id"]
        role = {"conversation_id": moderated, "target_user_id": bob.actor}
        expect(alice, MessageType.CONVERSATION_ROLE_UPDATE_REQUEST, {**role, "role": "admin"},
               "conversation_updated")
        channel_quiz = expect(bob, MessageType.POLL_CREATE_CONFIGURED_REQUEST, {
            "conversation_id": moderated, "question": "Channel quiz?", "options": ["A", "B"],
            "multiple_choice": False, "settings": {"correct_options": [0]},
        }, "poll_updated")
        manager_view = get_poll(alice, moderated, channel_quiz["message_id"])
        assert manager_view["can_close"] is True and not manager_view["correct_options"]
        hidden_copy = expect(bob, MessageType.MESSAGE_FORWARD, {
            "source_conversation_id": moderated, "source_message_id": channel_quiz["message_id"],
            "target_conversation_id": own, "request_id": "hidden-own-channel-poll",
            "drop_author": True, "drop_media_captions": False,
        }, "message_deliver")
        assert hidden_copy["poll"]["can_close"] is False
        # Fixture-only legacy shape: TASK205 copy had receipt but no private marker.
        legacy_copy = source_message(app, own, hidden_copy["message_id"])
        legacy_copy.pop("poll_forwarded")
        app.state.save_runtime_state()
        assert get_poll(bob, own, hidden_copy["message_id"])["can_close"] is False
        error(bob, MessageType.POLL_CLOSE_REQUEST, {
            "conversation_id": own, "message_id": hidden_copy["message_id"],
        }, "poll_close_denied")
        expect(alice, MessageType.CONVERSATION_ROLE_UPDATE_REQUEST, {**role, "role": "member"},
               "conversation_updated")
        demoted = get_poll(bob, moderated, channel_quiz["message_id"])
        assert demoted["revision"] == channel_quiz["poll"]["revision"] and demoted["can_close"] is False
        error(bob, MessageType.POLL_CLOSE_REQUEST, {
            "conversation_id": moderated, "message_id": channel_quiz["message_id"],
        }, "channel_post_forbidden")
        manager_closed = expect(alice, MessageType.POLL_CLOSE_REQUEST, {
            "conversation_id": moderated, "message_id": channel_quiz["message_id"],
        }, "poll_updated")["poll"]
        assert manager_closed["closed"] and manager_closed["can_close"] is False
        assert get_poll(bob, own, hidden_copy["message_id"])["closed"]

        # Source membership allows adding options independently of creator-only closing.
        opened = expect(alice, MessageType.POLL_CREATE_CONFIGURED_REQUEST, {
            "conversation_id": chat, "question": "Shared open options?", "options": ["A", "B"],
            "multiple_choice": True,
            "settings": {"public_votes": True, "open_answers": True, "shuffle_options": True},
        }, "poll_updated")
        opened_id = opened["message_id"]
        member = get_poll(bob, chat, opened_id)
        assert member["can_add_option"] is True and member["can_close"] is False
        open_copy = forward(bob, chat, opened_id, own, "shared-open-copy")
        open_copy_id = open_copy["message_id"]
        assert open_copy["poll"]["can_add_option"] is False
        error(bob, MessageType.POLL_ADD_OPTION_REQUEST, {
            "conversation_id": own, "message_id": open_copy_id, "text": "Copy option",
        }, "conversation_permission_denied")
        # Safe projection checks: attribution does not supply source-context capability.
        copy_record = source_message(app, own, open_copy_id)
        projection = deepcopy(copy_record)
        for name in ("forwarded_from_name", "forwarded_from_sender_user_id",
                     "forwarded_from_conversation_id", "forwarded_from_message_id"):
            projection.pop(name, None)
        assert projection["poll_forwarded"] is True
        assert not app.polls_service.original_context(projection)
        assert app.chat_service._poll_descriptor(projection, bob.actor, own).can_add_option is False
        before_append = deepcopy(source_message(app, chat, opened_id)["poll"])
        with patch.object(app.state, "_write_runtime_state", side_effect=OSError("fixture append failure")):
            error(bob, MessageType.POLL_ADD_OPTION_REQUEST, {
                "conversation_id": chat, "message_id": opened_id, "text": "C",
            }, "unknown")
        assert source_message(app, chat, opened_id)["poll"] == before_append
        added = expect(bob, MessageType.POLL_ADD_OPTION_REQUEST, {
            "conversation_id": chat, "message_id": opened_id, "text": "C",
        }, "poll_updated")["poll"]
        assert added["can_add_option"] is True and added["can_close"] is False
        assert [index for index in added["option_order"] if index < 2] == member["option_order"]
        shared = get_poll(bob, own, open_copy_id)
        assert shared["options"] == added["options"] and shared["can_add_option"] is False
        assert shared["revision"] > member["revision"]
        assert vote(bob, own, open_copy_id, [0, 2])["my_choices"] == [0, 2]
        assert get_poll(bob, chat, opened_id)["my_choices"] == [0, 2]
        for index in range(9):
            expect(bob, MessageType.POLL_ADD_OPTION_REQUEST, {
                "conversation_id": chat, "message_id": opened_id, "text": "Extra " + str(index),
            }, "poll_updated")
        assert get_poll(bob, chat, opened_id)["can_add_option"] is False
        error(bob, MessageType.POLL_ADD_OPTION_REQUEST, {
            "conversation_id": chat, "message_id": opened_id, "text": "Thirteenth",
        }, "poll_invalid_option")
        expect(alice, MessageType.POLL_CLOSE_REQUEST, {
            "conversation_id": chat, "message_id": opened_id,
        }, "poll_updated")
        assert get_poll(bob, chat, opened_id)["can_add_option"] is False
        assert get_poll(bob, own, open_copy_id)["closed"]
        error(bob, MessageType.POLL_ADD_OPTION_REQUEST, {
            "conversation_id": chat, "message_id": opened_id, "text": "After close",
        }, "poll_closed")

        # Surviving copies keep data and canonical deadline after original removal.
        timed = expect(alice, MessageType.POLL_CREATE_CONFIGURED_REQUEST, {
            "conversation_id": chat, "question": "Survives original?", "options": ["Yes", "No"],
            "multiple_choice": False, "settings": {"close_at_ms": (now + 90) * 1000},
        }, "poll_updated")
        timed_copy = forward(bob, chat, timed["message_id"], own, "shared-timed-copy")
        expect(alice, MessageType.MESSAGE_DELETE, {
            "conversation_id": chat, "message_id": timed["message_id"],
        }, "message_deleted")
        assert vote(bob, own, timed_copy["message_id"], [0])["total_voters"] == 1
        now += 91
        with patch.object(app.state, "_write_runtime_state", side_effect=OSError("fixture expiry failure")):
            assert not app.polls_service.expire_due()
        app.expire_polls()
        assert get_poll(bob, own, timed_copy["message_id"])["closed"]
        error(bob, MessageType.POLL_VOTE_REQUEST, {
            "conversation_id": own, "message_id": timed_copy["message_id"], "option_indices": [1],
        }, "poll_closed")
        expect(alice, MessageType.POLL_CLOSE_REQUEST, {
            "conversation_id": chat, "message_id": original_id,
        }, "poll_updated")
        assert get_poll(bob, own, copy_id)["closed"]
        app.state.save_runtime_state()
        restored = ServerApplication(clock=lambda: now, **storage)
        restored_original = source_message(restored, chat, original_id)
        restored_copy = source_message(restored, own, copy_id)
        assert restored_original["poll"] is restored_copy["poll"]
        assert restored_copy["poll"]["votes"][bob.actor] == [1] and restored_copy["poll"]["closed"]
        assert source_message(restored, own, timed_copy["message_id"])["poll"]["closed"]
        restored_open = source_message(restored, chat, opened_id)
        restored_open_copy = source_message(restored, own, open_copy_id)
        assert restored_open["poll"] is restored_open_copy["poll"]
        assert len(restored_open["poll"]["options"]) == 12
        assert restored_open["poll"]["votes"][bob.actor] == [0, 2]
        assert restored.chat_service._poll_descriptor(restored_open, bob.actor, chat).can_add_option is False
        # Hidden local copies do not grant access even when another reference is visible.
        expect(bob, MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
            "conversation_id": own, "message_ids": [copy_id],
            "for_everyone": False, "request_id": "f" * 32,
        }, "message_delete_batch_response")
        error(bob, MessageType.POLL_GET_REQUEST, {
            "conversation_id": own, "message_id": copy_id,
        }, "unknown_message")
        assert get_poll(bob, chat, original_id)["closed"]
    print(f"[ok] {kind}: real shared forwards, votes, authority, viewer pushes, atomic rollback, expiry and reload")


def verify_option_photos(kind: str, directory: Path, quiz: bool = False,
                         question_photo: bool = False, feedback_photo: bool = False) -> None:
    assert not feedback_photo or quiz
    prefix = "quiz-option-photos." if quiz else "option-photos."
    prefix = ("question-" if question_photo else "") + ("feedback-" if feedback_photo else "") + prefix
    storage = {"state_file" if kind == "json" else "db_file": str(directory / (prefix + kind))}
    app = ServerApplication(**storage)
    copies = []
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        login(alice, "alice", "option-photo-owner")
        login(bob, "bob", "option-photo-member")
        chat = "conv_alice_bob"
        own = open_chat(bob, bob.actor)["conversation_id"]
        configurations = (
            (False, False, False), (True, False, False), (False, False, True),
            (True, False, True), (False, True, True), (True, True, True),
        )
        for multiple, opened, public in configurations[:4] if quiz else configurations:
            name = f"{int(multiple)}-{int(opened)}-{int(public)}"
            photos = [POLL_PHOTO, SECOND_OPTION_PHOTO if multiple else ""]
            answers = [0, 1] if multiple else [1]
            settings = {"public_votes": public, "open_answers": opened,
                        "shuffle_options": True, "option_photos_b64": photos}
            if quiz:
                settings.update(revoting=False, correct_options=answers,
                                explanation="Original answer feedback")
            if feedback_photo:
                settings["explanation_photo_b64"] = SECOND_OPTION_PHOTO
            created = expect(alice, MessageType.POLL_CREATE_CONFIGURED_REQUEST, {
                "conversation_id": chat, "question": "Shared option photos " + name,
                "options": ["Photo A", "Option B"], "multiple_choice": multiple,
                "settings": settings,
                "photo_b64": POLL_PHOTO if question_photo else "",
            }, "poll_updated")
            original = created["message_id"]
            photo_ids = created["poll"]["option_photo_ids"]
            assert photo_ids[0] and bool(photo_ids[1]) == multiple
            assert not multiple or photo_ids[0] != photo_ids[1]
            feedback_id = created["poll"]["explanation_photo_id"]
            if feedback_photo:
                assert feedback_id
                error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": feedback_id},
                      "attachment_access_denied")
            if question_photo or feedback_photo:
                copied = expect(bob, MessageType.MESSAGE_FORWARD, {
                    "source_conversation_id": chat, "source_message_id": original,
                    "target_conversation_id": own, "request_id": "shared-option-photo-" + name,
                    "drop_author": True, "drop_media_captions": True,
                }, "message_deliver")
            else:
                copied = forward(bob, chat, original, own, "shared-option-photo-" + name)
            assert copied["text"] == "Shared option photos " + name
            for field in ("attachment_id", "filename", "mime_type", "size_bytes"):
                assert copied[field] == created[field], field
            copy_id = copied["message_id"]
            assert copied["poll"]["option_photo_ids"] == photo_ids
            assert copied["poll"]["can_close"] is False and copied["poll"]["can_add_option"] is False
            assert copied["poll"]["quiz"] == quiz
            if quiz:
                assert copied["poll"]["correct_options"] == [] and copied["poll"]["explanation"] == ""
                assert copied["poll"]["explanation_photo_id"] == ""
            order = get_poll(bob, own, copy_id)["option_order"]
            if opened:
                added = expect(bob, MessageType.POLL_ADD_OPTION_REQUEST, {
                    "conversation_id": chat, "message_id": original, "text": "Text C",
                }, "poll_updated")["poll"]
                assert added["can_add_option"] is True and added["can_close"] is False
                assert added["option_photo_ids"] == photo_ids + [""]
                assert [index for index in added["option_order"] if index < 2] == order
            picks = answers if quiz else [0, 2 if opened else 1] if multiple else [0]
            voted = vote(bob, own, copy_id, picks)
            assert voted["my_choices"] == picks
            if quiz:
                assert voted["correct_options"] == answers and voted["explanation"] == "Original answer feedback"
                assert voted["option_photo_ids"] == photo_ids
                assert voted["explanation_photo_id"] == feedback_id
            assert get_poll(alice, chat, original)["total_voters"] == 1
            expect(alice, MessageType.MESSAGE_DELETE, {
                "conversation_id": chat, "message_id": original,
            }, "message_deleted")
            media = list(zip(photo_ids, photos)) + [
                (created["attachment_id"], POLL_PHOTO), (feedback_id, SECOND_OPTION_PHOTO)]
            for identifier, photo in media:
                if identifier:
                    assert expect(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {
                        "attachment_id": identifier,
                    }, "attachment_fetch_response")["content_b64"] == photo
            copies.append((copy_id, photo_ids, media, picks, opened, feedback_id))
    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as bob:
        login(bob, "bob", "option-photo-reload")
        for copy_id, photo_ids, media, picks, opened, feedback_id in copies:
            poll = get_poll(bob, own, copy_id)
            assert poll["option_photo_ids"] == photo_ids + ([""] if opened else [])
            assert poll["my_choices"] == picks and poll["can_close"] is False
            assert poll["can_add_option"] is False
            assert poll["quiz"] == quiz
            if quiz:
                assert poll["correct_options"] == picks and poll["explanation"] == "Original answer feedback"
                assert poll["explanation_photo_id"] == feedback_id
            for identifier, photo in media:
                if identifier:
                    assert expect(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {
                        "attachment_id": identifier,
                    }, "attachment_fetch_response")["content_b64"] == photo
    label = "quiz" if quiz else "nonquiz"
    print(f"[ok] {kind}: {len(copies)} {label} option-photo paths question={question_photo} feedback={feedback_photo}")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="shared-polls-") as directory:
        for kind in ("json", "sqlite"):
            verify(kind, Path(directory))
            verify_option_photos(kind, Path(directory))
            verify_option_photos(kind, Path(directory), quiz=True)
            verify_option_photos(kind, Path(directory), question_photo=True)
            verify_option_photos(kind, Path(directory), quiz=True, question_photo=True)
            verify_option_photos(kind, Path(directory), quiz=True, feedback_photo=True)
            verify_option_photos(kind, Path(directory), quiz=True, question_photo=True, feedback_photo=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

"""Exercise supported desktop controls against a disposable real TCP backend.

The fixture delays responses to exercise dialog destruction and peer switches;
auth, contacts, group creation and media pagination still use production RPCs.
"""
from __future__ import annotations

import argparse
from base64 import b64decode
from contextlib import ExitStack
import hashlib
import io
import json
import os
import re
import shutil
import struct
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
import wave
from unittest.mock import patch

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO))

from scripts._desktop_runtime import require_qt_core
from scripts.validate_connection_resume import Peer
from scripts.validate_proxy_transport import relay as owned_proxy_relay
from scripts.personal_channel_faults import personal_channel_faults
from scripts.validate_sticker_library import DOCUMENT, WEBP, upload_sticker
from scripts.validation_media import upload_document
from scripts.call_transport_fixture import (
    drop_first_call_reply, defer_first_conference_reply, drop_first_conference_departure_reply,
    drop_first_conference_decline_reply,
)
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.main import _build_call_media_grant
from server.server.media_plane import ThreadedUdpMediaServer
from server.server.state import ConversationRecord, InMemoryState
from server.server.protocol import ErrorCode, ServiceError, MessageType
from server.server.services.two_fa import generate_totp_code, verify_totp


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--require-native-audio", action="store_true")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--binary", type=Path)
    parser.add_argument("--evidence-dir", type=Path, help="Retain profile gallery render evidence")
    parser.add_argument('--qt-bin', type=Path, default=os.environ.get('TELEGRAM_QT_BIN'), help='Qt SDK bin directory; overrides the legacy default')
    parser.add_argument('--expected-qt-version', help='Require matching compiled and loaded Qt versions')
    parser.add_argument("--app-timeout", type=int, default=120, help="Timeout for the combined desktop workflow process")
    args = parser.parse_args()
    if args.qt_bin:
        try:
            require_qt_core(args.qt_bin)
        except AssertionError as error:
            parser.error(str(error))
    candidates = [REPO / build / "client/src" / config / ("app_desktop" + extension)
                  for build in ("build-codex-verify", "build-ui-verify", "build-verify", "build", "build-linux", "build-wsl")
                  for config in ("Debug", "", "Release")
                  for extension in ((".exe",) if sys.platform == "win32" else ("",))]
    binary = args.binary or next((p for p in candidates if p.exists()), None)
    if binary is None or not binary.is_file():
        if args.binary:
            print("[FAIL] explicitly selected app_desktop binary is missing")
            return 1
        print("[skip] desktop UI workflows require a built app_desktop binary")
        return 0

    os.environ.setdefault("TELEGRAM_RPC_DIAGNOSTICS", "1")
    with tempfile.TemporaryDirectory(prefix="telegram-ui-workflow-storage-") as directory:
        return run_workflows(args, binary, str(Path(directory) / "service.sqlite3"))


def run_workflows(args, binary: Path, database_path: str) -> int:
    email_outbox = []
    mailbox = None
    reset_mailbox = None
    update_mailbox = None
    address = "desktop-workflow@example.test"
    updated_address = "updated-desktop-workflow@example.test"

    def deliver_fixture(recipient, code):
        assert recipient == address and mailbox is not None
        mailbox.write_text(code, encoding="ascii")
        email_outbox.append(recipient)

    def deliver_reset_fixture(recipient, code):
        assert recipient == address and reset_mailbox is not None
        reset_mailbox.write_text(code, encoding="ascii")

    def deliver_update_fixture(recipient, code):
        assert recipient == updated_address and update_mailbox is not None
        update_mailbox.write_text(code, encoding="ascii")

    relay = ThreadedUdpMediaServer(("127.0.0.1", 0), authorizer=lambda _: False)
    app = ServerApplication(db_file=database_path, email_sender=deliver_fixture, password_reset_sender=deliver_reset_fixture,
                            email_update_sender=deliver_update_fixture,
                            call_relay_endpoint=f"127.0.0.1:{relay.server_address[1]}")
    summary_guest = app.auth_service.register(
        username="conference_summary_fixture", password="conference_summary_pw",
        display_name="Summary Guest", device_id="conference-summary-bootstrap",
    )["user_id"]
    # Populate a multi-page history within a single test run.
    app.rate_limiter.configure("message_send", rate=5.0, burst=80)
    relay.call_grant = _build_call_media_grant(app.state,
        session_resolver=app.auth_service.resolve_session, state_access=app._access_state)
    create_conference = app.conference_service.create
    conference_create_attempts = []
    replacement_create_attempts = []

    def interrupt_first_conference_create(*args, **kwargs):
        if len(args) > 2 and args[2] in ("Replacement conference fixture", "Pending replacement busy fixture",
                                        "Conference switch destination fixture", "Invitation switch ringing fixture",
                                        "Invitation switch destination fixture"):
            replacement_create_attempts.append(kwargs.get("join_creator", True))
            return create_conference(*args, **kwargs)
        conference_create_attempts.append(kwargs.get("join_creator", True))
        time.sleep(0.1)
        if len(conference_create_attempts) == 1:
            raise ServiceError(ErrorCode.UNKNOWN, "Call creation interrupted. Try again.")
        return create_conference(*args, **kwargs)

    app.conference_service.create = interrupt_first_conference_create
    fixture_secret, _ = app.two_fa_service.begin_enable("u_alice")
    app.two_fa_service.confirm_enable("u_alice", generate_totp_code(fixture_secret))
    begin_enable = app.two_fa_service.begin_enable

    def fixture_enrollment(user_id):
        # Pin the enrollment key only for this local integration fixture.
        # The actual service still creates pending enrollment and verifies the code.
        with patch("server.server.services.two_fa._generate_secret_b32", return_value=fixture_secret):
            return begin_enable(user_id)

    app.two_fa_service.begin_enable = fixture_enrollment
    app.drafts_service.save("u_alice", "conv_alice_bob", "Draft from another device",
                            formatting={"spans": [{"offset": 0, "length": 5, "tags": "**"}], "blocks": []})
    app.state.account_settings["u_alice"] = {"notifications_enabled": False}
    create_poll = app.polls_service.create

    def provision_checklist_fixture(**values):
        message = create_poll(**values)
        if values["sender_user_id"] == "u_alice" and values["question"] == "Desktop timed quiz":
            # Exercise the free account first, then provision the checklist entitlement.
            app.state.account_features.setdefault("u_alice", {})["premium"] = True
            app.state.account_features.setdefault("u_bob", {})["premium"] = True
        return message

    app.polls_service.create = provision_checklist_fixture
    call_history_deletes: list[tuple[str, str, bool, bool]] = []
    delete_call_history = app.call_session_service.delete_history

    def observe_call_history_delete(
        user_id: str, call_id: str, delete_all: bool, for_everyone: bool
    ) -> dict[str, list[str]]:
        call_history_deletes.append((user_id, call_id, delete_all, for_everyone))
        return delete_call_history(user_id, call_id, delete_all, for_everyone)

    app.call_session_service.delete_history = observe_call_history_delete
    end_call = app.call_session_service.end
    replacement_end_failures = []

    def fail_first_replacement_end(call_id, actor, device_id, *, session_id=""):
        record = app.state.calls.get(call_id)
        if (replacement_create_attempts and not replacement_end_failures and record is not None
                and actor == record.caller_user_id == "u_alice" and record.state == "accepted"):
            replacement_end_failures.append(call_id)

            def fail_save(state):
                assert call_id in state.call_history, "Replacement did not reach durable terminal history"
                raise OSError("Could not save the current call. Try again.")

            with patch.object(InMemoryState, "save_runtime_state", fail_save):
                return end_call(call_id, actor, device_id, session_id=session_id)
        return end_call(call_id, actor, device_id, session_id=session_id)

    app.call_session_service.end = fail_first_replacement_end
    leave_conference = app.conference_service.leave
    conference_leave_failures = []

    def fail_first_conference_departure(actor, session_id, conference_id):
        record = app.state.conferences.get(conference_id)
        if (replacement_create_attempts and not conference_leave_failures and actor == "u_alice"
                and record is not None and record.title == "Replacement conference fixture"):
            assert app.conference_service.member_session_active(conference_id, actor, session_id)
            conference_leave_failures.append(conference_id)
            raise ServiceError(ErrorCode.UNKNOWN, "Could not leave the current call. Try again.")
        return leave_conference(actor, session_id, conference_id)

    app.conference_service.leave = fail_first_conference_departure
    decline_invitation = app.conference_service.invitations.decline
    invitation_decline_failures = []

    def fail_first_invitation_decline(actor, session_id, invitation_id, reason):
        invitation = app.state.conference_invitations.get(invitation_id)
        record = app.state.conferences.get(invitation.conference_id) if invitation else None
        if (replacement_create_attempts and not invitation_decline_failures and actor == "u_alice"
                and record is not None and record.title == "Invitation switch ringing fixture"):
            invitation_decline_failures.append(invitation_id)
            raise ServiceError(ErrorCode.UNKNOWN, "Could not decline the current call. Try again.")
        return decline_invitation(actor, session_id, invitation_id, reason)

    app.conference_service.invitations.decline = fail_first_invitation_decline
    call_heartbeats = []
    heartbeat = app.call_session_service.heartbeat

    def observe_call_heartbeat(call_id, actor, device, *, session_id):
        result = heartbeat(call_id, actor, device, session_id=session_id)
        call_heartbeats.append((call_id, actor, session_id))
        return result

    app.call_session_service.heartbeat = observe_call_heartbeat
    list_stories = app.stories_service.list
    story_photo = app.stories_service.photo
    story_grid_failures = {"list": 0, "photo": 0}

    def fail_profile_list_once(viewer, owner, section, before):
        result = list_stories(viewer, owner, section, before)
        if (viewer == owner == "u_alice" and section == "profile"
                and any(item["caption"] == "Story posted from desktop" for item in result["stories"])
                and not story_grid_failures["list"]):
            story_grid_failures["list"] += 1
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Fixture list interruption.")
        return result

    def fail_profile_photo_once(viewer, story_id, mark_viewed):
        result = story_photo(viewer, story_id, mark_viewed)
        story = app.state.stories.get(story_id)
        if (viewer == "u_alice" and not mark_viewed and story
                and story.caption == "Story posted from desktop"
                and not story_grid_failures["photo"]):
            story_grid_failures["photo"] += 1
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Fixture thumbnail interruption.")
        return result

    app.stories_service.list = fail_profile_list_once
    app.stories_service.photo = fail_profile_photo_once
    app.contacts_service.add(owner_user_id="u_alice", target_user_id="u_bob")
    similar_contact = app.auth_service.register(
        username="aaa_contacts_ui_alternative", password="fixture-alternative-password",
        display_name="Similar Contact Fixture", device_id="contacts-alternative-fixture")
    similar_contact_id = similar_contact["user_id"]
    app.auth_service.update_profile_username(similar_contact_id, "contacts_ui_friend_extra")
    friend = app.auth_service.register(username="contacts_ui_friend", password="fixture-contact-password",
                                       display_name="Contact Service Fixture", device_id="contacts-ui-fixture")
    friend_id = friend["user_id"]
    searched = app.auth_service.register(username="desktop_search_friend", password="fixture-search-password",
                                         display_name="Search Service Fixture", device_id="search-ui-fixture")
    history_peer = app.auth_service.register(username="desktop_history_peer", password="fixture-history-password",
                                              display_name="History Service Fixture", device_id="history-ui-fixture")
    for index in range(65):
        app.chat_service.send_message(
            conversation_id="conv_alice_bob", sender_user_id="u_alice",
            text=f"Link {index}: https://example.test/media/{index}",
        )
    app.state.conversations["conv_slow"] = ConversationRecord(
        conversation_id="conv_slow", title="Delayed peer",
        participant_user_ids=["u_alice", "u_bob"],
        messages=[{"message_id": "slow_link", "sender_user_id": "u_bob",
                   "text": "https://example.test/old-peer", "created_at_ms": 1}],
    )
    app.state.conversations["conv_intro_empty"] = ConversationRecord(
        conversation_id="conv_intro_empty", title="Business start page fixture",
        participant_user_ids=["u_alice", "u_bob"],
    )
    app.state.conversations["conv_conference_workflow"] = ConversationRecord(
        conversation_id="conv_conference_workflow", title="Conference fixture",
        participant_user_ids=["u_alice", "u_bob"], messages=[],
    )
    app.state.conversations["conv_media_workflow"] = ConversationRecord(
        conversation_id="conv_media_workflow", title="Normalized media fixture",
        participant_user_ids=["u_alice", "u_bob"],
    )
    offsets: list[int] = []
    classification_queries: list[tuple[str, int, int]] = []
    profile_media_queries: list[tuple[str, str, int, int]] = []
    contact_calls: list[str] = []
    shared_media = app.chat_service.shared_media_page
    list_contacts = app.contacts_service.list

    def delayed_media(**kwargs):
        if kwargs["conversation_id"] == "conv_slow":
            time.sleep(0.4)
        if kwargs["conversation_id"] == "conv_alice_bob":
            if kwargs["kind"] == "media" and kwargs["limit"] == 100:
                classification_queries.append((kwargs["user_id"], kwargs["offset"], kwargs["limit"]))
            elif kwargs["kind"] == "links":
                offsets.append(kwargs["offset"])
            else:
                profile_media_queries.append((kwargs["conversation_id"], kwargs["kind"], kwargs["offset"], kwargs["limit"]))
        if kwargs["conversation_id"] == "conv_media_workflow":
            profile_media_queries.append((kwargs["conversation_id"], kwargs["kind"], kwargs["offset"], kwargs["limit"]))
        return shared_media(**kwargs)

    register_account = app.auth_service.register
    deletion_owners: list[str] = []

    def register_fixture_account(*args: object, **kwargs: object) -> dict[str, object]:
        result = register_account(*args, **kwargs)
        if kwargs.get("username") == "desktop_delete_fixture":
            owner = result["user_id"]
            assert isinstance(owner, str) and owner not in ("u_alice", "u_bob")
            deletion_owners.append(owner)
        return result

    app.auth_service.register = register_fixture_account

    contact_context = threading.local()
    status_attempts: list[dict[str, object]] = []
    update_status = app.emoji_status.update
    save_status_state = app.state.save_runtime_state

    def fail_custom_status_once(
        viewer: str, text: str, duration_seconds: int, revision: int, now_ms: int,
    ) -> dict:
        selected = (viewer == "u_alice" and text == "\U0001f319"
                    and duration_seconds == 7200 and revision == 0)
        if not selected:
            return update_status(viewer, text, duration_seconds, revision, now_ms)
        attempt = {"duration_seconds": duration_seconds, "revision": revision,
                   "before": app.emoji_status.get(viewer, now_ms)}
        status_attempts.append(attempt)
        owner_thread = threading.get_ident()

        def fail_owned_save() -> None:
            if threading.get_ident() == owner_thread:
                raise OSError("Custom status duration storage interruption")
            save_status_state()

        try:
            if len(status_attempts) == 1:
                with patch.object(app.state, "save_runtime_state", side_effect=fail_owned_save):
                    result = update_status(viewer, text, duration_seconds, revision, now_ms)
            else:
                result = update_status(viewer, text, duration_seconds, revision, now_ms)
            attempt["result"] = result
            return result
        except ServiceError as error:
            attempt["error"] = str(error)
            raise
        finally:
            attempt["after"] = app.emoji_status.get(viewer, now_ms)

    app.emoji_status.update = fail_custom_status_once
    contact_frames: list[tuple[str, str, str, tuple[str, ...]]] = []
    contact_observation = threading.Condition()
    active_contact_frames = 0
    profile_frames: list[dict[str, object]] = []
    unscoped_contact_reads: list[str] = []
    photo_upload_receipts: list[tuple[str, str, bool]] = []
    file_upload_receipts: list[tuple[str, str, bool]] = []
    proxy_mode_frames: list[tuple[str, str, str]] = []
    dispatch = app.dispatch

    def dispatch_with_contact_observation(message: dict[str, object], **kwargs: object) -> dict[str, object]:
        previous = getattr(contact_context, "reads", None)
        reads: list[str] = []
        contact_context.reads = reads
        try:
            response = dispatch(message, **kwargs)
        finally:
            contact_context.reads = previous
        if message.get("type") == "peer_profile_details_request":
            payload = response.get("payload", {})
            profile_frames.append({
                "conversation_id": message.get("payload", {}).get("conversation_id", ""),
                "response_type": response.get("type", ""),
                "personal_channel": payload.get("personal_channel"),
                "avatar_attachment_id": payload.get("avatar_attachment_id", ""),
            })
        if (message.get("type") == "account_settings_update_request"
                and message.get("actor_user_id") == "u_alice"
                and message.get("payload", {}).get("proxy_host") == "127.0.0.1"
                and message.get("payload", {}).get("proxy_port") == owned_proxy_port):
            proxy_mode_frames.append((
                str(message["payload"].get("proxy_mode", "")),
                str(response.get("type", "")),
                str(response.get("payload", {}).get("proxy_mode", "")),
            ))
        contact_frames.append((
            str(message.get("actor_user_id", "")),
            str(response.get("type", "")),
            str(response.get("actor_user_id", "")),
            tuple(reads),
        ))
        payload = response.get("payload", {})
        if (message.get("type") == "quick_reply_photo_upload_complete_request"
                and response.get("type") == "quick_reply_response"
                and (payload.get("messages") or [{}])[-1].get("photo", {}).get("filename")
                == "quick-reply-photo-source.png"):
            photo_upload_receipts.append((
                payload["upload_request_id"], payload["uploaded_photo_id"], payload["replayed"],
            ))
            if len(photo_upload_receipts) == 1:
                # Actual service commit remains intact; corrupt only its outward acknowledgement.
                response = {**response, "payload": {**payload, "upload_request_id": "wrong-photo-operation"}}
        if (message.get("type") == "quick_reply_file_upload_complete_request"
                and response.get("type") == "quick_reply_response"
                and (payload.get("messages") or [{}])[-1].get("file", {}).get("filename")
                == "quick-reply-file-renamed.bin"):
            file_upload_receipts.append((
                payload["upload_request_id"], payload["uploaded_file_id"], payload["replayed"],
            ))
            if len(file_upload_receipts) == 1:
                response = {**response, "payload": {**payload, "upload_request_id": "wrong-file-operation"}}
        return response

    def observe_contact_frame(message: dict[str, object], **kwargs: object) -> dict[str, object]:
        nonlocal active_contact_frames
        with contact_observation:
            active_contact_frames += 1
        try:
            return dispatch_with_contact_observation(message, **kwargs)
        finally:
            with contact_observation:
                active_contact_frames -= 1
                contact_observation.notify_all()

    app.dispatch = observe_contact_frame
    personal_clear_faults = personal_channel_faults(app, ("after",))

    def delayed_contacts(owner_user_id):
        with contact_observation:
            contact_calls.append(owner_user_id)
            reads = getattr(contact_context, "reads", None)
            if reads is None:
                unscoped_contact_reads.append(owner_user_id)
            else:
                reads.append(owner_user_id)
        time.sleep(0.3)
        return list_contacts(owner_user_id)

    def contact_snapshot() -> tuple[tuple, tuple, tuple]:
        # Finish observed dispatches before comparing started reads with completed frames.
        with contact_observation:
            assert contact_observation.wait_for(lambda: active_contact_frames == 0, timeout=5), (
                "Desktop contact observation did not finish its in-flight dispatches"
            )
            return tuple(contact_calls), tuple(contact_frames), tuple(unscoped_contact_reads)

    app.chat_service.shared_media_page = delayed_media
    app.contacts_service.list = delayed_contacts
    server = ThreadedControlPlaneServer(("127.0.0.1", 0), app)
    dropped_call_replies = drop_first_call_reply(server)
    # Install before TCP handlers are created. The optional flag requires support;
    # the actual owned replacement flow determines when its faults are active.
    dropped_end_replies = drop_first_call_reply(
        server, state="ended", enabled=lambda: bool(replacement_create_attempts)
    )
    deferred_join_replies = defer_first_conference_reply(server, title="Replacement conference fixture")
    dropped_conference_departures = drop_first_conference_departure_reply(
        server, actor_user_id="u_alice", title="Replacement conference fixture"
    )
    dropped_invitation_declines = drop_first_conference_decline_reply(
        server, actor_user_id="u_alice", invitation_ids=invitation_decline_failures
    )
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    relay_thread = threading.Thread(target=relay.serve_forever, daemon=True)
    thread.start()
    relay_thread.start()
    proxy_context = ExitStack()
    try:
        owned_proxy = proxy_context.enter_context(owned_proxy_relay(
            server.server_address, "socks-auth-fragment", True))
        owned_proxy_port = owned_proxy.server_address[1]
        audio_buffer = io.BytesIO()
        with wave.open(audio_buffer, "wb") as audio:
            audio.setparams((1, 2, 8000, 0, "NONE", "not compressed"))
            audio.writeframes(bytes(16000))
        audio_bytes = audio_buffer.getvalue()
        with Peer(server.server_address) as publisher:
            publisher.login("bob")
            for filename, mime_type, contents, document in (
                ("fixture-recording.wav", "audio/wav", audio_bytes, {"kind": "voice", "duration_ms": 1000}),
                ("voice-message.music.wav", "audio/wav", audio_bytes, {"kind": "music", "duration_ms": 1000}),
                ("round-recording.mp4", "video/mp4", (REPO / "scripts/fixtures/round-video.mp4").read_bytes(),
                 {"kind": "video_note", "width": 64, "height": 64, "duration_ms": 1000}),
            ):
                upload_document(publisher, conversation_id="conv_media_workflow", filename=filename,
                    mime_type=mime_type, contents=contents, document=document)
            upload_document(publisher, conversation_id="conv_media_workflow", filename="profile-animation.gif",
                mime_type="image/gif", document={"kind": "animation"}, contents=b64decode(
                    "R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7"))
            source = upload_sticker(publisher)
            published = publisher.request(MessageType.STICKER_SET_PUBLISH_REQUEST, {
                "actor": publisher.actor, "title": "Desktop sticker library", "short_name": "desktop_sticker_library",
                "attachment_ids": [source["attachment_id"]],
            })
            assert published["type"] == "sticker_set_publish_response", published["payload"]
            animated_sources = []
            for filename, mime_type, sticker_format in (
                ("moving_square.tgs", "application/x-tgsticker", "tgs"),
                ("transparent.webm", "video/webm", "webm"),
            ):
                document = {**DOCUMENT, "duration_ms": 1000,
                            "sticker": {**DOCUMENT["sticker"], "format": sticker_format}}
                source = upload_sticker(publisher, filename=filename, mime_type=mime_type,
                    contents=(REPO / "client/src/animation/tests/fixtures" / filename).read_bytes(),
                    document=document)
                animated_sources.append(source["attachment_id"])
            published = publisher.request(MessageType.STICKER_SET_PUBLISH_REQUEST, {
                "actor": publisher.actor, "title": "Desktop animated stickers",
                "short_name": "desktop_animated_stickers", "attachment_ids": animated_sources,
            })
            assert published["type"] == "sticker_set_publish_response", published["payload"]
        screen_root = REPO / "artifacts"
        screen_root.mkdir(exist_ok=True)
        with (
            tempfile.TemporaryDirectory(prefix="telegram-ui-workflows-") as tmp,
            tempfile.TemporaryDirectory(prefix="offscreen-desktop-", dir=screen_root) as screen_tmp,
        ):
            preferences = Path(tmp) / "Telegram-like"
            preferences.mkdir()
            (preferences / "app_desktop_workflow_test.ini").write_text(
                "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n",
                encoding="utf-8",
            )
            story_fixture = REPO / "scripts" / "fixtures" / "story-blue.mp4"
            (Path(tmp) / "story-publish.mp4").write_bytes(story_fixture.read_bytes())
            (Path(tmp) / "workflow-song.wav").write_bytes(audio_bytes)
            env = os.environ.copy()
            env.setdefault("TELEGRAM_BUSINESS_HOURS_DIAGNOSTICS", "1")
            env["TELEGRAM_WORKFLOW_CONFERENCE_PEER"] = summary_guest
            env.setdefault("QT_QPA_PLATFORM", "offscreen")
            if env["QT_QPA_PLATFORM"] == "offscreen":
                screen_config = Path(screen_tmp) / "screens.json"
                screen_config.write_text(json.dumps({"screens": [{
                    "name": "Desktop acceptance", "width": 1920, "height": 1080,
                    "logicalDpi": 96, "logicalBaseDpi": 96, "dpr": 1,
                }]}), encoding="utf-8")
                # A relative path avoids the Windows drive colon in QPA parameters.
                env["QT_QPA_PLATFORM"] = (
                    "offscreen:configfile=" + screen_config.relative_to(REPO).as_posix()
                )
            if env["QT_QPA_PLATFORM"].split(":", 1)[0] == "offscreen":
                env["QT_SCALE_FACTOR"] = "1"
                env.pop("QT_SCREEN_SCALE_FACTORS", None)
            qt_bin = args.qt_bin or Path("C:/Qt/6.11.0/msvc2022_64/bin")
            if qt_bin.is_dir():
                env["PATH"] = str(qt_bin) + os.pathsep + env.get("PATH", "")
                env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
                if args.qt_bin:
                    env["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
                    env["QML_IMPORT_PATH"] = str(qt_bin.parent / "qml")
            env["TELEGRAM_WORKFLOW_PROXY_PORT"] = str(owned_proxy_port)
            env["TELEGRAM_WORKFLOW_FACTOR"] = generate_totp_code(fixture_secret)
            env["TELEGRAM_WORKFLOW_FACTOR_SECRET"] = fixture_secret
            env["TELEGRAM_WORKFLOW_WRONG_FACTOR"] = next(
                code for code in ("000000", "111111", "222222", "333333")
                if not verify_totp(fixture_secret, code)
            )
            command = [str(binary.resolve()), "--ui-workflow-smoke",
                       "--host", "127.0.0.1", "--port", str(server.server_address[1]),
                       "--user", "alice", "--password", "alice_pw",
                       "--device", "ui_workflow_smoke", "--cache-file", "",
                       "--smoke-save-dir", tmp]
            try:
                result = subprocess.run(command, cwd=REPO, env=env, text=True,
                                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=args.app_timeout)
            except subprocess.TimeoutExpired as expired:
                if expired.output:
                    output = expired.output.decode("utf-8", errors="replace") if isinstance(expired.output, bytes) else expired.output
                    print(output, end="")
                raise
            print(result.stdout, end="")
            qt_match = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", result.stdout)
            qt_versions = {"compiled": qt_match.group(1), "runtime": qt_match.group(2)} if qt_match else None
            qt_verified = not args.expected_qt_version or bool(qt_match and qt_match.group(1) == qt_match.group(2) == args.expected_qt_version)
            if args.evidence_dir:
                args.evidence_dir.mkdir(parents=True, exist_ok=True)
                (args.evidence_dir / "peer-profile-responses.json").write_text(
                    json.dumps(profile_frames, indent=2) + "\n", encoding="utf-8"
                )
                (args.evidence_dir / "emoji-status-custom-attempts.json").write_text(
                    json.dumps(status_attempts, indent=2) + "\n", encoding="utf-8"
                )
                (args.evidence_dir / "proxy-mode-frames.json").write_text(
                    json.dumps(proxy_mode_frames, indent=2) + "\n", encoding="utf-8"
                )
                (args.evidence_dir / "personal-channel-faults.json").write_text(
                    json.dumps(personal_clear_faults, indent=2) + "\n", encoding="utf-8"
                )
                recovered = Path(tmp) / "personal-channel-remove-recovered.png"
                if recovered.is_file():
                    shutil.copy2(recovered, args.evidence_dir / recovered.name)
                for pattern in ("quick-reply-sticker-set-*", "quick-reply-sticker-context-set-*",
                                "emoji-status-custom-*"):
                    for source in Path(tmp).glob(pattern):
                        if source.is_file() and source.suffix in (".png", ".json"):
                            shutil.copy2(source, args.evidence_dir / source.name)
                for name in ("group-count-runtime.png", "channel-singular-runtime.png",
                             "proxy-disabled-saved-runtime.png", "proxy-system-saved-runtime.png",
                             "proxy-custom-saved-runtime.png",
                             "profile-avatar-cache-invalidated.png", "profile-avatar-cache-revalidated.png",
                             "real-invitation-switch-retry.png", "real-conference-switch-retry.png", "real-call-replacement-retry.png", "real-received-call-link.png", "real-incoming-conference.png", "profile-photo-history.png", "profile-photo-delete.png",
                             "profile-recent-direct.png",
                             "personal-channel-picker.png", "profile-personal-channel.png", "peer-personal-channel.png", "profile-stories.png", "real-gif-library.png", "real-sticker-library.png", "real-sticker-timeline.png", "real-animated-sticker-timeline.png", "real-normalized-media.png", "real-profile-music.png", "real-profile-voice.png", "real-profile-gifs.png",
                             "quick-reply-sticker-selector.png", "quick-reply-sticker-0.png", "quick-reply-sticker-2.png", "quick-reply-sticker-3.png", "quick-reply-sticker-timeline.png", "quick-reply-sticker-workflow.json", "quick-reply-sticker-capacity.json",
                             "automatic-sticker-rule.png", "automatic-sticker-timeline-0.png", "automatic-sticker-timeline-1.png", "automatic-sticker-timeline-2.png", "automatic-sticker-workflow.json",
                             "quick-reply-gif-selector.png", "quick-reply-gif-caption.png", "quick-reply-gif-timeline.png", "automatic-gif-timeline.png",
                             "quick-reply-gif-context-menu.png", "quick-reply-gif-context-saved-page.png",
                             "quick-reply-legacy-gif-context-menu.png", "quick-reply-legacy-gif-context-saved-page.png",
                         "owned-groups-runtime.png", "owned-channels-runtime.png",
                         "configured-animation-failed.png", "peer-personal-channel-failed.png"):
                    source = Path(tmp) / name
                    if source.is_file():
                        shutil.copy2(source, args.evidence_dir / name)
            if not qt_verified:
                print(f"[FAIL] expected compiled/loaded Qt {args.expected_qt_version}, observed {qt_versions}")
            if (result.returncode or not qt_verified or "desktop ui workflow smoke ok" not in result.stdout
                    or "real authenticator challenge and retry" not in result.stdout
                    or "authenticator settings updated the service" not in result.stdout):
                print(f"[FAIL] UI workflow process exited {result.returncode}")
                return 1
            assert len(personal_clear_faults) == 1
            clear_fault = personal_clear_faults[0]
            assert clear_fault["mode"] == "after" and clear_fault["actor"] == "u_alice"
            assert clear_fault["clear_requests"] == 1, "Desktop resubmitted the uncertain clear"
            assert clear_fault["after_revision"] == clear_fault["before_revision"] + 1
            assert "personal channel clear recovered after missing acknowledgement" in result.stdout
            assert (Path(tmp) / "personal-channel-remove-recovered.png").is_file()
            template_sticker_proof = json.loads((Path(tmp) / "quick-reply-sticker-workflow.json").read_text(encoding="utf-8"))
            template_sticker_capacity = json.loads((Path(tmp) / "quick-reply-sticker-capacity.json").read_text(encoding="utf-8"))
            automatic_sticker_proof = json.loads((Path(tmp) / "automatic-sticker-workflow.json").read_text(encoding="utf-8"))
            assert [automatic_sticker_proof[key] for key in ("before_revision", "enabled_revision", "disabled_revision")] == [2, 3, 4]
            assert "desktop configured, delivered and animated real automatic sticker templates" in result.stdout
            assert "desktop selected template WebP TGS and WebM from active nested set dialogs and rejected closed-owner choices" in result.stdout
            assert "desktop opened current template sticker sets from context, chose three canonical formats without extra selectors and rejected stale owners" in result.stdout
            for entry in ("sticker-set", "sticker-context-set"):
                for index, mime in enumerate(("image/webp", "application/x-tgsticker", "video/webm")):
                    prefix = f"quick-reply-{entry}-{index}"
                    proof = json.loads((Path(tmp) / f"{prefix}-probe.json").read_text(encoding="utf-8"))
                    assert proof["actor"] == "u_alice" and proof["mime_type"] == mime
                    assert proof["host_active_child"] and proof["append_observed"] and proof["draft_kept"]
                    assert proof["after_count"] == proof["before_count"] + 1
                    assert proof["restored_count"] == proof["before_count"]
                    assert proof["after_revision"] == proof["before_revision"] + 1
                    assert proof["restored_revision"] == proof["before_revision"] + 2
                    source = app.state.sticker_catalog.assets[proof["id"]]
                    assert source.mime_type == mime and source.size_bytes == proof["size"]
                    assert source.sha256 == proof["sha256"]
                    assert source.document_media["sticker"]["set_id"] == proof["set_id"]
                    if entry == "sticker-context-set":
                        assert proof["selector_count_before"] == proof["selector_count_after"]
                        assert (Path(tmp) / f"{prefix}-menu.png").is_file()
                    for suffix in ("-window.png", "-selected-page.png", "-probe.json"):
                        assert (Path(tmp) / f"{prefix}{suffix}").is_file()
                closed_owner = json.loads(
                    (Path(tmp) / f"quick-reply-{entry}-owner-close.json").read_text(encoding="utf-8"),
                )
                assert closed_owner["child_closed"]
                assert closed_owner["before_revision"] == closed_owner["after_revision"]
                assert closed_owner["before_count"] == closed_owner["after_count"]
            install = json.loads(
                (Path(tmp) / "quick-reply-sticker-context-set-install.json").read_text(encoding="utf-8"),
            )
            assert install["initial_installed"] is False and install["restored_installed"] is False
            assert install["set_id"] not in app.state.sticker_libraries["u_alice"].installed_set_ids
            assert install["before_revision"] == install["after_revision"]
            assert install["before_count"] == install["after_count"] and install["draft_kept"]
            for state in ("installed", "uninstalled"):
                assert (Path(tmp) / f"quick-reply-sticker-context-set-{state}-menu.png").is_file()
            assert "desktop toggled template WebP TGS and WebM Favorites from fresh menus and decoded their actual Favorites cells" in result.stdout
            for index, mime in enumerate(("image/webp", "application/x-tgsticker", "video/webm")):
                prefix = f"quick-reply-sticker-favorite-{index}"
                proof = json.loads((Path(tmp) / f"{prefix}.json").read_text(encoding="utf-8"))
                assert proof["id"] == proof["library_id"] and proof["actor"] == "u_alice"
                assert proof["mime_type"] == mime and proof["initial_favorite"] == proof["restored_favorite"]
                assert (proof["id"] in app.state.sticker_libraries["u_alice"].favorite_ids) == proof["initial_favorite"]
                assert proof["after_revision"] == proof["before_revision"] + 2
                source = app.state.sticker_catalog.assets[proof["id"]]
                assert source.mime_type == mime and source.size_bytes == proof["size"]
                assert source.sha256 == proof["sha256"]
                for filename in (f"{prefix}.json", f"{prefix}-add-menu.png",
                                 f"{prefix}-remove-menu.png", f"{prefix}-library.png"):
                    assert (Path(tmp) / filename).is_file(), f"Missing actual Favorites evidence: {filename}"
                    if args.evidence_dir:
                        shutil.copy2(Path(tmp) / filename, args.evidence_dir / filename)
            assert "desktop configured, delivered and animated a real automatic GIF template" in result.stdout
            assert "desktop selected, captioned, reopened, animated and sent a real GIF template" in result.stdout
            assert "desktop configured and delivered a real automatic photo template" in result.stdout
            assert "desktop saved, reopened, copied and sent a real photo template" in result.stdout
            assert "desktop configured and delivered an original automatic file template" in result.stdout
            assert "desktop saved, renamed, reopened, edited, downloaded and sent an original file template" in result.stdout
            assert result.stdout.count("desktop picked, cancelled, renamed and saved immutable file bytes through actual private Save As") == 2
            assert "desktop rejected a mismatched file ACK and retried its immutable original intent" in result.stdout
            assert len(file_upload_receipts) == 2
            file_key, file_id, file_replayed = file_upload_receipts[0]
            assert file_replayed is False and file_upload_receipts[1] == (file_key, file_id, True)
            assert app.state.account_features["u_alice"]["quick_reply_upload_receipts"][file_key]["file_id"] == file_id
            for prefix in ("quick-reply-file", "automatic-file"):
                for suffix in ("preview", "template", "saved", "timeline"):
                    filename = f"{prefix}-{suffix}.png"
                    assert (Path(tmp) / filename).is_file(), f"Missing actual file template capture: {filename}"
                    if args.evidence_dir:
                        shutil.copy2(Path(tmp) / filename, args.evidence_dir / filename)
                saved = Path(tmp) / f"{prefix}-saved.bin"
                assert saved.is_file() and saved.read_bytes() == bytes((i * 37 + 11) % 256 for i in range(192 * 1024 + 19))
                if args.evidence_dir:
                    shutil.copy2(saved, args.evidence_dir / saved.name)
            retry = Path(tmp) / "quick-reply-file-retry.png"
            assert retry.is_file()
            if args.evidence_dir:
                shutil.copy2(retry, args.evidence_dir / retry.name)
            # Original manual/Away photo flows plus one temporary navigation photo.
            assert result.stdout.count("desktop picked, cancelled, edited and saved immutable private photo template bytes") == 3
            assert "desktop opened original private photo viewer, navigated, rotated, copied, saved and retired stale sources" in result.stdout
            for filename in ("quick-reply-photo-viewer.png", "quick-reply-photo-viewer-next.png",
                             "quick-reply-photo-viewer-rotated.png",
                             "quick-reply-photo-viewer-saved.png"):
                capture = Path(tmp) / filename
                assert capture.is_file(), f"Missing actual private photo viewer evidence: {filename}"
                if args.evidence_dir:
                    shutil.copy2(capture, args.evidence_dir / filename)
            downloads = json.loads((Path(tmp) / "local-download-index.json").read_text(encoding="utf-8"))["files"]
            assert "desktop cancelled and saved original template WebP TGS and WebM with unchanged library and rejected closed-owner save" in result.stdout
            for index, (filename, mime, original) in enumerate((
                ("original.webp", "image/webp", WEBP),
                ("moving_square.tgs", "application/x-tgsticker",
                 (REPO / "client/src/animation/tests/fixtures/moving_square.tgs").read_bytes()),
                ("transparent.webm", "video/webm",
                 (REPO / "client/src/animation/tests/fixtures/transparent.webm").read_bytes()),
            )):
                prefix = f"quick-reply-sticker-original-{index}"
                extension = Path(filename).suffix
                proof = json.loads((Path(tmp) / f"{prefix}-context-save.json").read_text(encoding="utf-8"))
                assert [row for row in downloads if row["attachment"] == proof["attachment"]] == [proof]
                assert proof["origin"] == "private-template" and proof["peer"] == "u_alice"
                assert proof["account"] and proof["message_id"] == "" and proof["mime_type"] == mime
                assert int(proof["size"]) == len(original)
                saved_name = f"{prefix}-context-saved{extension}"
                assert Path(proof["path"]).name == saved_name
                assert (Path(tmp) / saved_name).read_bytes() == original
                assert not (Path(tmp) / f"{prefix}-context-cancel{extension}").exists()
                for name in (saved_name, f"{prefix}-context-save.json", f"{prefix}-context-menu.png",
                             f"{prefix}-context-saved-page.png"):
                    assert (Path(tmp) / name).is_file(), f"Missing actual sticker original-save evidence: {name}"
                    if args.evidence_dir:
                        shutil.copy2(Path(tmp) / name, args.evidence_dir / name)
            assert not (Path(tmp) / "quick-reply-sticker-stale.webp").exists()
            assert "desktop cancelled and saved original private GIFV and image GIF from context menus without a viewer" in result.stdout
            assert "desktop added private GIFV and image GIF to the library without toggling or changing the template" in result.stdout
            gif_context_proofs = {}
            gif_context_bodies = {}
            theme_map = json.loads(
                (REPO / "client/src/app_desktop/assets/native/themes/theme-map.json").read_text(encoding="utf-8"),
            )
            theme_id = "tinted" if args.theme == "dark" else "classic"
            gif_background = next(theme for theme in theme_map["themes"]
                                  if theme["id"] == theme_id)["resolved_colors"]["emojiPanBg"].lower()
            for prefix, extension, mime in (("quick-reply-gif", "mp4", "video/mp4"),
                                             ("quick-reply-legacy-gif", "gif", "image/gif")):
                proof = json.loads((Path(tmp) / f"{prefix}-context-save.json").read_text(encoding="utf-8"))
                matches = [entry for entry in downloads if entry["attachment"] == proof["attachment"]]
                assert matches == [proof], "GIF context proof differs from the actual persisted download row"
                assert proof["origin"] == "private-template" and proof["peer"] == "u_alice"
                assert proof["account"] and proof["message_id"] == "" and proof["mime_type"] == mime
                assert proof["attachment"].startswith("quick_reply_media_")
                assert Path(proof["path"]).name == f"{prefix}-context-saved.{extension}"
                saved_body = Path(tmp) / f"{prefix}-context-saved.{extension}"
                assert saved_body.is_file() and saved_body.stat().st_size == int(proof["size"]) > 0
                gif_context_bodies[prefix] = saved_body.read_bytes()
                add_proof = json.loads((Path(tmp) / f"{prefix}-add.json").read_text(encoding="utf-8"))
                assert add_proof["source"] == proof["attachment"]
                assert add_proof["saved"].startswith("saved_gif_") and add_proof["saved"] != add_proof["source"]
                assert add_proof["library_id"] == add_proof["saved"]
                assert add_proof["library_frames"] >= (1 if mime == "image/gif" else 2)
                assert add_proof["library_background"] == gif_background
                assert add_proof["mime_type"] == mime and add_proof["size"] == len(gif_context_bodies[prefix])
                assert add_proof["sha256"] == hashlib.sha256(gif_context_bodies[prefix]).hexdigest()
                for filename in (f"{prefix}-add.json", f"{prefix}-add-menu.png", f"{prefix}-library.png"):
                    assert (Path(tmp) / filename).is_file()
                    if args.evidence_dir:
                        shutil.copy2(Path(tmp) / filename, args.evidence_dir / filename)
                assert not (Path(tmp) / f"{prefix}-context-cancel.{extension}").exists()
                gif_context_proofs[prefix] = proof
                for filename in (f"{prefix}-context-save.json", saved_body.name,
                                 f"{prefix}-context-menu.png", f"{prefix}-context-saved-page.png"):
                    evidence = Path(tmp) / filename
                    assert evidence.is_file(), f"Missing actual GIF context-save evidence: {filename}"
                    if args.evidence_dir:
                        shutil.copy2(evidence, args.evidence_dir / filename)
            photo_saves = [entry for entry in downloads
                           if Path(entry["path"]).name == "quick-reply-photo-viewer-saved.png"]
            assert len(photo_saves) == 1, "Missing or duplicate actual private photo download history"
            assert photo_saves[0]["origin"] == "private-template" and photo_saves[0]["peer"] == "u_alice"
            assert photo_saves[0]["account"] and photo_saves[0]["message_id"] == ""
            assert all(proof["account"] == photo_saves[0]["account"] for proof in gif_context_proofs.values())
            assert "desktop cancelled and saved original private photo from its context menu without a viewer" in result.stdout
            context_proof = json.loads((Path(tmp) / "quick-reply-photo-context-save.json").read_text(encoding="utf-8"))
            assert context_proof["origin"] == "private-template" and context_proof["message_id"] == ""
            assert all(context_proof[key] == photo_saves[0][key] for key in ("account", "peer", "attachment"))
            assert Path(context_proof["path"]).name == "quick-reply-photo-context-saved.png"
            assert (Path(tmp) / "quick-reply-photo-context-saved.png").read_bytes() == (
                Path(tmp) / "quick-reply-photo-viewer-saved.png"
            ).read_bytes()
            assert not (Path(tmp) / "quick-reply-photo-context-cancel.png").exists()
            for filename in ("quick-reply-photo-context-save.json", "quick-reply-photo-context-saved.png",
                             "quick-reply-photo-context-menu.png", "quick-reply-photo-context-saved-page.png"):
                evidence = Path(tmp) / filename
                assert evidence.is_file(), f"Missing actual photo context-save evidence: {filename}"
                if args.evidence_dir:
                    shutil.copy2(evidence, args.evidence_dir / filename)
            assert result.stdout.count("actual photo timeline kept independent image bytes without generic file controls") == 2
            assert "desktop rejected a mismatched photo ACK and retried its frozen intent" in result.stdout
            assert "desktop edited a photo at the twenty-message limit and retained its original media" in result.stdout
            assert len(photo_upload_receipts) == 2
            original_photo_key, original_photo_id, first_replay = photo_upload_receipts[0]
            assert first_replay is False
            assert photo_upload_receipts[1] == (original_photo_key, original_photo_id, True)
            assert app.state.account_features["u_alice"]["quick_reply_upload_receipts"][original_photo_key]["photo_id"] == original_photo_id
            assert "shared GIF playback kept a paused poster" in result.stdout
            assert result.stdout.count("actual GIF timeline kept animation/caption without generic file controls") == 2
            for filename in ("quick-reply-gif-selector.png", "quick-reply-gif-caption.png",
                             "quick-reply-gif-timeline.png", "automatic-gif-timeline.png"):
                assert (Path(tmp) / filename).is_file(), f"Missing actual GIF template capture: {filename}"
            for prefix in ("quick-reply-photo", "automatic-photo"):
                for suffix in ("preview", "template", "timeline"):
                    filename = f"{prefix}-{suffix}.png"
                    assert (Path(tmp) / filename).is_file(), f"Missing actual photo template capture: {filename}"
                    if args.evidence_dir:
                        shutil.copy2(Path(tmp) / filename, args.evidence_dir / filename)
            retry_capture = Path(tmp) / "quick-reply-photo-retry.png"
            assert retry_capture.is_file(), "Missing actual uncertain photo-save capture"
            if args.evidence_dir:
                shutil.copy2(retry_capture, args.evidence_dir / retry_capture.name)
            capacity_capture = Path(tmp) / "quick-reply-photo-capacity.png"
            assert capacity_capture.is_file(), "Missing actual full-template photo caption capture"
            if args.evidence_dir:
                shutil.copy2(capacity_capture, args.evidence_dir / capacity_capture.name)
            for filename in ("automatic-sticker-rule.png", "automatic-sticker-timeline-0.png",
                             "automatic-sticker-timeline-1.png", "automatic-sticker-timeline-2.png"):
                assert (Path(tmp) / filename).is_file(), f"Missing actual automatic template capture: {filename}"
            assert template_sticker_capacity["service_rows"] == template_sticker_capacity["loaded_rows"] == 20
            for filename in ("quick-reply-sticker-selector.png", "quick-reply-sticker-0.png",
                             "quick-reply-sticker-2.png", "quick-reply-sticker-3.png", "quick-reply-sticker-timeline.png"):
                assert (Path(tmp) / filename).is_file(), f"Missing real template capture: {filename}"
            assert "desktop saved/reopened/played/copied/deleted real sticker templates and sent an ordered mixed batch" in result.stdout
            assert (
                "actual drawer creator menus and service-owned group/channel lists, "
                "navigation, Close, empty and stale permission guards"
            ) in result.stdout
            assert "desktop shared a contact, opened its actual chat and then its header profile" in result.stdout
            assert "group invitation privacy updated without overwriting other preferences" in result.stdout
            assert "group access revocation removed the selected chat immediately" in result.stdout
            assert "desktop created, found and joined real channels with posting permissions" in result.stdout
            assert "desktop approved a channel invitation and joined a private channel by code" in result.stdout
            assert "desktop transferred channel ownership and revoked the former owner's edit action" in result.stdout
            assert "desktop cropped, saved and rendered real channel and account avatars" in result.stdout
            assert "My Profile browsed, restored and deleted real photo history with cancellation" in result.stdout
            assert "desktop selected, published, opened and removed the real personal channel with account guards" in result.stdout
            assert "desktop refreshed a peer's personal channel card and revoked its association" in result.stdout
            assert "desktop searched, animated, saved, synchronized and sent real service GIFs" in result.stdout
            assert "desktop searched, installed, favorited, synchronized and sent real service stickers" in result.stdout
            assert "desktop sent and animated real service TGS and WebM stickers in the chat timeline" in result.stdout
            assert "desktop rendered normalized voice music and round video and guarded stale voice capture" in result.stdout
            assert "desktop exported normalized voice music and round video with matching filters and attributes" in result.stdout
            assert "desktop uploaded an audio file as normalized music through the real send dialog" in result.stdout
            assert "desktop profile routed Music Voice and GIF entries to real service categories" in result.stdout
            assert "desktop saved and removed a legacy image GIF through the real selector" in result.stdout
            assert "My Profile rendered real Stories thumbnails, opened them and refreshed profile removal" in result.stdout
            assert "My Profile paged real Stories and automatically refreshed without losing loaded pages" in result.stdout
            assert "Contacts rejected a delayed account response and stale add action" in result.stdout
            assert "Calls rejected stale-account dialing and history deletion" in result.stdout
            assert len(call_history_deletes) == 2, call_history_deletes
            assert call_history_deletes[0] == ("u_alice", "", True, False), call_history_deletes
            assert call_history_deletes[1][0] == "u_bob" and call_history_deletes[1][1]
            assert call_history_deletes[1][2:] == (False, True), call_history_deletes
            assert story_grid_failures == {"list": 1, "photo": 1}
            for name in ("profile-photo-history.png", "profile-photo-delete.png",
                         "personal-channel-picker.png", "profile-personal-channel.png", "peer-personal-channel.png", "profile-stories.png", "real-gif-library.png", "real-sticker-library.png", "real-sticker-timeline.png", "real-animated-sticker-timeline.png", "real-normalized-media.png", "real-profile-music.png", "real-profile-voice.png", "real-profile-gifs.png",
                         "owned-groups-runtime.png", "owned-channels-runtime.png"):
                rendered = (Path(tmp) / name).read_bytes()
                assert rendered.startswith(b"\x89PNG\r\n\x1a\n"), name
                assert int.from_bytes(rendered[16:20], "big") > 0, name
                assert int.from_bytes(rendered[20:24], "big") > 0, name
            assert "desktop saved the real account bio and name from the profile editor" in result.stdout
            assert "desktop added a contact and sent a message in a new private chat" in result.stdout
            assert "desktop opened and sent to real Saved Messages" in result.stdout
            assert "desktop searched for a public account, opened its profile and started a real chat" in result.stdout
            assert "real incoming call opened, answered, notified caller and closed on remote hangup" in result.stdout
            assert "desktop dialed from the chat header, received remote answer and signaled hangup" in result.stdout
            assert "Calls displayed real records and confirmed account-only clearing" in result.stdout
            assert "Chat Folders saved a selected chat and synchronized changes from a second device" in result.stdout
            assert "Archive Settings changed how live messages move archived chats" in result.stdout
            assert "desktop scheduled, rescheduled and sent the same durable message now" in result.stdout
            assert "desktop saved account inactivity through Privacy and Security" in result.stdout
            assert "desktop composed, displayed and edited formatted text through the service" in result.stdout
            assert "desktop preserved formatting on replies, stash sends and forwarded messages" in result.stdout
            assert "desktop canceled, cleared, deleted and reopened real Saved Messages history" in result.stdout
            assert "desktop cleared history for one account, reopened the chat and cleared history for both" in result.stdout
            assert "desktop canceled then deleted a channel and removed subscriber access" in result.stdout
            assert "desktop saved and reopened a private contact note" in result.stdout
            assert "desktop shared a contact, opened its actual chat and then its header profile" in result.stdout
            assert "desktop saved, applied and disabled auto-delete and received a timed expiry" in result.stdout
            assert "desktop created a group with the selected auto-delete period" in result.stdout
            assert "desktop created a group with its selected avatar bytes" in result.stdout
            assert "desktop saved group permissions and enforced slow mode for another account" in result.stdout
            assert "desktop created a public poll and loaded another account in the option's voter list" in result.stdout
            assert "desktop and a second account added poll options without changing existing votes" in result.stdout
            assert "desktop displayed shuffled options and voted for the correct option identity" in result.stdout
            assert "desktop edited group info and granted another member permission to update it" in result.stdout
            assert "desktop saved a cropped group photo without discarding the group description draft" in result.stdout
            assert "desktop restored a rich draft and another device read its updated spans" in result.stdout
            assert "desktop opened private and public channels through the same wizard and uploaded its selected photo" in result.stdout
            assert "desktop reported one broadcast from its message menu" in result.stdout
            assert "desktop exported paginated live chat history and its selected photo" in result.stdout
            archive, = list((Path(tmp) / "chat-exports").iterdir())
            export = json.loads((archive / "result.json").read_text(encoding="utf-8"))
            assert export["chat"]["title"] == "Public service fixture"
            assert [row["text"] for row in export["messages"]] == [
                "Broadcast from the owner", "<script>export safety</script>",
                *(f"Export row {index}" for index in range(51)),
            ]
            photo = export["messages"][1]["attachment"]
            attachment_id, = [
                identifier for identifier, item in app.state.attachments.items() if item.filename == "export.png"
            ]
            attachment = app.chat_service.fetch_attachment(attachment_id=attachment_id, requester_user_id="u_bob")
            assert (archive / photo["file"]).read_bytes() == b64decode(attachment.content_b64)
            html = (archive / "messages.html").read_text(encoding="utf-8")
            assert "<script>" not in html and "&lt;script&gt;export safety&lt;/script&gt;" in html
            assert "Broadcast published from desktop" not in html
            assert not list((Path(tmp) / "denied-export").iterdir())
            assert "desktop exported selected account data from Advanced settings" in result.stdout
            assert "desktop created, voted on and closed a live multi-answer poll" in result.stdout
            assert "desktop created a timed quiz with private results and saved feedback" in result.stdout
            assert "desktop created, updated and scheduled live checklists" in result.stdout
            assert "desktop published, opened and changed the profile placement of a private photo story" in result.stdout
            assert "desktop opened a peer's published story and verified Like and Unlike with its author" in result.stdout
            assert "desktop opened the author's story viewers, filtered likes and confirmed deletion" in result.stdout
            assert "desktop saved a notification category and privately added, removed and restored a chat exception" in result.stdout
            assert "desktop muted a notification category for a duration and cleared its exceptions only after confirmation" in result.stdout
            assert "desktop saved voice message privacy and added an account exception enforced by the service" in result.stdout
            assert "desktop edited group member tags and displayed the member's live self-edit" in result.stdout
            assert "desktop configured both Business automatic replies and received the live deliveries" in result.stdout
            assert "desktop created, opened and revoked Business chat links against the service" in result.stdout
            assert "desktop saved and reset its start page and displayed the peer's welcome in an empty chat" in result.stdout
            assert "desktop saved a Business location and read, copied and hid an authorized peer address" in result.stdout
            assert "desktop saved and removed an account birthday with a private audience and a real exception" in result.stdout
            assert "desktop saved last seen privacy and restored exact presence for a real exception" in result.stdout
            assert "desktop chat and profile refreshed real presence after the peer changed privacy" in result.stdout
            assert "desktop saved read time privacy and rendered the private timestamp only when permitted" in result.stdout
            assert "desktop enforced call privacy and rang only for the permitted caller" in result.stdout
            assert "desktop saved forwarded message privacy and displayed name-only attribution for remote forwards" in result.stdout
            assert "desktop profile photo privacy published and immediately withdrew real peer image bytes" in result.stdout
            assert "desktop cropped and saved a public fallback photo separately from the private original" in result.stdout
            assert "desktop Bio privacy published, updated and withdrew the real peer bio" in result.stdout
            assert "desktop Messages privacy protected new conversations and allowed replies to the owner" in result.stdout
            assert "desktop picked a real group privacy exception and revoked visibility after membership ended" in result.stdout
            assert "desktop set timed and permanent emoji status and cleared the saved state" in result.stdout
            assert "real Custom status canceled, refused closed owner, rolled back failure and retried two hours once" in result.stdout
            assert len(status_attempts) == 2, status_attempts
            failed_status, retried_status = status_attempts
            assert "error" in failed_status and "result" not in failed_status
            assert failed_status["before"] == failed_status["after"]
            assert failed_status["after"]["revision"] == 0
            assert retried_status["before"]["revision"] == 0
            assert retried_status["result"]["revision"] == 1
            assert retried_status["after"] == retried_status["result"]
            for attempt in status_attempts:
                assert attempt["duration_seconds"] == 7200 and attempt["revision"] == 0
            for page in ("parent", "picker", "error"):
                for suffix in ("", "-host"):
                    capture = Path(tmp) / f"emoji-status-custom-{page}{suffix}.png"
                    assert capture.is_file(), f"Missing Custom status render: {capture.name}"
            assert "desktop created, reopened and renamed a durable rich quick reply" in result.stdout
            assert "desktop used a partial slash command to send the full rich quick reply to a real private chat" in result.stdout
            assert "desktop saved and reloaded Business Hours with a real IANA time zone" in result.stdout
            assert "desktop displayed a peer's published weekly business hours and hid them after withdrawal" in result.stdout
            assert "desktop displayed a peer's live emoji status and dropped it when it expired" in result.stdout
            assert "desktop scheduled and delivered a silent attachment with its formatted caption" in result.stdout
            assert "desktop scheduled and delivered a silent animation with typed metadata" in result.stdout
            assert "desktop scheduled and delivered an original video as a downloadable file" in result.stdout
            assert "desktop downloaded into the configured folder without overwriting an existing file" in result.stdout
            assert "desktop Advanced grouped connection, downloads and local storage in source order" in result.stdout
            assert "desktop reopened a saved attachment and enforced executable confirmation" in result.stdout
            assert "desktop browsed account downloads and deleted only confirmed copies" in result.stdout
            assert "desktop cancelled a tracked TCP attachment before writing it to disk" in result.stdout
            assert "desktop document bubble tracked the available saved copies" in result.stdout
            assert "desktop Settings search opened download pages without changing preferences" in result.stdout
            account_archive, = list((Path(tmp) / "account-exports").iterdir())
            manifest = json.loads((account_archive / "result.json").read_text(encoding="utf-8"))
            assert set(manifest["account"]) == {"profile", "contacts", "devices", "sessions", "exported_at_ms"}
            assert manifest["account"]["profile"]["user_id"] == "u_alice"
            assert any(contact["target_user_id"] == "u_bob" for contact in manifest["account"]["contacts"])
            assert all("session_id" not in session for session in manifest["account"]["sessions"])
            exported_channels = {entry["title"]: entry for entry in manifest["chats"]}
            assert set(exported_channels) == {"Desktop revised channel", "Public service fixture"}
            assert all(entry["only_own_messages"] for entry in exported_channels.values())
            own = json.loads((account_archive / exported_channels["Desktop revised channel"]["json"]).read_text(encoding="utf-8"))
            subscribed = json.loads((account_archive / exported_channels["Public service fixture"]["json"]).read_text(encoding="utf-8"))
            assert [row["text"] for row in own["messages"]] == ["Broadcast published from desktop"]
            assert subscribed["messages"] == [] and manifest["unavailable_sections"] == []
            account_index = (account_archive / "index.html").read_text(encoding="utf-8")
            assert all(entry["html"] in account_index for entry in exported_channels.values())
            stories_archive, = list((Path(tmp) / "story-exports").iterdir())
            stories_manifest = json.loads((stories_archive / "result.json").read_text(encoding="utf-8"))
            exported_story, = stories_manifest["stories"]
            assert exported_story["caption"] == "Story posted from desktop" and not exported_story["on_profile"]
            published_story, = [item for item in app.state.stories.values()
                                if item.owner_user_id == "u_alice" and item.mime_type == "image/png"]
            assert (stories_archive / exported_story["file"]).read_bytes() == b64decode(published_story.content_b64)
            assert exported_story["file"] in (stories_archive / "index.html").read_text(encoding="utf-8")
            assert "desktop published and played a durable video story and exported the original file" in result.stdout
            assert "desktop sent a private rich story reply and reopened the original story from the chat" in result.stdout
            assert "My Profile opened recent stories from the real account service" in result.stdout
            assert "desktop created, reordered and deleted a Story album without changing story visibility" in result.stdout
            story_video_manifest, = list((Path(tmp) / "story-video-exports").rglob("result.json"))
            exported_video, = [item for item in json.loads(story_video_manifest.read_text(encoding="utf-8"))["stories"]
                               if item["mime_type"] == "video/mp4"]
            assert exported_video["file"].endswith(".mp4") and exported_video["caption"] == "Video story posted from desktop"
            assert (story_video_manifest.parent / exported_video["file"]).read_bytes() == story_fixture.read_bytes()
            conference_share = "Calls shared a real invitation and updated the sender chat store from its ACK" in result.stdout
            conference_links = "Calls created and copied a real invitation and joined and ended its conference" in result.stdout
            conference_create = "Calls created and ended a conference through its normal selector" in result.stdout
            conference_retry = "Calls retained selected contacts after creation failure and allowed retry" in result.stdout
            conference_cancel = "Calls closed a pending creation without opening a late call dialog" in result.stdout
            conference_receive = "Calls opened a received invitation from its chat text and joined only after consent" in result.stdout
            conference_incoming = "Calls answered and declined incoming conferences and rejected a busy invitation" in result.stdout
            call_admission = "Calls kept one active panel and returned real busy signaling across call types" in result.stdout
            call_membership = "Calls renewed exact-session membership without interrupting connected media" in result.stdout
            if conference_links and conference_create:
                conferences = [record for record in app.state.conferences.values() if record.owner_user_id == "u_alice"]
                assert conference_retry and conference_cancel
                assert conference_receive
                assert conference_incoming
                assert "Calls rendered authoritative other-participant identities without joining" in result.stdout
                assert call_admission
                received_render = (Path(tmp) / "real-received-call-link.png").read_bytes()
                assert received_render.startswith(b"\x89PNG\r\n\x1a\n")
                if env["QT_QPA_PLATFORM"].split(":", 1)[0] == "offscreen":
                    width, height = struct.unpack(">II", received_render[16:24])
                    assert width == 364 and height >= 200, (width, height)
                assert conference_create_attempts == [False, False, True, False, False, True, True, True], conference_create_attempts
                assert len(conferences) == 3 and all(record.ended for record in conferences)
                assert not app.state.conference_rooms and not app.state.conference_media_routes
                shared_links = app.state.conversations["conv_conference_workflow"].messages
                assert len(shared_links) == 2
                assert {message["sender_user_id"] for message in shared_links} == {"u_alice", "u_bob"}
                assert all(message["text"].startswith("telegram-like://call/") for message in shared_links)
                received_call, = [record for record in app.state.conferences.values()
                                  if record.title == "Received call fixture"]
                assert received_call.owner_user_id == "u_bob" and received_call.ended
                for title, state, detail in (
                    ("Incoming conference fixture", "accepted", "answered"),
                    ("Busy conference fixture", "declined", "busy"),
                    ("Declined conference fixture", "declined", "declined"),
                ):
                    room, = [record for record in app.state.conferences.values() if record.title == title]
                    assert room.owner_user_id == "u_bob" and room.ended
                    invitation, = [record for record in app.state.conference_invitations.values()
                                   if record.conference_id == room.conference_id and record.callee_user_id == "u_alice"]
                    assert invitation.state == state and invitation.detail == detail
                    if title == "Incoming conference fixture":
                        assert invitation.other_participants == (("u_bob", "Bob"), (summary_guest, "Summary Guest"))
                        guest_invitation, = [record for record in app.state.conference_invitations.values()
                                             if record.conference_id == room.conference_id
                                             and record.callee_user_id == summary_guest]
                        assert guest_invitation.state == "canceled" and guest_invitation.detail == "conference_ended"

            native_audio = "desktop and peer exchanged encrypted audio and honored microphone mute" in result.stdout
            native_video = "desktop and peer exchanged video and removed the remote frame on camera-off" in result.stdout
            native_share = "desktop confirmed, cancelled and stopped screen sharing through the call relay" in result.stdout
            round_video = "desktop recorded, sent and decoded a round video message through the real service" in result.stdout
            if round_video:
                assert "desktop media viewer downloaded original bytes and respected Ask where to save" in result.stdout
            native_passcode = "desktop created, locked, reopened, changed and removed its device-local passcode" in result.stdout
            if os.name == "nt":
                assert native_passcode, "Windows did not complete the local passcode workflow"
            assert "desktop account deletion confirmed, rejected invalid credentials, and signed out after service success" in result.stdout
            assert "desktop signed out on live device revocation and kept the controlling device active" in result.stdout
            call_replacement = "Calls retained live media after failed replacement and recovered a lost end reply before joining" in result.stdout
            media_probe_gate = "Calls suspended settings microphone and camera probes during a real conference" in result.stdout
            invitation_switch = "Calls retained failed incoming conference declines and recovered lost replies before switching" in result.stdout
            conference_switch = "Calls restored real conference media after failed leave and switched without stale rejoin" in result.stdout
            hidden_call_connected = "desktop connected call media while its panel was hidden before remote acceptance" in result.stdout
            call_login_ownership = "desktop closed a call answered by another login sharing its device ID" in result.stdout
            assert call_login_ownership
            assert len(dropped_call_replies) == 1
            recovered_call = app.state.calls[dropped_call_replies[0]]
            assert recovered_call.request_id and recovered_call.state == "ended"
            assert sum(record.request_id == recovered_call.request_id for record in app.state.calls.values()) == 1
            print("[ok ] desktop recovered a committed outgoing call after its TCP reply was lost")
            if args.require_native_audio or native_audio:
                assert call_membership and call_heartbeats and hidden_call_connected
                assert call_replacement and replacement_create_attempts == [False, True, False, True, False]
                assert replacement_end_failures == dropped_end_replies and len(dropped_end_replies) == 1
                assert dropped_end_replies[0] == recovered_call.call_id
                replacement_room, = [record for record in app.state.conferences.values()
                                     if record.title == "Replacement conference fixture"]
                assert replacement_room.owner_user_id == "u_bob" and replacement_room.ended
                assert deferred_join_replies == [replacement_room.conference_id]
                assert conference_switch
                assert media_probe_gate
                assert invitation_switch
                assert invitation_decline_failures == dropped_invitation_declines and len(dropped_invitation_declines) == 1
                replaced_invitation = app.state.conference_invitations[dropped_invitation_declines[0]]
                assert replaced_invitation.state == "declined" and replaced_invitation.detail == "declined"
                for title in ("Invitation switch ringing fixture", "Invitation switch destination fixture"):
                    room, = [record for record in app.state.conferences.values() if record.title == title]
                    assert room.ended
                assert conference_leave_failures == dropped_conference_departures == [replacement_room.conference_id]
                destination_room, = [record for record in app.state.conferences.values()
                                     if record.title == "Conference switch destination fixture"]
                assert destination_room.ended

                pending_busy, = [record for record in app.state.conferences.values()
                                 if record.title == "Pending replacement busy fixture"]
                assert pending_busy.ended
                pending_invitation, = [record for record in app.state.conference_invitations.values()
                                       if record.conference_id == pending_busy.conference_id]
                assert pending_invitation.state == "declined" and pending_invitation.detail == "busy"


                assert any(actor == "u_alice" and app.state.calls[call_id].caller_session_id == session_id
                           for call_id, actor, session_id in call_heartbeats)
            if args.require_native_audio:
                assert native_audio, "Windows desktop audio support was required for this run"
                assert conference_links and conference_create and conference_share, "Windows did not complete the conference entry workflows"
                assert native_video, "Windows desktop video support was required for this run"
                assert native_share, "Windows desktop screen sharing was required for this run"
                assert round_video, "Windows desktop video message recording was required for this run"
            channel, = [record for record in app.state.conversations.values() if record.channel_username == "desktop_revised_feed"]
            assert channel.title == "Desktop revised channel"
            assert channel.channel_description == "Revised description saved from the desktop"
            assert any(message["text"] == "Broadcast published from desktop" and message["sender_user_id"] == "u_alice"
                       for message in channel.messages), "desktop broadcast was not saved by the service"
            joined_fixture, = [record for record in app.state.conversations.values() if record.channel_username == "desktop_lookup_feed"]
            assert joined_fixture.participant_user_ids == ["u_bob"], "leaving from the desktop did not update membership"
            assert "native proxy preference modes used canonical none/system/custom and retained service settings" in result.stdout
            assert proxy_mode_frames == [
                (mode, "account_settings_response", mode)
                for mode in ("custom", "none", "system", "custom", "custom")
            ], "Desktop connection mode requests/responses differed from canonical preferences"
            settings = app.state.account_settings["u_alice"]
            assert settings["who_can_add_to_groups"] == "contacts" and not settings["notifications_enabled"]
            assert settings["group_invite_always_allow_user_ids"] == ["u_bob"]
            # Background owner initialization may coalesce with a page read.
            # Check every authenticated response exactly, rather than coupling
            # all independent pages to one timing-dependent aggregate. The
            # dedicated live contact-updates driver checks exact notification
            # deltas and the Close boundary against real wire requests.
            assert len(deletion_owners) == 1 and deletion_owners[0] not in app.state.users
            contact_owners = {"u_alice", "u_bob", deletion_owners[0]}
            observed_calls, observed_frames, observed_unscoped_reads = contact_snapshot()
            assert not observed_unscoped_reads, observed_unscoped_reads
            assert sum(len(reads) for _, _, _, reads in observed_frames) == len(observed_calls)
            for actor, response_type, response_actor, reads in observed_frames:
                if response_type == "contact_list_response":
                    assert actor in contact_owners and response_actor == actor and reads == (actor,), (
                        "Contact response did not read exactly its authenticated owner's directory",
                        actor, response_type, response_actor, reads,
                    )
                else:
                    assert not reads, ("Unexpected directory read in another operation", actor, reads)
            assert set(observed_calls) == contact_owners
            assert observed_calls.count(deletion_owners[0]) == 1 and observed_calls.count("u_bob") == 1
            email_dir = Path(tmp) / "email"
            email_dir.mkdir()
            mailbox = email_dir / "mailbox.txt"
            email_env = {**env, "TELEGRAM_WORKFLOW_EMAIL_OUTBOX": str(mailbox)}
            email_command = [str(binary.resolve()), "--ui-workflow-smoke", "--host", "127.0.0.1",
                             "--port", str(server.server_address[1]), "--user", address,
                             "--password", "desktop-fixture-password", "--cache-file", "",
                             "--smoke-save-dir", str(email_dir)]
            email_result = subprocess.run(email_command, cwd=REPO, env=email_env, text=True,
                                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=40)
            print(email_result.stdout, end="")
            assert email_result.returncode == 0, "desktop email registration workflow failed"
            assert "email registration and repeat sign-in through the service" in email_result.stdout
            assert "desktop saved a discoverable public username without exposing the login email" in email_result.stdout
            assert "project editor uses verified email without an empty phone placeholder" in email_result.stdout
            assert "project Email settings search activated and highlighted the authenticated owner field" in email_result.stdout
            if args.evidence_dir:
                for filename in ("email-settings-search-runtime.png", "email-account-identity-runtime.png"):
                    source = email_dir / filename
                    assert source.is_file(), f"Missing actual email settings capture: {filename}"
                    shutil.copy2(source, args.evidence_dir / source.name)
            created_account, = [user for user in app.state.users.values() if user.email == address]
            assert created_account.display_name == "Desktop Email Fixture"
            assert created_account.public_username == "public_desktop_account"
            assert email_outbox == [address]

            reset_dir = Path(tmp) / "reset"
            reset_dir.mkdir()
            reset_mailbox = reset_dir / "mailbox.txt"
            update_mailbox = reset_dir / "updated-email-mailbox.txt"
            secret, _ = app.two_fa_service.begin_enable(created_account.user_id)
            code = generate_totp_code(secret)
            app.two_fa_service.confirm_enable(created_account.user_id, code)
            reset_env = {**env, "TELEGRAM_WORKFLOW_EMAIL_RESET_OUTBOX": str(reset_mailbox),
                         "TELEGRAM_WORKFLOW_RESET_FACTOR": code,
                         "TELEGRAM_WORKFLOW_EMAIL_UPDATE_OUTBOX": str(update_mailbox),
                         "TELEGRAM_WORKFLOW_UPDATED_EMAIL": updated_address}
            reset_command = [str(binary.resolve()), "--ui-workflow-smoke", "--host", "127.0.0.1",
                             "--port", str(server.server_address[1]), "--user", address,
                             "--password", "changed-fixture-password", "--cache-file", "",
                             "--smoke-save-dir", str(reset_dir)]
            reset_result = subprocess.run(reset_command, cwd=REPO, env=reset_env, text=True,
                                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=45)
            print(reset_result.stdout, end="")
            assert reset_result.returncode == 0, "desktop email password recovery workflow failed"
            assert "email password recovery and 2FA sign-in through the service" in reset_result.stdout
            assert "account editor changed the verified email without changing identity" in reset_result.stdout
            assert created_account.email == updated_address
        assert offsets == [0, 30, 60], offsets
        assert classification_queries == [("u_alice", 0, 100)], classification_queries
        assert profile_media_queries == [("conv_media_workflow", kind, 0, 30) for kind in ("music", "voice", "gifs")], profile_media_queries
        created = [c for c in app.state.conversations.values()
                   if c.title == "Workflow Smoke Group"]
        assert len(created) == 1, created
        assert set(created[0].participant_user_ids) == {"u_alice", "u_bob"}
        restored = InMemoryState(db_file=database_path, seed_defaults=False)
        for title, kind in (("Owned menu group", "group"), ("Owned menu channel", "channel")):
            owned = [peer for peer in restored.conversations.values() if peer.title == title]
            assert len(owned) == 1, (title, len(owned))
            assert owned[0].effective_peer_kind == kind
            assert owned[0].roles.get("u_alice") == "owner"
            assert "u_alice" in owned[0].participant_user_ids
        print("[ok ] SQLite reload retained the desktop creator-list group and channel ownership")
        assert all(user.username != "desktop_delete_fixture" for user in restored.users.values())
        saved_channel = restored.conversations[channel.conversation_id]
        assert (saved_channel.title, saved_channel.channel_username, saved_channel.channel_description) == (
            channel.title, channel.channel_username, channel.channel_description)
        assert any(message["text"] == "Broadcast published from desktop" for message in saved_channel.messages)
        assert set(saved_channel.participant_user_ids) == {"u_alice", "u_bob"}
        assert saved_channel.roles == {"u_alice": "admin", "u_bob": "owner"}
        channel_avatar = restored.avatar_blobs[saved_channel.avatar_attachment_id]
        account_avatar = restored.avatar_blobs[restored.users["u_alice"].avatar_attachment_id]
        assert channel_avatar.conversation_id == saved_channel.conversation_id and channel_avatar.user_id is None
        assert account_avatar.user_id == "u_alice" and account_avatar.conversation_id is None
        assert restored.users["u_alice"].display_name == "Alice Desktop"
        assert restored.users["u_alice"].bio == "Desktop account bio 🙂"
        assert len(saved_channel.messages) == 1, "avatar upload wrote into the channel timeline"
        assert not saved_channel.join_requests
        assert len(saved_channel.invite_links) == 1
        assert saved_channel.invite_links == channel.invite_links
        primary_id, primary = next(iter(saved_channel.invite_links.items()))
        assert primary.creator_user_id == "u_alice"
        assert not primary.approval_required and primary.expires_at_ms == 0
        assert re.fullmatch(r"iv1_[A-Za-z0-9_-]{32}", primary.permanent_token)
        assert hashlib.sha256(primary.permanent_token.encode("utf-8")).hexdigest() == primary_id
        private_fixture, = [record for record in restored.conversations.values() if record.title == "Private invitation fixture"]
        assert not private_fixture.channel_username and set(private_fixture.participant_user_ids) == {"u_alice", "u_bob"}
        assert restored.conversations[joined_fixture.conversation_id].participant_user_ids == ["u_bob"]
        assert restored.users[created_account.user_id].email == updated_address
        assert restored.users[created_account.user_id].public_username == "public_desktop_account"
        assert restored.account_settings["u_alice"]["group_invite_always_allow_user_ids"] == ["u_bob"]
        assert restored.account_settings["u_alice"]["proxy_mode"] == "custom"
        assert restored.account_settings["u_alice"]["proxy_host"] == "127.0.0.1"
        assert restored.account_settings["u_alice"]["proxy_port"] == owned_proxy_port
        assert restored.contact_aliases["u_alice"][friend_id] == "Personal contact alias"
        assert similar_contact_id not in restored.contacts["u_alice"]
        assert restored.contact_notes["u_alice"][friend_id]["text"] == "Private desktop contact note"
        card, = [row["contact_card"] for row in restored.conversations["conv_alice_bob"].messages if row.get("contact_card")]
        assert card["user_id"] == friend_id and card["display_name"] != "Personal contact alias"
        direct, = [record for record in restored.conversations.values()
                   if set(record.participant_user_ids) == {"u_alice", friend_id} and record.peer_kind == "user"]
        saved, = [record for record in restored.conversations.values()
                  if record.participant_user_ids == ["u_alice"] and record.peer_kind == "user"]
        assert direct.messages[-1]["text"] == "Desktop message to a new contact"
        template_message_ids = set(template_sticker_proof["message_ids"])
        assert len(template_message_ids) == 7
        original_saved_messages = [message for message in saved.messages
                                   if message["message_id"] not in template_message_ids]
        assert [message["text"] for message in original_saved_messages] == ["Desktop saved note after reopening"]
        assert [message["message_id"] for message in saved.messages] == (
            [message["message_id"] for message in original_saved_messages]
            + template_sticker_proof["message_ids"])
        from_search, = [record for record in restored.conversations.values()
                        if set(record.participant_user_ids) == {"u_alice", searched["user_id"]} and record.peer_kind == "user"]
        assert from_search.messages[-1]["text"] == "Desktop message from public search"
        busy_history = [record for record in restored.call_history.values()
                        if record.hidden_for_user_ids != ["u_alice"]]
        assert len(busy_history) == int(call_admission)
        for record in busy_history:
            assert record.caller_user_id == "u_bob" and record.callee_user_id == "u_alice"
            assert record.outcome == "declined" and not record.hidden_for_user_ids
        previous_history = [record for record in restored.call_history.values() if record not in busy_history]
        assert len(previous_history) == 3
        assert all(record.hidden_for_user_ids == ["u_alice"] for record in previous_history)
        folder, = restored.account_settings["u_alice"]["chat_folders"]
        assert folder["name"] == "Shared Pals" and folder["included_conversation_ids"] == ["conv_alice_bob"]
        assert restored.account_settings["u_alice"]["unarchive_policy"] == "any_unmuted"
        assert restored.account_settings["u_alice"]["archive_and_mute"]
        assert "conv_alice_bob" not in restored.archived_conversations.get("u_alice", set())
        scheduled, = [message for message in restored.conversations["conv_alice_bob"].messages
                      if message["text"] == "Scheduled by the desktop workflow"]
        assert not scheduled.get("scheduled") and scheduled["scheduled_at_ms"] == 0
        released_file, = [message for message in restored.conversations["conv_alice_bob"].messages
                          if message["text"] == "Review this attachment"]
        assert released_file["silent"] and not released_file["scheduled"]
        assert released_file["formatting"]["spans"] == [{"offset": 0, "length": 6, "tags": "**"}]
        assert restored.attachments[released_file["attachment_id"]].filename == "workflow-attachment.txt"
        animation, = [message for message in restored.conversations["conv_alice_bob"].messages
                      if message["text"] == "Review this animation"]
        assert animation["silent"] and not animation["scheduled"]
        assert animation["formatting"]["spans"] == [{"offset": 0, "length": 6, "tags": "**"}]
        assert animation["document_media"] == {"kind": "animation", "width": 64, "height": 32, "duration_ms": 1000}
        assert restored.attachments[animation["attachment_id"]].filename == "workflow-animation.mp4"
        video_file, = [message for message in restored.conversations["conv_alice_bob"].messages
                       if message["text"] == "Review this video file"]
        assert video_file["document_media"]["kind"] == "file"
        file_attachment = restored.attachments[video_file["attachment_id"]]
        assert file_attachment.filename == "workflow-video-file.mp4" and file_attachment.mime_type == "video/mp4"
        cleared, = [record for record in restored.conversations.values()
                    if set(record.participant_user_ids) == {"u_alice", history_peer["user_id"]}]
        assert cleared.messages == []
        assert restored.history_views[("u_alice", cleared.conversation_id)].hidden_message_ids
        assert all(record.title != "Channel to delete from the desktop" for record in restored.conversations.values())
        assert restored.account_settings["u_alice"]["default_auto_delete_seconds"] == 86_400
        inactivity = restored.account_settings["u_alice"]["account_inactivity"]
        assert inactivity["days"] == 90 and inactivity["active_through_ms"] > 0
        assert restored.conversations["conv_alice_bob"].auto_delete_seconds == 0
        timed_group, = [record for record in restored.conversations.values()
                        if record.title == "Group created with its selected auto-delete period"]
        assert timed_group.auto_delete_seconds == 604_800 and set(timed_group.participant_user_ids) == {"u_alice", "u_bob"}
        avatar = restored.avatar_blobs[timed_group.avatar_attachment_id]
        assert avatar.conversation_id == timed_group.conversation_id and avatar.content_b64
        assert timed_group.group_policy["slowmode_seconds"] == 10 and timed_group.group_policy["revision"] == 2
        assert timed_group.group_policy["allowed"] & (1 << 13)
        assert timed_group.group_policy["allowed"] & (1 << 12)
        assert timed_group.group_policy["member_tags"] == {"u_bob": "Reviewer"}
        assert timed_group.group_policy["tag_revision"] == 2
        assert timed_group.channel_description == "Description updated by a permitted member"
        poll_message, = [message for message in timed_group.messages if message["text"] == "Desktop workflow poll"]
        photo = restored.attachments[poll_message["attachment_id"]]
        assert photo.filename == "poll-photo.png" and photo.mime_type == "image/png" and photo.size_bytes > 0
        poll = poll_message["poll"]
        assert poll["closed"] and poll["multiple_choice"] and poll["votes"] == {"u_bob": [1], "u_alice": [0, 1]}
        public_poll, = [message["poll"] for message in timed_group.messages if message["text"] == "Public votes from desktop"]
        assert public_poll["public_votes"] and public_poll["votes"] == {"u_bob": [0]}
        assert public_poll["open_answers"] and public_poll["shuffle_options"]
        assert public_poll["options"] == ["East", "West", "North", "South"]
        shuffled, = [message["poll"] for message in restored.conversations["conv_alice_bob"].messages
                     if message["text"] == "Shuffled options from another account"]
        assert shuffled["shuffle_options"] and len(shuffled["options"]) == 6
        assert len(shuffled["votes"]["u_alice"]) == 1
        quiz, = [message["poll"] for message in timed_group.messages if message["text"] == "Desktop timed quiz"]
        assert quiz["hide_results"] and quiz["correct_options"] == [0] and quiz["votes"] == {"u_bob": [1]}
        checklist, = [message["checklist"] for message in timed_group.messages if message["text"] == "Workflow checklist"]
        assert checklist["revision"] == 4 and not checklist["allow_add"] and checklist["allow_mark"]
        assert [entry["done_by"] for entry in checklist["tasks"][:2]] == ["u_bob", "u_alice"]
        assert checklist["tasks"][2]["text"] == "Review changes"
        queued_checklist, = [message for message in timed_group.messages if message["text"] == "Scheduled desktop checklist"]
        assert queued_checklist["scheduled"] and queued_checklist["checklist"]["tasks"][0]["text"] == "Queue this task"
        story, = [item for item in restored.stories.values()
                  if item.owner_user_id == "u_alice" and item.mime_type == "image/png"]
        story_video, = [item for item in restored.stories.values()
                        if item.owner_user_id == "u_alice" and item.mime_type == "video/mp4"]
        video_fixture = REPO / "scripts" / "fixtures" / "story-blue.mp4"
        assert story_video.caption == "Video story posted from desktop"
        assert "u_bob" in story_video.views and b64decode(story_video.content_b64) == video_fixture.read_bytes()
        story_reply, = [message for message in restored.conversations["conv_alice_bob"].messages
                        if message.get("story_reply_to_id")]
        assert story_reply["text"] == "Desktop private story reply" and story_reply["sender_user_id"] == "u_alice"
        assert restored.stories[story_reply["story_reply_to_id"]].owner_user_id == "u_bob"
        assert restored.account_features["u_alice"]["story_albums"] == {"revision": 3, "albums": {}}
        assert story.owner_user_id == "u_alice" and story.audience == "only_me" and not story.on_profile
        assert story.caption == "Story posted from desktop" and story.content_b64
        peer_story, = [item for item in restored.stories.values() if item.owner_user_id == "u_bob"]
        assert peer_story.caption == "Profile story shared by peer" and set(peer_story.likes) == {"u_alice"}
        assert set(peer_story.views) == {"u_alice"}
        notification_rules = restored.account_settings["u_alice"]["notification_rules"]
        assert not notification_rules["categories"]["groups"]
        assert notification_rules["category_mutes"] == {}
        assert restored.account_settings["u_alice"]["voice_privacy"] == {
            "audience": "nobody", "always": ["u_bob"], "never": [], "revision": 2,
        }
        assert notification_rules["exceptions"][timed_group.conversation_id] == {
            "category": "groups", "muted_until_ms": 0, "sound_enabled": False, "preview_enabled": False,
            "inherit_sound": False,
        }
        assert restored.account_features["u_alice"]["emoji_status_v2"] == {"text": "💼", "expires_at_ms": 0, "revision": 3}
        replies = restored.account_features["u_alice"]["quick_replies"]
        quick_reply, = (item for item in replies.values() if item["name"] == "renamed_workflow_reply")
        assert quick_reply["name"] == "renamed_workflow_reply" and quick_reply["revision"] == 4
        assert quick_reply["messages"][0]["text"] == "Quick response"
        assert quick_reply["messages"][0]["formatting"]["spans"] == [{"offset": 0, "length": 5, "tags": "**"}]
        delivered_replies = [message for message in restored.conversations["conv_alice_bob"].messages
                             if message.get("quick_reply_id")]
        assert [message["text"] for message in delivered_replies] == ["Quick response", "Quick follow-up"]
        assert delivered_replies[0]["formatting"] == quick_reply["messages"][0]["formatting"]
        template_id = template_sticker_proof["shortcut_id"]
        assert template_id not in replies
        saved = restored.conversations[template_sticker_proof["saved_conversation"]]
        assert saved.participant_user_ids == ["u_alice"]
        template_rows = [message for message in saved.messages if message.get("quick_reply_id") == template_id]
        assert [message["message_id"] for message in template_rows] == template_sticker_proof["message_ids"]
        assert [message["text"] for message in template_rows] == [
            "", "Template sticker text", "", "", "GIF template caption", "Photo template caption", "File template caption edited",
        ]
        assert len(template_sticker_proof["frame_sha256"]) == 3
        assert all(re.fullmatch(r"[0-9a-f]{64}", value) for value in template_sticker_proof["frame_sha256"])
        media_rows = [template_rows[index] for index in (0, 2, 3)]
        assert [message["attachment_id"] for message in media_rows] == template_sticker_proof["attachment_ids"]
        assert len(set(template_sticker_proof["attachment_ids"])) == 3
        assert [message["document_media"]["sticker"]["format"] for message in media_rows] == ["webp", "tgs", "webm"]
        for message, source_id in zip(media_rows, template_sticker_proof["source_ids"], strict=True):
            source = restored.sticker_catalog.assets[source_id]
            attachment = restored.attachments[message["attachment_id"]]
            assert attachment.attachment_id != source_id and attachment.conversation_id == saved.conversation_id
            assert attachment.uploader_user_id == "u_alice" and message["document_media"] == source.document_media
            assert b64decode(attachment.content_b64, validate=True) == b64decode(source.content_b64, validate=True)
        receipt, = [item for item in restored.message_send_receipts.values()
                    if item.user_id == "u_alice" and item.message_id == template_rows[0]["message_id"]]
        assert receipt.conversation_id == saved.conversation_id
        assert not any(message.get("quick_reply_id") == template_id for chat in restored.conversations.values()
                       if chat is not saved for message in chat.messages)
        assert restored.account_features["u_alice"]["business_hours"] == {
            "enabled": True, "timezone": "America/New_York", "revision": 1, "week": [{"start": 0, "end": 1440}],
        }
        automation = restored.account_features["u_alice"]["business_automation"]
        for kind, expected in (("greeting", "Desktop welcome reply"), ("away", "Desktop away reply")):
            saved = automation[kind]
            assert saved["revision"] == (4 if kind == "away" else 2) and not saved["rule"]["enabled"]
            template = replies[saved["rule"]["template_id"]]
            template_message = template["messages"][0]
            assert len(template["messages"]) == (7 if kind == "away" else 1)
            assert template_message["text"] == expected
            delivery, = [message for message in restored.conversations["conv_slow"].messages
                         if message.get("business_reply") == kind]
            assert delivery["sender_user_id"] == "u_alice" and delivery["text"] == expected
        assert automation["away"]["rule"]["template_id"] == automatic_sticker_proof["template_id"]
        automatic_template = replies[automatic_sticker_proof["template_id"]]
        assert [message["sticker"]["id"] for message in automatic_template["messages"][1:4]] == automatic_sticker_proof["source_ids"]
        automatic_chat = restored.conversations["conv_alice_bob"]
        automatic_rows = [message for message in automatic_chat.messages if message.get("business_reply")]
        assert [message["message_id"] for message in automatic_rows] == automatic_sticker_proof["message_ids"]
        assert [message["text"] for message in automatic_rows] == ["Desktop away reply", "", "", "", "", "", ""]
        assert all(message["sender_user_id"] == "u_alice" and message["business_reply"] == "away" for message in automatic_rows)
        incoming_index = next(index for index, message in enumerate(automatic_chat.messages)
                              if message["message_id"] == automatic_sticker_proof["incoming_id"])
        assert automatic_chat.messages[incoming_index]["sender_user_id"] == "u_bob"
        assert automatic_chat.messages[incoming_index]["text"] == "Desktop customer requests automatic stickers"
        assert automatic_chat.messages[incoming_index + 1:incoming_index + 8] == automatic_rows
        assert [message["attachment_id"] for message in automatic_rows[1:4]] == automatic_sticker_proof["attachment_ids"]
        assert len(set(automatic_sticker_proof["attachment_ids"])) == 3
        for message, source_id in zip(automatic_rows[1:4], automatic_sticker_proof["source_ids"], strict=True):
            source = restored.sticker_catalog.assets[source_id]
            attachment = restored.attachments[message["attachment_id"]]
            assert attachment.attachment_id != source_id and attachment.conversation_id == automatic_chat.conversation_id
            assert attachment.uploader_user_id == "u_alice" and message["document_media"] == source.document_media
            assert b64decode(attachment.content_b64, validate=True) == b64decode(source.content_b64, validate=True)
        owned_media = restored.account_features["u_alice"]["quick_reply_media"]
        assert set(owned_media) == {
            automatic_sticker_proof["gif"]["asset_id"], automatic_sticker_proof["photo"]["asset_id"],
            automatic_sticker_proof["file"]["asset_id"],
        }
        for row, proof in ((template_rows[4], template_sticker_proof["gif"]),
                           (automatic_rows[4], automatic_sticker_proof["gif"])):
            assert row["message_id"] == proof["message_id"]
            assert row["attachment_id"] == proof["attachment_id"]
            assert len({proof["source_id"], proof["asset_id"], proof["attachment_id"]}) == 3
            source = restored.attachments[proof["source_id"]]
            attachment = restored.attachments[proof["attachment_id"]]
            source_message, = [message for message in restored.conversations[source.conversation_id].messages
                               if message.get("attachment_id") == proof["source_id"]]
            assert attachment.uploader_user_id == "u_alice"
            assert row["document_media"] == source_message["document_media"]
            assert row["document_media"]["kind"] == "animation" and attachment.mime_type == "video/mp4"
            assert b64decode(attachment.content_b64, validate=True) == b64decode(source.content_b64, validate=True)
        for prefix, source_id in (("quick-reply-gif", template_sticker_proof["gif"]["source_id"]),
                                  ("quick-reply-legacy-gif", next(
                                      identifier for identifier, attachment in restored.attachments.items()
                                      if attachment.filename == "legacy-selector.gif"
                                      and attachment.mime_type == "image/gif"))):
            source = restored.attachments[source_id]
            original_body = b64decode(source.content_b64, validate=True)
            assert gif_context_bodies[prefix] == original_body
            assert gif_context_proofs[prefix]["attachment"] != source_id
            assert gif_context_proofs[prefix]["display_name"] == source.filename
        assert gif_context_proofs["quick-reply-gif"]["attachment"] == template_sticker_proof["gif"]["asset_id"]
        assert template_rows[4]["formatting"] == {
            "spans": [{"offset": 0, "length": 3, "tags": "**"}], "blocks": [],
        }
        automatic_gif = automatic_template["messages"][4]["gif"]
        assert automatic_gif["id"] == automatic_sticker_proof["gif"]["asset_id"]
        assert not automatic_gif["saved"] and automatic_gif["document_media"] == automatic_rows[4]["document_media"]
        for row, proof in ((template_rows[5], template_sticker_proof["photo"]),
                           (automatic_rows[5], automatic_sticker_proof["photo"])):
            assert row["message_id"] == proof["message_id"] and row["attachment_id"] == proof["attachment_id"]
            assert proof["asset_id"] != proof["attachment_id"] and not row.get("document_media")
            attachment = restored.attachments[proof["attachment_id"]]
            contents = b64decode(attachment.content_b64, validate=True)
            assert attachment.uploader_user_id == "u_alice" and attachment.mime_type == "image/png"
            assert attachment.filename == proof["filename"] and len(contents) == proof["size_bytes"]
            assert hashlib.sha256(contents).hexdigest() == proof["sha256"]
            assert struct.unpack(">II", contents[16:24]) == (proof["width"], proof["height"]) == (540, 960)
        assert template_rows[5]["formatting"] == {
            "spans": [{"offset": 0, "length": 5, "tags": "**"}], "blocks": [],
        }
        manual_photo_id = template_sticker_proof["photo"]["asset_id"]
        assert manual_photo_id not in owned_media and manual_photo_id not in restored.attachments
        automatic_photo = automatic_template["messages"][5]["photo"]
        assert automatic_photo["id"] == automatic_sticker_proof["photo"]["asset_id"]
        asset = owned_media[automatic_photo["id"]]
        assert asset["kind"] == "photo" and asset["sha256"] == automatic_photo["sha256"]
        assert b64decode(asset["content_b64"], validate=True) == b64decode(
            restored.attachments[automatic_sticker_proof["photo"]["attachment_id"]].content_b64, validate=True,
        )
        for row, proof in ((template_rows[6], template_sticker_proof["file"]),
                           (automatic_rows[6], automatic_sticker_proof["file"])):
            assert row["message_id"] == proof["message_id"] and row["attachment_id"] == proof["attachment_id"]
            assert proof["asset_id"] != proof["attachment_id"]
            assert row["document_media"] == {"kind": "file", "width": 0, "height": 0, "duration_ms": 0}
            attachment = restored.attachments[proof["attachment_id"]]
            contents = b64decode(attachment.content_b64, validate=True)
            assert attachment.filename == proof["filename"] and attachment.mime_type == proof["mime_type"]
            assert len(contents) == proof["size_bytes"] and hashlib.sha256(contents).hexdigest() == proof["sha256"]
            assert contents == bytes((i * 37 + 11) % 256 for i in range(192 * 1024 + 19))
        assert template_rows[6]["formatting"] == {
            "spans": [{"offset": 0, "length": 4, "tags": "**"}], "blocks": [],
        }
        assert template_sticker_proof["file"]["asset_id"] not in owned_media
        assert template_sticker_proof["file"]["asset_id"] not in restored.attachments
        automatic_file = automatic_template["messages"][6]["file"]
        assert automatic_file["id"] == automatic_sticker_proof["file"]["asset_id"]
        private_file = owned_media[automatic_file["id"]]
        assert private_file["kind"] == "file" and private_file["document_media"]["kind"] == "file"
        assert private_file["sha256"] == automatic_file["sha256"]
        assert b64decode(private_file["content_b64"], validate=True) == b64decode(
            restored.attachments[automatic_sticker_proof["file"]["attachment_id"]].content_b64, validate=True,
        )
        assert restored.account_features["u_bob"]["business_hours"] == {
            "enabled": False, "timezone": "UTC", "revision": 2, "week": [{"start": 0, "end": 10080}],
        }
        assert restored.account_features["u_alice"]["business_links"] == {"revision": 2, "links": {}}
        bob_business_links = restored.account_features["u_bob"]["business_links"]
        assert bob_business_links["revision"] == 1
        customer_link, = bob_business_links["links"].values()
        assert customer_link["text"] == "Question from a chat link" and customer_link["clicks"] == 1
        assert restored.account_features["u_alice"]["business_intro"] == {
            "title": "", "description": "", "greeting_icon": "", "revision": 2,
        }
        assert restored.account_features["u_bob"]["business_intro"]["title"] == "Bob's start page"
        assert restored.account_features["u_alice"]["business_location"] == {
            "address": "Desktop Studio\n101 Main Street", "latitude_e6": 0, "longitude_e6": -122123456, "revision": 1,
        }
        assert restored.account_features["u_bob"]["business_location"]["address"] == ""
        assert restored.account_settings["u_alice"]["birthday"] == {
            "date": None, "audience": "nobody", "always": ["u_bob"], "never": [], "revision": 4,
        }
        assert restored.account_settings["u_alice"]["presence_privacy"] == {
            "audience": "nobody", "always": ["u_bob"], "never": [], "revision": 2, "hide_read_time": True,
            "always_group_ids": [], "never_group_ids": [],
        }
        receipt, = [row for row in restored.conversations["conv_alice_bob"].messages
                    if row["text"] == "Desktop private read time fixture" and row["sender_user_id"] == "u_alice"]
        assert receipt["private_read_at_ms"] >= receipt["created_at_ms"]
        forwarded_receipt, = [row for row in restored.conversations["conv_alice_bob"].messages
                              if row["text"] == receipt["text"] and row.get("forwarded_from_name")]
        assert "forwarded_from_sender_user_id" not in forwarded_receipt and "forwarded_from_message_id" not in forwarded_receipt
        assert restored.account_settings["u_alice"]["forward_privacy"]["revision"] == 2
        assert restored.account_settings["u_alice"]["profile_photo_privacy"] == {
            "audience": "nobody", "always": [], "never": [], "revision": 4, "public_avatar_attachment_id": "",
            "always_group_ids": [], "never_group_ids": [],
        }
        privacy_group, = [group for group in restored.conversations.values() if group.title == "Profile privacy group fixture"]
        assert restored.account_settings["u_alice"]["profile_bio_privacy"] == {
            "audience": "nobody", "always": [], "never": [], "revision": 3,
            "always_group_ids": [privacy_group.conversation_id], "never_group_ids": [],
        }
        assert restored.users["u_bob"].bio == "Updated peer bio"
        assert restored.account_settings["u_alice"]["message_privacy"] == {"audience": "everybody", "revision": 2}
        if round_video:
            video_note, = [row for row in restored.conversations["conv_alice_bob"].messages
                           if row["sender_user_id"] == "u_alice"
                           and (attachment := restored.attachments.get(row.get("attachment_id", ""))) is not None
                           and attachment.filename == "video-message.mp4"]
            recording = restored.attachments[video_note["attachment_id"]]
            content = b64decode(recording.content_b64, validate=True)
            assert recording.mime_type == "video/mp4" and len(content) == recording.size_bytes > 16
            assert content[4:8] == b"ftyp"
        assert restored.account_settings["u_alice"]["call_privacy"] == {
            "audience": "nobody", "always": ["u_bob"], "never": [], "revision": 2,
            "always_group_ids": [], "never_group_ids": [],
        }
        report, = [record for record in restored.conversation_reports
                   if record["comment"] == "Report this post from the actual desktop menu"]
        reported_post, = [message for message in joined_fixture.messages if message["text"] == "Broadcast from the owner"]
        assert report["conversation_id"] == joined_fixture.conversation_id and report["reporter_user_id"] == "u_alice"
        assert report["message_ids"] == [reported_post["message_id"]]
        print("[ok ] SQLite reload retained desktop channel edits, posts, departures and verified email")
        print("[ok ] server observed offsets 0/30/60, selected members, and no Close refresh")
        scenarios = 108 + int(native_audio) + int(native_video) + int(native_share) + int(round_video) + int(native_passcode) + int(conference_links) + int(conference_create) + int(conference_share) + int(conference_retry) + int(conference_cancel) + int(conference_receive) + int(conference_incoming) + int(call_admission) + int(call_membership) + int(call_login_ownership) + int(hidden_call_connected) + int(call_replacement) + int(conference_switch) + int(invitation_switch) + int(media_probe_gate) + 2
        print(f"passed {scenarios}/{scenarios} desktop UI workflow scenarios")
        return 0
    finally:
        try:
            proxy_context.close()
        finally:
            server.shutdown()
            server.server_close()
            thread.join(timeout=3)
            relay.shutdown()
            relay.server_close()
            relay_thread.join(timeout=3)


if __name__ == "__main__":
    raise SystemExit(main())

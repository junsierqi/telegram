"""Exercise retained native accounts against an owned durable TCP service."""

from __future__ import annotations

import argparse
import base64
import hashlib
import io
import json
import os
import re
import subprocess
import sys
import threading
import time
import wave
from collections import Counter
from dataclasses import asdict
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.crypto import hash_password
from server.server.protocol import (
    ChatFoldersResponsePayload,
    ErrorCode,
    MessageType,
    ServiceError,
    make_envelope,
)
from server.server.state import ConversationMuteEntry, ConversationRecord, UserRecord


def run_locked_restart_prepare(
    command: list[str], binary: Path, root: Path, env: dict[str, str],
) -> subprocess.CompletedProcess[str]:
    """Terminate only the spawned client after its atomic locked-state proof."""
    assert Path(command[0]).resolve() == binary
    assert Path(command[command.index("--smoke-save-dir") + 1]).resolve() == root
    protected = ROOT / "artifacts/current-worktree-desktop-build/client/src/Release/app_desktop.exe"
    assert binary != protected.resolve(), "Use a separate integration executable for forced restart"
    proof_path = root / "runtime-locked-kill-ready.json"
    assert not proof_path.exists(), "A fresh owned proof directory is required"
    log_path = root / "interaction-prepare.log"
    outcome = {"phase": "prepare", "expected_forced_termination": True,
               "kill_requested": False, "accepted_forced_exit": False,
               "normal_exit_verified": False, "application": str(binary), "evidence": str(root)}
    with log_path.open("w", encoding="utf-8") as output:
        process = subprocess.Popen(
            command, cwd=ROOT, env=env, stdout=output, stderr=subprocess.STDOUT,
            stdin=subprocess.DEVNULL, text=True, encoding="utf-8", errors="replace",
        )
        outcome["pid"] = process.pid
        try:
            deadline = time.monotonic() + 120
            while not proof_path.exists():
                assert process.poll() is None, "Native client exited before locked kill-ready proof"
                if time.monotonic() >= deadline:
                    raise TimeoutError("Native locked kill-ready proof exceeded original120s limit")
                time.sleep(0.01)
            proof = json.loads(proof_path.read_text(encoding="utf-8"))
            assert proof["phase"] == "prepare" and proof["case"] == "account-logout-locked-restart"
            assert type(proof["pid"]) is int and proof["pid"] == process.pid
            assert Path(proof["application_path"]).resolve() == binary
            assert Path(proof["evidence_directory"]).resolve() == root
            assert proof["compiled_qt"] == proof["runtime_qt"] == "6.11.3"
            assert proof["platform"] == "windows" and proof["prelock_saved_count"] == 2
            assert all(proof[key] is True for key in (
                "locked", "alice_retired", "bob_original_binding", "bob_canonical_owner", "toast_hidden",
            ))
            digest = hashlib.sha256((root / "accounts.dat").read_bytes()).hexdigest()
            assert digest == proof["catalogue_before"] == proof["catalogue_after"]
            assert (root / "runtime-inactive-logout-locked.png").stat().st_size > 1000
            assert process.poll() is None, "Owned client stopped before the requested termination"
            process.kill()
            outcome["kill_requested"] = True
            process.wait(timeout=15)
            assert process.returncode is not None and process.returncode != 0
            outcome["accepted_forced_exit"] = True
        finally:
            if process.poll() is None:
                # Failure cleanup is never promoted to an accepted termination.
                outcome["failure_cleanup_kill"] = True
                process.kill()
                process.wait(timeout=15)
            outcome["return_code"] = process.returncode
            (root / "runtime-forced-exit.json").write_text(
                json.dumps(outcome, indent=2) + "\n", encoding="utf-8",
            )
    return subprocess.CompletedProcess(
        command, process.returncode, log_path.read_text(encoding="utf-8", errors="replace"), "",
    )


MEDIA_DRAFT_CASES = (
    "media-draft-policy", "media-draft-policy-legacy",
    "media-draft-policy-cache-failure", "media-draft-policy-legacy-cache-failure",
)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--case", choices=("switch", "badge", "badge-policy", "mentions",
                        "media-draft-policy", "media-draft-policy-legacy",
                        "media-draft-policy-cache-failure", "media-draft-policy-legacy-cache-failure",
                        "admission-secondary", "admission-primary",
                        "read-all", "account-menu",
                        "account-logout", "account-logout-failure", "account-logout-uncertain",
                        "account-logout-lock", "account-logout-locked-restart", "account-logout-reconnect",
                        "account-windows", "account-logout-windows", "inactive-revoke-windows",
                        "inactive-delete-windows", "reset-windows", "reply-close-windows", "quit-drafts",
                        "remote-read", "read-race",
                        "auto-read", "auto-read-retry", "auto-read-switch", "auto-read-archive",
                        "auto-read-visibility", "preferences", "preferences-race", "preferences-archive", "preferences-expiry", "unread-mark", "unread-mark-race", "unread-mark-archive", "unread-mark-empty",
                        "folder-membership", "folder-failure", "folder-conflict", "folder-race",
                        "folder-old-ack", "folder-archive", "folder-locked", "folder-closed",
                        "mute-controls", "mute-failure", "mute-archive", "mute-archive-closed", "mute-legacy", "mute-inherited", "logout", "inactive-revoke",
                        "inactive-delete", "locked-revoke", "reset", "cancel-switch", "cancel-switch-queued", "old-send", "old-send-newer-draft", "archive-old-send", "archive-old-send-same-text", "duplicate-inactive", "startup-adopt-disconnect"), default="switch")
    parser.add_argument("--initial-rules-failure", action="store_true",
                        help="Refuse the first owned Alice rules load, then use the actual retry path.")
    parser.add_argument("--quit-drafts-refused", action="store_true",
                        help="Refuse final ordinary Quit draft saves to verify local cold recovery.")
    parser.add_argument("--draft-presentation", action="store_true",
                        help="Exercise ordinary draft/Edit reconciliation and declared list failure UI fixture.")
    parser.add_argument("--quit-drafts-variant", default="ordinary", choices=(
        "ordinary", "offline", "clear", "locked", "cache-failure", "list-failure", "reply-empty", "reply-blank",
    ))
    parser.add_argument("--quit-reply-cancel", action="store_true")
    parser.add_argument("--quit-reply-cloud-only", action="store_true",
                        help="Archive only owned chat caches before cold restart to prove cloud Reply restoration.")
    parser.add_argument("--quit-archive-draft", action="store_true",
                        help="Use a real Archive list peer distinct from the retained primary composer.")
    parser.add_argument("--archive-before-probe", action="store_true",
                        help="Before-repair durability probe; new initial/routing assertions are after-repair only.")
    parser.add_argument("--legacy-archive-clean", action="store_true",
                        help="Wait for the real primary draft ACK before the declared overlapping Archive send.")
    parser.add_argument("--archive-send-case", default="none", choices=(
        "none", "close", "superseded", "aba", "cold-retry", "cold-committed", "cache-failure", "preserve-cold",
        "preserve-supported", "preserve-upgrade", "preserve-downgrade",
    ))
    parser.add_argument("--quit-entry", default="shortcut", choices=("shortcut", "tray", "qt", "last-window"))
    args = parser.parse_args()
    if args.legacy_archive_clean and args.case != "archive-old-send-same-text":
        parser.error("The clean primary probe requires archive-old-send-same-text")
    reply_variant = args.quit_drafts_variant in ("reply-empty", "reply-blank")
    if (args.quit_reply_cancel or args.quit_reply_cloud_only) and (args.case != "quit-drafts" or not reply_variant):
        parser.error("Reply probes require --case quit-drafts and a reply-empty/reply-blank variant")
    if args.quit_reply_cloud_only and args.quit_drafts_refused:
        parser.error("Cloud-only restoration requires accepted cloud saves")
    if args.quit_archive_draft and (args.case != "quit-drafts" or args.draft_presentation):
        parser.error("Archive draft coverage requires quit-drafts without the primary presentation fixture")
    if args.archive_before_probe and not args.quit_archive_draft:
        parser.error("The before Archive probe requires --quit-archive-draft")
    if args.archive_send_case != "none" and (
        not args.quit_archive_draft or args.quit_drafts_variant != "ordinary"
        or args.quit_entry != "shortcut" or args.archive_before_probe or args.quit_drafts_refused
        or args.quit_reply_cancel or args.quit_reply_cloud_only
    ):
        parser.error("Archive send probes require the ordinary unique Archive shortcut flow")
    old_send_cases = ("old-send", "old-send-newer-draft", "archive-old-send", "archive-old-send-same-text")
    old_send_text = ("Alice private retained draft" if args.case == "archive-old-send-same-text"
                     else "Runtime pending Alice private message")
    if args.quit_drafts_refused and args.case != "quit-drafts":
        parser.error("--quit-drafts-refused requires --case quit-drafts")
    if args.draft_presentation and args.case != "quit-drafts":
        parser.error("--draft-presentation requires --case quit-drafts")
    if (args.quit_drafts_variant != "ordinary" or args.quit_entry != "shortcut") and args.case != "quit-drafts":
        parser.error("Quit variants and entries require --case quit-drafts")
    if args.quit_drafts_variant in ("offline", "clear"):
        args.quit_drafts_refused = True
    if args.quit_drafts_variant == "list-failure" and args.quit_drafts_refused:
        parser.error("Clean cache/list-failure acceptance requires successful prepare saves")
    window_case = args.case in (
        "account-windows", "account-logout-windows", "inactive-revoke-windows",
        "inactive-delete-windows", "reset-windows", "reply-close-windows", "quit-drafts",
    )
    effective_case = args.case.removesuffix("-windows") if window_case else args.case
    if args.initial_rules_failure and args.case != "badge-policy":
        parser.error("--initial-rules-failure requires --case badge-policy")
    root = args.evidence_dir.resolve()
    root.mkdir(parents=True, exist_ok=False)
    binary = args.binary.resolve()
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    database = root / "service.sqlite3"
    app = ServerApplication(db_file=str(database))
    app.state.conversations["runtime_private_alice"] = ConversationRecord(
        conversation_id="runtime_private_alice",
        participant_user_ids=["u_alice"],
        title="Alice private runtime fixture",
        peer_kind="group",
        roles={"u_alice": "owner"},
        messages=[],
    )
    if args.case == "read-all":
        for cid in ("runtime_read_all_muted", "runtime_read_all_mention"):
            app.state.conversations[cid] = ConversationRecord(
                conversation_id=cid, participant_user_ids=["u_alice", "u_bob"],
                title="Muted read-all fixture", peer_kind="group", roles={"u_alice": "owner"},
            )
            key = ("u_alice", cid)
            app.state.conversation_mutes[key] = ConversationMuteEntry(*key, -1)
            app.state.conversation_preference_versions[key] = 1
        app.state.conversations["runtime_private_bob"] = ConversationRecord(
            conversation_id="runtime_private_bob", participant_user_ids=["u_bob"],
            title="Bob empty reminder", peer_kind="group", roles={"u_bob": "owner"},
        )
    if args.case == "mentions":
        app.state.conversations["runtime_mentions"] = ConversationRecord(
            conversation_id="runtime_mentions", participant_user_ids=["u_alice", "u_bob"],
            title="Muted mention group", peer_kind="group", roles={"u_alice": "owner"},
        )
        key = ("u_alice", "runtime_mentions")
        app.state.conversation_mutes[key] = ConversationMuteEntry(*key, -1)
        app.state.conversation_preference_versions[key] = 1
    voice_bytes = io.BytesIO()
    with wave.open(voice_bytes, "wb") as voice:
        voice.setnchannels(1)
        voice.setsampwidth(2)
        voice.setframerate(8000)
        voice.writeframes(b"\0\0" * 1600)
    mention_voice_wav = base64.b64encode(voice_bytes.getvalue()).decode("ascii")
    if args.case == "badge-policy":
        app.notification_rules.update("u_alice", 0, "private", False, [], int(time.time() * 1000))
    if args.case == "mute-legacy":
        key = ("u_alice", "runtime_private_alice")
        app.state.conversation_mutes[key] = ConversationMuteEntry(*key, -2)
        app.state.conversation_preference_versions[key] = 1
    if args.case == "mute-inherited":
        app.notification_rules.update("u_alice", 0, "groups", False, [], int(time.time() * 1000))
        app.chat_folders_service.update("u_alice", 0, [{
            "folder_id": "runtime-unmuted", "name": "Unmuted",
            "categories": ["groups"], "exclude_muted": True,
        }])
    if args.case.startswith("archive-old-send"):
        app.state.archived_conversations.setdefault("u_alice", set()).add("runtime_private_alice")
    scheduled_message_id = ""
    if args.case == "auto-read-archive":
        app.state.archived_conversations.setdefault("u_alice", set()).add("conv_alice_bob")
        app.state.account_settings.setdefault("u_alice", {})["unarchive_policy"] = "none"
    if args.case == "auto-read-visibility":
        scheduled = app.chat_service.send_message(
            conversation_id="conv_alice_bob", sender_user_id="u_bob",
            text="Owned scheduled read exclusion", scheduled_at_ms=int(time.time() * 1000) + 86400000,
        )
        scheduled_message_id = scheduled.message_id
    if args.case.startswith("folder-"):
        seeded, changed = app.chat_folders_service.update("u_alice", 0, [{
            "folder_id": "runtime-folder", "name": "Runtime Pals", "categories": [],
            "included_conversation_ids": ["conv_alice_bob"],
        }])
        assert changed and seeded.revision == 1
    app.state.users["u_bob"].email = "runtime-bob@example.test"
    if args.case.startswith("admission-"):
        # Owned identity fixture; login, end and retry use the production service.
        app.state.users["u_capacity"] = UserRecord(
            user_id="u_capacity", username="runtime_capacity", password_hash=hash_password("capacity_pw"),
            display_name="Capacity User", email="runtime-capacity@example.test",
        )
    if args.case == "account-menu":
        app.state.users["u_alice"].email = "runtime-alice@example.test"
    app.state.save_runtime_state()
    other_alice_credential = ""
    if args.case.startswith("account-logout"):
        # Fixture setup uses the production login dispatcher before transport observation.
        other = app.dispatch({
            **make_envelope(MessageType.LOGIN_REQUEST,
                            correlation_id="owned-other-alice", sequence=1),
            "payload": {
                "username": "alice", "password": "alice_pw", "device_id": "owned-other-alice",
            },
        })
        assert other["type"] == "login_response"
        other_alice_credential = other["payload"]["session_id"]
    dispatch = app.dispatch
    counts: dict[str, Counter] = {}
    mention_read_requests: list[dict] = []
    phase = "prepare"
    event_lock = threading.Lock()
    desktop_credentials: dict[str, str] = {}
    capacity_credentials: list[str] = []
    capacity_operations: list[dict] = []
    restart_rejections: list[dict] = []
    phase_outcomes: list[dict] = []
    window_calls: list[dict] = []
    window_call_id = ""
    window_conferences: list[dict] = []
    conference_release_held = False
    conference_overlap: list[str] = []
    closed_reply_operations: list[dict] = []
    closed_reply_draft_operations: list[dict] = []
    legacy_archive_draft_writes: list[dict] = []
    archive_send_operations: list[dict] = []
    archive_policy_draft_writes: list[dict] = []
    window_secret_audits: list[dict] = []
    quit_cache_early_writes: list[str] = []
    desktop_alice_device = ""
    rejected_duplicate_credential = ""
    stopped = threading.Event()
    remote_failures: list[str] = []
    original_rules_get = app.notification_rules.get
    rules_load_refused = False

    def controlled_rules_get(user_id: str) -> dict:
        nonlocal rules_load_refused
        with event_lock:
            refuse = (args.initial_rules_failure and phase == "prepare"
                      and threading.current_thread() is not threading.main_thread()
                      and user_id == "u_alice" and not rules_load_refused)
            if refuse:
                rules_load_refused = True
        if refuse:
            (root / "runtime-policy-get-refused").write_text("ready", encoding="utf-8")
            raise ServiceError(ErrorCode.UNKNOWN, "Owned initial policy load refusal")
        return original_rules_get(user_id)

    app.notification_rules.get = controlled_rules_get
    original_read_target = ""
    release_read_reply = threading.Event()
    fixture_credentials: set[str] = {other_alice_credential} if other_alice_credential else set()
    logout_operations: list[dict] = []
    read_operations: list[dict] = []
    failure_proof: dict = {}
    flag_ack_released = threading.Event()
    failure_claimed = False
    failed_reads = 0
    folder_failed_once = False
    folder_conflicted_once = False
    original_mark_read = app.chat_service.mark_read

    def controlled_mark_read(*arguments, **options):
        nonlocal failure_claimed, failed_reads
        eligible = (args.case == "auto-read-retry" and phase == "prepare"
                    and options.get("reader_user_id") == "u_alice"
                    and options.get("conversation_id") == "conv_alice_bob"
                    and (root / "runtime-auto-read-arm").exists())
        with event_lock:
            claimed = eligible and not failure_claimed
            if claimed:
                failure_claimed = True
        if not claimed:
            return original_mark_read(*arguments, **options)
        peer = app.state.conversations["conv_alice_bob"]
        before_markers = dict(peer.read_markers)
        before = app.chat_service.conversation_unread_state("conv_alice_bob", "u_alice")
        thread = threading.get_ident()
        save = app.state.save_runtime_state
        triggered = False

        def refuse_owned_write(*save_arguments, **save_options):
            nonlocal triggered, failed_reads
            if threading.get_ident() == thread and not triggered:
                triggered = True
                failed_reads += 1
                raise OSError("Owned automatic-read durable-write interruption")
            return save(*save_arguments, **save_options)

        with patch.object(app.state, "save_runtime_state", refuse_owned_write):
            try:
                return original_mark_read(*arguments, **options)
            finally:
                if triggered:
                    after = app.chat_service.conversation_unread_state("conv_alice_bob", "u_alice")
                    assert peer.read_markers == before_markers and before == after
                    failure_proof.update({
                        "before_marker": before.last_read_message_id, "after_marker": after.last_read_message_id,
                        "before_count": before.unread_count, "after_count": after.unread_count,
                        "before_version": before.version, "after_version": after.version,
                    })
                    (root / "runtime-auto-read-failed").write_text("ready", encoding="utf-8")

    app.chat_service.mark_read = controlled_mark_read

    original_folder_update = app.chat_folders_service.update

    def controlled_folder_update(
        user_id: str, revision: int, proposed: list[dict],
    ) -> tuple[ChatFoldersResponsePayload, bool]:
        nonlocal folder_failed_once
        with event_lock:
            claimed = (args.case == "folder-failure" and phase == "prepare"
                       and user_id == "u_alice" and not folder_failed_once
                       and (root / "runtime-folder-arm").exists())
            if claimed:
                folder_failed_once = True
        if not claimed:
            return original_folder_update(user_id, revision, proposed)
        before = asdict(app.chat_folders_service.get(user_id))
        thread_id = threading.get_ident()
        save = app.state.save_runtime_state
        triggered = False

        def refuse_owned_save(*arguments: object, **options: object) -> None:
            nonlocal triggered
            if threading.get_ident() == thread_id and not triggered:
                triggered = True
                raise OSError("Owned folder menu durable-save interruption")
            return save(*arguments, **options)

        with patch.object(app.state, "save_runtime_state", refuse_owned_save):
            try:
                return original_folder_update(user_id, revision, proposed)
            finally:
                if triggered:
                    after = asdict(app.chat_folders_service.get(user_id))
                    assert after == before, "Refused folder menu save advanced accepted state"
                    (root / "runtime-folder-failure.json").write_text(
                        json.dumps({"before": before, "after": after}, indent=2) + "\n", encoding="utf-8")
                    (root / "runtime-folder-failed").write_text("ready", encoding="utf-8")

    app.chat_folders_service.update = controlled_folder_update

    mute_failed_once = False
    original_mute = app.block_mute_service.set_mute

    def controlled_mute(user_id: str, conversation_id: str, muted_until_ms: int) -> int:
        nonlocal mute_failed_once
        with event_lock:
            claimed = (args.case == "mute-failure" and phase == "prepare" and not mute_failed_once
                       and user_id == "u_alice" and conversation_id == "runtime_private_alice"
                       and (root / "runtime-mute-arm").exists())
            if claimed:
                mute_failed_once = True
        if not claimed:
            return original_mute(user_id, conversation_id, muted_until_ms)
        key = (user_id, conversation_id)
        before = {"muted_until_ms": app.block_mute_service.get_mute(*key),
                  "preference_version": app.state.conversation_preference_versions.get(key, 0)}
        thread_id = threading.get_ident()
        save = app.state.save_runtime_state
        triggered = False

        def refuse_owned_save(*arguments: object, **options: object) -> None:
            nonlocal triggered
            if threading.get_ident() == thread_id and not triggered:
                triggered = True
                raise OSError("Owned clicked-peer mute durable-save interruption")
            return save(*arguments, **options)

        with patch.object(app.state, "save_runtime_state", refuse_owned_save):
            try:
                return original_mute(user_id, conversation_id, muted_until_ms)
            finally:
                if triggered:
                    after = {"muted_until_ms": app.block_mute_service.get_mute(*key),
                             "preference_version": app.state.conversation_preference_versions.get(key, 0)}
                    assert before == after, "Refused actual mute save advanced accepted state"
                    (root / "runtime-mute-failure.json").write_text(
                        json.dumps({"before": before, "after": after}, indent=2) + "\n", encoding="utf-8")
                    (root / "runtime-mute-failed").write_text("ready", encoding="utf-8")

    app.block_mute_service.set_mute = controlled_mute

    def remote_folder_update() -> None:
        with Peer(server.server_address) as controller:
            controller.login("alice")
            assert controller.credential not in desktop_credentials.values()
            fixture_credentials.add(controller.credential)
            current = controller.request(MessageType.CHAT_FOLDERS_GET_REQUEST, {})["payload"]
            assert len(current["folders"]) == 1
            proposed = [dict(current["folders"][0])]
            proposed[0]["name"] = "Remote pals"
            proposed[0]["included_conversation_ids"] = ["conv_alice_bob"]
            response = controller.request(MessageType.CHAT_FOLDERS_UPDATE_REQUEST, {
                "expected_revision": current["revision"], "folders": proposed,
            })
            assert response["type"] == "chat_folders_response"
            assert response["payload"]["revision"] == current["revision"] + 1
            (root / "runtime-folder-controller.json").write_text(
                json.dumps(response["payload"], indent=2) + "\n", encoding="utf-8")
            ended = controller.request(MessageType.SESSION_END_REQUEST, {})
            assert ended["type"] == "session_end_response"

    media_operations: list[dict] = []

    def observed(message: dict, **options) -> dict:
        nonlocal desktop_alice_device, rejected_duplicate_credential, original_read_target
        nonlocal folder_conflicted_once
        nonlocal window_call_id
        nonlocal conference_release_held
        media_case = args.case in MEDIA_DRAFT_CASES
        media_complete = media_case and message.get("type") in (
            "attachment_upload_complete_request", "attachment_upload_complete_once_request",
        )
        media_before = app.drafts_service.get("u_alice", "runtime_private_alice") if media_complete else None
        policy_send = (args.archive_send_case != "none"
                       and message.get("type") in ("message_send", "message_send_formatted")
                       and message.get("payload", {}).get("text") == "Runtime Archive bound Reply")
        policy_draft_before = app.drafts_service.get("u_alice", "runtime_private_alice") if policy_send else None
        if (args.archive_send_case in ("preserve-supported", "preserve-downgrade")
                and message.get("type") in ("draft_save_request", "formatted_draft_save_request")
                and message.get("actor_user_id") == "u_alice"
                and message.get("payload", {}).get("conversation_id") == "runtime_private_alice"
                and archive_send_operations and not (root / "runtime-archive-send-settled").exists()):
            archive_policy_draft_writes.append({"phase": phase, "type": message["type"]})
        conference_operation = (args.case == "account-windows" and phase == "prepare"
                                and message.get("type") in (
                                    "conference_create_request", "conference_leave_request",
                                ))
        if (args.case == "account-windows" and phase == "prepare"
                and (root / "runtime-conference-release-entered").exists()
                and not (root / "runtime-conference-release-continue").exists()
                and message.get("actor_user_id") == "u_bob"
                and message.get("type") in (
                    "call_invite_request", "conference_create_request", "session_end_request",
                )):
            with event_lock:
                conference_overlap.append(message["type"])
        with event_lock:
            hold_conference_release = (
                conference_operation and message["type"] == "conference_leave_request"
                and message.get("actor_user_id") == "u_alice" and not conference_release_held
                and (root / "runtime-conference-release-arm").exists()
            )
            if hold_conference_release:
                conference_release_held = True
        if hold_conference_release:
            actor = message["actor_user_id"]
            conference_id = message["payload"]["conference_id"]
            assert message.get("session_id") == desktop_credentials[actor]
            assert app.conference_service.member_session_active(
                conference_id, actor, desktop_credentials[actor],
            ), "The delayed cleanup did not own a real active membership"
            (root / "runtime-conference-release-entered").write_text("ready", encoding="utf-8")
            deadline = time.monotonic() + 2.5
            while not (root / "runtime-conference-release-continue").exists():
                if stopped.wait(0.005):
                    break
                if time.monotonic() > deadline:
                    raise TimeoutError("Native conference close did not release its real cleanup")
            assert (root / "runtime-conference-release-continue").exists()
            assert (root / "runtime-conference-release-checked").exists()
        capacity_end = (args.case.startswith("admission-")
                        and message.get("type") == "session_end_request"
                        and message.get("session_id") in capacity_credentials)
        capacity_present = message.get("session_id") in app.state.sessions if capacity_end else False
        blocked = [name for name in ("hidden", "scroll", "minimized", "locked", "scheduled")
                   if (root / f"runtime-auto-{name}-arm").exists()
                   and not (root / f"runtime-auto-{name}-release").exists()]
        with event_lock:
            conflict = (args.case == "folder-conflict" and phase == "prepare" and not folder_conflicted_once
                        and message.get("type") == "chat_folders_update_request"
                        and message.get("session_id") == desktop_credentials.get("u_alice")
                        and (root / "runtime-folder-arm").exists())
            if conflict:
                folder_conflicted_once = True
        if conflict:
            # A real other device commits after the menu snapshot and before the
            # original desktop request is dispatched. No response is fabricated.
            remote_folder_update()
            (root / "runtime-folder-conflicted").write_text("ready", encoding="utf-8")
        if (args.case == "mute-archive-closed" and phase == "prepare"
                and message.get("type") == "notification_rules_get_request"
                and message.get("session_id") == desktop_credentials.get("u_alice")
                and (root / "runtime-mute-reply-held").exists()
                and not (root / "runtime-mute-closed-accepted.png").exists()):
            (root / "runtime-mute-unexpected-refetch").write_text("observed", encoding="utf-8")
        target_logout = (args.case.startswith("account-logout") and phase == "prepare"
                         and message.get("type") == "session_end_request"
                         and message.get("session_id") == desktop_credentials.get("u_alice"))
        target_present_before = (message.get("session_id") in app.state.sessions
                                 if target_logout else False)
        refused_logout = (target_logout and args.case == "account-logout-failure"
                          and (root / "runtime-inactive-logout-reject-arm").exists()
                          and not (root / "runtime-inactive-logout-allow").exists())
        if (args.quit_drafts_variant == "cache-failure"
                and message.get("type") in ("draft_save_request", "formatted_draft_save_request")
                and message.get("actor_user_id") == "u_bob"
                and message.get("payload", {}).get("text") == "Bob immediate application Quit draft"
                and (root / "runtime-quit-cache-blocked").exists()
                and not (root / "runtime-quit-cache-recovered").exists()):
            quit_cache_early_writes.append("bob_final_draft_before_local_recovery")
        refused_quit_draft = (
            args.quit_drafts_refused and message.get("type") in (
                "draft_save_request", "formatted_draft_save_request",
            ) and message.get("payload", {}).get("text") in (
                "Alice immediate application Quit draft", "Bob immediate application Quit draft",
            ) and (root / "runtime-quit-drafts-armed").exists()
            and not (root / "runtime-quit-drafts-restored").exists()
        )
        if (args.quit_drafts_variant in ("clear", "reply-empty", "reply-blank") and args.quit_drafts_refused
                and message.get("type") in ("draft_save_request", "formatted_draft_save_request")
                and message.get("actor_user_id") == "u_alice"
                and message.get("payload", {}).get("conversation_id") == "runtime_private_alice"
                and not message.get("payload", {}).get("text", "").strip()
                and (root / "runtime-quit-drafts-armed").exists()
                and not (root / "runtime-quit-drafts-restored").exists()):
            refused_quit_draft = True
        refused_draft_list = (args.quit_drafts_variant == "list-failure" and phase == "restart"
                              and message.get("type") == "draft_list_request")
        refused_presentation_draft = (
            args.draft_presentation and message.get("type") in (
                "draft_save_request", "formatted_draft_save_request",
            ) and message.get("payload", {}).get("text") == "Runtime dirty ordinary presentation draft"
        )
        if refused_draft_list:
            assert message.get("session_id") == desktop_credentials[message["actor_user_id"]]
            response = app._error_response(
                correlation_id=message.get("correlation_id", ""),
                session_id=message["session_id"], actor_user_id=message["actor_user_id"],
                message=ServiceError(ErrorCode.UNKNOWN, "Owned cold draft list refusal"),
            )
            (root / "runtime-cold-draft-list-refused").write_text("ready", encoding="utf-8")
        elif refused_quit_draft or refused_presentation_draft:
            response = app._error_response(
                correlation_id=message.get("correlation_id", ""),
                session_id=message["session_id"],
                actor_user_id=message.get("actor_user_id", ""),
                message=ServiceError(ErrorCode.UNKNOWN, "Owned Quit draft save refusal"),
            )
            marker = ("runtime-presentation-save-refused" if refused_presentation_draft
                      else "runtime-quit-draft-save-refused")
            (root / marker).write_text("ready", encoding="utf-8")
        elif refused_logout:
            response = app._error_response(
                correlation_id=message.get("correlation_id", ""),
                session_id=message["session_id"], actor_user_id="u_alice",
                message=ServiceError(ErrorCode.UNKNOWN, "Owned inactive logout refusal"),
            )
        else:
            legacy_primary_before = (
                app.drafts_service.get("u_alice", "runtime_private_alice")
                if args.legacy_archive_clean and message.get("type") == "message_send"
                and message.get("payload", {}).get("text") == old_send_text else None
            )
            response = dispatch(message, **options)
        if response.get("type") == "account_features_response":
            if args.case.startswith("media-draft-policy-legacy"):
                response["payload"].pop("media_send_clear_draft_supported", None)
                response["payload"].pop("media_send_once_supported", None)
            legacy_policy = args.legacy_archive_clean or args.archive_send_case == "preserve-cold"
            legacy_policy = legacy_policy or args.archive_send_case == "preserve-upgrade" and phase == "prepare"
            downgraded_policy = (args.archive_send_case == "preserve-downgrade" and phase == "restart"
                                 and not (root / "runtime-archive-policy-release").exists())
            if legacy_policy or downgraded_policy:
                response["payload"].pop("text_send_clear_draft_supported", None)
        if media_case and message.get("type") in (
            "attachment_upload_init_request", "attachment_upload_init_configured_request",
            "attachment_upload_init_once_request",
        ):
            payload = message["payload"]
            assert payload["filename"] == "draft-policy.txt"
            assert response["type"] == "attachment_upload_init_response", response
            media_operations.append({"type": message["type"], "payload": payload})
            (root / "runtime-media-init-entered").write_text("ready", encoding="utf-8")
            deadline = time.monotonic() + 4
            while not (root / "runtime-media-init-release").exists():
                if stopped.wait(.005) or time.monotonic() > deadline:
                    raise TimeoutError("Native media timing fixture was not released")
            # An actual second device confirms the newer native input while the
            # original upload-init reply is held. No service result is fabricated.
            with Peer(server.server_address) as controller:
                controller.login("alice")
                current = app.drafts_service.get("u_alice", "runtime_private_alice")
                assert current and current.reply_to_message_id
                saved = controller.request(MessageType.FORMATTED_DRAFT_SAVE_REQUEST, {
                    "conversation_id": "runtime_private_alice",
                    "text": "Native newer draft during media upload",
                    "reply_to_message_id": current.reply_to_message_id,
                    "formatting": {"spans": [], "blocks": []},
                })
                assert saved["type"] == "draft_save_response", saved
                media_operations.append({"type": "confirmed_newer_draft_during_upload",
                                         "draft": asdict(app.drafts_service.get("u_alice", "runtime_private_alice"))})
                assert controller.request(MessageType.SESSION_END_REQUEST, {})["type"] == "session_end_response"
        if media_complete:
            after = app.drafts_service.get("u_alice", "runtime_private_alice")
            media_operations.append({"type": message["type"], "response_type": response["type"],
                                     "before": asdict(media_before) if media_before else None,
                                     "after": asdict(after) if after else None})
            assert media_before == after and after and after.text == "Native newer draft during media upload"
        if (args.archive_send_case != "none" and message.get("type") in ("message_send", "message_send_formatted")
                and message.get("payload", {}).get("text") == "Runtime Archive bound Reply"):
            assert message.get("session_id") == desktop_credentials["u_alice"]
            with event_lock:
                archive_send_operations.append({
                    "phase": phase, "request_id": message["payload"]["request_id"],
                    "response_type": response["type"], "replayed": response.get("payload", {}).get("replayed"),
                    "clear_draft": message["payload"].get("clear_draft", True),
                    "draft_before": asdict(policy_draft_before) if policy_draft_before else None,
                    "draft_after": asdict(app.drafts_service.get("u_alice", "runtime_private_alice"))
                    if app.drafts_service.get("u_alice", "runtime_private_alice") else None,
                    "while_cache_blocked": (root / "runtime-archive-cache-blocked").exists()
                    and not (root / "runtime-archive-cache-recovered").exists(),
                })
        if (args.legacy_archive_clean and message.get("type") in (
                "draft_save_request", "formatted_draft_save_request",
            ) and message.get("actor_user_id") == "u_alice"
                and message.get("payload", {}).get("conversation_id") == "runtime_private_alice"
                and message["payload"].get("text") == "Alice private retained draft"):
            assert response["type"] == "draft_save_response"
            snapshot = ServerApplication(db_file=str(database))
            persisted = snapshot.drafts_service.get("u_alice", "runtime_private_alice")
            assert persisted and persisted.text == "Alice private retained draft"
            with event_lock:
                legacy_archive_draft_writes.append({
                    "after_send_clear": (root / "legacy-archive-service-clear.json").exists(),
                    "response_type": response["type"], "fresh_sqlite_text": persisted.text,
                })
                (root / "legacy-archive-draft-writes.json").write_text(
                    json.dumps(legacy_archive_draft_writes, indent=2) + "\n", encoding="utf-8",
                )
        if (args.case == "reply-close-windows" and message.get("type") in (
                "draft_save_request", "formatted_draft_save_request",
            ) and message.get("actor_user_id") == "u_alice"
                and message.get("payload", {}).get("conversation_id") == "runtime_private_alice"):
            assert message.get("session_id") == desktop_credentials["u_alice"]
            assert response["type"] == "draft_save_response", response.get("type")
            with event_lock:
                closed_reply_draft_operations.append({
                    "text": message["payload"].get("text", ""),
                    "reply_to_message_id": message["payload"].get("reply_to_message_id", ""),
                    "after_final_close": (root / "runtime-reply-final-close").exists(),
                    "owned_credential": True, "response_type": response["type"],
                })
        if (args.case == "reply-close-windows" and message.get("type") == "message_send"
                and message.get("payload", {}).get("text", "").startswith("Runtime closed Reply ")):
            payload = message["payload"]
            assert message.get("actor_user_id") == "u_alice"
            assert message.get("session_id") == desktop_credentials["u_alice"]
            assert payload["conversation_id"] == "runtime_private_alice" and payload.get("request_id")
            assert response["type"] == "message_deliver", response.get("type")
            delivered = response["payload"]
            assert delivered["sender_user_id"] == "u_alice" and delivered["text"] == payload["text"]
            assert delivered.get("reply_to_message_id", "") == payload.get("reply_to_message_id", "")
            with event_lock:
                closed_reply_operations.append({
                    "text": payload["text"], "request_id": payload["request_id"],
                    "message_id": delivered["message_id"],
                    "reply_to_message_id": delivered.get("reply_to_message_id", ""),
                    "actor": "u_alice", "owned_credential": True,
                })
        if conference_operation:
            actor = message["actor_user_id"]
            assert message.get("session_id") == desktop_credentials[actor]
            assert response["type"] == "conference_state", response.get("type")
            conference_id = response["payload"]["conference_id"]
            active_member = app.conference_service.member_session_active(
                conference_id, actor, desktop_credentials[actor],
            )
            assert active_member == (message["type"] == "conference_create_request")
            with event_lock:
                window_conferences.append({
                    "operation": message["type"], "actor": actor, "conference_id": conference_id,
                    "owned_credential": True, "active_after": active_member,
                    "held_real_cleanup": hold_conference_release,
                })
            if hold_conference_release:
                (root / "runtime-conference-release-done").write_text("ready", encoding="utf-8")
        if args.case == "account-windows" and phase == "prepare" and message.get("type") in (
            "call_invite_request", "call_decline_request",
        ):
            operation = message["type"]
            payload = response.get("payload", {})
            actor = message.get("actor_user_id", "")
            assert response["type"] == "call_state", response.get("type")
            assert payload["caller_user_id"] == "u_alice" and payload["callee_user_id"] == "u_bob"
            assert message.get("session_id") == desktop_credentials[actor]
            with event_lock:
                assert not window_call_id or window_call_id == payload["call_id"]
                window_call_id = payload["call_id"]
                window_calls.append({
                    "operation": operation, "actor": actor, "owned_credential": True,
                    "state": payload["state"], "detail": payload.get("detail", ""),
                })
            if operation == "call_decline_request":
                assert actor == "u_bob" and message["payload"]["reason"] == "busy"
                assert payload["state"] == "declined" and payload.get("detail") == "busy_by_callee"
                (root / "runtime-windows-busy-declined").write_text("ready", encoding="utf-8")
        if (target_logout and args.case == "account-logout-uncertain"
                and response.get("type") == "session_end_response"
                and not (root / "runtime-inactive-logout-uncertain-replied").exists()):
            # A real end committed. Only its reply is made uncertain; the retry
            # must observe the actual authoritative invalid_session response.
            response["type"] = "error"
            response["payload"] = {"code": "unknown", "message": "Owned uncertain logout reply"}
            (root / "runtime-inactive-logout-uncertain-replied").write_text(
                "ready", encoding="utf-8"
            )
        hold_logout = (target_logout and (
            (args.case in ("account-logout", "account-logout-lock", "account-logout-locked-restart")
             and response.get("type") == "session_end_response")
            or (refused_logout and sum(row["refusal_fixture"] for row in logout_operations) == 2)
        ))
        if (hold_logout
                and not (root / "runtime-inactive-logout-held").exists()):
            (root / "runtime-inactive-logout-held").write_text("ready", encoding="utf-8")
            deadline = time.monotonic() + 2.5
            while not (root / "runtime-inactive-logout-release").exists():
                if stopped.wait(.005):
                    break
                if time.monotonic() > deadline:
                    raise TimeoutError(
                        "Native did not release the owned logout reply after observing pending UI"
                    )
            assert (root / "runtime-inactive-logout-release").exists()
        if target_logout:
            with event_lock:
                logout_operations.append({
                    "after_cancel": (root / "runtime-inactive-logout-cancelled").exists(),
                    "actor": message.get("actor_user_id"), "refusal_fixture": refused_logout,
                    "present_before": target_present_before,
                    "present_after": message["session_id"] in app.state.sessions,
                    "response_type": response.get("type"),
                    "response_code": response.get("payload", {}).get("code", ""),
                })
        if (args.case == "account-menu" and phase == "prepare"
                and message.get("type") == "profile_get_request"
                and message.get("session_id") == desktop_credentials.get("u_alice")):
            if ((root / "runtime-account-copy-invalid-arm").exists()
                    and not (root / "runtime-account-copy-invalid-replied").exists()):
                # Fixture-only malformed identity after the real authenticated read.
                assert response["type"] == "profile_response"
                response["payload"]["user_id"] = "u_foreign"
                (root / "runtime-account-copy-invalid-replied").write_text("ready", encoding="utf-8")
            elif ((root / "runtime-account-copy-empty-arm").exists()
                    and not (root / "runtime-account-copy-empty-replied").exists()):
                assert response["type"] == "profile_response"
                response["payload"]["email"] = ""
                (root / "runtime-account-copy-empty-replied").write_text("ready", encoding="utf-8")
            elif ((root / "runtime-account-copy-lock-arm").exists()
                    and not (root / "runtime-account-copy-held").exists()):
                assert response["type"] == "profile_response"
                (root / "runtime-account-copy-held").write_text("ready", encoding="utf-8")
                deadline = time.monotonic() + 2.5
                while not (root / "runtime-account-copy-release").exists():
                    if stopped.wait(.005):
                        break
                    if time.monotonic() > deadline:
                        raise TimeoutError("Native did not release the email reply after locking")
                assert (root / "runtime-account-copy-release").exists()
        if (args.case == "mute-archive-closed" and phase == "prepare"
                and message.get("type") == "notification_rules_update_request"
                and message.get("session_id") == desktop_credentials.get("u_alice")
                and (root / "runtime-mute-reply-arm").exists()
                and not (root / "runtime-mute-reply-held").exists()):
            assert response["type"] == "notification_rules_response"
            assert response["payload"]["revision"] == 1
            (root / "runtime-mute-reply-held").write_text("ready", encoding="utf-8")
            deadline = time.monotonic() + 2.5
            while not (root / "runtime-mute-reply-release").exists():
                if stopped.wait(.005):
                    break
                if time.monotonic() > deadline:
                    raise TimeoutError("Native did not release the actual closed-Archive mute reply")
            assert (root / "runtime-mute-reply-release").exists()
        if (args.case in ("folder-race", "folder-old-ack", "folder-locked", "folder-closed") and phase == "prepare"
                and message.get("type") == "chat_folders_update_request"
                and message.get("session_id") == desktop_credentials.get("u_alice")
                and (root / "runtime-folder-arm").exists()
                and not (root / "runtime-folder-reply-held").exists()):
            assert response["type"] == "chat_folders_response" and response["payload"]["revision"] == 2
            (root / "runtime-folder-reply-held").write_text("ready", encoding="utf-8")
            deadline = time.monotonic() + 2.5
            while not (root / "runtime-folder-reply-release").exists():
                if stopped.wait(.005):
                    break
                if time.monotonic() > deadline:
                    raise TimeoutError("Native did not release the actual folder menu ACK")
            assert (root / "runtime-folder-reply-release").exists()
            flag_ack_released.set()
        if message.get("type") == "message_read":
            with event_lock:
                read_operations.append({
                    "actor": message.get("actor_user_id", ""),
                    "conversation_id": message.get("payload", {}).get("conversation_id", ""),
                    "message_id": message.get("payload", {}).get("message_id", ""),
                    "success": response.get("type") == "message_read_update",
                    "unseen_contexts": blocked,
                    "after_account_read_all": args.case == "read-all"
                    and (root / "runtime-account-read-all-complete").exists(),
                    "manual_bulk": phase == "prepare" and (root / "runtime-unread-bulk-arm").exists()
                    and not (root / "runtime-unread-bulk-done").exists(),
                })
        if (args.case == "unread-mark-race" and phase == "prepare"
                and message.get("type") == "conversation_unread_mark_update_request"
                and message.get("session_id") == desktop_credentials.get("u_bob")
                and message.get("payload", {}).get("unread_mark") is True
                and (root / "runtime-unread-arm").exists()
                and not (root / "runtime-unread-reply-held").exists()):
            assert response["type"] == "conversation_unread_mark_update_response"
            assert response["preferences_state"]["unread_mark"]
            (root / "runtime-unread-reply-held").write_text("ready", encoding="utf-8")
            deadline = time.monotonic() + 2.5
            while not (root / "runtime-unread-reply-release").exists():
                if stopped.wait(.005):
                    break
                if time.monotonic() > deadline:
                    raise TimeoutError("Native did not release actual manual mark ACK after switching")
            assert (root / "runtime-unread-reply-release").exists()
            flag_ack_released.set()
        if (args.case == "preferences-race" and phase == "prepare"
                and message.get("type") == "conversation_pin_toggle_request"
                and message.get("session_id") == desktop_credentials.get("u_bob")
                and (root / "runtime-preferences-arm").exists()
                and not (root / "runtime-preferences-reply-held").exists()):
            assert response["type"] == "conversation_pin_toggle_response"
            assert response["preferences_state"]["pinned"]
            (root / "runtime-preferences-reply-held").write_text("ready", encoding="utf-8")
            deadline = time.monotonic() + 2.5
            while not (root / "runtime-preferences-reply-release").exists():
                if stopped.wait(.005):
                    break
                if time.monotonic() > deadline:
                    raise TimeoutError("Native did not release the real menu flag ACK after switching")
            assert (root / "runtime-preferences-reply-release").exists()
            flag_ack_released.set()
        if (args.case == "auto-read-switch" and phase == "prepare"
                and message.get("type") == "message_read" and message.get("actor_user_id") == "u_alice"
                and (root / "runtime-auto-read-arm").exists()
                and not (root / "runtime-auto-reply-held").exists()):
            assert response["type"] == "message_read_update" and response["unread_state"]["unread_count"] == 0
            (root / "runtime-auto-reply-held").write_text("ready", encoding="utf-8")
            deadline = time.monotonic() + 2.5
            while not (root / "runtime-auto-reply-release").exists():
                if stopped.wait(.005):
                    break
                if time.monotonic() > deadline:
                    raise TimeoutError("Native did not release the real automatic-read reply after account switch")
        if (message.get("type") == "message_send"
                and message.get("payload", {}).get("text") == "Runtime native Bob message"
                and response.get("type") == "message_deliver"):
            original_read_target = response["payload"]["message_id"]
        if (args.case == "read-race" and phase == "prepare"
                and message.get("type") == "message_read" and message.get("actor_user_id") == "u_alice"
                and (root / "runtime-read-arm").exists()
                and not (root / "runtime-read-reply-held").exists()):
            assert response["type"] == "message_read_update" and response["unread_state"]["unread_count"] == 0
            (root / "runtime-read-reply-held").write_text("ready", encoding="utf-8")
            assert release_read_reply.wait(2.5), "Newer delivery did not release the original read response"
        if (args.case in ("cancel-switch", "cancel-switch-queued") and message.get("type") == "profile_get_request"
                and message.get("actor_user_id") == "u_alice"
                and (root / "runtime-cancel-arm").exists()
                and not (root / "runtime-cancel-entered").exists()):
            # Timing only: keep the real authorized profile response intact.
            (root / "runtime-cancel-entered").write_text("ready", encoding="utf-8")
            deadline = time.monotonic() + 2.5
            while not (root / "runtime-cancel-release").exists():
                if stopped.wait(0.005):
                    break
                if time.monotonic() > deadline:
                    raise TimeoutError("Native cancellation did not release its real profile response")
        if (args.case in old_send_cases and message.get("type") == "message_send"
                and message.get("payload", {}).get("text") == old_send_text):
            if args.legacy_archive_clean:
                assert legacy_primary_before and legacy_primary_before.text == "Alice private retained draft"
                snapshot = ServerApplication(db_file=str(database))
                assert snapshot.drafts_service.get("u_alice", "runtime_private_alice") is None
                assert response["type"] == "message_deliver"
                (root / "legacy-archive-service-clear.json").write_text(json.dumps({
                    "before_text": legacy_primary_before.text, "after_text": None,
                    "fresh_sqlite_reload": True, "response_type": response["type"],
                    "request_id": message["payload"]["request_id"],
                }, indent=2) + "\n", encoding="utf-8")
            (root / "runtime-old-send-entered").write_text("ready", encoding="utf-8")
            deadline = time.monotonic() + 2.5
            while not (root / "runtime-old-send-release").exists():
                if stopped.wait(0.005):
                    break
                if time.monotonic() > deadline:
                    raise TimeoutError("Native replacement did not release the persisted old send")
        if (args.case == "account-windows" and phase == "prepare" and message.get("type") == "message_send"
                and message.get("payload", {}).get("text") == "Runtime window delayed Alice message"):
            assert message.get("actor_user_id") == "u_alice"
            assert message.get("session_id") == desktop_credentials["u_alice"]
            (root / "runtime-window-send-entered").write_text("ready", encoding="utf-8")
            deadline = time.monotonic() + 2.5
            while not (root / "runtime-window-send-release").exists():
                if stopped.wait(0.005):
                    break
                if time.monotonic() > deadline:
                    raise TimeoutError("Closing the native primary did not release its real committed send")
            assert (root / "runtime-window-send-release").exists()
        if (args.case == "startup-adopt-disconnect" and phase == "restart"
                and message.get("type") == "draft_list_request" and message.get("actor_user_id") == "u_alice"
                and not (root / "runtime-adoption-drafts-held").exists()):
            (root / "runtime-adoption-drafts-held").write_text("ready", encoding="utf-8")
            deadline = time.monotonic() + 2.5
            while not (root / "runtime-adoption-drafts-release").exists():
                if stopped.wait(0.005):
                    break
                if time.monotonic() > deadline:
                    raise TimeoutError("Native adoption fixture did not release real drafts response")
        if (args.case == "startup-adopt-disconnect" and phase == "restart"
                and message.get("type") == "message_send"
                and message.get("payload", {}).get("text") == "Runtime buffered adoption disconnect"):
            (root / "runtime-adoption-message-persisted").write_text("ready", encoding="utf-8")
        if ((args.case == "switch" or args.case.startswith(("preferences", "unread-mark", "folder-", "mute-", "badge-policy")))
                and phase == "restart" and message.get("type") == "session_info_request"
                and message.get("actor_user_id") == "u_alice"):
            (root / "runtime-startup-resume-held").write_text("ready", encoding="utf-8")
            deadline = time.monotonic() + 2.5
            while not (root / "runtime-startup-resume-release").exists():
                if stopped.wait(0.005):
                    break
                if time.monotonic() > deadline:
                    raise TimeoutError("Native foreground handoff did not release real saved resume")
        with event_lock:
            counts.setdefault(phase, Counter())[message.get("type", "")] += 1
            if message.get("type") == "message_mentions_read_request":
                mention_read_requests.append({
                    "actor": message.get("actor_user_id", ""),
                    "conversation_id": message.get("payload", {}).get("conversation_id", ""),
                    "message_ids": list(message.get("payload", {}).get("message_ids", [])),
                })
            if message.get("type") == "session_info_request":
                actor = message.get("actor_user_id", "")
                counts[phase]["session_info_request:" + actor] += 1
                if (args.case == "account-logout-locked-restart" and phase == "restart"
                        and message.get("session_id") == desktop_credentials.get("u_alice")):
                    restart_rejections.append({
                        "matched_captured_credential": True,
                        "actor_claim": actor, "response_type": response.get("type", ""),
                        "response_code": response.get("payload", {}).get("code", ""),
                        "credential_present": message["session_id"] in app.state.sessions,
                    })
            if (message.get("type") == "login_request" and response.get("type") == "login_response"
                    and message.get("payload", {}).get("device_id") == "connection-fixture-alice"):
                fixture_credentials.add(response["payload"]["session_id"])
            if (message.get("type") == "login_request" and response.get("type") == "login_response"
                    and message.get("payload", {}).get("device_id") != "connection-fixture-alice"):
                identity = response["payload"]
                if args.case == "duplicate-inactive" and identity["user_id"] in desktop_credentials:
                    rejected_duplicate_credential = identity["session_id"]
                desktop_credentials.setdefault(identity["user_id"], identity["session_id"])
                if args.case.startswith("admission-") and identity["user_id"] == "u_capacity":
                    capacity_credentials.append(identity["session_id"])
                    desktop_credentials["u_capacity"] = identity["session_id"]
                if identity["user_id"] == "u_alice":
                    desktop_alice_device = identity["device_id"]
            if (args.case == "duplicate-inactive" and rejected_duplicate_credential
                    and message.get("type") == "session_end_request"
                    and message.get("session_id") == rejected_duplicate_credential
                    and response.get("type") == "session_end_response"):
                (root / "runtime-duplicate-cleaned").write_text("ready", encoding="utf-8")
            if capacity_end:
                present_after = message["session_id"] in app.state.sessions
                capacity_operations.append({
                    "actor": message.get("actor_user_id", ""),
                    "present_before": capacity_present, "present_after": present_after,
                    "response_type": response.get("type", ""),
                })
                (root / "runtime-capacity-operations.json").write_text(
                    json.dumps(capacity_operations, indent=2), encoding="utf-8",
                )
                if capacity_present and not present_after and response.get("type") == "session_end_response":
                    (root / "runtime-capacity-candidate-ended").write_text("ready", encoding="utf-8")
        return response

    app.dispatch = observed
    preferences = root / "Telegram-like"
    preferences.mkdir()
    (preferences / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n"
        + ("show_tray_icon=false\nclose_to_taskbar=false\n" if args.quit_entry == "last-window" else ""),
        encoding="utf-8",
    )
    env = os.environ.copy()
    qt_bin = args.qt_bin.resolve()
    env["PATH"] = str(qt_bin) + os.pathsep + env.get("PATH", "")
    env["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
    env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    env["QT_QPA_PLATFORM"] = "windows"
    env["QT_FORCE_STDERR_LOGGING"] = "1"
    with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
        serving = threading.Thread(target=server.serve_forever, daemon=True)
        serving.start()
        def remote_control() -> None:
            if args.case == "reply-close-windows":
                try:
                    deadline = time.monotonic() + 90
                    while not (root / "runtime-reply-settled").exists():
                        if stopped.wait(0.005):
                            return
                        if time.monotonic() > deadline:
                            raise TimeoutError("Native closed Reply settlement marker missing")
                    assert (root / "runtime-reply-handoff-acknowledged").exists()
                    assert not (root / "runtime-reply-completion-timeout").exists()
                    # Read the durable state before the second Reply changes its
                    # composer. This is readback, not another authorization/socket.
                    snapshot = ServerApplication(db_file=str(database))
                    draft = snapshot.drafts_service.get("u_alice", "runtime_private_alice")
                    assert draft and draft.text == "Alice newer closed Reply handoff draft"
                    assert not draft.reply_to_message_id
                    with event_lock:
                        operations = list(closed_reply_operations)
                    assert len(operations) == 2
                    rows = snapshot.state.conversations["runtime_private_alice"].messages
                    held = [row for row in rows if row.get("text") == "Runtime closed Reply held message"]
                    assert len(held) == 1 and held[0]["sender_user_id"] == "u_alice"
                    assert held[0]["reply_to_message_id"] == operations[0]["message_id"]
                    assert set(snapshot.state.sessions) == set(desktop_credentials.values())
                    (root / "reply-newer-durable-proof.json").write_text(json.dumps({
                        "fresh_sqlite_object_reload": True, "newer_ordinary_draft": True,
                        "reply_once": True, "original_authorizations": True,
                        "before_follow_up_reply": True,
                    }, indent=2) + "\n", encoding="utf-8")
                    (root / "runtime-reply-newer-durable").write_text("ready", encoding="utf-8")
                except (AssertionError, KeyError, OSError, ValueError) as error:
                    remote_failures.append(type(error).__name__ + ": " + str(error))
                return
            if args.case == "mentions":
                try:
                    deadline = time.monotonic() + 90
                    target = root / "runtime-mention-voice.json"
                    while not target.exists():
                        if stopped.wait(0.01):
                            return
                        if time.monotonic() > deadline:
                            raise TimeoutError("Native unheard voice receipt marker missing")
                    with Peer(server.server_address) as controller:
                        controller.login("alice")
                        body = json.loads(target.read_text(encoding="utf-8"))
                        response = controller.request(MessageType.MESSAGE_MEDIA_READ, body)
                        assert response["type"] == "message_media_read_update", response
                        ended = controller.request(MessageType.SESSION_END_REQUEST, {})
                        assert ended["type"] == "session_end_response", ended
                    (root / "runtime-mention-media-read-done").write_text("ready", encoding="utf-8")
                except (AssertionError, KeyError, OSError, ValueError) as error:
                    remote_failures.append(type(error).__name__ + ": " + str(error))
                return
            if args.case in ("folder-race", "folder-old-ack"):
                try:
                    deadline = time.monotonic() + 90
                    while not (root / "runtime-folder-reply-held").exists():
                        if stopped.wait(.005):
                            return
                        if time.monotonic() > deadline:
                            raise TimeoutError("Native folder menu did not reach its real ACK barrier")
                    remote_folder_update()
                    (root / "runtime-folder-done").write_text("ready", encoding="utf-8")
                except (AssertionError, KeyError, OSError, ValueError) as error:
                    remote_failures.append(type(error).__name__ + ": " + str(error))
                return
            if args.case.startswith("folder-"):
                return
            if args.case in ("unread-mark", "unread-mark-race"):
                try:
                    marker = "runtime-unread-reply-held" if args.case == "unread-mark-race" else "runtime-unread-arm"
                    deadline = time.monotonic() + 90
                    while not (root / marker).exists():
                        if stopped.wait(.005):
                            return
                        if time.monotonic() > deadline:
                            raise TimeoutError("Native manual unread controller readiness missing")
                    with Peer(server.server_address) as controller:
                        controller.login("bob" if args.case == "unread-mark-race" else "alice")
                        fixture_credentials.add(controller.credential)
                        assert controller.credential not in desktop_credentials.values()
                        if args.case == "unread-mark":
                            receipt = controller.request(MessageType.MESSAGE_READ, {
                                "conversation_id": "conv_alice_bob", "message_id": original_read_target,
                            })
                            assert receipt["type"] == "message_read_update"
                            assert receipt["unread_state"]["unread_count"] == 0
                        response = controller.request(MessageType.CONVERSATION_UNREAD_MARK_UPDATE_REQUEST, {
                            "conversation_id": "conv_alice_bob", "unread_mark": args.case == "unread-mark",
                        })
                        assert response["type"] == "conversation_unread_mark_update_response"
                        assert response["preferences_state"]["user_id"] == controller.actor
                        (root / "runtime-unread-controller.json").write_text(
                            json.dumps(response["preferences_state"], indent=2) + "\n", encoding="utf-8")
                        ended = controller.request(MessageType.SESSION_END_REQUEST, {})
                        assert ended["type"] == "session_end_response"
                    (root / "runtime-unread-done").write_text("ready", encoding="utf-8")
                except (AssertionError, KeyError, OSError, ValueError) as error:
                    remote_failures.append(type(error).__name__ + ": " + str(error))
                return
            if args.case.startswith("preferences"):
                try:
                    marker = ("runtime-preferences-reply-held" if args.case == "preferences-race"
                              else "runtime-preferences-arm")
                    deadline = time.monotonic() + 90
                    while not (root / marker).exists():
                        if stopped.wait(.005):
                            return
                        if time.monotonic() > deadline:
                            raise TimeoutError("Native preference controller readiness missing")
                    with Peer(server.server_address) as controller:
                        controller.login("alice" if args.case in ("preferences", "preferences-expiry") else "bob")
                        fixture_credentials.add(controller.credential)
                        assert controller.credential not in desktop_credentials.values()
                        if args.case == "preferences-race":
                            operations = [(MessageType.CONVERSATION_PIN_TOGGLE_REQUEST, {"pinned": False})]
                        else:
                            operations = [
                                (MessageType.CONVERSATION_PIN_TOGGLE_REQUEST, {"pinned": True}),
                                (MessageType.CONVERSATION_MUTE_UPDATE_REQUEST, {
                                    "muted_until_ms": int(time.time() * 1000) + 1000
                                    if args.case == "preferences-expiry" else -1,
                                }),
                            ]
                        for kind, values in operations:
                            response = controller.request(kind, {"conversation_id": "conv_alice_bob", **values})
                            assert response["type"] != "error", response
                            assert response["preferences_state"]["user_id"] == controller.actor
                        (root / "runtime-preferences-controller.json").write_text(
                            json.dumps(response["preferences_state"], indent=2) + "\n", encoding="utf-8")
                        ended = controller.request(MessageType.SESSION_END_REQUEST, {})
                        assert ended["type"] == "session_end_response"
                    (root / "runtime-preferences-done").write_text("ready", encoding="utf-8")
                except (AssertionError, KeyError, OSError, ValueError) as error:
                    remote_failures.append(type(error).__name__ + ": " + str(error))
                return
            if args.case in ("remote-read", "read-race"):
                try:
                    marker = "runtime-other-read-arm" if args.case == "remote-read" else "runtime-read-reply-held"
                    deadline = time.monotonic() + 90
                    while not (root / marker).exists() or not original_read_target:
                        if stopped.wait(.005):
                            return
                        if time.monotonic() > deadline:
                            raise TimeoutError("Native owned read readiness missing")
                    with Peer(server.server_address) as controller:
                        controller.login("alice" if args.case == "remote-read" else "bob")
                        assert controller.credential not in desktop_credentials.values()
                        fixture_credentials.add(controller.credential)
                        response = controller.request(MessageType.MESSAGE_READ, {
                            "conversation_id": "conv_alice_bob", "message_id": original_read_target,
                        })
                        assert response["type"] == "message_read_update"
                        assert response["unread_state"]["unread_count"] == 0
                        if args.case == "read-race":
                            sent = controller.request(MessageType.MESSAGE_SEND, {
                                "conversation_id": "conv_alice_bob", "text": "Runtime unread after read request",
                            })
                            assert sent["type"] == "message_deliver"
                            deadline = time.monotonic() + 2
                            while not (root / "runtime-read-newer-checked").exists():
                                if stopped.wait(.005):
                                    return
                                if time.monotonic() > deadline:
                                    raise TimeoutError("Native did not observe the newer real unread")
                        ended = controller.request(MessageType.SESSION_END_REQUEST, {})
                        assert ended["type"] == "session_end_response"
                    (root / "runtime-other-read-done").write_text("ready", encoding="utf-8")
                except (AssertionError, KeyError, OSError, ValueError) as error:
                    remote_failures.append(type(error).__name__ + ": " + str(error))
                finally:
                    release_read_reply.set()
                return
            if effective_case not in ("inactive-revoke", "inactive-delete", "locked-revoke"):
                return
            try:
                deadline = time.monotonic() + 90
                while not (root / "runtime-remote-ready").exists():
                    if stopped.wait(0.01):
                        return
                    if time.monotonic() > deadline:
                        raise TimeoutError("Native remote-control readiness marker missing")
                with Peer(server.server_address) as controller:
                    controller.login("alice")
                    if effective_case == "inactive-delete":
                        response = controller.request(MessageType.ACCOUNT_DELETE_REQUEST,
                                                      {"password": "alice_pw"})
                        assert response["type"] == "account_delete_response"
                    else:
                        assert desktop_alice_device
                        response = controller.request(MessageType.DEVICE_REVOKE_REQUEST,
                                                      {"device_id": desktop_alice_device})
                        assert response["type"] == "device_list_response"
            except (AssertionError, KeyError, OSError, ValueError) as error:
                remote_failures.append(type(error).__name__ + ": " + str(error))

        remote = threading.Thread(target=remote_control, daemon=True)
        remote.start()
        try:
            for phase in (("prepare", "restart") if args.case in (
                              "switch", "startup-adopt-disconnect", "account-windows", "quit-drafts")
                          or args.case.startswith("account-logout")
                          or args.case.startswith(("preferences", "unread-mark", "folder-", "mute-", "badge-policy")) else ("prepare",)):
                (root / "account-runtime-input.json").write_text(
                    json.dumps({"phase": phase, "case": args.case,
                                "presentation_checks": args.draft_presentation,
                                "quit_drafts_refused": args.quit_drafts_refused,
                                "quit_drafts_variant": args.quit_drafts_variant,
                                "quit_reply_cancel": args.quit_reply_cancel,
                                "quit_reply_cloud_only": args.quit_reply_cloud_only,
                                "quit_archive_draft": args.quit_archive_draft,
                                "archive_before_probe": args.archive_before_probe,
                                "legacy_archive_clean": args.legacy_archive_clean,
                                "archive_send_case": args.archive_send_case,
                                "quit_entry": args.quit_entry,
                                "mention_voice_wav": mention_voice_wav if args.case == "mentions" else "",
                                "folder_state": asdict(app.chat_folders_service.get("u_alice")),
                                "mute_state": {
                                    "muted_until_ms": app.block_mute_service.get_mute("u_alice", "runtime_private_alice"),
                                    "preference_version": app.state.conversation_preference_versions.get(("u_alice", "runtime_private_alice"), 0),
                                    "notification_revision": app.notification_rules.get("u_alice")["revision"],
                                    "sound_enabled": next((entry["sound_enabled"] for entry in app.notification_rules.get("u_alice")["exceptions"]
                                                           if entry["conversation_id"] == "runtime_private_alice"), True),
                                },
                                "unread_mark_states": [
                                    {"user_id": user, "conversation_id": peer,
                                     "unread_mark": peer in app.state.conversation_unread_marks.get(user, ()),
                                     "preference_version": app.state.conversation_preference_versions.get((user, peer), 0)}
                                    for user in ("u_alice", "u_bob")
                                    for peer in ("conv_alice_bob", "runtime_private_alice")
                                    if user in app.state.conversations[peer].participant_user_ids
                                ],
                                "scheduled_message_id": scheduled_message_id,
                                "preference_versions": {
                                    user: app.state.conversation_preference_versions.get((user, "conv_alice_bob"), 0)
                                    for user in ("u_alice", "u_bob")
                                }}), encoding="utf-8"
                )
                command = [
                    str(binary), "--ui-account-runtime-smoke", "--host", "127.0.0.1",
                    "--port", str(server.server_address[1]), "--user", "alice",
                    "--password", "alice_pw", "--device", "owned-runtime-validation",
                    "--cache-file", str(root / "account.cache"), "--smoke-save-dir", str(root),
                ]
                forced_prepare = args.case == "account-logout-locked-restart" and phase == "prepare"
                if forced_prepare:
                    result = run_locked_restart_prepare(command, binary, root, env)
                else:
                    try:
                        result = subprocess.run(
                            command, cwd=ROOT, env=env, capture_output=True, text=True, encoding="utf-8",
                            errors="replace", timeout=120, check=False,
                        )
                    except subprocess.TimeoutExpired as error:
                        output = "".join(
                            stream.decode("utf-8", errors="replace") if isinstance(stream, bytes) else stream or ""
                            for stream in (error.stdout, error.stderr)
                        )
                        (root / f"interaction-{phase}.log").write_text(output, encoding="utf-8")
                        (root / "runtime-exit-timeout.json").write_text(json.dumps({
                            "case": args.case, "phase": phase, "timeout_seconds": 120,
                            "workflow_success_logged": "desktop retained account runtime workflow smoke ok" in output,
                            "runtime_result_present": (root / "account-runtime-result.json").is_file(),
                            "normal_exit_verified": False,
                        }, indent=2) + "\n", encoding="utf-8")
                        raise
                (root / f"interaction-{phase}.log").write_text(
                    result.stdout + result.stderr, encoding="utf-8"
                )
                if forced_prepare:
                    forced = json.loads((root / "runtime-forced-exit.json").read_text(encoding="utf-8"))
                    assert forced["kill_requested"] and forced["accepted_forced_exit"]
                    assert not forced["normal_exit_verified"] and result.returncode != 0
                    assert "desktop retained account runtime workflow smoke ok" not in result.stdout
                phase_outcomes.append({
                    "phase": phase, "return_code": result.returncode,
                    "expected_forced_termination": forced_prepare,
                    "normal_exit_verified": not forced_prepare and result.returncode == 0,
                })
                (root / "phase-outcomes.json").write_text(json.dumps(phase_outcomes, indent=2) + "\n", encoding="utf-8")
                if not forced_prepare:
                    assert result.returncode == 0, result.stdout + result.stderr
                    assert "desktop retained account runtime workflow smoke ok" in result.stdout
                if args.case == "quit-drafts" and phase == "prepare":
                    snapshot = ServerApplication(db_file=str(database))
                    rows = {}
                    reply_targets = {}
                    for user, peer in (
                        ("u_alice", "runtime_private_alice"), ("u_bob", "conv_alice_bob"),
                    ):
                        draft = snapshot.drafts_service.get(user, peer)
                        rows[user] = draft.text if draft else None
                        reply_targets[user] = draft.reply_to_message_id if draft else None
                    (root / "quit-drafts-before-cold.json").write_text(json.dumps({
                        "fresh_sqlite_reload": True, "normal_prepare_exit": True,
                        "drafts": rows, "reply_targets": reply_targets,
                        "archive_source": args.quit_archive_draft,
                        "alice_primary_text": (
                            snapshot.drafts_service.get("u_alice", "conv_alice_bob").text
                            if snapshot.drafts_service.get("u_alice", "conv_alice_bob") else None
                        ),
                        "declared_final_save_refusal": args.quit_drafts_refused,
                    }, indent=2) + "\n", encoding="utf-8")
                    if args.archive_send_case in ("cold-committed", "preserve-cold"):
                        assert (root / "runtime-archive-before-send-draft-confirmed").exists()
                        assert rows["u_alice"] is None, "Committed send did not leave the confirmed cloud draft absent"
                        assert not (root / "runtime-reply-completion-timeout").exists()
                    if args.archive_send_case in ("preserve-supported", "preserve-upgrade", "preserve-downgrade"):
                        assert (root / "runtime-archive-before-send-draft-confirmed").exists()
                        assert not (root / "runtime-reply-completion-timeout").exists()
                        assert (rows["u_alice"] == "Runtime Archive bound Reply"
                                if args.archive_send_case != "preserve-upgrade" else rows["u_alice"] is None)
                versions = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", result.stdout)
                assert versions and versions.group(1) == versions.group(2) == "6.11.3"
                assert "[qt-platform] windows" in result.stdout
                if args.case in MEDIA_DRAFT_CASES:
                    assert counts[phase]["login_request"] == 3, counts
                    secrets = ("alice_pw", "bob_pw", *desktop_credentials.values(), *fixture_credentials)
                    assert all(secret not in result.stdout + result.stderr for secret in secrets)
                    continue
                if phase == "prepare":
                    expected_logins = 4 if args.case.startswith("admission-") else 3 if (effective_case in (
                        "inactive-revoke", "inactive-delete", "locked-revoke", "duplicate-inactive", "remote-read", "read-race",
                    ) or args.case.startswith("preferences") or args.case in ("unread-mark", "unread-mark-race",
                        "folder-race", "folder-old-ack", "folder-conflict", "badge-policy", "mentions")) else 2
                    assert counts[phase]["login_request"] == expected_logins, counts
                    assert not remote_failures, remote_failures
                    secrets = ("alice_pw", "bob_pw", *desktop_credentials.values(), *fixture_credentials)
                    if args.case.startswith("admission-"):
                        secrets += ("capacity_pw", *capacity_credentials)
                    if args.case == "account-logout-locked-restart":
                        secrets += ("Owned-runtime-154",)
                        assert all(secret not in result.stdout + result.stderr for secret in secrets)
                    if window_case:
                        secrets += ("Owned-runtime-154",)
                    if rejected_duplicate_credential:
                        secrets += (rejected_duplicate_credential,)
                    if (root / "accounts.dat").exists():
                        assert all(secret.encode() not in (root / "accounts.dat").read_bytes()
                                   for secret in secrets)
                    settings = (preferences / "app_desktop_workflow_test.ini").read_text(encoding="utf-8-sig")
                    assert all(secret not in settings for secret in secrets)
                    assert counts[phase]["session_info_request"] == 0, counts
                else:
                    assert counts[phase]["login_request"] == 0, counts
                    expected_alice = (1 if args.case == "account-logout-locked-restart" else
                                     0 if args.case.startswith("account-logout") else
                                      2 if args.case == "startup-adopt-disconnect" else 1)
                    assert counts[phase]["session_info_request"] == 1 + expected_alice, counts
                    assert counts[phase]["session_info_request:u_bob"] == 1, counts
                    assert counts[phase]["session_info_request:u_alice"] == expected_alice, counts
                    assert counts[phase]["session_end_request"] == 0, counts
                    if args.case == "account-logout-locked-restart":
                        secrets = ("alice_pw", "bob_pw", "Owned-runtime-154",
                                   *desktop_credentials.values(), *fixture_credentials)
                        assert all(secret not in result.stdout + result.stderr for secret in secrets)
                if window_case:
                    secrets = ("alice_pw", "bob_pw", "Owned-runtime-154",
                               *desktop_credentials.values(), *fixture_credentials)
                    assert all(secret not in result.stdout + result.stderr for secret in secrets)
                    caches = list(root.glob("account.cache*.json"))
                    assert caches or args.case == "reset-windows", "Actual client cache evidence is missing"
                    for cache in caches:
                        assert all(secret.encode() not in cache.read_bytes() for secret in secrets)
                    for protected in (root / "accounts.dat", preferences / "app_desktop_workflow_test.ini"):
                        if protected.exists():
                            assert all(secret.encode() not in protected.read_bytes() for secret in secrets)
                    window_secret_audits.append({"phase": phase, "cache_files": len(caches),
                                                 "output_checked": True, "secret_values_logged": False})
                    if phase == "prepare" and args.quit_reply_cloud_only:
                        archived = []
                        assert len(caches) == 2, "Cloud-only probe requires both owned protected chat caches"
                        for cache in caches:
                            assert cache.resolve().parent == root and cache.is_file() and not cache.is_symlink()
                            backup = cache.with_suffix(cache.suffix + ".before-cloud-only")
                            assert not backup.exists()
                            cache.rename(backup)
                            archived.append({"cache": cache.name, "backup": backup.name,
                                             "sha256": hashlib.sha256(backup.read_bytes()).hexdigest()})
                        (root / "cloud-only-owned-cache-archive.json").write_text(
                            json.dumps(archived, indent=2) + "\n", encoding="utf-8",
                        )
        finally:
            stopped.set()
            if args.case in MEDIA_DRAFT_CASES:
                (root / "media-operations.json").write_text(
                    json.dumps(media_operations, indent=2) + "\n", encoding="utf-8",
                )
            release_read_reply.set()
            remote.join(timeout=6)
            server.shutdown()
            serving.join(timeout=5)
            (root / "read-operations.json").write_text(json.dumps({
                "operations": read_operations, "failed_reads": failed_reads, "failure_proof": failure_proof,
            }, indent=2) + "\n", encoding="utf-8")
            (root / "operation-counts.json").write_text(
                json.dumps(counts, indent=2) + "\n", encoding="utf-8"
            )
            (root / "phase-outcomes.json").write_text(
                json.dumps(phase_outcomes, indent=2) + "\n", encoding="utf-8",
            )
            if args.case == "account-logout-locked-restart":
                (root / "restart-rejections.json").write_text(
                    json.dumps(restart_rejections, indent=2) + "\n", encoding="utf-8",
                )
            if window_case:
                (root / "closed-reply-operations.json").write_text(
                    json.dumps(closed_reply_operations, indent=2) + "\n", encoding="utf-8",
                )
                (root / "closed-reply-draft-operations.json").write_text(
                    json.dumps(closed_reply_draft_operations, indent=2) + "\n", encoding="utf-8",
                )
                (root / "window-conference-operations.json").write_text(
                    json.dumps({"operations": window_conferences, "overlap": conference_overlap,
                                "held_real_release": conference_release_held}, indent=2) + "\n",
                    encoding="utf-8",
                )
                (root / "window-call-operations.json").write_text(
                    json.dumps(window_calls, indent=2) + "\n", encoding="utf-8",
                )
                (root / "window-secret-audits.json").write_text(
                    json.dumps(window_secret_audits, indent=2) + "\n", encoding="utf-8",
                )
            (root / "mention-read-operations.json").write_text(
                json.dumps(mention_read_requests, indent=2) + "\n", encoding="utf-8"
            )
            if args.case.startswith("account-logout"):
                (root / "logout-operations.json").write_text(
                    json.dumps(logout_operations, indent=2) + "\n", encoding="utf-8"
                )
    durable = ServerApplication(db_file=str(database))
    if args.case in MEDIA_DRAFT_CASES:
        assert not remote_failures, remote_failures
        assert (root / "runtime-media-complete").exists()
        assert len(media_operations) == 3, media_operations
        init_options = media_operations[0]["payload"].get("options", {})
        if not args.case.startswith("media-draft-policy-legacy"):
            assert init_options["clear_draft"] is False
        else:
            assert "clear_draft" not in init_options
        assert media_operations[-1]["response_type"] == "message_deliver"
        assert media_operations[-1]["before"] == media_operations[-1]["after"]
        peer = durable.state.conversations["runtime_private_alice"]
        attachments = [message for message in peer.messages
                       if (attachment := durable.state.attachments.get(message.get("attachment_id", ""))) is not None
                       and attachment.filename == "draft-policy.txt"]
        assert len(attachments) == 1 and attachments[0]["reply_to_message_id"]
        attachment = durable.state.attachments[attachments[0]["attachment_id"]]
        assert attachment.size_bytes == len(b"Owned media draft policy bytes")
        assert attachment.mime_type == "text/plain" and attachments[0]["sender_user_id"] == "u_alice"
        fetched = durable.chat_service.fetch_attachment(
            attachment_id=attachment.attachment_id, requester_user_id="u_alice",
        )
        assert base64.b64decode(fetched.content_b64, validate=True) == b"Owned media draft policy bytes"
        assert attachments[0]["text"] == "Native media caption"
        alice_draft = durable.drafts_service.get("u_alice", "runtime_private_alice")
        bob_draft = durable.drafts_service.get("u_bob", "conv_alice_bob")
        assert alice_draft and alice_draft.text == "Native newer draft during media upload"
        assert alice_draft.reply_to_message_id == attachments[0]["reply_to_message_id"]
        assert bob_draft and bob_draft.text == "Bob media isolation draft"
        captures = ("runtime-media-file-confirmation", "runtime-media-settled", "runtime-media-bob-retained")
        if args.case.endswith("cache-failure"):
            assert (root / "runtime-media-cache-refused").exists()
            captures += ("runtime-media-cache-refused",)
        assert all((root / f"{name}.png").stat().st_size > 1000 for name in captures)
        assert set(durable.state.sessions) == set(desktop_credentials.values())
        (root / "result.json").write_text(json.dumps({
            "validation_type": "real-product-path", "binary_sha256": binary_hash,
            "theme": args.theme, "case": args.case, "native_captures": len(captures),
            "fresh_sqlite_reload": True, "normal_exit_verified": True,
            "protected_pending_policy_and_settlement_verified": True,
            "cache_write_refusal_then_single_upload_verified": args.case.endswith("cache-failure"),
            "media_messages": len(attachments), "phase_outcomes": phase_outcomes,
            "timing_fixture": "Held real upload-init response until native pending intent inspection; "
                              "a second real device confirms the newer native Reply draft before release.",
            "service_process_restart_verified": False,
        }, indent=2) + "\n", encoding="utf-8")
        print("native media Send, frozen policy, newer Reply draft and account isolation ok")
        return 0
    alice_credential = desktop_credentials["u_alice"]
    bob_credential = desktop_credentials["u_bob"]
    if args.case == "logout":
        assert alice_credential in durable.state.sessions and bob_credential not in durable.state.sessions
    elif (effective_case in ("inactive-revoke", "inactive-delete", "locked-revoke")
          or args.case.startswith("account-logout")):
        assert alice_credential not in durable.state.sessions and bob_credential in durable.state.sessions
    else:
        assert alice_credential in durable.state.sessions and bob_credential in durable.state.sessions
    if args.case.startswith("admission-"):
        assert len(capacity_credentials) == 2 and capacity_credentials[0] != capacity_credentials[1]
        assert capacity_credentials[0] not in durable.state.sessions
        assert capacity_credentials[1] in durable.state.sessions
        assert counts["prepare"]["session_end_request"] == 1
        assert capacity_operations == [{
            "actor": "u_capacity", "present_before": True, "present_after": False,
            "response_type": "session_end_response",
        }]
        assert (root / "runtime-capacity-complete").exists()
    if args.case == "duplicate-inactive":
        assert rejected_duplicate_credential and rejected_duplicate_credential not in durable.state.sessions
        assert set(durable.state.sessions) == set(desktop_credentials.values())
    messages = [message for peer in durable.state.conversations.values() for message in peer.messages
                if message.get("text") == "Runtime native Bob message"]
    assert len(messages) == 1, "Native send did not persist exactly once"
    if args.case == "quit-drafts":
        assert (root / "runtime-quit-drafts-armed").exists()
        assert set(durable.state.sessions) == set(desktop_credentials.values())
        expected = {
            "u_alice": ("runtime_private_alice", "" if args.quit_drafts_variant in ("clear", "reply-empty")
                        else " \n " if args.quit_drafts_variant == "reply-blank"
                        else "Alice immediate application Quit draft"),
            "u_bob": ("conv_alice_bob", "Bob immediate application Quit draft"),
        }
        if args.archive_send_case != "none":
            expected["u_alice"] = ("runtime_private_alice", {
                "close": "",
                "superseded": "Runtime Archive newer ordinary draft",
                "aba": "Runtime Archive bound Reply",
                "cold-retry": "",
                "cold-committed": "",
                "cache-failure": "",
                "preserve-cold": "Runtime Archive bound Reply",
                "preserve-supported": "Runtime Archive bound Reply",
                "preserve-upgrade": "Runtime Archive bound Reply",
                "preserve-downgrade": "Runtime Archive bound Reply",
            }[args.archive_send_case])
        observed = {}
        reply_seed = ""
        if reply_variant or args.quit_archive_draft:
            seed_text = "Runtime Archive draft seed" if args.quit_archive_draft else "Runtime empty Reply seed"
            seeds = [message for message in durable.state.conversations["runtime_private_alice"].messages
                     if message.get("text") == seed_text]
            assert len(seeds) == 1
            assert len(durable.state.conversations["runtime_private_alice"].messages) == (
                1 if args.archive_send_case == "none" else 2)
            reply_seed = seeds[0]["message_id"]
        if args.archive_send_case != "none":
            intent = json.loads((root / "archive-outbox-intent.json").read_text(encoding="utf-8"))
            replies = [row for row in durable.state.conversations["runtime_private_alice"].messages
                       if row.get("text") == "Runtime Archive bound Reply"]
            assert len(replies) == 1 and replies[0]["reply_to_message_id"] == reply_seed
            receipt = durable.state.message_send_receipts[("u_alice", intent["request_id"])]
            assert (receipt.message_id == replies[0]["message_id"]
                    and receipt.conversation_id == "runtime_private_alice")
            assert intent["preserves_draft"] == args.archive_send_case.startswith("preserve-")
            preserving_policy = args.archive_send_case in ("preserve-supported", "preserve-downgrade")
            assert intent["clear_draft"] == (not preserving_policy)
            assert (root / "runtime-archive-send-settled").exists()
            assert not (root / "runtime-reply-completion-timeout").exists()
            expected_operations = ([("prepare", False), ("restart", True)]
                                   if args.archive_send_case in ("cold-committed", "preserve-cold", "preserve-supported",
                                                                "preserve-upgrade", "preserve-downgrade") else
                                   [("restart", False)] if args.archive_send_case in ("cold-retry", "cache-failure")
                                   else [("prepare", False)])
            assert [(row["phase"], row["replayed"]) for row in archive_send_operations] == expected_operations
            if args.archive_send_case in ("cold-retry", "cache-failure"):
                assert (root / "runtime-archive-resend-rejected").exists()
            assert all(row["request_id"] == intent["request_id"] and row["response_type"] == "message_deliver"
                       and not row["while_cache_blocked"] for row in archive_send_operations)
            assert all(row["clear_draft"] == intent["clear_draft"] for row in archive_send_operations)
            if preserving_policy:
                assert not archive_policy_draft_writes, archive_policy_draft_writes
                assert all(row["draft_before"] and row["draft_before"] == row["draft_after"]
                           for row in archive_send_operations), archive_send_operations
            (root / "archive-send-proof.json").write_text(json.dumps({
                "intent": intent, "operations": archive_send_operations, "server_reply_count": len(replies),
                "fresh_sqlite_reload": True, "normal_client_restart": True,
                "draft_writes_while_preserving_send_unsettled": archive_policy_draft_writes,
                "boundary": "Client cold restart only; service remains live during this scenario.",
            }, indent=2) + "\n", encoding="utf-8")
        for user, (peer, text) in expected.items():
            draft = durable.drafts_service.get(user, peer)
            target = reply_seed if reply_variant and user == "u_alice" and not args.quit_reply_cancel else ""
            if args.archive_send_case == "aba" and user == "u_alice":
                target = reply_seed
            should_clear = user == "u_alice" and (args.quit_drafts_variant == "clear" or args.quit_reply_cancel)
            should_clear = should_clear or (user == "u_alice" and args.archive_send_case in (
                "close", "cold-retry", "cold-committed", "cache-failure"))
            observed[user] = {
                "conversation_id": peer, "expected_text": text,
                "persisted_text": draft.text if draft else None,
                "expected_reply_target": target,
                "persisted_reply_target": draft.reply_to_message_id if draft else None,
                "matches": not draft if should_clear else bool(
                    draft and draft.text == text and draft.reply_to_message_id == target),
            }
        proof = {
            "validation_type": "real-product-path",
            "actual_quit_action": True, "normal_exit_verified": True,
            "fresh_sqlite_object_reload": True, "original_authorizations": True,
            "drafts": observed,
            "cloud_retry_after_local_restore": True,
            "quit_entry": args.quit_entry, "variant": args.quit_drafts_variant,
            "boundary": "Genuine immediate Quit, owned protected cache/cold UI restore, then actual Quit retry and SQLite readback.",
        }
        (root / "quit-drafts-proof.json").write_text(
            json.dumps(proof, indent=2) + "\n", encoding="utf-8",
        )
        assert (root / "runtime-quit-drafts-restored").exists()
        if args.quit_archive_draft:
            primary = durable.drafts_service.get("u_alice", "conv_alice_bob")
            assert primary and primary.text == "Alice primary retained beside Archive"
            assert not primary.reply_to_message_id
            assert args.archive_before_probe or (root / "runtime-archive-routing-verified").exists()
            proof["archive_source"] = True
            proof["distinct_primary_input_preserved"] = True
            proof["normal_navigation_verified"] = not args.archive_before_probe
        if reply_variant:
            before = json.loads((root / "quit-drafts-before-cold.json").read_text(encoding="utf-8"))
            if not args.quit_drafts_refused:
                assert before["drafts"]["u_alice"] == expected["u_alice"][1]
                assert before["reply_targets"]["u_alice"] == reply_seed
            if args.quit_reply_cancel:
                assert (root / "runtime-empty-reply-cancelled").exists()
            if args.quit_reply_cloud_only:
                caches = json.loads((root / "cloud-only-owned-cache-archive.json").read_text())
                assert len(caches) == 2 and all((root / row["backup"]).is_file() for row in caches)
            proof["reply_seed"] = reply_seed
            proof["actual_cancel_reply"] = args.quit_reply_cancel
            proof["fresh_chat_cache_cloud_restore"] = args.quit_reply_cloud_only
        if args.quit_drafts_refused:
            assert (root / "runtime-quit-draft-save-refused").exists()
            before = json.loads((root / "quit-drafts-before-cold.json").read_text(encoding="utf-8"))
            assert all(before["drafts"][user] != values[1] for user, values in expected.items())
        assert all(row["matches"] for row in observed.values()), proof
        if args.quit_drafts_variant == "list-failure":
            assert (root / "runtime-cold-draft-list-refused").exists()
        if args.quit_drafts_variant == "cache-failure":
            assert (root / "runtime-quit-cache-cancelled").exists()
            assert (root / "runtime-quit-cache-error.png").stat().st_size > 1000
            assert not quit_cache_early_writes, quit_cache_early_writes
        timings = {}
        for phase in ("prepare", "restart"):
            timing = json.loads((root / f"quit-timing-{phase}.json").read_text(encoding="utf-8"))
            timings[phase] = timing["coordinator_to_about_to_quit_ms"]
            assert 0 <= timings[phase] < 5000, timings
        if args.quit_drafts_variant == "offline":
            assert timings["prepare"] >= 1000, timings
        proof["quit_coordinator_timings_ms"] = timings
        proof["local_cache_failure_cancelled"] = args.quit_drafts_variant == "cache-failure"
        (root / "quit-drafts-proof.json").write_text(
            json.dumps(proof, indent=2) + "\n", encoding="utf-8",
        )
        if args.draft_presentation:
            assert (root / "runtime-draft-presentation-complete").exists()
        return
    if window_case:
        expected_windows = (2 if args.case in ("account-windows", "reply-close-windows")
                            else 0 if args.case == "reset-windows" else 1)
        for outcome in phase_outcomes:
            report = json.loads((root / f"account-windows-{outcome['phase']}.json").read_text(encoding="utf-8"))
            assert report["registered_primary_windows"] == expected_windows, report
            assert report["automatic_window_restoration_verified"] is False
            assert report["retained_alice"] == (args.case in ("account-windows", "reply-close-windows"))
            assert report["retained_bob"] == (args.case != "reset-windows")
        if args.case == "account-windows":
            assert conference_release_held and not conference_overlap
            assert sorted((row["operation"], row["actor"]) for row in window_conferences) == [
                ("conference_create_request", "u_alice"), ("conference_create_request", "u_bob"),
                ("conference_leave_request", "u_alice"), ("conference_leave_request", "u_bob"),
            ]
            assert sum(row["held_real_cleanup"] for row in window_conferences) == 1
            for row in window_conferences:
                record = durable.state.conferences[row["conference_id"]]
                assert record.owner_user_id == row["actor"] and not record.ended
                assert desktop_credentials[row["actor"]] in durable.state.sessions
                # Online member removal is asserted at the actual service above;
                # runtime room occupancy is intentionally not SQLite persistence.
            for peer_id, text in (
                ("runtime_private_alice", "Runtime window delayed Alice message"),
                ("conv_alice_bob", "Runtime windows background Alice message"),
            ):
                sent = [row for row in durable.state.conversations[peer_id].messages if row.get("text") == text]
                assert len(sent) == 1 and sent[0]["sender_user_id"] == "u_alice"
            assert durable.drafts_service.get("u_alice", "runtime_private_alice").text == "Alice newest handoff draft"
            assert durable.drafts_service.get("u_bob", "conv_alice_bob").text == "Bob newer window draft"
            assert sorted((row["operation"], row["actor"]) for row in window_calls) == [
                ("call_decline_request", "u_bob"), ("call_invite_request", "u_alice"),
            ]
        if args.case == "reply-close-windows":
            assert not remote_failures and len(closed_reply_operations) == 3
            assert len({row["request_id"] for row in closed_reply_operations}) == 3
            assert len({row["message_id"] for row in closed_reply_operations}) == 3
            assert [row["text"] for row in closed_reply_operations] == [
                "Runtime closed Reply seed", "Runtime closed Reply held message",
                "Runtime closed Reply follow-up message",
            ]
            seed = closed_reply_operations[0]["message_id"]
            assert not closed_reply_operations[0]["reply_to_message_id"]
            assert all(row["reply_to_message_id"] == seed for row in closed_reply_operations[1:])
            rows = durable.state.conversations["runtime_private_alice"].messages
            for operation in closed_reply_operations:
                matching = [row for row in rows if row.get("text") == operation["text"]]
                assert len(matching) == 1 and matching[0]["sender_user_id"] == "u_alice"
                assert matching[0].get("reply_to_message_id", "") == operation["reply_to_message_id"]
                assert matching[0]["send_request_id"] == operation["request_id"]
            draft = durable.drafts_service.get("u_alice", "runtime_private_alice")
            assert draft and draft.text == "Alice newer closed Reply handoff draft" and not draft.reply_to_message_id
            assert set(durable.state.sessions) == set(desktop_credentials.values())
            assert all((root / ("runtime-reply-completion-" + name)).exists()
                       for name in ("claimed", "entered", "release"))
            assert not (root / "runtime-reply-completion-timeout").exists()
            assert all(json.loads((root / "reply-newer-durable-proof.json").read_text()).values())
            assert closed_reply_draft_operations and closed_reply_draft_operations[-1] == {
                "text": "Alice newer closed Reply handoff draft", "reply_to_message_id": "",
                "after_final_close": True, "owned_credential": True, "response_type": "draft_save_response",
            }
        if not args.case.startswith("account-logout"):
            assert counts["prepare"]["session_end_request"] == 0
    if args.case.startswith("account-logout"):
        assert other_alice_credential in durable.state.sessions
        inspected = durable.dispatch({
            **make_envelope(MessageType.SESSION_INFO_REQUEST, correlation_id="inspect-other-alice",
                            sequence=2, session_id=other_alice_credential, actor_user_id="u_alice"),
            "payload": {},
        })
        assert inspected["type"] == "session_info_response"
        if args.case == "account-logout-locked-restart":
            forced = json.loads((root / "runtime-forced-exit.json").read_text(encoding="utf-8"))
            assert forced["kill_requested"] and forced["accepted_forced_exit"]
            assert not forced["normal_exit_verified"] and forced["return_code"] != 0
            assert phase_outcomes == [
                {"phase": "prepare", "return_code": forced["return_code"],
                 "expected_forced_termination": True, "normal_exit_verified": False},
                {"phase": "restart", "return_code": 0,
                 "expected_forced_termination": False, "normal_exit_verified": True},
            ]
            assert restart_rejections == [{
                "matched_captured_credential": True, "actor_claim": "u_alice",
                "response_type": "error", "response_code": "invalid_session", "credential_present": False,
            }]
        else:
            assert (root / "runtime-inactive-logout-complete").exists()
        assert logout_operations and all(row["after_cancel"] and row["actor"] == "u_alice"
                                         for row in logout_operations)
        expected_ends = (4 if args.case == "account-logout-failure" else
                         2 if args.case == "account-logout-uncertain" else 1)
        assert len(logout_operations) == counts["prepare"]["session_end_request"] == expected_ends
        if args.case == "account-logout-failure":
            assert all(row["refusal_fixture"] and row["present_before"] and row["present_after"]
                       for row in logout_operations[:3])
            assert (root / "runtime-inactive-logout-allow").exists()
        if args.case == "account-logout-uncertain":
            assert not logout_operations[0]["present_after"]
            assert logout_operations[1]["response_code"] == "invalid_session"
        if args.case in ("account-logout", "account-logout-failure", "account-logout-lock",
                         "account-logout-locked-restart"):
            assert (root / "runtime-inactive-logout-held").exists()
            assert (root / "runtime-inactive-logout-release").exists()
        assert counts["restart"]["session_info_request:u_alice"] == int(
            args.case == "account-logout-locked-restart"
        )
        assert counts["prepare"]["message_mentions_read_request"] == 0
        assert counts["prepare"]["message_media_read"] == 0
    if args.case == "account-menu":
        assert (root / "runtime-account-copy-invalid-replied").exists()
        assert (root / "runtime-account-copy-empty-replied").exists()
        assert (root / "runtime-account-copy-held").exists()
        assert (root / "runtime-account-copy-release").exists()
        assert (root / "runtime-account-context-complete").exists()
        own = durable.chat_service.conversation_unread_state("conv_alice_bob", "u_alice")
        assert own and own.unread_count == 0
        assert counts["prepare"]["message_mentions_read_request"] == 0
        assert counts["prepare"]["message_media_read"] == 0
    if args.case == "read-all":
        muted = durable.chat_service.conversation_unread_state("runtime_read_all_muted", "u_alice")
        mentioned = durable.chat_service.conversation_unread_state("runtime_read_all_mention", "u_alice")
        assert muted and muted.unread_count == 0
        assert "runtime_read_all_muted" in durable.state.archived_conversations.get("u_alice", set())
        assert mentioned and mentioned.unread_count == 0
        assert durable.chat_service.message_mentions_snapshot(
            "runtime_read_all_mention", "u_alice",
        )["mention_state"]["unread_count"] == 1
        own_reads = [row for row in read_operations if row["actor"] == "u_alice"]
        muted_reads = [row for row in own_reads if row["conversation_id"] == "runtime_read_all_muted"]
        assert len(muted_reads) == 1 and muted_reads[0]["after_account_read_all"]
        own = durable.chat_service.conversation_unread_state("conv_alice_bob", "u_alice")
        assert own and own.unread_count == 0
        assert "conv_alice_bob" in durable.state.archived_conversations.get("u_alice", set())
        assert "runtime_private_alice" not in durable.state.conversation_unread_marks.get("u_alice", set())
        assert "runtime_private_bob" not in durable.state.conversation_unread_marks.get("u_bob", set())
        assert (root / "runtime-account-read-menu.png").is_file()
        assert (root / "runtime-after-account-read-all.png").is_file()
        assert counts["prepare"]["message_mentions_read_request"] == 0
        assert counts["prepare"]["message_media_read"] == 0
    if args.case == "mentions":
        peer = durable.state.conversations["runtime_mentions"]
        text, = [row for row in peer.messages if row.get("text") == "Native group @alice"]
        voice, = [row for row in peer.messages if row.get("text") == "Voice @alice"]
        own_voice, = [row for row in peer.messages if row.get("text") == "Own voice @alice"]
        assert text["mention_user_ids"] == voice["mention_user_ids"] == ["u_alice"]
        assert text["mention_read_user_ids"] == ["u_alice"]
        assert voice["mention_read_user_ids"] == [] and voice["media_read_user_ids"] == ["u_alice"]
        assert own_voice["mention_read_user_ids"] == [] and own_voice["media_read_user_ids"] == ["u_alice"]
        assert durable.block_mute_service.get_mute("u_alice", peer.conversation_id) == -1
        assert durable.chat_service.message_mentions_snapshot(peer.conversation_id, "u_alice")["mention_state"]["unread_count"] == 0
        assert counts["prepare"]["message_mentions_read_request"] >= 1
        assert counts["prepare"]["message_media_read"] == 2
        assert mention_read_requests
        assert all(item["actor"] == "u_alice" and item["conversation_id"] == peer.conversation_id
                   and item["message_ids"] == [text["message_id"]] for item in mention_read_requests)
        assert set(durable.state.sessions) == set(desktop_credentials.values())
    if args.case.startswith("mute-"):
        native = json.loads((root / "runtime-mute-native.json").read_text(encoding="utf-8"))
        key = ("u_alice", "runtime_private_alice")
        expected_version = 7
        rules = durable.notification_rules.get("u_alice")
        exception, = rules["exceptions"]
        assert native["actor"] == "u_alice" and native["target"] == key[1]
        assert native["initial_version"] == (1 if args.case == "mute-legacy" else 0)
        assert native["final_version"] == expected_version
        assert durable.state.conversation_preference_versions[key] == expected_version
        assert native["muted_until_ms"] == durable.block_mute_service.get_mute(*key) == -1
        expected_notification_revision = {"mute-controls": 9, "mute-failure": 9,
                                          "mute-archive": 7, "mute-archive-closed": 7, "mute-legacy": 8,
                                          "mute-inherited": 13}[args.case]
        assert native["notification_revision"] == rules["revision"] == expected_notification_revision
        if args.case == "mute-inherited":
            assert rules["categories"]["groups"] is False
            folder, = durable.chat_folders_service.get("u_alice").folders
            assert folder.folder_id == "runtime-unmuted" and folder.exclude_muted is True
            for state in ("unmuted", "muted", "inherited"):
                assert (root / f"runtime-mute-category-{state}.png").is_file()
        assert native["sound_enabled"] is True and exception["sound_enabled"] is True
        assert exception["conversation_id"] == key[1] and exception["inherit_sound"] is False
        assert durable.notification_rules.get("u_bob")["exceptions"] == []
        assert durable.block_mute_service.get_mute("u_bob", "conv_alice_bob") == 0
        assert key[1] not in durable.state.archived_conversations.get("u_alice", ())
        private = durable.state.conversations[key[1]]
        assert not private.messages and not any(private.read_markers.values())
        assert not any(operation["conversation_id"] == key[1] for operation in read_operations)
        if args.case == "mute-controls":
            assert len(list(root.glob("runtime-mute-stale-menu-*.png"))) == 1
        if args.case == "mute-archive-closed":
            assert (root / "runtime-mute-reply-held").is_file()
            assert (root / "runtime-mute-reply-release").is_file()
            assert (root / "runtime-mute-closed-accepted.png").is_file()
            assert not (root / "runtime-mute-unexpected-refetch").exists(), "A policy refetch masked closed-source settlement"
        if args.case == "mute-failure":
            failed = json.loads((root / "runtime-mute-failure.json").read_text(encoding="utf-8"))
            assert mute_failed_once and failed["before"] == failed["after"] == {
                "muted_until_ms": 0, "preference_version": 0,
            }
    if args.case.startswith("folder-"):
        native = json.loads((root / "runtime-folder-native.json").read_text(encoding="utf-8"))
        current = asdict(durable.chat_folders_service.get("u_alice"))
        assert len(current["folders"]) == 1
        folder, = current["folders"]
        race = args.case in ("folder-race", "folder-old-ack")
        expected_revision = 3 if race else 5 if args.case == "folder-conflict" else 4
        expected_included = ["conv_alice_bob"] + ([] if race else ["runtime_private_alice"])
        expected_name = "Remote pals" if race or args.case == "folder-conflict" else "Runtime Pals"
        assert native["actor"] == "u_alice" and native["initial_revision"] == 1
        assert native["final_revision"] == current["revision"] == expected_revision
        assert native["folder_id"] == folder["folder_id"] == "runtime-folder"
        assert native["included"] == folder["included_conversation_ids"] == expected_included
        assert native["excluded"] == folder["excluded_conversation_ids"] == []
        assert native["name"] == folder["name"] == expected_name
        assert not native["private_read_marker"]
        assert durable.chat_folders_service.get("u_bob").folders == []
        assert set(durable.state.sessions) == set(desktop_credentials.values())
        assert len(fixture_credentials) == int(race or args.case == "folder-conflict")
        assert not fixture_credentials & set(durable.state.sessions)
        private = durable.state.conversations["runtime_private_alice"]
        assert not private.messages and not private.read_markers
        assert not any(row["conversation_id"] == "runtime_private_alice" for row in read_operations)
        if race or args.case in ("folder-locked", "folder-closed"):
            assert flag_ack_released.is_set()
        if args.case == "folder-failure":
            failed = json.loads((root / "runtime-folder-failure.json").read_text(encoding="utf-8"))
            assert folder_failed_once and failed["before"] == failed["after"]
            assert failed["before"]["revision"] == 1
        if args.case == "folder-conflict":
            assert folder_conflicted_once and (root / "runtime-folder-conflicted").exists()
        if args.case == "folder-archive":
            assert "runtime_private_alice" not in durable.state.archived_conversations.get("u_alice", ())
            assert (root / "runtime-folder-archive.png").stat().st_size > 1000
        menus = list(root.glob("runtime-folder-menu-*.png"))
        assert len(menus) >= 2 and all(path.stat().st_size > 1000 for path in menus)
    if args.case.startswith("unread-mark"):
        native = json.loads((root / "runtime-unread-native.json").read_text(encoding="utf-8"))
        actor, peer = native["actor"], native["conversation_id"]
        expected_mark = args.case != "unread-mark-race"
        assert native["unread_count"] == 0 and native["unread_mark"] is expected_mark
        assert native["final_version"] == native["initial_version"] + (
            2 if args.case == "unread-mark-race" else 3 if args.case == "unread-mark" else 5
        )
        assert durable.state.conversation_preference_versions[(actor, peer)] == native["final_version"]
        assert (peer in durable.state.conversation_unread_marks.get(actor, ())) is expected_mark
        assert durable.chat_service.conversation_unread_state(peer, actor).unread_count == 0
        assert durable.state.conversations[peer].read_markers.get(actor, "") == native["read_marker"]
        expected_rows = {(actor, peer)} if expected_mark else set()
        actual_rows = {(owner, conversation) for owner, peers in durable.state.conversation_unread_marks.items()
                       for conversation in peers}
        assert actual_rows == expected_rows, "Manual unread state crossed owners or retained a cleared mark"
        assert set(durable.state.sessions) == set(desktop_credentials.values())
        assert len(fixture_credentials) == (1 if args.case in ("unread-mark", "unread-mark-race") else 0)
        assert not fixture_credentials & set(durable.state.sessions)
        if args.case == "unread-mark-race":
            assert flag_ack_released.is_set()
        if args.case == "unread-mark-archive":
            assert not any(row["manual_bulk"] for row in read_operations), "Marked-only bulk clear invented a read receipt"
            assert (root / "runtime-unread-bulk-arm").exists() and (root / "runtime-unread-bulk-done").exists()
        if args.case == "unread-mark-empty":
            assert actor == "u_alice" and peer == "runtime_private_alice"
            assert not durable.state.conversations[peer].messages and not native["read_marker"]
        assert (root / "runtime-menu-conversationQuickMenu-Mark-as-unread.png").stat().st_size > 1000
    if args.case.startswith("preferences"):
        assert len(fixture_credentials) == 1 and not (fixture_credentials & set(durable.state.sessions))
        assert set(durable.state.sessions) == set(desktop_credentials.values())
        native = json.loads((root / "runtime-preferences-native.json").read_text(encoding="utf-8"))
        remote_state = json.loads((root / "runtime-preferences-controller.json").read_text(encoding="utf-8"))
        actor = "u_alice" if args.case in ("preferences", "preferences-expiry") else "u_bob"
        assert native["actor"] == remote_state["user_id"] == actor
        assert native["remote_version"] == remote_state["version"]
        assert durable.state.conversation_preference_versions[(actor, "conv_alice_bob")] == native["final_version"]
        assert native["final_version"] == native["initial_version"] + (2 if args.case == "preferences-race" else
                                                                 7 if args.case == "preferences-expiry" else 6)
        assert not native["pinned"] and not native["archived"] and native["muted_until_ms"] == 0
        assert not durable.conversation_flags_service.is_pinned(actor, "conv_alice_bob")
        assert not durable.conversation_flags_service.is_archived(actor, "conv_alice_bob")
        assert durable.block_mute_service.get_mute(actor, "conv_alice_bob") == 0
        other = "u_bob" if actor == "u_alice" else "u_alice"
        assert durable.state.conversation_preference_versions.get((other, "conv_alice_bob"), 0) == 0
        if args.case == "preferences-race":
            assert flag_ack_released.is_set(), "Original successful pin response did not leave its owned barrier"
    if args.case in ("remote-read", "read-race"):
        assert len(fixture_credentials) == 1 and not (fixture_credentials & set(durable.state.sessions))
        assert set(durable.state.sessions) == set(desktop_credentials.values())
        assert durable.state.conversations["conv_alice_bob"].read_markers["u_alice"] == original_read_target
        state = durable.chat_service.conversation_unread_state("conv_alice_bob", "u_alice")
        assert state and state.unread_count == (1 if args.case == "read-race" else 0)
        if args.case == "read-race":
            newer = [message for peer in durable.state.conversations.values() for message in peer.messages
                     if message.get("text") == "Runtime unread after read request"]
            assert len(newer) == 1 and newer[0]["sender_user_id"] == "u_bob"
    if args.case.startswith("auto-read"):
        own_reads = [row for row in read_operations if row["actor"] == "u_alice"]
        bob_reads = [row for row in read_operations if row["actor"] == "u_bob"]
        assert bob_reads and all(row["success"] and not row["unseen_contexts"] for row in bob_reads)
        alice_state = durable.chat_service.conversation_unread_state("conv_alice_bob", "u_alice")
        bob_state = durable.chat_service.conversation_unread_state("conv_alice_bob", "u_bob")
        assert bob_state and bob_state.unread_count == 0
        assert set(durable.state.sessions) == set(desktop_credentials.values())
        if args.case == "auto-read-visibility":
            assert not own_reads and alice_state and alice_state.unread_count == 1
            assert len(bob_reads) == 6, bob_reads
            assert all((root / f"runtime-auto-{name}-arm").exists()
                       and (root / f"runtime-auto-{name}-release").exists()
                       for name in ("hidden", "scroll", "minimized", "locked", "scheduled"))
            incoming = [row for row in durable.state.conversations["conv_alice_bob"].messages
                        if row.get("text", "").startswith("Runtime hidden ordinary ")]
            assert len(incoming) == 45 and all(row["sender_user_id"] == "u_alice" for row in incoming)
        else:
            assert own_reads and all(row["message_id"] == original_read_target for row in own_reads)
            assert durable.state.conversations["conv_alice_bob"].read_markers["u_alice"] == original_read_target
            assert alice_state and alice_state.unread_count == (1 if args.case == "auto-read-switch" else 0)
            if args.case == "auto-read-archive":
                assert "conv_alice_bob" in durable.state.archived_conversations.get("u_alice", set())
            if args.case == "auto-read-retry":
                assert failed_reads == 1 and len(own_reads) == 2 and not own_reads[0]["success"]
                assert own_reads[1]["success"] and failure_proof["before_count"] == failure_proof["after_count"] == 1
                assert failure_proof["before_marker"] == failure_proof["after_marker"]
                assert failure_proof["before_version"] == failure_proof["after_version"]
            else:
                assert len(own_reads) == 1 and own_reads[0]["success"] and failed_reads == 0
            if args.case == "auto-read-switch":
                newer = [row for row in durable.state.conversations["conv_alice_bob"].messages
                         if row.get("text") == "Runtime unread after automatic read"]
                assert len(newer) == 1 and newer[0]["sender_user_id"] == "u_bob"
    if args.initial_rules_failure:
        assert rules_load_refused and (root / "runtime-policy-get-refused").exists()
    if args.case == "badge-policy":
        rules = durable.notification_rules.get("u_alice")
        assert not rules["categories"]["private"]
        assert durable.chat_service.conversation_unread_state("conv_alice_bob", "u_bob").unread_count == 0
        assert set(durable.state.sessions) == set(desktop_credentials.values())
    if args.case == "badge":
        badge_messages = [message for peer in durable.state.conversations.values() for message in peer.messages
                          if message.get("text") == "Runtime second badge message"]
        assert len(badge_messages) == 1 and badge_messages[0]["sender_user_id"] == "u_bob"
        peer = durable.state.conversations["conv_alice_bob"]
        assert peer.read_markers["u_alice"] == badge_messages[0]["message_id"]
        assert peer.read_markers["u_bob"] == peer.messages[0]["message_id"]
        assert durable.chat_service.conversation_unread_state("conv_alice_bob", "u_bob").unread_count == 0
        assert set(durable.state.sessions) == set(desktop_credentials.values())
    if args.case == "switch" or args.case.startswith(("preferences", "unread-mark", "folder-", "mute-", "badge-policy")):
        incoming = [message for peer in durable.state.conversations.values() for message in peer.messages
                    if message.get("text") == "Runtime startup unseen Alice message"]
        assert len(incoming) == 1 and incoming[0]["sender_user_id"] == "u_bob"
    if args.case == "startup-adopt-disconnect":
        incoming = [message for peer in durable.state.conversations.values() for message in peer.messages
                    if message.get("text") == "Runtime buffered adoption disconnect"]
        assert len(incoming) == 1 and incoming[0]["sender_user_id"] == "u_bob"
        assert set(durable.state.sessions) == set(desktop_credentials.values())
    if args.case in old_send_cases:
        pending = [message for peer in durable.state.conversations.values() for message in peer.messages
                   if message.get("text") == old_send_text]
        assert len(pending) == 1 and pending[0]["sender_user_id"] == "u_alice"
        if args.legacy_archive_clean:
            assert (root / "runtime-legacy-primary-reasserted").exists()
            assert any(row["after_send_clear"] for row in legacy_archive_draft_writes)
            assert all(row["response_type"] == "draft_save_response"
                       and row["fresh_sqlite_text"] == "Alice private retained draft"
                       for row in legacy_archive_draft_writes)
    assert hashlib.sha256(binary.read_bytes()).hexdigest() == binary_hash
    captures = ("runtime-alice-draft", "runtime-bob-background-unread", "runtime-alice-returned",
                "runtime-bob-returned")
    if args.case in ("switch", "startup-adopt-disconnect") or args.case.startswith(("preferences", "unread-mark", "folder-", "mute-", "badge-policy")):
        captures += ("runtime-restarted-bob",)
        if args.case == "badge-policy":
            captures += ("runtime-after-badge-policy", "runtime-policy-restarted-bob")
        if args.case.startswith("mute-"):
            captures += ("runtime-after-" + args.case, "runtime-mute-picker")
            if args.case == "mute-failure":
                captures += ("runtime-mute-failed",)
        if args.case.startswith("folder-"):
            captures += ("runtime-after-" + args.case, "runtime-folder-restarted-alice")
            if args.case not in ("folder-race", "folder-old-ack"):
                captures += ("runtime-folder-filtered",)
            if args.case == "folder-locked":
                captures += ("runtime-folder-locked",)
            if args.case == "folder-closed":
                captures += ("runtime-folder-closed-archive",)
        if args.case.startswith("preferences"):
            captures += ("runtime-remote-" + args.case, "runtime-after-" + args.case)
            if args.case != "preferences-race":
                captures += ("runtime-preferences-archive",)
        if args.case.startswith("unread-mark"):
            captures += ("runtime-after-" + args.case,)
        if args.case == "startup-adopt-disconnect":
            captures += ("runtime-adoption-recovered-alice",)
    elif args.case == "logout":
        captures += ("runtime-after-bob-logout",)
    elif args.case == "reset":
        captures += ("runtime-after-local-reset",)
    elif args.case not in old_send_cases:
        captures += ("runtime-after-" + args.case,)
    if args.case == "mentions":
        captures = ("runtime-mentions-drawer-collapsed", "runtime-mentions-drawer-expanded",
                    "runtime-mentions-unread", "runtime-mentions-text-read",
                    "runtime-mentions-voice-unheard", "runtime-mentions-own-unheard", "runtime-after-mentions")
    if args.case == "read-all":
        captures = ("runtime-alice-draft", "runtime-account-read-menu", "runtime-after-account-read-all",
                    "runtime-current-account-read-menu", "runtime-after-current-account-read-all",
                    "runtime-before-archive-read-all", "runtime-after-archive-read-all")
    if args.case == "account-menu":
        captures = ("runtime-alice-draft", "runtime-inactive-account-menu", "runtime-account-copy-locked",
                    "runtime-account-context-activated", "runtime-current-account-empty-menu",
                    "runtime-account-context-complete")
    if args.case.startswith("account-logout"):
        captures = ("runtime-alice-draft", "runtime-inactive-logout-cancel-menu",
                    "runtime-inactive-logout-cancel",
                    "runtime-inactive-logout-confirm-menu", "runtime-inactive-logout-confirm",
                    "runtime-inactive-logout-complete", "runtime-inactive-logout-restarted")
        if args.case == "account-logout-failure":
            captures += ("runtime-inactive-logout-refused-confirm-menu",
                         "runtime-inactive-logout-refused-confirm",
                         "runtime-inactive-logout-failed")
        if args.case == "account-logout-lock":
            captures += ("runtime-inactive-logout-locked",)
        if args.case == "account-logout-locked-restart":
            captures = ("runtime-alice-draft", "runtime-inactive-logout-cancel-menu",
                        "runtime-inactive-logout-cancel", "runtime-inactive-logout-confirm-menu",
                        "runtime-inactive-logout-confirm", "runtime-inactive-logout-locked",
                        "runtime-inactive-logout-restarted")
    if args.case.startswith("admission-"):
        captures = ("runtime-alice-draft", "runtime-capacity-refused",
                    "runtime-capacity-archive-preserved", "runtime-capacity-retry")
    if window_case:
        initial_windows = ("runtime-windows-alice", "runtime-windows-alice-archive", "runtime-windows-bob")
        if args.case == "reply-close-windows":
            captures = ("runtime-alice-draft", *initial_windows, "runtime-reply-before-send",
                        "runtime-reply-reopened-alice", "runtime-reply-final-alice", "runtime-reply-final-bob")
        elif args.case == "account-windows":
            captures = ("runtime-alice-draft", *initial_windows, "runtime-windows-reuse-menu",
                        "runtime-windows-reopened-alice", "runtime-windows-locked-alice",
                        "runtime-windows-surviving-alice",
                        "runtime-windows-handoff-alice",
                        "runtime-windows-locked-bob", "runtime-windows-locked-archive",
                        "runtime-windows-final-alice", "runtime-windows-final-bob",
                        "runtime-windows-restarted-alice", "runtime-windows-restarted-bob")
        elif args.case == "account-logout-windows":
            captures += (*initial_windows, "runtime-windows-terminal-bob")
        elif args.case == "reset-windows":
            captures = ("runtime-alice-draft", *initial_windows,
                        "runtime-windows-reset-locked-alice", "runtime-windows-reset")
        else:
            captures = ("runtime-alice-draft", *initial_windows, "runtime-windows-terminal-bob")
    assert all((root / f"{name}.png").stat().st_size > 1000 for name in captures)
    (root / "result.json").write_text(json.dumps({
        "validation_type": "real-product-path", "binary_sha256": binary_hash,
        "native_captures": len(captures), "durable_messages": len(messages),
        "owned_read_controller_ended": args.case in ("remote-read", "read-race"),
        "owned_preference_controller_ended": args.case.startswith("preferences"),
        "owned_manual_mark_controller_ended": args.case in ("unread-mark", "unread-mark-race"),
        "owned_folder_controller_ended": args.case in ("folder-race", "folder-old-ack", "folder-conflict"),
        "synthetic_capacity_slots": args.case.startswith("admission-"),
        "direct_primary_entry_fixture": args.case == "admission-primary",
        "real_candidate_cleanup_and_retry": args.case.startswith("admission-"),
        "phase_outcomes": phase_outcomes,
        "account_window_scenario": window_case,
        "automatic_window_restoration_verified": False,
        "physical_capture_playback_or_rtp_verified": False,
        "pending_call_reservation_fixture": args.case == "account-windows",
        "real_cross_account_busy_decline_verified": args.case == "account-windows",
        "real_conference_cleanup_lifetime_verified": args.case == "account-windows",
        "synthetic_conference_media": args.case == "account-windows",
        "closed_reply_client_completion_verified": args.case == "reply-close-windows",
        "reply_completion_boundary": "Declared bounded client-completion timing fixture AFTER the real Reply "
                                     "result returns, BEFORE GUI completion post. Original provider/socket stays free "
                                     "for actual handoff/draft ACK. This is not a held network reply.",
        "conference_membership_boundary": "Online membership before/after real leave; SQLite reload verifies "
                                          "conference metadata and authorizations, not persistent room occupancy.",
        "restart_boundary": (
            "Both saved accounts resume on original credentials; a second primary is manually reopened. "
            "Automatic multiwindow restoration remains unverified. Service stayed live; fresh SQLite object reload only."
            if args.case == "account-windows" else
            "Owned client physically terminated after locked end with catalogue unchanged; normal unlocked "
            "restart rejects the captured expired Alice credential and persists onlyBob. Service remained live; "
            "fresh SQLite object reload is not a service PID restart."
            if args.case == "account-logout-locked-restart" else
            "Only remaining Bob resumes after native inactive logout; the captured Alice SID ends "
            "while her other authorization survives."
            if args.case.startswith("account-logout") else
            "Real adoption socket loss retains the saved credential; explicit retry uses the same SID and a new provider."
            if args.case == "startup-adopt-disconnect" else
            "Both saved accounts recover before visiting; inactive Alice receives real Bob push/unread while Bob stays selected."
            if args.case == "switch" or args.case.startswith(("preferences", "unread-mark", "folder-", "mute-", "badge-policy")) else "No restart in this scenario."
        ),
    }, indent=2) + "\n", encoding="utf-8")
    print("retained native accounts, provider reuse, background unread, drafts, cache and restart ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

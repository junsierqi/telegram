"""Run the actual native Invitation Share page against owned persistent Python service."""
from __future__ import annotations

import argparse
from copy import deepcopy
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_desktop_story_album_sharing import cache_replacement_fault
from scripts.validate_story_management import request
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType as T, ServiceError

CASES = ("copy", "cancel", "send", "rich", "silent", "parent-close", "load-failure",
         "sender-block", "link-deleted", "prepare-close", "prepare-covered", "prepare-switch", "cache-failure", "schedule", "reminder", "admission", "send-switch", "send-close", "recovery")


def run_case(args: argparse.Namespace, evidence: Path, storage: str, theme: str, mode: str) -> dict:
    evidence.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix="native-invitation-sharing-") as temporary:
        path = Path(temporary)
        storage_options = {"state_file" if storage == "json" else "db_file": str(path / storage)}
        app = ServerApplication(**storage_options)
        contact = app.auth_service.register(username="invitationsharetarget", password="invitationsharetarget_pw",
            display_name="Owned Invitation Contact", device_id="owned-invitation-contact")["user_id"]
        dropped = []

        def configure(server) -> None:
            if mode == "recovery":
                dropped.append(drop_first_reply(server, lambda frame: (
                    frame.get("type") == "message_deliver"
                    and not frame.get("correlation_id", "").startswith("push_")
                    and frame.get("payload", {}).get("text", "").startswith("telegram-like://join/")), "message_id"))

        with local_server(app, configure) as endpoint:
            with Peer(endpoint) as alice:
                alice.login("alice")
                source = request(alice, T.CONVERSATION_CREATE,
                    {"peer_kind": args.source_kind, "title": "Owned invitation source",
                     "participant_user_ids": [contact] if args.source_kind == "group" else []}, "conversation_updated")
                source_id = source["conversation_id"]
                link = {}
                request(alice, T.CONTACT_ADD, {"target_user_id": contact}, "contact_list_response")
                request(alice, T.FORMATTED_DRAFT_SAVE_REQUEST, {
                    "conversation_id": "conv_alice_bob", "text": "Independent Invitation composer",
                    "formatting": {"spans": [], "blocks": []},
                }, "draft_save_response")
            original = app.dispatch
            observations = []
            faults = []
            errors = []
            held = []
            initial_conversations = set(app.state.conversations)
            stopped = threading.Event()

            def wait_file(name: str, seconds: float = 45) -> bool:
                deadline = time.monotonic() + seconds
                while not (evidence / name).is_file():
                    if stopped.wait(.005):
                        return False
                    if time.monotonic() > deadline:
                        raise TimeoutError("Owned Invitation fixture signal missing: " + name)
                return True

            def dispatch(message: dict, **kwargs) -> dict:
                kind = message.get("type")
                sending = kind in (T.MESSAGE_SEND.value, T.MESSAGE_SEND_FORMATTED.value)
                hold_before = mode == "admission" and sending and not held
                if hold_before:
                    held.append("before-first-message-dispatch")
                    (evidence / "sharing-send-held").write_text("ready", encoding="utf-8")
                    assert wait_file("sharing-send-release", 3), "Owned Invitation send hold cancelled"
                result = original(message, **kwargs)
                if kind in (T.INVITE_LINK_CREATE_REQUEST.value, T.INVITE_LINK_PRIMARY_REQUEST.value) \
                        and result.get("type") in ("invite_link_create_response", "invite_link_primary_response"):
                    link.update(result["payload"])
                    link["id"] = link["invite_id"]
                    link["url"] = "telegram-like://join/" + link["token"]
                if mode == "load-failure" and kind == T.INVITE_LINK_SOURCE_REQUEST.value \
                        and (evidence / "sharing-opening").exists() and not faults:
                    faults.append("owned-initial-source-response")
                    result = app._error_response(correlation_id=message["correlation_id"],
                        session_id=message["session_id"], actor_user_id=message["actor_user_id"],
                        message=ServiceError(ErrorCode.UNKNOWN, "Owned Invitation source read failed"))
                if kind in (T.INVITE_LINK_SOURCE_REQUEST.value, T.INVITE_LINK_REDEEM_REQUEST.value,
                            T.INVITE_LINK_CREATE_REQUEST.value, T.INVITE_LINK_PRIMARY_REQUEST.value,
                            T.JOIN_REQUEST_RESOLVE_REQUEST.value,
                            T.MESSAGE_TEXT_PREFLIGHT_REQUEST.value, T.MESSAGE_SEND.value, T.MESSAGE_SEND_FORMATTED.value,
                            T.CONVERSATION_OPEN_DIRECT_REQUEST.value):
                    observations.append({"type": kind, "actor": message.get("actor_user_id"),
                                         "payload": deepcopy(message.get("payload", {})), "response": deepcopy(result)})
                sends = [row for row in observations if row["type"] in (T.MESSAGE_SEND.value, T.MESSAGE_SEND_FORMATTED.value)
                         and row["response"].get("type") == "message_deliver"]
                expected = 1 if mode in ("reminder", "recovery") else 3
                if len(sends) >= expected:
                    (evidence / "sharing-delivered").write_text("ready", encoding="utf-8")
                if mode in ("send-switch", "send-close") and sending and not held:
                    held.append("committed-first-message-response")
                    (evidence / "sharing-send-held").write_text("ready", encoding="utf-8")
                    assert wait_file("sharing-send-release", 3), "Owned Invitation committed send hold cancelled"
                if mode.startswith("prepare-") and kind == T.MESSAGE_TEXT_PREFLIGHT_REQUEST.value \
                        and message.get("payload", {}).get("text", "").startswith(link["url"] + "\n"):
                    (evidence / "sharing-preflight-held").write_text("ready", encoding="utf-8")
                    assert wait_file("sharing-preflight-release", 3), "Owned preflight hold cancelled"
                    (evidence / "sharing-preflight-released").write_text("ready", encoding="utf-8")
                return result

            def mutate_source() -> None:
                try:
                    if mode in ("sender-block", "link-deleted"):
                        if not wait_file("sharing-ready"):
                            return
                        with Peer(endpoint) as owner:
                            owner.login("alice")
                            if mode == "sender-block":
                                request(owner, T.BLOCK_USER_REQUEST, {"target_user_id": "u_bob"}, "block_user_ack")
                            else:
                                request(owner, T.INVITE_LINK_REVOKE_REQUEST,
                                    {"conversation_id": source_id, "invite_id": link["id"]}, "invite_link_revoke_response")
                        (evidence / "sharing-policy-changed").write_text("ready", encoding="utf-8")
                    elif mode == "cache-failure":
                        if not wait_file("sharing-ready"):
                            return
                        state = json.loads((evidence / "sharing-client-state.json").read_text(encoding="utf-8"))
                        target = Path(state["cache_path"])
                        original_bytes = target.read_bytes()
                        with cache_replacement_fault(target, evidence):
                            faults.append("owned-cache-replacement-denied")
                            (evidence / "sharing-cache-blocked").write_text("ready", encoding="utf-8")
                            if not wait_file("sharing-cache-fault-observed"):
                                return
                            assert target.read_bytes() == original_bytes
                        (evidence / "sharing-cache-released").write_text("ready", encoding="utf-8")
                except Exception as failure:
                    errors.append(type(failure).__name__ + ": " + str(failure))

            app.dispatch = dispatch
            (evidence / "invitation-sharing-input.json").write_text(json.dumps({"case": "share-" + mode,
                "url": "", "source_conversation_id": source_id, "primary": args.primary,
                "approval": args.approval, "active_draft": "Independent Invitation composer", "contact_user_id": contact}), encoding="utf-8")
            settings = evidence / "Telegram-like"
            settings.mkdir()
            (settings / "app_desktop_workflow_test.ini").write_text(
                "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n", encoding="utf-8")
            env = {key: value for key, value in os.environ.items()
                   if not key.upper().startswith(("QT_", "QML_", "TELEGRAM_"))}
            env.update(XDG_CONFIG_HOME=str(evidence), QT_QPA_PLATFORM=args.platform, QT_SCALE_FACTOR=str(args.scale_factor),
                QT_PLUGIN_PATH=str(args.qt_bin.parent / "plugins"),
                QT_QPA_PLATFORM_PLUGIN_PATH=str(args.qt_bin.parent / "plugins/platforms"))
            env["PATH"] = str(args.qt_bin) + os.pathsep + env.get("PATH", "")
            if os.name == "nt" and args.platform == "offscreen":
                env["QT_QPA_FONTDIR"] = str(Path(env.get("SystemRoot", "C:/Windows")) / "Fonts")
            cache = evidence / "cache" / "owned-invitation-cache"
            cache.parent.mkdir()
            command = [str(args.binary.resolve()), "--ui-invitation-link-sharing-smoke", "--host", endpoint[0],
                "--port", str(endpoint[1]), "--user", "alice", "--password", "alice_pw", "--device", "native-invitation-sharing",
                "--cache-file", str(cache), "--smoke-save-dir", str(evidence)]
            worker = threading.Thread(target=mutate_source)
            worker.start()
            started = time.monotonic()
            status = {"exit": None, "timeout_seconds": 60, "command": command}
            output = ""
            try:
                result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True,
                    text=True, encoding="utf-8", errors="replace", timeout=60)
                output = result.stdout + result.stderr
                status.update(exit=result.returncode, seconds=time.monotonic() - started)
                if mode == "recovery" and result.returncode == 0:
                    (evidence / "first-original.log").write_text(output, encoding="utf-8")
                    (evidence / "first-original-status.json").write_text(json.dumps(status, indent=2), encoding="utf-8")
                    first_input = json.loads((evidence / "invitation-sharing-input.json").read_text(encoding="utf-8"))
                    first_input["phase"] = "restore"
                    first_input["url"] = link["url"]
                    (evidence / "invitation-sharing-input.json").write_text(json.dumps(first_input), encoding="utf-8")
                    restarted = time.monotonic()
                    result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True,
                        text=True, encoding="utf-8", errors="replace", timeout=60)
                    output = result.stdout + result.stderr
                    status.update(exit=result.returncode, seconds=time.monotonic() - restarted, phase="restore")
            except subprocess.TimeoutExpired as failure:
                status.update(timed_out=True, seconds=time.monotonic() - started)
                output = "".join(value.decode("utf-8", errors="replace") if isinstance(value, bytes)
                                 else value or "" for value in (failure.stdout, failure.stderr))
                raise
            finally:
                stopped.set()
                worker.join(timeout=5)
                (evidence / "original.log").write_text(output, encoding="utf-8")
                (evidence / "original-status.json").write_text(json.dumps(status, indent=2), encoding="utf-8")
                (evidence / "observations.json").write_text(json.dumps(observations, indent=2), encoding="utf-8")
            assert not errors, errors
            assert status["exit"] == 0 and "[ok] actual native Invitation sharing " + mode in output, output[-1800:]
            if args.expected_qt_version:
                assert "[qt-version] compile=" + args.expected_qt_version + " runtime=" + args.expected_qt_version in output
            sends = [row for row in observations if row["type"] in (T.MESSAGE_SEND.value, T.MESSAGE_SEND_FORMATTED.value)]
            assert not any(row["type"] == T.INVITE_LINK_REDEEM_REQUEST.value for row in observations), "Source check recorded visit"
            actual = app.state.conversations[source_id]
            assert link and link["conversation_id"] == source_id and link["approval_required"] is args.approval
            assert not actual.join_requests and "u_bob" not in actual.participant_user_ids
            if mode == "link-deleted":
                assert link["id"] not in actual.invite_links
            else:
                assert len(actual.invite_links) == 1 and link["id"] in actual.invite_links
            assert bool(actual.invite_links.get(link["id"]) and actual.invite_links[link["id"]].permanent_token) == (args.primary and mode != "link-deleted")
            if mode in ("send", "rich", "silent", "load-failure", "schedule", "reminder", "admission", "send-switch", "send-close", "recovery"):
                expected = 1 if mode in ("reminder", "recovery") else 3
                assert len(sends) == (2 if mode == "recovery" else expected)
                assert len({row["payload"]["request_id"] for row in sends}) == expected
                for row in sends:
                    assert row["actor"] == "u_alice"
                    payload = row["payload"]
                    assert payload["text"] == link["url"] + "\n\U0001f680Hello" and payload["clear_draft"] is False
                    assert bool(payload.get("silent")) == (mode == "silent")
                    if mode == "rich":
                        assert payload["formatting"]["spans"] == [{"offset": len(link["url"]) + 3, "length": 5, "tags": "**"}]
                    if mode in ("schedule", "reminder"):
                        assert int(time.time() * 1000) + 23 * 3600000 < payload["scheduled_at_ms"] < int(time.time() * 1000) + 25 * 3600000
                    else:
                        assert payload.get("scheduled_at_ms", 0) == 0
                assert len(app.state.message_send_receipts) == expected
                restored = ServerApplication(**storage_options)
                assert set(restored.state.message_send_receipts) == set(app.state.message_send_receipts)
                if mode == "recovery":
                    assert dropped and len(dropped[0]) == 1
                    first = json.loads((evidence / "invitation-recovery-first.json").read_text(encoding="utf-8"))
                    resumed = json.loads((evidence / "invitation-recovery-restore.json").read_text(encoding="utf-8"))
                    assert first["client_pid"] != resumed["client_pid"]
                    assert first["request_id"] == resumed["request_id"] == sends[0]["payload"]["request_id"]
                    assert sends[0]["response"]["payload"]["message_id"] == sends[1]["response"]["payload"]["message_id"]
                if mode in ("admission", "send-switch", "send-close"):
                    originals = json.loads((evidence / "sharing-original-operations.json").read_text(encoding="utf-8"))
                    assert {row["request_id"] for row in originals} == {row["payload"]["request_id"] for row in sends}
            else:
                assert not sends and not app.state.message_send_receipts
                if mode in ("copy", "cancel", "parent-close", "prepare-close", "prepare-covered", "prepare-switch"):
                    assert set(app.state.conversations) == initial_conversations
            with Peer(endpoint) as owner:
                owner.login("alice")
                drafts = request(owner, T.DRAFT_LIST_REQUEST, {}, "draft_list_response")["drafts"]
                assert any(row["conversation_id"] == "conv_alice_bob" and row["text"] == "Independent Invitation composer"
                           for row in drafts)
            if mode in ("send", "rich"):
                delivered = next(row for row in sends if row["payload"]["conversation_id"] == "conv_alice_bob")
                def native_receiver(phase: str, user: str) -> None:
                    folder = evidence / phase
                    folder.mkdir()
                    receiver_settings = folder / "Telegram-like"
                    receiver_settings.mkdir()
                    (receiver_settings / "app_desktop_workflow_test.ini").write_text(
                        "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n",
                        encoding="utf-8")
                    (folder / "invitation-sharing-input.json").write_text(json.dumps({
                        "case": "share-" + phase, "url": link["url"], "source_conversation_id": source_id,
                        "message_id": delivered["response"]["payload"]["message_id"],
                        "approval": args.approval}), encoding="utf-8")
                    receiver_env = dict(env, XDG_CONFIG_HOME=str(folder))
                    receiver_command = [str(args.binary.resolve()), "--ui-invitation-link-sharing-smoke",
                        "--host", endpoint[0], "--port", str(endpoint[1]), "--user", user,
                        "--password", user + "_pw", "--device", "native-invitation-" + phase,
                        "--cache-file", str(folder / "cache"), "--smoke-save-dir", str(folder)]
                    try:
                        result = subprocess.run(receiver_command, cwd=ROOT, env=receiver_env,
                            capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60)
                    finally:
                        (evidence / "observations.json").write_text(json.dumps(observations, indent=2), encoding="utf-8")
                    (folder / "original.log").write_text(result.stdout + result.stderr, encoding="utf-8")
                    (folder / "original-status.json").write_text(json.dumps({"exit": result.returncode,
                        "command": receiver_command}), encoding="utf-8")
                    assert result.returncode == 0 and "[ok] actual native Invitation sharing " + phase in result.stdout, result.stderr[-2000:]
                native_receiver("receiver", "bob")
                if args.approval:
                    assert "u_bob" in actual.join_requests and "u_bob" not in actual.participant_user_ids
                    pending = ServerApplication(**storage_options).state.conversations[source_id]
                    assert "u_bob" in pending.join_requests and "u_bob" not in pending.participant_user_ids
                    native_receiver("approve", "alice")
                assert "u_bob" in actual.participant_user_ids and not actual.join_requests
                restarted = ServerApplication(**storage_options).state.conversations[source_id]
                assert "u_bob" in restarted.participant_user_ids and not restarted.join_requests
            assert list(evidence.glob("invitation-*.png")), "Actual page captures missing"
            return {"passed": True, "case": mode, "storage": storage, "theme": theme,
                    "single_issued_source": True, "no_implicit_join": True, "send_count": len(sends), "original_exit": status["exit"]}


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--expected-qt-version", default="")
    parser.add_argument("--scale-factor", type=float, default=1)
    parser.add_argument("--case", choices=("all", *CASES), default="all")
    parser.add_argument("--storage", choices=("both", "json", "sqlite"), default="both")
    parser.add_argument("--theme", choices=("both", "light", "dark"), default="both")
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--source-kind", choices=("group", "channel"), default="group")
    parser.add_argument("--primary", action="store_true")
    parser.add_argument("--approval", action="store_true")
    args = parser.parse_args()
    if args.primary and (args.source_kind != "channel" or args.approval):
        parser.error("The owned primary entry requires a channel with direct joining")
    root = (args.evidence_dir or Path(tempfile.mkdtemp(prefix="invitation-native-evidence-"))).resolve()
    root.mkdir(parents=True, exist_ok=True)
    results = []
    for storage in ("json", "sqlite") if args.storage == "both" else (args.storage,):
        for theme in ("light", "dark") if args.theme == "both" else (args.theme,):
            for mode in CASES if args.case == "all" else (args.case,):
                results.append(run_case(args, root / (storage + "-" + theme + "-" + mode), storage, theme, mode))
                (root / "progress.json").write_text(json.dumps(results, indent=2), encoding="utf-8")
                print("[ok] actual native Invitation sharing " + storage + " " + theme + " " + mode, flush=True)
    (root / "proof.json").write_text(json.dumps({"passed": True, "cases": results,
        "boundary": "Named actual native cases only; manual original-page inspection and overall/platform acceptance separate."},
        indent=2), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

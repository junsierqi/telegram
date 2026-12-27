"""Exercise actual native album Share against the owned persistent Python service.

Retain original process exits, unedited captures and authoritative observations.
This driver accepts only the named scenarios it actually executes.
"""
from __future__ import annotations

import argparse
from contextlib import contextmanager
from copy import deepcopy
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import sys
import tempfile
import threading
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_story_album_links import create_album, get_link, publish
from scripts.validate_story_album_sharing import domain_snapshot, rich_message
from scripts.validate_story_management import request
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType as T, ServiceError

CASES = ("copy", "cancel", "send", "rich", "silent", "parent-close",
         "receiver", "receiver-rich", "receiver-spoiler", "receiver-drag", "load-failure",
         "schedule", "reminder", "sender-block", "link-changed", "prepare-close", "prepare-covered",
         "prepare-switch", "admission", "cache-failure", "send-switch", "send-close", "recovery", "receiver-playback",
         "receiver-context", "receiver-covered", "receiver-revoked")
PROTECTED_CASES = {"admission", "cache-failure", "send-switch", "send-close", "recovery"}


@contextmanager
def cache_replacement_fault(path: Path, root: Path):
    """Deny replacement only inside this explicitly owned test directory."""
    assert path.resolve().is_relative_to(root.resolve()) and path.is_file()
    if os.name == "nt":
        import ctypes
        from ctypes import wintypes

        kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        create = kernel.CreateFileW
        create.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p,
                           wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
        create.restype = wintypes.HANDLE
        kernel.CloseHandle.argtypes = [wintypes.HANDLE]
        kernel.CloseHandle.restype = wintypes.BOOL
        handle = create(str(path), 0x80000000, 1 | 2, None, 3, 0x80, None)
        assert handle and handle != ctypes.c_void_p(-1).value, "Owned cache replacement denial failed"
        try:
            yield
        finally:
            assert kernel.CloseHandle(handle)
    else:
        if os.geteuid() == 0:
            raise RuntimeError("Owned cache permission fault requires a non-root process; no pass inferred")
        permissions = stat.S_IMODE(path.parent.stat().st_mode)
        path.parent.chmod(permissions & ~(stat.S_IWUSR | stat.S_IWGRP | stat.S_IWOTH))
        try:
            yield
        finally:
            path.parent.chmod(permissions)


def run_case(args: argparse.Namespace, evidence: Path, kind: str, theme: str, mode: str) -> dict:
    evidence.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix="native-album-sharing-") as temporary:
        workspace = Path(temporary)
        storage = {"state_file" if kind == "json" else "db_file": str(workspace / ("state." + kind))}
        media = workspace / "media"
        app = ServerApplication(**storage, attachment_dir=str(media))
        contact = app.auth_service.register(username="sharetarget", password="sharetarget_pw",
            display_name="Owned Contact Only", device_id="owned-native-contact")["user_id"]
        dropped = []

        def configure(server) -> None:
            if mode == "recovery":
                dropped.append(drop_first_reply(server, lambda frame: (
                    frame.get("type") == "message_deliver"
                    and not frame.get("correlation_id", "").startswith("push_")
                    and frame.get("payload", {}).get("text", "").startswith("telegram-like://user/")), "message_id"))

        with local_server(app, configure) as endpoint:
            with Peer(endpoint) as alice:
                alice.login("alice")
                album = create_album(alice, [publish(alice), publish(alice, video=True)])
                link = get_link(alice, album["album_id"])
                request(alice, T.CONTACT_ADD, {"target_user_id": contact}, "contact_list_response")
                request(alice, T.FORMATTED_DRAFT_SAVE_REQUEST, {"conversation_id": "conv_alice_bob",
                    "text": "Independent original composer draft", "formatting": {"spans": [], "blocks": []}},
                    "draft_save_response")
                if mode.startswith("receiver"):
                    text, formatting = rich_message(link["url"])
                    if mode == "receiver-spoiler":
                        formatting = {"spans": [{"offset": 0, "length": len(link["url"]), "tags": "||"}], "blocks": []}
                    elif mode != "receiver-rich":
                        formatting = {"spans": [], "blocks": []}
                    request(alice, T.MESSAGE_SEND_FORMATTED, {"conversation_id": "conv_alice_bob",
                        "text": text, "formatting": formatting, "clear_draft": False,
                        "request_id": "owned-native-receiver-seed"}, "message_deliver")
            draft = deepcopy(app.drafts_service.get("u_alice", "conv_alice_bob"))
            conversations = deepcopy(app.state.conversations)
            receipts = deepcopy(app.state.message_send_receipts)
            original = app.dispatch
            observations = []
            share_baseline = []
            dispatch_lock = threading.RLock()
            stopped = threading.Event()
            held = []
            fixture_errors = []
            faults = []

            def hold(label: str) -> None:
                (evidence / (label + "-held")).write_text("ready", encoding="utf-8")
                deadline = time.monotonic() + 3
                while not (evidence / (label + "-release")).is_file():
                    if stopped.wait(.005) or time.monotonic() > deadline:
                        raise TimeoutError("Owned sharing hold exceeded its original RPC budget")
                (evidence / (label + "-released")).write_text("ready", encoding="utf-8")

            def dispatch(message: dict, **kwargs) -> dict:
                kind_value = message.get("type")
                is_send = kind_value in (T.MESSAGE_SEND.value, T.MESSAGE_SEND_FORMATTED.value)
                if mode == "admission" and is_send and not held:
                    held.append("before-first-message-dispatch")
                    hold("sharing-send")
                post_hold = None
                with dispatch_lock:
                    if kind_value == T.STORY_ALBUM_LINK_REQUEST.value and not share_baseline:
                        # The normal signed-in window may mark its initial chat read.
                        # Bind Copy/Cancel checks to the first actual Share request.
                        share_baseline.append(deepcopy(app.state.conversations))
                    if kind_value == T.MESSAGE_TEXT_PREFLIGHT_REQUEST.value:
                        before = domain_snapshot(app)
                        with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("Native preflight saved")):
                            with patch.object(app, "_rate_check", side_effect=AssertionError("Native preflight consumed rate quota")):
                                response = original(message, **kwargs)
                        assert domain_snapshot(app) == before
                    else:
                        response = original(message, **kwargs)
                    if mode == "load-failure" and kind_value == T.STORY_ALBUM_LINK_REQUEST.value and not faults:
                        faults.append("owned-initial-link-reply")
                        response = app._error_response(correlation_id=message["correlation_id"],
                            session_id=message["session_id"], actor_user_id=message["actor_user_id"],
                            message=ServiceError(ErrorCode.UNKNOWN, "Owned initial album link response failure"))
                    if kind_value in (T.MESSAGE_TEXT_PREFLIGHT_REQUEST.value, T.MESSAGE_SEND.value, T.MESSAGE_SEND_FORMATTED.value,
                                      T.CONVERSATION_OPEN_DIRECT_REQUEST.value, T.STORY_ALBUM_LINK_REQUEST.value,
                                      T.STORY_ALBUM_RESOLVE_REQUEST.value):
                        observations.append(dict(type=kind_value, actor=message.get("actor_user_id"),
                            payload=deepcopy(message.get("payload", {})), response=deepcopy(response)))
                    sends = [row for row in observations if row["type"] in (T.MESSAGE_SEND.value, T.MESSAGE_SEND_FORMATTED.value)
                             and row["response"]["type"] == "message_deliver"]
                    expected = 1 if mode in ("reminder", "recovery") else 3
                    if len(sends) == expected:
                        (evidence / "sharing-acknowledged").write_text("ready", encoding="utf-8")
                    if len(sends) == expected and mode not in ("schedule", "reminder"):
                        (evidence / "sharing-delivered").write_text("ready", encoding="utf-8")
                    prepared = kind_value == T.MESSAGE_TEXT_PREFLIGHT_REQUEST.value and (
                        message.get("payload", {}).get("text", "").startswith(link["url"] + "\n"))
                    if mode in ("prepare-close", "prepare-covered", "prepare-switch") and prepared and not held:
                        held.append("actual-preparation-response")
                        post_hold = "sharing-preflight"
                    elif mode == "receiver-covered" and kind_value == T.STORY_ALBUM_RESOLVE_REQUEST.value and not held:
                        held.append("actual-receiver-resolve-response")
                        post_hold = "sharing-receiver"
                    elif mode in ("send-switch", "send-close") and is_send and not held:
                        held.append("actual-committed-first-message-response")
                        post_hold = "sharing-send"
                # Other authenticated devices must remain usable during the hold.
                if post_hold:
                    hold(post_hold)
                return response

            def wait_file(name: str) -> bool:
                deadline = time.monotonic() + 45
                while not (evidence / name).is_file():
                    if stopped.wait(.005):
                        return False
                    if time.monotonic() > deadline:
                        raise TimeoutError("Owned sharing fixture readiness missing: " + name)
                return True

            def change_source() -> None:
                try:
                    if mode in ("sender-block", "link-changed"):
                        if not wait_file("sharing-ready"):
                            return
                        with Peer(endpoint) as owner:
                            owner.login("alice")
                            if mode == "sender-block":
                                request(owner, T.BLOCK_USER_REQUEST, {"target_user_id": "u_bob"}, "block_user_ack")
                            else:
                                request(owner, T.PROFILE_USERNAME_UPDATE_REQUEST,
                                    {"username": "albumpubliczz"}, "profile_response")
                        (evidence / "sharing-policy-changed").write_text("ready", encoding="utf-8")
                    elif mode == "receiver-revoked":
                        if not wait_file("sharing-receiver-ready"):
                            return
                        with Peer(endpoint) as owner:
                            owner.login("alice")
                            albums = request(owner, T.STORY_ALBUMS_REQUEST, {}, "story_albums_response")
                            request(owner, T.STORY_ALBUM_MUTATE_REQUEST, {"operation": "delete",
                                "album_id": album["album_id"], "revision": albums["revision"]}, "story_albums_response")
                        (evidence / "sharing-receiver-revoked").write_text("ready", encoding="utf-8")
                    elif mode == "cache-failure":
                        if not wait_file("sharing-ready"):
                            return
                        state = json.loads(
                            (evidence / "sharing-client-state.json").read_text(encoding="utf-8")
                        )
                        target = Path(state["cache_path"])
                        before = target.read_bytes()
                        with cache_replacement_fault(target, evidence):
                            faults.append("owned-cache-replacement-denied")
                            (evidence / "sharing-cache-blocked").write_text("ready", encoding="utf-8")
                            if not wait_file("sharing-cache-fault-observed"):
                                return
                            assert target.read_bytes() == before
                            assert not any(row["type"] in (T.MESSAGE_SEND.value, T.MESSAGE_SEND_FORMATTED.value)
                                           for row in observations)
                            assert app.state.message_send_receipts == receipts
                        (evidence / "sharing-cache-released").write_text("ready", encoding="utf-8")
                except Exception as failure:
                    fixture_errors.append(type(failure).__name__ + ": " + str(failure))

            app.dispatch = dispatch
            (evidence / "profile-stories-input.json").write_text(json.dumps(dict(case="share-" + mode,
                contact_user_id=contact, url=link["url"], album_id=album["album_id"],
                active_draft="Independent original composer draft", cache_enabled=args.cache_mode == "enabled",
                story_ids=[row["story_id"] for row in album["stories"]])), encoding="utf-8")
            settings = evidence / "Telegram-like"
            settings.mkdir()
            (settings / "app_desktop_workflow_test.ini").write_text(
                "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n", encoding="utf-8")
            environment = {key: value for key, value in os.environ.items()
                           if not key.upper().startswith(("QT_", "QML_", "TELEGRAM_"))}
            environment.update(XDG_CONFIG_HOME=str(evidence), QT_QPA_PLATFORM=args.platform, QT_SCALE_FACTOR="1",
                QT_PLUGIN_PATH=str(args.qt_bin.parent / "plugins"),
                QT_QPA_PLATFORM_PLUGIN_PATH=str(args.qt_bin.parent / "plugins/platforms"))
            if os.name == "nt" and args.platform == "offscreen":
                environment["QT_QPA_FONTDIR"] = str(Path(environment.get("SystemRoot", "C:/Windows")) / "Fonts")
            environment["PATH"] = str(args.qt_bin) + os.pathsep + environment.get("PATH", "")
            cache = evidence / "cache" / "owned-chat-cache"
            cache.parent.mkdir()
            username = "bob" if mode.startswith("receiver") else "alice"
            command = [str(args.binary.resolve()), "--ui-profile-stories-smoke", "--host", endpoint[0],
                "--port", str(endpoint[1]), "--user", username, "--password", username + "_pw", "--device", "native-sharing",
                "--cache-file", str(cache) if args.cache_mode == "enabled" else "", "--smoke-save-dir", str(evidence)]
            started = time.monotonic()
            output = ""
            status = dict(exit=None, timed_out=False, timeout_seconds=60)
            worker = threading.Thread(target=change_source)
            worker.start()
            try:
                result = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True,
                    text=True, encoding="utf-8", errors="replace", timeout=60)
                output = result.stdout + result.stderr
                status = dict(exit=result.returncode, timed_out=False, seconds=time.monotonic() - started,
                              timeout_seconds=60, command=command)
            except subprocess.TimeoutExpired as failure:
                output = "".join(value.decode("utf-8", errors="replace") if isinstance(value, bytes)
                                 else value or "" for value in (failure.stdout, failure.stderr))
                status = dict(exit=None, timed_out=True, timeout_seconds=60, seconds=time.monotonic() - started)
                raise
            finally:
                stopped.set()
                worker.join(timeout=5)
                (evidence / "original-native.log").write_text(output, encoding="utf-8")
                (evidence / "original-native-status.json").write_text(json.dumps(status, indent=2) + "\n")
                (evidence / "service-observations.json").write_text(json.dumps(observations, indent=2) + "\n")
                (evidence / "fixture-observations.json").write_text(json.dumps(dict(held=held, faults=faults,
                    errors=fixture_errors, worker_stopped=not worker.is_alive()), indent=2) + "\n")
            print(output, end="", flush=True)
            assert result.returncode == 0, evidence / "original-native.log"
            assert not fixture_errors and not worker.is_alive()
            qt = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", output)
            assert qt and qt.groups() == (args.expected_qt_version, args.expected_qt_version)
            recovery = None
            if mode == "recovery":
                first = json.loads(
                    (evidence / "sharing-recovery-first.json").read_text(encoding="utf-8")
                )
                durable = ServerApplication(**storage, attachment_dir=str(media))
                original_receipt = durable.state.message_send_receipts[("u_alice", first["request_id"])]
                assert dropped == [[original_receipt.message_id]]
                assert len(observations) and len([row for row in observations if row["type"] in (
                    T.MESSAGE_SEND.value, T.MESSAGE_SEND_FORMATTED.value)]) == 1
                input_path = evidence / "profile-stories-input.json"
                restore_settings = json.loads(input_path.read_text(encoding="utf-8"))
                restore_settings["phase"] = "restore"
                input_path.write_text(json.dumps(restore_settings), encoding="utf-8")
                restore_started = time.monotonic()
                restore_status = dict(exit=None, timed_out=False, timeout_seconds=60, command=command)
                restore_output = ""
                try:
                    restored = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True,
                        text=True, encoding="utf-8", errors="replace", timeout=60)
                    restore_output = restored.stdout + restored.stderr
                    restore_status.update(exit=restored.returncode, seconds=time.monotonic() - restore_started)
                except subprocess.TimeoutExpired as failure:
                    restore_output = "".join(value.decode("utf-8", errors="replace") if isinstance(value, bytes)
                        else value or "" for value in (failure.stdout, failure.stderr))
                    restore_status.update(timed_out=True, seconds=time.monotonic() - restore_started)
                    raise
                finally:
                    (evidence / "original-native-restore.log").write_text(restore_output, encoding="utf-8")
                    (evidence / "original-native-restore-status.json").write_text(json.dumps(restore_status, indent=2) + "\n")
                    (evidence / "service-observations.json").write_text(json.dumps(observations, indent=2) + "\n")
                assert restored.returncode == 0, evidence / "original-native-restore.log"
                restore_qt = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", restore_output)
                assert restore_qt and restore_qt.groups() == (args.expected_qt_version, args.expected_qt_version)
                recovered = json.loads(
                    (evidence / "sharing-recovery-restore.json").read_text(encoding="utf-8")
                )
                assert first["client_pid"] != recovered["client_pid"]
                assert recovered["request_id"] == first["request_id"] and recovered["message_id"] == original_receipt.message_id
                assert recovered["actual_retry"] and recovered["double_retry_clicked"] and recovered["one_local_message"]
                durable = ServerApplication(**storage, attachment_dir=str(media))
                assert durable.state.message_send_receipts[("u_alice", first["request_id"])] == original_receipt
                assert durable.drafts_service.get("u_alice", "conv_alice_bob") == draft
                recovery = dict(first=first, restored=recovered, restore_status=restore_status,
                    committed_reply_dropped=dropped[0], native_process_restarted=True,
                    service_state_physically_reloaded=True, service_process_restarted=False)
            client_state = json.loads(
                (evidence / "sharing-client-state.json").read_text(encoding="utf-8")
            )
            assert client_state["actor"] == ("u_bob" if mode.startswith("receiver") else "u_alice")
            assert client_state["selected_conversation"] == "conv_alice_bob"
            assert client_state["cache_enabled"] is (args.cache_mode == "enabled")
            if args.cache_mode == "enabled":
                actual_cache = Path(client_state["cache_path"]).resolve()
                assert actual_cache.is_relative_to(evidence.resolve()) and actual_cache.is_file()
            else:
                assert not client_state["cache_path"]
            assert app.drafts_service.get("u_alice", "conv_alice_bob") == draft
            preflights = [row for row in observations if row["type"] == T.MESSAGE_TEXT_PREFLIGHT_REQUEST.value]
            sends = [row for row in observations if row["type"] in (T.MESSAGE_SEND.value, T.MESSAGE_SEND_FORMATTED.value)]
            opens = [row for row in observations if row["type"] == T.CONVERSATION_OPEN_DIRECT_REQUEST.value]
            if mode.startswith("receiver"):
                resolutions = [row for row in observations if row["type"] == T.STORY_ALBUM_RESOLVE_REQUEST.value]
                assert len(resolutions) == (2 if mode in ("receiver-covered", "receiver-revoked") else 1)
                assert all(row["actor"] == "u_bob" and row["payload"]["url"] == link["url"] for row in resolutions)
                assert resolutions[0]["response"]["payload"]["owner_user_id"] == "u_alice"
                if mode == "receiver-revoked":
                    assert resolutions[-1]["response"]["type"] == "error"
                    assert album["album_id"] not in app.state.account_features["u_alice"]["story_albums"]["albums"]
                assert not sends and not opens and not preflights
                assert app.state.message_send_receipts == receipts
                images = sorted(evidence.glob("*.png"))
                assert images
                proof = dict(passed=True, case=mode, storage=kind, theme=theme, status=status,
                    actor="u_bob", owner="u_alice", exact_actual_message_resolution=True,
                    foreign_management_denied=True, original_draft_preserved=True,
                    captures={image.name: hashlib.sha256(image.read_bytes()).hexdigest() for image in images},
                    personally_inspected=False, stages_complete=False,
                    actual_album_playback=mode == "receiver-playback",
                    actual_revoked_grid_and_old_link=mode == "receiver-revoked",
                    retired_covered_resolve=mode == "receiver-covered",
                    boundary="Named actual message URI/foreign grid scenario only; playback is checked only in receiver-playback. Raw captures need personal inspection; lifetime/revocation/platform/full stages remain separate.")
                (evidence / "verification.json").write_text(json.dumps(proof, indent=2) + "\n")
                return proof
            assert preflights and all(row["response"]["type"] == "message_text_preflight_response" for row in preflights)
            if mode in ("copy", "cancel", "parent-close", "sender-block", "link-changed", "prepare-close", "prepare-switch"):
                assert not sends and not opens
                if mode not in ("prepare-switch",):
                    assert share_baseline and app.state.conversations == share_baseline[0]
                assert app.state.message_send_receipts == receipts
            else:
                expected_count = 1 if mode in ("reminder", "recovery") else 3
                assert len(sends) == (2 if mode == "recovery" else expected_count)
                assert len({row["payload"]["conversation_id"] for row in sends}) == expected_count
                assert len({row["payload"]["request_id"] for row in sends}) == expected_count
                assert len(opens) == (4 if mode == "cache-failure" else 0 if mode == "recovery" else 1 if mode == "reminder" else 2)
                if mode == "recovery":
                    assert sends[0]["payload"] == sends[1]["payload"]
                    assert sends[0]["response"]["payload"]["message_id"] == sends[1]["response"]["payload"]["message_id"]
                comment = json.loads(
                    (evidence / "sharing-comment-state.json").read_text(encoding="utf-8")
                )
                expected_comment = "\U0001f680 Bold\nQuote"
                assert comment["text"] in ((expected_comment, expected_comment + "\n") if mode == "rich"
                                           else (expected_comment,))
                prefix = len(link["url"]) + 1
                expected_formatting = {
                    "spans": [{**span, "offset": span["offset"] + prefix} for span in comment["spans"]],
                    "blocks": [{**block, "position": block["position"] + prefix} for block in comment["blocks"]],
                }
                for row in sends:
                    payload = row["payload"]
                    assert row["actor"] == "u_alice" and payload["text"] == link["url"] + "\n" + comment["text"]
                    assert payload["clear_draft"] is False and payload.get("silent", False) is (mode == "silent")
                    if mode in ("schedule", "reminder"):
                        assert int(time.time() * 1000) + 23 * 3600000 < payload["scheduled_at_ms"] < int(time.time() * 1000) + 25 * 3600000
                    else:
                        assert payload.get("scheduled_at_ms", 0) == 0
                    assert row["response"]["type"] == "message_deliver"
                    formatting = payload.get("formatting") or {"spans": [], "blocks": []}
                    received_formatting = row["response"]["payload"].get("formatting") or {"spans": [], "blocks": []}
                    assert received_formatting == formatting
                    assert formatting == expected_formatting
                    if mode == "rich":
                        prefix = len(link["url"]) + 1
                        assert any(span["offset"] == prefix + 3 and span["length"] == 4
                                   and span["tags"] == "**" for span in formatting["spans"])
                        assert any(block["position"] == prefix + 8 and block["length"] == 5
                                   for block in formatting["blocks"])
                if args.cache_mode == "enabled":
                    assert re.fullmatch(re.escape(cache.name) + r"\.[0-9a-f]{64}\.json", actual_cache.name)
                if mode in PROTECTED_CASES - {"cache-failure", "recovery"}:
                    originals = json.loads(
                        (evidence / "sharing-original-operations.json").read_text(encoding="utf-8")
                    )
                    assert {row["request_id"] for row in originals} == {row["payload"]["request_id"] for row in sends}
            images = sorted(evidence.glob("*.png"))
            assert images
            proof = dict(passed=True, case=mode, storage=kind, theme=theme, status=status,
                physical_preflight_no_save_or_quota=True, original_draft_preserved=True,
                sends=len(sends), explicit_opens=len(opens), cache_enabled=args.cache_mode == "enabled",
                actual_client_state=client_state,
                recovery=recovery,
                scheduled_acknowledgments_only=mode in ("schedule", "reminder"),
                fixture_controls=dict(held=held, faults=faults),
                captures={image.name: hashlib.sha256(image.read_bytes()).hexdigest() for image in images},
                personally_inspected=False, stages_complete=False,
                boundary="Named actual native Share workflow only. Images require separate personal inspection; receiver/lifetime/cache failure/retry/restart/platform/full stages need their own evidence.")
            (evidence / "verification.json").write_text(json.dumps(proof, indent=2) + "\n")
            return proof


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--cache-mode", choices=("enabled", "disabled"), default="enabled")
    parser.add_argument("--case", choices=CASES, action="append")
    parser.add_argument("--storage", choices=("json", "sqlite"), action="append")
    parser.add_argument("--theme", choices=("light", "dark"), action="append")
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    if args.cache_mode == "disabled" and args.case and PROTECTED_CASES.intersection(args.case):
        parser.error("Protected cache scenarios require --cache-mode enabled")
    args.qt_bin = args.qt_bin.resolve()
    if not args.binary.is_file() or not (args.qt_bin.parent / "plugins/platforms").is_dir():
        parser.error("Actual App binary and selected Qt runtime/plugins required")
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    rows = []
    for kind in args.storage or ("json", "sqlite"):
        for theme in args.theme or ("light", "dark"):
            defaults = CASES if args.cache_mode == "enabled" else tuple(case for case in CASES if case not in PROTECTED_CASES)
            for mode in args.case or defaults:
                proof = run_case(args, evidence / (kind + "-" + theme + "-" + mode), kind, theme, mode)
                rows.append(dict(storage=kind, theme=theme, case=mode, exit=proof["status"]["exit"]))
    (evidence / "verification.json").write_text(json.dumps(dict(passed=True, cases=rows,
        boundary="Named actual native Share workflows only; personal visual/receiver/global stage acceptance separate."), indent=2) + "\n")
    print(f"[ok] {len(rows)} actual native album sharing workflows", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

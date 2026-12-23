"""Exercise native grouped forwarding with owned durable Python services.

Generated PNGs, explicit disconnect/cache refusal and witnessed committed text
or group reply loss are fixtures. Actual Main/Core/SDK/ACL/SQLite and fresh GUI
and service processes perform admission, delivery, replay and removal.
"""
from __future__ import annotations

import argparse
import base64
from contextlib import contextmanager
import hashlib
import json
import multiprocessing
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_chat_photo_albums import PHOTOS, send as send_album
from scripts.validate_connection_resume import Peer, drop_first_reply
from scripts.validate_direct_conversations import open_chat
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType

PEER = "conv_alice_bob"
SOURCES = (
    "client/src/app_desktop/main.cpp", "client/src/chat/chat_store.h",
    "client/src/chat/chat_store.cpp", "client/src/accounts/account_session.cpp",
    "client/src/app_desktop/tests/photo_album_forward_smoke.h",
    "client/src/app_desktop/tests/photo_album_forward_smoke.cpp",
    "client/cmake/DesktopApplication.cmake", "scripts/validate_desktop_photo_album_forward.py",
    "client/src/app_desktop/bubble_list_view.cpp", "client/src/transport/control_plane_client.cpp",
    "server/server/services/chat.py", "server/server/app.py",
    "server/server/protocol.py", "scripts/validate_media_album_forwards.py",
    "client/src/backend/backend_models.h", "client/src/backend/chat_backend.h",
    "client/src/transport/control_plane_client.h",
)


def serve(pipe, database: str, port: int, fault: str, independent_source: bool,
          source_keys: tuple[str, ...] = ("native-forward-source",), drop_group_index: int = 0,
          hold_comment_until: str = "", media_album: bool = False,
          feature_overrides: dict | None = None) -> None:
    try:
        app = ServerApplication(db_file=database)
        dispatch_original = app.dispatch
        observations = {"requests": [], "groups": [], "text": [], "text_options": [], "scalar": 0,
                        "new_uploads": 0, "source_history": []}

        def dispatch(message: dict, **options) -> dict:
            kind = message.get("type")
            payload = message.get("payload", {})
            if independent_source and kind == "conversation_sync" and message.get("actor_user_id") == "u_alice":
                limits = {identifier: 50 for identifier in app.state.conversations}
                payload = {**payload, "history_limits": {**limits, **payload.get("history_limits", {})}}
                message = {**message, "payload": payload}
            if kind in {"saved_messages_group_history_request", "conversation_history_request"}:
                observations["source_history"].append({"type": kind, "payload": payload})
            if kind in {"photo_album_forward_request", "media_album_forward_request"} or (
                    kind in {"message_send", "message_send_formatted"} and payload.get("request_id")):
                observations["requests"].append([kind, payload.get("request_id")])
            if kind in {"message_send", "message_send_formatted"} and payload.get("request_id"):
                observations["text_options"].append({name: payload.get(name)
                    for name in ("request_id", "clear_draft", "formatting")})
            if kind in {"message_forward", "message_forward_with_options"}:
                observations["scalar"] += 1
            if kind in {"photo_album_upload_init_request", "media_album_upload_init_request",
                        "attachment_upload_init_once_request"}:
                if payload.get("request_id") not in source_keys:
                    observations["new_uploads"] += 1
            response = dispatch_original(message, **options)
            if response.get("type") == "account_features_response" and feature_overrides:
                for name, value in feature_overrides.items():
                    if value is None:
                        response["payload"].pop(name, None)
                    else:
                        response["payload"][name] = value
            if response.get("type") in {"photo_album_forward_response", "media_album_forward_response"}:
                observations["groups"].append(response["payload"])
            elif response.get("type") == "message_deliver" and payload.get("request_id"):
                observations["text"].append(response["payload"])
            return response

        app.dispatch = dispatch
        with ThreadedControlPlaneServer(("127.0.0.1", port), app) as server:
            expected = ("message_deliver" if fault == "text" else
                        "media_album_forward_response" if media_album else "photo_album_forward_response")
            group_responses = 0

            def reply_fault(frame: dict) -> bool:
                nonlocal group_responses
                keyed = frame.get("payload", {}).get("request_id") and not frame.get("correlation_id", "").startswith("push_")
                if not keyed:
                    return False
                if hold_comment_until and frame.get("type") == "message_deliver":
                    deadline = time.monotonic() + 15
                    while not Path(hold_comment_until).exists() and time.monotonic() < deadline:
                        time.sleep(0.02)
                    assert Path(hold_comment_until).exists(), "Owned comment gate was not released"
                if not fault or frame.get("type") != expected:
                    return False
                if fault == "text":
                    return True
                index = group_responses
                group_responses += 1
                return index == drop_group_index

            dropped = drop_first_reply(server, reply_fault, "request_id") if fault or hold_comment_until else []
            worker = threading.Thread(target=server.serve_forever, daemon=True)
            worker.start()
            pipe.send(("ready", server.server_address[1], os.getpid()))
            try:
                assert pipe.recv() == "stop"
            finally:
                server.shutdown()
                worker.join(5)
                assert not worker.is_alive()
        pipe.send(("stopped", {**observations, "dropped": dropped}))
    finally:
        pipe.close()


@contextmanager
def service(database: Path, port: int = 0, fault: str = "", independent_source: bool = False,
            source_keys: tuple[str, ...] = ("native-forward-source",), drop_group_index: int = 0,
            hold_comment_until: str = "", media_album: bool = False,
            feature_overrides: dict | None = None):
    context = multiprocessing.get_context("spawn")
    parent, child = context.Pipe()
    process = context.Process(target=serve, args=(child, str(database), port, fault, independent_source,
                                               source_keys, drop_group_index, hold_comment_until,
                                               media_album, feature_overrides))
    process.start()
    child.close()
    try:
        assert parent.poll(15), "Owned native forwarding service did not start"
        kind, actual_port, pid = parent.recv()
        assert kind == "ready" and pid == process.pid
        state = {"port": actual_port, "pid": pid}
        yield state
    finally:
        if process.is_alive():
            parent.send("stop")
        # Drain the observations before joining: a large group receipt can fill
        # the pipe while the stopped child is still writing its final evidence.
        received = parent.poll(10)
        reply = parent.recv() if received else None
        process.join(10)
        if process.is_alive():
            process.terminate()  # Only the child created by this fixture.
            process.join(5)
            raise AssertionError("Owned native forwarding service did not stop")
        assert process.exitcode == 0 and reply is not None
        kind, result = reply
        assert kind == "stopped"
        state["result"] = result
        if "evidence" in state:
            Path(state["evidence"]).write_text(json.dumps(result, indent=2), encoding="utf-8")
        parent.close()


def verify(args: argparse.Namespace) -> dict:
    media_shape = getattr(args, "media_shape", None)
    media_control = getattr(args, "media_control", "supported")
    silent = getattr(args, "silent", False)
    if media_shape:
        from scripts.validate_media_album_forwards import owned_directory, parts, send_source
    binary = args.binary.resolve()
    evidence = args.evidence_dir.resolve()
    qt_bin = args.qt_bin.resolve()
    assert binary.is_file() and qt_bin.is_dir()
    digest = hashlib.sha256(binary.read_bytes()).hexdigest()
    source_hashes = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in SOURCES}
    evidence.mkdir(parents=True, exist_ok=False)
    environment = os.environ.copy()
    environment.update(QT_QPA_PLATFORM=args.platform, QT_SCALE_FACTOR="1", PYTHONIOENCODING="utf-8")
    environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
    environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
    environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    cases = [("ordinary", 2, 0), ("ordinary", 10, 0), ("stash", 2, 1), ("stash", 10, 2),
             ("text-loss", 2, 0), ("text-loss", 10, 2), ("saved", 2, 0), ("private", 2, 0),
             ("offline", 2, 0), ("cache", 2, 0), ("remove", 2, 0),
             ("source-gone", 10, 0), ("target-partial", 2, 0), ("target-empty", 2, 2),
             ("comment-gone", 2, 0), ("comment-edited", 2, 0), ("cancel", 2, 0), ("closed", 2, 0), ("batch", 2, 1), ("batch-retry", 2, 2),
              ("comment-retry", 2, 0), ("saved-source", 2, 0), ("saved-source", 10, 2),
              ("saved-source-stash", 2, 1)]
    records = []
    for case, count, options in cases:
        if (args.case and case not in args.case) or (args.count and count not in args.count):
            continue
        destination = evidence / f"{case}-{count}"
        destination.mkdir()
        context = (owned_directory(destination, "runtime") if media_shape
                   else tempfile.TemporaryDirectory(prefix="owned-native-album-forward-"))
        with context as temporary:
            directory = Path(temporary).resolve()
            ui = directory / "ui"
            preferences = ui / "Telegram-like"
            preferences.mkdir(parents=True)
            (preferences / "app_desktop_workflow_test.ini").write_text(
                "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n",
                encoding="utf-8")
            database = directory / "service.sqlite"
            fault = "" if case in {"offline", "cache", "remove", "cancel", "closed"} else "text" if case in {"text-loss", "comment-retry"} else "group"
            config = {"case": case, "count": count, "options": options,
                      "entry": "batch" if case.startswith("batch") else "stash" if case in {"stash", "saved-source-stash"} else "saved" if case in {"saved", "private"} else "ordinary",
                      "independent_source": case.startswith("saved-source"),
                      "comment": "" if case in {"saved", "private"} else "Original forward comment"}
            feature_overrides = {}
            if media_shape:
                config.update(media_album=True, videos_only=media_shape == "videos", silent=silent)
                if media_control != "supported":
                    config["media_forward_refusal"] = True
                    fault = ""
                    if media_control == "schedule":
                        feature_overrides["media_album_forward_schedule_supported"] = False
                        config.update(scheduled=True, schedule_control="group", comment="", without_comment=True,
                                      scheduled_at_ms=(int(time.time() * 1000) // 60000 + 10) * 60000)
                    else:
                        quiet = media_control.startswith("quiet-")
                        config["media_quiet_refusal"] = quiet
                        if quiet:
                            config["silent"] = True
                        name = "media_album_forward_silent_supported" if quiet else "media_album_forward_supported"
                        choice = media_control.removeprefix("quiet-")
                        feature_overrides[name] = {"missing": None, "false": False, "invalid": "true"}[choice]
            versions = []

            def launch(phase: str, port: int) -> dict:
                (ui / "album-forward-input.json").write_text(json.dumps({**config, "phase": phase}), encoding="utf-8")
                command = [str(binary), "--ui-photo-album-forward-smoke", "--host", "127.0.0.1", "--port", str(port),
                           "--user", "alice", "--password", "alice_pw", "--device", "owned-native-album-forward",
                           "--cache-file", str(ui / "owned-forward-cache"), "--smoke-save-dir", str(ui)]
                with (destination / f"{phase}.log").open("w", encoding="utf-8") as log:
                    result = subprocess.run(command, cwd=ROOT, env=environment, stdout=log,
                                            stderr=subprocess.STDOUT, timeout=90 if media_shape else 120)
                for path in [*ui.glob("album-forward-*"), *ui.glob("media-album-video-*"),
                             *ui.glob("scalar-forward-silent-menu*"), *ui.glob("scheduled-forward-*")]:
                    if path.is_file():
                        shutil.copy2(path, destination / path.name)
                assert result.returncode == 0, f"Native forward {case}/{phase} failed; see {destination}"
                version = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)",
                                    (destination / f"{phase}.log").read_text(encoding="utf-8"))
                assert version and version[1] == version[2] == "6.11.3"
                versions.append({"compile": version[1], "runtime": version[2]})
                return json.loads((ui / f"album-forward-{phase}.json").read_text(encoding="utf-8"))

            with service(database, fault=fault, independent_source=config["independent_source"],
                         media_album=bool(media_shape), feature_overrides=feature_overrides) as first:
                first["evidence"] = destination / "first-service.json"
                with Peer(("127.0.0.1", first["port"])) as alice, Peer(("127.0.0.1", first["port"])) as bob:
                    alice.login("alice")
                    bob.login("bob")
                    saved = open_chat(alice, alice.actor)["conversation_id"]
                    source = PEER if case in {"saved", "private"} else saved
                    if case == "private":
                        privacy = bob.request(MessageType.FORWARD_PRIVACY_UPDATE_REQUEST,
                                              {"revision": 0, "audience": "nobody"})
                        assert privacy["type"] == "forward_privacy_response", privacy
                    actor = bob if case in {"saved", "private"} else alice
                    if media_shape:
                        source_members = parts(media_shape, count)
                        original = send_source(actor, "native-forward-source", source_members, source)
                    else:
                        original = send_album(actor, "native-forward-source",
                                              [PHOTOS[index % len(PHOTOS)] for index in range(count)],
                                              conversation_id=source)
                    config.update(source=source, destination=saved if case in {"saved", "private"} else PEER,
                                  ids=list(reversed(original["message_ids"])) if count == 10 else original["message_ids"],
                                  ordered_ids=original["message_ids"])
                    if config["independent_source"]:
                        for index in range(70):
                            time.sleep(0.21)  # Respect the existing real 5/s message-send token bucket.
                            response = alice.request(MessageType.MESSAGE_SEND,
                                {"conversation_id": source, "text": f"Newer Saved source history {index}"})
                            assert response["type"] == "message_deliver", response
                sent = launch("first", first["port"])
            observations = first["result"]
            assert observations["scalar"] == 0 and observations["new_uploads"] == 0
            if media_shape and media_control != "supported":
                assert sent["media_forward_refused"] and not observations["requests"]
                records.append(dict(case=case, count=count, media_shape=media_shape,
                                    control=media_control, passed=True, no_rpc=True))
                continue
            if config["independent_source"]:
                assert sent["source_not_imported"]
                assert len([item for item in observations["source_history"]
                            if item["type"] == "saved_messages_group_history_request"]) >= 2
                assert not any(item["type"] == "conversation_history_request"
                               for item in observations["source_history"])
            for text_options in observations["text_options"]:
                assert text_options["formatting"] == {
                    "spans": [{"offset": 0, "length": 8, "tags": "**"}], "blocks": []}
                assert text_options["clear_draft"] == (False if config["entry"] == "stash" or case.startswith("batch") else None)
            if case == "cache":
                assert sent["cache_refused"] and not observations["requests"]
                records.append({"case": case, "count": count, "passed": True, "no_rpc": True})
                continue
            if case == "cancel":
                assert sent["cancelled_before_group"] and not observations["groups"]
                assert not any(kind == "photo_album_forward_request" for kind, _ in observations["requests"])
                records.append({"case": case, "count": count, "passed": True,
                                "removed_before_group_rpc": True})
                continue
            if case in {"closed", "batch-retry"}:
                assert len(observations["groups"]) == (2 if case == "batch-retry" else 1)
                group = observations["groups"][-1]
                assert group["message_ids"] == sent["message_ids"]
                assert group["replayed"] == (case == "batch-retry")
                assert len(observations["text"]) == 1
                assert len({item["request_id"] for item in observations["groups"]}) == 1
                records.append({"case": case, "count": count, "passed": True,
                                "original_group_key": group["request_id"], **sent})
                continue
            key, comment_key = sent["request_id"], sent["comment_key"]
            assert sent["protected_original_verified"] and sent["pending_pixels_verified"]
            before = ServerApplication(db_file=str(database))
            receipt = before.state.message_send_receipts.get(("u_alice", key))
            assert bool(receipt) == (fault == "group")
            assert sent["comment_confirmed"] == (not comment_key or fault == "group")
            assert observations["dropped"] == ([comment_key] if fault == "text" else [key] if fault == "group" else [])
            assert len(observations["groups"]) == (1 if fault == "group" else 0)
            with service(database, first["port"], independent_source=config["independent_source"],
                         media_album=bool(media_shape)) as restored:
                restored["evidence"] = destination / "restore-service.json"
                visible_ids = list(receipt.message_ids) if receipt else []
                if case in {"source-gone", "target-partial", "target-empty", "comment-gone", "comment-edited"}:
                    with Peer(("127.0.0.1", restored["port"])) as actor:
                        actor.login("alice")
                        if case == "source-gone":
                            for identifier in original["message_ids"]:
                                result = actor.request(MessageType.MESSAGE_DELETE,
                                    {"conversation_id": config["source"], "message_id": identifier})
                                assert result["type"] == "message_deleted", result
                        elif case.startswith("target-"):
                            removed = visible_ids if case == "target-empty" else visible_ids[:1]
                            for identifier in removed:
                                result = actor.request(MessageType.MESSAGE_DELETE,
                                    {"conversation_id": config["destination"], "message_id": identifier})
                                assert result["type"] == "message_deleted", result
                            visible_ids = [identifier for identifier in visible_ids if identifier not in removed]
                            config["visible_count"] = len(visible_ids)
                            config["photo_offset"] = 1 if case == "target-partial" else 0
                        else:
                            comment = observations["text"][0]
                            result = actor.request(MessageType.MESSAGE_DELETE if case == "comment-gone" else MessageType.MESSAGE_EDIT,
                                {"conversation_id": config["destination"], "message_id": comment["message_id"],
                                 **({"text": "Current edited accepted comment"} if case == "comment-edited" else {})})
                            assert result["type"] == ("message_deleted" if case == "comment-gone" else "message_edited"), result
                recovered = launch("restore", restored["port"])
                if case != "remove":
                    with Peer(("127.0.0.1", restored["port"])) as recipient:
                        recipient.login("alice" if case in {"saved", "private"} else "bob")
                        synced = recipient.request(MessageType.CONVERSATION_SYNC,
                                                   {"conversation_ids": [config["destination"]]})
                        assert synced["type"] == "conversation_sync", synced
                        room = next(item for item in synced["payload"]["conversations"]
                                    if item["conversation_id"] == config["destination"])
                        members = [item for item in room["messages"]
                                   if item["message_id"] in recovered["message_ids"]]
                        assert [item["message_id"] for item in members] == recovered["message_ids"]
                        assert len({item["grouped_id"] for item in members}) == (1 if members else 0)
                        if comment_key:
                            comment_id = observations["text"][0]["message_id"] if observations["text"] else ""
                            current_comment = [item for item in room["messages"] if not item.get("deleted")
                                and (item["message_id"] == comment_id if comment_id else
                                     item["sender_user_id"] == "u_alice" and item["text"] == config["comment"])]
                            if case == "comment-gone":
                                assert not current_comment
                            else:
                                assert len(current_comment) == 1
                                assert current_comment[0]["text"] == (
                                    "Current edited accepted comment" if case == "comment-edited"
                                    else config["comment"])
                        for index, member in enumerate(members):
                            original_index = list(receipt.message_ids).index(member["message_id"]) if receipt else index
                            photo = PHOTOS[original_index % len(PHOTOS)]
                            expected = source_members[original_index] if media_shape else {
                                "text": photo[2], "body": photo[1], "mime_type": "image/png"}
                            assert member["text"] == ("" if options == 2 else expected["text"])
                            if media_shape:
                                assert member["mime_type"] == expected["mime_type"]
                                assert member["filename"] == expected["filename"]
                                assert member.get("document_media") == expected.get("document_media")
                                assert member.get("formatting") == (None if options == 2
                                    else original["messages"][original_index].get("formatting"))
                                assert member["silent"] is silent
                            assert bool(member.get("forwarded_from_sender_user_id")) == (options == 0 and case != "private")
                            if case == "private":
                                assert member["forwarded_from_name"] == "Bob"
                                assert not member["forwarded_from_conversation_id"] and not member["forwarded_from_message_id"]
                            fetched = recipient.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                                        {"attachment_id": member["attachment_id"]})
                            assert fetched["type"] == "attachment_fetch_response", fetched
                            assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == expected["body"]
            assert recovered["request_id"] == key and restored["result"]["scalar"] == 0
            if config["independent_source"]:
                assert recovered["source_not_imported"]
            assert restored["result"]["new_uploads"] == 0
            after = ServerApplication(db_file=str(database))
            current = after.state.message_send_receipts.get(("u_alice", key))
            if case == "remove":
                assert recovered["whole_remove"] and not current and not restored["result"]["requests"]
            else:
                assert current and (visible_ids if receipt else list(current.message_ids)) == recovered["message_ids"]
                if receipt:
                    assert current == receipt
                assert len(restored["result"]["groups"]) == 1
                response = restored["result"]["groups"][0]
                assert response["request_id"] == key and response["replayed"] == (fault == "group")
                assert response["source_message_ids"] == config["ordered_ids"]
                assert response["drop_author"] == (options > 0)
                assert response["drop_media_captions"] == (options == 2)
                if media_shape:
                    assert response["silent"] is silent
                retried_text = restored["result"]["text"]
                assert len(retried_text) == (1 if comment_key and fault != "group" else 0)
                assert not retried_text or retried_text[0]["request_id"] == comment_key
            assert first["pid"] != restored["pid"] and sent["client_pid"] != recovered["client_pid"]
            records.append({"case": case, "count": count, "options": options, "passed": True,
                            "request_id": key, "comment_key": comment_key, "fault": fault,
                            "client_pids": [sent["client_pid"], recovered["client_pid"]],
                            "service_pids": [first["pid"], restored["pid"]], "qt_versions": versions})
            (evidence / "completed.json").write_text(json.dumps(records, indent=2), encoding="utf-8")
            print("[ok] native album forward", case, count, "original group/comment restart", flush=True)
    assert records and digest == hashlib.sha256(binary.read_bytes()).hexdigest()
    assert source_hashes == {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in SOURCES}
    return {"passed": True, "cases": records, "source_sha256": source_hashes, "binary_sha256": digest,
            "validation_type": "real-product-path native Qt/Core/SDK/TCP/SQLite/protected cache/processes",
            "fixtures": "Generated PNGs/hash-bound MP4 when selected,committed text/group reply loss,explicit disconnect/cache denial/capability overrides",
            "whole_stage_accepted": False, "other_platforms_accepted": False}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--platform", choices=("offscreen", "windows"), default="offscreen")
    parser.add_argument("--case", action="append", choices=(
        "ordinary", "stash", "text-loss", "saved", "private", "offline", "cache", "remove",
        "source-gone", "target-partial", "target-empty", "comment-gone", "comment-edited", "cancel", "closed", "batch", "batch-retry", "comment-retry",
        "saved-source", "saved-source-stash"))
    parser.add_argument("--count", action="append", type=int, choices=(2, 10))
    parser.add_argument("--media-shape", choices=("mixed", "videos"))
    parser.add_argument("--silent", action="store_true")
    parser.add_argument("--media-control", choices=("supported", "missing", "false", "invalid",
        "quiet-missing", "quiet-false", "quiet-invalid", "schedule"), default="supported")
    args = parser.parse_args()
    report = verify(args)
    (args.evidence_dir / "verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()

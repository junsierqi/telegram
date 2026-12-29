"""Verify caller-owned scalar forwarding identities with real SDK/service processes.

Owned users/data, committed reply loss and one malformed response are explicit
fixtures. The production SDK, authenticated protocol, durable receipts and
current source/target permissions perform every forwarding operation.
"""
from __future__ import annotations

import argparse
import base64
from contextlib import contextmanager
from copy import deepcopy
import hashlib
import json
import multiprocessing
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_chat_photo_albums import PHOTOS
from scripts.validate_connection_resume import Peer, drop_first_reply
from scripts.validate_direct_conversations import open_chat
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType

TARGET = "conv_alice_bob"
CASES = (
    "text", "names", "caption", "lost", "source-gone", "source-revoked", "target-edited",
    "target-gone", "target-revoked", "new-key", "conflict", "invalid", "interleave", "concurrent",
    "max-key", "bad-nonce", "bad-missing-nonce", "bad-actor", "bad-target", "bad-source",
    "bad-message", "bad-flags", "bad-replayed", "bad-text", "bad-message-id",
)
CASES += tuple("bad-contact-" + field for field in (
    "card", "user", "name", "handle", "vcard", "raw-handle", "vcard-bytes", "vcard-control"))
SOURCES = (
    "client/src/backend/chat_backend.h", "client/src/transport/control_plane_client.h",
    "client/src/transport/control_plane_client.cpp", "client/src/transport/message_forward_test.cpp",
    "scripts/validate_message_forward_once.py", "server/server/app.py", "server/server/protocol.py",
    "server/server/services/chat.py", "server/server/message_sends.py",
)


LEGACY_CONTACT_USER_ID = "u_phone_19990000001"


def seed_redacted_contact(app: ServerApplication) -> None:
    """Owned historical-record fixture; creation and forwarding still use authenticated APIs."""
    legacy = deepcopy(app.state.users["u_bob"])
    legacy.user_id = LEGACY_CONTACT_USER_ID
    legacy.username = "phone:+19990000001"
    legacy.display_name = "+19990000001"
    legacy.profile_username = None
    legacy.first_name = legacy.last_name = None
    app.state.users[legacy.user_id] = legacy
    app.state.contacts.setdefault("u_alice", []).append(legacy.user_id)
    app.state.save_runtime_state()


POLL_CONFIGURATIONS = (
    "description", "no-revote", "public", "shuffled", "timed", "hidden", "quiz-revote", "combined",
    "open-single", "open-multiple", "open-shuffled", "open-combined",
)


def poll_configuration(name: str | None, multiple: bool, now_ms: int,
                       option_photos: bool = False, quiz: bool = False,
                       feedback_photo: bool = False) -> dict:
    """Owned settings; answer truth is independent of the viewer's choices."""
    settings = {
        "description": {"description": "Original configured description"},
        "no-revote": {"revoting": False},
        "public": {"public_votes": True},
        "shuffled": {"shuffle_options": True},
        "timed": {"close_at_ms": now_ms + 90_000},
        "hidden": {"close_at_ms": now_ms + 90_000, "hide_results": True},
        "quiz-revote": {"revoting": True, "correct_options": [0, 1] if multiple else [1],
                        "explanation": "Original answer feedback"},
        "combined": {"description": "Original configured description", "revoting": False,
                     "public_votes": True, "shuffle_options": True, "close_at_ms": now_ms + 90_000,
                     "hide_results": True, "correct_options": [0, 1] if multiple else [1],
                     "explanation": "Original answer feedback"},
        "open-single": {"public_votes": True, "open_answers": True},
        "open-multiple": {"public_votes": True, "open_answers": True},
        "open-shuffled": {"public_votes": True, "open_answers": True, "shuffle_options": True},
        "open-combined": {"public_votes": True, "open_answers": True, "shuffle_options": True,
                          "description": "Original configured description", "revoting": False,
                          "close_at_ms": now_ms + 90_000, "hide_results": True},
    }
    result = settings[name] if name is not None else {}
    if option_photos or feedback_photo:
        assert not quiz or not result.get("open_answers"), "Quizzes cannot add open answers"
        if quiz:
            result.setdefault("revoting", False)
            result.setdefault("correct_options", [0, 1] if multiple else [1])
            result.setdefault("explanation", "Original answer feedback")
        else:
            result.pop("correct_options", None)
            result.pop("explanation", None)
        if option_photos:
            result["option_photos_b64"] = [base64.b64encode(PHOTOS[0][1]).decode("ascii"),
                                         base64.b64encode(PHOTOS[1][1]).decode("ascii") if multiple else ""]
        if feedback_photo:
            assert quiz, "Feedback photos need a quiz"
            result["explanation_photo_b64"] = base64.b64encode(PHOTOS[1][1]).decode("ascii")
    return result


def owned_clock(clock_file: str):
    if not clock_file:
        return time.time

    def current_time():
        return time.time() + float(Path(clock_file).read_text(encoding="utf-8"))

    return current_time


def serve(pipe, storage: dict, port: int, fault: str, redacted_contact: bool = False,
          clock_file: str = "") -> None:
    ready = False
    try:
        app = ServerApplication(clock=owned_clock(clock_file), **storage)
        if redacted_contact:
            seed_redacted_contact(app)
        original = app.dispatch
        observed = {"requests": [], "responses": [], "corrupted": []}

        def dispatch(message, **options):
            response = original(message, **options)
            if message["type"] != MessageType.MESSAGE_FORWARD:
                return response
            observed["requests"].append(dict(message["payload"]))
            observed["responses"].append(deepcopy(response))
            if response["type"] != "message_deliver" or not fault.startswith("bad-") or observed["corrupted"]:
                return response
            response = deepcopy(response)
            payload = response["payload"]
            changes = {
                "bad-nonce": ("request_id", "foreign-key"), "bad-actor": ("sender_user_id", "u_bob"),
                "bad-target": ("conversation_id", "foreign"), "bad-source": ("source_conversation_id", "foreign"),
                "bad-message": ("source_message_id", "foreign"), "bad-flags": ("drop_author", "false"),
                "bad-replayed": ("replayed", 0), "bad-text": ("text", False),
                "bad-message-id": ("message_id", ""),
            }
            if fault == "bad-missing-nonce":
                payload.pop("request_id")
            elif fault.startswith("bad-contact-"):
                card = deepcopy(payload.get("contact_card") or {
                    "user_id": "", "display_name": "Raw", "username": "", "vcard": "UID:u_bob"})
                field = fault.removeprefix("bad-contact-")
                if field == "card":
                    card = False
                elif field == "vcard-bytes":
                    card["vcard"] = "x" * (32 * 1024 + 1)
                elif field == "vcard-control":
                    card["vcard"] = "bad\0data"
                elif field == "raw-handle":
                    card.update(user_id="", username="bob")
                else:
                    card[{"user": "user_id", "name": "display_name", "handle": "username", "vcard": "vcard"}[field]] = False
                payload["contact_card"] = card
            else:
                name, value = changes[fault]
                payload[name] = value
            observed["corrupted"].append(fault)
            return response

        app.dispatch = dispatch
        with ThreadedControlPlaneServer(("127.0.0.1", port), app) as server:
            dropped = drop_first_reply(server, lambda frame: frame.get("type") == "message_deliver"
                and bool(frame.get("payload", {}).get("request_id"))
                # Reliable contact source creation is setup, before the forward/comment under test.
                and (not frame.get("payload", {}).get("contact_card")
                    or bool(frame.get("payload", {}).get("source_message_id")))
                and not frame.get("correlation_id", "").startswith("push_"), "request_id") if fault == "drop" else []
            worker = threading.Thread(target=server.serve_forever, daemon=True)
            worker.start()
            pipe.send(("ready", server.server_address[1], os.getpid()))
            ready = True
            try:
                assert pipe.recv() == "stop"
            finally:
                server.shutdown()
                worker.join(5)
                assert not worker.is_alive(), "Owned caller service worker did not stop"
        pipe.send(("stopped", {**observed, "dropped": dropped}))
    except BaseException as error:
        if not ready:
            try:
                pipe.send(("startup-error", type(error).__name__, getattr(error, "errno", None)))
            except (OSError, EOFError):
                pass  # The parent may already have stopped waiting for this owned child.
        raise
    finally:
        pipe.close()


@contextmanager
def service(storage: dict, port: int = 0, fault: str = "", redacted_contact: bool = False,
            clock_file: str = ""):
    context = multiprocessing.get_context("spawn")
    parent, child = context.Pipe()
    process = context.Process(target=serve, args=(child, storage, port, fault, redacted_contact, clock_file))
    try:
        process.start()
    except BaseException:
        parent.close()
        raise
    finally:
        child.close()
    state = {}
    ready = False
    try:
        assert parent.poll(15), "Owned caller service did not start"
        response = parent.recv()
        if response[0] == "startup-error":
            raise RuntimeError(
                "Owned caller service startup failed: "
                f"{response[1]} (errno {response[2]})"
            )
        kind, actual_port, pid = response
        assert kind == "ready" and pid == process.pid
        state.update(port=actual_port, pid=pid)
        ready = True
        yield state
    finally:
        try:
            if ready:
                if process.is_alive():
                    parent.send("stop")
                received = parent.poll(10)
                reply = parent.recv() if received else None
                process.join(10)
                if process.is_alive():
                    process.terminate()  # Only this fixture's directly created child.
                    process.join(5)
                    raise AssertionError("Owned caller service did not stop")
                assert process.exitcode == 0 and reply is not None
                kind, observed = reply
                assert kind == "stopped"
                state["observed"] = observed
                if "evidence" in state:
                    Path(state["evidence"]).write_text(json.dumps(observed, indent=2), encoding="utf-8")
            else:
                process.join(10)
                if process.is_alive():
                    process.terminate()  # Only this fixture's child that never reported ready.
                    process.join(5)
                    assert not process.is_alive(), "Owned failed-start service did not stop"
        finally:
            parent.close()


def expect(peer: Peer, kind: MessageType, payload: dict, response: str) -> dict:
    result = peer.request(kind, payload)
    assert result["type"] == response, result
    return result["payload"]


def verify(args: argparse.Namespace) -> dict:
    binary = args.binary.resolve()
    evidence = args.evidence_dir.resolve()
    assert binary.is_file()
    evidence.mkdir(parents=True, exist_ok=False)
    sha = lambda path: hashlib.sha256(path.read_bytes()).hexdigest()
    inputs = {name: sha(ROOT / name) for name in SOURCES}
    digest = sha(binary)
    records = []
    for engine in args.storage or ("sqlite", "json"):
        for case in args.case or CASES:
            folder = evidence / engine / case
            folder.mkdir(parents=True)
            options = "caption" if case in {"caption", "target-edited"} else "names" if case == "names" else "default"
            media = options == "caption"
            fault = case if case.startswith("bad-") else "drop" if case in {
                "lost", "source-gone", "source-revoked", "target-edited", "target-gone", "target-revoked", "interleave"
            } else ""
            key = "A" + "-" * 127 if case == "max-key" else "owned-scalar-" + case
            with tempfile.TemporaryDirectory(prefix="owned-caller-forward-") as temporary:
                root = Path(temporary).resolve()
                storage = {"db_file" if engine == "sqlite" else "state_file": str(root / "durable-state")}
                client_pids = []

                def launch(port: int, mode: str, request_id: str = key, flag: str = options, label: str = "") -> dict:
                    path = folder / ((label or mode) + ".log")
                    with path.open("w", encoding="utf-8") as log:
                        process = subprocess.Popen([str(binary), str(port), source_id, source_message, target_id,
                            mode, flag, request_id], cwd=ROOT, stdout=log, stderr=subprocess.STDOUT)
                        client_pids.append(process.pid)
                        try:
                            code = process.wait(timeout=60)
                        finally:
                            if process.poll() is None:
                                process.terminate()  # The exact SDK child started above.
                                process.wait(timeout=5)
                    text = path.read_text(encoding="utf-8", errors="replace")
                    assert code == 0, text
                    result = re.search(r"\[caller\] ([01]) ([01]) (\S+) (\S+) (\S+)", text)
                    assert result, text
                    ok, replayed, nonce, identifier, error = result.groups()
                    return {"ok": ok == "1", "replayed": replayed == "1", "request_id": nonce,
                            "message_id": identifier, "error": error}

                with service(storage, fault=fault) as first:
                    first["evidence"] = folder / "first-service.json"
                    with Peer(("127.0.0.1", first["port"])) as actor:
                        actor.login("alice")
                        source_id = open_chat(actor, actor.actor)["conversation_id"]
                        target_id = TARGET
                        if case == "source-revoked":
                            with Peer(("127.0.0.1", first["port"])) as owner:
                                owner.login("bob")
                                source_id = expect(owner, MessageType.CONVERSATION_CREATE, {
                                    "peer_kind": "group", "title": "Owned source authority",
                                    "participant_user_ids": ["u_alice", "u_bob"],
                                }, "conversation_updated")["conversation_id"]
                                source_message = expect(owner, MessageType.MESSAGE_SEND, {
                                    "conversation_id": source_id, "text": "Owned scalar source",
                                }, "message_deliver")["message_id"]
                        else:
                            payload = {"conversation_id": source_id, "text": "Owned scalar source"}
                            kind = MessageType.MESSAGE_SEND
                            if media:
                                payload = {"conversation_id": source_id, "caption": "Owned scalar source",
                                    "filename": "owned.png", "mime_type": "image/png",
                                    "content_b64": base64.b64encode(PHOTOS[0][1]).decode("ascii"),
                                    "size_bytes": len(PHOTOS[0][1])}
                                kind = MessageType.MESSAGE_SEND_ATTACHMENT
                            source_message = expect(actor, kind, payload, "message_deliver")["message_id"]
                        if case == "target-revoked":
                            with Peer(("127.0.0.1", first["port"])) as owner:
                                owner.login("bob")
                                target_id = expect(owner, MessageType.CONVERSATION_CREATE, {
                                    "peer_kind": "group", "title": "Owned target authority",
                                    "participant_user_ids": ["u_alice", "u_bob"],
                                }, "conversation_updated")["conversation_id"]
                    if case == "concurrent":
                        from concurrent.futures import ThreadPoolExecutor
                        with ThreadPoolExecutor(max_workers=2) as pool:
                            outcomes = list(pool.map(lambda suffix: launch(first["port"], "caller-concurrent-" + suffix), ("a", "b")))
                        assert sorted(row["replayed"] for row in outcomes) == [False, True]
                        assert len({row["message_id"] for row in outcomes}) == 1
                    else:
                        mode = "caller-invalid" if case == "invalid" else "caller-interleave" if case == "interleave" else "caller-lost" if fault else "caller-fresh"
                        created = launch(first["port"], mode)
                requests = first["observed"]["requests"]
                if case == "invalid":
                    assert not requests and created["error"] == "invalid_input_payload"
                elif case == "interleave":
                    keys = [row["request_id"] for row in requests]
                    assert len(keys) == 4 and keys[0] == keys[2] != key and keys[1] == keys[3] == key
                    assert first["observed"]["dropped"] == [keys[0]]
                    assert len({row["payload"]["message_id"] for row in first["observed"]["responses"]}) == 2
                elif case == "concurrent":
                    assert len(requests) == 2 and all(row["request_id"] == key for row in requests)
                else:
                    assert len(requests) == 1 and requests[0]["request_id"] == key
                    assert first["observed"]["dropped"] == ([key] if fault == "drop" else [])
                    assert first["observed"]["corrupted"] == ([fault] if fault.startswith("bad-") else [])
                    original_message = first["observed"]["responses"][0]["payload"]["message_id"]
                    state = ServerApplication(**storage)
                    assert state.state.message_send_receipts.get(("u_alice", key))
                    with service(storage, first["port"]) as restored:
                        restored["evidence"] = folder / "restore-service.json"
                        with Peer(("127.0.0.1", restored["port"])) as actor:
                            actor.login("alice")
                            if case == "source-gone":
                                expect(actor, MessageType.MESSAGE_DELETE, {"conversation_id": source_id,
                                    "message_id": source_message}, "message_deleted")
                            elif case in {"source-revoked", "target-revoked"}:
                                expect(actor, MessageType.CONVERSATION_LEAVE_REQUEST, {
                                    "conversation_id": source_id if case == "source-revoked" else target_id,
                                    "confirmed": True}, "conversation_updated")
                            elif case == "target-edited":
                                expect(actor, MessageType.MESSAGE_EDIT, {"conversation_id": target_id,
                                    "message_id": original_message, "text": "Current scalar target edit"}, "message_edited")
                            elif case == "target-gone":
                                expect(actor, MessageType.MESSAGE_DELETE, {"conversation_id": target_id,
                                    "message_id": original_message}, "message_deleted")
                        denied = case in {"target-gone", "target-revoked", "conflict"}
                        replay_mode = "caller-error" if denied else "caller-edited" if case == "target-edited" else "caller-fresh" if case == "new-key" else "caller-replay"
                        replay_key = key + "-new" if case == "new-key" else key
                        replay_options = "names" if case == "conflict" else options
                        replayed = launch(restored["port"], replay_mode, replay_key, replay_options)
                    assert first["pid"] != restored["pid"]
                    assert len(restored["observed"]["requests"]) == 1
                    assert restored["observed"]["requests"][0]["request_id"] == replay_key
                    if denied:
                        expected = {"target-gone": "message_already_deleted", "target-revoked": "conversation_access_denied", "conflict": "invalid_input_payload"}[case]
                        assert replayed["error"] == expected
                    elif case == "new-key":
                        assert not replayed["replayed"] and replayed["message_id"] != original_message
                    else:
                        assert replayed["replayed"] and replayed["message_id"] == original_message
                    if media and not denied:
                        with service(storage) as current:
                            with Peer(("127.0.0.1", current["port"])) as recipient:
                                recipient.login("bob")
                                history = expect(recipient, MessageType.CONVERSATION_SYNC,
                                    {"conversation_ids": [target_id]}, "conversation_sync")
                                rows = history["conversations"][0]["messages"]
                                message = next(row for row in rows if row["message_id"] == original_message)
                                assert message["text"] == ("Current scalar target edit" if case == "target-edited" else "")
                                fetched = expect(recipient, MessageType.ATTACHMENT_FETCH_REQUEST,
                                    {"attachment_id": message["attachment_id"]}, "attachment_fetch_response")
                                assert base64.b64decode(fetched["content_b64"], validate=True) == PHOTOS[0][1]
                assert len(set(client_pids)) == len(client_pids)
                records.append({"storage": engine, "case": case, "passed": True, "client_pids": client_pids,
                    "service_pids": [first["pid"]] if case in {"invalid", "interleave", "concurrent"} else [first["pid"], restored["pid"]],
                    "request_key": key, "original_keys_preserved": True})
                (evidence / "completed.json").write_text(json.dumps(records, indent=2), encoding="utf-8")
                print("[ok] caller-owned scalar forwarding", engine, case, flush=True)
    assert digest == sha(binary) and inputs == {name: sha(ROOT / name) for name in SOURCES}
    return {"passed": True, "cases": records, "binary_sha256": digest, "source_sha256": inputs,
        "validation_type": "real-product-path SDK/authenticated durable Python/independent processes",
        "fixtures": "Owned source data, precise committed reply loss and one corrupted reply; no product success mocked",
        "native_scalar_outbox_accepted": False, "whole_stages_accepted": False}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--storage", action="append", choices=("sqlite", "json"))
    parser.add_argument("--case", action="append", choices=CASES)
    args = parser.parse_args()
    report = verify(args)
    (args.evidence_dir / "verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()

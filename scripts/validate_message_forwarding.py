"""Real durable forwarding options, authority and optional static SDK fault checks."""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
import tempfile
import threading
from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server, send
from scripts.validate_direct_conversations import open_chat
from scripts.validate_saved_message_groups import expect
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType

PUBLIC_ORIGIN = ("forwarded_from_conversation_id", "forwarded_from_message_id",
                 "forwarded_from_sender_user_id", "forwarded_from_name")


def request(source: str, message: str, target: str, key: str, **options) -> dict:
    return {"source_conversation_id": source, "source_message_id": message,
            "target_conversation_id": target, "request_id": key, **options}


def denied(peer: Peer, payload: dict, code: str) -> None:
    result = peer.request(MessageType.MESSAGE_FORWARD, payload)
    assert result["type"] == "error" and result["payload"]["code"] == code, result


def verify(storage: dict) -> None:
    app = ServerApplication(**storage)
    source = "conv_alice_bob"
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        own = open_chat(alice, alice.actor)["conversation_id"]
        original = send(alice, "Original forwarding body")
        caption = expect(alice, MessageType.MESSAGE_SEND_ATTACHMENT, {
            "conversation_id": source, "caption": "Attachment caption", "filename": "forward.txt",
            "mime_type": "text/plain", "content_b64": "YQ==", "size_bytes": 1,
        }, "message_deliver")
        formatting = {"spans": [{"offset": 0, "length": 10, "tags": "bold"}], "blocks": []}
        expect(alice, MessageType.MESSAGE_EDIT_FORMATTED, {
            "conversation_id": source, "message_id": caption["message_id"],
            "text": "Attachment caption", "formatting": formatting,
        }, "message_edited")
        basic = request(source, original["message_id"], own, "forward-basic")
        first = expect(alice, MessageType.MESSAGE_FORWARD, basic, "message_deliver")
        assert not first["replayed"] and first["forwarded_from_message_id"] == original["message_id"]
        expect(alice, MessageType.MESSAGE_EDIT, {"conversation_id": source,
               "message_id": original["message_id"], "text": "Edited source after commit"}, "message_edited")
        replay = expect(alice, MessageType.MESSAGE_FORWARD, basic, "message_deliver")
        assert replay["replayed"] and replay["message_id"] == first["message_id"]
        assert replay["text"] == "Original forwarding body"
        denied(alice, {**basic, "drop_author": True}, "invalid_input_payload")
        denied(bob, basic, "conversation_access_denied")
        for options in ({"drop_author": "true"}, {"drop_media_captions": True},
                        {"drop_author": True, "drop_media_captions": 1}, {"request_id": None}):
            denied(alice, {**basic, **options}, "invalid_input_payload")
        hidden = expect(alice, MessageType.MESSAGE_FORWARD, request(
            source, original["message_id"], own, "forward-hidden", drop_author=True,
        ), "message_deliver")
        assert not any(hidden[name] for name in PUBLIC_ORIGIN)
        retained = expect(alice, MessageType.MESSAGE_FORWARD, request(
            source, caption["message_id"], own, "forward-retain-caption", drop_author=True,
        ), "message_deliver")
        assert retained["text"] == "Attachment caption" and retained["formatting"] == formatting
        media = expect(alice, MessageType.MESSAGE_FORWARD, request(
            source, caption["message_id"], own, "forward-caption", drop_author=True, drop_media_captions=True,
        ), "message_deliver")
        assert media["attachment_id"] == caption["attachment_id"] and not media["text"] and not media["formatting"]
        assert not any(media[name] for name in PUBLIC_ORIGIN)
        record = next(row for row in app.state.conversations[own].messages if row["message_id"] == media["message_id"])
        assert record["saved_source_conversation_id"] == source
        assert "saved_source_" not in json.dumps(media)
        expect(alice, MessageType.MESSAGE_EDIT, {
            "conversation_id": own, "message_id": media["message_id"], "text": "Edited existing target caption",
        }, "message_edited")
        edited = expect(alice, MessageType.MESSAGE_FORWARD, request(
            source, caption["message_id"], own, "forward-caption", drop_author=True, drop_media_captions=True,
        ), "message_deliver")
        assert edited["replayed"] and edited["message_id"] == media["message_id"]
        assert edited["text"] == "Edited existing target caption" and edited["attachment_id"] == caption["attachment_id"]
        count = len(app.state.conversations[own].messages)
        receipts = dict(app.state.message_send_receipts)
        failed = request(source, original["message_id"], own, "forward-rollback", drop_author=True)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned forward write failure")):
            denied(alice, failed, "unknown")
        assert len(app.state.conversations[own].messages) == count and app.state.message_send_receipts == receipts
        assert not expect(alice, MessageType.MESSAGE_FORWARD, failed, "message_deliver")["replayed"]
        fanout = app._fanout_to_conversation
        deliveries = []

        def observed_fanout(**options):
            if options["message_type"] == MessageType.MESSAGE_DELIVER:
                deliveries.append(options["payload"].message_id)
            return fanout(**options)

        concurrent = request(source, caption["message_id"], own, "forward-concurrent", drop_author=True)

        def forward_concurrently() -> dict:
            with Peer(address) as peer:
                peer.login("alice")
                return expect(peer, MessageType.MESSAGE_FORWARD, concurrent, "message_deliver")

        with patch.object(app, "_fanout_to_conversation", observed_fanout), ThreadPoolExecutor(max_workers=2) as pool:
            results = list(pool.map(lambda _: forward_concurrently(), range(2)))
        assert len({row["message_id"] for row in results}) == 1
        assert sorted(row["replayed"] for row in results) == [False, True] and len(deliveries) == 1
        group = expect(bob, MessageType.CONVERSATION_CREATE, {
            "peer_kind": "group", "title": "Forward target", "participant_user_ids": [alice.actor, bob.actor],
        }, "conversation_updated")["conversation_id"]
        revoked = request(source, original["message_id"], group, "forward-target-access")
        expect(alice, MessageType.MESSAGE_FORWARD, revoked, "message_deliver")
        expect(alice, MessageType.CONVERSATION_LEAVE_REQUEST, {"conversation_id": group, "confirmed": True}, "conversation_updated")
        denied(alice, revoked, "conversation_access_denied")
        private_group = expect(bob, MessageType.CONVERSATION_CREATE, {
            "peer_kind": "group", "title": "Forward source", "participant_user_ids": [alice.actor, bob.actor],
        }, "conversation_updated")["conversation_id"]
        private = expect(bob, MessageType.MESSAGE_SEND, {
            "conversation_id": private_group, "text": "Already owned private copy",
        }, "message_deliver")
        owned = request(private_group, private["message_id"], own, "forward-owned-copy")
        copied = expect(alice, MessageType.MESSAGE_FORWARD, owned, "message_deliver")
        expect(alice, MessageType.CONVERSATION_LEAVE_REQUEST, {
            "conversation_id": private_group, "confirmed": True,
        }, "conversation_updated")
        assert expect(alice, MessageType.MESSAGE_FORWARD, owned, "message_deliver")["message_id"] == copied["message_id"]
        denied(alice, {**owned, "request_id": "forward-new-private-copy"}, "conversation_access_denied")
        result_id = first["message_id"]
        expect(alice, MessageType.MESSAGE_DELETE, {"conversation_id": own, "message_id": result_id}, "message_deleted")
        denied(alice, basic, "message_already_deleted")
        before = len(app.state.conversations[own].messages)
        expected_media = results[0]["message_id"]
    restored = ServerApplication(**storage)
    with local_server(restored) as address, Peer(address) as alice:
        alice.login("alice")
        replay = expect(alice, MessageType.MESSAGE_FORWARD, concurrent, "message_deliver")
        assert replay["replayed"] and replay["message_id"] == expected_media
        assert replay["attachment_id"] == caption["attachment_id"] and replay["text"] == "Attachment caption"
        assert len(restored.state.conversations[own].messages) == before
    print("[ok] actual forward options, receipt/copy rollback, concurrent single fanout, access and durable media replay")



def verify_silent(storage: dict) -> None:
    app = ServerApplication(**storage)
    source = "conv_alice_bob"
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        own = open_chat(alice, alice.actor)["conversation_id"]
        original = send(alice, "Independent silent forward source")
        features = expect(alice, MessageType.ACCOUNT_FEATURES_GET_REQUEST, {}, "account_features_response")
        assert features["message_forward_silent_supported"] is True
        captured = request(source, original["message_id"], own, "silent-original", silent=True)
        copied = expect(alice, MessageType.MESSAGE_FORWARD, captured, "message_deliver")
        assert copied["silent"] is True and original["silent"] is False
        replay = expect(alice, MessageType.MESSAGE_FORWARD, captured, "message_deliver")
        assert replay["replayed"] and replay["silent"] is True
        assert replay["message_id"] == copied["message_id"]
        denied(alice, {**captured, "silent": False}, "invalid_input_payload")
        denied(alice, {key: value for key, value in captured.items() if key != "silent"}, "invalid_input_payload")
        for value in (None, 0, 1, "true", [], {}):
            denied(alice, {**captured, "silent": value}, "invalid_input_payload")
        denied(bob, captured, "conversation_access_denied")
        audible = request(source, original["message_id"], own, "audible-original")
        plain = expect(alice, MessageType.MESSAGE_FORWARD, audible, "message_deliver")
        explicit = expect(alice, MessageType.MESSAGE_FORWARD, {**audible, "silent": False}, "message_deliver")
        assert explicit["replayed"] and explicit["message_id"] == plain["message_id"]
        assert plain["silent"] is False and explicit["silent"] is False
        denied(alice, {**audible, "silent": True}, "invalid_input_payload")
        failed = {**captured, "request_id": "silent-save-retry", "drop_author": True}
        messages = deepcopy(app.state.conversations[own].messages)
        receipts = deepcopy(app.state.message_send_receipts)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned silent write failure")):
            denied(alice, failed, "unknown")
        assert app.state.conversations[own].messages == messages
        assert app.state.message_send_receipts == receipts
        retried = expect(alice, MessageType.MESSAGE_FORWARD, failed, "message_deliver")
        assert retried["silent"] is True and not any(retried[name] for name in PUBLIC_ORIGIN)
        count = len(app.state.conversations[own].messages)
    restored = ServerApplication(**storage)
    with local_server(restored) as address, Peer(address) as alice:
        alice.login("alice")
        replay = expect(alice, MessageType.MESSAGE_FORWARD, captured, "message_deliver")
        assert replay["silent"] is True and replay["message_id"] == copied["message_id"]
        assert replay["replayed"] and len(restored.state.conversations[own].messages) == count
    print("[ok] real silent/audible/default forwarding, strict boolean, original receipt, ACL, rollback/reload")


def verify_checklist(storage: dict) -> None:
    app = ServerApplication(**storage)
    app.state.account_features["u_alice"] = {"premium": True}
    app.state.save_runtime_state()
    source = "conv_alice_bob"
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        own = open_chat(alice, alice.actor)["conversation_id"]
        original = expect(alice, MessageType.CHECKLIST_CREATE_REQUEST, {
            "conversation_id": source, "title": "Independent checklist", "tasks": ["Build", "Test"],
            "allow_add": False, "allow_mark": True,
        }, "checklist_updated")
        original_address = {"conversation_id": source, "message_id": original["message_id"]}
        completed = expect(bob, MessageType.CHECKLIST_UPDATE_REQUEST, {
            **original_address, "revision": 1, "task_id": 1, "done": True,
        }, "checklist_updated")["checklist"]
        assert completed["revision"] == 2
        intent = request(source, original["message_id"], own, "checklist-original", drop_author=True)
        deliveries = []
        fanout = app._fanout_to_conversation

        def observe_delivery(**options):
            if options["conversation_id"] == own and options["message_type"] == MessageType.MESSAGE_DELIVER:
                deliveries.append(options["payload"])
            return fanout(**options)

        with patch.object(app, "_fanout_to_conversation", observe_delivery):
            copied = expect(alice, MessageType.MESSAGE_FORWARD, intent, "message_deliver")
            assert copied["checklist"] == {**completed, "revision": 1}
            replayed = expect(alice, MessageType.MESSAGE_FORWARD, intent, "message_deliver")
            assert replayed["replayed"] and replayed["checklist"] == copied["checklist"]
        assert len(deliveries) == 1 and deliveries[0].checklist.tasks[0].done_by == bob.actor
        assert not any(copied[name] for name in PUBLIC_ORIGIN)
        target_address = {"conversation_id": own, "message_id": copied["message_id"]}
        edited = expect(alice, MessageType.CHECKLIST_UPDATE_REQUEST, {
            **target_address, "revision": 1, "task_id": 2, "done": True,
        }, "checklist_updated")["checklist"]
        assert expect(alice, MessageType.CHECKLIST_GET_REQUEST, original_address,
                      "checklist_updated")["checklist"] == completed
        changed_source = expect(alice, MessageType.CHECKLIST_UPDATE_REQUEST, {
            **original_address, "revision": 2, "new_task": "Original only",
        }, "checklist_updated")["checklist"]
        assert len(changed_source["tasks"]) == 3
        current = expect(alice, MessageType.MESSAGE_FORWARD, intent, "message_deliver")
        assert current["replayed"] and current["checklist"] == edited
        before = len(app.state.conversations[own].messages)
        receipts = dict(app.state.message_send_receipts)
        retry = request(source, original["message_id"], own, "checklist-save-retry", drop_author=True)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned checklist copy failure")):
            denied(alice, retry, "unknown")
        assert len(app.state.conversations[own].messages) == before
        assert app.state.message_send_receipts == receipts
        recovered = expect(alice, MessageType.MESSAGE_FORWARD, retry, "message_deliver")
        assert len(recovered["checklist"]["tasks"]) == 3 and recovered["checklist"]["revision"] == 1
        assert not any(recovered[name] for name in PUBLIC_ORIGIN)
        # Independent committed copies share neither mutable tasks nor revision.
        expect(alice, MessageType.CHECKLIST_UPDATE_REQUEST, {
            "conversation_id": own, "message_id": recovered["message_id"],
            "revision": 1, "new_task": "Recovered copy only",
        }, "checklist_updated")
        assert expect(alice, MessageType.CHECKLIST_GET_REQUEST, original_address,
                      "checklist_updated")["checklist"] == changed_source
        channel = expect(alice, MessageType.CONVERSATION_CREATE, {
            "peer_kind": "channel", "title": "Checklist broadcast restriction",
        }, "conversation_updated")["conversation_id"]
        channel_count = len(app.state.conversations[channel].messages)
        denied(alice, request(source, original["message_id"], channel, "checklist-channel"),
               "conversation_permission_denied")
        assert len(app.state.conversations[channel].messages) == channel_count
        denied(bob, intent, "conversation_access_denied")
        concurrent = request(source, original["message_id"], own, "checklist-concurrent")

        def deliver() -> dict:
            with Peer(address) as peer:
                peer.login("alice")
                return expect(peer, MessageType.MESSAGE_FORWARD, concurrent, "message_deliver")

        deliveries.clear()
        with patch.object(app, "_fanout_to_conversation", observe_delivery), ThreadPoolExecutor(max_workers=2) as pool:
            results = list(pool.map(lambda _: deliver(), range(2)))
        assert len({row["message_id"] for row in results}) == 1 and len(deliveries) == 1
        assert sorted(row["replayed"] for row in results) == [False, True]
        assert all(len(row["checklist"]["tasks"]) == 3 for row in results)
        durable_copy = copied["message_id"]
    reloaded = ServerApplication(**storage)
    with local_server(reloaded) as address, Peer(address) as alice:
        alice.login("alice")
        replayed = expect(alice, MessageType.MESSAGE_FORWARD, intent, "message_deliver")
        assert replayed["replayed"] and replayed["message_id"] == durable_copy and replayed["checklist"] == edited
        assert expect(alice, MessageType.CHECKLIST_GET_REQUEST, original_address,
                      "checklist_updated")["checklist"] == changed_source
    print("[ok] actual independent checklist forward/completion/flags/current replay/rollback/channel/concurrent single fanout/restart")

def verify_sdk(binary: Path, mode: str, evidence: Path) -> None:
    app = ServerApplication()
    structured = mode.startswith("checklist")
    poll = mode.startswith("poll")
    basic = mode in ("basic", "silent", "checklist", "poll", "poll-media", "poll-option-photo", "poll-quiz-option-photo", "poll-quiz-media")
    physical_drop = mode in ("drop", "checklist-drop", "poll-drop", "silent-drop")
    if structured:
        app.state.account_features["u_alice"] = {"premium": True}
        app.state.save_runtime_state()
    with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            address = server.server_address
            with Peer(address) as alice:
                alice.login("alice")
                own = open_chat(alice, alice.actor)["conversation_id"]
                if structured:
                    source = expect(alice, MessageType.CHECKLIST_CREATE_REQUEST, {
                        "conversation_id": "conv_alice_bob", "title": "SDK checklist",
                        "tasks": ["Build", "Test"], "allow_add": False, "allow_mark": True,
                    }, "checklist_updated")
                    expect(alice, MessageType.CHECKLIST_UPDATE_REQUEST, {
                        "conversation_id": "conv_alice_bob", "message_id": source["message_id"],
                        "revision": 1, "task_id": 1, "done": True,
                    }, "checklist_updated")
                elif poll:
                    with Peer(address) as bob:
                        bob.login("bob")
                        settings = {}
                        if mode in {"poll-option-photo", "poll-quiz-option-photo", "poll-quiz-media"}:
                            settings["option_photos_b64"] = [
                                "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+jZ1sAAAAASUVORK5CYII=", ""]
                        if mode in {"poll-quiz-option-photo", "poll-quiz-media"}:
                            settings.update(revoting=False, correct_options=[1],
                                            explanation="Original answer feedback")
                        if mode == "poll-quiz-media":
                            settings["explanation_photo_b64"] = settings["option_photos_b64"][0]
                        source = expect(bob, MessageType.POLL_CREATE_CONFIGURED_REQUEST, {
                            "conversation_id": "conv_alice_bob", "question": "SDK shared poll",
                            "options": ["A", "B"], "multiple_choice": False,
                            "settings": settings,
                            "photo_b64": ("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+jZ1sAAAAASUVORK5CYII="
                                          if mode in {"poll-media", "poll-quiz-media"} else ""),
                        }, "poll_updated")
                else:
                    source = expect(alice, MessageType.MESSAGE_SEND_ATTACHMENT, {
                        "conversation_id": "conv_alice_bob", "caption": "SDK attachment caption",
                        "filename": "sdk.txt", "mime_type": "text/plain", "content_b64": "YQ==", "size_bytes": 1,
                    }, "message_deliver")
            original = app.dispatch
            attempts = []
            corrupted = False
            dropped = threading.Event()

            def dispatch(message, **options):
                nonlocal corrupted
                response = original(message, **options)
                if message["type"] == MessageType.ACCOUNT_FEATURES_GET_REQUEST and mode in {
                        "silent-old-provider", "silent-invalid-feature"}:
                    response = deepcopy(response)
                    if mode == "silent-old-provider":
                        response["payload"].pop("message_forward_silent_supported", None)
                    else:
                        response["payload"]["message_forward_silent_supported"] = "true"
                    return response
                if message["type"] != MessageType.MESSAGE_FORWARD:
                    return response
                attempts.append(dict(message["payload"]))
                if corrupted or (basic or physical_drop) or response["type"] != "message_deliver":
                    return response
                corrupted = True
                response = deepcopy(response)
                payload = response["payload"]
                if mode == "silent-missing":
                    payload.pop("silent")
                elif mode == "silent-malformed":
                    payload["silent"] = "true"
                elif mode == "silent-mismatch":
                    payload["silent"] = False
                elif mode == "missing-nonce":
                    payload.pop("request_id")
                elif mode == "nonce":
                    payload["request_id"] = "foreign"
                elif mode == "target":
                    payload["conversation_id"] = "foreign"
                elif mode == "source":
                    payload["source_conversation_id"] = "foreign"
                elif mode == "message":
                    payload["source_message_id"] = "foreign"
                elif mode == "actor":
                    payload["sender_user_id"] = "foreign"
                elif mode == "flags":
                    payload["drop_author"] = False
                elif mode == "replay":
                    payload["replayed"] = 1
                elif mode == "provenance":
                    payload["forwarded_from_name"] = "Leaked author"
                elif mode == "caption":
                    payload["text"] = "Leaked caption"
                elif mode == "poll-flags":
                    payload["poll"]["closed"] = 1
                elif mode == "poll-counts":
                    payload["poll"]["total_voters"] = -1
                elif mode == "poll-choices":
                    payload["poll"]["my_choices"] = [9]
                elif mode == "poll-capability":
                    payload["poll"]["can_close"] = "true"
                elif mode == "poll-edited":
                    with Peer(address) as editor:
                        editor.login("bob")
                        expect(editor, MessageType.POLL_VOTE_REQUEST, {
                            "conversation_id": "conv_alice_bob", "message_id": source["message_id"],
                            "option_indices": [1],
                        }, "poll_updated")
                    payload["request_id"] = "foreign"
                elif mode == "checklist-malformed":
                    payload["checklist"]["tasks"][1]["task_id"] = 1
                elif mode == "checklist-flags":
                    payload["checklist"]["allow_mark"] = 1
                elif mode == "checklist-completion":
                    payload["checklist"]["tasks"][0]["done_at_ms"] = "foreign"
                elif mode == "checklist-edited":
                    with Peer(address) as editor:
                        editor.login("alice")
                        expect(editor, MessageType.CHECKLIST_UPDATE_REQUEST, {
                            "conversation_id": own, "message_id": payload["message_id"],
                            "revision": 1, "task_id": 2, "done": True,
                        }, "checklist_updated")
                    payload["request_id"] = "foreign"
                elif mode == "edited-caption":
                    with Peer(address) as editor:
                        editor.login("alice")
                        expect(editor, MessageType.MESSAGE_EDIT, {
                            "conversation_id": own, "message_id": payload["message_id"],
                            "text": "Caption edited on another device",
                        }, "message_edited")
                    payload["request_id"] = "foreign"
                else:
                    raise AssertionError(mode)
                return response

            app.dispatch = dispatch
            if physical_drop:
                base = server.RequestHandlerClass

                class Stream:
                    def __init__(self, stream):
                        self.stream = stream

                    def write(self, data):
                        envelope = json.loads(data)
                        if (not dropped.is_set() and envelope.get("type") == "message_deliver"
                                and envelope.get("correlation_id", "").startswith("rpc_")
                                and envelope.get("payload", {}).get("request_id")):
                            dropped.set()
                            return len(data)
                        return self.stream.write(data)

                    def __getattr__(self, name):
                        return getattr(self.stream, name)

                class Handler(base):
                    def setup(self):
                        super().setup()
                        self.wfile = Stream(self.wfile)

                server.RequestHandlerClass = Handler
            command = [str(binary.resolve()), str(address[1]), "conv_alice_bob", source["message_id"], own,
                       mode, "caption" if mode in ("caption", "edited-caption", "poll-media", "poll-quiz-media") else "names"]
            result = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60, check=False)
            (evidence / ("sdk-" + mode + ".log")).write_text(result.stdout + result.stderr)
            assert not result.returncode, result.stdout + result.stderr
            if mode in {"silent-old-provider", "silent-invalid-feature"}:
                assert not attempts and not app.state.conversations[own].messages
                return
            assert len(attempts) == 2
            assert (attempts[0]["request_id"] != attempts[1]["request_id"]) == basic
            assert len(app.state.conversations[own].messages) == (2 if basic else 1)
            if mode.startswith("silent"):
                assert all(attempt["silent"] is True for attempt in attempts)
                assert all(message["silent"] is True for message in app.state.conversations[own].messages)
            assert not physical_drop or dropped.is_set()
            assert (basic or physical_drop) or corrupted
        finally:
            server.shutdown()
            thread.join(5)
            assert not thread.is_alive()
    print("[ok] actual static SDK", mode)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="message-forwarding-") as temporary:
        root = Path(temporary)
        verify({"state_file": str(root / "state.json")})
        verify({"db_file": str(root / "state.sqlite3")})
        verify_silent({"state_file": str(root / "silent.json")})
        verify_silent({"db_file": str(root / "silent.sqlite3")})
        verify_checklist({"state_file": str(root / "checklist.json")})
        verify_checklist({"db_file": str(root / "checklist.sqlite3")})
        if args.binary:
            evidence = args.evidence_dir or root
            evidence.mkdir(parents=True, exist_ok=True)
            for mode in ("basic", "nonce", "missing-nonce", "target", "source", "message", "actor",
                         "flags", "replay", "provenance", "caption", "edited-caption", "drop",
                         "checklist", "checklist-malformed", "checklist-flags", "checklist-completion",
                         "checklist-edited", "checklist-drop", "poll", "poll-media", "poll-option-photo",
                         "poll-quiz-option-photo", "poll-quiz-media", "poll-flags",
                         "poll-counts", "poll-choices", "poll-capability", "poll-edited", "poll-drop"):
                verify_sdk(args.binary, mode, evidence)
            for mode in ("silent", "silent-drop", "silent-missing", "silent-malformed",
                         "silent-mismatch", "silent-old-provider", "silent-invalid-feature"):
                verify_sdk(args.binary, mode, evidence)


if __name__ == "__main__":
    main()

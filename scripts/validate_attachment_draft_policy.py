"""Verify explicit media draft policy over owned TCP and durable stores.

Upload buffers remain ephemeral. These checks do not establish recoverable
media bodies, unknown-outcome retry, desktop parity or official connectivity.
"""
from __future__ import annotations

import argparse
import base64
import hashlib
import json
import subprocess
import sys
import threading
from contextlib import contextmanager
from dataclasses import asdict
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import ErrorCode, MessageType, ServiceError
from server.server.state import ConversationRecord

PEER = "conv_alice_bob"
BODY = b"Owned media draft policy bytes"
CAPTION = "Media caption"
FORMATTING = {"spans": [{"offset": 0, "length": 5, "tags": "**"}], "blocks": []}


def snapshot(app: ServerApplication) -> dict | None:
    draft = app.drafts_service.get("u_alice", PEER)
    return asdict(draft) if draft else None


def save(peer: Peer, text: str, target: str) -> None:
    response = peer.request(MessageType.FORMATTED_DRAFT_SAVE_REQUEST, {
        "conversation_id": PEER, "text": text, "reply_to_message_id": target,
        "formatting": FORMATTING,
    })
    assert response["type"] == "draft_save_response", response


def init(peer: Peer, options: dict | None, **overrides) -> dict:
    payload = {
        "conversation_id": PEER, "filename": "owned.txt", "mime_type": "text/plain",
        "total_size_bytes": len(BODY), **overrides,
    }
    kind = MessageType.ATTACHMENT_UPLOAD_INIT_REQUEST
    if options is not None:
        payload["options"] = options
        kind = MessageType.ATTACHMENT_UPLOAD_INIT_CONFIGURED_REQUEST
    return peer.request(kind, payload)


def chunk(peer: Peer, upload_id: str) -> None:
    response = peer.request(MessageType.ATTACHMENT_UPLOAD_CHUNK_REQUEST, {
        "upload_id": upload_id, "sequence": 0,
        "content_b64": base64.b64encode(BODY).decode("ascii"),
    })
    assert response["type"] == "attachment_upload_chunk_ack", response


def complete(peer: Peer, upload_id: str) -> dict:
    return peer.request(MessageType.ATTACHMENT_UPLOAD_COMPLETE_REQUEST, {
        "upload_id": upload_id, "caption": CAPTION,
    })


def api_cases(root: Path, backend: str) -> list[dict]:
    folder = root / backend
    folder.mkdir()
    storage = ({"db_file": str(folder / "state.sqlite")} if backend == "sqlite"
               else {"state_file": str(folder / "state.json")})
    storage["attachment_dir"] = str(folder / "blobs")
    app = ServerApplication(**storage)
    app.state.conversations["media_private"] = ConversationRecord(
        conversation_id="media_private", participant_user_ids=["u_alice"],
        title="Owned media privacy fixture", peer_kind="group", roles={"u_alice": "owner"},
    )
    rows = []
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        features = alice.request(MessageType.ACCOUNT_FEATURES_GET_REQUEST, {})
        assert features["payload"]["media_send_clear_draft_supported"] is True
        anchor = alice.request(MessageType.MESSAGE_SEND, {
            "conversation_id": PEER, "text": "Media reply anchor",
        })["payload"]["message_id"]

        for name, policy, change in (
            ("legacy-plain", None, "none"), ("legacy-configured", {}, "none"),
            ("preserve", {"clear_draft": False}, "none"),
            ("clear-original", {"clear_draft": True}, "none"),
            ("clear-newer", {"clear_draft": True}, "newer"),
            ("clear-aba", {"clear_draft": True}, "aba"),
            ("clear-original-absent", {"clear_draft": True}, "absent"),
            ("preserve-scheduled", {"clear_draft": False, "scheduled_at_ms": 4102444800000,
                                    "silent": True, "reply_to_message_id": anchor,
                                    "formatting": FORMATTING}, "none"),
            ("clear-scheduled", {"clear_draft": True, "scheduled_at_ms": 4102444800000}, "none"),
        ):
            save(alice, "Original draft", anchor)
            if change == "absent":
                assert alice.request(MessageType.DRAFT_CLEAR_REQUEST, {
                    "conversation_id": PEER,
                })["type"] == "draft_clear_response"
            before = snapshot(app)
            response = init(alice, policy)
            assert response["type"] == "attachment_upload_init_response", response
            upload_id = response["payload"]["upload_id"]
            assert snapshot(app) == before, "Upload init cleared a draft"
            if change in {"newer", "aba", "absent"}:
                save(alice, "Newer draft", anchor)
                if change == "aba":
                    save(alice, "Original draft", anchor)
            expected = snapshot(app)
            chunk(alice, upload_id)
            assert snapshot(app) == expected, "Chunk delivery cleared a draft"
            delivery = complete(alice, upload_id)
            assert delivery["type"] == "message_deliver", delivery
            should_clear = policy and policy.get("clear_draft") is True and change == "none"
            assert snapshot(app) == (None if should_clear else expected), name
            fetched = alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {
                "attachment_id": delivery["payload"]["attachment_id"],
            })
            assert base64.b64decode(fetched["payload"]["content_b64"]) == BODY
            # A consumed ephemeral upload cannot reapply its draft side effect.
            save(alice, "Later retained draft", anchor)
            later = snapshot(app)
            replay = complete(alice, upload_id)
            assert replay["type"] == "error" and replay["payload"]["code"] == "unknown_upload"
            assert snapshot(app) == later
            restored = ServerApplication(**storage)
            assert snapshot(restored) == later
            assert delivery["payload"]["attachment_id"] in restored.state.attachments
            rows.append({"case": name, "backend": backend, "type": "real-product-path",
                         "passed": True, "message_id": delivery["payload"]["message_id"]})

        for value in (None, 0, 1, "false", "true", [], {}):
            before = snapshot(app)
            count = len(app.chat_service._uploads)
            response = init(alice, {"clear_draft": value})
            assert response["type"] == "error" and response["payload"]["code"] == "invalid_attachment_payload", response
            assert snapshot(app) == before and len(app.chat_service._uploads) == count
        rows.append({"case": "strict-bool-seven", "backend": backend,
                     "type": "real-product-path", "passed": True})

        for name, owner, overrides in (
            ("membership", bob, {"conversation_id": "media_private"}),
            ("reply", alice, {}),
        ):
            options = {"clear_draft": True}
            if name == "reply":
                options["reply_to_message_id"] = "unknown-media-reply"
            before = snapshot(app)
            count = len(app.chat_service._uploads)
            response = init(owner, options, **overrides)
            expected_code = "conversation_access_denied" if name == "membership" else "unknown_message"
            assert response["type"] == "error" and response["payload"]["code"] == expected_code, response
            assert snapshot(app) == before and len(app.chat_service._uploads) == count
            rows.append({"case": name, "backend": backend,
                         "type": "real-product-path", "passed": True})

        for name in ("short-upload", "commit-rollback", "clear-store-error", "cancel-restart"):
            save(alice, "Original draft", anchor)
            before = snapshot(app)
            upload_id = init(alice, {"clear_draft": True})["payload"]["upload_id"]
            if name != "short-upload":
                chunk(alice, upload_id)
            if name == "cancel-restart":
                restored = ServerApplication(**storage)
                assert snapshot(restored) == before and not restored.chat_service._uploads
                with local_server(restored) as cold_endpoint, Peer(cold_endpoint) as cold:
                    cold.login("alice")
                    response = complete(cold, upload_id)
                    assert response["payload"]["code"] == "unknown_upload", response
                    assert snapshot(restored) == before
                rows.append({"case": name, "backend": backend,
                             "type": "real-product-path", "passed": True})
                continue
            if name == "commit-rollback":
                with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned write fault")):
                    response = complete(alice, upload_id)
            elif name == "clear-store-error":
                with patch.object(app.drafts_service, "clear_if_current", side_effect=ServiceError(
                        ErrorCode.UNKNOWN, "Owned postcommit clear fault")):
                    response = complete(alice, upload_id)
                assert response["type"] == "message_deliver", response
            else:
                response = complete(alice, upload_id)
            if name != "clear-store-error":
                assert response["type"] == "error", response
            assert snapshot(app) == before
            assert snapshot(ServerApplication(**storage)) == before
            rows.append({"case": name, "backend": backend,
                         "type": "real-product-path with fixture-only fault" if "error" in name or "rollback" in name
                         else "real-product-path", "passed": True})
    return rows


@contextmanager
def sdk_service(mutation: str):
    app = ServerApplication()
    requests = []
    features = []
    acknowledgements = []
    with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
        original = server.RequestHandlerClass

        class RequestStream:
            def __init__(self, stream):
                self.stream = stream

            def readline(self, *args):
                data = self.stream.readline(*args)
                if data:
                    envelope = json.loads(data)
                    requests.append({"type": envelope["type"], "payload": envelope.get("payload", {}),
                                     "correlation_id": envelope.get("correlation_id")})
                return data

            def __getattr__(self, name):
                return getattr(self.stream, name)

        class ReplyStream:
            def __init__(self, stream):
                self.stream = stream

            def write(self, data):
                envelope = json.loads(data)
                if mutation.startswith("ack-") and envelope.get("type") == "message_deliver" and any(
                    row["type"] == "attachment_upload_complete_request"
                    and row["correlation_id"] == envelope.get("correlation_id") for row in requests
                ):
                    payload = envelope["payload"]
                    field, value = {
                        "ack-conversation": ("conversation_id", "owned_other_peer"),
                        "ack-actor": ("sender_user_id", "u_bob"),
                        "ack-message": ("message_id", ""),
                        "ack-attachment": ("attachment_id", ""),
                        "ack-filename": ("filename", "other.txt"),
                        "ack-size": ("size_bytes", len(BODY) + 1),
                        "ack-size-fraction": ("size_bytes", len(BODY) + 0.5),
                    }[mutation]
                    payload[field] = value
                    acknowledgements.append(mutation)
                    self.stream.write((json.dumps(envelope) + "\n").encode("utf-8"))
                    return len(data)
                if envelope.get("type") == "account_features_response":
                    features.append(mutation)
                    payload = envelope["payload"]
                    if mutation == "absent":
                        payload.pop("media_send_clear_draft_supported", None)
                    elif mutation == "foreign":
                        payload["user_id"] = "u_bob"
                    elif mutation in {"false", "numeric", "string", "null"}:
                        payload["media_send_clear_draft_supported"] = {
                            "false": False, "numeric": 1, "string": "true", "null": None,
                        }[mutation]
                    self.stream.write((json.dumps(envelope) + "\n").encode("utf-8"))
                    return len(data)
                return self.stream.write(data)

            def __getattr__(self, name):
                return getattr(self.stream, name)

        class Handler(original):
            def setup(self):
                super().setup()
                self.rfile = RequestStream(self.rfile)
                self.wfile = ReplyStream(self.wfile)

        server.RequestHandlerClass = Handler
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            yield server.server_address, app, requests, features, acknowledgements
        finally:
            server.shutdown()
            thread.join(5)
            assert not thread.is_alive()


def sdk_cases(binary: Path, folder: Path) -> list[dict]:
    rows = []
    for mode in ("supported", "legacy", "absent", "false", "numeric", "string", "null", "foreign",
                 "rebind-user", "rebind-session", "rebind-progress", "ack-conversation", "ack-actor",
                 "ack-message", "ack-attachment", "ack-filename", "ack-size", "ack-size-fraction"):
        with sdk_service(mode) as (endpoint, app, requests, features, acknowledgements):
            result = subprocess.run([str(binary), endpoint[0], str(endpoint[1]), mode],
                                    capture_output=True, text=True, timeout=60, check=False)
            (folder / f"sdk-{mode}.log").write_text(result.stdout + result.stderr, encoding="utf-8")
            uploads = [row for row in requests if row["type"].startswith("attachment_upload_")]
            inits = [row for row in uploads if row["type"] in {
                "attachment_upload_init_request", "attachment_upload_init_configured_request",
            }]
            (folder / f"sdk-{mode}-operations.json").write_text(json.dumps({
                "return_code": result.returncode, "feature_requests": len(features),
                "upload_types": [row["type"] for row in uploads],
                "init_payloads": [row["payload"] for row in inits],
                "declared_acknowledgement_mutations": acknowledgements,
            }, indent=2) + "\n", encoding="utf-8")
            assert result.returncode == 0, (mode, result.stdout, result.stderr)
            if mode == "supported":
                assert [row["payload"]["options"]["clear_draft"] for row in inits] == [False, True]
                assert len(features) == 2
            elif mode == "legacy":
                assert len(inits) == 3 and not features
                assert all("clear_draft" not in row["payload"].get("options", {}) for row in inits)
            elif mode == "rebind-progress":
                assert len(inits) == 1 and len(uploads) == 1
                assert inits[0]["payload"]["options"]["clear_draft"] is False
            elif mode.startswith("ack-"):
                assert acknowledgements == [mode] and len(inits) == 1 and len(features) == 1
                assert inits[0]["payload"]["options"]["clear_draft"] is False
                assert [row["type"] for row in uploads].count("attachment_upload_complete_request") == 1
                published = [message for peer in app.state.conversations.values() for message in peer.messages
                             if message.get("text") == CAPTION]
                assert len(published) == 1, "Bad ACK caused fallback, duplicate send or lost the actual media commit"
            else:
                assert not uploads and features
            rows.append({"case": mode, "type": "real-product-path with declared fixture-only response mutation"
                         if mode not in {"supported", "legacy"} else "real-product-path",
                         "passed": True, "upload_rpcs": len(uploads), "init_payloads": [row["payload"] for row in inits]})
    return rows


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path)
    parser.add_argument("--sdk-only", action="store_true")
    args = parser.parse_args()
    folder = args.evidence_dir.resolve()
    folder.mkdir(parents=True, exist_ok=False)
    names = ["server/server/protocol.py", "server/server/app.py", "server/server/services/chat.py",
             "server/server/services/drafts.py", "scripts/validate_attachment_draft_policy.py"]
    binary = args.sdk_binary.resolve() if args.sdk_binary else None
    binary_sha256 = hashlib.sha256(binary.read_bytes()).hexdigest() if binary else None
    if binary:
        names.extend([
            "client/src/backend/message_send_options.h", "client/src/backend/backend_models.h",
            "client/src/backend/chat_backend.h", "client/src/transport/control_plane_client.h",
            "client/src/transport/control_plane_client.cpp", "client/src/transport/attachment_send_policy_test.cpp",
        ])
    frozen = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in names}
    rows = []
    try:
        if not args.sdk_only:
            for backend in ("json", "sqlite"):
                rows.extend(api_cases(folder, backend))
        if args.sdk_binary:
            rows.extend(sdk_cases(args.sdk_binary.resolve(), folder))
        assert rows and all(row["passed"] for row in rows)
        assert all(hashlib.sha256((ROOT / name).read_bytes()).hexdigest() == value
                   for name, value in frozen.items())
        assert not binary or hashlib.sha256(binary.read_bytes()).hexdigest() == binary_sha256
    except Exception as error:
        (folder / "failure.json").write_text(json.dumps({
            "passed": False, "completed": rows, "error": type(error).__name__ + ": " + str(error),
            "source_sha256": frozen,
            "sdk_binary_sha256": binary_sha256,
        }, indent=2) + "\n", encoding="utf-8")
        raise
    (folder / "verification.json").write_text(json.dumps({
        "passed": True, "cases": rows, "source_sha256": frozen,
        "sdk_binary": str(args.sdk_binary) if args.sdk_binary else None,
        "sdk_binary_sha256": binary_sha256,
        "boundary": "Owned media draft policy only; upload buffers ephemeral. No PostgreSQL, complete media retry, desktop/native or whole-stage acceptance inferred.",
    }, indent=2) + "\n", encoding="utf-8")
    print(f"Media draft policy: {len(rows)} checks passed")


if __name__ == "__main__":
    main()

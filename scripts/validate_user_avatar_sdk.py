"""Verify the linked Qt-free avatar SDK against durable authenticated TCP services."""
from __future__ import annotations

import argparse
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import AVATAR_FIXTURE
from scripts.validate_connection_resume import Peer
from scripts.validate_user_avatar import domain_snapshot, privacy
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType


def verify(binary: Path, evidence: Path, storage_kind: str, fault: str) -> dict[str, Any]:
    evidence.mkdir(parents=True, exist_ok=False)
    attempts: list[dict[str, Any]] = []
    fetched: list[str] = []
    dropped = threading.Event()
    with tempfile.TemporaryDirectory(prefix="user-avatar-sdk-") as directory:
        storage = {
            "state_file" if storage_kind == "json" else "db_file": str(Path(directory) / "state"),
            "attachment_dir": str(Path(directory) / "attachments"),
        }
        app = ServerApplication(**storage)
        original_dispatch = app.dispatch
        with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
            if fault == "drop":
                original_handler = server.RequestHandlerClass

                class Stream:
                    def __init__(self, stream: Any):
                        self.stream = stream

                    def write(self, frame: bytes) -> int:
                        response = json.loads(frame)
                        if (not dropped.is_set()
                                and response.get("type") == "user_avatar_response"
                                and response.get("correlation_id", "").startswith("rpc_")):
                            dropped.set()
                            return len(frame)
                        return self.stream.write(frame)

                    def __getattr__(self, name: str) -> Any:
                        return getattr(self.stream, name)

                class Handler(original_handler):
                    def setup(self) -> None:
                        super().setup()
                        self.wfile = Stream(self.wfile)

                server.RequestHandlerClass = Handler
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            try:
                with Peer(server.server_address) as owner:
                    created = owner.request(MessageType.REGISTER_REQUEST, {
                        "username": "avatar_owner", "password": "avatar_owner_pw",
                        "display_name": "Avatar Owner", "device_id": "avatar-sdk-owner",
                    })
                    assert created["type"] == "register_response", created
                    owner.login("avatar_owner")
                    uploaded = owner.request(MessageType.AVATAR_UPLOAD_REQUEST, {
                        "content_b64": AVATAR_FIXTURE,
                    })
                    assert uploaded["type"] == "avatar_upload_response", uploaded
                    primary = uploaded["payload"]["avatar_attachment_id"]
                    visible = primary
                    if fault == "hidden":
                        visible = ""
                    elif fault == "public":
                        visible = privacy(owner, "nobody", public=AVATAR_FIXTURE)["public_avatar_attachment_id"]
                    else:
                        privacy(owner, "everybody")

                    def dispatch(request: dict[str, Any], **options: Any) -> dict[str, Any]:
                        target_request = (
                            request.get("type") == "user_avatar_get_request"
                            and request.get("payload", {}).get("user_id") == owner.actor
                        )
                        before = domain_snapshot(app) if target_request else None
                        response = original_dispatch(request, **options)
                        if request.get("type") == "attachment_fetch_request":
                            if response["type"] == "attachment_fetch_response":
                                assert response["payload"]["content_b64"] == AVATAR_FIXTURE
                                fetched.append(response["payload"]["attachment_id"])
                        if not target_request:
                            return response
                        assert domain_snapshot(app) == before, "Metadata read mutated domain state"
                        attempts.append(deepcopy(request["payload"]))
                        assert response["type"] == "user_avatar_response", response
                        if len(attempts) == 1:
                            if fault in ("actor", "session"):
                                response["actor_user_id" if fault == "actor" else "session_id"] = "wrong-owner"
                            elif fault == "target":
                                response["payload"]["user_id"] = "wrong-target"
                            elif fault == "type":
                                response["type"] = "profile_get_response"
                            elif fault in ("missing_target", "missing_photo"):
                                response["payload"].pop("user_id" if fault == "missing_target" else "avatar_attachment_id")
                            elif fault in ("number_photo", "null_photo", "object_photo"):
                                response["payload"]["avatar_attachment_id"] = {
                                    "number_photo": 1, "null_photo": None, "object_photo": {},
                                }[fault]
                            elif fault == "error":
                                response["type"] = "error"
                                response["payload"] = {
                                    "code": "attachment_access_denied", "message": "Declared SDK error fixture.",
                                }
                        if fault == "revoke" and len(attempts) == 2:
                            privacy(owner, "nobody")
                        return response

                    app.dispatch = dispatch
                    mode = fault if fault in ("basic", "hidden", "public", "revoke", "drop", "error") else "malformed"
                    result = subprocess.run([
                        str(binary), str(server.server_address[1]), owner.actor, visible, mode,
                    ], capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30)
                    (evidence / "sdk.log").write_text(result.stdout + result.stderr, encoding="utf-8")
                    assert result.returncode == 0, (fault, result.stdout, result.stderr)
                    assert len(attempts) == (3 if fault == "revoke" else 2), attempts
                    assert all(attempt == {"user_id": owner.actor} for attempt in attempts)
                    assert fetched == ([] if fault in ("hidden", "revoke") else [visible]), fetched
                    assert dropped.is_set() == (fault == "drop")
                    assert all(owner.actor not in chat.participant_user_ids for chat in app.state.conversations.values())
                    owner_id = owner.actor
            finally:
                server.shutdown()
                thread.join(5)
                assert not thread.is_alive(), "Owned avatar service did not stop"
        restored = ServerApplication(**storage)
        assert restored.state.users[owner_id].avatar_attachment_id == primary
        assert restored.chat_service.profile_photo_for(owner_id, "u_bob") == (
            "" if fault in ("hidden", "revoke") else visible
        )
        assert all(owner_id not in chat.participant_user_ids for chat in restored.state.conversations.values())
    proof = {
        "storage": storage_kind, "fault": fault, "sdk_return_code": result.returncode,
        "strict_attempts": len(attempts), "actual_png_fetches": len(fetched),
        "sdk_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
        "boundary": "Linked actual Qt-free C++ SDK and durable authenticated Python TCP. Malformed/error/dropped replies are declared post-dispatch fixtures. Upload/privacy/revocation/fetch/no-chat/reload use actual service paths. No decoded GUI/cache or physical audio claim.",
    }
    (evidence / "verification.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
    print(storage_kind, fault, "actual SDK/avatar/privacy/bytes/retry passed", flush=True)
    return proof


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    binary = args.binary.resolve()
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    unit = subprocess.run([str(binary)], capture_output=True, text=True, encoding="utf-8", timeout=30)
    (evidence / "unit.log").write_text(unit.stdout + unit.stderr, encoding="utf-8")
    assert unit.returncode == 0, (unit.stdout, unit.stderr)
    faults = (
        "basic", "hidden", "public", "revoke", "target", "actor", "session", "type",
        "missing_target", "missing_photo", "number_photo", "null_photo", "object_photo", "error", "drop",
    )
    cases = [verify(binary, evidence / kind / fault, kind, fault)
             for kind in ("json", "sqlite") for fault in faults]
    (evidence / "verification.json").write_text(json.dumps({
        "unit_return_code": unit.returncode, "cases": cases,
    }, indent=2) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

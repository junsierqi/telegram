"""Exercise the actual optional contact SDK; post-commit reply faults are declared fixtures."""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
import threading
from copy import deepcopy
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer
from scripts.validate_contact_vcard import VCARD
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType

MODES = (
    "basic", "request", "request-type", "replay", "replay-type", "conversation", "sender", "message",
    "actor", "session", "type", "card", "card-type", "user", "user-type", "name", "name-type",
    "username", "detail", "detail-type", "detail-missing", "timestamp", "timestamp-type", "error", "drop",
)


def mutate(envelope: dict, mode: str) -> None:
    payload = envelope["payload"]
    if mode == "request":
        payload["request_id"] = "different-operation"
    elif mode == "request-type":
        payload["request_id"] = 1
    elif mode == "replay":
        payload.pop("replayed")
    elif mode == "replay-type":
        payload["replayed"] = 1
    elif mode == "conversation":
        payload["conversation_id"] = "another-room"
    elif mode == "sender":
        payload["sender_user_id"] = "u_bob"
    elif mode == "message":
        payload["message_id"] = ""
    elif mode == "actor":
        envelope["actor_user_id"] = "u_bob"
    elif mode == "session":
        envelope["session_id"] = "unrelated-session"
    elif mode == "type":
        envelope["type"] = "contact_list_response"
    elif mode == "card":
        payload.pop("contact_card")
    elif mode == "card-type":
        payload["contact_card"] = []
    elif mode == "user":
        payload["contact_card"]["user_id"] = "u_bob"
    elif mode == "user-type":
        payload["contact_card"]["user_id"] = None
    elif mode == "name":
        payload["contact_card"]["display_name"] = "Unrelated snapshot"
    elif mode == "name-type":
        payload["contact_card"]["display_name"] = 1
    elif mode == "username":
        payload["contact_card"]["username"] = "unexpected_account_link"
    elif mode == "detail":
        payload["contact_card"]["vcard"] = VCARD.replace("First", "Wrong")
    elif mode == "detail-type":
        payload["contact_card"]["vcard"] = None
    elif mode == "detail-missing":
        payload["contact_card"].pop("vcard")
    elif mode == "timestamp":
        payload["created_at_ms"] = 1.5
    elif mode == "timestamp-type":
        payload["created_at_ms"] = "1"
    elif mode == "error":
        envelope["type"] = "error"
        envelope["payload"] = {"code": "blocked_by_recipient", "message": "Owned structured error fixture"}


def cache_cards(value: object) -> list[dict]:
    result = []
    if isinstance(value, dict):
        if isinstance(value.get("contact_card"), dict):
            result.append(value["contact_card"])
        for child in value.values():
            result.extend(cache_cards(child))
    elif isinstance(value, list):
        for child in value:
            result.extend(cache_cards(child))
    return result


def actual_case(binary: Path, directory: Path, storage: str, mode: str) -> dict:
    directory.mkdir(parents=True)
    app = ServerApplication(**{
        "state_file" if storage == "json" else "db_file":
            str(directory / ("state.json" if storage == "json" else "state.sqlite3")),
    })
    vcard_file = directory / "contact.vcf"
    vcard_file.write_bytes(VCARD.encode("utf-8"))
    cache = directory / "core-cache.json"
    committed = []
    with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
        original = server.RequestHandlerClass

        class ReplyStream:
            def __init__(self, stream) -> None:
                self.stream = stream

            def write(self, data: bytes) -> int:
                envelope = json.loads(data)
                if (
                    not committed and envelope.get("type") == "message_deliver"
                    and not envelope.get("correlation_id", "").startswith("push_")
                    and envelope.get("payload", {}).get("request_id") == "contact-sdk-raw"
                ):
                    committed.append(envelope["payload"]["message_id"])
                    if mode == "drop":
                        return len(data)
                    envelope = deepcopy(envelope)
                    mutate(envelope, mode)
                    data = (json.dumps(envelope, ensure_ascii=False) + "\n").encode("utf-8")
                return self.stream.write(data)

            def __getattr__(self, name: str):
                return getattr(self.stream, name)

        class Handler(original):
            def setup(self) -> None:
                super().setup()
                self.wfile = ReplyStream(self.wfile)

        server.RequestHandlerClass = Handler
        worker = threading.Thread(target=server.serve_forever, daemon=True)
        worker.start()
        try:
            with Peer(server.server_address) as owner:
                owner.login("alice")
                reply = owner.request(MessageType.CONTACT_ADD, {
                    "target_user_id": "u_bob", "display_name": "Private Sender Alias",
                })
                assert reply["type"] == "contact_list_response", reply
            arguments = [str(server.server_address[1]), mode, str(vcard_file), str(cache), "u_bob"]
            result = subprocess.run([str(binary), *arguments], capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=45, check=False)
            (directory / "sdk.log").write_text(result.stdout + result.stderr, encoding="utf-8")
            assert result.returncode == 0, (storage, mode, result.stdout, result.stderr)
            assert len(committed) == 1
            source = app.state.conversations["conv_alice_bob"]
            original_rows = [row for row in source.messages if row.get("send_request_id") == "contact-sdk-raw"]
            assert len(original_rows) == 1 and original_rows[0]["message_id"] == committed[0]
            assert original_rows[0]["contact_card"]["vcard"] == VCARD
            cards = cache_cards(json.loads(cache.read_text(encoding="utf-8")))
            assert any(card.get("user_id") == "" and card.get("vcard") == VCARD for card in cards)
            assert any(card.get("user_id") == "u_bob" and set(card) == {"user_id", "display_name", "username"}
                       for card in cards), "Legacy cache shape changed"
            arguments[1] = "restore"
            restored = subprocess.run([str(binary), *arguments], capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=45, check=False)
            (directory / "cache-process.log").write_text(restored.stdout + restored.stderr, encoding="utf-8")
            assert restored.returncode == 0, (storage, mode, restored.stdout, restored.stderr)
        finally:
            server.shutdown()
            worker.join(5)
            assert not worker.is_alive()
    return {"storage": storage, "mode": mode, "single_committed_raw_message": True,
            "actual_sdk_and_retry": True, "independent_cache_process": True, "legacy_cache_shape": True}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--modes", nargs="+", choices=MODES, default=MODES)
    args = parser.parse_args()
    args.evidence_dir.mkdir(parents=True, exist_ok=True)
    binary = args.binary.resolve()
    subprocess.run([str(binary)], check=True, timeout=30)
    records = []
    for storage in ("json", "sqlite"):
        for mode in args.modes:
            records.append(actual_case(binary, args.evidence_dir / (storage + "-" + mode), storage, mode))
            (args.evidence_dir / "contact-details-sdk.json").write_text(
                json.dumps(records, indent=2) + "\n", encoding="utf-8")
            print("[ok] actual contact details SDK", storage, mode, flush=True)


if __name__ == "__main__":
    main()

"""Verify saved business addresses and authorized profile publication."""
import argparse
import json
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.business_profile_snapshot_cases import verify_failure_transaction
from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(**storage):
    app = ServerApplication(**storage)
    app.state.account_features["u_alice"] = {"premium": True}
    get = MessageType.BUSINESS_LOCATION_GET_REQUEST
    update = MessageType.BUSINESS_LOCATION_UPDATE_REQUEST
    details = MessageType.PEER_PROFILE_DETAILS_REQUEST
    peer = {"conversation_id": "conv_alice_bob"}
    config = {"address": "  Example Studio\r\nMain Street  ", "latitude_e6": 0, "longitude_e6": -12345678, "revision": 0}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as second:
        alice.login("alice")
        second.login("alice")
        bob.login("bob")
        assert not bob.request(details, peer)["payload"]["business_location"]
        error(bob, update, config, "conversation_permission_denied")
        error(alice, update, {**config, "latitude_e6": True}, "invalid_input_payload")
        error(alice, update, {**config, "longitude_e6": 180_000_001}, "invalid_input_payload")
        error(alice, update, {**config, "latitude_e6": None}, "invalid_input_payload")
        error(alice, update, {**config, "address": "😀" * 129}, "invalid_input_payload")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("write failure")):
            error(alice, update, config, "unknown")
        assert not alice.request(get, {})["payload"]["address"]
        saved = alice.request(update, config)["payload"]
        published = {"address": "Example Studio\nMain Street", "latitude_e6": 0, "longitude_e6": -12345678}
        assert saved["revision"] == 1 and all(saved[key] == value for key, value in published.items())
        assert bob.request(details, peer)["payload"]["business_location"] == published
        assert second.request(get, {})["payload"] == saved
        assert any(event["type"] == "business_location_changed" and event["payload"] == saved for event in second.pending)
        error(second, update, config, "business_location_conflict")
        app.block_mute_service.block("u_alice", "u_bob")
        error(bob, details, peer, "blocked_by_recipient")
        app.block_mute_service.unblock("u_alice", "u_bob")
    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert bob.request(details, peer)["payload"]["business_location"] == published
        no_coordinates = alice.request(update, {"address": "New address", "revision": 1})["payload"]
        assert no_coordinates["revision"] == 2 and no_coordinates["latitude_e6"] is None
        assert bob.request(details, peer)["payload"]["business_location"]["address"] == "New address"
        assert alice.request(update, {"revision": 2})["payload"]["revision"] == 3
        assert not bob.request(details, peer)["payload"]["business_location"]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    cases = []
    with TemporaryDirectory(prefix="business-location-") as tmp:
        verify(db_file=str(Path(tmp) / "location.sqlite"))
        verify(state_file=str(Path(tmp) / "location.json"))
        for storage_name in ("json", "sqlite"):
            key = "state_file" if storage_name == "json" else "db_file"
            for mode in ("set", "reset"):
                for concurrent in (False, True):
                    name = f"failure-{storage_name}-{mode}-{int(concurrent)}"
                    storage = {key: str(Path(tmp) / name)}
                    cases.append(verify_failure_transaction(storage, "location", mode, concurrent, storage_name))
    print("[ok] Business location profile access, exact coordinates, rollback and restart")
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
        (args.evidence_dir / "verification.json").write_text(json.dumps({
            "passed": True, "feature": "location", "original_storage_scenarios": 2,
            "cases": cases,
            "boundary": "Original verify unchanged; eight additional field-specific actualTCP set/reset serial/concurrent JSON/SQLite failures, original-style owned eligibility/fixed-clock and explicit pre-write fault/barrier/independent original snapshot. Same-process reopens; physicalPG/distinct process/Core/native evidence separate. No purchase or real entitlement mutation.",
        }, indent=2), encoding="utf-8")

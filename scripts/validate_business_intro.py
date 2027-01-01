"""Check the saved start page and private-chat publication over TCP."""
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
    get = MessageType.BUSINESS_INTRO_GET_REQUEST
    update = MessageType.BUSINESS_INTRO_UPDATE_REQUEST
    details = MessageType.PEER_PROFILE_DETAILS_REQUEST
    target = {"conversation_id": "conv_alice_bob"}
    intro = {"title": "Welcome", "description": "Please include a reference number.", "greeting_icon": "👋"}
    patch_payload = {**intro, "revision": 0}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as second, Peer(endpoint) as bob:
        alice.login("alice")
        second.login("alice")
        bob.login("bob")
        assert alice.request(get, {})["payload"]["greeting_icons"]
        error(bob, update, patch_payload, "conversation_permission_denied")
        error(alice, update, {**patch_payload, "title": "🎉" * 17}, "invalid_input_payload")
        error(alice, update, {**patch_payload, "greeting_icon": "unknown"}, "invalid_input_payload")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("write failure")):
            error(alice, update, patch_payload, "unknown")
        assert not bob.request(details, target)["payload"]["business_intro"]
        saved = alice.request(update, patch_payload)["payload"]
        assert saved["revision"] == 1 and saved["title"] == intro["title"]
        assert second.request(get, {})["payload"] == saved
        assert any(event["type"] == "business_intro_changed" and event["payload"] == saved for event in second.pending)
        error(second, update, patch_payload, "business_intro_conflict")
        assert bob.request(details, target)["payload"]["business_intro"] == intro
        assert alice.request(details, target)["payload"]["business_intro"] == {}
        assert not bob.request(get, {})["payload"]["title"]
        app.block_mute_service.block("u_alice", "u_bob")
        error(bob, details, target, "blocked_by_recipient")
        app.block_mute_service.unblock("u_alice", "u_bob")

    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert bob.request(details, target)["payload"]["business_intro"] == intro
        assert alice.request(update, {"revision": 1})["payload"]["revision"] == 2
        assert bob.request(details, target)["payload"]["business_intro"] == {}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    cases = []
    with TemporaryDirectory(prefix="business-intro-") as tmp:
        verify(db_file=str(Path(tmp) / "intro.sqlite"))
        verify(state_file=str(Path(tmp) / "intro.json"))
        for storage_name in ("json", "sqlite"):
            key = "state_file" if storage_name == "json" else "db_file"
            for mode in ("set", "reset"):
                for concurrent in (False, True):
                    name = f"failure-{storage_name}-{mode}-{int(concurrent)}"
                    storage = {key: str(Path(tmp) / name)}
                    cases.append(verify_failure_transaction(storage, "intro", mode, concurrent, storage_name))
    print("[ok] Business start page ownership, Unicode, privacy, rollback, reset and restart")
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
        (args.evidence_dir / "verification.json").write_text(json.dumps({
            "passed": True, "feature": "intro", "original_storage_scenarios": 2,
            "cases": cases,
            "boundary": "Original verify unchanged; eight additional field-specific actualTCP set/reset serial/concurrent JSON/SQLite failures, original-style owned eligibility/fixed-clock and explicit pre-write fault/barrier/independent original snapshot. Same-process reopens; physicalPG/distinct process/Core/native evidence separate. No purchase or real entitlement mutation.",
        }, indent=2), encoding="utf-8")

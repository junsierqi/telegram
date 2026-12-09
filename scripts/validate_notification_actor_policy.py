"""Verify own notification actor policy and its portable SDK over real TCP."""
from __future__ import annotations

import argparse
import hashlib
import json
import subprocess
import sys
import threading
import time
from contextlib import ExitStack
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import error, snapshot
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType

CASES = ("normal", "disabled", "hidden", "drop", "missing", "numeric", "string", "null", "payload",
         "wrong_type", "wrong_session", "missing_session", "wrong_actor", "missing_actor", "sender",
         "missing_revision", "revision_boolean", "revision_fraction", "revision_negative", "revision_overflow",
         "missing_change", "change_boolean", "change_negative", "change_fraction", "change_overflow", "error")


def actor_policy(peer: Peer, sender: str) -> dict[str, Any]:
    response = peer.request(MessageType.NOTIFICATION_ACTOR_POLICY_REQUEST, {"sender_user_id": sender})
    assert response["type"] == "notification_actor_policy_response", response.get("payload")
    result = response["payload"]
    assert set(result) == {"sender_user_id", "enabled", "revision", "next_change_ms"}
    assert result["sender_user_id"] == sender and type(result["enabled"]) is bool
    assert type(result["revision"]) is int and type(result["next_change_ms"]) is int
    return result


def update_rules(peer: Peer, **changes: Any) -> dict[str, Any]:
    current = peer.request(MessageType.NOTIFICATION_RULES_GET_REQUEST, {})["payload"]
    response = peer.request(MessageType.NOTIFICATION_RULES_UPDATE_REQUEST, {
        "revision": current["revision"], **changes,
    })
    assert response["type"] == "notification_rules_response", response.get("payload")
    return response["payload"]


def verify_api(storage: dict[str, str]) -> None:
    clock = [time.time()]
    app = ServerApplication(clock=lambda: clock[0], **storage)
    app.auth_service.register(username="charlie", password="charlie_pw", display_name="Charlie",
                              device_id="actor-policy-charlie")
    private = "conv_alice_bob"
    with ExitStack() as stack:
        endpoint = stack.enter_context(local_server(app))
        alice, bob, mirror, charlie = [stack.enter_context(Peer(endpoint)) for _ in range(4)]
        for peer, username in ((alice, "alice"), (bob, "bob"), (mirror, "alice"), (charlie, "charlie")):
            peer.login(username)
        assert actor_policy(alice, bob.actor) == {
            "sender_user_id": bob.actor, "enabled": True, "revision": 0, "next_change_ms": 0,
        }
        update_rules(bob, category="private", enabled=False)
        assert not actor_policy(bob, alice.actor)["enabled"]
        assert actor_policy(alice, bob.actor)["enabled"]
        conversations = set(app.state.conversations)
        preferences = deepcopy(app.state.account_settings)
        views = deepcopy(app.state.history_views)
        assert actor_policy(alice, charlie.actor)["enabled"]
        assert set(app.state.conversations) == conversations
        assert app.state.account_settings == preferences and app.state.history_views == views
        update_rules(alice, category="private", enabled=False)
        assert not actor_policy(alice, charlie.actor)["enabled"]
        assert not actor_policy(mirror, bob.actor)["enabled"]
        exception = {"conversation_id": private, "muted_until_ms": 0, "sound_enabled": True,
                     "preview_enabled": None}
        update_rules(alice, exceptions=[exception])
        assert actor_policy(alice, bob.actor)["enabled"]
        removed = alice.request(MessageType.CONVERSATION_HISTORY_UPDATE_REQUEST, {
            "conversation_id": private, "remove_conversation": True, "for_everyone": False,
        })
        assert removed["type"] == "conversation_history_updated" and snapshot(alice, private) is None
        hidden = deepcopy(app.state.history_views[(alice.actor, private)])
        assert actor_policy(alice, bob.actor)["enabled"]
        assert app.state.history_views[(alice.actor, private)] == hidden
        assert snapshot(alice, private) is None and set(app.state.conversations) == conversations
        until = int(clock[0] * 1000) + 60000
        update_rules(alice, exceptions=[{**exception, "muted_until_ms": until}])
        timed = actor_policy(alice, bob.actor)
        assert not timed["enabled"] and timed["next_change_ms"] == until
        clock[0] += 61
        expired = actor_policy(alice, bob.actor)
        assert expired["enabled"] and expired["next_change_ms"] == 0
        update_rules(alice, category="private", enabled=True)
        update_rules(alice, category="private", clear_exceptions=True)
        until = int(clock[0] * 1000) + 60000
        update_rules(alice, category="private", category_muted_until_ms=until)
        assert actor_policy(alice, bob.actor)["next_change_ms"] == until
        assert not actor_policy(alice, bob.actor)["enabled"]
        clock[0] += 61
        assert actor_policy(alice, bob.actor)["enabled"]
        for enabled in (False, True):
            response = alice.request(MessageType.ACCOUNT_SETTINGS_UPDATE_REQUEST, {"notifications_enabled": enabled})
            assert response["type"] == "account_settings_response"
            assert actor_policy(alice, bob.actor)["enabled"] is enabled
        for malformed in ({}, {"sender_user_id": ""}, {"sender_user_id": False},
                          {"sender_user_id": []}, {"sender_user_id": bob.actor, "viewer_user_id": bob.actor},
                          {"sender_user_id": bob.actor, "session_id": mirror.credential}, []):
            error(alice, MessageType.NOTIFICATION_ACTOR_POLICY_REQUEST, malformed, "invalid_input_payload")
        error(alice, MessageType.NOTIFICATION_ACTOR_POLICY_REQUEST, {"sender_user_id": "owned-unknown-user"},
              "unknown_user")
        forged = alice.request(MessageType.NOTIFICATION_ACTOR_POLICY_REQUEST, {"sender_user_id": bob.actor}, actor=bob.actor)
        assert forged["type"] == "error" and forged["payload"]["code"] == "session_actor_mismatch"
        assert alice.request(MessageType.NOTIFICATION_ACTOR_POLICY_REQUEST, {"sender_user_id": bob.actor},
                             credential="owned-invalid-session")["type"] == "error"
        legacy = alice.request(MessageType.CONVERSATION_MUTE_UPDATE_REQUEST, {
            "conversation_id": private, "muted_until_ms": -1,
        })
        assert legacy["type"] == "conversation_mute_update_response", legacy.get("payload")
        assert not actor_policy(alice, bob.actor)["enabled"]
        assert actor_policy(alice, bob.actor)["next_change_ms"] == 0
        assert snapshot(alice, private) is None
        deleted = charlie.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "charlie_pw", "two_fa_code": ""})
        assert deleted["type"] == "account_delete_response"
        error(alice, MessageType.NOTIFICATION_ACTOR_POLICY_REQUEST, {"sender_user_id": charlie.actor}, "unknown_user")
    restored = ServerApplication(clock=lambda: clock[0], **storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        assert not actor_policy(alice, "u_bob")["enabled"]
        assert snapshot(alice, private) is None
    print("[ok] own actor policy category/override/legacy/expiry/master/hidden/no-create/isolation and reload")


def verify_sdk(binary: Path, evidence: Path, storage_kind: str, mode: str) -> dict[str, Any]:
    evidence.mkdir(parents=True, exist_ok=False)
    injected = threading.Event()
    logins = []
    with TemporaryDirectory(prefix="actor-policy-sdk-") as temporary:
        storage = {"state_file" if storage_kind == "json" else "db_file": str(Path(temporary) / "state")}
        app = ServerApplication(**storage)
        with local_server(app) as endpoint, Peer(endpoint) as setup:
            if mode in ("disabled", "hidden"):
                setup.login("alice")
                update_rules(setup, category="private", enabled=False)
                if mode == "hidden":
                    assert setup.request(MessageType.CONVERSATION_HISTORY_UPDATE_REQUEST, {
                        "conversation_id": "conv_alice_bob", "remove_conversation": True, "for_everyone": False,
                    })["type"] == "conversation_history_updated"
        before = set(app.state.conversations)
        original_dispatch = app.dispatch

        def dispatch(request: dict[str, Any], **options: Any) -> dict[str, Any]:
            started = time.monotonic()
            response = original_dispatch(request, **options)
            if request.get("type") == "login_request":
                logins.append({"type": response.get("type"), "code": response.get("payload", {}).get("code"),
                               "elapsed_ms": round((time.monotonic() - started) * 1000)})
            if (mode not in ("normal", "disabled", "hidden", "drop") and not injected.is_set()
                    and request.get("type") == "notification_actor_policy_request"
                    and response.get("type") == "notification_actor_policy_response"):
                injected.set()
                response = deepcopy(response)
                fields = response["payload"]
                if mode == "missing":
                    fields.pop("enabled")
                elif mode in ("numeric", "string", "null"):
                    fields["enabled"] = {"numeric": 1, "string": "true", "null": None}[mode]
                elif mode == "payload":
                    response["payload"] = []
                elif mode == "wrong_type":
                    response["type"] = "profile_response"
                elif mode in ("wrong_session", "wrong_actor"):
                    response["session_id" if mode == "wrong_session" else "actor_user_id"] = "owned-other"
                elif mode in ("missing_session", "missing_actor"):
                    response.pop("session_id" if mode == "missing_session" else "actor_user_id")
                elif mode == "sender":
                    fields["sender_user_id"] = "owned-other-sender"
                elif mode in ("missing_revision", "missing_change"):
                    fields.pop("revision" if mode == "missing_revision" else "next_change_ms")
                elif mode.startswith(("revision_", "change_")):
                    field = "revision" if mode.startswith("revision_") else "next_change_ms"
                    fault = mode.split("_", 1)[1]
                    fields[field] = {"boolean": True, "fraction": 0.5, "negative": -1,
                                     "overflow": 2147483648 if field == "revision" else 9007199254740992}[fault]
                elif mode == "error":
                    response["type"] = "error"
                    response["payload"] = {"code": "unknown", "message": "Owned actor policy reply fixture"}
                else:
                    raise AssertionError("Unknown owned actor policy fault")
            return response

        app.dispatch = dispatch
        with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
            if mode == "drop":
                original_handler = server.RequestHandlerClass

                class Stream:
                    def __init__(self, stream: Any) -> None:
                        self.stream = stream

                    def write(self, frame: bytes) -> int:
                        response = json.loads(frame)
                        if (not injected.is_set() and response.get("type") == "notification_actor_policy_response"
                                and response.get("correlation_id", "").startswith("rpc_")):
                            injected.set()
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
                result = subprocess.run([str(binary), str(server.server_address[1]), mode], capture_output=True,
                                        text=True, encoding="utf-8", errors="replace", timeout=120, check=False)
                (evidence / "sdk.log").write_text(result.stdout + result.stderr, encoding="utf-8")
                (evidence / "login-observations.json").write_text(json.dumps(logins, indent=2), encoding="utf-8")
                assert result.returncode == 0, f"Actor SDK failed: {storage_kind}/{mode}; see {evidence / 'sdk.log'}"
                assert mode in ("normal", "disabled", "hidden") or injected.is_set()
            finally:
                server.shutdown()
                thread.join(5)
                assert not thread.is_alive(), "Owned actor policy service failed to stop"
        assert set(app.state.conversations) == before
        restored = ServerApplication(**storage)
        policy = restored.notification_rules.actor_policy("u_alice", "u_bob", int(time.time() * 1000))
        assert policy["enabled"] is (mode not in ("disabled", "hidden"))
        report = {"result": "PASS", "storage": storage_kind, "case": mode,
                  "validation_type": "real-product-path; first response corruption/drop explicitly fixture-only",
                  "boundary": "Actual static Qt-free SDK and read-only own policy service. No UI cache/rendering,"
                              " independent process restart or live PostgreSQL acceptance."}
        (evidence / "manifest.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        return report


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path)
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--storage", choices=("json", "sqlite", "both"), default="both")
    parser.add_argument("--case", choices=CASES)
    args = parser.parse_args()
    with TemporaryDirectory(prefix="actor-policy-api-") as temporary:
        if args.binary is None:
            for storage in ("json", "sqlite") if args.storage == "both" else (args.storage,):
                verify_api({"state_file" if storage == "json" else "db_file": str(Path(temporary) / storage)})
            return
    assert args.evidence_dir is not None
    binary = args.binary.resolve(strict=True)
    rows = []
    for storage in ("json", "sqlite") if args.storage == "both" else (args.storage,):
        for mode in (args.case,) if args.case else CASES:
            rows.append(verify_sdk(binary, args.evidence_dir / (storage + "-" + mode), storage, mode))
            print("[ok] actual actor policy SDK", storage, mode, flush=True)
    (args.evidence_dir / "manifest.json").write_text(json.dumps({
        "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(), "cases": rows, "result": "PASS",
    }, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()

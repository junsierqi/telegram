"""Verify Business text-link sharing through owned TCP and persistent service data."""
from __future__ import annotations

import argparse
from copy import deepcopy
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_business_links import verify as verify_lifecycle
from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_server_entrypoint import cli_server
from scripts.validate_story_album_sharing import entitlement_fixture, preflight, target
from scripts.validate_story_management import request
from server.server.app import ServerApplication
from server.server.protocol import MessageType as T


def create_link(peer: Peer) -> dict:
    current = request(peer, T.BUSINESS_LINKS_GET_REQUEST, {}, "business_links_response")
    result = request(peer, T.BUSINESS_LINK_MUTATE_REQUEST, {
        "operation": "create", "revision": current["revision"], "title": "Owned Business source",
        "text": "Recipient preset only", "formatting": {"spans": [], "blocks": []},
    }, "business_links_response")
    return result["links"][0]


def verify_delivery(alice: Peer, bob: Peer, link: dict) -> dict:
    url = link["url"]
    assert url == "telegram-like://business/" + link["id"]
    text = url + "\n\U0001f680Hello"
    formatting = {"spans": [{"offset": len(url) + 3, "length": 5, "tags": "**"}], "blocks": []}
    request(alice, T.FORMATTED_DRAFT_SAVE_REQUEST, {
        "conversation_id": "conv_alice_bob", "text": "Independent Business draft",
        "formatting": {"spans": [], "blocks": []},
    }, "draft_save_response")
    rows = preflight(alice, [target("conv_alice_bob"), target(user=alice.actor)], text, formatting=formatting)
    assert all(row["allowed"] for row in rows)
    payload = {"conversation_id": "conv_alice_bob", "request_id": "business-owned-original",
               "text": text, "formatting": formatting, "clear_draft": False, "silent": True}
    first = request(alice, T.MESSAGE_SEND_FORMATTED, payload, "message_deliver")
    retry = request(alice, T.MESSAGE_SEND_FORMATTED, payload, "message_deliver")
    assert first["message_id"] == retry["message_id"] and first["text"] == text
    assert first["formatting"] == formatting and first["silent"]
    assert "Recipient preset only" not in first["text"]
    drafts = request(alice, T.DRAFT_LIST_REQUEST, {}, "draft_list_response")
    assert any(row["conversation_id"] == "conv_alice_bob" and row["text"] == "Independent Business draft"
               for row in drafts["drafts"])
    before = request(alice, T.BUSINESS_LINKS_GET_REQUEST, {}, "business_links_response")
    assert before["links"][0]["clicks"] == 0
    resolved = request(bob, T.BUSINESS_LINK_RESOLVE_REQUEST, {"id": link["id"]}, "business_link_resolve_response")
    assert resolved["target_user_id"] == alice.actor and resolved["text"] == "Recipient preset only"
    after = request(alice, T.BUSINESS_LINKS_GET_REQUEST, {}, "business_links_response")
    assert after["revision"] == before["revision"] and after["links"][0]["clicks"] == 1
    request(bob, T.BLOCK_USER_REQUEST, {"target_user_id": alice.actor}, "block_user_ack")
    denied, = preflight(alice, [target("conv_alice_bob")], text)
    assert not denied["allowed"] and denied["error_code"] == "blocked_by_recipient"
    error(bob, T.BUSINESS_LINK_RESOLVE_REQUEST, {"id": link["id"]}, "business_link_missing")
    request(bob, T.UNBLOCK_USER_REQUEST, {"target_user_id": alice.actor}, "block_user_ack")
    return {"message_id": first["message_id"], "url": url, "draft_preserved": True, "visits": 1}


def verify_storage(storage: dict) -> dict:
    app = ServerApplication(**storage)
    entitlement_fixture(app, "u_alice", True)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        link = create_link(alice)
        before = deepcopy(app.state.account_features)
        with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("Readonly source saved")):
            for _ in range(3):
                current = request(alice, T.BUSINESS_LINKS_GET_REQUEST, {}, "business_links_response")
                assert current["links"][0] == link
        assert app.state.account_features == before
        proof = verify_delivery(alice, bob, link)
    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        saved = request(alice, T.BUSINESS_LINKS_GET_REQUEST, {}, "business_links_response")
        assert saved["links"][0]["clicks"] == 1
        assert any(row["message_id"] == proof["message_id"]
                   for room in restored.state.conversations.values() for row in room.messages)
    return proof


def run_sdk(binary: Path, folder: Path) -> list[dict]:
    rows = []
    cases = [("actual", None), ("legacy", "legacy"), ("wrong-actor", "actor"),
             ("wrong-session", "session"), ("missing-context", "missing-context"),
             ("duplicate", "duplicate"), ("url-id", "url-id"), ("query-url", "query-url"),
             ("fractional-clicks", "fractional-clicks"), ("negative-revision", "negative-revision"),
             ("premium-type", "premium-type"), ("personal-type", "personal-type"),
             ("malformed-format", "malformed-format"), ("null-title", "null-title"),
             ("resolve-actor", "resolve-actor"), ("resolve-session", "resolve-session"),
             ("resolve-target-type", "resolve-target-type"), ("resolve-text-type", "resolve-text-type"),
             ("resolve-format", "resolve-format")]
    for name, alteration in cases:
        app = ServerApplication()
        entitlement_fixture(app, "u_alice", True)
        with local_server(app) as endpoint:
            if alteration:
                with Peer(endpoint) as owner:
                    owner.login("alice")
                    create_link(owner)
            original = app.dispatch

            def dispatch(message: dict, **kwargs) -> dict:
                response = original(message, **kwargs)
                if alteration and alteration.startswith("resolve-"):
                    if message.get("type") != T.BUSINESS_LINK_RESOLVE_REQUEST.value:
                        return response
                    result = deepcopy(response)
                    if alteration == "resolve-actor":
                        result["actor_user_id"] = "u_bob"
                    elif alteration == "resolve-session":
                        result["session_id"] = "different-session"
                    elif alteration == "resolve-target-type":
                        result["payload"]["target_user_id"] = False
                    elif alteration == "resolve-text-type":
                        result["payload"]["text"] = []
                    elif alteration == "resolve-format":
                        result["payload"]["formatting"] = {"blocks": [{}]}
                    return result
                if message.get("type") != T.BUSINESS_LINKS_GET_REQUEST.value or not alteration:
                    return response
                result = deepcopy(response)
                payload = result["payload"]
                link = payload["links"][0]
                if alteration == "legacy":
                    for key in ("revision", "premium", "limit", "message_limit"):
                        payload.pop(key, None)
                    for key in ("title", "text", "formatting", "clicks"):
                        link.pop(key, None)
                elif alteration == "actor":
                    result["actor_user_id"] = "u_bob"
                elif alteration == "session":
                    result["session_id"] = "different-session"
                elif alteration == "missing-context":
                    result.pop("actor_user_id")
                elif alteration == "duplicate":
                    payload["links"].append(deepcopy(link))
                elif alteration == "url-id":
                    link["id"] = "0" * 32
                elif alteration == "query-url":
                    link["url"] += "?visit=1"
                elif alteration == "fractional-clicks":
                    link["clicks"] = 0.5
                elif alteration == "negative-revision":
                    payload["revision"] = -1
                elif alteration == "premium-type":
                    payload["premium"] = 1
                elif alteration == "personal-type":
                    payload["personal_links"] = [False]
                elif alteration == "malformed-format":
                    link["formatting"] = {"spans": [{}]}
                elif alteration == "null-title":
                    link["title"] = None
                return result

            app.dispatch = dispatch
            mode = ("actual" if not alteration else "legacy" if alteration == "legacy"
                    else "resolve-malformed" if alteration.startswith("resolve-") else "malformed")
            result = subprocess.run([str(binary.resolve()), endpoint[0], str(endpoint[1]), mode],
                                    cwd=ROOT, capture_output=True, text=True, timeout=120)
            (folder / ("sdk-" + name + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
            rows.append({"name": name, "mode": mode, "exit": result.returncode})
            (folder / "sdk-progress.json").write_text(json.dumps(rows, indent=2), encoding="utf-8")
            assert result.returncode == 0 and "[ok] actual Qt-free Business sharing" in result.stdout, name
    return rows


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--sdk-binary", "--binary", dest="sdk_binary", type=Path)
    parser.add_argument("--pg-dsn", default="")
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    evidence = args.evidence_dir or Path(tempfile.mkdtemp(prefix="business-sharing-evidence-"))
    evidence.mkdir(parents=True, exist_ok=True)
    proofs = {}
    with tempfile.TemporaryDirectory(prefix="business-sharing-") as temporary:
        root = Path(temporary)
        for kind in ("json", "sqlite"):
            proofs[kind] = verify_storage({"state_file" if kind == "json" else "db_file": str(root / kind)})
            verify_lifecycle(**{"state_file" if kind == "json" else "db_file": str(root / (kind + "-lifecycle"))})
            cli_root = root / ("cli-" + kind)
            cli_root.mkdir()
            prepared = ServerApplication(**{"state_file" if kind == "json" else "db_file": str(
                cli_root / ("state.json" if kind == "json" else "state.sqlite3"))})
            entitlement_fixture(prepared, "u_alice", True)
            with local_server(prepared) as endpoint, Peer(endpoint) as alice:
                alice.login("alice")
                link = create_link(alice)
            with cli_server(cli_root, evidence, "business-" + kind, kind, None) as (_, endpoint):
                with Peer(endpoint) as alice, Peer(endpoint) as bob:
                    alice.login("alice")
                    bob.login("bob")
                    proofs[kind]["cli"] = verify_delivery(alice, bob, link)
        if args.pg_dsn:
            from scripts.validate_message_send_idempotency import disposable_pg_schema
            with disposable_pg_schema(args.pg_dsn) as dsn:
                proofs["postgres"] = verify_storage({"pg_dsn": dsn})
        if args.sdk_binary:
            proofs["sdk"] = run_sdk(args.sdk_binary, evidence)
    (evidence / "proof.json").write_text(json.dumps({"passed": True, "results": proofs,
        "sdk_skipped": args.sdk_binary is None, "postgres_skipped": not args.pg_dsn,
        "boundary": "Real service/optional compiled Core only; native pages and whole stages are separate."},
        indent=2), encoding="utf-8")
    print("[ok] actual Business sharing API/read-only/rich/draft/receipt/restart/CLI")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

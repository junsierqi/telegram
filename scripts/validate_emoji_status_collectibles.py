"""Exercise trusted owned collectible inventory, existing media lifecycle and real SDK reads."""
from __future__ import annotations

import argparse
import base64
from copy import deepcopy
from dataclasses import asdict, replace
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_emoji_status import publish_status_documents
from scripts.validate_emoji_status_effects import publish_effect_documents
from scripts.validate_sticker_library import WEBP, rejected
from server.server.app import create_app
from server.server.protocol import ErrorCode, MessageType as T, ServiceError
from server.server.services.emoji_status import EmojiStatusCatalogConfig
from server.server.services.emoji_status_collectibles import (
    EmojiStatusCollectibleGrant, read_collectible_grants,
)


def publish_collectible_documents(publisher: Peer, reader: Peer, prefix: str = "inventory") -> tuple[
        tuple[EmojiStatusCollectibleGrant, ...], list[dict]]:
    models = publish_status_documents(publisher, reader, prefix + "_models", title="Owned collectible models")
    patterns = publish_effect_documents(publisher, reader, prefix + "_patterns")

    def grant(owner: str, identifier: str, model: dict, pattern: dict) -> EmojiStatusCollectibleGrant:
        return EmojiStatusCollectibleGrant(owner, prefix + "-" + identifier, "Owned " + identifier,
            "Collectible-" + identifier, model["id"], pattern["id"], 0x226699, 0x113355, 0x88BBDD, 0xFFFFFF)

    grants = (grant("u_alice", "one", models[1], patterns[1]),
              grant("u_alice", "two", models[1], patterns[0]),
              grant("u_alice", "three", patterns[2], models[0]),
              grant("u_bob", "peer", models[0], patterns[0]))
    return grants, [*models, *patterns]


def catalog(peer: Peer, payload: dict | None = None) -> dict:
    result = peer.request(T.EMOJI_STATUS_CATALOG_REQUEST, payload or {})
    assert result["type"] == "emoji_status_catalog_response", result
    return result["payload"]


def original_bytes(item: dict) -> bytes:
    kind = item["document_media"]["sticker"]["format"]
    if kind == "webp":
        return WEBP
    return (ROOT / "client/src/animation/tests/fixtures" /
            ("moving_square.tgs" if kind == "tgs" else "transparent.webm")).read_bytes()


def run_sdk(binary: Path, address: tuple[str, int], mode: str, originals: Path) -> None:
    result = subprocess.run([str(binary), str(address[1]), mode, str(originals)],
                            capture_output=True, text=True, timeout=30)
    print(result.stdout + result.stderr, end="")
    assert result.returncode == 0, (mode, result.returncode)


def verify_file_schema(root: Path) -> None:
    item = EmojiStatusCollectibleGrant("u_alice", "owned-one", "Owned model", "Owned-1", "model", "pattern",
                                      0x123456, 0x234567, 0x345678, 0xFFFFFF)
    path = root / "grants.json"
    valid = {"version": 1, "grants": [asdict(item)]}
    path.write_text(json.dumps(valid))
    assert read_collectible_grants(path) == (item,)
    cases = [None, [], {}, {**valid, "version": True}, {**valid, "grants": {}},
             {**valid, "extra": True}, {**valid, "grants": [asdict(item)] * 2},
             {**valid, "grants": [{**asdict(item), "text_color": True}]},
             {**valid, "grants": [{**asdict(item), "center_color": 0x1000000}]},
             {**valid, "grants": [{**asdict(item), "slug": "bad slug"}]},
             {**valid, "grants": [{**asdict(item), "title": "x" * 257}]},
             {**valid, "grants": [{**asdict(item), "model_id": "bad\0id"}]},
             {**valid, "grants": [asdict(item)] * 121}]
    for value in cases:
        path.write_text(json.dumps(value))
        try:
            read_collectible_grants(path)
        except ValueError:
            pass
        else:
            raise AssertionError("Malformed trusted grant file accepted")
    path.write_bytes(b" " * (1024 * 1024 + 1))
    try:
        read_collectible_grants(path)
    except ValueError:
        pass
    else:
        raise AssertionError("Unbounded grant file accepted")
    print("[ok ] trusted grant file schema/types/identity/colors/slug/size reject malformed input")


def verify(root: Path, storage_kind: str, sdk: Path | None) -> dict:
    root.mkdir()
    storage = {("state_file" if storage_kind == "json" else "db_file"): str(root / "state"),
               "attachment_dir": str(root / "blobs")}
    config = EmojiStatusCatalogConfig("u_bob", "inventory_models", "inventory_models", "inventory_patterns")
    app = create_app(**storage, emoji_status_catalog=config)
    app.state.account_features["u_alice"] = {"premium": True, "preserved": "Owner preference"}
    app.state.account_features["u_bob"] = {"premium": False, "preserved": "Peer preference"}
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        grants, media = publish_collectible_documents(bob, alice)
        assert catalog(alice)["collectibles"] == [] and catalog(alice)["collectibles_revision"] == 0
    app.state.save_runtime_state()
    before_features = deepcopy(app.state.account_features)
    before_libraries = deepcopy(app.state.sticker_libraries)
    for item in media:
        (root / item["filename"]).write_bytes(original_bytes(item))
    app = create_app(**storage, emoji_status_catalog=config, emoji_status_collectible_grants=grants)
    assert app.state.sticker_libraries == before_libraries
    for owner in ("u_alice", "u_bob"):
        features = deepcopy(app.state.account_features[owner])
        assert len(features.pop("emoji_status_collectibles")["items"]) == (3 if owner == "u_alice" else 1)
        assert features == before_features[owner]
    print(f"[ok ] {storage_kind} actual factory bootstrap persists private rights without status/history/library mutation")
    before = deepcopy(app.state.account_features)
    with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("Idempotent replay wrote")):
        app.emoji_status_collectibles.apply_grants(grants)
    assert app.state.account_features == before
    rejected(lambda: app.emoji_status_collectibles.apply_grants((replace(grants[0], owner_user_id="u_bob"),)),
             ErrorCode.INVALID_INPUT_PAYLOAD)
    partial = (replace(grants[0], collectible_id="pending-valid"),
               replace(grants[1], collectible_id="pending-invalid", owner_user_id="missing-user"))
    rejected(lambda: app.emoji_status_collectibles.apply_grants(partial), ErrorCode.CONVERSATION_PERMISSION_DENIED)
    with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned inventory save failure")):
        rejected(lambda: app.emoji_status_collectibles.apply_grants((partial[0],)), ErrorCode.UNKNOWN)
    assert app.state.account_features == before and app.state.sticker_libraries == before_libraries
    print(f"[ok ] {storage_kind} identical replay writes nothing; global owner conflict/bad batch/save failure roll back")
    malformed = []
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        own, peer = catalog(alice), catalog(bob)
        assert [item["id"] for item in own["collectibles"]] == [item.collectible_id for item in grants[:3]]
        assert [item["id"] for item in peer["collectibles"]] == [grants[3].collectible_id]
        assert own["collectibles_revision"] == peer["collectibles_revision"] == 1
        assert own["collectibles"][0]["model"] == own["collectibles"][1]["model"]
        assert own["collectibles"][0]["id"] != own["collectibles"][1]["id"]
        error(alice, T.EMOJI_STATUS_CATALOG_REQUEST, {"actor": "u_bob"}, "conversation_permission_denied")
        spoof = catalog(alice, {"owner_user_id": "u_bob", "grants": [asdict(grants[3])]})
        assert spoof == own
        for item in own["collectibles"]:
            for asset in (item["model"], item["pattern"]):
                response = alice.request(T.ATTACHMENT_FETCH_REQUEST, {"attachment_id": asset["id"]})
                assert response["type"] == "attachment_fetch_response", response
                assert base64.b64decode(response["payload"]["content_b64"]) == original_bytes(asset)
        assert app.state.account_features == before and app.state.sticker_libraries == before_libraries
        print(f"[ok ] {storage_kind} own/peer/shared-model identities and real three-format bytes; reads/spoof do not mutate")
        if sdk:
            run_sdk(sdk, address, "read", root)
            original = app.emoji_status.catalog
            malformed = ["null", "object", "revision-bool", "missing-revision", "missing-list", "zero-revision",
                         "oversized", "duplicate", "id", "title", "slug", "color-bool", "color-range",
                         "model-mask", "pattern-mask", "model-format", "cross-role", "shared-alias", "favorite"]
            for case in malformed:
                def invalid(*args, **kwargs):
                    value = deepcopy(original(*args, **kwargs))
                    items = value["collectibles"]
                    if case == "null":
                        value["collectibles"] = None
                    elif case == "object":
                        value["collectibles"] = {}
                    elif case == "revision-bool":
                        value["collectibles_revision"] = True
                    elif case == "missing-revision":
                        value.pop("collectibles_revision")
                    elif case == "missing-list":
                        value.pop("collectibles")
                    elif case == "zero-revision":
                        value["collectibles_revision"] = 0
                    elif case == "oversized":
                        value["collectibles"] = [{**deepcopy(items[0]), "id": f"oversized-{i}"} for i in range(121)]
                    elif case == "duplicate":
                        items.append(deepcopy(items[0]))
                    elif case == "id":
                        items[0]["id"] = "bad\0id"
                    elif case == "title":
                        items[0]["title"] = "x" * 257
                    elif case == "slug":
                        items[0]["slug"] = "bad slug"
                    elif case == "color-bool":
                        items[0]["center_color"] = True
                    elif case == "color-range":
                        items[0]["text_color"] = 0x1000000
                    elif case == "model-mask":
                        items[0]["model"]["document_media"]["sticker"]["set_kind"] = "masks"
                    elif case == "pattern-mask":
                        items[0]["pattern"]["document_media"]["sticker"]["set_kind"] = "masks"
                    elif case == "model-format":
                        items[0]["model"]["mime_type"] = "image/png"
                    elif case == "cross-role":
                        items[0]["model"]["filename"] = "wrong.tgs"
                    elif case == "shared-alias":
                        items[1]["model"]["filename"] = "wrong-shared.tgs"
                    elif case == "favorite":
                        items[0]["model"]["favorite"] = "yes"
                    return value
                app.emoji_status.catalog = invalid
                print("[case] " + case)
                run_sdk(sdk, address, "invalid", root)

            def legacy(*args, **kwargs):
                value = original(*args, **kwargs)
                value.pop("collectibles")
                value.pop("collectibles_revision")
                return value

            app.emoji_status.catalog = legacy
            run_sdk(sdk, address, "legacy", root)

            def unsupported(*args, **kwargs):
                raise ServiceError(ErrorCode.UNSUPPORTED_MESSAGE_TYPE)

            app.emoji_status.catalog = unsupported
            run_sdk(sdk, address, "old", root)
            app.emoji_status.catalog = original
            print(f"[ok ] {storage_kind} actual portable SDK rejects19 malformed inventories; legacy/unsupported remain honest")
        set_ids = {item["document_media"]["sticker"]["set_id"] for item in media}
        for identifier in set_ids:
            response = bob.request(T.STICKER_SET_WITHDRAW_REQUEST, {
                "actor": "u_bob", "set_id": identifier, "revision": 1,
            })
            assert response["type"] == "sticker_set_withdraw_response", response
        assert catalog(alice)["collectibles"] == own["collectibles"]
        own_ids = {value for item in grants[:3] for value in (item.model_id, item.pattern_id)}
        peer_ids = {grants[3].model_id, grants[3].pattern_id}
        for identifier in own_ids:
            assert alice.request(T.ATTACHMENT_FETCH_REQUEST, {"attachment_id": identifier})["type"] == "attachment_fetch_response"
        for identifier in own_ids - peer_ids:
            error(bob, T.ATTACHMENT_FETCH_REQUEST, {"attachment_id": identifier}, "unknown_attachment")
        exported = alice.request(T.ACCOUNT_EXPORT_REQUEST, {})
        assert exported["type"] == "account_export_response", exported
        assert exported["payload"]["profile"]["emoji_status_collectibles"] == before["u_alice"]["emoji_status_collectibles"]
        assert own_ids <= {item["id"] for item in exported["payload"]["sticker_library"]["assets"]}
        print(f"[ok ] {storage_kind} public withdrawal preserves owned media/private ACL and own metadata/asset export")
    restored = create_app(**storage, emoji_status_catalog=config, emoji_status_collectible_grants=grants)
    with local_server(restored) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        assert catalog(alice)["collectibles"] == own["collectibles"]
        assert catalog(bob)["collectibles"] == peer["collectibles"]
        if sdk:
            run_sdk(sdk, address, "read", root)
        print(f"[ok ] {storage_kind} real service reconstruction/idempotent bootstrap retains withdrawn owned media")
        with patch.object(restored.state, "save_runtime_state", side_effect=OSError("Owned delete failure")):
            error(alice, T.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw", "two_fa_code": ""}, "unknown")
        assert len(catalog(alice)["collectibles"]) == 3
        deleted = alice.request(T.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw", "two_fa_code": ""})
        assert deleted["type"] == "account_delete_response", deleted
        assert "u_alice" not in restored.state.account_features
        assert not ((own_ids - peer_ids) & restored.state.sticker_catalog.assets.keys())
        assert catalog(bob)["collectibles"] == peer["collectibles"]
        print(f"[ok ] {storage_kind} failed account deletion rolls back; retry removes own rights/unique blobs and retains peer")
    return {"owned": 3, "peer": 1, "shared_model_identities": 2, "revision": 1,
            "sdk_malformed_cases": malformed, "withdraw_reload_export_delete": True}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    if args.sdk:
        args.sdk = args.sdk.resolve()
        assert args.sdk.is_file()
    with tempfile.TemporaryDirectory(prefix="owned-collectible-inventory-") as directory:
        root = Path(directory)
        verify_file_schema(root)
        cases = {kind: verify(root / kind, kind, args.sdk) for kind in ("json", "sqlite")}
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
        (args.evidence_dir / "proof.json").write_text(json.dumps({"passed": True, "cases": cases}, indent=2) + "\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

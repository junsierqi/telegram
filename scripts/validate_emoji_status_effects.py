"""Verify trusted status effect roles, real bytes and portable SDK boundaries."""
from __future__ import annotations

import argparse
import base64
from copy import deepcopy
import json
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_emoji_status import publish_status_documents
from scripts.validate_sticker_library import DOCUMENT, WEBP, upload_sticker
from server.server.app import create_app
from server.server.protocol import ErrorCode, MessageType as T, ServiceError
from server.server.services.emoji_status import EmojiStatusCatalogConfig

FORMATS = (
    ("moving_square.tgs", "application/x-tgsticker", "tgs"),
    ("smile.webp", "image/webp", "webp"),
    ("transparent.webm", "video/webm", "webm"),
)


def effect_bytes(index: int) -> bytes:
    filename, _, kind = FORMATS[index % len(FORMATS)]
    return WEBP if kind == "webp" else (ROOT / "client/src/animation/tests/fixtures" / filename).read_bytes()


def publish_effect_documents(publisher: Peer, reader: Peer, short_name: str = "status_effects",
                             *, count: int = 3) -> list[dict]:
    assert 1 <= count <= 120
    sources = []
    for index in range(count):
        filename, mime, kind = FORMATS[index % len(FORMATS)]
        document = deepcopy(DOCUMENT)
        document["sticker"].update(set_kind="regular", format=kind, text_color=False)
        uploaded = upload_sticker(publisher, filename=f"effect-{index}-{filename}", mime_type=mime,
                                  contents=effect_bytes(index), document=document)
        sources.append(uploaded["attachment_id"])
    published = publisher.request(T.STICKER_SET_PUBLISH_REQUEST, {
        "actor": publisher.actor, "title": "Real status effect fixtures", "short_name": short_name,
        "attachment_ids": sources,
    })
    assert published["type"] == "sticker_set_publish_response", published
    result = reader.request(T.STICKER_CATALOG_REQUEST, {
        "actor": reader.actor, "set_kind": "regular", "set_id": published["payload"]["set_id"],
    })
    assert result["type"] == "sticker_catalog_response", result
    items = result["payload"]["groups"][0]["items"]
    assert len(items) == count
    return items


def catalog(peer: Peer, payload: dict | None = None) -> dict:
    reply = peer.request(T.EMOJI_STATUS_CATALOG_REQUEST, payload or {})
    assert reply["type"] == "emoji_status_catalog_response", reply
    return reply["payload"]


def run_sdk(binary: Path, address: tuple[str, int], mode: str, originals: Path) -> None:
    result = subprocess.run([str(binary), str(address[1]), mode, str(originals)],
                            text=True, capture_output=True, timeout=30)
    print(result.stdout + result.stderr, end="")
    assert result.returncode == 0, (mode, result.returncode)


def verify(root: Path, storage_kind: str, sdk: Path | None) -> dict:
    root.mkdir()
    storage = {"attachment_dir": str(root / "blobs")}
    storage["db_file" if storage_kind == "sqlite" else "state_file"] = str(
        root / ("state.sqlite" if storage_kind == "sqlite" else "state.json"))
    config = EmojiStatusCatalogConfig("u_bob", "effect_symbols", "effect_symbols", "status_effects")
    app = create_app(**storage, emoji_status_catalog=config)
    app.state.account_features["u_alice"] = {"premium": True, "preserved": "Effect fixture"}
    malformed_cases = []
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        assert not catalog(alice)["generic_effects"]
        symbols = publish_status_documents(bob, alice, "effect_symbols")
        effects = publish_effect_documents(bob, alice)
        selected = catalog(alice)
        assert selected["generic_effects"] == effects
        assert selected["default"] == selected["colored"] == symbols
        assert not selected["recent"] and selected["current_item"] is None
        assert not ({item["id"] for item in effects} & {item["id"] for item in symbols})
        print(f"[ok ] {storage_kind} trusted atomic generic role is separate from custom status choices")
        before_libraries = deepcopy(app.state.sticker_libraries)
        before_features = deepcopy(app.state.account_features)
        for index, item in enumerate(effects):
            fetched = alice.request(T.ATTACHMENT_FETCH_REQUEST, {"attachment_id": item["attachment_id"]})
            assert fetched["type"] == "attachment_fetch_response", fetched
            assert base64.b64decode(fetched["payload"]["content_b64"]) == effect_bytes(index)
            (root / item["filename"]).write_bytes(effect_bytes(index))
        assert app.state.sticker_libraries == before_libraries
        assert app.state.account_features == before_features
        print(f"[ok ] {storage_kind} three regular effect formats retain original authorized bytes")
        assert catalog(alice) == selected
        spoofed = alice.request(T.EMOJI_STATUS_CATALOG_REQUEST, {
            "actor": alice.actor, "owner_user_id": alice.actor, "generic_set_short_name": "effect_symbols",
        })
        if spoofed["type"] == "emoji_status_catalog_response":
            assert spoofed["payload"] == selected
        else:
            assert spoofed["type"] == "error" and spoofed["payload"]["code"] == "invalid_input_payload"
        error(alice, T.EMOJI_STATUS_CATALOG_REQUEST, {"actor": bob.actor}, "conversation_permission_denied")
        assert app.state.sticker_libraries == before_libraries
        assert app.state.account_features == before_features
        print(f"[ok ] {storage_kind} read-only snapshot and spoofed roles/actor preserve status/library data")
        for item in effects:
            error(alice, T.EMOJI_STATUS_DOCUMENT_SET_REQUEST,
                  {"document_id": item["id"], "revision": 0}, "invalid_input_payload")
        assert app.state.account_features == before_features
        print(f"[ok ] {storage_kind} generic regular documents cannot be written as statuses")
        if sdk:
            run_sdk(sdk, address, "read", root)
            original = app.emoji_status.catalog
            malformed_cases = ["null", "object", "custom", "duplicate", "cross-role", "private", "mixed-pack",
                               "oversized", "metadata", "favorite"]
            for case in malformed_cases:
                def malformed(*args, case: str = case, **kwargs) -> dict:
                    value = deepcopy(original(*args, **kwargs))
                    items = value["generic_effects"]
                    if case == "null":
                        value["generic_effects"] = None
                    elif case == "object":
                        value["generic_effects"] = {}
                    elif case == "custom":
                        items[0] = value["default"][0]
                    elif case == "duplicate":
                        items.append(deepcopy(items[0]))
                    elif case == "cross-role":
                        items[0]["id"] = value["default"][0]["id"]
                    elif case == "private":
                        items[0]["document_media"]["sticker"]["set_id"] = ""
                    elif case == "mixed-pack":
                        items[0]["document_media"]["sticker"]["set_id"] = "different-pack"
                    elif case == "oversized":
                        value["generic_effects"] = [deepcopy(items[0]) for _ in range(121)]
                        for index, item in enumerate(value["generic_effects"]):
                            item["id"] = f"oversized-{index}"
                    elif case == "metadata":
                        items[0]["size_bytes"] = True
                    elif case == "favorite":
                        items[0]["favorite"] = "true"
                    return value
                app.emoji_status.catalog = malformed
                run_sdk(sdk, address, "invalid", root)

            def legacy(*args, **kwargs) -> dict:
                value = original(*args, **kwargs)
                value.pop("generic_effects")
                return value

            app.emoji_status.catalog = legacy
            run_sdk(sdk, address, "legacy", root)

            def unsupported(*args, **kwargs) -> dict:
                raise ServiceError(ErrorCode.UNSUPPORTED_MESSAGE_TYPE)

            app.emoji_status.catalog = unsupported
            run_sdk(sdk, address, "old", root)
            app.emoji_status.catalog = original
            print(f"[ok ] {storage_kind} actual portable SDK rejects ten malformed effects and accepts old missing field")
    restored = create_app(**storage, emoji_status_catalog=config)
    with local_server(restored) as address, Peer(address) as alice:
        alice.login("alice")
        assert catalog(alice) == selected
        if sdk:
            run_sdk(sdk, address, "read", root)
    print(f"[ok ] {storage_kind} generic metadata and bytes survive actual service reconstruction")
    for wrong in (EmojiStatusCatalogConfig("u_alice", "effect_symbols", "effect_symbols", "status_effects"),
                  EmojiStatusCatalogConfig("u_bob", "effect_symbols", "effect_symbols", "effect_symbols"),
                  EmojiStatusCatalogConfig("u_bob", "effect_symbols", "effect_symbols", "missing_effects"),
                  EmojiStatusCatalogConfig()):
        alternate = create_app(**storage, emoji_status_catalog=wrong)
        with local_server(alternate) as address, Peer(address) as alice:
            alice.login("alice")
            assert not catalog(alice)["generic_effects"]
    print(f"[ok ] {storage_kind} wrong owner/kind/missing/unconfigured generic roles give no invented effects")
    return {"real_generic_documents": len(effects), "real_status_documents": len(symbols),
            "sdk_malformed_cases": malformed_cases, "reload": True, "read_only": True}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    if args.sdk:
        args.sdk = args.sdk.resolve()
        assert args.sdk.is_file(), args.sdk
    for invalid in (True, None, [], "bad name", "x" * 65):
        try:
            EmojiStatusCatalogConfig("u_bob", generic_set_short_name=invalid)
        except ValueError:
            pass
        else:
            raise AssertionError("Invalid generic role configuration accepted")
    try:
        EmojiStatusCatalogConfig(generic_set_short_name="status_effects")
    except ValueError:
        pass
    else:
        raise AssertionError("Unowned generic role accepted")
    print("[ok ] trusted generic configuration rejects unbounded/invalid/unowned roles")
    with tempfile.TemporaryDirectory(prefix="owned-status-effects-") as directory:
        root = Path(directory)
        proof = {kind: verify(root / kind, kind, args.sdk) for kind in ("json", "sqlite")}
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
        (args.evidence_dir / "proof.json").write_text(json.dumps({"passed": True, "cases": proof}, indent=2) + "\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

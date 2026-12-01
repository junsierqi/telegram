"""Check sticker storage migration, rollback and account cleanup independently of UI."""
from __future__ import annotations

import hashlib
from contextlib import closing
from pathlib import Path
import sqlite3
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from server.server.app import ServerApplication
from server.server.media_library import GifLibraryRecord
from server.server.protocol import ErrorCode, ServiceError
from server.server.services.attachment_store import AttachmentBlobStore
from server.server.sticker_library import StickerAssetRecord, StickerLibraryRecord, StickerSetRecord


def verify(attachment_dir: str, **storage: str) -> None:
    app = ServerApplication(attachment_dir=attachment_dir, **storage)
    blobs = AttachmentBlobStore(attachment_dir)
    contents = b"owned fixture for storage integrity, not a playable sticker"
    document = {
        "kind": "sticker", "width": 512, "height": 512, "duration_ms": 0,
        "sticker": {"format": "webp", "set_kind": "regular", "set_id": "pack-fixture",
                    "alt": "test", "premium": False, "text_color": False},
    }
    public_key = blobs.put("sticker_asset_public", contents)
    private_key = blobs.put("sticker_asset_private", contents)
    for identifier, key in (("sticker_asset_public", public_key), ("sticker_asset_private", private_key)):
        app.state.sticker_catalog.assets[identifier] = StickerAssetRecord(
            identifier, "fixture.webp", "image/webp", len(contents), document,
            hashlib.sha256(contents).hexdigest(), storage_key=key,
        )
    app.state.sticker_catalog.sets["pack-fixture"] = StickerSetRecord(
        "pack-fixture", "Storage fixture", "storage_fixture", "u_alice", ["sticker_asset_public"],
    )
    app.state.sticker_catalog.revision = 4
    app.state.sticker_libraries["u_alice"] = StickerLibraryRecord(3, ["sticker_asset_private"], [], ["pack-fixture"])
    app.state.sticker_libraries["u_bob"] = StickerLibraryRecord(2, ["sticker_asset_public"], [], [])
    app.state.gif_libraries["u_bob"] = GifLibraryRecord(7)
    app.state.save_runtime_state()
    restored = ServerApplication(attachment_dir=attachment_dir, **storage)
    assert restored.state.sticker_catalog == app.state.sticker_catalog
    assert restored.state.sticker_libraries == app.state.sticker_libraries
    assert restored.state.gif_libraries["u_bob"].revision == 7
    with patch.object(restored.state, "save_runtime_state", side_effect=OSError("fixture state failure")):
        try:
            restored.account_lifecycle_service.delete("u_alice", password="alice_pw")
        except ServiceError as error:
            assert error.code == ErrorCode.UNKNOWN
        else:
            raise AssertionError("account deletion ignored a failed state write")
    assert restored.state.sticker_catalog.sets["pack-fixture"].owner_user_id == "u_alice"
    assert "u_alice" in restored.state.sticker_libraries
    assert blobs.get(private_key) == contents
    restored.account_lifecycle_service.delete("u_alice", password="alice_pw")
    assert "u_alice" not in restored.state.sticker_libraries
    assert restored.state.sticker_catalog.sets["pack-fixture"].owner_user_id == "u_deleted"
    assert "sticker_asset_private" not in restored.state.sticker_catalog.assets
    assert not (Path(attachment_dir) / private_key).exists()
    assert blobs.get(public_key) == contents
    final = ServerApplication(attachment_dir=attachment_dir, **storage)
    assert final.state.sticker_catalog == restored.state.sticker_catalog
    assert final.state.sticker_libraries == restored.state.sticker_libraries
    assert final.state.gif_libraries["u_bob"].revision == 7


def check_legacy_sqlite() -> None:
    with tempfile.TemporaryDirectory(prefix="sticker-migration-") as temporary:
        database = str(Path(temporary) / "state.sqlite")
        app = ServerApplication(db_file=database)
        app.state.gif_libraries["u_alice"] = GifLibraryRecord(9)
        app.state.save_runtime_state()
        with closing(sqlite3.connect(database)) as connection:
            with connection:
                connection.execute("DROP TABLE sticker_catalog")
                connection.execute("DROP TABLE sticker_libraries")
        migrated = ServerApplication(db_file=database)
        assert migrated.state.sticker_catalog.revision == 1
        assert not migrated.state.sticker_catalog.assets and not migrated.state.sticker_libraries
        assert migrated.state.gif_libraries["u_alice"].revision == 9


if __name__ == "__main__":
    check_legacy_sqlite()
    for mode in ("sqlite", "json"):
        with tempfile.TemporaryDirectory(prefix=f"sticker-storage-{mode}-") as temporary:
            root = Path(temporary)
            storage = {"db_file": str(root / "state.sqlite")} if mode == "sqlite" else {"state_file": str(root / "state.json")}
            verify(attachment_dir=str(root / "blobs"), **storage)
            print(f"[ok ] {mode} sticker storage, rollback, deletion and GIF preservation")

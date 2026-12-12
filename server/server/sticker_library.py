from __future__ import annotations

from collections.abc import Iterable
from dataclasses import dataclass, field


@dataclass(slots=True)
class StickerAssetRecord:
    sticker_id: str
    filename: str
    mime_type: str
    size_bytes: int
    document_media: dict[str, object]
    sha256: str
    content_b64: str = ""
    storage_key: str = ""


@dataclass(slots=True)
class StickerSetRecord:
    set_id: str
    title: str
    short_name: str
    owner_user_id: str
    sticker_ids: list[str]
    revision: int = 1


@dataclass(slots=True)
class StickerCatalogRecord:
    revision: int = 1
    sets: dict[str, StickerSetRecord] = field(default_factory=dict)
    assets: dict[str, StickerAssetRecord] = field(default_factory=dict)


@dataclass(slots=True)
class StickerLibraryRecord:
    revision: int = 1
    favorite_ids: list[str] = field(default_factory=list)
    recent_ids: list[str] = field(default_factory=list)
    installed_set_ids: list[str] = field(default_factory=list)


def quick_reply_sticker_ids(features: dict) -> set[str]:
    return {
        message["sticker"]["id"]
        for reply in features.get("quick_replies", {}).values()
        for message in reply["messages"] if message.get("sticker")
    }


def prune_sticker_assets(
    catalog: StickerCatalogRecord, libraries: dict[str, StickerLibraryRecord],
    template_features: Iterable[dict] = (),
) -> list[str]:
    """Detach unreferenced assets; callers discard returned blob keys after commit."""
    referenced = {identifier for pack in catalog.sets.values() for identifier in pack.sticker_ids}
    for library in libraries.values():
        referenced.update(library.favorite_ids)
        referenced.update(library.recent_ids)
    for features in template_features:
        referenced.update(quick_reply_sticker_ids(features))
    discarded = []
    for identifier in list(catalog.assets):
        if identifier not in referenced:
            asset = catalog.assets.pop(identifier)
            if asset.storage_key:
                discarded.append(asset.storage_key)
    return discarded

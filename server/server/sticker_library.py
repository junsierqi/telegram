from __future__ import annotations

from collections.abc import Iterable
from dataclasses import dataclass, field


MAX_STATUS_RECENT = 40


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


def status_recent_sticker_ids(features: dict) -> list[str]:
    recent = features.get("emoji_status_recent", [])
    if not isinstance(recent, list):
        return []
    return list(dict.fromkeys(
        identifier for identifier in recent if isinstance(identifier, str) and identifier
    ))[:MAX_STATUS_RECENT]


def status_sticker_ids(features: dict) -> set[str]:
    referenced = set(status_recent_sticker_ids(features))
    referenced.update(entry["document_id"] for entry in status_recent_entries(features)
                      if "document_id" in entry)
    status = features.get("emoji_status_v2", {})
    identifier = status.get("document_id") if isinstance(status, dict) else None
    if isinstance(identifier, str) and identifier:
        referenced.add(identifier)
    return referenced


def status_recent_entries(features: dict) -> list[dict[str, str]]:
    recent = features.get("emoji_status_recent_typed")
    if recent is None:
        return [{"document_id": identifier} for identifier in status_recent_sticker_ids(features)]
    if not isinstance(recent, list):
        return []
    result = []
    seen = set()
    for entry in recent:
        if not isinstance(entry, dict) or len(entry) != 1:
            continue
        kind, identifier = next(iter(entry.items()))
        key = (kind, identifier) if isinstance(identifier, str) else None
        if (kind in ("document_id", "collectible_id") and isinstance(identifier, str)
                and identifier and key not in seen):
            seen.add(key)
            result.append({kind: identifier})
    return result[:MAX_STATUS_RECENT]


def active_status_document_id(features: dict, now_ms: int) -> str:
    status = features.get("emoji_status_v2", {})
    if not isinstance(status, dict):
        return ""
    identifier = status.get("document_id", "")
    expiry = status.get("expires_at_ms", 0)
    return identifier if (isinstance(identifier, str) and type(expiry) is int
                          and (expiry == 0 or expiry > now_ms)) else ""


def collectible_sticker_ids(features: dict) -> set[str]:
    inventory = features.get("emoji_status_collectibles", {})
    items = inventory.get("items", []) if isinstance(inventory, dict) else []
    if not isinstance(items, list):
        return set()
    return {identifier for item in items if isinstance(item, dict)
            for identifier in (item.get("model_id"), item.get("pattern_id"))
            if isinstance(identifier, str) and identifier}


def account_sticker_ids(features: dict) -> set[str]:
    return quick_reply_sticker_ids(features) | status_sticker_ids(features) | collectible_sticker_ids(features)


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
        referenced.update(account_sticker_ids(features))
    discarded = []
    for identifier in list(catalog.assets):
        if identifier not in referenced:
            asset = catalog.assets.pop(identifier)
            if asset.storage_key:
                discarded.append(asset.storage_key)
    return discarded

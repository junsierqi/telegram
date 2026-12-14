from __future__ import annotations

from copy import deepcopy
from dataclasses import asdict, dataclass
import json
from pathlib import Path
import re

from ..protocol import ErrorCode, ServiceError
from ..state import InMemoryState
from ..sticker_library import StickerLibraryRecord
from .sticker_library import StickerLibraryService


MAX_COLLECTIBLES = 120
MAX_GRANTS_FILE_BYTES = 1024 * 1024
MAX_INVENTORY_REVISION = (1 << 53) - 1
_FEATURE = "emoji_status_collectibles"
_COLORS = ("center_color", "edge_color", "pattern_color", "text_color")


@dataclass(frozen=True, slots=True)
class EmojiStatusCollectibleGrant:
    owner_user_id: str
    collectible_id: str
    title: str
    slug: str
    model_id: str
    pattern_id: str
    center_color: int
    edge_color: int
    pattern_color: int
    text_color: int

    def __post_init__(self) -> None:
        for name, limit in (("owner_user_id", 256), ("collectible_id", 512), ("title", 256),
                            ("model_id", 512), ("pattern_id", 512)):
            value = getattr(self, name)
            if not value or not StickerLibraryService._valid_text(value, limit):
                raise ValueError("Collectible identifiers and title must be bounded nonempty text.")
        if not isinstance(self.slug, str) or not re.fullmatch(r"[A-Za-z0-9_-]{1,128}", self.slug):
            raise ValueError("Invalid collectible slug.")
        if any(type(getattr(self, name)) is not int or not 0 <= getattr(self, name) <= 0xFFFFFF
               for name in _COLORS):
            raise ValueError("Collectible colors must be 24-bit integers.")

    def record(self) -> dict[str, object]:
        result = asdict(self)
        del result["owner_user_id"]
        return result


def read_collectible_grants(path: Path) -> tuple[EmojiStatusCollectibleGrant, ...]:
    with path.open("rb") as stream:
        data = stream.read(MAX_GRANTS_FILE_BYTES + 1)
    if len(data) > MAX_GRANTS_FILE_BYTES:
        raise ValueError("Collectible grants file exceeds 1MiB.")
    try:
        payload = json.loads(data)
        if (not isinstance(payload, dict) or set(payload) != {"version", "grants"}
                or type(payload["version"]) is not int or payload["version"] != 1
                or not isinstance(payload["grants"], list) or len(payload["grants"]) > MAX_COLLECTIBLES):
            raise ValueError("Invalid collectible grants file schema.")
        if any(not isinstance(item, dict) for item in payload["grants"]):
            raise ValueError("Invalid collectible grant record.")
        grants = tuple(EmojiStatusCollectibleGrant(**item) for item in payload["grants"])
        if len({item.collectible_id for item in grants}) != len(grants):
            raise ValueError("Duplicate collectible grant identity.")
        return grants
    except (TypeError, UnicodeError, json.JSONDecodeError) as error:
        raise ValueError("Invalid collectible grants file.") from error


class EmojiStatusCollectibleService:
    def __init__(self, state: InMemoryState, stickers: StickerLibraryService, *,
                 grants: tuple[EmojiStatusCollectibleGrant, ...] = ()) -> None:
        self._state = state
        self._stickers = stickers
        self.apply_grants(grants)

    @staticmethod
    def _stored(owner: str, features: dict) -> tuple[list[EmojiStatusCollectibleGrant], int]:
        value = features.get(_FEATURE)
        if value is None:
            return [], 0
        try:
            if (not isinstance(value, dict) or set(value) != {"revision", "items"}
                    or type(value["revision"]) is not int or not 0 <= value["revision"] <= MAX_INVENTORY_REVISION
                    or not isinstance(value["items"], list) or len(value["items"]) > MAX_COLLECTIBLES):
                raise ValueError("Invalid stored inventory.")
            result = [EmojiStatusCollectibleGrant(owner_user_id=owner, **item) for item in value["items"]]
            if (len({item.collectible_id for item in result}) != len(result)
                    or (result and value["revision"] == 0)):
                raise ValueError("Invalid stored inventory identity or revision.")
            return result, value["revision"]
        except (TypeError, ValueError):
            raise ServiceError(ErrorCode.UNKNOWN, "The collectible inventory could not be loaded.") from None

    def _media(self, grant: EmojiStatusCollectibleGrant, *, verify_bytes: bool = False) -> tuple[dict, dict]:
        result = []
        library = self._state.sticker_libraries.get(grant.owner_user_id, StickerLibraryRecord())
        for identifier in (grant.model_id, grant.pattern_id):
            asset = self._stickers._asset(identifier, library, grant.owner_user_id)
            item = self._stickers._item(asset, library)
            media = item.get("document_media")
            sticker = media.get("sticker") if isinstance(media, dict) else None
            formats = {"webp": "image/webp", "tgs": "application/x-tgsticker", "webm": "video/webm"}
            if (not isinstance(sticker, dict) or sticker.get("set_kind") not in ("regular", "custom_emoji")
                    or not isinstance(sticker.get("format"), str)
                    or formats.get(sticker["format"]) != item.get("mime_type")):
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose supported collectible media.")
            if verify_bytes:
                self._stickers._fetch_asset(asset)
            result.append(item)
        return result[0], result[1]

    def apply_grants(self, grants: tuple[EmojiStatusCollectibleGrant, ...]) -> None:
        """Trusted bootstrap boundary; actor RPCs must never supply these grants."""
        if (not isinstance(grants, tuple) or len(grants) > MAX_COLLECTIBLES
                or any(not isinstance(item, EmojiStatusCollectibleGrant) for item in grants)):
            raise ValueError("Expected a bounded tuple of typed collectible grants.")
        if not grants:
            return
        if len({item.collectible_id for item in grants}) != len(grants):
            raise ValueError("Duplicate collectible grant identity.")
        with self._state.sticker_libraries_lock, self._state.account_settings_lock:
            existing: dict[str, EmojiStatusCollectibleGrant] = {}
            owned: dict[str, tuple[list[EmojiStatusCollectibleGrant], int]] = {}
            for owner, features in self._state.account_features.items():
                records, revision = self._stored(owner, features)
                owned[owner] = records, revision
                for item in records:
                    if item.collectible_id in existing:
                        raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Conflicting collectible ownership.")
                    existing[item.collectible_id] = item
            changed: dict[str, dict] = {}
            for grant in grants:
                if grant.owner_user_id not in self._state.users or grant.owner_user_id == "u_deleted":
                    raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "Collectible owner does not exist.")
                previous = existing.get(grant.collectible_id)
                if previous is not None and previous != grant:
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Conflicting collectible identity or owner.")
                self._media(grant, verify_bytes=True)
                if previous is not None:
                    continue
                records, revision = owned.get(grant.owner_user_id, ([], 0))
                if len(records) >= MAX_COLLECTIBLES or revision >= MAX_INVENTORY_REVISION:
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Collectible inventory limit reached.")
                records = [*records, grant]
                owned[grant.owner_user_id] = records, revision
                if grant.owner_user_id not in changed:
                    changed[grant.owner_user_id] = deepcopy(self._state.account_features.get(grant.owner_user_id, {}))
                features = changed[grant.owner_user_id]
                features[_FEATURE] = {"revision": revision + 1, "items": [item.record() for item in records]}
                existing[grant.collectible_id] = grant
            if not changed:
                return
            before = {owner: self._state.account_features.get(owner) for owner in changed}
            with self._state.persistence_guard():
                self._state.account_features.update(changed)
                try:
                    self._state.save_runtime_state()
                except Exception:
                    for owner, features in before.items():
                        if features is None:
                            self._state.account_features.pop(owner, None)
                        else:
                            self._state.account_features[owner] = features
                    raise ServiceError(ErrorCode.UNKNOWN, "The collectible inventory could not be saved.") from None

    def snapshot(self, actor: str) -> tuple[list[dict[str, object]], int]:
        with self._state.sticker_libraries_lock, self._state.account_settings_lock:
            if actor not in self._state.users:
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
            records, revision = self._stored(actor, self._state.account_features.get(actor, {}))
            result = []
            for item in records:
                model, pattern = self._media(item)
                result.append({"id": item.collectible_id, "title": item.title, "slug": item.slug,
                               "model": model, "pattern": pattern,
                               **{name: getattr(item, name) for name in _COLORS}})
            return result, revision

    def resolve(self, actor: str, identifier: str, *, verify_bytes: bool = False) -> dict:
        """Resolve owned status under the account lock, without reversing lock order."""
        with self._state.account_settings_lock:
            records, _ = self._stored(actor, self._state.account_features.get(actor, {}))
            grant = next((item for item in records if item.collectible_id == identifier), None)
            if grant is None or actor not in self._state.users:
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED,
                                   "Choose a collectible you own.")
            model, pattern = self._media(grant, verify_bytes=verify_bytes)
            model["favorite"] = False
            pattern["favorite"] = False
            return {"id": grant.collectible_id, "title": grant.title, "slug": grant.slug,
                    "model": model, "pattern": pattern,
                    **{name: getattr(grant, name) for name in _COLORS}}

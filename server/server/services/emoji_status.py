from __future__ import annotations

from contextlib import nullcontext
from copy import deepcopy
from dataclasses import dataclass
import unicodedata
import re

from ..protocol import ErrorCode, ServiceError
from ..state import InMemoryState
from ..sticker_library import (
    MAX_STATUS_RECENT, active_status_document_id, prune_sticker_assets,
    status_recent_entries, status_recent_sticker_ids, status_sticker_ids,
)
from .sticker_library import StickerLibraryService
from .emoji_status_collectibles import EmojiStatusCollectibleService


@dataclass(frozen=True, slots=True)
class EmojiStatusCatalogConfig:
    owner_user_id: str = ""
    default_set_short_name: str = ""
    colored_set_short_name: str = ""
    generic_set_short_name: str = ""

    def __post_init__(self) -> None:
        if not StickerLibraryService._valid_text(self.owner_user_id, 256):
            raise ValueError("Status catalogue owner must be a bounded service user ID.")
        for name in ("default_set_short_name", "colored_set_short_name", "generic_set_short_name"):
            value = getattr(self, name)
            if not isinstance(value, str) or (value and not StickerLibraryService.valid_short_name(value)):
                raise ValueError("Status catalogue roles must use valid sticker set short names.")
            if value and not self.owner_user_id:
                raise ValueError("Status catalogue roles require a trusted owner user ID.")
            object.__setattr__(self, name, value.casefold())


class EmojiStatusService:
    def __init__(self, state: InMemoryState, stickers: StickerLibraryService | None = None, *,
                 catalog: EmojiStatusCatalogConfig | None = None,
                 collectibles: EmojiStatusCollectibleService | None = None) -> None:
        self._state = state
        self._stickers = stickers
        if catalog is not None and not isinstance(catalog, EmojiStatusCatalogConfig):
            raise ValueError("Invalid status catalogue configuration.")
        self._catalog_config = catalog if catalog is not None else EmojiStatusCatalogConfig()
        self._collectibles = collectibles

    def catalog(self, viewer: str, now_ms: int) -> dict:
        if self._stickers is None:
            raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT, "Custom emoji status is unavailable.")
        config = self._catalog_config
        with self._state.sticker_libraries_lock, self._state.account_settings_lock:
            result = self._stickers.status_catalog(viewer, config.owner_user_id,
                config.default_set_short_name, config.colored_set_short_name, now_ms,
                generic_short_name=config.generic_set_short_name)
            result["status"] = self.get(viewer, now_ms)
            owned, revision = self._collectibles.snapshot(viewer) if self._collectibles else ([], 0)
            result["collectibles"] = owned
            result["collectibles_revision"] = revision
            recent = []
            for entry in status_recent_entries(self._state.account_features.get(viewer, {})):
                if "collectible_id" in entry:
                    if self._collectibles is not None:
                        recent.append({"collectible": self._collectibles.resolve(viewer, entry["collectible_id"])})
                else:
                    recent.append({"document": self._stickers.resolve_status_document(viewer, entry["document_id"])})
            result["recent_statuses"] = recent
            return result

    def get(self, viewer: str, now_ms: int) -> dict:
        with self._state.account_settings_lock:
            features = self._state.account_features.get(viewer, {})
            status = self._stored(features)
            expiry = status.get("expires_at_ms", 0)
            active = expiry == 0 or expiry > now_ms
            result = {"text": status.get("text", "") if active else "", "expires_at_ms": expiry if active else 0,
                      "revision": status.get("revision", 0), "premium": bool(features.get("premium", False))}
            identifier = active_status_document_id(features, now_ms)
            collectible_id = status.get("collectible_id", "") if active else ""
            if collectible_id:
                if self._collectibles is None:
                    raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT, "Collectible status is unavailable.")
                collectible = self._collectibles.resolve(viewer, collectible_id)
                if collectible["model"]["id"] != identifier:
                    raise ServiceError(ErrorCode.UNKNOWN, "The collectible status could not be loaded.")
                result["collectible"] = collectible
                result["document"] = collectible["model"]
            elif identifier:
                if self._stickers is None:
                    raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT, "Custom emoji status is unavailable.")
                result["document"] = self._stickers.resolve_status_document(viewer, identifier)
            return result

    def published(self, actor: str, now_ms: int) -> dict:
        status = self.get(actor, now_ms)
        if not status["premium"]:
            return {"text": "", "expires_at_ms": 0}
        result = {"text": status["text"], "expires_at_ms": status["expires_at_ms"]}
        if "document" in status:
            result["document"] = status["document"]
        if "collectible" in status:
            result["collectible"] = status["collectible"]
        return result

    @staticmethod
    def _emoji(text: str) -> bool:
        if not text or len(text.encode("utf-16-le", errors="surrogatepass")) > 32:
            return False
        if re.fullmatch(r"[0-9#*]\ufe0f?\u20e3", text):
            return True
        has_symbol = False
        for char in text:
            cp = ord(char)
            if ((0x1F000 <= cp <= 0x1FAFF or 0x2300 <= cp <= 0x27FF or cp in (0xA9, 0xAE, 0x2122, 0x3030, 0x303D))
                    and unicodedata.category(char).startswith("S")):
                has_symbol = True
            elif cp not in (0x200D, 0xFE0E, 0xFE0F, 0x20E3) and not 0x1F3FB <= cp <= 0x1F3FF:
                return False
        return has_symbol

    def _stored(self, features: dict) -> dict:
        if "emoji_status_v2" in features:
            return features["emoji_status_v2"]
        legacy = features.get("emoji_status")
        return {"text": legacy} if isinstance(legacy, str) and self._emoji(legacy) else {}

    def prepare_update(
        self, previous: dict | None, text: str, duration_seconds: int, revision: int, now_ms: int,
        document_id: str = "", *, viewer: str = "", collectible_id: str = "",
    ) -> tuple[dict, bool]:
        """Prepare a feature copy without saving; the caller owns account_settings_lock."""
        if (not isinstance(text, str) or not isinstance(document_id, str)
                or not StickerLibraryService._valid_text(document_id, 512)
                or not isinstance(collectible_id, str)
                or not StickerLibraryService._valid_text(collectible_id, 512)
                or (collectible_id and (text or document_id))
                or (text and document_id) or type(duration_seconds) is not int
                or not 0 <= duration_seconds <= 8_035_200 or type(revision) is not int
                or (text and not self._emoji(text))
                or (not (text or document_id or collectible_id) and duration_seconds)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose an emoji and a valid duration.")
        features = dict(previous or {})
        status = self._stored(features)
        if status.get("revision", 0) != revision:
            raise ServiceError(ErrorCode.EMOJI_STATUS_CONFLICT)
        if (text or document_id or collectible_id) and not features.get("premium", False):
            raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "Setting an emoji status requires Premium.")
        if collectible_id:
            if self._collectibles is None:
                raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT, "Collectible status is unavailable.")
            collectible = self._collectibles.resolve(viewer, collectible_id, verify_bytes=True)
            document_id = collectible["model"]["id"]
        elif document_id:
            if self._stickers is None:
                raise ServiceError(ErrorCode.UNKNOWN_ATTACHMENT, "Custom emoji status is unavailable.")
            document = self._stickers.resolve_status_document(viewer, document_id, verify_bytes=True)
            alt = document["document_media"]["sticker"]["alt"]
            text = alt if self._emoji(alt) else ""
        expires = now_ms + duration_seconds * 1000 if duration_seconds else 0
        changed = (text, document_id, collectible_id, expires) != (
            status.get("text", ""), status.get("document_id", ""),
            status.get("collectible_id", ""), status.get("expires_at_ms", 0),
        )
        if changed:
            features["emoji_status_v2"] = {"text": text, "expires_at_ms": expires, "revision": revision + 1}
            if document_id:
                features["emoji_status_v2"]["document_id"] = document_id
                if collectible_id:
                    features["emoji_status_v2"]["collectible_id"] = collectible_id
                identity = ({"collectible_id": collectible_id} if collectible_id
                            else {"document_id": document_id})
                features["emoji_status_recent_typed"] = [identity, *(
                    entry for entry in status_recent_entries(features) if entry != identity
                )][:MAX_STATUS_RECENT]
            if document_id and not collectible_id:
                features["emoji_status_recent"] = [document_id, *(
                    identifier for identifier in status_recent_sticker_ids(features)
                    if identifier != document_id
                )][:MAX_STATUS_RECENT]
        return features, changed

    def update(self, viewer: str, text: str, duration_seconds: int, revision: int, now_ms: int,
               document_id: str = "", *, collectible_id: str = "") -> dict:
        discarded = []
        library_guard = self._state.sticker_libraries_lock if self._stickers else nullcontext()
        # Status history eviction can detach media. Use the existing catalogue
        # order and commit both feature references and catalogue in one save.
        with library_guard, self._state.account_settings_lock:
            before = self._state.account_features.get(viewer)
            features, changed = self.prepare_update(
                before, text, duration_seconds, revision, now_ms, document_id,
                viewer=viewer, collectible_id=collectible_id,
            )
            if changed:
                before_catalog = self._state.sticker_catalog
                catalog = before_catalog
                if status_sticker_ids(before or {}) - status_sticker_ids(features):
                    catalog = deepcopy(before_catalog)
                    discarded = prune_sticker_assets(
                        catalog, self._state.sticker_libraries,
                        (features if owner == viewer else value
                         for owner, value in self._state.account_features.items()),
                    )
                with self._state.persistence_guard():
                    self._state.account_features[viewer] = features
                    self._state.sticker_catalog = catalog
                    try:
                        self._state.save_runtime_state()
                    except Exception:
                        if before is None:
                            del self._state.account_features[viewer]
                        else:
                            self._state.account_features[viewer] = before
                        self._state.sticker_catalog = before_catalog
                        raise ServiceError(ErrorCode.UNKNOWN, "The emoji status could not be saved.") from None
            result = self.get(viewer, now_ms)
        if discarded and self._stickers is not None:
            self._stickers.discard_status_assets(discarded)
        return result

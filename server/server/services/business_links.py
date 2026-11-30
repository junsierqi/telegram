from __future__ import annotations

import re
from uuid import uuid4

from ..protocol import BusinessLinkRequestPayload, ErrorCode, ServiceError
from ..state import InMemoryState
from .rich_text import normalize_rich_text


LINK_LIMIT = 100
MESSAGE_LIMIT = 4096
URL_PREFIX = "telegram-like://business/"


class BusinessLinkService:
    def __init__(self, state: InMemoryState):
        self._state = state
        self._owners = {
            identifier: owner
            for owner, features in state.account_features.items()
            for identifier in features.get("business_links", {}).get("links", {})
        }

    def list(self, actor: str) -> dict:
        with self._state.account_settings_lock:
            features = self._state.account_features.get(actor, {})
            store = features.get("business_links", {})
            username = self._state.users[actor].public_username
            return {
                "revision": store.get("revision", 0), "premium": bool(features.get("premium")),
                "limit": LINK_LIMIT, "message_limit": MESSAGE_LIMIT,
                "links": [self._public_fields(key, item) for key, item in sorted(
                    store.get("links", {}).items(), key=lambda entry: entry[1]["ordinal"], reverse=True)],
                "personal_links": [f"telegram-like://user/{username}"] if username else [],
            }

    @staticmethod
    def _public_fields(identifier: str, item: dict) -> dict:
        return {"id": identifier, "url": URL_PREFIX + identifier,
                **{key: item[key] for key in ("title", "text", "formatting", "clicks")}}

    def mutate(self, actor: str, request: BusinessLinkRequestPayload) -> tuple[dict, bool]:
        if (request.operation not in ("create", "update", "delete") or type(request.revision) is not int
                or request.revision < 0 or not isinstance(request.id, str) or len(request.id) > 32):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        with self._state.account_settings_lock:
            features = self._state.account_features.get(actor, {})
            if not features.get("premium"):
                raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "Managing business links requires Premium.")
            store = features.get("business_links", {})
            if request.revision != store.get("revision", 0):
                raise ServiceError(ErrorCode.BUSINESS_LINK_CONFLICT, "The link list changed on another device.")
            links = dict(store.get("links", {}))
            identifier = request.id
            if request.operation == "create":
                if identifier or len(links) >= LINK_LIMIT:
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "You can have up to 100 business links.")
                identifier = uuid4().hex
                while identifier in self._owners:
                    identifier = uuid4().hex
                current = {"clicks": 0, "ordinal": request.revision + 1}
            else:
                current = links.get(identifier)
                if current is None:
                    raise ServiceError(ErrorCode.BUSINESS_LINK_MISSING, "This business link no longer exists.")
            if request.operation == "delete":
                del links[identifier]
            else:
                title = request.title.strip() if isinstance(request.title, str) else None
                if (title is None or len(title) > 64
                        or any(ord(char) < 32 or 0xD800 <= ord(char) <= 0xDFFF for char in title)):
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Use a title of up to 64 characters.")
                formatting = normalize_rich_text(
                    request.text, request.formatting if request.formatting is not None else {},
                    max_units=MESSAGE_LIMIT, max_entries=250,
                    code=ErrorCode.INVALID_INPUT_PAYLOAD, error="The preset message has invalid text or formatting.",
                )
                replacement = {**current, "title": title, "text": request.text, "formatting": formatting}
                if current == replacement:
                    return self.list(actor), False
                links[identifier] = replacement
            self._save(actor, features, {"revision": request.revision + 1, "links": links})
            if request.operation == "delete":
                self._owners.pop(identifier, None)
            else:
                self._owners[identifier] = actor
            return self.list(actor), True

    def resolve(self, actor: str, identifier: str) -> dict:
        missing = ServiceError(ErrorCode.BUSINESS_LINK_MISSING, "This business link no longer exists.")
        if not isinstance(identifier, str) or not re.fullmatch(r"[0-9a-f]{32}", identifier):
            raise missing
        with self._state.account_settings_lock:
            owner = self._owners.get(identifier)
            features = self._state.account_features.get(owner, {})
            if owner not in self._state.users:
                self._owners.pop(identifier, None)
                raise missing
            if (any(entry.target_user_id == actor for entry in self._state.blocked_users.get(owner, ()))
                    or any(entry.target_user_id == owner for entry in self._state.blocked_users.get(actor, ()))):
                raise missing
            store = features.get("business_links", {})
            links = store.get("links", {})
            item = links.get(identifier)
            if item is None:
                raise missing
            if actor != owner:
                self._save(owner, features, {**store, "links": {
                    **links, identifier: {**item, "clicks": min(item["clicks"] + 1, 2_147_483_647)},
                }})
            return {"target_user_id": owner, "text": item["text"], "formatting": item["formatting"]}

    def _save(self, actor: str, previous: dict, store: dict) -> None:
        self._state.account_features[actor] = {**previous, "business_links": store}
        try:
            self._state.save_runtime_state()
        except Exception:
            self._state.account_features[actor] = previous
            raise ServiceError(ErrorCode.UNKNOWN, "The business link could not be saved.") from None

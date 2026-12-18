from __future__ import annotations

from collections.abc import Collection
from dataclasses import dataclass
import json
from pathlib import Path
import re

from ..business_bot_runtime import (
    BUSINESS_BOT_RUNTIME_FEATURE, IMPLEMENTED_EXECUTION_PERMISSIONS, bot_runtime,
    runtime_after_configuration,
    prune_bot_runtime,
)
from ..protocol import BusinessBotsUpdateRequestPayload, ErrorCode, ServiceError
from ..state import InMemoryState
from .business_recipients import normalize_recipient_lists


BUSINESS_BOTS_FEATURE = "business_bots"
BUSINESS_BOT_CHATS_FEATURE = "business_bot_chats"
MAX_REGISTRATIONS = 120
MAX_REGISTRY_BYTES = 1024 * 1024
MAX_REVISION = (1 << 53) - 1
PERMISSIONS_MASK = 0x7FFF
_RECIPIENT_KEYS = {"all_except", "include_types", "include_users", "exclude_types", "exclude_users"}


def _valid_identity(value: object, *, empty: bool = False) -> bool:
    return (isinstance(value, str) and (empty or bool(value)) and len(value) <= 256 and value == value.strip()
            and not any(ord(char) < 32 or 0xD800 <= ord(char) <= 0xDFFF for char in value))


@dataclass(frozen=True, slots=True)
class BusinessBotRegistration:
    user_id: str
    owner_user_id: str = ""
    supports_business: bool = True

    def __post_init__(self) -> None:
        if (not _valid_identity(self.user_id)
                or not _valid_identity(self.owner_user_id, empty=True)
                or type(self.supports_business) is not bool):
            raise ValueError("Business bot registrations require bounded service identities and a bool capability.")


def read_business_bot_registrations(path: Path) -> tuple[BusinessBotRegistration, ...]:
    with path.open("rb") as stream:
        data = stream.read(MAX_REGISTRY_BYTES + 1)
    if len(data) > MAX_REGISTRY_BYTES:
        raise ValueError("Business bot registrations file exceeds 1MiB.")
    try:
        payload = json.loads(data)
        if (not isinstance(payload, dict) or set(payload) != {"version", "registrations"}
                or type(payload["version"]) is not int or payload["version"] != 1
                or not isinstance(payload["registrations"], list)
                or len(payload["registrations"]) > MAX_REGISTRATIONS
                or any(not isinstance(item, dict) for item in payload["registrations"])):
            raise ValueError("Invalid business bot registrations schema.")
        registrations = tuple(BusinessBotRegistration(**item) for item in payload["registrations"])
        if len({entry.user_id for entry in registrations}) != len(registrations):
            raise ValueError("Duplicate business bot registration identity.")
        return registrations
    except (TypeError, UnicodeError, json.JSONDecodeError) as error:
        raise ValueError("Invalid business bot registrations file.") from error


def empty_bot_configuration() -> dict:
    return {
        "bot_id": "", "permissions": 1,
        "recipients": {"all_except": True, "include_types": [], "include_users": [],
                       "exclude_types": [], "exclude_users": []},
    }


def remove_business_bot_references(
    features: dict, user_id: str, *, conversation_ids: Collection[str] | None = None,
) -> None:
    try:
        pauses = features.get(BUSINESS_BOT_CHATS_FEATURE)
        if pauses:
            if pauses["bot_id"] == user_id:
                features.pop(BUSINESS_BOT_CHATS_FEATURE, None)
            elif user_id in pauses["paused_users"]:
                pauses["paused_users"] = [peer for peer in pauses["paused_users"] if peer != user_id]
                pauses["revision"] = min(MAX_REVISION, pauses["revision"] + 1)
        stored = features.get(BUSINESS_BOTS_FEATURE)
        if not stored:
            return
        configuration = stored["configuration"]
        if configuration["bot_id"] == user_id:
            stored["configuration"] = empty_bot_configuration()
        else:
            recipients = configuration["recipients"]
            if not any(user_id in recipients[key] for key in ("include_users", "exclude_users")):
                return
            for key in ("include_users", "exclude_users"):
                recipients[key] = [peer for peer in recipients[key] if peer != user_id]
        stored["revision"] = min(MAX_REVISION, stored["revision"] + 1)
    finally:
        stored = features.get(BUSINESS_BOTS_FEATURE)
        prune_bot_runtime(features, user_id,
            bot_id=stored["configuration"]["bot_id"] if stored else "",
            revision=stored["revision"] if stored else 0, conversation_ids=conversation_ids)

class BusinessBotsService:
    """Owner-private connection settings; requested policy never grants bot actions."""

    def __init__(
        self, state: InMemoryState, *, registrations: tuple[BusinessBotRegistration, ...] = (),
        execution_enabled: bool = False,
    ) -> None:
        if (not isinstance(registrations, tuple) or len(registrations) > MAX_REGISTRATIONS
                or any(not isinstance(entry, BusinessBotRegistration) for entry in registrations)
                or len({entry.user_id for entry in registrations}) != len(registrations)):
            raise ValueError("Use unique typed business bot registrations.")
        if type(execution_enabled) is not bool:
            raise ValueError("Bot message execution option must be a bool.")
        self.execution_enabled = execution_enabled
        self._state = state
        self._registrations = {entry.user_id: entry for entry in registrations}

    def execution_identity(self, actor: str) -> dict | None:
        identity = self._identity(actor, "") if self.execution_enabled else None
        return identity if identity and identity["supports_business"] else None

    def registered_user(self, identifier: str) -> bool:
        return identifier in self._registrations

    def revoke_peer(self, actor: str, peer: str, revision: int) -> tuple[dict, bool]:
        """Internal owner restriction after the chat service resolves membership."""
        with self._state.account_settings_lock, self._state.persistence_guard():
            current = self.get(actor)
            configuration = self._configuration(actor, current["configuration"])
            recipients = {key: list(value) if isinstance(value, list) else value
                          for key, value in configuration["recipients"].items()}
            if peer not in recipients["exclude_users"] and len(recipients["exclude_users"]) >= 100:
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD,
                    "The bot already excludes 100 chats. Remove an exclusion in Manage bot or disconnect the bot.")
            recipients["exclude_users"] = sorted(set(recipients["exclude_users"]) | {peer})
            configuration = {**configuration, "recipients": recipients}
            return self.update(actor, BusinessBotsUpdateRequestPayload(revision, configuration),
                               _revoked_peer=peer)

    def _identity(self, identifier: str, actor: str) -> dict | None:
        registration = self._registrations.get(identifier)
        user = self._state.users.get(identifier)
        if (registration is None or user is None or identifier == actor
                or not user.public_user_id or not user.public_username
                or (registration.owner_user_id and registration.owner_user_id not in self._state.users)):
            return None
        return {
            "id": user.user_id, "username": user.public_username,
            "name": user.public_display_name, "is_bot": True,
            "supports_business": registration.supports_business,
            "own_result": registration.owner_user_id == actor,
        }

    def _configuration(self, actor: str, value: object) -> dict:
        invalid = ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose valid bot settings and recipients.")
        if (not isinstance(value, dict) or set(value) != {"bot_id", "permissions", "recipients"}
                or not _valid_identity(value["bot_id"], empty=True)
                or type(value["permissions"]) is not int
                or not 1 <= value["permissions"] <= PERMISSIONS_MASK
                or not value["permissions"] & 1
                or not isinstance(value["recipients"], dict)
                or set(value["recipients"]) != _RECIPIENT_KEYS
                or type(value["recipients"]["all_except"]) is not bool
                or value["bot_id"] == actor):
            raise invalid
        recipients = {"all_except": value["recipients"]["all_except"]}
        recipients.update(normalize_recipient_lists(self._state, actor, value["recipients"], invalid))
        result = {"bot_id": value["bot_id"], "permissions": value["permissions"], "recipients": recipients}
        if not value["bot_id"]:
            if result != empty_bot_configuration():
                raise invalid
        return result

    def _stored(self, actor: str) -> tuple[dict, int]:
        stored = self._state.account_features.get(actor, {}).get(BUSINESS_BOTS_FEATURE)
        if stored is None:
            return empty_bot_configuration(), 0
        if (not isinstance(stored, dict) or set(stored) != {"revision", "configuration"}
                or type(stored["revision"]) is not int or not 0 <= stored["revision"] <= MAX_REVISION):
            raise ServiceError(ErrorCode.UNKNOWN, "Stored business bot settings are invalid.")
        return self._configuration(actor, stored["configuration"]), stored["revision"]

    def get(self, actor: str) -> dict:
        with self._state.account_settings_lock:
            configuration, revision = self._stored(actor)
            features = self._state.account_features.get(actor, {})
            premium = features.get("premium") is True
            identity = self._identity(configuration["bot_id"], actor)
            eligible = bool(self.execution_enabled and premium and identity
                            and identity["supports_business"] and not self.registered_user(actor))
            runtime = bot_runtime(features, configuration["bot_id"], revision) if eligible else None
            execution = (configuration["permissions"] & runtime["activation_permissions"]
                         & IMPLEMENTED_EXECUTION_PERMISSIONS) if runtime else 0
            pending = (configuration["permissions"] & IMPLEMENTED_EXECUTION_PERMISSIONS
                       & ~runtime["activation_permissions"]) if runtime else 0
            return {
                "user_id": actor, "revision": revision, "premium": premium,
                "can_edit": premium, "can_disconnect": bool(configuration["bot_id"]),
                "configuration_available": True, "execution_available": bool(execution),
                "execution_permissions": execution,
                "pending_execution_permissions": pending,
                "execution_reconnect_required": eligible and runtime is None,
                "photo_access_available": bool(execution & 1 and runtime["photo_access"]),
                "photo_access_pending": bool(execution & 1 and not runtime["photo_access"]),
                "file_access_available": bool(execution & 1 and runtime["file_access"]),
                "file_access_pending": bool(execution & 1 and not runtime["file_access"]),
                "voice_access_available": bool(execution & 1 and runtime["voice_access"]),
                "voice_access_pending": bool(execution & 1 and not runtime["voice_access"]),
                "music_access_available": bool(execution & 1 and runtime["music_access"]),
                "music_access_pending": bool(execution & 1 and not runtime["music_access"]),
                "video_access_available": bool(execution & 1 and runtime["video_access"]),
                "video_access_pending": bool(execution & 1 and not runtime["video_access"]),
                "video_note_access_available": bool(execution & 1 and runtime["video_note_access"]),
                "video_note_access_pending": bool(execution & 1 and not runtime["video_note_access"]),
                "animation_access_available": bool(execution & 1 and runtime["animation_access"]),
                "sticker_access_available": bool(execution & 1 and runtime["sticker_access"]),
                "animation_access_pending": bool(execution & 1 and not runtime["animation_access"]),
                "sticker_access_pending": bool(execution & 1 and not runtime["sticker_access"]),
                "edit_access_available": bool(execution & 1 and runtime["edit_access"]),
                "edit_access_pending": bool(execution & 1 and not runtime["edit_access"]),
                "deletion_events_available": bool(execution & 1 and runtime["deletion_event_access"]),
                "deletion_events_pending": bool(execution & 1 and not runtime["deletion_event_access"]),
                "media_deletion_events_available": bool(execution & 1 and runtime["media_deletion_event_access"]),
                "media_deletion_events_pending": bool(execution & 1 and not runtime["media_deletion_event_access"]),
                "configuration": configuration,
                "current_bot": self._identity(configuration["bot_id"], actor),
            }

    def lookup(self, actor: str, query: object) -> dict:
        if not isinstance(query, str) or not re.fullmatch(r"[A-Za-z0-9_.]{0,64}", query):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Use a normalized bot username query.")
        with self._state.account_settings_lock:
            if not query:
                return {"user_id": actor, "query": query, "state": "empty", "bots": []}
            folded = query.casefold()
            identities = [identity for identifier in self._registrations
                          if (identity := self._identity(identifier, actor)) is not None]
            exact = [item for item in identities if item["username"].casefold() == folded]
            matches = [item for item in identities if folded in item["username"].casefold()
                       or folded in item["name"].casefold()]
            candidates = exact + [item for item in matches if item["own_result"]]
            candidates += [item for item in matches if not item["own_result"]]
            bots = []
            for item in candidates:
                if (item["supports_business"] and len(bots) < 3
                        and all(item["id"] != other["id"] for other in bots)):
                    bots.append(item)
            unsupported = not bots and any(not item["supports_business"] for item in exact)
            return {"user_id": actor, "query": query, "state": "unsupported" if unsupported else "ready",
                    "bots": bots}

    def update(self, actor: str, request: BusinessBotsUpdateRequestPayload,
               *, _revoked_peer: str = "",
               _existing_users: list[str] | None = None) -> tuple[dict, bool]:
        with self._state.account_settings_lock, self._state.persistence_guard():
            current = self.get(actor)
            if type(request.revision) is not int or not 0 <= request.revision <= MAX_REVISION:
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose a valid bot settings revision.")
            if request.revision != current["revision"]:
                raise ServiceError(ErrorCode.BUSINESS_BOTS_CONFLICT, "Bot settings changed on another device.")
            configuration = self._configuration(actor, request.configuration)
            restrictive = False
            if _revoked_peer:
                previous_configuration = current["configuration"]
                expected_recipients = {**previous_configuration["recipients"], "exclude_users": sorted(
                    set(previous_configuration["recipients"]["exclude_users"]) | {_revoked_peer})}
                restrictive = bool(previous_configuration["bot_id"]) and configuration == {
                    **previous_configuration, "recipients": expected_recipients,
                }
                if not restrictive:
                    raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
            if configuration == current["configuration"]:
                return current, False
            if configuration["bot_id"]:
                identity = self._identity(configuration["bot_id"], actor)
                if not current["premium"] and not restrictive:
                    raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "Business bot settings require Premium.")
                if not restrictive and (identity is None or not identity["supports_business"]):
                    raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED, "Choose a registered business-capable bot.")
                recipients = configuration["recipients"]
                if (not recipients["all_except"] and not recipients["include_types"]
                        and not recipients["include_users"]):
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Select at least one recipient.")
                if any(peer in self._registrations for key in ("include_users", "exclude_users")
                       for peer in recipients[key]):
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Select ordinary user recipients.")
            if current["revision"] == MAX_REVISION:
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Bot settings revision limit reached.")
            previous = self._state.account_features.get(actor, {})
            next_features = dict(previous)
            if current["configuration"]["bot_id"] != configuration["bot_id"]:
                next_features.pop(BUSINESS_BOT_CHATS_FEATURE, None)
            elif restrictive and (pauses := previous.get(BUSINESS_BOT_CHATS_FEATURE)):
                if _revoked_peer in pauses["paused_users"]:
                    if pauses["revision"] >= MAX_REVISION:
                        raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Bot chat revision limit reached.")
                    next_features[BUSINESS_BOT_CHATS_FEATURE] = {
                        **pauses, "revision": pauses["revision"] + 1,
                        "paused_users": [peer for peer in pauses["paused_users"] if peer != _revoked_peer],
                    }
            runtime = runtime_after_configuration(
                previous, current["configuration"]["bot_id"], current["revision"],
                configuration["bot_id"], current["revision"] + 1,
                existing_users=_existing_users if self.execution_enabled else None,
            ) if self.execution_enabled else None
            if runtime is None:
                next_features.pop(BUSINESS_BOT_RUNTIME_FEATURE, None)
            else:
                next_features[BUSINESS_BOT_RUNTIME_FEATURE] = runtime
            self._state.account_features[actor] = {
                **next_features, BUSINESS_BOTS_FEATURE: {
                    "configuration": configuration, "revision": current["revision"] + 1,
                },
            }
            try:
                self._state.save_runtime_state()
            except Exception:
                self._state.account_features[actor] = previous
                raise ServiceError(ErrorCode.UNKNOWN, "The business bot settings could not be saved.") from None
            return self.get(actor), True

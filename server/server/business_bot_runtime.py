"""Connection-scoped bot message metadata; canonical consent stays in business_bots."""

from __future__ import annotations

from collections.abc import Collection
from copy import deepcopy
import re

from .protocol import ErrorCode, ServiceError


BUSINESS_BOT_RUNTIME_FEATURE = "business_bot_runtime"
TEXT_EXECUTION_PERMISSIONS = 31
IMPLEMENTED_EXECUTION_PERMISSIONS = TEXT_EXECUTION_PERMISSIONS | 32 | 64 | 128 | 256
MAX_BOT_DELETION_RECEIPTS = 4096
MAX_RUNTIME_REVISION = (1 << 53) - 1
_REQUEST_ID = re.compile(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,127}", re.ASCII)


def valid_runtime_text(value: object, maximum: int, *, empty: bool = False) -> bool:
    return (isinstance(value, str) and (empty or bool(value)) and len(value) <= maximum
            and value == value.strip()
            and not any(ord(char) < 32 or 0xD800 <= ord(char) <= 0xDFFF for char in value))


def valid_deletion_request_id(value: object) -> bool:
    return isinstance(value, str) and re.fullmatch(r"[0-9a-f]{32}", value, re.ASCII) is not None


def connection_scope(owner: str, revision: int) -> str:
    """An incarnation identifier, never an authentication credential."""
    return f"business:{owner}:{revision}"


def _reference_event_group(value: dict, fields: tuple[str, str, str],
                           observed: set[tuple[str, str]]) -> tuple[bool, int, list[dict]]:
    invalid = ServiceError(ErrorCode.UNKNOWN, "Stored bot message connection is invalid.")
    present = set(fields).intersection(value)
    access = value.get(fields[0], False)
    cursor = value.get(fields[1], 0)
    events = value.get(fields[2], [])
    if ((present and present != set(fields)) or type(access) is not bool
            or type(cursor) is not int or not 0 <= cursor <= MAX_RUNTIME_REVISION
            or not isinstance(events, list) or (not access and (cursor or events))):
        raise invalid
    previous = 0
    for event in events:
        if (not isinstance(event, dict) or set(event) != {"event_id", "conversation_id", "message_id"}
                or type(event["event_id"]) is not int or not previous < event["event_id"] <= cursor
                or not valid_runtime_text(event["conversation_id"], 128)
                or not valid_runtime_text(event["message_id"], 256)
                or (event["conversation_id"], event["message_id"]) not in observed):
            raise invalid
        previous = event["event_id"]
    return access, cursor, events


def new_bot_runtime(bot_id: str, revision: int, existing_users: list[str],
                    *, activation_permissions: int = IMPLEMENTED_EXECUTION_PERMISSIONS,
                    photo_access: bool = True, file_access: bool = True,
                    voice_access: bool = True, music_access: bool = True,
                    video_access: bool = True, video_note_access: bool = True,
                    animation_access: bool = True, sticker_access: bool = True,
                    edit_access: bool = True, deletion_event_access: bool = True,
                    media_deletion_event_access: bool = True) -> dict:
    return {
        "bot_id": bot_id, "configuration_revision": revision,
        "existing_users": sorted(set(existing_users)), "next_event_id": 0,
        "events": [], "receipts": {}, "activation_permissions": activation_permissions,
        "deletions": {}, "photo_access": photo_access, "file_access": file_access,
        "voice_access": voice_access, "music_access": music_access, "video_access": video_access,
        "video_note_access": video_note_access, "animation_access": animation_access,
        "sticker_access": sticker_access,
        "edit_access": edit_access, "next_edit_event_id": 0, "edit_events": [],
        "deletion_event_access": deletion_event_access, "next_deletion_event_id": 0,
        "deletion_events": [],
        "media_deletion_event_access": media_deletion_event_access,
        "next_media_deletion_event_id": 0, "media_deletion_events": [],
    }


def bot_runtime(features: dict, bot_id: str, revision: int) -> dict | None:
    value = features.get(BUSINESS_BOT_RUNTIME_FEATURE)
    if value is None:
        return None
    invalid = ServiceError(ErrorCode.UNKNOWN, "Stored bot message connection is invalid.")
    if (not isinstance(value, dict) or set(value) - {
            "photo_access", "file_access", "voice_access", "music_access", "video_access", "video_note_access",
            "animation_access", "sticker_access", "edit_access", "next_edit_event_id", "edit_events",
            "deletion_event_access", "next_deletion_event_id", "deletion_events",
            "media_deletion_event_access", "next_media_deletion_event_id", "media_deletion_events"} not in (
            {"bot_id", "configuration_revision", "existing_users", "next_event_id", "events", "receipts"},
            {"bot_id", "configuration_revision", "existing_users", "next_event_id", "events", "receipts",
             "activation_permissions"},
            {"bot_id", "configuration_revision", "existing_users", "next_event_id", "events", "receipts",
             "activation_permissions", "deletions"})
            or type(value.get("photo_access", False)) is not bool
            or type(value.get("file_access", False)) is not bool
            or type(value.get("voice_access", False)) is not bool
            or type(value.get("music_access", False)) is not bool
            or type(value.get("video_access", False)) is not bool
            or type(value.get("video_note_access", False)) is not bool
            or type(value.get("animation_access", False)) is not bool
            or type(value.get("sticker_access", False)) is not bool
            or type(value.get("activation_permissions", 3)) is not int
            or value.get("activation_permissions", 3) not in (
                3, 7, 15, TEXT_EXECUTION_PERMISSIONS, 63, 127, 255, IMPLEMENTED_EXECUTION_PERMISSIONS)
            or ("deletions" not in value and value.get("activation_permissions", 3) not in (3, 7))
            or not isinstance(value.get("deletions", {}), dict)
            or len(value.get("deletions", {})) > MAX_BOT_DELETION_RECEIPTS
            or (value.get("deletions") and not value.get("activation_permissions", 3) & 24)
            or value["bot_id"] != bot_id or not valid_runtime_text(bot_id, 256)
            or type(value["configuration_revision"]) is not int
            or value["configuration_revision"] != revision or not 1 <= revision <= MAX_RUNTIME_REVISION
            or type(value["next_event_id"]) is not int
            or not 0 <= value["next_event_id"] <= MAX_RUNTIME_REVISION
            or not isinstance(value["existing_users"], list)
            or any(not valid_runtime_text(user, 256) for user in value["existing_users"])
            or value["existing_users"] != sorted(set(value["existing_users"]))
            or not isinstance(value["events"], list) or not isinstance(value["receipts"], dict)):
        raise invalid
    previous = 0
    for event in value["events"]:
        if (not isinstance(event, dict) or set(event) != {"event_id", "conversation_id", "message_id"}
                or type(event["event_id"]) is not int
                or not previous < event["event_id"] <= value["next_event_id"]
                or not valid_runtime_text(event["conversation_id"], 128)
                or not valid_runtime_text(event["message_id"], 256)):
            raise invalid
        previous = event["event_id"]
    observed = {(event["conversation_id"], event["message_id"]) for event in value["events"]}
    edit_access, edit_cursor, edit_events = _reference_event_group(
        value, ("edit_access", "next_edit_event_id", "edit_events"), observed)
    deletion_access, deletion_cursor, deletion_events = _reference_event_group(
        value, ("deletion_event_access", "next_deletion_event_id", "deletion_events"), observed)
    media_deletion_access, media_deletion_cursor, media_deletion_events = _reference_event_group(
        value, ("media_deletion_event_access", "next_media_deletion_event_id", "media_deletion_events"), observed)
    for key, receipt in value["receipts"].items():
        if (not isinstance(key, str) or _REQUEST_ID.fullmatch(key) is None
                or not isinstance(receipt, dict)
                or set(receipt) != {"conversation_id", "message_id", "fingerprint"}
                or not valid_runtime_text(receipt["conversation_id"], 128)
                or not valid_runtime_text(receipt["message_id"], 256)
                or not isinstance(receipt["fingerprint"], str)
                or re.fullmatch(r"[0-9a-f]{64}", receipt["fingerprint"], re.ASCII) is None):
            raise invalid
    # Legacy connections keep only previously implemented rights; GET never writes.
    for key, receipt in value.get("deletions", {}).items():
        if (not valid_deletion_request_id(key) or not isinstance(receipt, dict)
                or set(receipt) != {"conversation_id", "message_ids", "fingerprint", "permissions"}
                or not valid_runtime_text(receipt["conversation_id"], 128)
                or not isinstance(receipt["message_ids"], list)
                or not 1 <= len(receipt["message_ids"]) <= 100
                or any(not valid_runtime_text(identifier, 256) for identifier in receipt["message_ids"])
                or receipt["message_ids"] != sorted(set(receipt["message_ids"]))
                or not isinstance(receipt["fingerprint"], str)
                or re.fullmatch(r"[0-9a-f]{64}", receipt["fingerprint"], re.ASCII) is None
                or type(receipt["permissions"]) is not int or receipt["permissions"] not in (8, 16)
                or receipt["permissions"] & value.get("activation_permissions", 3) != receipt["permissions"]):
            raise invalid
    return {**value, "activation_permissions": value.get("activation_permissions", 3),
            "deletions": value.get("deletions", {}), "photo_access": value.get("photo_access", False),
            "file_access": value.get("file_access", False), "voice_access": value.get("voice_access", False),
            "music_access": value.get("music_access", False),
            "video_access": value.get("video_access", False),
            "video_note_access": value.get("video_note_access", False),
            "animation_access": value.get("animation_access", False),
            "sticker_access": value.get("sticker_access", False),
            "edit_access": edit_access, "next_edit_event_id": edit_cursor, "edit_events": edit_events,
            "deletion_event_access": deletion_access, "next_deletion_event_id": deletion_cursor,
            "deletion_events": deletion_events,
            "media_deletion_event_access": media_deletion_access,
            "next_media_deletion_event_id": media_deletion_cursor,
            "media_deletion_events": media_deletion_events}


def runtime_after_configuration(
    features: dict, previous_bot: str, previous_revision: int, bot_id: str, revision: int,
    *, existing_users: list[str] | None,
) -> dict | None:
    if not bot_id:
        return None
    if existing_users is not None:
        return new_bot_runtime(bot_id, revision, existing_users)
    previous = bot_runtime(features, previous_bot, previous_revision)
    if previous is not None and previous_bot == bot_id:
        return new_bot_runtime(bot_id, revision, previous["existing_users"],
                               activation_permissions=previous["activation_permissions"],
                               photo_access=previous["photo_access"], file_access=previous["file_access"],
                               voice_access=previous["voice_access"], music_access=previous["music_access"],
                               video_access=previous["video_access"],
                               video_note_access=previous["video_note_access"],
                               animation_access=previous["animation_access"],
                               sticker_access=previous["sticker_access"], edit_access=previous["edit_access"],
                               deletion_event_access=previous["deletion_event_access"],
                               media_deletion_event_access=previous["media_deletion_event_access"])
    return None


def stored_bot_author(value: object) -> dict | None:
    if value is None:
        return None
    if (not isinstance(value, dict) or set(value) != {"id", "name", "username"}
            or not valid_runtime_text(value["id"], 256)
            or not valid_runtime_text(value["name"], 64)
            or not valid_runtime_text(value["username"], 64)):
        raise ServiceError(ErrorCode.UNKNOWN, "Stored bot message author is invalid.")
    return dict(value)


def retained_bot_message_ids(features: dict) -> list[str]:
    value = features.get(BUSINESS_BOT_RUNTIME_FEATURE)
    if not isinstance(value, dict) or not isinstance(value.get("receipts"), dict):
        return []
    result = [receipt["message_id"] for receipt in value["receipts"].values()
              if isinstance(receipt, dict) and valid_runtime_text(receipt.get("message_id"), 256)]
    deletions = value.get("deletions", {})
    if isinstance(deletions, dict):
        for receipt in deletions.values():
            if isinstance(receipt, dict) and isinstance(receipt.get("message_ids"), list):
                result.extend(identifier for identifier in receipt["message_ids"]
                              if valid_runtime_text(identifier, 256))
    return result


def prune_bot_runtime(
    features: dict, user_id: str, *, bot_id: str, revision: int,
    conversation_ids: Collection[str] | None = None,
) -> bool:
    value = features.get(BUSINESS_BOT_RUNTIME_FEATURE)
    if not isinstance(value, dict):
        return False
    if value.get("bot_id") == user_id or not bot_id:
        features.pop(BUSINESS_BOT_RUNTIME_FEATURE, None)
        return True
    previous = deepcopy(value)
    if value.get("configuration_revision") != revision:
        # A changed canonical recipient policy creates a new incarnation.
        value = new_bot_runtime(bot_id, revision, value.get("existing_users", []),
                                activation_permissions=value.get("activation_permissions", 3),
                                photo_access=value.get("photo_access", False),
                                file_access=value.get("file_access", False),
                                voice_access=value.get("voice_access", False),
                                music_access=value.get("music_access", False),
                                video_access=value.get("video_access", False),
                                video_note_access=value.get("video_note_access", False),
                                animation_access=value.get("animation_access", False),
                                sticker_access=value.get("sticker_access", False),
                                edit_access=value.get("edit_access", False),
                                deletion_event_access=value.get("deletion_event_access", False),
                                media_deletion_event_access=value.get("media_deletion_event_access", False))
    value["existing_users"] = [peer for peer in value["existing_users"] if peer != user_id]
    if conversation_ids is not None:
        value["events"] = [event for event in value["events"]
                           if event["conversation_id"] in conversation_ids]
        if "edit_events" in value:
            value["edit_events"] = [event for event in value["edit_events"]
                                    if event["conversation_id"] in conversation_ids]
        if "deletion_events" in value:
            value["deletion_events"] = [event for event in value["deletion_events"]
                                        if event["conversation_id"] in conversation_ids]
        if "media_deletion_events" in value:
            value["media_deletion_events"] = [event for event in value["media_deletion_events"]
                                             if event["conversation_id"] in conversation_ids]
        value["receipts"] = {key: receipt for key, receipt in value["receipts"].items()
                             if receipt["conversation_id"] in conversation_ids}
        if "deletions" in value:
            value["deletions"] = {key: receipt for key, receipt in value["deletions"].items()
                                  if receipt["conversation_id"] in conversation_ids}
    if value != previous:
        features[BUSINESS_BOT_RUNTIME_FEATURE] = value
        return True
    return False

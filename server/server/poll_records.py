"""Canonical durable poll data, with compatible in-memory message bindings."""

from __future__ import annotations

import secrets
from collections.abc import Iterable, Iterator
from contextlib import contextmanager
from copy import deepcopy
from dataclasses import dataclass
from typing import TYPE_CHECKING, Any

if TYPE_CHECKING:
    from .state import ConversationRecord


@dataclass(slots=True)
class PollRecord:
    poll_id: str
    creator_user_id: str
    data: dict[str, Any]


def read_poll_records(entries: object) -> dict[str, PollRecord]:
    if not isinstance(entries, list):
        raise TypeError("Invalid persisted poll records.")
    records = {}
    for entry in entries:
        if not isinstance(entry, dict):
            raise TypeError("Invalid persisted poll record.")
        identifier = entry.get("poll_id")
        creator = entry.get("creator_user_id")
        data = entry.get("data")
        if (not isinstance(identifier, str) or not identifier or len(identifier) > 256
                or "\0" in identifier or identifier in records
                or not isinstance(creator, str) or not creator or "\0" in creator
                or not isinstance(data, dict)):
            raise ValueError("Invalid or duplicate persisted poll record.")
        records[identifier] = PollRecord(identifier, creator, deepcopy(data))
    return records


@contextmanager
def poll_message_bindings(
    conversations: Iterable[ConversationRecord],
    records: dict[str, PollRecord],
    *,
    validate_embedded: bool = False,
) -> Iterator[bool]:
    """Bind active messages and undo newly minted identities on failed commits.

    Records own data. The message's legacy ``poll`` member is an in-memory view;
    storage writes only its poll_id. Existing readers can keep their established
    shape while a reload or rollback restores the canonical object identity.
    """
    added = []
    changed = []
    try:
        for conversation in conversations:
            for message in conversation.messages:
                if message.get("deleted"):
                    continue
                identifier = message.get("poll_id")
                embedded = message.get("poll")
                if identifier is not None:
                    if not isinstance(identifier, str) or not identifier or identifier not in records:
                        raise ValueError("A message references missing canonical poll data.")
                    record = records[identifier]
                    if (validate_embedded and embedded is not None
                            and (not isinstance(embedded, dict) or embedded != record.data)):
                        raise ValueError("Persisted poll data conflicts with its canonical record.")
                elif embedded is None:
                    continue
                elif not isinstance(embedded, dict):
                    raise ValueError("Invalid embedded poll data.")
                else:
                    creator = message.get("sender_user_id")
                    if not isinstance(creator, str) or not creator:
                        raise ValueError("A poll has no original creator.")
                    identifier = "poll_" + secrets.token_hex(16)
                    while identifier in records:
                        identifier = "poll_" + secrets.token_hex(16)
                    record = PollRecord(identifier, creator, embedded)
                    records[identifier] = record
                    added.append(identifier)
                if message.get("poll_id") != identifier or embedded is not record.data:
                    changed.append((message, "poll_id" in message, message.get("poll_id"),
                                    "poll" in message, embedded))
                    message["poll_id"] = identifier
                    message["poll"] = record.data
        yield bool(added)
    except BaseException:
        for message, had_id, identifier, had_poll, embedded in reversed(changed):
            if had_id:
                message["poll_id"] = identifier
            else:
                message.pop("poll_id", None)
            if had_poll:
                message["poll"] = embedded
            else:
                message.pop("poll", None)
        for identifier in added:
            records.pop(identifier, None)
        raise


def poll_record_for_message(
    message: dict[str, Any], records: dict[str, PollRecord],
) -> PollRecord | None:
    identifier = message.get("poll_id")
    if identifier is None:
        return None
    if not isinstance(identifier, str) or identifier not in records:
        if message.get("deleted"):
            return None
        raise ValueError("A message references missing canonical poll data.")
    record = records[identifier]
    message["poll"] = record.data
    return record


def stored_poll_message(
    message: dict[str, Any], records: dict[str, PollRecord],
) -> dict[str, Any]:
    stored = dict(message)
    identifier = stored.get("poll_id")
    if isinstance(identifier, str) and identifier in records:
        stored.pop("poll", None)
    return deepcopy(stored)


def referenced_poll_records(
    conversations: Iterable[ConversationRecord], records: dict[str, PollRecord],
) -> dict[str, PollRecord]:
    referenced = {
        message["poll_id"]
        for conversation in conversations for message in conversation.messages
        if not message.get("deleted") and isinstance(message.get("poll_id"), str)
    }
    return {identifier: record for identifier, record in records.items() if identifier in referenced}


def prune_poll_records(
    conversations: Iterable[ConversationRecord], records: dict[str, PollRecord],
) -> None:
    referenced = referenced_poll_records(conversations, records)
    for identifier in list(records):
        if identifier not in referenced:
            records.pop(identifier)


def poll_message_references(
    conversations: Iterable[ConversationRecord], message: dict[str, Any],
) -> list[tuple[ConversationRecord, dict[str, Any]]]:
    """Return active local copies; callers hold the message mutation guard."""
    identifier = message.get("poll_id")
    return [
        (conversation, item)
        for conversation in conversations for item in conversation.messages
        if not item.get("deleted") and not item.get("scheduled")
        and ((identifier is not None and item.get("poll_id") == identifier) or item is message)
    ]

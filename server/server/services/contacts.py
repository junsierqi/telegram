from __future__ import annotations

from contextlib import contextmanager
from copy import deepcopy
from dataclasses import dataclass
from typing import Iterator

from ..protocol import (
    ContactCardPayload,
    ContactVcardPayload,
    ContactDescriptor,
    ErrorCode,
    ServiceError,
    contact_selection_ids,
)
from ..contact_cards import ContactCardIntent
from ..state import InMemoryState
from .presence import PresenceService


@dataclass
class ContactChange:
    changed: bool = False


class ContactsService:
    def __init__(self, state: InMemoryState, presence: PresenceService) -> None:
        self._state = state
        self._presence = presence
        self._lock = state.contacts_lock

    @contextmanager
    def track_changes(self, owner_user_id: str) -> Iterator[ContactChange]:
        """Observe successful mutations under the same lock as durable contact writes."""
        with self._lock:
            before = deepcopy(self._owner_state(owner_user_id))
            change = ContactChange()
            yield change
            change.changed = before != self._owner_state(owner_user_id)

    def _owner_state(self, owner: str) -> tuple[list[str], dict, dict]:
        return (
            self._state.contacts.get(owner, []),
            self._state.contact_aliases.get(owner, {}),
            self._state.contact_notes.get(owner, {}),
        )

    def describe(self) -> str:
        return "contacts service ready for directed contact lists"

    @staticmethod
    def _display_name(value: str) -> str:
        if not isinstance(value, str) or not 1 <= len(value.strip()) <= 64:
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD)
        return value.strip()

    @staticmethod
    def _contact_note(note: dict[str, object]) -> dict[str, object]:
        invalid = ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD, "Invalid contact note.")
        if not isinstance(note, dict) or not isinstance(text := note.get("text"), str) or len(text) > 128:
            raise invalid
        boundaries = {0}
        offset = 0
        for char in text:
            codepoint = ord(char)
            if codepoint == 0 or 0xD800 <= codepoint <= 0xDFFF:
                raise invalid
            offset += 1 + (codepoint > 0xFFFF)
            boundaries.add(offset)
        normalized: dict[str, object] = {"text": text}
        for name, position, label, fields in (
            ("spans", "offset", "tags", ("offset", "length", "tags")),
            ("blocks", "position", "tag", ("position", "length", "tag", "quote_id")),
        ):
            entries = note.get(name, [])
            if not isinstance(entries, list) or len(entries) > 128:
                raise invalid
            validated = []
            for entry in entries:
                if not isinstance(entry, dict):
                    raise invalid
                start, length, tag = entry.get(position), entry.get("length"), entry.get(label)
                if (type(start) is not int or type(length) is not int or length < (1 if name == "spans" else 0)
                        or start not in boundaries or start + length not in boundaries
                        or not isinstance(tag, str) or not 0 < len(tag) <= 2048
                        or any(ord(char) == 0 or 0xD800 <= ord(char) <= 0xDFFF for char in tag)):
                    raise invalid
                if name == "blocks" and (type(entry.get("quote_id")) is not int or not 0 <= entry["quote_id"] <= 0x7fffffff):
                    raise invalid
                validated.append({key: entry[key] for key in fields})
            normalized[name] = validated
        return normalized

    def _save_owner(self, owner: str, contacts: list[str], aliases: dict[str, str],
                    notes: dict[str, dict[str, object]]) -> None:
        with self._state.persistence_guard():
            changes = ((self._state.contacts, contacts), (self._state.contact_aliases, aliases), (self._state.contact_notes, notes))
            previous = [(mapping, mapping.get(owner)) for mapping, _ in changes]
            for mapping, replacement in changes:
                mapping[owner] = replacement
            try:
                self._state.save_runtime_state()
            except Exception:
                for mapping, value in previous:
                    if value is None:
                        mapping.pop(owner, None)
                    else:
                        mapping[owner] = value
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save the contact change. Try again.") from None

    def add(self, *, owner_user_id: str, target_user_id: str, display_name: str | None = None,
            note: dict[str, object] | None = None) -> list[ContactDescriptor]:
        if owner_user_id == target_user_id:
            raise ServiceError(ErrorCode.CONTACT_SELF_NOT_ALLOWED)
        if target_user_id not in self._state.users:
            raise ServiceError(ErrorCode.UNKNOWN_USER)
        with self._lock:
            owned = self._state.contacts.get(owner_user_id, [])
            if target_user_id in owned:
                raise ServiceError(ErrorCode.CONTACT_ALREADY_ADDED)
            aliases = dict(self._state.contact_aliases.get(owner_user_id, {}))
            if display_name is not None:
                aliases[target_user_id] = self._display_name(display_name)
            self._save_owner(owner_user_id, [*owned, target_user_id], aliases,
                             self._updated_notes(owner_user_id, target_user_id, note))
            return self.list(owner_user_id)

    def remove(self, *, owner_user_id: str, target_user_id: str) -> list[ContactDescriptor]:
        with self._lock:
            owned = self._state.contacts.get(owner_user_id, [])
            if target_user_id not in owned:
                raise ServiceError(ErrorCode.CONTACT_NOT_PRESENT)
            aliases = dict(self._state.contact_aliases.get(owner_user_id, {}))
            aliases.pop(target_user_id, None)
            self._save_owner(owner_user_id, [user for user in owned if user != target_user_id], aliases,
                             self._updated_notes(owner_user_id, target_user_id, {"text": ""}))
            return self.list(owner_user_id)

    def remove_many(
        self, *, owner_user_id: str, target_user_ids: list[str]
    ) -> list[ContactDescriptor]:
        selected = set(contact_selection_ids(target_user_ids))
        with self._lock:
            owned = self._state.contacts.get(owner_user_id, [])
            aliases = self._state.contact_aliases.get(owner_user_id, {})
            notes = self._state.contact_notes.get(owner_user_id, {})
            remaining = [target for target in owned if target not in selected]
            remaining_aliases = {
                target: alias for target, alias in aliases.items() if target not in selected
            }
            remaining_notes = {
                target: note for target, note in notes.items() if target not in selected
            }
            if remaining != owned or remaining_aliases != aliases or remaining_notes != notes:
                self._save_owner(owner_user_id, remaining, remaining_aliases, remaining_notes)
            return self.list(owner_user_id)

    def edit(
        self, *, owner_user_id: str, target_user_id: str, display_name: str, note: dict[str, object] | None = None
    ) -> list[ContactDescriptor]:
        with self._lock:
            owned = self._state.contacts.get(owner_user_id, [])
            if target_user_id not in owned:
                raise ServiceError(ErrorCode.CONTACT_NOT_PRESENT)
            aliases = dict(self._state.contact_aliases.get(owner_user_id, {}))
            aliases[target_user_id] = self._display_name(display_name)
            self._save_owner(owner_user_id, owned, aliases, self._updated_notes(owner_user_id, target_user_id, note))
            return self.list(owner_user_id)

    def _updated_notes(self, owner: str, target: str, note: dict[str, object] | None) -> dict[str, dict[str, object]]:
        notes = dict(self._state.contact_notes.get(owner, {}))
        if note is not None:
            valid = self._contact_note(note)
            if valid["text"]:
                notes[target] = valid
            else:
                notes.pop(target, None)
        return notes

    def share(self, *, owner_user_id: str, target_user_id: str) -> tuple[str, str, str]:
        with self._lock:
            if target_user_id not in self._state.contacts.get(owner_user_id, []):
                raise ServiceError(ErrorCode.CONTACT_NOT_PRESENT)
            alias = self._state.contact_aliases.get(owner_user_id, {}).get(target_user_id)
        user = self._state.users.get(target_user_id)
        if user is None:
            raise ServiceError(ErrorCode.UNKNOWN_USER)
        display_name = alias or user.public_display_name
        username = user.public_username
        share_text = f"{display_name} (@{username})" if username else display_name
        return display_name, username, share_text

    def contact_card(self, owner_user_id: str, target_user_id: str) -> ContactCardPayload:
        if not isinstance(target_user_id, str) or not target_user_id:
            raise ServiceError(ErrorCode.UNKNOWN_USER)
        with self._lock:
            if target_user_id not in self._state.contacts.get(owner_user_id, ()):
                raise ServiceError(ErrorCode.CONTACT_NOT_PRESENT)
            target = self._state.users.get(target_user_id)
            if target is None:
                raise ServiceError(ErrorCode.UNKNOWN_USER)
            return ContactCardPayload(target.public_user_id, target.public_display_name, target.public_username)

    def contact_detail_card(self, owner_user_id: str, intent: ContactCardIntent) -> ContactCardPayload:
        if intent.target_user_id:
            card = self.contact_card(owner_user_id, intent.target_user_id)
        else:
            card = ContactCardPayload("", intent.display_name, "")
        if intent.vcard:
            return ContactVcardPayload(card.user_id, card.display_name, card.username, intent.vcard)
        return card

    def list(self, owner_user_id: str) -> list[ContactDescriptor]:
        descriptors: list[ContactDescriptor] = []
        with self._lock:
            aliases = dict(self._state.contact_aliases.get(owner_user_id, {}))
            notes = dict(self._state.contact_notes.get(owner_user_id, {}))
            contacts = tuple(self._state.contacts.get(owner_user_id, []))
        for target_user_id in contacts:
            user = self._state.users.get(target_user_id)
            if user is None:
                continue
            descriptors.append(
                ContactDescriptor(
                    user_id=target_user_id,
                    display_name=aliases.get(target_user_id, user.public_display_name),
                    online=self._presence.status_for(target_user_id, owner_user_id).online,
                    note=notes.get(target_user_id),
                )
            )
        return descriptors

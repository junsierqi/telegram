from __future__ import annotations

from ..protocol import ContactDescriptor, ErrorCode, ServiceError
from ..state import InMemoryState
from .presence import PresenceService


class ContactsService:
    def __init__(self, state: InMemoryState, presence: PresenceService) -> None:
        self._state = state
        self._presence = presence
        self._lock = state.contacts_lock

    def describe(self) -> str:
        return "contacts service ready for directed contact lists"

    @staticmethod
    def _display_name(value: str) -> str:
        if not isinstance(value, str) or not 1 <= len(value.strip()) <= 64:
            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD)
        return value.strip()

    def _save_owner(self, owner: str, contacts: list[str], aliases: dict[str, str]) -> None:
        previous_contacts = self._state.contacts.get(owner)
        previous_aliases = self._state.contact_aliases.get(owner)
        self._state.contacts[owner] = contacts
        self._state.contact_aliases[owner] = aliases
        try:
            self._state.save_runtime_state()
        except Exception:
            if previous_contacts is None:
                self._state.contacts.pop(owner, None)
            else:
                self._state.contacts[owner] = previous_contacts
            if previous_aliases is None:
                self._state.contact_aliases.pop(owner, None)
            else:
                self._state.contact_aliases[owner] = previous_aliases
            raise ServiceError(ErrorCode.UNKNOWN, "Could not save the contact change. Try again.") from None

    def add(self, *, owner_user_id: str, target_user_id: str, display_name: str | None = None) -> list[ContactDescriptor]:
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
            self._save_owner(owner_user_id, [*owned, target_user_id], aliases)
            return self.list(owner_user_id)

    def remove(self, *, owner_user_id: str, target_user_id: str) -> list[ContactDescriptor]:
        with self._lock:
            owned = self._state.contacts.get(owner_user_id, [])
            if target_user_id not in owned:
                raise ServiceError(ErrorCode.CONTACT_NOT_PRESENT)
            aliases = dict(self._state.contact_aliases.get(owner_user_id, {}))
            aliases.pop(target_user_id, None)
            self._save_owner(owner_user_id, [user for user in owned if user != target_user_id], aliases)
            return self.list(owner_user_id)

    def edit(
        self, *, owner_user_id: str, target_user_id: str, display_name: str
    ) -> list[ContactDescriptor]:
        with self._lock:
            owned = self._state.contacts.get(owner_user_id, [])
            if target_user_id not in owned:
                raise ServiceError(ErrorCode.CONTACT_NOT_PRESENT)
            aliases = dict(self._state.contact_aliases.get(owner_user_id, {}))
            aliases[target_user_id] = self._display_name(display_name)
            self._save_owner(owner_user_id, owned, aliases)
            return self.list(owner_user_id)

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

    def list(self, owner_user_id: str) -> list[ContactDescriptor]:
        descriptors: list[ContactDescriptor] = []
        with self._lock:
            aliases = dict(self._state.contact_aliases.get(owner_user_id, {}))
            contacts = tuple(self._state.contacts.get(owner_user_id, []))
        for target_user_id in contacts:
            user = self._state.users.get(target_user_id)
            if user is None:
                continue
            descriptors.append(
                ContactDescriptor(
                    user_id=target_user_id,
                    display_name=aliases.get(target_user_id, user.public_display_name),
                    online=self._presence.is_user_online(target_user_id),
                )
            )
        return descriptors

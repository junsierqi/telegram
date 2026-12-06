"""Account-scoped chat filters shared by desktop and mobile."""
from __future__ import annotations

import re
from dataclasses import asdict

from ..protocol import ChatFolderDescriptor, ChatFoldersResponsePayload, ErrorCode, ServiceError
from ..state import InMemoryState


_FOLDER_ID = re.compile(r"[A-Za-z0-9_-]{1,64}")
_CATEGORIES = frozenset({"contacts", "non_contacts", "groups", "channels", "bots"})


class ChatFoldersService:
    def __init__(self, state: InMemoryState) -> None:
        self._state = state

    def get(self, user_id: str) -> ChatFoldersResponsePayload:
        with self._state.account_settings_lock:
            return self._view(user_id, self._state.account_settings.get(user_id, {}))

    def update(self, user_id: str, revision: int, proposed: list[dict]) -> tuple[ChatFoldersResponsePayload, bool]:
        if type(revision) is not int or revision < 0 or not isinstance(proposed, list) or len(proposed) > 30:
            raise self._invalid("Choose a valid list of chat folders.")
        # Competing whole-state saves must wait until this update commits or rolls back.
        with self._state.account_settings_lock, self._state.persistence_guard():
            previous = self._state.account_settings.get(user_id)
            settings = dict(previous or {})
            current = self._view(user_id, settings)
            if revision != current.revision:
                raise ServiceError(ErrorCode.CHAT_FOLDERS_CONFLICT)
            accessible = self._accessible_ids(user_id)
            empty_ids = {folder.folder_id for folder in current.folders
                         if not folder.categories and not folder.included_conversation_ids}
            folders = [self._parse(row, accessible, empty_ids) for row in proposed]
            if len({folder.folder_id for folder in folders}) != len(folders):
                raise self._invalid("Each chat folder must have a unique identifier.")
            if folders == current.folders:
                return current, False
            settings["chat_folders_revision"] = revision + 1
            settings["chat_folders"] = [asdict(folder) for folder in folders]
            self._state.account_settings[user_id] = settings
            try:
                self._state.save_runtime_state()
            except Exception:
                if previous is None:
                    self._state.account_settings.pop(user_id, None)
                else:
                    self._state.account_settings[user_id] = previous
                raise ServiceError(ErrorCode.UNKNOWN, "Could not save chat folders. Try again.") from None
            return ChatFoldersResponsePayload(revision + 1, folders), True

    def _view(self, user_id: str, settings: dict) -> ChatFoldersResponsePayload:
        allowed = self._accessible_ids(user_id)
        folders = []
        for row in settings.get("chat_folders", ()):
            folder = ChatFolderDescriptor(**row)
            folder.included_conversation_ids = [cid for cid in folder.included_conversation_ids if cid in allowed]
            folder.excluded_conversation_ids = [cid for cid in folder.excluded_conversation_ids if cid in allowed]
            folders.append(folder)
        return ChatFoldersResponsePayload(int(settings.get("chat_folders_revision", 0)), folders)

    def _accessible_ids(self, user_id: str) -> set[str]:
        return {cid for cid, conversation in self._state.conversations.copy().items()
                if user_id in conversation.participant_user_ids}

    @classmethod
    def _parse(cls, row: dict, accessible: set[str], empty_ids: set[str]) -> ChatFolderDescriptor:
        if not isinstance(row, dict):
            raise cls._invalid("Choose a valid chat folder.")
        folder_id = row.get("folder_id")
        name = row.get("name")
        if not isinstance(folder_id, str) or not _FOLDER_ID.fullmatch(folder_id):
            raise cls._invalid("Choose a valid chat folder identifier.")
        if not isinstance(name, str) or not 1 <= len(name.strip()) <= 12 or any(ord(ch) < 32 for ch in name):
            raise cls._invalid("Enter a folder name of one to 12 characters.")
        categories = cls._read_list(row.get("categories", []), _CATEGORIES, 5)
        included = cls._read_list(row.get("included_conversation_ids", []), accessible, 200)
        excluded = cls._read_list(row.get("excluded_conversation_ids", []), accessible, 200)
        if set(included).intersection(excluded):
            raise cls._invalid("Choose whether to include or exclude each selected chat.")
        flags = [row.get(key, fallback) for key, fallback in (
            ("exclude_archived", True), ("exclude_read", False), ("exclude_muted", False),
        )]
        if any(type(flag) is not bool for flag in flags):
            raise cls._invalid("Choose valid chat folder exclusions.")
        if not categories and not included and folder_id not in empty_ids:
            raise cls._invalid("Include at least one chat or chat type.")
        if len(categories) == len(_CATEGORIES) and not included and not excluded and flags == [True, False, False]:
            raise cls._invalid("This folder would be the same as All Chats.")
        return ChatFolderDescriptor(folder_id, name.strip(), categories, included, excluded, *flags)

    @classmethod
    def _read_list(cls, items: list[str], allowed: set[str] | frozenset[str], limit: int) -> list[str]:
        if (not isinstance(items, list) or len(items) > limit
                or any(not isinstance(item, str) or item not in allowed for item in items)):
            raise cls._invalid("Choose chat categories and chats available to this account.")
        return list(dict.fromkeys(items))

    @staticmethod
    def _invalid(message: str) -> ServiceError:
        return ServiceError(ErrorCode.INVALID_CHAT_FOLDER, message)

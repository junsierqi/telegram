from __future__ import annotations

from ..protocol import ServiceError
from ..state import InMemoryState


RECIPIENT_CATEGORIES = ("new_chats", "existing_chats", "contacts", "non_contacts")


def normalize_recipient_lists(
    state: InMemoryState, actor: str, values: dict, invalid: ServiceError,
) -> dict[str, list[str]]:
    result = {}
    for scope in ("include", "exclude"):
        types = values.get(f"{scope}_types", [])
        users = values.get(f"{scope}_users", [])
        if (not isinstance(types, list) or len(types) > len(RECIPIENT_CATEGORIES)
                or any(item not in RECIPIENT_CATEGORIES for item in types)
                or not isinstance(users, list) or len(users) > 100
                or any(not isinstance(user, str) or user == actor or user not in state.users
                       for user in users)):
            raise invalid
        result[f"{scope}_types"] = sorted(set(types))
        result[f"{scope}_users"] = sorted(set(users))
    return result

"""Portable conference records; live device membership is never persisted."""
from dataclasses import dataclass, field


@dataclass(slots=True)
class ConferenceRecord:
    conference_id: str
    owner_user_id: str
    title: str
    invited_user_ids: list[str]
    created_at_ms: int
    link_hash: str
    revision: int = 1
    ended: bool = False


@dataclass(slots=True)
class ConferenceMember:
    user_id: str
    device_id: str
    session_id: str
    joined_at_ms: int


@dataclass(slots=True)
class ConferenceRoom:
    members: dict[str, ConferenceMember] = field(default_factory=dict)

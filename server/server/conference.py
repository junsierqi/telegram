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
    media_sequence: int = 0
    muted: bool = False
    camera_enabled: bool = False


@dataclass(slots=True)
class ConferenceRoom:
    members: dict[str, ConferenceMember] = field(default_factory=dict)
    routes: dict[tuple[str, str], str] = field(default_factory=dict)
    member_deadlines_ms: dict[str, int] = field(default_factory=dict)


@dataclass(slots=True)
class ConferenceMediaRoute:
    route_id: str
    conference_id: str
    first: ConferenceMember
    second: ConferenceMember
    key_b64: str
    first_registration: str
    second_registration: str


@dataclass(slots=True)
class ConferenceInviteRecord:
    invitation_id: str
    conference_id: str
    caller_user_id: str
    caller_name: str
    caller_session_id: str
    callee_user_id: str
    created_at_ms: int
    expires_at_ms: int
    video: bool = False
    state: str = "ringing"
    detail: str = ""
    accepted_session_id: str = ""
    finished_at_ms: int = 0
    other_participants: tuple[tuple[str, str], ...] = ()

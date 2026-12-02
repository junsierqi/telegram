"""Drop one committed phone-call reply on an owned test server."""
from __future__ import annotations

import json
import threading
from typing import Any, Callable


def _drop_first_reply(server: Any, matches: Callable[[dict], bool], identity: str) -> list[str]:
    dropped: list[str] = []
    lock = threading.Lock()
    original = server.RequestHandlerClass

    class ReplyStream:
        def __init__(self, stream: Any) -> None:
            self.stream = stream

        def write(self, data: bytes) -> int:
            envelope = json.loads(data)
            if matches(envelope):
                with lock:
                    if not dropped:
                        dropped.append(envelope["payload"][identity])
                        return len(data)
            return self.stream.write(data)

        def __getattr__(self, name: str) -> Any:
            return getattr(self.stream, name)

    class Handler(original):
        def setup(self) -> None:
            super().setup()
            self.wfile = ReplyStream(self.wfile)

    server.RequestHandlerClass = Handler
    return dropped


def drop_first_call_reply(server: Any, *, state: str = "ringing") -> list[str]:
    def matches(envelope):
        payload = envelope.get("payload", {})
        return (envelope.get("type") == "call_state"
                and not envelope.get("correlation_id", "").startswith("push_")
                and payload.get("state") == state and payload.get("owned_here")
                and payload.get("request_id") and payload.get("caller_user_id") == "u_alice")

    return _drop_first_reply(server, matches, "call_id")


def drop_first_conference_departure_reply(server: Any, *, actor_user_id: str, title: str) -> list[str]:
    def matches(envelope):
        payload = envelope.get("payload", {})
        return (envelope.get("type") == "conference_state"
                and not envelope.get("correlation_id", "").startswith("push_")
                and envelope.get("actor_user_id") == actor_user_id and payload.get("title") == title
                and payload.get("member_here") is False
                and all(member["user_id"] != actor_user_id for member in payload.get("participants", ())))

    return _drop_first_reply(server, matches, "conference_id")


def drop_first_conference_decline_reply(
        server: Any, *, actor_user_id: str, invitation_ids: list[str] | None = None) -> list[str]:
    def matches(envelope):
        payload = envelope.get("payload", {})
        return (envelope.get("type") == "conference_invitation"
                and not envelope.get("correlation_id", "").startswith("push_")
                and envelope.get("actor_user_id") == actor_user_id
                and payload.get("callee_user_id") == actor_user_id
                and payload.get("state") == "declined" and payload.get("detail") == "declined"
                and (invitation_ids is None or payload.get("invitation_id") in invitation_ids))

    return _drop_first_reply(server, matches, "invitation_id")


def drop_first_conference_media_state_reply(server: Any, *, title: str, sequence: int = 1) -> list[str]:
    def matches(envelope):
        payload = envelope.get("payload", {})
        return (envelope.get("type") == "conference_state"
                and not envelope.get("correlation_id", "").startswith("push_")
                and envelope.get("actor_user_id") == "u_alice" and payload.get("title") == title
                and any(member["user_id"] == "u_alice" and member.get("media_sequence") == sequence
                        and member.get("muted") is True for member in payload.get("participants", ())))

    return _drop_first_reply(server, matches, "conference_id")


def defer_first_conference_reply(server: Any, *, title: str, delay_seconds: float = 1.5) -> list[str]:
    """Delay one real join ACK while allowing later pushes and requests through."""
    deferred: list[str] = []
    lock = threading.Lock()
    original = server.RequestHandlerClass

    class ReplyStream:
        def __init__(self, stream: Any) -> None:
            self.stream = stream

        def write(self, data: bytes) -> int:
            envelope = json.loads(data)
            payload = envelope.get("payload", {})
            with lock:
                if (not deferred and envelope.get("type") == "conference_state"
                        and envelope.get("actor_user_id") == "u_alice"
                        and not envelope.get("correlation_id", "").startswith("push_")
                        and payload.get("title") == title and payload.get("participants")):
                    deferred.append(payload["conference_id"])

                    def deliver() -> None:
                        try:
                            with lock:
                                self.stream.write(data)
                                self.stream.flush()
                        except (OSError, ValueError):
                            # A cancelled owned test may already have closed its socket.
                            pass

                    timer = threading.Timer(delay_seconds, deliver)
                    timer.daemon = True
                    timer.start()
                    return len(data)
                return self.stream.write(data)

        def __getattr__(self, name: str) -> Any:
            return getattr(self.stream, name)

    class Handler(original):
        def setup(self) -> None:
            super().setup()
            self.wfile = ReplyStream(self.wfile)

    server.RequestHandlerClass = Handler
    return deferred

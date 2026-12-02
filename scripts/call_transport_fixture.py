"""Drop one committed phone-call reply on an owned test server."""
from __future__ import annotations

import json
import threading
from typing import Any


def drop_first_call_reply(server: Any, *, state: str = "ringing") -> list[str]:
    dropped: list[str] = []
    lock = threading.Lock()
    original = server.RequestHandlerClass

    class ReplyStream:
        def __init__(self, stream: Any) -> None:
            self.stream = stream

        def write(self, data: bytes) -> int:
            envelope = json.loads(data)
            payload = envelope.get("payload", {})
            if (envelope.get("type") == "call_state"
                    and not envelope.get("correlation_id", "").startswith("push_")
                    and payload.get("state") == state
                    and payload.get("owned_here") and payload.get("request_id")
                    and payload.get("caller_user_id") == "u_alice"):
                with lock:
                    if not dropped:
                        dropped.append(payload["call_id"])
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

"""Drop one committed phone-call reply on an owned test server."""
from __future__ import annotations

import json
import threading
from typing import Any


def drop_first_call_reply(server: Any) -> list[str]:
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
                    and payload.get("state") == "ringing"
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

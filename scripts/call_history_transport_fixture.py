"""Drop one owned successful reply after the service has committed deletion."""
from __future__ import annotations

import json
import threading


def drop_first_call_history_reply(server, *, removed_count: int = 110) -> threading.Event:
    dropped = threading.Event()
    original = server.RequestHandlerClass

    class Stream:
        def __init__(self, stream):
            self.stream = stream

        def write(self, frame):
            message = json.loads(frame)
            body = message.get("payload", {})
            if (not dropped.is_set() and message.get("type") == "call_history_changed"
                    and not message.get("correlation_id", "").startswith("push_")
                    and body.get("request_id")
                    and len(body.get("removed_call_ids", [])) == removed_count):
                dropped.set()
                return len(frame)
            return self.stream.write(frame)

        def __getattr__(self, name):
            return getattr(self.stream, name)

    class Handler(original):
        def setup(self):
            super().setup()
            self.wfile = Stream(self.wfile)

    server.RequestHandlerClass = Handler
    return dropped

from __future__ import annotations

import threading
from typing import Any, Callable


Writer = Callable[[dict[str, Any]], None]


class ConnectionRegistry:
    """Tracks which session_id maps to which live control-plane connection.

    Lets the dispatcher push unsolicited envelopes (message_deliver fan-out,
    presence updates, etc.) onto a specific session's socket. Writers are
    per-connection callables owned by the handler; the handler is responsible
    for ordering concurrent frames and bounding pending output per connection.
    """

    def __init__(self) -> None:
        self._lock = threading.Lock()
        self._writers: dict[str, Writer] = {}

    def register(self, session_id: str, writer: Writer) -> None:
        if not session_id:
            return
        with self._lock:
            self._writers[session_id] = writer

    def unregister(self, session_id: str, writer: Writer | None = None) -> None:
        """Release a writer's route, or unconditionally revoke with no owner.

        A superseded connection must not remove its replacement on close or
        failed delivery. Compare the callable by identity under the same lock.
        """
        if not session_id:
            return
        with self._lock:
            if writer is None or self._writers.get(session_id) is writer:
                self._writers.pop(session_id, None)

    def push(self, session_id: str, message: dict[str, Any]) -> bool:
        with self._lock:
            writer = self._writers.get(session_id)
        if writer is None:
            return False
        try:
            writer(message)
            return True
        except Exception:
            self.unregister(session_id, writer)
            return False

    def active_sessions(self) -> list[str]:
        with self._lock:
            return list(self._writers.keys())

    def detach(self, session_id: str) -> Writer | None:
        with self._lock:
            return self._writers.pop(session_id, None)

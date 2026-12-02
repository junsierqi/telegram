"""Bounded, ordered writes owned by one control-plane connection."""
from __future__ import annotations

from collections import deque
import threading
from typing import Callable


MAX_PENDING_BYTES = 1024 * 1024
MAX_FRAME_BYTES = 64 * 1024 * 1024
MAX_PENDING_FRAMES = 1024


class OutboundQueue:
    def __init__(self, write: Callable[[bytes], None], abort: Callable[[], None], *,
                 max_pending_bytes: int = MAX_PENDING_BYTES,
                 max_frame_bytes: int = MAX_FRAME_BYTES,
                 max_pending_frames: int = MAX_PENDING_FRAMES) -> None:
        if min(max_pending_bytes, max_frame_bytes, max_pending_frames) <= 0:
            raise ValueError("Outbound queue limits must be positive.")
        self._write = write
        self._abort = abort
        self._byte_limit = max_pending_bytes
        self._frame_limit = max_frame_bytes
        self._count_limit = max_pending_frames
        self._condition = threading.Condition()
        self._frames: deque[bytes] = deque()
        self._pending_bytes = 0
        self._pending_count = 0
        self._oversized_bytes = 0
        self._closed = False
        self._failed = False
        self._aborted = False
        self._thread = threading.Thread(target=self._run, name="control-plane-writer", daemon=True)
        self._thread.start()

    @property
    def failed(self) -> bool:
        with self._condition:
            return self._failed

    def submit(self, frame: bytes) -> None:
        if not isinstance(frame, bytes) or not frame:
            raise ValueError("Choose a nonempty encoded control-plane frame.")
        rejected = False
        with self._condition:
            if self._closed:
                raise ConnectionError("The control-plane writer is closed.")
            size = len(frame)
            normal_bytes = self._pending_bytes - self._oversized_bytes
            fits = (
                self._pending_count < self._count_limit
                and size <= self._frame_limit
                and ((size <= self._byte_limit and normal_bytes + size <= self._byte_limit)
                     or (size > self._byte_limit and not self._oversized_bytes))
            )
            if not fits:
                self._failed = True
                self._closed = True
                self._discard_pending()
                rejected = True
            else:
                self._frames.append(frame)
                self._pending_bytes += size
                self._pending_count += 1
                if size > self._byte_limit:
                    self._oversized_bytes = size
            self._condition.notify_all()
        if rejected:
            self._abort_once()
            raise ConnectionError("The control-plane recipient cannot accept more queued data.")

    def _discard_pending(self) -> None:
        while self._frames:
            frame = self._frames.popleft()
            self._pending_bytes -= len(frame)
            self._pending_count -= 1
            if len(frame) > self._byte_limit:
                self._oversized_bytes = 0

    def _abort_once(self) -> None:
        with self._condition:
            if self._aborted:
                return
            self._aborted = True
        self._abort()

    def _run(self) -> None:
        while True:
            with self._condition:
                self._condition.wait_for(lambda: self._frames or self._closed)
                if not self._frames:
                    return
                frame = self._frames.popleft()
            try:
                self._write(frame)
            except Exception:
                with self._condition:
                    self._failed = True
                    self._closed = True
                    self._discard_pending()
                    self._condition.notify_all()
                self._abort_once()
                return
            finally:
                with self._condition:
                    self._pending_bytes -= len(frame)
                    self._pending_count -= 1
                    if len(frame) > self._byte_limit:
                        self._oversized_bytes = 0
                    self._condition.notify_all()

    def close(self, *, drain: bool = True) -> None:
        with self._condition:
            self._closed = True
            if not drain:
                self._discard_pending()
            self._condition.notify_all()
        if not drain:
            self._abort_once()
        if self._thread is threading.current_thread():
            return
        self._thread.join(1)
        if self._thread.is_alive():
            self._abort_once()
            self._thread.join(1)

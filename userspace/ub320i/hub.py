# SPDX-License-Identifier: GPL-2.0-or-later
"""Fan-out of TS blocks to HTTP clients; a client that cannot keep up is dropped."""
from __future__ import annotations

import queue
import threading


class Hub:
    def __init__(self, depth: int = 1024):
        self._lock = threading.Lock()
        self._clients: set = set()
        self._depth = depth

    def subscribe(self) -> "queue.Queue[bytes | None]":
        q: "queue.Queue[bytes | None]" = queue.Queue(maxsize=self._depth)
        q.slow = False  # type: ignore[attr-defined]
        with self._lock:
            self._clients.add(q)
        return q

    def unsubscribe(self, q) -> None:
        with self._lock:
            self._clients.discard(q)

    def publish(self, block: bytes) -> None:
        with self._lock:
            clients = list(self._clients)
        for q in clients:
            try:
                q.put_nowait(block)
            except queue.Full:
                q.slow = True
                self.unsubscribe(q)

    def close_all(self) -> None:
        """End every client's stream (it receives None, then EOF)."""
        with self._lock:
            clients = list(self._clients)
            self._clients.clear()
        for q in clients:
            try:
                q.put_nowait(None)
            except queue.Full:
                q.slow = True

    @property
    def clients(self) -> int:
        with self._lock:
            return len(self._clients)

# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

import asyncio
import io
import math
import time
from collections import OrderedDict
from typing import Any, Generic, Iterable, Optional, TypeVar

K = TypeVar("K")
V = TypeVar("V")


class TTLCache(Generic[K, V]):
    """Bounded cache with expiry measured from each write and oldest-write eviction."""

    def __init__(self, capacity: int) -> None:
        self.capacity = capacity
        self._entries: OrderedDict[K, tuple[float, V]] = OrderedDict()

    def entry(self, key: K) -> Optional[tuple[float, V]]:
        return self._entries.get(key)

    def get(self, key: K, max_age: float) -> Optional[V]:
        hit = self.entry(key)
        if hit is not None and time.time() - hit[0] < max_age:
            return hit[1]
        return None

    def put(self, key: K, value: V, stored_at: Optional[float] = None) -> None:
        self._entries[key] = (time.time() if stored_at is None else stored_at, value)
        self._entries.move_to_end(key)
        if len(self._entries) > self.capacity:
            self._entries.popitem(last=False)


class SingleFlightCache(Generic[V]):
    """Single-value TTL cache with a lazy asyncio.Lock (safe to instantiate outside a running loop)."""

    def __init__(self) -> None:
        self.value: Optional[V] = None
        self.ts: float = 0.0
        self._lock: Optional[asyncio.Lock] = None

    @property
    def lock(self) -> asyncio.Lock:
        if self._lock is None:
            self._lock = asyncio.Lock()
        return self._lock

    def fresh(self, ttl: float, now: Optional[float] = None) -> Optional[V]:
        t = time.time() if now is None else now
        if self.value is not None and (t - self.ts) < ttl:
            return self.value
        return None

    def store(self, value: V, now: Optional[float] = None) -> V:
        self.value = value
        self.ts = time.time() if now is None else now
        return value

    def invalidate(self) -> None:
        self.ts = 0.0


class LazyHttpClient:
    def __init__(self, **options: Any) -> None:
        self._options = options
        self._client: Any = None

    def __call__(self) -> Any:
        if self._client is None:
            import httpx

            options = dict(self._options)
            if "transport" not in options:
                # IPv4 only: every backend is on the IPv4 LAN or has an A record, and a host with an IPv6 route but
                # broken IPv6 egress (the Home Assistant VM) otherwise stalls on AAAA addresses until timeout.
                # A custom transport ignores the client's `verify`, so it moves onto the transport.
                options["transport"] = httpx.AsyncHTTPTransport(
                    verify=options.pop("verify", True), local_address="0.0.0.0"
                )
            self._client = httpx.AsyncClient(**options)
        return self._client

    async def aclose(self) -> None:
        client, self._client = self._client, None
        if client is not None:
            await client.aclose()


def encode_baseline_jpeg(image: Any, quality: int) -> bytes:
    output = io.BytesIO()
    image.save(output, format="JPEG", quality=quality, optimize=True, progressive=False)
    return output.getvalue()


def truncate(text: str, length: int) -> str:
    return text if len(text) <= length else text[: length - 1] + "…"


def compact_text(value: Any, length: int) -> str:
    """Collapse whitespace and truncate with an ellipsis."""
    return truncate(" ".join(str(value or "").split()), length)


def parse_hhmm(raw: str) -> Optional[int]:
    """Parse 'HH:MM' -> minutes since midnight, or None if invalid."""
    parts = raw.strip().split(":")
    if len(parts) != 2:
        return None
    try:
        hour, minute = int(parts[0]), int(parts[1])
    except ValueError:
        return None
    if not (0 <= hour <= 23 and 0 <= minute <= 59):
        return None
    return hour * 60 + minute


def in_time_window(
    cur_minutes: int,
    start_hhmm: str,
    end_hhmm: str,
    *,
    inclusive_end: bool = False,
    invalid_default: bool = False,
) -> bool:
    """Return True if cur_minutes is inside [start, end) (or [start, end]), supporting overnight spans."""
    start = parse_hhmm(start_hhmm)
    end = parse_hhmm(end_hhmm)
    if start is None or end is None:
        return invalid_default
    if start == end:
        return True
    if start < end:
        return start <= cur_minutes <= end if inclusive_end else start <= cur_minutes < end
    return (cur_minutes >= start or cur_minutes <= end) if inclusive_end else (cur_minutes >= start or cur_minutes < end)


def to_float(value: Any) -> Optional[float]:
    try:
        number = float(value)
    except (TypeError, ValueError, OverflowError):
        return None
    return number if math.isfinite(number) else None


def average_drive_temperature(values: Iterable[Any]) -> Optional[float]:
    readings = [number for value in values if (number := to_float(value)) is not None and 1.0 <= number <= 100.0]
    return round(sum(readings) / len(readings), 1) if readings else None

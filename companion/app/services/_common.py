# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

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


def to_float(value: Any) -> Optional[float]:
    try:
        number = float(value)
    except (TypeError, ValueError, OverflowError):
        return None
    return number if math.isfinite(number) else None


def average_drive_temperature(values: Iterable[Any]) -> Optional[float]:
    readings = [number for value in values if (number := to_float(value)) is not None and 1.0 <= number <= 100.0]
    return round(sum(readings) / len(readings), 1) if readings else None

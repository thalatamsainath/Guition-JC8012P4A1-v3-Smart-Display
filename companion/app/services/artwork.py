# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

"""Album art proxy: fetch a media player's picture from Home Assistant and re-encode it for the panel.

Music Assistant artwork can be large, progressive JPEG, PNG or WebP. The panel's JPEG decoder handles none
of those well and blocks its UI loop while trying, so the companion converts every cover to a small,
baseline JPEG of the exact size the panel draws.
"""
from __future__ import annotations

import asyncio
import io
from typing import Optional
from urllib.parse import urlsplit

from app.config import Settings
from app.services._common import LazyHttpClient, TTLCache, encode_baseline_jpeg

MAX_CACHE_ENTRIES = 32
MAX_ART_BYTES = 10 * 1024 * 1024  # 10 MiB


def resolve_art_url(src: str, ha_base_url: str) -> Optional[str]:
    """Turn an HA entity_picture into an absolute URL, only ever on the HA host (no open proxy).

    Any port on that host is allowed: Music Assistant serves covers from its own server on the same
    machine (e.g. :8095/imageproxy/...), not through Home Assistant's port.
    """
    src = (src or "").strip()
    if not src:
        return None
    base = ha_base_url.rstrip("/")
    if src.startswith("/"):
        return base + src
    parts, base_parts = urlsplit(src), urlsplit(base)
    if parts.scheme in ("http", "https") and parts.hostname and parts.hostname == base_parts.hostname:
        return src
    return None


def encode_cover(data: bytes, size: int) -> bytes:
    from PIL import Image, ImageOps

    img = Image.open(io.BytesIO(data))
    img = img.convert("RGB")
    img = ImageOps.fit(img, (size, size), method=Image.Resampling.BILINEAR)
    return encode_baseline_jpeg(img, quality=85)


class ArtworkProxy:
    def __init__(self, settings: Settings) -> None:
        self.settings = settings
        self._cache = TTLCache[tuple[str, int], bytes](MAX_CACHE_ENTRIES)
        # Keep redirects disabled for the artwork host allowlist.
        self._http = LazyHttpClient(timeout=6.0, follow_redirects=False)

    async def aclose(self) -> None:
        await self._http.aclose()

    async def get_cover_jpeg(self, src: str, size: int = 460) -> Optional[bytes]:
        url = resolve_art_url(src, self.settings.ha_base_url)
        if url is None:
            return None
        key = (url, size)
        hit = self._cache.get(key, max_age=600)
        if hit is not None:
            return hit

        async with self._http().stream("GET", url) as resp:
            resp.raise_for_status()
            cl = resp.headers.get("content-length")
            if cl is not None:
                try:
                    if int(cl) > MAX_ART_BYTES:
                        raise ValueError("artwork_too_large")
                except ValueError as exc:
                    if str(exc) == "artwork_too_large":
                        raise
            chunks = bytearray()
            async for chunk in resp.aiter_bytes():
                if len(chunks) + len(chunk) > MAX_ART_BYTES:
                    raise ValueError("artwork_too_large")
                chunks.extend(chunk)
            raw = bytes(chunks)
        jpeg = await asyncio.to_thread(encode_cover, raw, size)
        self._cache.put(key, jpeg)
        return jpeg

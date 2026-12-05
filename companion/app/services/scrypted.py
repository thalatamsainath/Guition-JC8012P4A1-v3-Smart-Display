# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

import asyncio
import io
import time
from typing import Optional

from app.config import Settings
from app.services._common import LazyHttpClient, TTLCache, encode_baseline_jpeg


# Matches the panel's inset surface (ui_inset 0xF2EEE7) so padding blends into the card.
PAD_COLOR = (242, 238, 231)
MAX_CACHE_ENTRIES = 16


def fit_frame(img, width: int, height: int, mode: str = "contain"):
    """Resize a camera frame to width x height.

    contain: keep the whole frame and pad the leftover space (nothing is cut off).
    cover:   fill the box and crop whatever overflows.
    """
    from PIL import Image, ImageOps

    if mode == "cover":
        return ImageOps.fit(img, (width, height), method=Image.Resampling.BILINEAR)
    return ImageOps.pad(img, (width, height), method=Image.Resampling.BILINEAR, color=PAD_COLOR)


def _encode_snapshot(raw: bytes, width: int, height: int, mode: str) -> bytes:
    from PIL import Image

    img = Image.open(io.BytesIO(raw)).convert("RGB")
    fitted = fit_frame(img, width, height, mode)
    return encode_baseline_jpeg(fitted, quality=80)


class ScryptedProxy:
    def __init__(self, settings: Settings) -> None:
        self.settings = settings
        self._cache = TTLCache[str, bytes](MAX_CACHE_ENTRIES)
        self._http = LazyHttpClient(verify=settings.scrypted_verify_tls, timeout=4.0)

    async def aclose(self) -> None:
        await self._http.aclose()

    def list_cameras(self) -> list[str]:
        return sorted(self.settings.scrypted_cameras.keys())

    async def get_snapshot_jpeg(
        self,
        camera_name: str,
        max_age_s: float = 0.8,
        width: Optional[int] = None,
        height: Optional[int] = None,
    ) -> Optional[bytes]:
        url = self.settings.scrypted_cameras.get(camera_name)
        if not url:
            return None

        width = width or self.settings.camera_target_width
        height = height or self.settings.camera_target_height
        cache_key = f"{camera_name}@{width}x{height}"
        now = time.time()
        cached = self._cache.get(cache_key, max_age_s)
        if cached is not None:
            return cached

        headers = {}
        if self.settings.scrypted_bearer_token:
            headers["Authorization"] = f"Bearer {self.settings.scrypted_bearer_token}"

        resp = await self._http().get(url, headers=headers)
        resp.raise_for_status()
        data = await asyncio.to_thread(_encode_snapshot, resp.content, width, height, self.settings.camera_fit_mode)
        self._cache.put(cache_key, data, stored_at=now)
        return data

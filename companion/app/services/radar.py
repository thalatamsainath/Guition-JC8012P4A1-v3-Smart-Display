# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

import asyncio
import io
import logging
import math
import time
from dataclasses import dataclass
from datetime import datetime, timezone
from typing import Any, Dict, List, Optional, Sequence, Tuple
from urllib.parse import urlencode
from zoneinfo import ZoneInfo

from app.config import Settings
from app.services._common import LazyHttpClient, encode_baseline_jpeg

LOGGER = logging.getLogger(__name__)

RAINVIEWER_MAPS_API = "https://api.rainviewer.com/public/weather-maps.json"
# CARTO raster tiles need a key since September 2026 (free for non-commercial use); keyless tiles are watermarked.
BASEMAP_URL = "https://basemaps.cartocdn.com/rastertiles/{style}/{z}/{x}/{y}.png"
# RainViewer's public API caps zoom at 7 and restricts color schemes to Universal Blue (2).
RAINVIEWER_MAX_ZOOM = 7
RAINVIEWER_COLOR_SCHEME = 2
INCOMPLETE_CACHE_SECONDS = 30.0

Rgba = Tuple[int, int, int, int]
Tile = Tuple[int, int, bytes]
Stops = Sequence[Tuple[float, Rgba]]


@dataclass(frozen=True)
class RadarTheme:
    base_style: str  # CARTO map without labels, under the rain
    label_style: str  # CARTO labels only, drawn over the rain so town names stay readable
    background: Rgba
    rain: Stops  # intensity 0..1 -> colour
    badge_fill: Rgba
    badge_text: Rgba
    credit_text: Rgba
    marker_ring: Rgba
    marker_dot: Rgba


# Light rain: soft sky blue, getting deeper with intensity, then violet, amber and red for the heaviest cells.
THEMES: Dict[str, RadarTheme] = {
    "light": RadarTheme(
        base_style="light_nolabels",
        label_style="light_only_labels",
        background=(244, 244, 242, 255),
        rain=((0.0, (125, 190, 255, 110)), (0.30, (59, 140, 246, 200)), (0.55, (29, 78, 216, 230)),
              (0.75, (124, 58, 237, 240)), (0.88, (245, 158, 11, 250)), (1.0, (220, 38, 38, 255))),
        badge_fill=(253, 252, 248, 235),
        badge_text=(41, 37, 36, 255),
        credit_text=(87, 83, 78, 255),
        marker_ring=(239, 68, 68, 255),
        marker_dot=(41, 37, 36, 255),
    ),
    "dark": RadarTheme(
        base_style="dark_nolabels",
        label_style="dark_only_labels",
        background=(18, 18, 20, 255),
        rain=((0.0, (96, 165, 250, 110)), (0.30, (59, 130, 246, 205)), (0.55, (99, 102, 241, 230)),
              (0.75, (168, 85, 247, 240)), (0.88, (250, 204, 21, 250)), (1.0, (248, 113, 113, 255))),
        badge_fill=(38, 37, 40, 235),
        badge_text=(236, 234, 230, 255),
        credit_text=(190, 186, 180, 255),
        marker_ring=(248, 113, 113, 255),
        marker_dot=(236, 234, 230, 255),
    ),
}


def basemap_url(z: int, x: int, y: int, key: str = "", style: str = "light_all") -> str:
    url = BASEMAP_URL.format(style=style, z=z, x=x, y=y)
    return f"{url}?{urlencode({'key': key})}" if key else url


def latlon_to_tile_float(lat: float, lon: float, zoom: int) -> Tuple[float, float]:
    """Convert WGS84 lat/lon to fractional Slippy Map tile coordinates."""
    lat_rad = math.radians(lat)
    n = 2.0**zoom
    xtile = (lon + 180.0) / 360.0 * n
    ytile = (1.0 - math.asinh(math.tan(lat_rad)) / math.pi) / 2.0 * n
    return xtile, ytile


def rain_intensity(pixel: Rgba) -> Optional[float]:
    """Map a Universal Blue pixel to 0..1 (None when transparent).

    The scheme draws drizzle and light rain as translucent tan (alpha 20..190), moderate rain as opaque blues getting
    darker, and heavy rain as yellow through red.
    """
    r, g, b, a = pixel
    if a == 0:
        return None
    if a < 255:
        return 0.30 * max(0.0, min(1.0, (a - 20) / 170))
    if r >= 250 and g >= 250 and b >= 250:
        return 1.0
    if r >= 250 and b < 60:
        return 0.78 + 0.22 * (1 - g / 255)
    lum = 0.3 * r + 0.59 * g + 0.11 * b
    return 0.30 + 0.48 * max(0.0, min(1.0, (205 - lum) / 145))


def ramp(stops: Stops, t: float) -> Rgba:
    for (t0, c0), (t1, c1) in zip(stops, stops[1:]):
        if t <= t1:
            k = 0.0 if t1 == t0 else (t - t0) / (t1 - t0)
            return tuple(round(a + (b - a) * k) for a, b in zip(c0, c1))  # type: ignore[return-value]
    return stops[-1][1]


def _recolour_rain(tile: Any, stops: Stops) -> Any:
    """Repaint a Universal Blue tile with the theme's ramp (the tile has a handful of distinct colours)."""
    from PIL import Image

    src = tile.load()
    out = Image.new("RGBA", tile.size)
    dst = out.load()
    lut: Dict[Rgba, Rgba] = {}
    bbox = tile.getchannel("A").getbbox()
    if not bbox:
        return out
    left, top, right, bottom = bbox
    for y in range(top, bottom):
        for x in range(left, right):
            p = src[x, y]
            if p[3] == 0:
                continue
            c = lut.get(p)
            if c is None:
                t = rain_intensity(p)
                c = lut[p] = ramp(stops, t) if t is not None else (0, 0, 0, 0)
            dst[x, y] = c
    return out


def _paste_tiles(canvas: Any, tiles: List[Tile], label: str, transform: Any = None) -> None:
    from PIL import Image

    for ox, oy, raw in tiles:
        try:
            tile = Image.open(io.BytesIO(raw)).convert("RGBA")
            if transform is not None:
                tile = transform(tile)
            canvas.alpha_composite(tile, (ox, oy))
        except Exception as exc:
            LOGGER.warning("%s tile decode failed: %s", label, exc)


def _compose_radar_image(
    base_tiles: Sequence[Tile],
    radar_tiles: Sequence[Tile],
    xf: float,
    yf: float,
    cx: int,
    cy: int,
    width: int,
    height: int,
    radar_ts: int,
    tz_name: str,
    label_tiles: Sequence[Tile] = (),
    theme: str = "light",
) -> Any:
    """Composite the 3x3 basemap, coloured rain overlay, labels and badges into an RGB Pillow image."""
    from PIL import Image, ImageDraw

    th = THEMES[theme]
    canvas = Image.new("RGBA", (256 * 3, 256 * 3), th.background)
    _paste_tiles(canvas, list(base_tiles), "Basemap")
    _paste_tiles(canvas, list(radar_tiles), "Radar", lambda t: _recolour_rain(t, th.rain))
    _paste_tiles(canvas, list(label_tiles), "Label")

    # Center crop around exact home lat/lon
    px = int((1 + (xf - cx)) * 256)
    py = int((1 + (yf - cy)) * 256)
    left = max(0, min(canvas.width - width, px - width // 2))
    top = max(0, min(canvas.height - height, py - height // 2))
    cropped = canvas.crop((left, top, left + width, top + height))

    # Home marker, timestamp badge and the attribution CARTO's free basemap terms require.
    draw = ImageDraw.Draw(cropped)
    mx, my = px - left, py - top
    draw.ellipse((mx - 7, my - 7, mx + 7, my + 7), outline=th.marker_ring, width=3)
    draw.ellipse((mx - 3, my - 3, mx + 3, my + 3), fill=th.marker_dot)

    tz = ZoneInfo(tz_name)
    stamp = datetime.fromtimestamp(radar_ts, tz=timezone.utc).astimezone(tz).strftime("Radar %H:%M")
    draw.rounded_rectangle((12, height - 36, 124, height - 10), radius=13, fill=th.badge_fill)
    draw.text((24, height - 29), stamp, fill=th.badge_text)
    credit = "© OpenStreetMap contributors © CARTO"
    cl, ct, cr, cb = draw.textbbox((0, 0), credit)
    cw, ch = cr - cl, cb - ct
    draw.rounded_rectangle((width - cw - 36, height - 36, width - 12, height - 10), radius=13, fill=th.badge_fill)
    draw.text((width - cw - 24, height - 23 - ch // 2 - ct), credit, fill=th.credit_text)

    return cropped.convert("RGB")


def _encode_png(image: Any) -> bytes:
    png_buf = io.BytesIO()
    image.save(png_buf, format="PNG", compress_level=3)
    return png_buf.getvalue()


def _compose_radar(
    base_tiles: Sequence[Tile],
    radar_tiles: Sequence[Tile],
    xf: float,
    yf: float,
    cx: int,
    cy: int,
    width: int,
    height: int,
    radar_ts: int,
    tz_name: str,
    label_tiles: Sequence[Tile] = (),
    theme: str = "light",
) -> Tuple[bytes, bytes]:
    rgb = _compose_radar_image(base_tiles, radar_tiles, xf, yf, cx, cy, width, height, radar_ts, tz_name, label_tiles, theme)
    return _encode_png(rgb), encode_baseline_jpeg(rgb, quality=88)


def _compose_radar_jpeg(
    base_tiles: Sequence[Tile],
    radar_tiles: Sequence[Tile],
    xf: float,
    yf: float,
    cx: int,
    cy: int,
    width: int,
    height: int,
    radar_ts: int,
    tz_name: str,
    label_tiles: Sequence[Tile] = (),
    theme: str = "light",
) -> Tuple[Any, bytes]:
    rgb = _compose_radar_image(base_tiles, radar_tiles, xf, yf, cx, cy, width, height, radar_ts, tz_name, label_tiles, theme)
    return rgb, encode_baseline_jpeg(rgb, quality=88)


@dataclass
class _Render:
    image: Any
    jpeg: bytes
    ts: float
    ttl: float
    png: Optional[bytes] = None


class RadarRenderer:
    def __init__(self, settings: Settings) -> None:
        self.settings = settings
        self._renders: Dict[str, _Render] = {}
        # Basemap and label tiles barely change, so they are fetched once (keyed by URL) rather than every refresh.
        self._base_tiles: Dict[str, bytes] = {}
        self._lock: Optional[asyncio.Lock] = None
        self._http = LazyHttpClient(timeout=6.0, headers={"User-Agent": "guition-homelab-hub/1.0"})

    async def aclose(self) -> None:
        await self._http.aclose()

    def _cache_fresh(self, theme: str, now: float) -> bool:
        r = self._renders.get(theme)
        return r is not None and (now - r.ts) < r.ttl

    async def _fetch_tile(self, client: Any, url: str, ox: int, oy: int, label: str) -> Optional[Tile]:
        try:
            resp = await client.get(url)
            if resp.status_code == 200:
                return (ox, oy, resp.content)
            LOGGER.warning("%s HTTP %d", label, resp.status_code)
        except Exception as exc:
            # Not the exception text: httpx errors include the URL, which can carry the basemap key.
            LOGGER.warning("%s failed: %s", label, type(exc).__name__)
        return None

    async def _fetch_base_tile(self, client: Any, url: str, ox: int, oy: int, label: str) -> Optional[Tile]:
        cached = self._base_tiles.get(url)
        if cached is not None:
            return (ox, oy, cached)
        tile = await self._fetch_tile(client, url, ox, oy, label)
        if tile is not None:
            self._base_tiles[url] = tile[2]
        return tile

    async def _refresh(self, theme: str, force: bool = False) -> None:
        now = time.time()
        if not force and self._cache_fresh(theme, now):
            return

        if self._lock is None:
            self._lock = asyncio.Lock()
        async with self._lock:
            now = time.time()
            if not force and self._cache_fresh(theme, now):
                return

            th = THEMES[theme]
            key = self.settings.radar_basemap_key
            z = max(1, min(self.settings.radar_zoom, RAINVIEWER_MAX_ZOOM))
            xf, yf = latlon_to_tile_float(self.settings.radar_lat, self.settings.radar_lon, z)
            cx, cy = int(math.floor(xf)), int(math.floor(yf))

            radar_host = ""
            radar_path = ""
            radar_ts = int(now)

            client = self._http()
            try:
                rv_resp = await client.get(RAINVIEWER_MAPS_API)
                rv_resp.raise_for_status()
                rv = rv_resp.json()
                radar_host = rv.get("host", "https://tilecache.rainviewer.com")
                past = rv.get("radar", {}).get("past", [])
                if past:
                    radar_path = past[-1]["path"]
                    radar_ts = int(past[-1]["time"])
            except Exception as exc:
                LOGGER.warning("RainViewer metadata fetch failed: %s", exc)
                radar_path = ""

            coords = [
                (cx + dx, cy + dy, (dx + 1) * 256, (dy + 1) * 256)
                for dx in (-1, 0, 1)
                for dy in (-1, 0, 1)
            ]
            base_coros = [
                self._fetch_base_tile(client, basemap_url(z, tx, ty, key, th.base_style), ox, oy, f"Basemap tile {z}/{tx}/{ty}")
                for tx, ty, ox, oy in coords
            ]
            label_coros = [
                self._fetch_base_tile(client, basemap_url(z, tx, ty, key, th.label_style), ox, oy, f"Label tile {z}/{tx}/{ty}")
                for tx, ty, ox, oy in coords
            ]
            radar_coros = (
                [
                    self._fetch_tile(
                        client,
                        f"{radar_host}{radar_path}/256/{z}/{tx}/{ty}/{RAINVIEWER_COLOR_SCHEME}/1_1.png",
                        ox,
                        oy,
                        f"Radar tile {z}/{tx}/{ty}",
                    )
                    for tx, ty, ox, oy in coords
                ]
                if radar_path
                else []
            )
            fetched = await asyncio.gather(*base_coros, *label_coros, *radar_coros)
            n = len(coords)
            base_tiles = [t for t in fetched[:n] if t is not None]
            label_tiles = [t for t in fetched[n : 2 * n] if t is not None]
            radar_tiles = [t for t in fetched[2 * n :] if t is not None]

            rgb, jpeg = await asyncio.to_thread(
                _compose_radar_jpeg,
                base_tiles,
                radar_tiles,
                xf,
                yf,
                cx,
                cy,
                self.settings.radar_width,
                self.settings.radar_height,
                radar_ts,
                self.settings.app_timezone,
                label_tiles,
                theme,
            )
            complete = bool(radar_path) and len(base_tiles) == n and len(label_tiles) == n and len(radar_tiles) == n
            ttl = (
                float(self.settings.radar_refresh_seconds)
                if complete
                else min(INCOMPLETE_CACHE_SECONDS, float(self.settings.radar_refresh_seconds))
            )
            self._renders[theme] = _Render(image=rgb, jpeg=jpeg, ts=now, ttl=ttl)
            if not complete:
                LOGGER.warning(
                    "Radar render incomplete (%s: base=%d/%d, labels=%d/%d, radar=%d/%d); caching for %.0fs",
                    theme, len(base_tiles), n, len(label_tiles), n, len(radar_tiles), n, ttl,
                )

    async def render_png(self, force: bool = False, theme: str = "light") -> bytes:
        theme = theme if theme in THEMES else "light"
        await self._refresh(theme, force=force)
        render = self._renders[theme]
        if render.png is None:
            render.png = await asyncio.to_thread(_encode_png, render.image)
        return render.png

    async def render_jpeg(self, force: bool = False, theme: str = "light") -> bytes:
        theme = theme if theme in THEMES else "light"
        await self._refresh(theme, force=force)
        return self._renders[theme].jpeg

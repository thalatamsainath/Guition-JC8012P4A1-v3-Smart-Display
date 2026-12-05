# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

import os
import unittest
from io import BytesIO
from unittest.mock import patch

from app.config import Settings
from app.services.radar import (
    RAINVIEWER_COLOR_SCHEME,
    RAINVIEWER_MAX_ZOOM,
    THEMES,
    _compose_radar,
    basemap_url,
    latlon_to_tile_float,
    rain_intensity,
    ramp,
)


class TestRadarGeometry(unittest.TestCase):
    def test_london_paddington_tile_coords_zoom_8(self) -> None:
        x, y = latlon_to_tile_float(51.5154, -0.1755, 8)
        # London Paddington (51.5154, -0.1755) at zoom 8 -> x=127.875, y=85.117
        self.assertAlmostEqual(x, 127.875, places=2)
        self.assertAlmostEqual(y, 85.117, places=2)

    def test_rainviewer_free_tier_defaults_and_zoom_clamp(self) -> None:
        self.assertEqual(RAINVIEWER_MAX_ZOOM, 7)
        self.assertEqual(RAINVIEWER_COLOR_SCHEME, 2)
        self.assertEqual(Settings().radar_zoom, 7)
        with patch.dict(os.environ, {"RADAR_ZOOM": "9"}, clear=False):
            self.assertEqual(Settings.from_env().radar_zoom, 7)

    def test_basemap_key_is_a_query_parameter(self) -> None:
        self.assertEqual(basemap_url(7, 63, 42), "https://basemaps.cartocdn.com/rastertiles/light_all/7/63/42.png")
        self.assertEqual(basemap_url(7, 63, 42, style="dark_nolabels"), "https://basemaps.cartocdn.com/rastertiles/dark_nolabels/7/63/42.png")
        self.assertEqual(basemap_url(7, 63, 42, "a b&c"), "https://basemaps.cartocdn.com/rastertiles/light_all/7/63/42.png?key=a+b%26c")
        with patch.dict(os.environ, {"RADAR_BASEMAP_KEY": " k1 "}, clear=False):
            self.assertEqual(Settings.from_env().radar_basemap_key, "k1")

    def test_universal_blue_intensity_is_monotonic(self) -> None:
        # Samples of RainViewer's Universal Blue palette, weakest to strongest.
        scale = [(99, 97, 89, 20), (146, 136, 113, 100), (222, 208, 151, 190), (136, 221, 238, 255),
                 (27, 174, 226, 255), (0, 105, 156, 255), (0, 71, 104, 255), (255, 238, 0, 255),
                 (255, 183, 0, 255), (255, 68, 0, 255)]
        values = [rain_intensity(p) for p in scale]
        self.assertIsNone(rain_intensity((0, 0, 0, 0)))
        self.assertEqual(values, sorted(values))
        self.assertAlmostEqual(values[0], 0.0)
        self.assertTrue(all(0.0 <= v <= 1.0 for v in values))

    def test_ramp_endpoints_and_themes(self) -> None:
        for th in THEMES.values():
            self.assertEqual(ramp(th.rain, 0.0), th.rain[0][1])
            self.assertEqual(ramp(th.rain, 1.0), th.rain[-1][1])
            self.assertNotEqual(th.base_style, th.label_style)

    def test_compose_encodes_both_formats_at_panel_size(self) -> None:
        try:
            from PIL import Image
        except ImportError:
            self.skipTest("Pillow not installed")

        rain = Image.new("RGBA", (256, 256))
        rain.paste((0, 105, 156, 255), (0, 0, 256, 256))
        buf = BytesIO()
        rain.save(buf, format="PNG")
        for theme in THEMES:
            png, jpeg = _compose_radar([], [(256, 256, buf.getvalue())], 1.5, 1.5, 1, 1, 544, 460, 0, "Europe/London", [], theme)
            for contents, format_name in ((png, "PNG"), (jpeg, "JPEG")):
                with Image.open(BytesIO(contents)) as image:
                    self.assertEqual((image.format, image.size, image.mode), (format_name, (544, 460), "RGB"))
            # The rain tile is repainted with the theme's ramp, not left in Universal Blue.
            with Image.open(BytesIO(png)) as image:
                self.assertNotEqual(image.getpixel((300, 150)), (0, 105, 156))


if __name__ == "__main__":
    unittest.main()

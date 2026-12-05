# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

import unittest

try:
    from PIL import Image
except ImportError:  # pragma: no cover - Pillow is in the container image
    Image = None

from app.services.scrypted import PAD_COLOR, fit_frame


@unittest.skipIf(Image is None, "Pillow not installed")
class TestFitFrame(unittest.TestCase):
    def setUp(self) -> None:
        # A tall doorbell-style frame: red, 3:4 portrait.
        self.frame = Image.new("RGB", (600, 800), (255, 0, 0))

    def test_contain_keeps_whole_frame_and_pads_sides(self) -> None:
        out = fit_frame(self.frame, 900, 540, "contain")
        self.assertEqual(out.size, (900, 540))
        self.assertEqual(out.getpixel((450, 0)), (255, 0, 0))    # top edge still image
        self.assertEqual(out.getpixel((450, 539)), (255, 0, 0))  # bottom edge still image
        self.assertEqual(out.getpixel((5, 270)), PAD_COLOR)      # side is padding

    def test_cover_fills_box_without_padding(self) -> None:
        out = fit_frame(self.frame, 900, 540, "cover")
        self.assertEqual(out.size, (900, 540))
        self.assertEqual(out.getpixel((5, 270)), (255, 0, 0))

    def test_contain_portrait_box_fills_with_portrait_frame(self) -> None:
        # A 3:4 doorbell frame in the panel's 480x640 portrait box needs no padding.
        out = fit_frame(self.frame, 480, 640, "contain")
        self.assertEqual(out.size, (480, 640))
        self.assertEqual(out.getpixel((2, 320)), (255, 0, 0))
        self.assertEqual(out.getpixel((240, 2)), (255, 0, 0))


if __name__ == "__main__":
    unittest.main()

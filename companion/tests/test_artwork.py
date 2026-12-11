# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

import io
import unittest

from unittest.mock import MagicMock, patch

try:
    from PIL import Image
except ImportError:  # pragma: no cover
    Image = None

from app.config import Settings
from app.services.artwork import ArtworkProxy, MAX_ART_BYTES, encode_cover, resolve_art_url

HA = "http://192.168.1.10"


class TestResolveArtUrl(unittest.TestCase):
    def test_relative_picture_goes_to_ha(self) -> None:
        self.assertEqual(
            resolve_art_url("/api/media_player_proxy/media_player.x?token=abc", HA),
            "http://192.168.1.10/api/media_player_proxy/media_player.x?token=abc",
        )

    def test_absolute_url_on_ha_host_allowed(self) -> None:
        self.assertEqual(resolve_art_url("http://192.168.1.10/a.jpg", HA), "http://192.168.1.10/a.jpg")

    def test_music_assistant_port_on_ha_host_allowed(self) -> None:
        url = "http://192.168.1.10:8095/imageproxy/0b72?size=512"
        self.assertEqual(resolve_art_url(url, HA), url)

    def test_other_hosts_rejected(self) -> None:
        self.assertIsNone(resolve_art_url("http://169.254.169.254/latest", HA))
        self.assertIsNone(resolve_art_url("file:///etc/passwd", HA))
        self.assertIsNone(resolve_art_url("", HA))
        self.assertIsNone(resolve_art_url("http://192.168.1.10.evil.com/x", HA))

    def test_artwork_client_disables_redirects(self) -> None:
        try:
            import httpx  # noqa: F401
        except ImportError:
            self.skipTest("httpx not installed")
        proxy = ArtworkProxy(Settings(ha_base_url=HA))
        self.assertFalse(proxy._http().follow_redirects)


@unittest.skipIf(Image is None, "Pillow not installed")
class TestEncodeCover(unittest.TestCase):
    def test_png_with_alpha_becomes_square_baseline_jpeg(self) -> None:
        src = io.BytesIO()
        Image.new("RGBA", (1200, 900), (10, 200, 30, 128)).save(src, format="PNG")
        out = Image.open(io.BytesIO(encode_cover(src.getvalue(), 460)))
        self.assertEqual(out.format, "JPEG")
        self.assertEqual(out.size, (460, 460))
        self.assertFalse(out.info.get("progressive") or out.info.get("progression"))

    def test_progressive_jpeg_is_reencoded_baseline(self) -> None:
        src = io.BytesIO()
        Image.new("RGB", (1500, 1500), (200, 10, 10)).save(src, format="JPEG", progressive=True)
        out = Image.open(io.BytesIO(encode_cover(src.getvalue(), 460)))
        self.assertEqual(out.size, (460, 460))
        self.assertFalse(out.info.get("progressive") or out.info.get("progression"))


class TestArtworkSizeCap(unittest.IsolatedAsyncioTestCase):
    async def test_oversized_artwork_rejected(self) -> None:
        proxy = ArtworkProxy(Settings(ha_base_url=HA))

        class FakeResp:
            headers: dict[str, str] = {}

            def raise_for_status(self) -> None:
                return None

            async def aiter_bytes(self):
                yield b"x" * (MAX_ART_BYTES + 1)

        class FakeStream:
            async def __aenter__(self) -> FakeResp:
                return FakeResp()

            async def __aexit__(self, *args) -> None:
                return None

        client = MagicMock()
        client.stream.return_value = FakeStream()
        with patch.object(proxy, "_http", return_value=client):
            with self.assertRaises(ValueError) as ctx:
                await proxy.get_cover_jpeg("/api/media_player_proxy/media_player.x?token=abc")
        self.assertEqual(str(ctx.exception), "artwork_too_large")


if __name__ == "__main__":
    unittest.main()

# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

import asyncio
import contextlib
import unittest

from app.config import Settings
from app.services.ha_ws import AuthenticatedWS
from app.services.music import MusicBrowser, find_tab_child, page, simplify_item

ROOT = {
    "title": "Music Assistant",
    "children": [
        {"title": "Artists", "media_content_id": "artists", "media_content_type": "music", "can_expand": True},
        {"title": "Playlists", "media_content_id": "playlists", "media_content_type": "music", "can_expand": True},
        {"title": "Tracks", "media_content_id": "tracks", "media_content_type": "music", "can_expand": True},
    ],
}


class TestMusicBrowse(unittest.TestCase):
    def test_tabs_find_folders(self) -> None:
        self.assertEqual(find_tab_child(ROOT, "playlists")["media_content_id"], "playlists")
        self.assertEqual(find_tab_child(ROOT, "songs")["media_content_id"], "tracks")
        self.assertIsNone(find_tab_child(ROOT, "nope"))

    def test_simplify_item_is_compact(self) -> None:
        row = simplify_item({"title": "  Chill   Mix ", "media_content_id": "library://playlist/5",
                             "media_content_type": "playlist", "media_class": "playlist",
                             "can_expand": True, "can_play": True, "thumbnail": "x"})
        self.assertEqual(row, {"t": "Chill Mix", "s": "", "id": "library://playlist/5",
                               "ty": "playlist", "c": "playlist", "x": True, "p": True})

    def test_track_title_split_into_title_and_artist(self) -> None:
        row = simplify_item({"title": "Coldplay - Adventure of a Lifetime", "media_class": "track"})
        self.assertEqual((row["t"], row["s"]), ("Adventure of a Lifetime", "Coldplay"))
        row = simplify_item({"title": "AC/DC - Back In Black - Remastered", "media_class": "track"})
        self.assertEqual((row["t"], row["s"]), ("Back In Black - Remastered", "AC/DC"))

    def test_long_titles_truncated(self) -> None:
        row = simplify_item({"title": "x" * 200})
        self.assertEqual(len(row["t"]), 60)
        self.assertTrue(row["t"].endswith("…"))

    def test_page_slices_and_reports_total(self) -> None:
        node = {"title": "Tracks", "media_content_id": "tracks", "children": [{"title": f"Song {i}"} for i in range(17)]}
        p = page(node, 14, 7)
        self.assertEqual(p["total"], 17)
        self.assertEqual(p["offset"], 14)
        self.assertEqual([i["t"] for i in p["items"]], ["Song 14", "Song 15", "Song 16"])


class TestMusicWebsocket(unittest.IsolatedAsyncioTestCase):
    async def test_ws_call_times_out_on_stalled_server(self) -> None:
        class StalledWS:
            async def send(self, _data: str) -> None:
                return None

            async def recv(self) -> str:
                await asyncio.sleep(5)
                return "{}"

        sess = AuthenticatedWS(StalledWS(), timeout=0.05)
        with self.assertRaises(asyncio.TimeoutError):
            await sess.call({"type": "ping"})

    async def test_cold_tab_browse_reuses_single_ws_session(self) -> None:
        sessions_opened = 0
        calls: list[dict] = []

        class FakeSession:
            async def call(self, message: dict):
                calls.append(message)
                if "media_content_id" not in message:
                    return ROOT
                return {"title": "Playlists", "media_content_id": "playlists", "children": []}

        class FakeWS:
            @contextlib.asynccontextmanager
            async def session(self):
                nonlocal sessions_opened
                sessions_opened += 1
                yield FakeSession()

        browser = MusicBrowser(Settings(ha_token="tok", music_browse_entity="media_player.x"))
        browser._ws = lambda: FakeWS()  # type: ignore[method-assign,return-value]
        res = await browser.browse(tab="playlists")
        self.assertEqual(sessions_opened, 1)
        self.assertEqual(len(calls), 2)
        self.assertEqual(res["title"], "Playlists")


if __name__ == "__main__":
    unittest.main()

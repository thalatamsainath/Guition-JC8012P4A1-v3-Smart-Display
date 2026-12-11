# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

import asyncio
import contextlib
import unittest

from app.config import Settings
from app.services.ha_ws import AuthenticatedWS
from datetime import datetime, timezone

from app.services.music import (MusicBrowser, find_tab_child, now_playing, page, pick_players, simplify_item,
                                track_ids)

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


class TestPlayersAndNow(unittest.TestCase):
    def test_pick_players_hides_offline_and_stale_duplicates(self) -> None:
        reg = [{"entity_id": f"media_player.{n}", "platform": "music_assistant"} for n in ("av_receiver", "kd", "kd_old", "mac", "tv")]
        reg.append({"entity_id": "media_player.cast", "platform": "cast"})
        states = [
            {"entity_id": "media_player.av_receiver", "state": "idle", "attributes": {"friendly_name": "AV receiver", "mass_player_type": "player"}},
            {"entity_id": "media_player.kd_old", "state": "idle", "attributes": {"friendly_name": "Kitchen display"}},
            {"entity_id": "media_player.kd", "state": "idle", "attributes": {"friendly_name": "Kitchen display", "mass_player_type": "player"}},
            {"entity_id": "media_player.mac", "state": "unavailable", "attributes": {"friendly_name": "Mac"}},
            {"entity_id": "media_player.tv", "state": "playing", "attributes": {"friendly_name": "65\" OLED", "media_title": "Song", "mass_player_type": "player"}},
            {"entity_id": "media_player.cast", "state": "idle", "attributes": {"friendly_name": "Cast"}},
        ]
        res = pick_players(reg, states)
        self.assertEqual(res["offline"], 1)
        self.assertEqual([r["e"] for r in res["items"]], ["media_player.tv", "media_player.av_receiver", "media_player.kd"])
        self.assertEqual(res["items"][0], {"e": "media_player.tv", "n": "65\" OLED", "st": "playing", "t": "Song", "k": "tv"})
        self.assertEqual(res["items"][2]["k"], "display")

    def test_now_playing_adds_time_since_update(self) -> None:
        st = {"entity_id": "media_player.x", "state": "playing", "attributes": {
            "friendly_name": "AV receiver", "media_title": "T", "media_artist": "A", "media_position": 10,
            "media_position_updated_at": "2026-01-01T00:00:00+00:00", "media_duration": 200,
            "volume_level": 0.42, "shuffle": True, "repeat": "all"}}
        res = now_playing(st, now=datetime(2026, 1, 1, 0, 0, 5, tzinfo=timezone.utc))
        self.assertEqual((res["el"], res["dur"], res["vol"], res["sh"], res["rp"]), (15.0, 200.0, 0.42, True, "all"))
        idle = now_playing({"state": "idle", "attributes": {}})
        self.assertEqual((idle["el"], idle["dur"], idle["vol"], idle["t"]), (-1, 0, -1, ""))

    def test_track_ids_from_index_skip_folders(self) -> None:
        node = {"children": [
            {"media_content_id": "t0", "can_play": True},
            {"media_content_id": "folder", "can_play": True, "can_expand": True},
            {"media_content_id": "t2", "can_play": True},
            {"media_content_id": "t3", "can_play": True},
        ]}
        self.assertEqual(track_ids(node, 2), ["t2", "t3"])
        self.assertEqual(track_ids(node, 0, limit=2), ["t0", "t2"])


if __name__ == "__main__":
    unittest.main()

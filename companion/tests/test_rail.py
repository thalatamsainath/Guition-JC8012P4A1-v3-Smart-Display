# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

import unittest
from datetime import datetime, timezone

from app.services.rail import load_stations, parse_rich_board, parse_train_detail, search_stations

NOW = datetime(2026, 11, 26, 8, 0, 0, tzinfo=timezone.utc)


class TestStationSearch(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.stations = load_stations()

    def test_bundled_list_loads(self) -> None:
        self.assertGreater(len(self.stations), 2500)
        self.assertIn(("PAD", "London Paddington"), self.stations)

    def test_exact_crs_ranks_first(self) -> None:
        self.assertEqual(search_stations(self.stations, "rdg")[0], {"crs": "RDG", "name": "Reading"})

    def test_prefix_and_word_matches(self) -> None:
        names = [r["name"] for r in search_stations(self.stations, "padd")]
        self.assertIn("London Paddington", names)
        self.assertEqual(search_stations(self.stations, "ealing b")[0]["crs"], "EAL")

    def test_empty_and_limit(self) -> None:
        self.assertEqual(search_stations(self.stations, "  "), [])
        self.assertEqual(len(search_stations(self.stations, "a", limit=6)), 6)


BOARD = {
    "locationName": "London Paddington",
    "crs": "PAD",
    "nrccMessages": [{"Value": "<p>Disruption between <a href='x'>Reading</a> &amp; Didcot.</p>"}],
    "trainServices": [
        {"std": "08:03", "etd": "Cancelled", "isCancelled": True, "operatorCode": "GW", "operator": "Great Western Railway",
         "platform": "4", "destination": [{"locationName": "Reading"}], "cancelReason": "a signalling fault"},
        {"std": "08:04", "etd": "08:06", "operatorCode": "GW", "platform": "9", "length": 8, "serviceID": "svcBRI",
         "origin": [{"locationName": "London Paddington"}], "delayReason": "a late running train ahead",
         "destination": [{"locationName": "Bristol Temple Meads", "via": "via Bath Spa"}],
         "subsequentCallingPoints": [{"callingPoint": [
             {"locationName": "Reading", "st": "08:29", "et": "08:31"},
             {"locationName": "Didcot Parkway", "st": "08:45", "et": "On time"},
             {"locationName": "Swindon", "st": "09:02", "et": "Cancelled", "isCancelled": True},
             {"locationName": "Chippenham", "st": "09:15", "et": "On time"},
             {"locationName": "Bath Spa", "st": "09:27", "et": "On time"},
             {"locationName": "Bristol Temple Meads", "st": "09:40", "et": "On time"}]}]},
        {"std": "08:11", "etd": "On time", "operatorCode": "XR", "platform": "A",
         "destination": [{"locationName": "Abbey Wood"}]},
    ],
}


class TestTrainDetail(unittest.TestCase):
    def test_full_stop_list_with_statuses(self) -> None:
        d = parse_train_detail(BOARD, "svcBRI", now_utc=NOW)
        self.assertEqual((d["d"], d["from"], d["p"], d["coaches"], d["late"]), ("Bristol Temple Meads", "London Paddington", "9", 8, 2))
        self.assertEqual(d["reason"], "a late running train ahead")
        self.assertEqual(len(d["calls"]), 6)
        self.assertEqual(d["calls"][0], {"n": "Reading", "t": "08:31", "s": "Exp 08:31", "k": 1})
        self.assertEqual(d["calls"][1], {"n": "Didcot Parkway", "t": "08:45", "s": "On time", "k": 0})
        self.assertEqual(d["calls"][2]["s"], "Cancelled")
        self.assertEqual(d["calls"][2]["k"], 2)
        self.assertEqual(d["station"], "London Paddington")

    def test_unknown_service(self) -> None:
        self.assertIsNone(parse_train_detail(BOARD, "nope", now_utc=NOW))


class TestRichBoard(unittest.TestCase):
    def test_hero_skips_cancelled_and_has_calls(self) -> None:
        b = parse_rich_board(BOARD, now_utc=NOW)
        hero = b["hero"]
        self.assertEqual((hero["d"], hero["v"], hero["p"], hero["due"], hero["late"], hero["coaches"]),
                         ("Bristol Temple Meads", "via Bath Spa", "9", 6, 2, 8))
        self.assertEqual((hero["s"], hero["k"]), ("Exp 08:06", 1))
        self.assertEqual(hero["calls"][0], {"n": "Reading", "t": "08:31"})
        self.assertEqual(hero["calls"][1], {"n": "Didcot Parkway", "t": "08:45"})  # "On time" -> scheduled time
        self.assertEqual(hero["id"], "svcBRI")
        self.assertEqual((len(hero["calls"]), hero["more"]), (5, 1))

    def test_rows_keep_cancellation_in_time_order(self) -> None:
        rows = parse_rich_board(BOARD, now_utc=NOW)["rows"]
        self.assertEqual([(r["t"], r["d"], r["s"], r["k"]) for r in rows],
                         [("08:03", "Reading", "Cancelled", 2), ("08:11", "Abbey Wood", "On time", 0)])
        self.assertEqual(rows[1]["o"], "Elizabeth line")

    def test_alert_is_plain_text(self) -> None:
        self.assertEqual(parse_rich_board(BOARD, now_utc=NOW)["alert"], "Disruption between Reading & Didcot.")

    def test_empty_and_non_numeric_length(self) -> None:
        b = parse_rich_board({"locationName": "Quiet", "crs": "QUI"}, now_utc=NOW)
        self.assertIsNone(b["hero"])
        self.assertEqual(b["rows"], [])
        bad_len = {
            "locationName": "Reading",
            "crs": "RDG",
            "trainServices": [{"std": "08:05", "etd": "On time", "length": "unknown", "destination": [{"locationName": "Paddington"}]}],
        }
        self.assertEqual(parse_rich_board(bad_len, now_utc=NOW)["hero"]["coaches"], 0)


class TestRailBoardCache(unittest.IsolatedAsyncioTestCase):
    async def test_stale_board_is_served_while_refreshing(self) -> None:
        import asyncio
        import time as _time
        from app.config import Settings
        from app.services.rail import RailBoard

        rb = RailBoard(Settings(raildata_api_key="k"))
        calls = []

        async def fake_fetch(crs: str) -> dict:
            calls.append(crs)
            await asyncio.sleep(0)
            raw = {"locationName": "London Paddington", "crs": crs, "trainServices": []}
            rb._raw.put(crs, raw)
            return raw

        rb._fetch = fake_fetch  # type: ignore[assignment]
        first = await rb.board("pad")
        self.assertEqual((first["name"], len(calls)), ("London Paddington", 1))
        await rb.board("PAD")
        self.assertEqual(len(calls), 1)  # fresh: no fetch
        rb._raw.put("PAD", rb._raw.entry("PAD")[1], stored_at=_time.time() - 45)
        await rb.board("PAD")  # stale: returns at once, refresh runs in the background
        self.assertIn("PAD", rb._refreshing)
        await asyncio.sleep(0.01)
        self.assertEqual(len(calls), 2)
        self.assertNotIn("PAD", rb._refreshing)

    async def test_unknown_train_id_throttles_refetch(self) -> None:
        import time as _time
        from app.config import Settings
        from app.services.rail import RailBoard

        rb = RailBoard(Settings(raildata_api_key="k"))
        calls = []

        async def fake_fetch(crs: str) -> dict:
            calls.append(crs)
            raw = {"locationName": "London Paddington", "crs": crs, "trainServices": []}
            rb._raw.put(crs, raw)
            return raw

        rb._fetch = fake_fetch  # type: ignore[assignment]
        self.assertIsNone(await rb.train("PAD", "bogus-1"))
        self.assertEqual(len(calls), 1)
        # Fresh board: repeated unknown IDs must not hammer the Darwin API
        self.assertIsNone(await rb.train("PAD", "bogus-2"))
        self.assertEqual(len(calls), 1)
        # Once stale (>= FRESH_S), a miss triggers one refetch
        rb._raw.put("PAD", rb._raw.entry("PAD")[1], stored_at=_time.time() - rb.FRESH_S - 5)
        self.assertIsNone(await rb.train("PAD", "bogus-3"))
        self.assertEqual(len(calls), 2)

    async def test_cold_board_and_details_share_a_fetch(self) -> None:
        import asyncio
        from unittest.mock import patch
        from app.config import Settings
        from app.services.rail import RailBoard

        rb = RailBoard(Settings(raildata_api_key="k"))
        started, release = asyncio.Event(), asyncio.Event()
        calls = []

        async def fake_fetch(crs: str) -> dict:
            calls.append(crs)
            started.set()
            await release.wait()
            return {"locationName": "Paddington", "crs": crs}

        with patch.object(rb, "_fetch", side_effect=fake_fetch):
            board = asyncio.create_task(rb.board("pad"))
            await started.wait()
            train = asyncio.create_task(rb.train("PAD", "missing"))
            await asyncio.sleep(0)
            board.cancel()
            with self.assertRaises(asyncio.CancelledError):
                await board
            release.set()
            self.assertIsNone(await train)
            self.assertEqual(calls, ["PAD"])
        await rb.aclose()


if __name__ == "__main__":
    unittest.main()

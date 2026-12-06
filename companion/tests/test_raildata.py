# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

import unittest
from datetime import datetime, timezone

from app.services.trains import parse_ldb_services

# 08:00 UTC on 26 Nov = 08:00 Europe/London (GMT)
NOW = datetime(2026, 11, 26, 8, 0, 0, tzinfo=timezone.utc)

BOARD = {
    "locationName": "London Paddington",
    "crs": "PAD",
    "trainServices": [
        {"std": "08:03", "etd": "Cancelled", "isCancelled": True, "platform": "4", "operatorCode": "GW",
         "cancelReason": "This train has been cancelled because of a fault with the signalling system",
         "destination": [{"locationName": "Reading", "crs": "RDG"}], "serviceType": "train"},
        {"std": "08:05", "etd": "On time", "platform": "A", "operatorCode": "XR",
         "destination": [{"locationName": "Abbey Wood", "crs": "ABW"}], "serviceType": "train"},
        {"std": "08:04", "etd": "08:11", "platform": "2", "operatorCode": "GW",
         "delayReason": "unknown cause",
         "destination": [{"locationName": "Bristol Temple Meads", "crs": "BRI"}], "serviceType": "train"},
        {"std": "08:20", "etd": "Delayed", "operatorCode": "HX",
         "destination": [{"locationName": "Heathrow Terminal 5"}], "serviceType": "train"},
        {"std": "08:30", "etd": "On time", "operatorCode": "GW",
         "destination": [{"locationName": "Oxford"}], "serviceType": "bus"},
    ],
}


class TestRailDataBoard(unittest.TestCase):
    def test_order_delay_and_cancellation(self) -> None:
        rows = parse_ldb_services(BOARD, now_utc=NOW)
        self.assertEqual([r.destination for r in rows],
                         ["Abbey Wood", "Bristol Temple Meads", "Reading", "Heathrow Terminal 5"])
        abbey, bristol, reading, heathrow = rows
        self.assertEqual((abbey.operator, abbey.due_minutes, abbey.expected, abbey.platform), ("ELIZ", 5, "08:05", "A"))
        self.assertEqual((bristol.delay_minutes, bristol.due_minutes, bristol.reason), (7, 11, ""))
        self.assertTrue(reading.cancelled)
        self.assertIsNone(reading.due_minutes)
        self.assertIn("signalling", reading.reason)
        # "Delayed" without an estimate: due from the timetable, expected shown as "Delayed"
        self.assertEqual((heathrow.expected, heathrow.due_minutes), ("Delayed", 20))

    def test_bus_replacement_skipped_and_operator_filter(self) -> None:
        rows = parse_ldb_services(BOARD, operators="XR", now_utc=NOW)
        self.assertEqual([r.destination for r in rows], ["Abbey Wood"])

    def test_after_midnight_is_tomorrow_not_yesterday(self) -> None:
        late = datetime(2026, 11, 26, 23, 50, 0, tzinfo=timezone.utc)
        board = {"trainServices": [{"std": "00:10", "etd": "On time", "operatorCode": "GW",
                                    "destination": [{"locationName": "Slough"}]}]}
        rows = parse_ldb_services(board, now_utc=late)
        self.assertEqual(rows[0].due_minutes, 20)

    def test_joint_destinations_and_object_reasons(self) -> None:
        board = {"trainServices": [{"std": "08:10", "etd": "08:12", "operatorCode": "GW",
                                    "delayReason": {"value": "a late running freight train"},
                                    "destination": [{"locationName": "Penzance"}, {"locationName": "Paignton"}]}]}
        row = parse_ldb_services(board, now_utc=NOW)[0]
        self.assertEqual(row.destination, "Penzance & Paignton")
        self.assertEqual(row.reason, "a late running freight train")

    def test_departed_trains_dropped(self) -> None:
        board = {"trainServices": [{"std": "07:50", "etd": "On time", "operatorCode": "GW",
                                    "destination": [{"locationName": "Slough"}]}]}
        self.assertEqual(parse_ldb_services(board, now_utc=NOW), [])


class TestProviderActiveHours(unittest.TestCase):
    def _client(self, provider: str, **extra):
        from app.config import Settings
        from app.services.trains import RealtimeTrainsClient

        s = Settings(
            train_provider=provider,
            raildata_api_key="k" if provider == "raildata" else "",
            rtt_refresh_token="t" if provider == "rtt" else "",
            rtt_active_start="06:00",
            rtt_active_end="06:01",
            **extra,
        )
        return RealtimeTrainsClient(s)

    def test_rtt_pauses_outside_hours(self) -> None:
        import asyncio
        from unittest import mock

        class FixedDateTime(datetime):
            @classmethod
            def now(cls, tz=None):
                base = datetime(2026, 11, 26, 12, 0, 0, tzinfo=timezone.utc)
                return base.astimezone(tz) if tz else base

        with mock.patch("app.services.trains.datetime", FixedDateTime):
            board = asyncio.run(self._client("rtt").get_board())
        self.assertEqual(board["status"], "paused_outside_hours")

    def test_raildata_ignores_active_hours(self) -> None:
        import asyncio
        from unittest import mock

        client = self._client("raildata")
        called = False

        async def fake_fetch(_http):
            nonlocal called
            called = True
            return 200, [], {}

        client._fetch_raildata = fake_fetch  # type: ignore[method-assign]
        with mock.patch.object(client, "_http", return_value=object()):
            board = asyncio.run(client.get_board())
        self.assertTrue(called)
        self.assertEqual(board["status"], "empty")

    def test_raildata_arrivals_mode_derives_arrival_url(self) -> None:
        client = self._client("raildata", rtt_board_mode="arrivals", rtt_station_crs="PAD")
        self.assertTrue(client._raildata_url().endswith("/GetArrivalBoard/PAD"))


if __name__ == "__main__":
    unittest.main()

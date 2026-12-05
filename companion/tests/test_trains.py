# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

import unittest
from datetime import datetime, timezone
from unittest.mock import AsyncMock, patch
from zoneinfo import ZoneInfo

from app.config import Settings
from app.services.trains import (
    RTT_LOCATION_URL,
    RealtimeTrainsClient,
    _parse_retry_after,
    is_within_active_hours,
    parse_rtt_services,
)


class TestRealtimeTrains(unittest.TestCase):
    def test_active_hours_daytime_and_overnight(self) -> None:
        tz = ZoneInfo("Europe/London")
        self.assertTrue(is_within_active_hours(datetime(2026, 11, 26, 8, 30, tzinfo=tz), "06:00", "23:00"))
        self.assertFalse(is_within_active_hours(datetime(2026, 11, 26, 23, 5, tzinfo=tz), "06:00", "23:00"))
        self.assertTrue(is_within_active_hours(datetime(2026, 11, 26, 1, 15, tzinfo=tz), "22:00", "05:00"))
        self.assertFalse(is_within_active_hours(datetime(2026, 11, 26, 12, 0, tzinfo=tz), "22:00", "05:00"))

    def test_parse_orders_running_first_and_keeps_cancellation_lower(self) -> None:
        now = datetime(2026, 11, 26, 8, 0, 0, tzinfo=timezone.utc)
        payload = {
            "services": [
                {
                    "atocCode": "GW",
                    "isPassenger": True,
                    "locationDetail": {
                        "gbttBookedDeparture": "2026-11-26T08:03:00Z",
                        "realtimeDeparture": "2026-11-26T08:03:00Z",
                        "platform": "4",
                        "cancelReasonCode": "YI",
                        "cancelReasonLongText": "A fault with the signalling system",
                        "destination": [{"description": "Reading"}],
                    },
                },
                {
                    "atocCode": "XR",
                    "isPassenger": True,
                    "locationDetail": {
                        "gbttBookedDeparture": "2026-11-26T08:05:00Z",
                        "realtimeDeparture": "2026-11-26T08:05:00Z",
                        "platform": "A",
                        "destination": [{"description": "Abbey Wood"}],
                    },
                },
                {
                    "atocCode": "GW",
                    "isPassenger": True,
                    "locationDetail": {
                        "gbttBookedDeparture": "2026-11-26T08:04:00Z",
                        "realtimeDeparture": "2026-11-26T08:11:00Z",
                        "platform": "2",
                        "delayReasonLongText": "unknown cause",
                        "destination": [{"description": "Bristol Temple Meads"}],
                    },
                },
                {
                    "atocCode": "GW",
                    "isPassenger": False,
                    "locationDetail": {
                        "gbttBookedDeparture": "2026-11-26T08:02:00Z",
                        "destination": [{"description": "Empty Coaching Stock"}],
                    },
                },
            ]
        }

        rows = parse_rtt_services(payload, mode="departures", operators="all", now_utc=now)
        self.assertEqual(len(rows), 3)
        # On-time Elizabeth line (08:05) beats delayed GWR (08:11) and cancelled GWR (08:03)
        self.assertEqual(rows[0].destination, "Abbey Wood")
        self.assertEqual(rows[0].operator, "ELIZ")
        self.assertEqual(rows[0].due_minutes, 5)
        self.assertFalse(rows[0].cancelled)

        self.assertEqual(rows[1].destination, "Bristol Temple Meads")
        self.assertEqual(rows[1].delay_minutes, 7)
        self.assertEqual(rows[1].reason, "")  # generic "unknown cause" suppressed

        self.assertEqual(rows[2].destination, "Reading")
        self.assertTrue(rows[2].cancelled)
        self.assertIn("signalling", rows[2].reason)

    def test_operator_filtering(self) -> None:
        now = datetime(2026, 11, 26, 8, 0, 0, tzinfo=timezone.utc)
        payload = {
            "services": [
                {
                    "atocCode": "XR",
                    "locationDetail": {
                        "gbttBookedDeparture": "2026-11-26T08:05:00Z",
                        "destination": [{"description": "Shenfield"}],
                    },
                },
                {
                    "atocCode": "GW",
                    "locationDetail": {
                        "gbttBookedDeparture": "2026-11-26T08:10:00Z",
                        "destination": [{"description": "Oxford"}],
                    },
                },
            ]
        }
        rows = parse_rtt_services(payload, operators="XR", now_utc=now)
        self.assertEqual([r.destination for r in rows], ["Shenfield"])

    def test_rtt_location_url_and_retry_after(self) -> None:
        self.assertTrue(RTT_LOCATION_URL.startswith("https://"))
        self.assertEqual(_parse_retry_after("120"), 120)
        self.assertEqual(_parse_retry_after("not-a-number", default=300), 300)
        self.assertEqual(_parse_retry_after(None, default=300), 300)
        # Past HTTP-date clamps safely to 0 without raising ValueError
        self.assertEqual(_parse_retry_after("Wed, 21 Oct 2015 07:28:00 GMT"), 0)


class TestTrainBackoff(unittest.IsolatedAsyncioTestCase):
    async def test_cold_429_backs_off_even_for_forced_requests(self) -> None:
        client = RealtimeTrainsClient(Settings(train_provider="raildata", raildata_api_key="key"))
        fetch = AsyncMock(side_effect=[(429, [], {"Retry-After": "120"}), (200, [], {})])
        with patch.object(client, "_http"), patch.object(client, "_fetch_raildata", fetch):
            with patch("app.services.trains.time.time", return_value=1000):
                self.assertEqual((await client.get_board())["status"], "rate_limited")
                self.assertEqual((await client.get_board(force=True))["status"], "rate_limited")
                fetch.assert_awaited_once()
            with patch("app.services.trains.time.time", return_value=1121):
                self.assertEqual((await client.get_board())["status"], "empty")
                self.assertEqual(fetch.await_count, 2)


if __name__ == "__main__":
    unittest.main()

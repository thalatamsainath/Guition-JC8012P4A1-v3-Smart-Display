# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

import asyncio
import contextlib
import unittest
from unittest import mock
from datetime import datetime, timedelta
from zoneinfo import ZoneInfo

from app.config import Settings
from app.services.today import (
    TodayService,
    bins_line,
    build_calendar,
    build_notes,
    build_todo,
    build_weather,
    condition_key,
    night_checker,
    in_windows,
    rain_note,
    sun_line,
    train_line,
    until,
)

TZ = ZoneInfo("Europe/London")
NOW = datetime(2026, 12, 2, 14, 32, tzinfo=TZ)  # Wednesday


def hour(h: int, cond: str = "cloudy", mm: float = 0.0, temp: float = 8.0, day: int = 2) -> dict:
    return {"datetime": datetime(2026, 12, day, h, 0, tzinfo=TZ).isoformat(), "condition": cond,
            "precipitation": mm, "temperature": temp}


class TestWeather(unittest.TestCase):
    def test_light_rain_is_split_out(self) -> None:
        self.assertEqual(condition_key("rainy", 0.3), "rainy-light")
        self.assertEqual(condition_key("rainy", 1.2), "rainy")
        self.assertEqual(condition_key("pouring", 0.1), "pouring")
        self.assertEqual(condition_key(None), "cloudy")

    def test_rain_note_from_and_easing(self) -> None:
        hourly = [hour(15), hour(16), hour(17, "rainy", 0.9), hour(18, "rainy", 2.0), hour(19, "cloudy", 0.0)]
        self.assertEqual(rain_note(hourly, NOW, TZ), ("Rain from 17:00, easing by 19:00", True))

    def test_rain_note_raining_now(self) -> None:
        hourly = [hour(15, "rainy", 1.0), hour(16, "rainy", 0.5), hour(17)]
        self.assertEqual(rain_note(hourly, NOW, TZ), ("Rain until 17:00", True))

    def test_rain_note_dry(self) -> None:
        self.assertEqual(rain_note([hour(15), hour(16)], NOW, TZ), ("Dry for the next 12 hours", False))

    def test_build_weather_shapes_now_hours_and_days(self) -> None:
        hourly = [hour(h, "rainy" if h >= 17 else "cloudy", 0.9 if h >= 17 else 0.0, 9 - (h - 15) * 0.4)
                  for h in range(15, 23)]
        daily = [
            {"datetime": "2026-12-02T12:00:00+00:00", "condition": "rainy", "temperature": 10.9, "templow": 8.1},
            {"datetime": "2026-12-03T12:00:00+00:00", "condition": "cloudy", "temperature": 10.7, "templow": 8.0},
        ]
        wx = build_weather({"temperature": 10.9, "wind_speed": 22.7, "wind_speed_unit": "km/h"}, "rainy",
                           hourly, daily, NOW, TZ)
        self.assertEqual(wx["t"], 11)
        self.assertEqual(wx["c"], "Rain")
        self.assertEqual(wx["h"][0]["t"], "Now")
        self.assertEqual([h["t"] for h in wx["h"][1:3]], ["15:00", "16:00"])
        self.assertEqual(len(wx["h"]), 7)
        self.assertEqual(wx["d"][0], {"n": "Today", "i": "rainy", "lo": 8, "hi": 11})
        self.assertEqual(wx["d"][1]["n"], "Thu")
        self.assertIn("H 11°  L 8°", wx["sub"])
        self.assertIn("Wind 23 km/h", wx["sub"])
        self.assertTrue(wx["wet"])


    def test_partly_cloudy_after_dark_uses_night_key(self) -> None:
        sun = {"next_setting": "2026-12-02T15:53:00+00:00", "next_rising": "2026-12-03T07:48:00+00:00"}
        is_night = night_checker(sun, TZ)
        self.assertFalse(is_night(NOW))
        self.assertTrue(is_night(datetime(2026, 12, 2, 17, 0, tzinfo=TZ)))
        self.assertTrue(is_night(datetime(2026, 12, 3, 6, 0, tzinfo=TZ)))
        self.assertEqual(condition_key("partlycloudy", night=True), "partlycloudy-night")
        self.assertEqual(condition_key("rainy", 2.0, night=True), "rainy")
        hourly = [hour(h, "partlycloudy") for h in range(15, 22)]
        wx = build_weather({"temperature": 9}, "partlycloudy", hourly, [], NOW, TZ, sun)
        self.assertEqual(wx["i"], "partlycloudy")
        self.assertEqual([h["i"] for h in wx["h"][1:4]], ["partlycloudy", "partlycloudy-night", "partlycloudy-night"])
        self.assertTrue(all(h["i"] == "partlycloudy" for h in build_weather({}, "partlycloudy", hourly, [], NOW, TZ)["h"]))

    def test_missing_hourly_forecast_hides_strip_and_note(self) -> None:
        daily = [{"datetime": "2026-12-02T12:00:00+00:00", "condition": "rainy", "temperature": 10.9, "templow": 8.1}]
        wx = build_weather({"temperature": 9}, "rainy", [], daily, NOW, TZ)
        self.assertEqual(wx["h"], [])
        self.assertEqual(wx["note"], "")
        self.assertFalse(wx["wet"])
        self.assertEqual(wx["d"][0]["n"], "Today")

class TestCalendar(unittest.TestCase):
    def ev(self, start: datetime, mins: int, summary: str, **kw) -> dict:
        return {"start": start.isoformat(), "end": (start + timedelta(minutes=mins)).isoformat(), "summary": summary, **kw}

    def test_today_events_relative_and_groups(self) -> None:
        events = [
            self.ev(NOW + timedelta(minutes=28), 45, "Dentist", location="High Street Dental"),
            self.ev(NOW - timedelta(hours=3), 60, "Already over"),
            self.ev(datetime(2026, 12, 3, 9, 0, tzinfo=TZ), 15, "Standup"),
            {"start": "2026-12-05", "end": "2026-12-06", "summary": "Mum's birthday"},
        ]
        cal, _ = build_calendar([(0, events)], NOW, TZ)
        self.assertEqual(cal["n"], 1)
        self.assertEqual([e["s"] for e in cal["ev"]], ["Dentist", "Standup", "Mum's birthday"])
        self.assertEqual(cal["ev"][0]["r"], "in 28 min")
        self.assertEqual(cal["ev"][0]["t"], "15:00")
        self.assertEqual(cal["ev"][0]["g"], "Today  ·  Wednesday 2 December")
        self.assertEqual(cal["ev"][1]["g"], "Tomorrow  ·  Thursday 3 December")
        self.assertEqual(cal["ev"][2]["t"], "All day")
        self.assertEqual(cal["more"], "2 more this week")
        self.assertEqual(cal["next"], "")

    def test_nothing_today_points_at_next(self) -> None:
        cal, _ = build_calendar([(0, [self.ev(datetime(2026, 12, 3, 9, 0, tzinfo=TZ), 15, "Standup")])], NOW, TZ)
        self.assertEqual(cal["n"], 0)
        self.assertEqual(cal["next"], "Next: Standup, tomorrow 09:00")
        empty, _ = build_calendar([], NOW, TZ)
        self.assertEqual(empty["next"], "Nothing in the next week")

    def test_bins_only_the_evening_before(self) -> None:
        _, flat = build_calendar([(0, [{"start": "2026-12-03", "end": "2026-12-04", "summary": "Recycling bin"}])],
                                 NOW, TZ)
        self.assertEqual(bins_line(flat, NOW.replace(hour=18))["t"], "Bins out tonight")
        self.assertIsNone(bins_line(flat, NOW))  # not until 15:00
        self.assertIsNone(bins_line(flat, NOW.replace(hour=11)))
        self.assertIsNone(bins_line([], NOW))


class TestTodo(unittest.TestCase):
    def test_open_first_sorted_by_due_then_done(self) -> None:
        items = [
            {"uid": "a", "summary": "Order filters", "status": "needs_action"},
            {"uid": "b", "summary": "Call plumber", "status": "needs_action", "due": "2026-12-02"},
            {"uid": "c", "summary": "Boiler service", "status": "completed"},
            {"uid": "d", "summary": "Renew domain", "status": "needs_action", "due": "2026-12-05"},
        ]
        todo = build_todo([("todo.shopping_list", items)], NOW, TZ)
        self.assertEqual((todo["open"], todo["done"]), (3, 1))
        self.assertEqual([i["s"] for i in todo["it"]], ["Call plumber", "Renew domain", "Order filters", "Boiler service"])
        self.assertEqual([i["d"] for i in todo["it"][:3]], ["Today", "Sat", ""])
        self.assertTrue(todo["it"][3]["x"])
        self.assertEqual(todo["it"][0]["e"], "todo.shopping_list")


class TestNotesAndGlance(unittest.TestCase):
    def test_notes_newest_first_and_warning(self) -> None:
        notes = [
            {"notification_id": "1", "title": "Washing machine finished", "message": "Utility room",
             "created_at": (NOW - timedelta(minutes=12)).isoformat()},
            {"notification_id": "2", "title": "", "message": "pve1 backup **failed**\nCheck the logs",
             "created_at": (NOW - timedelta(hours=1)).isoformat()},
        ]
        rows = build_notes(notes, NOW, TZ)
        self.assertEqual([r["id"] for r in rows], ["1", "2"])
        self.assertEqual(rows[0]["a"], "12 min ago")
        self.assertFalse(rows[0]["w"])
        self.assertEqual(rows[1]["t"], "pve1 backup failed")
        self.assertEqual(rows[1]["m"], "Check the logs")
        self.assertTrue(rows[1]["w"])

    def test_sun_line_switches_after_sunset(self) -> None:
        day = {"next_setting": "2026-12-02T15:53:00+00:00", "next_rising": "2026-12-03T07:48:00+00:00"}
        night = {"next_setting": "2026-12-03T15:53:00+00:00", "next_rising": "2026-12-03T07:48:00+00:00"}
        self.assertEqual(sun_line(day, TZ), {"i": "sunset", "t": "Sunset 15:53", "s": "Sunrise 07:48"})
        self.assertEqual(sun_line(night, TZ)["t"], "Sunrise 07:48")

    def test_train_line_and_windows(self) -> None:
        board = {"hero": {"t": "14:52", "d": "London Bridge", "p": "2", "due": 20}}
        self.assertEqual(train_line(board), {"i": "train", "t": "Next train 14:52", "s": "Plat 2  ·  London Bridge"})
        self.assertIsNone(train_line({"hero": None}))
        self.assertTrue(in_windows(NOW.replace(hour=17), "06:00-09:30,16:00-19:00"))
        self.assertFalse(in_windows(NOW, "06:00-09:30,16:00-19:00"))

    def test_until(self) -> None:
        self.assertEqual(until(0), "now")
        self.assertEqual(until(28), "in 28 min")
        self.assertEqual(until(80), "in 1 h 20 min")
        self.assertEqual(until(200), "in 3 h")


class FakeSession:
    """Answers the few Home Assistant calls TodayService makes; entities named in `broken` raise."""

    def __init__(self, broken: set) -> None:
        self.broken = broken

    async def call(self, msg: dict) -> object:
        if msg["type"] == "get_states":
            ids = ["calendar.a", "calendar.b", "todo.a", "todo.b"]
            return [{"entity_id": e, "state": "on", "attributes": {}} for e in ids]
        if msg["type"] == "persistent_notification/get":
            return []
        entity = msg["target"]["entity_id"]
        if entity in self.broken:
            raise RuntimeError("boom")
        if msg["domain"] == "calendar":
            start = (NOW + timedelta(hours=1)).isoformat()
            end = (NOW + timedelta(hours=2)).isoformat()
            return {"response": {entity: {"events": [{"start": start, "end": end, "summary": f"Event {entity}"}]}}}
        return {"response": {entity: {"items": [{"uid": "1", "summary": f"Item {entity}", "status": "needs_action"}]}}}


class TestBuildIsolation(unittest.TestCase):
    def test_one_broken_calendar_or_list_keeps_the_others(self) -> None:
        sess = FakeSession({"calendar.a", "todo.b"})

        class FakeWS:
            def __init__(self, *_a) -> None:
                pass

            @contextlib.asynccontextmanager
            async def session(self):
                yield sess

        class FixedNow(datetime):
            @classmethod
            def now(cls, tz=None):
                return NOW.astimezone(tz) if tz else NOW

        async def build() -> dict:
            # Created inside the loop: Python 3.9's asyncio.Lock binds to the current loop.
            return await TodayService(Settings(ha_token="x", app_timezone="Europe/London"))._build()

        with mock.patch("app.services.today.HomeAssistantWS", FakeWS), \
                mock.patch("app.services.today.datetime", FixedNow):
            out = asyncio.run(build())
        self.assertEqual([e["s"] for e in out["cal"]["ev"]], ["Event calendar.b"])
        self.assertEqual([i["s"] for i in out["todo"]["it"]], ["Item todo.a"])


if __name__ == "__main__":
    unittest.main()

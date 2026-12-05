# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

"""Data for the panel's Today page in one small JSON: weather now / hourly / this week, calendar, to-do,
Home Assistant notifications and a few at-a-glance lines (bins, next train, sunrise/sunset).

Everything comes from one Home Assistant websocket session per refresh (forecasts, calendar events and to-do
items are service *responses*, not entity states, so the panel can't read them itself). Each part fails on its
own: a broken calendar never hides the weather. Results are cached briefly so the panel's poll and page visits
don't hammer Home Assistant.
"""
from __future__ import annotations

import asyncio
import logging
import re
import time
from datetime import date, datetime, timedelta, timezone
from typing import Any, Dict, Iterable, List, Optional, Sequence, Tuple
from zoneinfo import ZoneInfo

from app.config import Settings
from app.services._common import to_float, truncate
from app.services.ha_ws import HomeAssistantWS

LOGGER = logging.getLogger(__name__)

CACHE_S = 45
HOURS_SHOWN = 6  # plus "Now"
DAYS_SHOWN = 5
MAX_EVENTS = 12
MAX_OPEN_TODO = 12
MAX_DONE_TODO = 5
MAX_NOTES = 3
TEXT_MAX = 64

BIN_RE = re.compile(r"\b(bins?|recycling|refuse|rubbish|waste)\b", re.I)
WARN_RE = re.compile(r"(fail|error|warn|offline|unavailable|low battery|alert|problem|leak|smoke|alarm)", re.I)
WET_CONDITIONS = {"rainy", "pouring", "lightning-rainy", "snowy-rainy", "hail"}
WET_MM = 0.2  # hourly precipitation that counts as "rain" for the summary line

CONDITION_NAMES = {
    "sunny": "Sunny",
    "clear-night": "Clear",
    "partlycloudy": "Partly cloudy",
    "cloudy": "Cloudy",
    "rainy": "Rain",
    "pouring": "Heavy rain",
    "lightning": "Storms",
    "lightning-rainy": "Storms",
    "snowy": "Snow",
    "snowy-rainy": "Sleet",
    "hail": "Hail",
    "fog": "Fog",
    "windy": "Windy",
    "windy-variant": "Windy",
    "exceptional": "Severe weather",
}


# ---------------------------------------------------------------- helpers

def _short(text: Any, n: int = TEXT_MAX) -> str:
    text = " ".join(str(text or "").split())
    return truncate(text, n)


def _strip_markdown(text: str) -> str:
    text = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", text)  # [label](url) -> label
    return re.sub(r"[*_`#>]+", "", text)


def _deg(value: Any) -> Optional[int]:
    v = to_float(value)
    return None if v is None else int(round(v))


def parse_when(raw: Any, tz: ZoneInfo) -> Tuple[Optional[datetime], bool]:
    """HA date or datetime string -> (local datetime, all_day)."""
    s = str(raw or "")
    if not s:
        return None, False
    try:
        if len(s) == 10:
            d = date.fromisoformat(s)
            return datetime(d.year, d.month, d.day, tzinfo=tz), True
        dt = datetime.fromisoformat(s.replace("Z", "+00:00"))
    except ValueError:
        return None, False
    if dt.tzinfo is None:
        dt = dt.replace(tzinfo=tz)
    return dt.astimezone(tz), False


def hm(dt: datetime) -> str:
    return dt.strftime("%H:%M")


def day_label(d: date, today: date, long: bool = False) -> str:
    """'Today' / 'Tomorrow' / 'Fri' (long: 'Today  ·  Tuesday 2 December', 'Friday 5 December')."""
    full = f"{d.strftime('%A')} {d.day} {d.strftime('%B')}"
    if d == today:
        return f"Today  ·  {full}" if long else "Today"
    if d == today + timedelta(days=1):
        return f"Tomorrow  ·  {full}" if long else "Tomorrow"
    return full if long else d.strftime("%a")


def until(minutes: float) -> str:
    m = int(round(minutes))
    if m <= 0:
        return "now"
    if m < 60:
        return f"in {m} min"
    h, rem = divmod(m, 60)
    return f"in {h} h" if rem < 5 or h >= 3 else f"in {h} h {rem} min"


def ago(then: datetime, now: datetime) -> str:
    m = int((now - then).total_seconds() // 60)
    if m < 1:
        return "just now"
    if m < 60:
        return f"{m} min ago"
    if m < 24 * 60 and then.date() == now.date():
        return f"{m // 60} h ago"
    if then.date() == now.date() - timedelta(days=1):
        return f"yesterday {hm(then)}"
    return f"{then.day} {then.strftime('%b')}"


def condition_key(condition: Any, precipitation: Any = None, night: bool = False) -> str:
    """HA condition, with light rain split out so the panel can show a lighter icon, and partly cloudy
    after dark marked so the panel shows the moon variant (HA itself only distinguishes clear-night)."""
    cond = str(condition or "cloudy")
    mm = to_float(precipitation)
    if cond == "rainy" and mm is not None and mm < 0.5:
        return "rainy-light"
    if cond == "partlycloudy" and night:
        return "partlycloudy-night"
    return cond


def night_checker(sun_attrs: Dict[str, Any], tz: ZoneInfo):
    """Returns is_night(when) from sun.sun's next rising/setting, treating their clock times as fixed for the
    few hours the hourly strip covers. Without sun data nothing counts as night."""
    rising, _ = parse_when(sun_attrs.get("next_rising"), tz)
    setting, _ = parse_when(sun_attrs.get("next_setting"), tz)
    if rising is None or setting is None:
        return lambda when: False
    rise, sett = rising.time(), setting.time()
    return lambda when: not (rise <= when.astimezone(tz).time() < sett)


def _is_wet(entry: Dict[str, Any]) -> bool:
    mm = to_float(entry.get("precipitation"))
    return (mm is not None and mm >= WET_MM) or str(entry.get("condition")) in WET_CONDITIONS


# ---------------------------------------------------------------- weather

def rain_note(hourly: Sequence[Dict[str, Any]], now: datetime, tz: ZoneInfo, horizon_h: int = 12) -> Tuple[str, bool]:
    """One line about rain in the next `horizon_h` hours, e.g. 'Rain from 17:00, easing by 21:00'."""
    upcoming: List[Tuple[datetime, bool]] = []
    for entry in hourly:
        when, _ = parse_when(entry.get("datetime"), tz)
        if when is None or when <= now - timedelta(hours=1) or when > now + timedelta(hours=horizon_h):
            continue
        upcoming.append((when, _is_wet(entry)))
    if not upcoming or not any(w for _, w in upcoming):
        return f"Dry for the next {horizon_h} hours", False
    first_wet = next(i for i, (_, w) in enumerate(upcoming) if w)
    first_dry_after = next((i for i in range(first_wet, len(upcoming)) if not upcoming[i][1]), None)
    if first_wet == 0:
        if first_dry_after is None:
            return f"Rain for the next {horizon_h} hours", True
        return f"Rain until {hm(upcoming[first_dry_after][0])}", True
    text = f"Rain from {hm(upcoming[first_wet][0])}"
    if first_dry_after is not None:
        text += f", easing by {hm(upcoming[first_dry_after][0])}"
    return text, True


def build_weather(attrs: Dict[str, Any], condition: str, hourly: Sequence[Dict[str, Any]],
                  daily: Sequence[Dict[str, Any]], now: datetime, tz: ZoneInfo,
                  sun_attrs: Optional[Dict[str, Any]] = None) -> Dict[str, Any]:
    is_night = night_checker(sun_attrs or {}, tz)
    temp = _deg(attrs.get("temperature"))
    upcoming = []
    for entry in hourly:
        when, _ = parse_when(entry.get("datetime"), tz)
        if when is not None and when > now:
            upcoming.append((when, entry))
    first_mm = to_float(upcoming[0][1].get("precipitation")) if upcoming else None
    hours = [{"t": "Now", "i": condition_key(condition, first_mm, is_night(now)), "r": round(first_mm or 0.0, 1),
              "v": temp if temp is not None else 0}]
    for when, entry in upcoming[:HOURS_SHOWN]:
        mm = to_float(entry.get("precipitation")) or 0.0
        hours.append({"t": hm(when), "i": condition_key(entry.get("condition"), mm, is_night(when)), "r": round(mm, 1),
                      "v": _deg(entry.get("temperature")) or 0})

    days = []
    for entry in daily:
        when, _ = parse_when(entry.get("datetime"), tz)
        if when is None or when.date() < now.date():
            continue
        hi, lo = _deg(entry.get("temperature")), _deg(entry.get("templow"))
        if hi is None or lo is None:
            continue
        name = "Today" if when.date() == now.date() else when.strftime("%a")
        days.append({"n": name, "i": condition_key(entry.get("condition")),
                     "lo": lo, "hi": hi})
        if len(days) >= DAYS_SHOWN:
            break

    parts = []
    if days and days[0]["n"] == "Today":
        parts.append(f"H {days[0]['hi']}°  L {days[0]['lo']}°")
    feels = _deg(attrs.get("apparent_temperature"))
    if feels is not None and feels != temp:
        parts.insert(0, f"Feels {feels}°")
    wind = _deg(attrs.get("wind_speed"))
    if wind is not None:
        parts.append(f"Wind {wind} {attrs.get('wind_speed_unit') or 'km/h'}")
    if len(hours) == 1:  # no hourly forecast: hide the strip rather than show a lone "Now" column
        hours = []
    # Without an hourly forecast there is nothing to base a rain note on (don't claim it will stay dry).
    note, wet = rain_note(hourly, now, tz) if hourly else ("", False)
    return {
        "i": condition_key(condition, first_mm, is_night(now)),
        "t": temp,
        "c": CONDITION_NAMES.get(condition, condition.replace("-", " ").capitalize() if condition else "--"),
        "sub": "   ·   ".join(parts),
        "note": note,
        "wet": wet,
        "h": hours,
        "d": days,
    }


# ---------------------------------------------------------------- calendar

def build_calendar(events_by_cal: Sequence[Tuple[int, Sequence[Dict[str, Any]]]], now: datetime,
                   tz: ZoneInfo) -> Tuple[Dict[str, Any], List[Dict[str, Any]]]:
    """Upcoming events (not yet ended, next 7 days), plus the flat list used for the bins line."""
    flat: List[Dict[str, Any]] = []
    for cal_idx, events in events_by_cal:
        for ev in events:
            start, all_day = parse_when(ev.get("start"), tz)
            end, _ = parse_when(ev.get("end"), tz)
            if start is None:
                continue
            end = end or start + timedelta(hours=1)
            if end <= now or start > now + timedelta(days=7):
                continue
            flat.append({"start": start, "end": end, "all_day": all_day, "cal": cal_idx,
                         "summary": _short(ev.get("summary") or "Untitled"),
                         "location": _short(ev.get("location"), 40)})
    flat.sort(key=lambda e: (e["start"], not e["all_day"]))
    today = now.date()
    out = []
    for e in flat[:MAX_EVENTS]:
        is_today = e["start"].date() <= today
        out.append({
            "t": "All day" if e["all_day"] else hm(e["start"]),
            "e": "" if e["all_day"] else hm(e["end"]),
            "s": e["summary"],
            "l": e["location"],
            "c": e["cal"] % 3,
            "g": day_label(max(e["start"].date(), today), today, long=True),
            "td": is_today,
            "r": ("now" if e["start"] <= now else until((e["start"] - now).total_seconds() / 60))
            if is_today and not e["all_day"] else "",
        })
    n_today = sum(1 for e in out if e["td"])
    later = [e for e in flat if e["start"].date() > today]
    if n_today > 3:
        more = f"{n_today - 3} more today"
    elif later:
        more = f"{len(later)} more this week"
    else:
        more = ""
    nxt = ""
    if n_today == 0:
        if later:
            first = later[0]
            when = day_label(first["start"].date(), today).lower() if first["start"].date() == today + timedelta(days=1) \
                else first["start"].strftime("%a")
            nxt = f"Next: {first['summary']}, {when}" + ("" if first["all_day"] else f" {hm(first['start'])}")
        else:
            nxt = "Nothing in the next week"
    return {"n": n_today, "ev": out, "more": more, "next": nxt}, flat


def bins_line(events: Iterable[Dict[str, Any]], now: datetime) -> Optional[Dict[str, str]]:
    """'Bins out tonight' from 15:00 the day before a bin/recycling event; 'Bins today' that morning."""
    today = now.date()
    for e in events:
        if not BIN_RE.search(e["summary"]):
            continue
        d = e["start"].date()
        if d == today + timedelta(days=1) and now.hour >= 15:
            return {"i": "bins", "t": "Bins out tonight", "s": e["summary"]}
        if d == today and now.hour < 10:
            return {"i": "bins", "t": "Bins go out today", "s": e["summary"]}
    return None


# ---------------------------------------------------------------- to-do

def _due_label(raw: Any, now: datetime, tz: ZoneInfo) -> Tuple[str, Tuple[int, float]]:
    when, _ = parse_when(raw, tz)
    if when is None:
        return "", (1, 0.0)
    d, today = when.date(), now.date()
    if d < today:
        label = "Overdue"
    elif d == today:
        label = "Today"
    elif d == today + timedelta(days=1):
        label = "Tomorrow"
    elif d < today + timedelta(days=7):
        label = when.strftime("%a")
    else:
        label = f"{d.day} {when.strftime('%b')}"
    return label, (0, when.timestamp())


def build_todo(lists: Sequence[Tuple[str, Sequence[Dict[str, Any]]]], now: datetime, tz: ZoneInfo) -> Dict[str, Any]:
    open_items, done_items = [], []
    for entity, items in lists:
        for it in items:
            label, key = _due_label(it.get("due"), now, tz)
            row = {"e": entity, "id": str(it.get("uid") or it.get("summary") or ""), "s": _short(it.get("summary")),
                   "d": label, "x": it.get("status") == "completed"}
            (done_items if row["x"] else open_items).append((key, row))
    open_items.sort(key=lambda kv: kv[0])
    return {
        "open": len(open_items),
        "done": len(done_items),
        "it": [r for _, r in open_items[:MAX_OPEN_TODO]] + [r for _, r in done_items[:MAX_DONE_TODO]],
    }


# ---------------------------------------------------------------- notifications

def build_notes(notes: Iterable[Dict[str, Any]], now: datetime, tz: ZoneInfo) -> List[Dict[str, Any]]:
    rows = []
    for n in notes:
        created, _ = parse_when(n.get("created_at"), tz)
        message = _strip_markdown(str(n.get("message") or ""))
        title = _strip_markdown(str(n.get("title") or "")) or message.split("\n", 1)[0]
        body = message if n.get("title") else (message.split("\n", 1)[1] if "\n" in message else "")
        rows.append((created or now, {
            "id": str(n.get("notification_id") or ""),
            "t": _short(title, 48),
            "m": _short(body, 60),
            "a": ago(created, now) if created else "",
            "w": bool(WARN_RE.search(f"{title} {message}")),
        }))
    rows.sort(key=lambda kv: kv[0], reverse=True)
    return [r for _, r in rows[:MAX_NOTES]]


# ---------------------------------------------------------------- glance lines

def in_windows(now: datetime, windows: str) -> bool:
    for part in windows.split(","):
        if "-" not in part:
            continue
        a, b = (p.strip() for p in part.split("-", 1))
        try:
            start = datetime.strptime(a, "%H:%M").time()
            end = datetime.strptime(b, "%H:%M").time()
        except ValueError:
            continue
        if start <= now.time() <= end:
            return True
    return False


def train_line(board: Dict[str, Any]) -> Optional[Dict[str, str]]:
    hero = board.get("hero") if isinstance(board, dict) else None
    if not hero or not hero.get("t"):
        return None
    # Platform first: the panel ends a long line with "…", and the destination is the part that can go.
    sub = []
    if hero.get("p"):
        sub.append(f"Plat {hero['p']}")
    elif hero.get("due") is not None:
        sub.append(until(float(hero["due"])))
    sub.append(_short(hero.get("d"), 40))
    return {"i": "train", "t": f"Next train {hero['t']}", "s": "  ·  ".join(s for s in sub if s)}


def sun_line(attrs: Dict[str, Any], tz: ZoneInfo) -> Optional[Dict[str, str]]:
    setting, _ = parse_when(attrs.get("next_setting"), tz)
    rising, _ = parse_when(attrs.get("next_rising"), tz)
    if setting is None or rising is None:
        return None
    if setting < rising:  # daytime: sunset comes first
        return {"i": "sunset", "t": f"Sunset {hm(setting)}", "s": f"Sunrise {hm(rising)}"}
    return {"i": "sunrise", "t": f"Sunrise {hm(rising)}", "s": f"Sunset {hm(setting)}"}


# ---------------------------------------------------------------- service

def _call(domain: str, service: str, entity: str, data: Optional[Dict[str, Any]] = None) -> Dict[str, Any]:
    return {"type": "call_service", "domain": domain, "service": service, "target": {"entity_id": entity},
            "service_data": data or {}, "return_response": True}


class TodayService:
    def __init__(self, settings: Settings, rail: Any = None) -> None:
        self.settings = settings
        self.rail = rail
        self.tz = ZoneInfo(settings.app_timezone)
        self._cache: Optional[Tuple[float, Dict[str, Any]]] = None
        self._lock: Optional[asyncio.Lock] = None

    @property
    def configured(self) -> bool:
        return bool(self.settings.ha_token)

    async def get(self, force: bool = False) -> Dict[str, Any]:
        if not force and self._cache and time.time() - self._cache[0] < CACHE_S:
            return self._cache[1]
        if self._lock is None:
            self._lock = asyncio.Lock()
        async with self._lock:
            if not force and self._cache and time.time() - self._cache[0] < CACHE_S:
                return self._cache[1]
            data = await self._build()
            self._cache = (time.time(), data)
            return data

    async def _build(self) -> Dict[str, Any]:
        s = self.settings
        now = datetime.now(timezone.utc).astimezone(self.tz)
        out: Dict[str, Any] = {"wx": None, "gl": [], "cal": None, "todo": None, "nt": []}
        flat_events: List[Dict[str, Any]] = []
        sun_attrs: Dict[str, Any] = {}
        ws = HomeAssistantWS(s.ha_websocket_url, s.ha_token)
        async with ws.session() as sess:
            states = {e["entity_id"]: e for e in await sess.call({"type": "get_states"})}
            sun_attrs = (states.get("sun.sun") or {}).get("attributes") or {}

            weather = s.today_weather_entity or next((e for e in states if e.startswith("weather.")), "")
            if weather in states:
                # Each forecast type on its own: an integration without hourly still gets the week (and vice versa).
                forecasts: Dict[str, List[Dict[str, Any]]] = {}
                for kind in ("hourly", "daily"):
                    try:
                        resp = await sess.call(_call("weather", "get_forecasts", weather, {"type": kind}))
                        forecasts[kind] = resp["response"][weather]["forecast"]
                    except Exception as err:  # noqa: BLE001 - one broken part must not hide the rest
                        LOGGER.warning("today: %s forecast failed: %s", kind, err)
                try:
                    out["wx"] = build_weather(
                        states[weather].get("attributes") or {}, str(states[weather].get("state") or ""),
                        forecasts.get("hourly", []), forecasts.get("daily", []), now, self.tz, sun_attrs)
                except Exception as err:  # noqa: BLE001
                    LOGGER.warning("today: weather failed: %s", err)

            calendars = s.today_calendars or sorted(e for e in states if e.startswith("calendar."))
            per_cal = []
            window = {"start_date_time": (now - timedelta(hours=12)).isoformat(),
                      "end_date_time": (now + timedelta(days=8)).isoformat()}
            for idx, cal in enumerate(c for c in calendars if c in states):
                try:  # one broken calendar must not hide the others (idx keeps each calendar's colour stable)
                    resp = await sess.call(_call("calendar", "get_events", cal, window))
                    per_cal.append((idx, resp["response"][cal]["events"]))
                except Exception as err:  # noqa: BLE001
                    LOGGER.warning("today: calendar %s failed: %s", cal, err)
            try:
                out["cal"], flat_events = build_calendar(per_cal, now, self.tz)
            except Exception as err:  # noqa: BLE001
                LOGGER.warning("today: calendar failed: %s", err)

            todo_lists = s.today_todo_lists or sorted(e for e in states if e.startswith("todo."))
            lists = []
            for entity in (t for t in todo_lists if t in states):
                try:  # one broken list must not hide the others
                    resp = await sess.call(_call("todo", "get_items", entity))
                    lists.append((entity, resp["response"][entity]["items"]))
                except Exception as err:  # noqa: BLE001
                    LOGGER.warning("today: to-do list %s failed: %s", entity, err)
            try:
                out["todo"] = build_todo(lists, now, self.tz)
            except Exception as err:  # noqa: BLE001
                LOGGER.warning("today: to-do failed: %s", err)

            try:
                notes = await sess.call({"type": "persistent_notification/get"})
                out["nt"] = build_notes(notes if isinstance(notes, list) else list((notes or {}).values()),
                                        now, self.tz)
            except Exception as err:  # noqa: BLE001
                LOGGER.warning("today: notifications failed: %s", err)

        glance = []
        bins = bins_line(flat_events, now)
        if bins:
            glance.append(bins)
        if self.rail is not None and in_windows(now, s.today_train_windows):
            try:
                crs = s.today_train_crs or s.rtt_station_crs
                line = train_line(await asyncio.wait_for(self.rail.board(crs), timeout=4))
                if line:
                    glance.append(line)
            except Exception as err:  # noqa: BLE001
                LOGGER.info("today: train line skipped: %s", err)
        sun = sun_line(sun_attrs, self.tz)
        if sun:
            glance.append(sun)
        out["gl"] = glance[:3]
        return out

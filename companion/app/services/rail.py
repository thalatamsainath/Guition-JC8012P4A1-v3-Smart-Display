# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

"""Station search and the rich rail board for the panel's train page.

- Station search runs against a bundled list of National Rail stations (name + CRS, see data/STATIONS_LICENSE.md).
- The board uses Darwin's GetDepBoardWithDetails (Rail Data Marketplace) for any station: a "hero" next train with
  calling points and coach count, the upcoming departures, and the station's disruption message.
"""
from __future__ import annotations

import asyncio
import html
import json
import logging
import re
import time
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple
from zoneinfo import ZoneInfo

from app.config import Settings
from app.services._common import LazyHttpClient, TTLCache, truncate
from app.services.darwin import parse_service

LOGGER = logging.getLogger(__name__)

_STATIONS_FILE = Path(__file__).resolve().parent.parent / "data" / "stations.json"

# Short operator names that fit the panel; others fall back to Darwin's own name.
OPERATOR_NAMES = {
    "GW": "GWR",
    "XR": "Elizabeth line",
    "HX": "Heathrow Express",
    "SW": "South Western",
    "SN": "Southern",
    "SE": "Southeastern",
    "TL": "Thameslink",
    "GN": "Great Northern",
    "LN": "London Northwestern",
    "LM": "West Midlands",
    "VT": "Avanti",
    "GR": "LNER",
    "XC": "CrossCountry",
    "CH": "Chiltern",
    "LO": "Overground",
    "LE": "Greater Anglia",
    "C2": "c2c",
    "EM": "EMR",
    "TP": "TransPennine",
    "NT": "Northern",
    "SR": "ScotRail",
    "AW": "Transport for Wales",
    "GC": "Grand Central",
    "HT": "Hull Trains",
    "LD": "Lumo",
}


def load_stations() -> List[Tuple[str, str]]:
    return [(crs, name) for crs, name in json.loads(_STATIONS_FILE.read_text())]


def search_stations(stations: List[Tuple[str, str]], query: str, limit: int = 6) -> List[Dict[str, str]]:
    """Rank: exact CRS, name starts with query, a word in the name starts with it, then anywhere in the name."""
    q = " ".join(query.lower().split())
    if not q:
        return []
    ranked: List[Tuple[int, int, str, str]] = []
    for crs, name in stations:
        low = name.lower()
        if q == crs.lower():
            rank = 0
        elif low.startswith(q):
            rank = 1
        elif any(w.startswith(q) for w in re.split(r"[\s\-'&()]+", low)):
            rank = 2
        elif q in low:
            rank = 3
        else:
            continue
        ranked.append((rank, len(name), name, crs))
    ranked.sort()
    return [{"crs": crs, "name": name} for _, _, name, crs in ranked[:limit]]


def _status(est_txt: str, cancelled: bool, delay: int, expected: Optional[datetime]) -> Tuple[str, int]:
    """-> (display text, kind 0=ok 1=late/delayed 2=cancelled)."""
    if cancelled:
        return "Cancelled", 2
    if expected is not None:
        return ("On time", 0) if delay == 0 else (f"Exp {expected.strftime('%H:%M')}", 1)
    low = est_txt.lower()
    if low == "on time":
        return "On time", 0
    if low == "delayed":
        return "Delayed", 1
    return est_txt or "--", 0


def _strip_html(raw: str) -> str:
    text = re.sub(r"<[^>]+>", " ", html.unescape(raw or ""))
    return " ".join(text.split())


def _message_text(msg: Any) -> str:
    """NRCC messages arrive as {"Value": "<p>…</p>"} (key casing varies) or plain strings."""
    if isinstance(msg, dict):
        for key, value in msg.items():
            if key.lower() in ("value", "text", "message") and isinstance(value, str):
                return value
        return next((v for v in msg.values() if isinstance(v, str)), "")
    return str(msg or "")


def _parse_services(payload: Dict[str, Any], now_local: datetime) -> List[Dict[str, Any]]:
    """Every upcoming train on a Darwin board with details, sorted by expected time (full stop lists)."""
    services: List[Dict[str, Any]] = []
    for svc in payload.get("trainServices") or []:
        service = parse_service(svc, now_local)
        if service is None:
            continue
        status, kind = _status(service.estimate, service.cancelled, service.delay_minutes, service.expected)
        op_code = service.operator_code
        call_pts: List[Dict[str, Any]] = []
        for group in svc.get("subsequentCallingPoints") or []:
            for cp in (group or {}).get("callingPoint") or []:
                st = str(cp.get("st") or "")
                et = str(cp.get("et") or "").strip()
                cp_cancelled = bool(cp.get("isCancelled")) or et.lower() == "cancelled"
                if cp_cancelled:
                    cp_status, cp_kind = "Cancelled", 2
                elif ":" in et and et != st:
                    cp_status, cp_kind = f"Exp {et}", 1
                elif et.lower() == "delayed":
                    cp_status, cp_kind = "Delayed", 1
                else:
                    cp_status, cp_kind = "On time", 0
                call_pts.append({"n": truncate(str(cp.get("locationName") or ""), 28),
                                 "t": et if ":" in et else st, "s": cp_status, "k": cp_kind})
            break  # first group is the main portion of the train
        services.append({
            "id": str(svc.get("serviceID") or ""),
            "t": service.scheduled.strftime("%H:%M"),
            "d": truncate(service.destination or "Unknown", 40),
            "v": truncate(service.via, 40),
            "from": truncate(service.origin, 40),
            "o": OPERATOR_NAMES.get(op_code, str(svc.get("operator") or op_code or "")),
            "p": service.platform,
            "s": status,
            "k": kind,
            "late": service.delay_minutes,
            "due": None if service.cancelled else service.due_minutes,
            "coaches": _safe_int(svc.get("length")),
            "reason": truncate(service.reason, 160),
            "calls": call_pts,
            "_ref": service.reference.timestamp(),
        })
    services.sort(key=lambda s: s["_ref"])
    return services


def _safe_int(val: Any) -> int:
    try:
        return int(val or 0)
    except (TypeError, ValueError):
        return 0


def parse_rich_board(payload: Dict[str, Any], now_utc: Optional[datetime] = None,
                     tz_name: str = "Europe/London", rows: int = 8, calls: int = 5) -> Dict[str, Any]:
    tz = ZoneInfo(tz_name)
    now_local = (now_utc or datetime.now(timezone.utc)).astimezone(tz)
    services = _parse_services(payload, now_local)
    hero = next((s for s in services if s["k"] != 2), None)
    upcoming = [s for s in services if s is not hero][:rows]

    def slim(s: Dict[str, Any]) -> Dict[str, Any]:
        return {k: s[k] for k in ("id", "t", "d", "v", "o", "p", "s", "k")}

    hero_out = None
    if hero is not None:
        hero_out = {k: hero[k] for k in ("id", "t", "d", "v", "o", "p", "s", "k", "late", "due", "coaches")}
        hero_out["reason"] = truncate(hero["reason"], 120)
        hero_out["calls"] = [{"n": c["n"], "t": c["t"]} for c in hero["calls"][:calls]]
        hero_out["more"] = max(0, len(hero["calls"]) - calls)

    alerts = [_strip_html(_message_text(m)) for m in (payload.get("nrccMessages") or [])]
    return {
        "crs": str(payload.get("crs") or ""),
        "name": str(payload.get("locationName") or ""),
        "alert": truncate(next((a for a in alerts if a), ""), 160),
        "hero": hero_out,
        "rows": [slim(s) for s in upcoming],
    }


def parse_train_detail(payload: Dict[str, Any], service_id: str, now_utc: Optional[datetime] = None,
                       tz_name: str = "Europe/London", max_calls: int = 40) -> Optional[Dict[str, Any]]:
    """Everything about one train on the board, for the panel's details popup."""
    tz = ZoneInfo(tz_name)
    now_local = (now_utc or datetime.now(timezone.utc)).astimezone(tz)
    for svc in _parse_services(payload, now_local):
        if svc["id"] == service_id:
            out = {k: v for k, v in svc.items() if not k.startswith("_")}
            out["calls"] = list(svc["calls"][:max_calls])
            out["station"] = str(payload.get("locationName") or "")
            return out
    return None


class RailBoard:
    """Darwin boards per station, served from cache so the panel never waits on Rail Data.

    The raw board is re-parsed on every request (cheap), so countdowns stay current. A board older than
    FRESH_S is refreshed in the background while the cached copy is returned; only a missing or very old
    board (first look at a station) is fetched while the caller waits.
    """

    FRESH_S = 30
    MAX_STALE_S = 600

    def __init__(self, settings: Settings) -> None:
        self.settings = settings
        self.stations = load_stations()
        self._by_crs = dict(self.stations)
        self._raw = TTLCache[str, Dict[str, Any]](32)
        self._refreshing: Dict[str, asyncio.Task[Dict[str, Any]]] = {}
        self._http = LazyHttpClient(timeout=8.0)

    async def aclose(self) -> None:
        tasks = list(self._refreshing.values())
        self._refreshing.clear()
        for t in tasks:
            t.cancel()
        if tasks:
            await asyncio.gather(*tasks, return_exceptions=True)
        await self._http.aclose()

    def station_name(self, crs: str) -> Optional[str]:
        return self._by_crs.get(crs.upper())

    async def _fetch(self, crs: str) -> Dict[str, Any]:
        base = self.settings.raildata_board_url.rstrip("/").rsplit("/", 1)[0]
        resp = await self._http().get(
            f"{base}/GetDepBoardWithDetails/{crs}",
            params={"numRows": "10", "timeWindow": "120"},
            headers={"x-apikey": self.settings.raildata_api_key},
        )
        resp.raise_for_status()
        payload = resp.json()
        self._raw.put(crs, payload)
        return payload

    def _refresh(self, crs: str) -> asyncio.Task[Dict[str, Any]]:
        task = self._refreshing.get(crs)
        if task is not None:
            return task
        task = asyncio.create_task(self._fetch(crs))
        self._refreshing[crs] = task

        def done(completed: asyncio.Task[Dict[str, Any]]) -> None:
            if self._refreshing.get(crs) is completed:
                self._refreshing.pop(crs)
            if not completed.cancelled():
                exc = completed.exception()
                if exc is not None:
                    # Background failures leave the stale board available.
                    LOGGER.warning("rail board refresh failed for %s: %s", crs, exc)

        task.add_done_callback(done)
        return task

    async def board(self, crs: str) -> Dict[str, Any]:
        crs = crs.upper()
        cached = self._raw.entry(crs)
        if cached is None or time.time() - cached[0] > self.MAX_STALE_S:
            raw = await asyncio.shield(self._refresh(crs))
        else:
            stored_at, raw = cached
            if time.time() - stored_at >= self.FRESH_S:
                self._refresh(crs)
        board = parse_rich_board(raw, tz_name=self.settings.app_timezone)
        if not board["name"]:
            board["name"] = self.station_name(crs) or crs
        board["crs"] = crs
        return board

    async def train(self, crs: str, service_id: str) -> Optional[Dict[str, Any]]:
        """Details for one train from the station's board (refetched at most once per FRESH_S on a miss)."""
        crs = crs.upper()
        cached = self._raw.entry(crs)
        if cached is None:
            raw = await asyncio.shield(self._refresh(crs))
            return parse_train_detail(raw, service_id, tz_name=self.settings.app_timezone)
        stored_at, raw = cached
        detail = parse_train_detail(raw, service_id, tz_name=self.settings.app_timezone)
        if detail is None and time.time() - stored_at >= self.FRESH_S:
            raw = await asyncio.shield(self._refresh(crs))
            detail = parse_train_detail(raw, service_id, tz_name=self.settings.app_timezone)
        return detail

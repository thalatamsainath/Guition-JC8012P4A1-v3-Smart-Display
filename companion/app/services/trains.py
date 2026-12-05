# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

import asyncio
import time
from dataclasses import dataclass
from datetime import datetime, timezone
from email.utils import parsedate_to_datetime
from typing import Any, Dict, List, Optional, Tuple
from zoneinfo import ZoneInfo

from app.config import Settings
from app.services._common import LazyHttpClient
from app.services.darwin import parse_service

RTT_AUTH_URL = "https://data.rtt.io/api/get_access_token"
RTT_LOCATION_URL = "https://data.rtt.io/rtt/location"


def _parse_retry_after(raw: Optional[str], default: int = 300) -> int:
    """Parse HTTP Retry-After header (seconds or HTTP-date), falling back safely."""
    if not raw:
        return default
    val = raw.strip()
    try:
        return max(0, int(val))
    except ValueError:
        pass
    try:
        dt = parsedate_to_datetime(val)
        if dt.tzinfo is None:
            dt = dt.replace(tzinfo=timezone.utc)
        return max(0, int((dt - datetime.now(timezone.utc)).total_seconds()))
    except (TypeError, ValueError):
        return default

OPERATOR_LABELS = {
    "GW": "GWR",
    "XR": "ELIZ",
    "HX": "HXP",
    "SW": "SWR",
    "SN": "STH",
    "SE": "SET",
    "TL": "THL",
    "LN": "LNR",
    "VT": "AVT",
    "GR": "LNER",
}


@dataclass
class TrainRow:
    destination: str
    scheduled: str
    expected: str
    due_minutes: Optional[int]
    delay_minutes: int
    platform: str
    operator: str
    cancelled: bool
    reason: str = ""

    def format_compact(self) -> str:
        plat = f"P{self.platform}" if self.platform else "P-"
        if self.cancelled:
            return f"{self.scheduled} {self.destination[:18]}  CANC  {plat}"
        due = f"{self.due_minutes}m" if self.due_minutes is not None else self.expected
        delay = f" +{self.delay_minutes}" if self.delay_minutes > 0 else ""
        return f"{due:>4}  {self.destination[:18]:<18}  {self.operator:<4} {plat}{delay}"


def is_within_active_hours(now_local: datetime, start_hhmm: str, end_hhmm: str) -> bool:
    """Supports normal daytime windows (06:00-23:00) and overnight windows."""
    sh, sm = (int(x) for x in start_hhmm.split(":"))
    eh, em = (int(x) for x in end_hhmm.split(":"))
    cur = now_local.hour * 60 + now_local.minute
    start = sh * 60 + sm
    end = eh * 60 + em
    if start == end:
        return True
    if start < end:
        return start <= cur < end
    return cur >= start or cur < end


def _parse_iso_to_local(raw: Optional[str], tz: ZoneInfo) -> Optional[datetime]:
    if not raw:
        return None
    s = raw.strip()
    if s.endswith("Z"):
        s = s[:-1] + "+00:00"
    try:
        dt = datetime.fromisoformat(s)
    except ValueError:
        return None
    if dt.tzinfo is None:
        return dt.replace(tzinfo=tz)
    return dt.astimezone(tz)


def parse_rtt_services(
    payload: Dict[str, Any],
    mode: str = "departures",
    operators: str = "all",
    now_utc: Optional[datetime] = None,
    tz_name: str = "Europe/London",
) -> List[TrainRow]:
    """Parse Realtime Trains next-gen /rtt/location JSON into ordered TrainRows."""
    tz = ZoneInfo(tz_name)
    now_local = (now_utc or datetime.now(timezone.utc)).astimezone(tz)
    op_filter = {x.strip().upper() for x in operators.split(",") if x.strip()} if operators != "all" else set()

    services = payload.get("services") or []
    running: List[Tuple[float, TrainRow]] = []
    cancelled_rows: List[Tuple[float, TrainRow]] = []

    for svc in services:
        if svc.get("isPassenger") is False:
            continue
        loc = svc.get("locationDetail") or svc
        op_code = str(svc.get("atocCode") or svc.get("operatorCode") or "").upper()
        op_label = OPERATOR_LABELS.get(op_code, op_code or "RAIL")
        if op_filter and op_code not in op_filter and op_label.upper() not in op_filter:
            continue

        is_dep = mode != "arrivals"
        sched_raw = (
            loc.get("gbttBookedDeparture")
            or loc.get("scheduledDeparture")
            or loc.get("departure", {}).get("scheduled")
            if is_dep
            else loc.get("gbttBookedArrival")
            or loc.get("scheduledArrival")
            or loc.get("arrival", {}).get("scheduled")
        )
        exp_raw = (
            loc.get("realtimeDeparture")
            or loc.get("expectedDeparture")
            or loc.get("departure", {}).get("forecast")
            or sched_raw
            if is_dep
            else loc.get("realtimeArrival")
            or loc.get("expectedArrival")
            or loc.get("arrival", {}).get("forecast")
            or sched_raw
        )

        sched_dt = _parse_iso_to_local(sched_raw, tz)
        exp_dt = _parse_iso_to_local(exp_raw, tz) or sched_dt
        if sched_dt is None and exp_dt is None:
            continue

        ref_dt = exp_dt or sched_dt
        assert ref_dt is not None
        due_min = int((ref_dt - now_local).total_seconds() // 60)
        if due_min < -1:
            continue

        delay_min = 0
        if sched_dt and exp_dt:
            delay_min = max(0, int((exp_dt - sched_dt).total_seconds() // 60))

        endpoints = loc.get("destination" if is_dep else "origin") or svc.get("destination" if is_dep else "origin") or []
        if isinstance(endpoints, list) and endpoints:
            dest_name = str(endpoints[0].get("description") or endpoints[0].get("name") or "Unknown")
        elif isinstance(endpoints, dict):
            dest_name = str(endpoints.get("description") or endpoints.get("name") or "Unknown")
        else:
            dest_name = str(endpoints or "Unknown")

        cancelled = bool(loc.get("cancelReasonCode") or loc.get("cancelled") or svc.get("cancelled"))
        reason = str(
            loc.get("cancelReasonLongText")
            or loc.get("delayReasonLongText")
            or loc.get("reason")
            or ""
        ).strip()
        if reason.lower() in {"unknown cause", "unknown"}:
            reason = ""

        row = TrainRow(
            destination=dest_name,
            scheduled=sched_dt.strftime("%H:%M") if sched_dt else "--:--",
            expected=exp_dt.strftime("%H:%M") if exp_dt else "TBC",
            due_minutes=max(0, due_min) if not cancelled else None,
            delay_minutes=delay_min,
            platform=str(loc.get("platform") or ""),
            operator=op_label,
            cancelled=cancelled,
            reason=reason,
        )
        key = ref_dt.timestamp()
        if cancelled:
            cancelled_rows.append((key, row))
        else:
            running.append((key, row))

    return order_rows(running, cancelled_rows)


def order_rows(
    running: List[Tuple[float, TrainRow]],
    cancelled_rows: List[Tuple[float, TrainRow]],
) -> List[TrainRow]:
    """Cancelled services never take row 1 (Next Train), but the earliest upcoming cancellation stays visible
    in the lower rows (matches esp-display-lab)."""
    running.sort(key=lambda item: item[0])
    cancelled_rows.sort(key=lambda item: item[0])
    ordered = [r for _, r in running[:6]]
    if cancelled_rows:
        insert_idx = min(2, len(ordered))
        ordered.insert(insert_idx, cancelled_rows[0][1])
    return ordered[:6]


def parse_ldb_services(
    payload: Dict[str, Any],
    mode: str = "departures",
    operators: str = "all",
    now_utc: Optional[datetime] = None,
    tz_name: str = "Europe/London",
) -> List[TrainRow]:
    """Parse a Darwin LDBWS board (Rail Data Marketplace) into ordered TrainRows.

    Times are local "HH:MM". Estimates (etd/eta) are "On time", "Delayed", "Cancelled" or "HH:MM".
    """
    tz = ZoneInfo(tz_name)
    now_local = (now_utc or datetime.now(timezone.utc)).astimezone(tz)
    op_filter = {x.strip().upper() for x in operators.split(",") if x.strip()} if operators != "all" else set()
    is_dep = mode != "arrivals"

    running: List[Tuple[float, TrainRow]] = []
    cancelled_rows: List[Tuple[float, TrainRow]] = []
    for svc in payload.get("trainServices") or []:
        service = parse_service(svc, now_local, departures=is_dep)
        if service is None:
            continue
        op_code = service.operator_code
        op_label = OPERATOR_LABELS.get(op_code, op_code or "RAIL")
        if op_filter and op_code not in op_filter and op_label.upper() not in op_filter:
            continue
        end = service.destination if is_dep else service.origin
        expected = service.expected.strftime("%H:%M") if service.expected else (service.estimate or "TBC")
        row = TrainRow(
            destination=end or "Unknown",
            scheduled=service.scheduled.strftime("%H:%M"),
            expected="Cancelled" if service.cancelled else expected,
            due_minutes=None if service.cancelled else service.due_minutes,
            delay_minutes=service.delay_minutes,
            platform=service.platform,
            operator=op_label,
            cancelled=service.cancelled,
            reason=service.reason,
        )
        (cancelled_rows if service.cancelled else running).append((service.reference.timestamp(), row))
    return order_rows(running, cancelled_rows)


def _header_ci(headers: Dict[str, str], name: str) -> Optional[str]:
    target = name.lower()
    for key, value in headers.items():
        if key.lower() == target:
            return value
    return None


class RealtimeTrainsClient:
    def __init__(self, settings: Settings) -> None:
        self.settings = settings
        self._access_token: str = ""
        self._token_expiry: float = 0.0
        self._backoff_until: float = 0.0
        self._cache: Optional[Dict[str, Any]] = None
        self._cache_ts: float = 0.0
        self._lock: Optional[asyncio.Lock] = None
        self._http = LazyHttpClient(timeout=8.0)

    async def aclose(self) -> None:
        await self._http.aclose()

    async def _ensure_access_token(self, client: Any) -> str:
        now = time.time()
        if self._access_token and now < (self._token_expiry - 60):
            return self._access_token
        resp = await client.get(
            RTT_AUTH_URL,
            headers={"Authorization": f"Bearer {self.settings.rtt_refresh_token}"},
        )
        resp.raise_for_status()
        data = resp.json()
        self._access_token = str(data.get("token") or data.get("access_token") or "")
        ttl = int(data.get("expires_in", 3600))
        self._token_expiry = now + max(120, ttl)
        return self._access_token

    def _format_board(self, rows: List[TrainRow], status: str) -> Dict[str, Any]:
        primary = rows[0] if rows else None
        return {
            "station": self.settings.rtt_station_crs,
            "provider": self.provider,
            "mode": self.settings.rtt_board_mode,
            "status": status,
            "next_dest": primary.destination if primary else "No running train",
            "next_due": f"{primary.due_minutes} min" if (primary and primary.due_minutes is not None) else "--",
            "next_expected": primary.expected if primary else "--:--",
            "next_platform": f"Plat {primary.platform}" if (primary and primary.platform) else "Plat -",
            "next_operator": primary.operator if primary else "",
            "next_delay_min": primary.delay_minutes if primary else 0,
            "next_reason": primary.reason if primary else "",
            "row2": rows[1].format_compact() if len(rows) > 1 else "",
            "row3": rows[2].format_compact() if len(rows) > 2 else "",
            "row4": rows[3].format_compact() if len(rows) > 3 else "",
            "count": len(rows),
        }

    @property
    def provider(self) -> str:
        return self.settings.train_provider

    def _configured(self) -> bool:
        if self.provider == "raildata":
            return bool(self.settings.raildata_api_key)
        return bool(self.settings.rtt_refresh_token)

    async def _fetch_raildata(self, client: Any) -> Tuple[int, List[TrainRow], Dict[str, str]]:
        url = f"{self.settings.raildata_board_url.rstrip('/')}/{self.settings.rtt_station_crs}"
        resp = await client.get(
            url,
            params={"numRows": "10", "timeWindow": "120"},
            headers={"x-apikey": self.settings.raildata_api_key},
        )
        if resp.status_code != 200:
            return resp.status_code, [], dict(resp.headers)
        rows = parse_ldb_services(
            resp.json(),
            mode=self.settings.rtt_board_mode,
            operators=self.settings.rtt_operators,
            tz_name=self.settings.app_timezone,
        )
        return 200, rows, dict(resp.headers)

    async def get_board(self, force: bool = False) -> Dict[str, Any]:
        now = time.time()
        tz = ZoneInfo(self.settings.app_timezone)
        now_local = datetime.now(timezone.utc).astimezone(tz)

        if not self._configured():
            return self._format_board([], "unconfigured")

        # Active hours only protect Realtime Trains' tight free quota; the Rail Data Marketplace board polls all day.
        if self.provider == "rtt" and not is_within_active_hours(
            now_local, self.settings.rtt_active_start, self.settings.rtt_active_end
        ):
            return self._format_board([], "paused_outside_hours")

        if now < self._backoff_until:
            return self._cache or self._format_board([], "rate_limited")

        if not force and self._cache is not None and (now - self._cache_ts) < self.settings.rtt_refresh_seconds:
            return self._cache

        if self._lock is None:
            self._lock = asyncio.Lock()
        async with self._lock:
            now = time.time()
            if now < self._backoff_until:
                return self._cache or self._format_board([], "rate_limited")
            if not force and self._cache is not None and (now - self._cache_ts) < self.settings.rtt_refresh_seconds:
                return self._cache

            try:
                client = self._http()
                if self.provider == "raildata":
                    status, rows, headers = await self._fetch_raildata(client)
                    if status == 429:
                        retry_after = _parse_retry_after(_header_ci(headers, "retry-after"))
                        self._backoff_until = time.time() + max(60, retry_after)
                        return self._cache or self._format_board([], "rate_limited")
                    if status != 200:
                        return self._cache or self._format_board([], f"http_{status}")
                    board = self._format_board(rows, "ok" if rows else "empty")
                    self._cache = board
                    self._cache_ts = now
                    return board
                token = await self._ensure_access_token(client)
                resp = await client.get(
                    RTT_LOCATION_URL,
                    params={
                        "code": f"gb-nr:{self.settings.rtt_station_crs}",
                        "timeWindow": "60",
                        "timeTolerance": "true",
                    },
                    headers={"Authorization": f"Bearer {token}"},
                )
                if resp.status_code == 429:
                    retry_after = _parse_retry_after(resp.headers.get("Retry-After"))
                    self._backoff_until = time.time() + max(60, retry_after)
                    return self._cache or self._format_board([], "rate_limited")
                if resp.status_code == 204:
                    board = self._format_board([], "empty")
                else:
                    resp.raise_for_status()
                    rows = parse_rtt_services(
                        resp.json(),
                        mode=self.settings.rtt_board_mode,
                        operators=self.settings.rtt_operators,
                        tz_name=self.settings.app_timezone,
                    )
                    board = self._format_board(rows, "ok")
                self._cache = board
                self._cache_ts = now
                return board
            except Exception:
                return self._cache or self._format_board([], "error")

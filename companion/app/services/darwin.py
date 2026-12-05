# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

from dataclasses import dataclass
from datetime import datetime, timedelta
from typing import Any, Optional


def _text(value: Any) -> str:
    """Darwin reason fields are plain strings in LDBWS JSON, but tolerate {"value": ...}/{"text": ...} too."""
    if isinstance(value, dict):
        value = value.get("value") or value.get("text") or value.get("reason") or ""
    return str(value or "").strip()


def _hhmm_near(hhmm: str, now_local: datetime) -> Optional[datetime]:
    """'08:05' -> today's (or, across midnight, tomorrow's/yesterday's) local datetime nearest to now."""
    try:
        h, m = (int(x) for x in hhmm.strip().split(":")[:2])
        dt = now_local.replace(hour=h, minute=m, second=0, microsecond=0)
    except (ValueError, AttributeError):
        return None
    delta = (dt - now_local).total_seconds()
    if delta < -12 * 3600:
        dt += timedelta(days=1)
    elif delta > 12 * 3600:
        dt -= timedelta(days=1)
    return dt


@dataclass(frozen=True)
class DarwinService:
    scheduled: datetime
    expected: Optional[datetime]
    estimate: str
    reference: datetime
    due_minutes: int
    delay_minutes: int
    cancelled: bool
    reason: str
    operator_code: str
    platform: str
    destination: str
    origin: str
    via: str


def _locations(value: Any) -> list[dict[str, Any]]:
    if isinstance(value, dict):
        return [value]
    return [entry for entry in (value or []) if isinstance(entry, dict)]


def _names(locations: list[dict[str, Any]]) -> str:
    names = [str(entry.get("locationName") or "").strip() for entry in locations]
    return " & ".join(name for name in names if name)


def parse_service(data: dict[str, Any], now: datetime, departures: bool = True) -> Optional[DarwinService]:
    if str(data.get("serviceType") or "train").lower() != "train":
        return None
    scheduled = _hhmm_near(str(data.get("std" if departures else "sta") or ""), now)
    if scheduled is None:
        return None
    estimate = str(data.get("etd" if departures else "eta") or "").strip()
    cancelled = bool(data.get("isCancelled")) or estimate.lower() == "cancelled"
    expected = _hhmm_near(estimate, now) if ":" in estimate else None
    if expected is None and estimate.lower() == "on time":
        expected = scheduled
    reference = expected or scheduled
    due = int((reference - now).total_seconds() // 60)
    if due < -1:
        return None
    delay = max(0, int((reference - scheduled).total_seconds() // 60))
    reason = _text(data.get("cancelReason") if cancelled else data.get("delayReason"))
    if reason.lower() in {"unknown cause", "unknown"}:
        reason = ""
    destinations = _locations(data.get("destination"))
    return DarwinService(
        scheduled, expected, estimate, reference, max(0, due), delay, cancelled, reason,
        str(data.get("operatorCode") or "").upper(), str(data.get("platform") or ""),
        _names(destinations), _names(_locations(data.get("origin"))),
        next((str(entry["via"]) for entry in destinations if entry.get("via")), ""),
    )

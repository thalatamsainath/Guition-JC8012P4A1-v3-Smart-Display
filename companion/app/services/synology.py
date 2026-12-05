# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

"""Minimal Synology DSM Web API client: storage stats and shutdown.

Uses the same API as the DSM web UI. Needs a DSM account in the administrators group (storage info and
shutdown are admin-only) with 2-factor auth disabled for that account.
"""
from __future__ import annotations

from typing import Any, Dict, List, Optional, Tuple

from app.services._common import average_drive_temperature, to_float

TB = 1_000_000_000_000  # DSM's Storage Manager reports decimal TB
# DSM 7 refuses logins for arbitrary session names with error 402; "webui" is what DSM's own UI uses.
DSM_SESSION = "webui"


def _fmt_tb(num_bytes: Optional[float]) -> str:
    if num_bytes is None:
        return ""
    return f"{num_bytes / TB:.1f}"


def parse_storage_info(data: Dict[str, Any]) -> Dict[str, Any]:
    """Turn SYNO.Storage.CGI.Storage load_info `data` into the snapshot fields.

    Tolerates missing keys and string/number sizes. Volumes are taken in DSM's order (volume_1, volume_2).
    """
    out: Dict[str, Any] = {
        "volume1_used_tb": "",
        "volume1_total_tb": "",
        "volume1_status": "",
        "volume2_used_tb": "",
        "volume2_total_tb": "",
        "volume2_status": "",
        "avg_drive_temp_c": None,
    }
    volumes: List[Dict[str, Any]] = [v for v in data.get("volumes") or [] if isinstance(v, dict)]
    for idx, vol in enumerate(volumes[:2], start=1):
        size = vol.get("size") or {}
        out[f"volume{idx}_used_tb"] = _fmt_tb(to_float(size.get("used")))
        out[f"volume{idx}_total_tb"] = _fmt_tb(to_float(size.get("total")))
        out[f"volume{idx}_status"] = str(vol.get("status") or "")

    out["avg_drive_temp_c"] = average_drive_temperature(
        d.get("temp") for d in data.get("disks") or [] if isinstance(d, dict)
    )
    return out


def sum_volumes(*volumes: Tuple[str, str]) -> Tuple[str, str]:
    """Add up (used_tb, total_tb) pairs, skipping blanks; returns ("", "") when nothing is known."""
    used = [to_float(u) for u, t in volumes if u and t]
    total = [to_float(t) for u, t in volumes if u and t]
    if not total or None in used or None in total:
        return "", ""
    return f"{sum(used):.1f}", f"{sum(total):.1f}"


def format_detail(used_tb: str, total_tb: str, temp_c: Optional[float]) -> str:
    """'3.2 of 7.3 TB  ·  34 °C', omitting whatever is unknown (never 'None' or '/TB')."""
    parts: List[str] = []
    if used_tb and total_tb:
        parts.append(f"{used_tb} of {total_tb} TB")
    elif total_tb:
        parts.append(f"{total_tb} TB")
    if temp_c is not None:
        parts.append(f"{temp_c:.0f} °C")
    return "  ·  ".join(parts)


class DsmClient:
    def __init__(self, base_url: str, username: str, password: str, verify_tls: bool = False) -> None:
        self.base_url = base_url.rstrip("/")
        self.username = username
        self.password = password
        self.verify_tls = verify_tls

    @property
    def configured(self) -> bool:
        return bool(self.base_url and self.username and self.password)

    async def _api_info(self, client: Any) -> Dict[str, Dict[str, Any]]:
        r = await client.get(
            f"{self.base_url}/webapi/query.cgi",
            params={
                "api": "SYNO.API.Info",
                "version": "1",
                "method": "query",
                "query": "SYNO.API.Auth,SYNO.Storage.CGI.Storage,SYNO.Core.System",
            },
        )
        r.raise_for_status()
        return r.json().get("data") or {}

    async def _call(self, client: Any, info: Dict[str, Dict[str, Any]], api: str, method: str,
                    sid: str = "", max_version: int = 99, **extra: str) -> Dict[str, Any]:
        meta = info.get(api) or {}
        path = meta.get("path", "entry.cgi")
        version = str(min(int(meta.get("maxVersion", 1)), max_version))
        form = {"api": api, "version": version, "method": method, **extra}
        if sid:
            form["_sid"] = sid
        r = await client.post(f"{self.base_url}/webapi/{path}", data=form)
        r.raise_for_status()
        body = r.json()
        if not body.get("success"):
            raise RuntimeError(f"{api}.{method} failed: {body.get('error')}")
        return body.get("data") or {}

    async def _session(self, client: Any) -> Tuple[Dict[str, Dict[str, Any]], str]:
        info = await self._api_info(client)
        data = await self._call(
            client, info, "SYNO.API.Auth", "login", max_version=6,
            account=self.username, passwd=self.password, session=DSM_SESSION, format="sid",
        )
        return info, data["sid"]

    async def _logout(self, client: Any, info: Dict[str, Dict[str, Any]], sid: str) -> None:
        try:
            await self._call(client, info, "SYNO.API.Auth", "logout", sid=sid, max_version=6, session=DSM_SESSION)
        except Exception:
            pass

    async def storage_stats(self) -> Dict[str, Any]:
        import httpx

        async with httpx.AsyncClient(verify=self.verify_tls, timeout=8.0) as client:
            info, sid = await self._session(client)
            try:
                data = await self._call(client, info, "SYNO.Storage.CGI.Storage", "load_info", sid=sid, max_version=1)
            finally:
                await self._logout(client, info, sid)
        return parse_storage_info(data)

    async def shutdown(self) -> None:
        import httpx

        async with httpx.AsyncClient(verify=self.verify_tls, timeout=8.0) as client:
            info, sid = await self._session(client)
            # No logout: the NAS is going down and may drop the connection mid-reply.
            await self._call(client, info, "SYNO.Core.System", "shutdown", sid=sid, max_version=1)

# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

import asyncio
import json
import logging
import os
import re
import socket
import time
from dataclasses import dataclass
from typing import Any, Dict, List, Optional, Tuple

from app.config import Settings
from app.services._common import LazyHttpClient, average_drive_temperature, to_float
from app.services.synology import DsmClient, format_detail, sum_volumes

log = logging.getLogger(__name__)

# Storage fields kept on disk so the panel can show the last volumes while the NAS sleeps.
_SYNOLOGY_STORED = (
    "stats_ts", "volume1_used_tb", "volume1_total_tb", "volume1_status",
    "volume2_used_tb", "volume2_total_tb", "volume2_status", "avg_drive_temp_c",
)


@dataclass
class NodeMetric:
    name: str
    online: bool
    cpu_pct: Optional[float] = None
    ram_pct: Optional[float] = None
    temp_c: Optional[float] = None

    def to_dict(self) -> Dict[str, Any]:
        return {
            "name": self.name,
            "online": self.online,
            "cpu_pct": round(self.cpu_pct, 1) if self.cpu_pct is not None else None,
            "ram_pct": round(self.ram_pct, 1) if self.ram_pct is not None else None,
            "temp_c": round(self.temp_c, 1) if self.temp_c is not None else None,
        }


def parse_cluster_resources(data: Optional[List[Dict[str, Any]]], node_names: List[str]) -> Dict[str, Any]:
    """Roll Proxmox /cluster/resources up into cluster-wide CPU/RAM and running/stopped VM and LXC counts.

    CPU is weighted by each node's core count; templates are not counted as guests.
    """
    out: Dict[str, Any] = {
        "configured": data is not None,
        "nodes_online": 0,
        "nodes_total": len(node_names),
        "nodes": [{"name": n, "online": False} for n in node_names],
        "cores": 0,
        "cpu_pct": None,
        "ram_pct": None,
        "mem_used_gb": None,
        "mem_total_gb": None,
        "vms": {"running": 0, "stopped": 0},
        "lxc": {"running": 0, "stopped": 0},
        "node_metrics": [NodeMetric(name=n, online=False).to_dict() for n in node_names],
    }
    if data is None:
        return out
    nodes = [r for r in data if r.get("type") == "node"]
    by_name = {str(r.get("node")): r for r in nodes}
    names = node_names + sorted(n for n in by_name if n not in node_names)
    out["nodes_total"] = len(names)
    out["nodes"], out["node_metrics"] = [], []
    cpu_weighted = cores = mem = maxmem = 0.0
    for name in names:
        r = by_name.get(name, {})
        online = r.get("status") == "online"
        out["nodes"].append({"name": name, "online": online})
        if not online:
            out["node_metrics"].append(NodeMetric(name=name, online=False).to_dict())
            continue
        n_cores = float(r.get("maxcpu") or 0)
        n_mem, n_max = float(r.get("mem") or 0), float(r.get("maxmem") or 0)
        cpu_weighted += float(r.get("cpu") or 0) * n_cores
        cores += n_cores
        mem += n_mem
        maxmem += n_max
        out["node_metrics"].append(NodeMetric(
            name=name, online=True, cpu_pct=float(r.get("cpu") or 0) * 100.0,
            ram_pct=(n_mem / n_max * 100.0) if n_max else None).to_dict())
    out["nodes_online"] = sum(1 for n in out["nodes"] if n["online"])
    out["cores"] = int(cores)
    if cores:
        out["cpu_pct"] = round(cpu_weighted / cores * 100.0, 1)
    if maxmem:
        out["ram_pct"] = round(mem / maxmem * 100.0, 1)
        out["mem_used_gb"] = round(mem / 1024 ** 3, 1)
        out["mem_total_gb"] = round(maxmem / 1024 ** 3, 1)
    for r in data:
        kind = {"qemu": "vms", "lxc": "lxc"}.get(str(r.get("type")))
        if kind is None or r.get("template"):
            continue
        out[kind]["running" if r.get("status") == "running" else "stopped"] += 1
    return out


@dataclass
class SynologySnapshot:
    awake: bool = False
    last_seen_ts: Optional[float] = None
    stats_ts: Optional[float] = None  # when the volume/temperature figures were taken
    volume1_used_tb: str = ""
    volume1_total_tb: str = ""
    volume1_status: str = ""
    volume2_used_tb: str = ""
    volume2_total_tb: str = ""
    volume2_status: str = ""
    avg_drive_temp_c: Optional[float] = None
    warnings: str = ""

    def to_dict(self) -> Dict[str, Any]:
        status = "AWAKE" if self.awake else "SLEEPING"
        if self.warnings:
            status = "WARNING"
        detail = ""
        if self.awake:
            used, total = sum_volumes(
                (self.volume1_used_tb, self.volume1_total_tb), (self.volume2_used_tb, self.volume2_total_tb)
            )
            detail = format_detail(used, total, self.avg_drive_temp_c)
        return {
            "awake": self.awake,
            "status": status,
            "detail": detail,
            "last_seen_ts": self.last_seen_ts,
            "stats_ts": self.stats_ts,
            "volume1_used_tb": self.volume1_used_tb,
            "volume1_total_tb": self.volume1_total_tb,
            "volume1_status": self.volume1_status,
            "volume2_used_tb": self.volume2_used_tb,
            "volume2_total_tb": self.volume2_total_tb,
            "volume2_status": self.volume2_status,
            "avg_drive_temp_c": self.avg_drive_temp_c,
            "warnings": self.warnings,
        }


def _first_number(value: Any) -> Optional[float]:
    """First number in a value such as "9.1 ms" or "0.0 %"."""
    if isinstance(value, (int, float)):
        return float(value)
    match = re.search(r"-?\d+(?:\.\d+)?", str(value or ""))
    return float(match.group()) if match else None


def parse_uptime_seconds(raw: Any) -> Optional[int]:
    """OPNsense uptime text ("12 days, 04:13:22", "1 day, 3:20", "04:13:22") or plain seconds."""
    if raw is None or isinstance(raw, bool):
        return None
    if isinstance(raw, (int, float)):
        return int(raw) if raw >= 0 else None
    text = str(raw).strip()
    if text.isdigit():
        return int(text)
    match = re.match(r"^(?:(\d+)\s*days?,?\s*)?(\d+):(\d{2})(?::(\d{2}))?$", text)
    if not match:
        return None
    days, hours, minutes, seconds = match.groups()
    return int(days or 0) * 86400 + int(hours) * 3600 + int(minutes) * 60 + int(seconds or 0)


def parse_gateway_status(data: Any, wan_interface: str) -> Dict[str, Any]:
    """Pick the WAN gateway from /api/routes/gateway/status and read its state, delay and loss."""
    items = data.get("items") if isinstance(data, dict) else None
    items = [i for i in (items or []) if isinstance(i, dict)]
    want = wan_interface.lower()
    matches = [i for i in items if want and want in str(i.get("name", "")).lower()] or items
    # Prefer an IPv4 gateway (WAN_PPPOE over WAN_DHCP6): the IPv6 one is often link-local and unmonitored.
    matches.sort(key=lambda i: ":" in str(i.get("address", "")))
    pick = matches[0] if matches else None
    if pick is None:
        return {"gateway_online": None, "gateway_delay_ms": None, "gateway_loss_pct": None}
    status = str(pick.get("status", "")).lower()
    translated = str(pick.get("status_translated", "")).lower()
    return {
        "gateway_online": status in {"none", "online"} or translated == "online",
        "gateway_delay_ms": _first_number(pick.get("delay")),
        "gateway_loss_pct": _first_number(pick.get("loss")),
    }


def compute_wan_rates_mbps(
    prev: Optional[Tuple[float, int, int]],
    curr: Tuple[float, int, int],
) -> Tuple[Optional[float], Optional[float]]:
    """Compute (down_mbps, up_mbps) from (timestamp, rx_bytes, tx_bytes) samples."""
    if prev is None:
        return None, None
    dt = curr[0] - prev[0]
    if dt <= 0.5:
        return None, None
    rx_delta = curr[1] - prev[1]
    tx_delta = curr[2] - prev[2]
    if rx_delta < 0 or tx_delta < 0:
        return None, None
    down_mbps = round((rx_delta * 8.0) / (dt * 1_000_000.0), 2)
    up_mbps = round((tx_delta * 8.0) / (dt * 1_000_000.0), 2)
    return down_mbps, up_mbps


def parse_drive_temps(raw: str) -> Optional[float]:
    """Match esp-display-lab's Synology average physical-drive temperature math."""
    return average_drive_temperature(raw.split(","))


def normalize_prometheus_node_metrics(
    cpu_vector: List[Dict[str, Any]],
    mem_vector: List[Dict[str, Any]],
    ready_vector: List[Dict[str, Any]],
) -> List[NodeMetric]:
    """Merge PromQL instant-query result vectors by node name."""
    nodes: Dict[str, NodeMetric] = {}

    def _node_key(metric: Dict[str, Any]) -> str:
        raw = metric.get("node") or metric.get("instance") or "unknown"
        return str(raw).split(":")[0]

    for row in ready_vector:
        name = _node_key(row.get("metric", {}))
        val = to_float(row.get("value", [0, "0"])[1])
        online = val is not None and val >= 1.0
        nodes.setdefault(name, NodeMetric(name=name, online=online)).online = online

    for row in cpu_vector:
        name = _node_key(row.get("metric", {}))
        val = to_float(row.get("value", [0, "0"])[1])
        nodes.setdefault(name, NodeMetric(name=name, online=True)).cpu_pct = (
            max(0.0, min(100.0, val)) if val is not None else None
        )

    for row in mem_vector:
        name = _node_key(row.get("metric", {}))
        val = to_float(row.get("value", [0, "0"])[1])
        nodes.setdefault(name, NodeMetric(name=name, online=True)).ram_pct = (
            max(0.0, min(100.0, val)) if val is not None else None
        )

    return [nodes[k] for k in sorted(nodes.keys())]


class HomelabAggregator:
    def __init__(self, settings: Settings) -> None:
        self.settings = settings
        self._last_wan_sample: Optional[Tuple[float, int, int]] = None
        self._last_proxmox_url: Optional[str] = None
        self._synology = SynologySnapshot()
        self._synology_revision = 0
        self._state_path = os.path.join(settings.state_dir, "homelab_state.json") if settings.state_dir else ""
        self._load_synology_state()
        self._synology_next_stats_ts: float = 0.0
        self._dsm = DsmClient(
            f"https://{settings.synology_host}:{settings.synology_port}",
            settings.synology_username,
            settings.synology_password,
            settings.synology_verify_tls,
        )
        self._cache: Optional[Dict[str, Any]] = None
        self._cache_ts: float = 0.0
        self._lock: Optional[asyncio.Lock] = None
        self._clients: Dict[bool, LazyHttpClient] = {}

    def _http(self, verify: bool = True) -> Any:
        if verify not in self._clients:
            self._clients[verify] = LazyHttpClient(verify=verify)
        return self._clients[verify]()

    async def aclose(self) -> None:
        clients = list(self._clients.values())
        self._clients.clear()
        if clients:
            await asyncio.gather(*(c.aclose() for c in clients), return_exceptions=True)

    def _load_synology_state(self) -> None:
        if not self._state_path:
            return
        try:
            with open(self._state_path, encoding="utf-8") as fh:
                stored = json.load(fh).get("synology", {})
        except (OSError, ValueError, AttributeError):
            return
        for key in _SYNOLOGY_STORED:
            if key in stored:
                setattr(self._synology, key, stored[key])

    def _save_synology_state(self) -> None:
        if not self._state_path:
            return
        data = {"synology": {key: getattr(self._synology, key) for key in _SYNOLOGY_STORED}}
        tmp = self._state_path + ".tmp"
        try:
            with open(tmp, "w", encoding="utf-8") as fh:
                json.dump(data, fh)
            os.replace(tmp, self._state_path)
        except OSError as exc:
            log.debug("Could not save homelab state to %s: %s", self._state_path, exc)

    def ingest_synology_push(self, payload: Dict[str, str]) -> Dict[str, Any]:
        """Accepts the same form payload format as esp-display-lab's synology_sync.py."""
        now = time.time()
        self._synology.awake = True
        self._synology.last_seen_ts = now
        self._synology.volume1_used_tb = payload.get("volume1UsedTB", "")
        self._synology.volume1_total_tb = payload.get("volume1TotalTB", "")
        self._synology.volume1_status = payload.get("volume1Status", "")
        self._synology.volume2_used_tb = payload.get("volume2UsedTB", "")
        self._synology.volume2_total_tb = payload.get("volume2TotalTB", "")
        self._synology.volume2_status = payload.get("volume2Status", "")
        self._synology.avg_drive_temp_c = parse_drive_temps(payload.get("driveTemps", ""))
        self._synology.warnings = payload.get("storageWarnings", "").strip()
        self._synology.stats_ts = now
        self._synology_revision += 1
        self._save_synology_state()
        self._cache_ts = 0.0
        return self._synology.to_dict()

    def _check_tcp(self, host: str, port: int, timeout: float = 1.2) -> bool:
        try:
            with socket.create_connection((host, port), timeout=timeout):
                return True
        except OSError:
            return False

    async def _fetch_proxmox(self) -> Tuple[List[Dict[str, Any]], Dict[str, Any]]:
        """Per-node metrics and the cluster roll-up, from one /cluster/resources call to any reachable node."""
        names = list(self.settings.proxmox_hosts)
        if not self.settings.proxmox_api_token:
            cluster = parse_cluster_resources(None, names)
            return cluster.pop("node_metrics"), cluster
        headers = {"Authorization": f"PVEAPIToken={self.settings.proxmox_api_token}"}
        urls = list(self.settings.proxmox_hosts.values())
        if self._last_proxmox_url in urls:
            urls = [self._last_proxmox_url] + [u for u in urls if u != self._last_proxmox_url]
        client = self._http(verify=self.settings.proxmox_verify_tls)
        for base_url in urls:
            try:
                resp = await client.get(f"{base_url.rstrip('/')}/api2/json/cluster/resources", headers=headers, timeout=3.0)
                resp.raise_for_status()
                cluster = parse_cluster_resources(resp.json().get("data") or [], names)
            except Exception:
                continue
            self._last_proxmox_url = base_url
            return cluster.pop("node_metrics"), cluster
        cluster = parse_cluster_resources(None, names)
        return cluster.pop("node_metrics"), cluster

    async def _fetch_k8s_prometheus(self) -> Dict[str, Any]:
        empty = {"nodes": [], "ready_nodes": 0, "total_nodes": 0, "longhorn_healthy": None,
                 "longhorn_degraded": None, "longhorn_faulted": None, "pods_running": None, "pods_failed": None,
                 "last_backup_ts": None, "alerts_critical": None, "alerts_warning": None, "top_alert": None,
                 "talos_version": None, "k8s_version": None}
        if not self.settings.prometheus_url:
            return {"configured": False, **empty}

        base = f"{self.settings.prometheus_url}/api/v1/query"
        # "ready" is the health check: if it fails the tile reports Prometheus as down.
        # Everything else is optional and just stays None when its query fails or the exporter is missing.
        queries = {
            "ready": 'kube_node_status_condition{condition="Ready",status="true"}',
            "longhorn": 'count(longhorn_volume_robustness == 1)',
            "degraded": 'count(longhorn_volume_robustness == 2) or vector(0)',
            "faulted": 'count(longhorn_volume_robustness == 3) or vector(0)',
            "running": 'sum(kube_pod_status_phase{phase="Running"})',
            "failed": 'sum(kube_pod_status_phase{phase="Failed"})',
            "backup": 'max(longhorn_volume_last_backup_at > 0)',
            "alerts": 'count by (alertname, severity) (ALERTS{alertstate="firing", severity=~"warning|critical"})',
            "info": 'omni_exporter_cluster_info',
        }
        client = self._http(verify=self.settings.prometheus_verify_tls)

        async def _query(promql: str) -> List[Dict[str, Any]]:
            resp = await client.get(base, params={"query": promql}, timeout=5.0)
            resp.raise_for_status()
            return resp.json().get("data", {}).get("result", [])

        keys = list(queries.keys())
        results = await asyncio.gather(*(_query(queries[k]) for k in keys), return_exceptions=True)
        vectors = dict(zip(keys, results))
        if isinstance(vectors["ready"], BaseException):
            log.warning("Prometheus query failed: %s", vectors["ready"])
            return {"configured": True, "error": "prometheus_unreachable", **empty}

        def scalar(key: str) -> Optional[float]:
            vec = vectors[key]
            if isinstance(vec, BaseException) or not vec:
                return None
            return to_float(vec[0]["value"][1])

        def as_int(v: Optional[float]) -> Optional[int]:
            return int(v) if v is not None else None

        nodes = normalize_prometheus_node_metrics([], [], vectors["ready"])
        out: Dict[str, Any] = {"configured": True, **empty}
        out.update({
            "nodes": [n.to_dict() for n in nodes],
            "ready_nodes": sum(1 for n in nodes if n.online),
            "total_nodes": len(nodes),
            "longhorn_healthy": as_int(scalar("longhorn")),
            "longhorn_degraded": as_int(scalar("degraded")),
            "longhorn_faulted": as_int(scalar("faulted")),
            "pods_running": as_int(scalar("running")),
            "pods_failed": as_int(scalar("failed")),
            "last_backup_ts": scalar("backup"),
        })
        alerts = vectors["alerts"]
        if not isinstance(alerts, BaseException):
            counts = {"critical": 0, "warning": 0}
            names: Dict[str, Tuple[int, float]] = {}
            for row in alerts:
                sev = row.get("metric", {}).get("severity", "warning")
                n = to_float(row.get("value", [0, 0])[1]) or 0.0
                counts[sev] = counts.get(sev, 0) + int(n)
                name = row.get("metric", {}).get("alertname", "")
                rank = 1 if sev == "critical" else 0
                prev = names.get(name, (0, 0.0))
                names[name] = (max(prev[0], rank), prev[1] + n)
            out["alerts_critical"], out["alerts_warning"] = counts["critical"], counts["warning"]
            if names:
                out["top_alert"] = max(names.items(), key=lambda kv: kv[1])[0]
        info = vectors["info"]
        if not isinstance(info, BaseException) and info:
            m = info[0].get("metric", {})
            out["talos_version"] = m.get("talos_version") or None
            out["k8s_version"] = m.get("kubernetes_version") or None
        return out

    async def _fetch_opnsense_wan(self) -> Dict[str, Any]:
        empty = {"down_mbps": None, "up_mbps": None, "uptime_s": None,
                 "gateway_online": None, "gateway_delay_ms": None, "gateway_loss_pct": None}
        if not (self.settings.opnsense_api_key and self.settings.opnsense_api_secret):
            return {"configured": False, **empty}

        base = self.settings.opnsense_url
        auth = (self.settings.opnsense_api_key, self.settings.opnsense_api_secret)
        client = self._http(verify=self.settings.opnsense_verify_tls)

        async def _get(path: str) -> Any:
            resp = await client.get(f"{base}{path}", auth=auth, timeout=3.0)
            resp.raise_for_status()
            return resp.json()

        traffic, gateways, system_time = await asyncio.gather(
            _get("/api/diagnostics/traffic/interface"),
            _get("/api/routes/gateway/status"),
            _get("/api/diagnostics/system/system_time"),  # snake_case: the ACL only matches this spelling
            return_exceptions=True,
        )
        out: Dict[str, Any] = {"configured": True, **empty}
        if isinstance(traffic, BaseException):
            out["error"] = "opnsense_unreachable"
        else:
            wan = traffic.get("interfaces", {}).get(self.settings.opnsense_wan_interface, {})
            sample = (time.time(), int(wan.get("bytes received", 0)), int(wan.get("bytes transmitted", 0)))
            out["down_mbps"], out["up_mbps"] = compute_wan_rates_mbps(self._last_wan_sample, sample)
            self._last_wan_sample = sample
        # Uptime and gateway health are extras: an API key without those privileges just leaves them empty.
        if not isinstance(gateways, BaseException):
            out.update(parse_gateway_status(gateways, self.settings.opnsense_wan_interface))
        if isinstance(system_time, dict):
            out["uptime_s"] = parse_uptime_seconds(system_time.get("uptime"))
        return out

    def _adguard_connection(self) -> Tuple[List[Tuple[str, str]], Optional[Tuple[str, str]]]:
        auth = (
            (self.settings.adguard_username, self.settings.adguard_password)
            if self.settings.adguard_username
            else None
        )
        targets = [
            (key, base_url)
            for key, base_url in (
                ("primary", self.settings.adguard_primary_url),
                ("backup", self.settings.adguard_backup_url),
            )
            if base_url
        ]
        return targets, auth

    async def _fetch_adguard(self) -> Dict[str, Any]:
        targets, auth = self._adguard_connection()
        summary: Dict[str, Any] = {
            "queries_today": 0,
            "blocked_today": 0,
            "blocked_pct": 0.0,
            "protection_enabled": None,
            "paused_remaining_s": None,
            "primary_online": False,
            "backup_online": False,
            "avg_processing_ms": None,
        }
        client = self._http()

        async def _fetch_one(key: str, base_url: str) -> Tuple[str, Optional[Tuple[int, int, bool, Optional[float], Optional[float]]]]:
            try:
                stats_r, status_r = await asyncio.gather(
                    client.get(f"{base_url}/control/stats", auth=auth, timeout=2.5),
                    client.get(f"{base_url}/control/status", auth=auth, timeout=2.5),
                    return_exceptions=True,
                )
                for result in (stats_r, status_r):
                    if isinstance(result, BaseException):
                        raise result
                stats_r.raise_for_status()
                status_r.raise_for_status()
                stats, status = stats_r.json(), status_r.json()
                return key, (
                    int(stats.get("num_dns_queries", 0)),
                    int(stats.get("num_blocked_filtering", 0)),
                    bool(status.get("protection_enabled", True)),
                    to_float(stats.get("avg_processing_time")),  # seconds
                    to_float(status.get("protection_disabled_duration")),  # ms left on a timed pause
                )
            except Exception:
                return key, None

        weighted_s, weight = 0.0, 0
        for key, result in await asyncio.gather(*(_fetch_one(k, u) for k, u in targets)):
            if result is None:
                summary[f"{key}_online"] = False
                continue
            queries, blocked, enabled, avg_s, left_ms = result
            summary[f"{key}_online"] = True
            summary["queries_today"] += queries
            summary["blocked_today"] += blocked
            if key == "primary":
                summary["protection_enabled"] = enabled
                if not enabled and left_ms:
                    summary["paused_remaining_s"] = int(left_ms / 1000)
            if avg_s is not None and queries > 0:
                weighted_s += avg_s * queries
                weight += queries
        if weight:
            summary["avg_processing_ms"] = round(weighted_s / weight * 1000.0, 1)

        if summary["queries_today"] > 0:
            summary["blocked_pct"] = round(summary["blocked_today"] / summary["queries_today"] * 100.0, 1)
        return summary

    async def _set_adguard_protection(self, body: Dict[str, Any]) -> Dict[str, bool]:
        targets, auth = self._adguard_connection()
        client = self._http()

        async def _one(key: str, base_url: str) -> Tuple[str, bool]:
            try:
                r = await client.post(f"{base_url}/control/protection", auth=auth, json=body, timeout=3.0)
                return key, r.status_code < 300
            except Exception:
                return key, False

        results = dict(await asyncio.gather(*(_one(k, u) for k, u in targets)))
        self._cache_ts = 0.0
        return results

    async def pause_adguard(self, minutes: int = 15) -> Dict[str, Any]:
        duration_ms = max(1, min(120, minutes)) * 60 * 1000
        results = await self._set_adguard_protection({"enabled": False, "duration": duration_ms})
        return {"paused_minutes": minutes, "results": results}

    async def resume_adguard(self) -> Dict[str, Any]:
        return {"results": await self._set_adguard_protection({"enabled": True})}

    async def _upsnap_call(self, action: str) -> Dict[str, Any]:
        """GET UpSnap's /api/upsnap/{wake,shutdown}/<device>; shutdown runs the device's own shutdown command."""
        if not (self.settings.upsnap_url and self.settings.upsnap_device_id):
            return {"ok": False, "reason": "upsnap_not_configured"}

        try:
            client = self._http()
            token = ""
            if self.settings.upsnap_username and self.settings.upsnap_password:
                auth_resp = await client.post(
                    f"{self.settings.upsnap_url}/api/collections/users/auth-with-password",
                    json={
                        "identity": self.settings.upsnap_username,
                        "password": self.settings.upsnap_password,
                    },
                    timeout=5.0,
                )
                if auth_resp.status_code >= 300:
                    return {"ok": False, "reason": "upsnap_auth_failed", "status_code": auth_resp.status_code}
                token = auth_resp.json().get("token", "")
                if not token:
                    return {"ok": False, "reason": "upsnap_auth_failed"}
            headers = {"Authorization": token} if token else {}
            resp = await client.get(
                f"{self.settings.upsnap_url}/api/upsnap/{action}/{self.settings.upsnap_device_id}",
                headers=headers,
                # UpSnap answers once the command has run; a shutdown command can take a while.
                timeout=5.0 if action == "wake" else 30.0,
            )
        except Exception as exc:
            log.warning("UpSnap %s failed: %s", action, exc)
            return {"ok": False, "reason": "upsnap_unavailable"}
        ok = resp.status_code < 300
        if not ok:
            log.warning("UpSnap %s returned HTTP %s", action, resp.status_code)
        return {"ok": ok, "status_code": resp.status_code}

    async def wake_synology_via_upsnap(self) -> Dict[str, Any]:
        return await self._upsnap_call("wake")

    async def _refresh_synology_stats(self, now: float) -> None:
        """Pull volume/temperature stats from DSM while the NAS is awake.

        Rate-limited (default 10 min) so polling doesn't keep the disks from spinning down;
        transient boot-time failures retry after 60 s instead of waiting the full interval.
        """
        if not self._dsm.configured:
            return
        if now < self._synology_next_stats_ts:
            return
        revision = self._synology_revision
        try:
            stats = await self._dsm.storage_stats()
        except Exception:
            self._synology_next_stats_ts = now + min(60.0, float(self.settings.synology_stats_refresh_seconds))
            return
        self._synology_next_stats_ts = now + float(self.settings.synology_stats_refresh_seconds)
        if revision != self._synology_revision:
            return
        for key, value in stats.items():
            setattr(self._synology, key, value)
        self._synology.stats_ts = now
        self._save_synology_state()

    async def _refresh_synology(self, now: float) -> None:
        revision = self._synology_revision
        awake = await asyncio.to_thread(self._check_tcp, self.settings.synology_host, self.settings.synology_port)
        if revision != self._synology_revision:
            return
        self._synology.awake = awake
        if awake:
            self._synology.last_seen_ts = now
            await self._refresh_synology_stats(now)

    async def shutdown_synology(self) -> Dict[str, Any]:
        """Shut the NAS down through UpSnap's shutdown command; DSM's API is only a fallback without UpSnap."""
        if self.settings.upsnap_url and self.settings.upsnap_device_id:
            result = await self._upsnap_call("shutdown")
            if not result.get("ok"):
                return result
        elif self._dsm.configured:
            try:
                await self._dsm.shutdown()
            except Exception as exc:
                log.warning("Synology shutdown failed: %s", exc)
                return {"ok": False, "reason": str(exc)}
        else:
            return {"ok": False, "reason": "synology_shutdown_not_configured"}
        log.info("Synology shutdown requested")
        self._synology.awake = False
        self._synology_revision += 1
        self._cache_ts = 0.0
        return {"ok": True}

    async def get_snapshot(self, force: bool = False) -> Dict[str, Any]:
        now = time.time()
        if not force and self._cache is not None and (now - self._cache_ts) < self.settings.summary_refresh_seconds:
            return self._cache

        if self._lock is None:
            self._lock = asyncio.Lock()
        async with self._lock:
            now = time.time()
            if not force and self._cache is not None and (now - self._cache_ts) < self.settings.summary_refresh_seconds:
                return self._cache

            tasks = [
                asyncio.create_task(self._fetch_proxmox()),
                asyncio.create_task(self._fetch_k8s_prometheus()),
                asyncio.create_task(self._fetch_opnsense_wan()),
                asyncio.create_task(self._fetch_adguard()),
                asyncio.create_task(self._refresh_synology(now)),
            ]
            try:
                (pve, cluster), k8s, wan, adg, _ = await asyncio.gather(*tasks)
            except (Exception, asyncio.CancelledError):
                for task in tasks:
                    task.cancel()
                await asyncio.gather(*tasks, return_exceptions=True)
                raise

            snapshot = {
                "updated_at": int(now),
                "proxmox": pve,
                "proxmox_cluster": cluster,
                "kubernetes": k8s,
                "wan": wan,
                "adguard": adg,
                "synology": self._synology.to_dict(),
            }
            self._cache = snapshot
            self._cache_ts = now
            return snapshot

# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

import json
import os
from dataclasses import dataclass, field
from typing import Dict, Mapping, Tuple, TypeVar


RAILDATA_BOARD_URL = (
    "https://api1.raildata.org.uk/1010-live-departure-board-dep1_2/LDBWS/api/20220120/GetDepartureBoard"
)
Number = TypeVar("Number", int, float)


# Home Assistant add-on: the Supervisor writes the add-on's options here (absent in the plain Docker deploy).
ADDON_OPTIONS_PATH = "/data/options.json"
SUPERVISOR_WS_URL = "ws://supervisor/core/websocket"

# Optional host/URL/list options whose explicit blank/[] value in HA options disables a built-in default.
_ALLOW_EMPTY_ADDON_KEYS = {
    "proxmox_hosts",
    "prometheus_url",
    "opnsense_url",
    "adguard_primary_url",
    "adguard_backup_url",
    "synology_host",
    "upsnap_url",
    "state_dir",
}


def addon_env(path: str = ADDON_OPTIONS_PATH) -> Dict[str, str]:
    """Add-on options as environment-style values: `ha_token` -> `HA_TOKEN`, lists joined with commas.

    Most blank options are left out so defaults/env still apply; optional target host/URL/list keys
    are preserved as "" when explicitly cleared so users can disable built-in defaults.
    """
    try:
        with open(path, encoding="utf-8") as fh:
            options = json.load(fh)
    except FileNotFoundError:
        return {}
    env: Dict[str, str] = {}
    for key, value in options.items():
        if isinstance(value, bool):
            text = "true" if value else "false"
        elif isinstance(value, list):
            text = ",".join(str(v).strip() for v in value if str(v).strip())
        elif value is None:
            text = ""
        else:
            text = str(value).strip()
        if text or key.lower() in _ALLOW_EMPTY_ADDON_KEYS:
            env[key.upper()] = text
    return env


def _env_number(env: Mapping[str, str], name: str, default: Number) -> Number:
    raw = env.get(name, "").strip()
    if not raw:
        return default
    try:
        return type(default)(raw)
    except ValueError as exc:
        raise ValueError(f"{name} must be a valid {type(default).__name__}") from exc


def _parse_bool(raw: str, default: bool = False) -> bool:
    val = raw.strip().lower()
    if not val:
        return default
    return val in {"1", "true", "yes", "on"}


def _parse_csv(raw: str) -> Tuple[str, ...]:
    return tuple(p.strip() for p in raw.split(",") if p.strip())


def _parse_kv_csv(raw: str) -> Dict[str, str]:
    result: Dict[str, str] = {}
    for item in raw.split(","):
        item = item.strip()
        if not item or "=" not in item:
            continue
        key, value = item.split("=", 1)
        key = key.strip()
        value = value.strip()
        if key and value:
            result[key] = value
    return result


@dataclass(frozen=True)
class Settings:
    app_timezone: str = "Europe/London"
    summary_refresh_seconds: int = 15
    # Optional shared secret for write/action POST endpoints (X-API-Key or Bearer token). Blank disables auth.
    companion_api_key: str = ""

    # Proxmox VE
    proxmox_hosts: Dict[str, str] = field(
        default_factory=lambda: {
            "pve1": "https://192.168.1.11:8006",
            "pve2": "https://192.168.1.12:8006",
            "pve3": "https://192.168.1.13:8006",
        }
    )
    proxmox_api_token: str = ""
    proxmox_verify_tls: bool = False

    # Prometheus (Talos K8s kube-prometheus-stack)
    prometheus_url: str = ""
    prometheus_verify_tls: bool = False

    # OPNsense
    opnsense_url: str = "https://192.168.1.1:8993"
    opnsense_api_key: str = ""
    opnsense_api_secret: str = ""
    opnsense_wan_interface: str = "wan"
    opnsense_verify_tls: bool = False

    # AdGuard Home
    adguard_primary_url: str = "http://192.168.1.1:3000"
    adguard_backup_url: str = "http://192.168.1.3:3000"
    adguard_username: str = ""
    adguard_password: str = ""

    # Synology DSM + UpSnap
    synology_host: str = "192.168.1.5"
    synology_port: int = 5001
    # DSM account (administrators group, no 2FA) for storage stats and shutdown; leave blank to disable.
    synology_username: str = ""
    synology_password: str = ""
    synology_verify_tls: bool = False
    synology_stats_refresh_seconds: int = 600
    # Writable folder for small state that should survive restarts (the add-on's /data; blank disables it).
    state_dir: str = "/data"
    upsnap_url: str = "http://192.168.1.30:8090"
    upsnap_device_id: str = ""
    upsnap_username: str = ""
    upsnap_password: str = ""

    # Realtime Trains (UK)
    # Train board provider: "raildata" (Rail Data Marketplace / Darwin LDBWS) or "rtt" (Realtime Trains).
    train_provider: str = "rtt"
    raildata_api_key: str = ""
    raildata_board_url: str = RAILDATA_BOARD_URL
    rtt_refresh_token: str = ""
    rtt_station_crs: str = "PAD"
    rtt_board_mode: str = "departures"
    rtt_operators: str = "all"
    rtt_active_start: str = "06:00"
    rtt_active_end: str = "23:00"
    rtt_refresh_seconds: int = 180

    # RainViewer UK Radar (matches panel radar_img_widget 544x460; free RainViewer API max zoom is 7)
    radar_lat: float = 51.5154
    radar_lon: float = -0.1755
    radar_zoom: int = 7
    radar_width: int = 544
    radar_height: int = 460
    radar_refresh_seconds: int = 300
    # CARTO basemap key (free at carto.com/basemaps/apikey); without one the tiles carry an "API key required" watermark.
    radar_basemap_key: str = ""

    # Home Assistant (album art for the panel's Music page)
    ha_base_url: str = "http://192.168.1.10"
    # Long-lived access token + a Music Assistant player entity, for the panel's library browser.
    ha_token: str = ""
    # Websocket URL override; empty derives it from ha_base_url. The add-on uses the Supervisor's proxy.
    ha_ws_url: str = ""
    music_browse_entity: str = ""

    # Today page (all optional: empty means every weather./calendar./todo. entity in Home Assistant).
    today_weather_entity: str = ""
    today_calendars: Tuple[str, ...] = ()
    today_todo_lists: Tuple[str, ...] = ()
    today_train_crs: str = ""  # defaults to RTT_STATION_CRS
    today_train_windows: str = "06:00-09:30,16:00-19:00"

    # Scrypted snapshots
    scrypted_cameras: Dict[str, str] = field(default_factory=dict)
    # Live video per camera (name=rtsp://..., e.g. Scrypted Rebroadcast URLs). Cameras without one stream snapshots.
    scrypted_streams: Dict[str, str] = field(default_factory=dict)
    camera_live_fps: int = 15
    camera_live_quality: int = 10
    ffmpeg_hwaccel: str = "auto"
    scrypted_verify_tls: bool = False
    scrypted_bearer_token: str = ""
    camera_target_width: int = 900
    camera_target_height: int = 540
    # "contain" shows the whole frame (padded), "cover" fills the box and crops the edges
    camera_fit_mode: str = "contain"

    @property
    def ha_websocket_url(self) -> str:
        if self.ha_ws_url:
            return self.ha_ws_url
        base = self.ha_base_url.rstrip("/").replace("http://", "ws://").replace("https://", "wss://")
        return base + "/api/websocket"

    @classmethod
    def from_env(cls) -> "Settings":
        # Add-on options override the process environment locally without mutating os.environ.
        env = {**os.environ, **addon_env(ADDON_OPTIONS_PATH)}
        defaults = cls()
        ha_token = env.get("HA_TOKEN", defaults.ha_token).strip()
        ha_ws_url = env.get("HA_WS_URL", "").strip()
        supervisor_token = env.get("SUPERVISOR_TOKEN", "").strip()
        if not ha_token and supervisor_token:
            # Running as an add-on without a long-lived token: talk to Home Assistant through the Supervisor.
            ha_token = supervisor_token
            ha_ws_url = ha_ws_url or SUPERVISOR_WS_URL
        return cls(
            app_timezone=env.get("APP_TIMEZONE", defaults.app_timezone),
            summary_refresh_seconds=_env_number(env, "SUMMARY_REFRESH_SECONDS", defaults.summary_refresh_seconds),
            companion_api_key=env.get("COMPANION_API_KEY", defaults.companion_api_key).strip(),
            proxmox_hosts=_parse_kv_csv(env["PROXMOX_HOSTS"]) if "PROXMOX_HOSTS" in env else defaults.proxmox_hosts,
            proxmox_api_token=env.get("PROXMOX_API_TOKEN", defaults.proxmox_api_token),
            proxmox_verify_tls=_parse_bool(env.get("PROXMOX_VERIFY_TLS", ""), defaults.proxmox_verify_tls),
            prometheus_url=env.get("PROMETHEUS_URL", defaults.prometheus_url).rstrip("/"),
            prometheus_verify_tls=_parse_bool(env.get("PROMETHEUS_VERIFY_TLS", ""), defaults.prometheus_verify_tls),
            opnsense_url=env.get("OPNSENSE_URL", defaults.opnsense_url).rstrip("/"),
            opnsense_api_key=env.get("OPNSENSE_API_KEY", defaults.opnsense_api_key),
            opnsense_api_secret=env.get("OPNSENSE_API_SECRET", defaults.opnsense_api_secret),
            opnsense_wan_interface=env.get("OPNSENSE_WAN_INTERFACE", defaults.opnsense_wan_interface),
            opnsense_verify_tls=_parse_bool(env.get("OPNSENSE_VERIFY_TLS", ""), defaults.opnsense_verify_tls),
            adguard_primary_url=env.get("ADGUARD_PRIMARY_URL", defaults.adguard_primary_url).rstrip("/"),
            adguard_backup_url=env.get("ADGUARD_BACKUP_URL", defaults.adguard_backup_url).rstrip("/"),
            adguard_username=env.get("ADGUARD_USERNAME", defaults.adguard_username),
            adguard_password=env.get("ADGUARD_PASSWORD", defaults.adguard_password),
            synology_host=env.get("SYNOLOGY_HOST", defaults.synology_host).strip(),
            synology_port=_env_number(env, "SYNOLOGY_PORT", defaults.synology_port),
            synology_username=env.get("SYNOLOGY_USERNAME", defaults.synology_username),
            synology_password=env.get("SYNOLOGY_PASSWORD", defaults.synology_password),
            synology_verify_tls=_parse_bool(env.get("SYNOLOGY_VERIFY_TLS", ""), defaults.synology_verify_tls),
            synology_stats_refresh_seconds=_env_number(
                env, "SYNOLOGY_STATS_REFRESH_SECONDS", defaults.synology_stats_refresh_seconds
            ),
            state_dir=env.get("STATE_DIR", defaults.state_dir).strip().rstrip("/"),
            upsnap_url=env.get("UPSNAP_URL", defaults.upsnap_url).rstrip("/"),
            upsnap_device_id=env.get("UPSNAP_DEVICE_ID", defaults.upsnap_device_id),
            upsnap_username=env.get("UPSNAP_USERNAME", defaults.upsnap_username),
            upsnap_password=env.get("UPSNAP_PASSWORD", defaults.upsnap_password),
            train_provider=(
                env.get("TRAIN_PROVIDER", "").strip().lower()
                or ("raildata" if env.get("RAILDATA_API_KEY") else defaults.train_provider)
            ),
            raildata_api_key=env.get("RAILDATA_API_KEY", defaults.raildata_api_key),
            raildata_board_url=env.get("RAILDATA_BOARD_URL", "").strip().rstrip("/") or defaults.raildata_board_url,
            rtt_refresh_token=env.get("RTT_REFRESH_TOKEN", defaults.rtt_refresh_token),
            rtt_station_crs=env.get("RTT_STATION_CRS", defaults.rtt_station_crs).upper(),
            rtt_board_mode=env.get("RTT_BOARD_MODE", defaults.rtt_board_mode).lower(),
            rtt_operators=env.get("RTT_OPERATORS", defaults.rtt_operators).lower(),
            rtt_active_start=env.get("RTT_ACTIVE_START", defaults.rtt_active_start),
            rtt_active_end=env.get("RTT_ACTIVE_END", defaults.rtt_active_end),
            rtt_refresh_seconds=_env_number(env, "RTT_REFRESH_SECONDS", defaults.rtt_refresh_seconds),
            radar_lat=_env_number(env, "RADAR_LAT", defaults.radar_lat),
            radar_lon=_env_number(env, "RADAR_LON", defaults.radar_lon),
            radar_zoom=max(1, min(7, _env_number(env, "RADAR_ZOOM", defaults.radar_zoom))),
            radar_width=_env_number(env, "RADAR_WIDTH", defaults.radar_width),
            radar_height=_env_number(env, "RADAR_HEIGHT", defaults.radar_height),
            radar_refresh_seconds=_env_number(env, "RADAR_REFRESH_SECONDS", defaults.radar_refresh_seconds),
            radar_basemap_key=env.get("RADAR_BASEMAP_KEY", "").strip(),
            ha_base_url=env.get("HA_BASE_URL", defaults.ha_base_url).rstrip("/"),
            ha_token=ha_token,
            ha_ws_url=ha_ws_url,
            music_browse_entity=env.get("MUSIC_BROWSE_ENTITY", defaults.music_browse_entity),
            today_weather_entity=env.get("TODAY_WEATHER_ENTITY", defaults.today_weather_entity).strip(),
            today_calendars=_parse_csv(env.get("TODAY_CALENDARS", "")),
            today_todo_lists=_parse_csv(env.get("TODAY_TODO_LISTS", "")),
            today_train_crs=env.get("TODAY_TRAIN_CRS", defaults.today_train_crs).strip().upper(),
            today_train_windows=env.get("TODAY_TRAIN_WINDOWS", defaults.today_train_windows),
            scrypted_cameras=_parse_kv_csv(env.get("SCRYPTED_CAMERAS", "")),
            scrypted_streams=_parse_kv_csv(env.get("SCRYPTED_STREAMS", "")),
            camera_live_fps=max(1, min(20, _env_number(env, "CAMERA_LIVE_FPS", defaults.camera_live_fps))),
            camera_live_quality=max(2, min(31, _env_number(env, "CAMERA_LIVE_QUALITY", defaults.camera_live_quality))),
            ffmpeg_hwaccel=env.get("FFMPEG_HWACCEL", defaults.ffmpeg_hwaccel).strip().lower() or defaults.ffmpeg_hwaccel,
            scrypted_verify_tls=_parse_bool(env.get("SCRYPTED_VERIFY_TLS", ""), defaults.scrypted_verify_tls),
            scrypted_bearer_token=env.get("SCRYPTED_BEARER_TOKEN", defaults.scrypted_bearer_token),
            camera_target_width=_env_number(env, "CAMERA_TARGET_WIDTH", defaults.camera_target_width),
            camera_target_height=_env_number(env, "CAMERA_TARGET_HEIGHT", defaults.camera_target_height),
            camera_fit_mode=env.get("CAMERA_FIT_MODE", defaults.camera_fit_mode).strip().lower(),
        )

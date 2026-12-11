# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

import asyncio
import contextlib
import hmac
import logging
from typing import Any, AsyncIterator, Dict, Optional

from fastapi import Depends, FastAPI, Form, Header, HTTPException, Query, Response
from fastapi.responses import StreamingResponse

from app.config import Settings
from app.version import __version__
from app.services.artwork import ArtworkProxy
from app.services.homelab import HomelabAggregator
from app.services.music import MusicBrowser
from app.services.rail import RailBoard, search_stations
from app.services.radar import RadarRenderer
from app.services.live import BOUNDARY, LiveFeeds
from app.services.scrypted import ScryptedProxy
from app.services.today import TodayService
from app.services.trains import RealtimeTrainsClient

_app_logger = logging.getLogger("app")
if not _app_logger.handlers:
    _log_handler = logging.StreamHandler()
    _log_handler.setFormatter(logging.Formatter("%(levelname)s: %(name)s: %(message)s"))
    _app_logger.addHandler(_log_handler)
    _app_logger.setLevel(logging.INFO)
    _app_logger.propagate = False

LOGGER = logging.getLogger(__name__)

settings = Settings.from_env()
homelab = HomelabAggregator(settings)
trains = RealtimeTrainsClient(settings)
radar = RadarRenderer(settings)
scrypted = ScryptedProxy(settings)
live = LiveFeeds(settings, scrypted)
artwork = ArtworkProxy(settings)
music = MusicBrowser(settings)
rail = RailBoard(settings)
today = TodayService(settings, rail if settings.raildata_api_key else None)


@contextlib.asynccontextmanager
async def _lifespan(_app: FastAPI) -> AsyncIterator[None]:
    yield
    await live.shutdown()
    await asyncio.gather(
        homelab.aclose(),
        trains.aclose(),
        radar.aclose(),
        scrypted.aclose(),
        artwork.aclose(),
        music.aclose(),
        rail.aclose(),
        return_exceptions=True,
    )


def require_action_auth(
    x_api_key: Optional[str] = Header(default=None),
    authorization: Optional[str] = Header(default=None),
) -> None:
    """Protect write/action POST endpoints when COMPANION_API_KEY is configured."""
    expected = settings.companion_api_key
    if not expected:
        return
    token = x_api_key or ""
    if not token and authorization and authorization.lower().startswith("bearer "):
        token = authorization[7:].strip()
    if not token or not hmac.compare_digest(token, expected):
        raise HTTPException(status_code=401, detail="unauthorized")


app = FastAPI(title="Guition Homelab Hub Companion", version=__version__, lifespan=_lifespan)


@app.get("/healthz")
async def healthz() -> Dict[str, Any]:
    # version first: the panel reads only the start of this response
    return {"version": __version__, "status": "ok", "cameras": scrypted.list_cameras(), "station": settings.rtt_station_crs}


@app.get("/api/summary")
async def api_summary(force: bool = Query(default=False)) -> Dict[str, Any]:
    """Single lightweight JSON endpoint polled by Home Assistant REST sensors."""
    hl, board = await asyncio.gather(homelab.get_snapshot(force=force), trains.get_board(force=force))
    return {"homelab": hl, "trains": board, "cameras": scrypted.list_cameras()}


@app.get("/api/today")
async def api_today(force: bool = Query(default=False)) -> Dict[str, Any]:
    """Today page: weather now/hourly/week, calendar, to-do, HA notifications and at-a-glance lines."""
    if not today.configured:
        raise HTTPException(status_code=503, detail="set HA_TOKEN")
    try:
        return await today.get(force=force)
    except Exception as err:  # noqa: BLE001 - surface as 502 so the panel keeps its last good data
        LOGGER.warning("today failed: %s", err)
        raise HTTPException(status_code=502, detail="Home Assistant unavailable") from err


@app.get("/api/proxmox")
async def api_proxmox() -> Dict[str, Any]:
    """Cluster-wide Proxmox usage and guest counts for the panel's Homelab page."""
    return (await homelab.get_snapshot())["proxmox_cluster"]


@app.get("/api/homelab")
async def api_homelab(force: bool = Query(default=False)) -> Dict[str, Any]:
    return await homelab.get_snapshot(force=force)


@app.get("/api/trains")
async def api_trains(force: bool = Query(default=False)) -> Dict[str, Any]:
    return await trains.get_board(force=force)


@app.get("/api/radar.png")
async def api_radar_png(
    force: bool = Query(default=False), theme: str = Query(default="light", pattern="^(light|dark)$")
) -> Response:
    png = await radar.render_png(force=force, theme=theme)
    return Response(content=png, media_type="image/png", headers={"Cache-Control": "no-store"})


@app.get("/api/radar.jpg")
async def api_radar_jpg(
    force: bool = Query(default=False), theme: str = Query(default="light", pattern="^(light|dark)$")
) -> Response:
    jpeg = await radar.render_jpeg(force=force, theme=theme)
    return Response(content=jpeg, media_type="image/jpeg", headers={"Cache-Control": "no-store"})


@app.get("/api/camera/{camera_name}.jpg")
async def api_camera_jpg(
    camera_name: str,
    w: int | None = Query(default=None, ge=64, le=1920),
    h: int | None = Query(default=None, ge=64, le=1920),
    fresh: bool = Query(default=False),
) -> Response:
    """Snapshot sized for the panel. ?w=&h= override CAMERA_TARGET_WIDTH/HEIGHT (e.g. 480x640 portrait)."""
    try:
        jpeg = await scrypted.get_snapshot_jpeg(camera_name, max_age_s=0.0 if fresh else 0.8, width=w, height=h)
    except Exception as exc:
        LOGGER.warning("camera_fetch_failed for %s: %s", camera_name, exc)
        raise HTTPException(status_code=502, detail="camera_fetch_failed") from exc
    if jpeg is None:
        raise HTTPException(status_code=404, detail="unknown_camera")
    return Response(content=jpeg, media_type="image/jpeg", headers={"Cache-Control": "no-store"})


@app.get("/api/cameras")
async def api_cameras() -> Any:
    """Cameras for the panel's switcher; `live` is true when an RTSP stream is configured (else snapshots)."""
    return live.cameras()


@app.get("/api/camera/{camera_name}/live.mjpeg")
async def api_camera_live(
    camera_name: str,
    w: int = Query(default=480, ge=64, le=1280),
    h: int = Query(default=640, ge=64, le=1280),
) -> StreamingResponse:
    """Live MJPEG for the panel: newest frame first, slow viewers skip frames."""
    if not live.known(camera_name):
        raise HTTPException(status_code=404, detail="unknown_camera")
    if not live.allowed_size(w, h):
        raise HTTPException(status_code=400, detail="unsupported_size")
    return StreamingResponse(
        live.stream(camera_name, w, h),
        media_type=f"multipart/x-mixed-replace; boundary={BOUNDARY}",
        headers={"Cache-Control": "no-store", "X-Accel-Buffering": "no"},
    )


@app.get("/api/art.jpg")
async def api_art_jpg(
    src: str = Query(..., max_length=2048),
    size: int = Query(default=460, ge=64, le=1024),
) -> Response:
    """Album art for the panel: HA entity_picture re-encoded as a small baseline JPEG."""
    try:
        jpeg = await artwork.get_cover_jpeg(src, size)
    except Exception as exc:
        LOGGER.warning("art_fetch_failed: %s", exc)
        raise HTTPException(status_code=502, detail="art_fetch_failed") from exc
    if jpeg is None:
        raise HTTPException(status_code=400, detail="src_must_be_on_home_assistant")
    return Response(content=jpeg, media_type="image/jpeg", headers={"Cache-Control": "no-store"})


@app.get("/api/stations")
async def api_stations(q: str = Query(default="", max_length=40), limit: int = Query(default=6, ge=1, le=20)) -> Any:
    """Station search for the panel: exact CRS first, then name matches."""
    return search_stations(rail.stations, q, limit)


@app.get("/api/rail/board")
async def api_rail_board(crs: str = Query(default="", pattern="^[A-Za-z]{0,3}$")) -> Dict[str, Any]:
    """Rich departure board for any station (default: RTT_STATION_CRS) for the panel's train page."""
    crs = (crs or settings.rtt_station_crs).upper()
    if not settings.raildata_api_key:
        raise HTTPException(status_code=503, detail="set RAILDATA_API_KEY")
    if rail.station_name(crs) is None:
        raise HTTPException(status_code=404, detail="unknown_station")
    try:
        return await rail.board(crs)
    except Exception as exc:
        LOGGER.warning("board_failed for %s: %s", crs, exc)
        raise HTTPException(status_code=502, detail="board_failed") from exc


@app.get("/api/rail/train")
async def api_rail_train(
    crs: str = Query(..., pattern="^[A-Za-z]{3}$"),
    id: str = Query(..., min_length=1, max_length=64),
) -> Dict[str, Any]:
    """Full details for one train on a station's board (all calling points), for the panel's popup."""
    if not settings.raildata_api_key:
        raise HTTPException(status_code=503, detail="set RAILDATA_API_KEY")
    if rail.station_name(crs) is None:
        raise HTTPException(status_code=404, detail="unknown_station")
    try:
        detail = await rail.train(crs, id)
    except Exception as exc:
        LOGGER.warning("train_failed for %s/%s: %s", crs, id, exc)
        raise HTTPException(status_code=502, detail="train_failed") from exc
    if detail is None:
        raise HTTPException(status_code=404, detail="train_not_on_board")
    return detail


@app.get("/api/music/browse")
async def api_music_browse(
    tab: str = Query(default="", pattern="^(|playlists|songs)$"),
    id: str = Query(default="", max_length=512),
    type: str = Query(default="", max_length=64),
    offset: int = Query(default=0, ge=0),
    limit: int = Query(default=7, ge=1, le=50),
) -> Dict[str, Any]:
    """One page of the music library for the panel: a tab root, or any folder by id/type."""
    if not music.configured:
        raise HTTPException(status_code=503, detail="set HA_TOKEN and MUSIC_BROWSE_ENTITY")
    if not tab and not id:
        tab = "playlists"
    try:
        return await music.browse(tab=tab, media_id=id, media_type=type, offset=offset, limit=limit)
    except LookupError as exc:
        raise HTTPException(status_code=404, detail=str(exc)) from exc
    except Exception as exc:
        LOGGER.warning("browse_failed: %s", exc)
        raise HTTPException(status_code=502, detail="browse_failed") from exc


MEDIA_PLAYER_ID = r"^media_player\.[a-z0-9_]+$"


@app.get("/api/music/now")
async def api_music_now(entity: str = Query(..., pattern=MEDIA_PLAYER_ID)) -> Dict[str, Any]:
    """Now playing on one player: the panel polls this for the speaker picked in its picker."""
    if not music.settings.ha_token:
        raise HTTPException(status_code=503, detail="set HA_TOKEN")
    try:
        return await music.now(entity)
    except LookupError as exc:
        raise HTTPException(status_code=404, detail="no_such_player") from exc
    except Exception as exc:
        LOGGER.warning("now_failed: %s", exc)
        raise HTTPException(status_code=502, detail="now_failed") from exc


# The panel calls play without COMPANION_API_KEY, so keep this endpoint open like /api/music/now and /api/music/players.
@app.post("/api/music/play")
async def api_music_play(
    entity: str = Query(..., pattern=MEDIA_PLAYER_ID),
    tab: str = Query(default="", pattern="^(|playlists|songs)$"),
    id: str = Query(default="", max_length=512),
    type: str = Query(default="", max_length=64),
    index: int = Query(default=0, ge=0),
    shuffle: bool = Query(default=False),
) -> Dict[str, Any]:
    """Play a folder's tracks from `index` on (or all of them shuffled), replacing the player's queue."""
    if not music.configured:
        raise HTTPException(status_code=503, detail="set HA_TOKEN and MUSIC_BROWSE_ENTITY")
    if not tab and not id:
        raise HTTPException(status_code=422, detail="tab or id required")
    try:
        return await music.play(entity, tab=tab, media_id=id, media_type=type, index=index, shuffle=shuffle)
    except LookupError as exc:
        raise HTTPException(status_code=404, detail=str(exc)) from exc
    except Exception as exc:
        LOGGER.warning("play_failed: %s", exc)
        raise HTTPException(status_code=502, detail="play_failed") from exc


@app.get("/api/music/players")
async def api_music_players() -> Any:
    """Online Music Assistant players for the panel's speaker picker."""
    if not music.settings.ha_token:
        raise HTTPException(status_code=503, detail="set HA_TOKEN")
    try:
        return await music.players()
    except Exception as exc:
        LOGGER.warning("players_failed: %s", exc)
        raise HTTPException(status_code=502, detail="players_failed") from exc


@app.post("/api/synology/push", dependencies=[Depends(require_action_auth)])
async def api_synology_push(
    volume1UsedTB: str = Form(default=""),
    volume1TotalTB: str = Form(default=""),
    volume1Status: str = Form(default=""),
    volume2UsedTB: str = Form(default=""),
    volume2TotalTB: str = Form(default=""),
    volume2Status: str = Form(default=""),
    driveTemps: str = Form(default=""),
    storageWarnings: str = Form(default=""),
) -> Dict[str, Any]:
    """Drop-in compatible with esp-display-lab's synology_sync.py form payload."""
    return homelab.ingest_synology_push(
        {
            "volume1UsedTB": volume1UsedTB,
            "volume1TotalTB": volume1TotalTB,
            "volume1Status": volume1Status,
            "volume2UsedTB": volume2UsedTB,
            "volume2TotalTB": volume2TotalTB,
            "volume2Status": volume2Status,
            "driveTemps": driveTemps,
            "storageWarnings": storageWarnings,
        }
    )


def _require_action_ok(result: Dict[str, Any], default_reason: str) -> Dict[str, Any]:
    if not result.get("ok"):
        # Non-2xx so Home Assistant's rest_command logs failures instead of hiding them behind 200.
        raise HTTPException(status_code=502, detail=result.get("reason") or default_reason)
    return result


@app.post("/api/actions/adguard/pause", dependencies=[Depends(require_action_auth)])
async def action_adguard_pause(minutes: int = Query(default=15, ge=1, le=120)) -> Dict[str, Any]:
    return _require_action_ok(await homelab.pause_adguard(minutes=minutes), "adguard_pause_failed")


@app.post("/api/actions/adguard/resume", dependencies=[Depends(require_action_auth)])
async def action_adguard_resume() -> Dict[str, Any]:
    return _require_action_ok(await homelab.resume_adguard(), "adguard_resume_failed")


@app.post("/api/actions/synology/shutdown", dependencies=[Depends(require_action_auth)])
async def action_shutdown_nas() -> Dict[str, Any]:
    return _require_action_ok(await homelab.shutdown_synology(), "shutdown_failed")


@app.post("/api/actions/upsnap/wake-nas", dependencies=[Depends(require_action_auth)])
async def action_wake_nas() -> Dict[str, Any]:
    return _require_action_ok(await homelab.wake_synology_via_upsnap(), "wake_failed")

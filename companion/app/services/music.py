# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

"""Music library browser for the panel, backed by Home Assistant's media browser.

The panel can't browse Music Assistant itself, so the companion asks Home Assistant (websocket
`media_player/browse_media`, the same call HA's own media browser uses) against a Music Assistant player
entity, and returns small, flat pages the panel can render as fixed rows.
"""
from __future__ import annotations

import asyncio
import logging
from datetime import datetime, timezone
from typing import Any, Dict, List, Optional

from app.config import SUPERVISOR_WS_URL, Settings
from app.services._common import LazyHttpClient, TTLCache, compact_text
from app.services.ha_ws import AuthenticatedWS, HomeAssistantWS

LOGGER = logging.getLogger(__name__)
OFFLINE_STATES = {"unavailable", "unknown", ""}
# Longest queue a tapped song starts: the rest of the list after it, capped so Music Assistant stays quick.
PLAY_MAX_TRACKS = 300

TITLE_MAX = 60

# Panel tabs -> how to recognise the matching top-level folder in Music Assistant's browse tree.
TABS = {
    "playlists": ("playlist",),
    "songs": ("track", "song"),
}


def _parse_iso(text: Any) -> Optional[datetime]:
    try:
        dt = datetime.fromisoformat(str(text))
    except (TypeError, ValueError):
        return None
    return dt if dt.tzinfo else dt.replace(tzinfo=timezone.utc)


def _num(value: Any) -> Optional[float]:
    try:
        return float(value)
    except (TypeError, ValueError):
        return None


def now_playing(state: Dict[str, Any], now: Optional[datetime] = None) -> Dict[str, Any]:
    """An HA media_player state -> what the panel's now-playing card needs (short keys).

    `el` is the elapsed time at the moment of the reply: HA only refreshes media_position on state changes,
    so the companion adds the time since media_position_updated_at while playing.
    """
    attrs = state.get("attributes") or {}
    st = str(state.get("state") or "")
    pos = _num(attrs.get("media_position"))
    dur = _num(attrs.get("media_duration"))
    elapsed = pos
    if pos is not None and st == "playing":
        at = _parse_iso(attrs.get("media_position_updated_at"))
        if at is not None:
            elapsed = pos + max(0.0, ((now or datetime.now(timezone.utc)) - at).total_seconds())
    if elapsed is not None and dur:
        elapsed = min(elapsed, dur)
    vol = _num(attrs.get("volume_level"))
    return {
        "st": st,
        "n": _short(attrs.get("friendly_name") or state.get("entity_id") or ""),
        "t": _short(attrs.get("media_title") or ""),
        "a": _short(attrs.get("media_artist") or ""),
        "al": _short(attrs.get("media_album_name") or ""),
        "pic": str(attrs.get("entity_picture") or ""),
        "vol": round(vol, 3) if vol is not None else -1,
        "el": round(elapsed, 1) if elapsed is not None else -1,
        "dur": round(dur, 1) if dur else 0,
        "sh": bool(attrs.get("shuffle")),
        "rp": str(attrs.get("repeat") or "off"),
    }


def player_kind(state: Dict[str, Any]) -> str:
    """Icon hint for the picker: tv, display or speaker."""
    attrs = state.get("attributes") or {}
    name = f"{state.get('entity_id', '')} {attrs.get('friendly_name', '')}".lower()
    if attrs.get("device_class") == "tv" or any(k in name for k in ("tv", "oled", "webos")):
        return "tv"
    if "display" in name or "hub" in name:
        return "display"
    return "speaker"


def pick_players(registry: List[Dict[str, Any]], states: List[Dict[str, Any]]) -> Dict[str, Any]:
    """Music Assistant players that are online, one per name, the playing ones first.

    Music Assistant leaves stale media_player entities behind when a player is re-added; those have no
    mass_player_type attribute, so a duplicate name keeps the entity that has one.
    """
    ma_ids = {
        e["entity_id"] for e in registry
        if e.get("platform") == "music_assistant" and str(e.get("entity_id", "")).startswith("media_player.")
        and not e.get("disabled_by")
    }
    by_name: Dict[str, Dict[str, Any]] = {}
    offline = 0
    for s in states:
        eid = s.get("entity_id")
        if eid not in ma_ids:
            continue
        st = str(s.get("state") or "")
        if st in OFFLINE_STATES:
            offline += 1
            continue
        attrs = s.get("attributes") or {}
        name = _short(attrs.get("friendly_name") or eid)
        row = {"e": eid, "n": name, "st": st, "t": _short(attrs.get("media_title") or ""), "k": player_kind(s),
               "_ma": "mass_player_type" in attrs}
        prev = by_name.get(name.lower())
        if prev is None or (row["_ma"] and not prev["_ma"]):
            by_name[name.lower()] = row
    order = {"playing": 0, "buffering": 0, "paused": 1}
    items = sorted(by_name.values(), key=lambda r: (order.get(r["st"], 2), r["n"].lower()))
    for r in items:
        r.pop("_ma", None)
    return {"items": items, "offline": offline}


def track_ids(node: Dict[str, Any], start: int = 0, limit: int = PLAY_MAX_TRACKS) -> List[str]:
    """Playable leaf items (tracks) of a folder from `start`, for a play-from-here queue."""
    out: List[str] = []
    idx = -1
    for child in node.get("children") or []:
        idx += 1
        if idx < start:
            continue
        if child.get("can_play") and not child.get("can_expand") and child.get("media_content_id"):
            out.append(str(child["media_content_id"]))
            if len(out) >= limit:
                break
    return out


def _short(text: Any) -> str:
    return compact_text(text, TITLE_MAX)


def simplify_item(child: Dict[str, Any]) -> Dict[str, Any]:
    """One browse child -> compact row for the panel (short keys keep the JSON small)."""
    media_class = str(child.get("media_class") or child.get("media_content_type") or "")
    title = str(child.get("title") or "")
    subtitle = media_class.replace("_", " ")
    # Music Assistant titles tracks "Artist - Title"; show the title big and the artist underneath.
    if media_class == "track" and " - " in title:
        artist, title = title.split(" - ", 1)
        subtitle = artist
    elif media_class == "playlist":
        subtitle = ""  # the playlist icon already says it
    return {
        "t": _short(title),
        "s": _short(subtitle),
        "id": str(child.get("media_content_id") or ""),
        "ty": str(child.get("media_content_type") or ""),
        "c": media_class,
        "x": bool(child.get("can_expand")),
        "p": bool(child.get("can_play")),
    }


def find_tab_child(root: Dict[str, Any], tab: str) -> Optional[Dict[str, Any]]:
    """Pick the top-level folder for a tab ("playlists"/"songs") by id or title."""
    needles = TABS.get(tab)
    if not needles:
        return None
    for child in root.get("children") or []:
        haystack = f"{child.get('media_content_id', '')} {child.get('title', '')}".lower()
        if any(n in haystack for n in needles):
            return child
    return None


def page(node: Dict[str, Any], offset: int, limit: int) -> Dict[str, Any]:
    children = node.get("children") or []
    items = [simplify_item(c) for c in children[offset : offset + limit]]
    return {
        "title": _short(node.get("title")),
        "id": str(node.get("media_content_id") or ""),
        "ty": str(node.get("media_content_type") or ""),
        "p": bool(node.get("can_play")),
        "total": len(children),
        "offset": offset,
        "items": items,
    }


class MusicBrowser:
    def __init__(self, settings: Settings) -> None:
        self.settings = settings
        self._cache = TTLCache[tuple[str, str], Dict[str, Any]](64)
        self._players_cache = TTLCache[str, Dict[str, Any]](1)
        self._http = LazyHttpClient(timeout=4.0)
        self._tasks: set[asyncio.Task[Any]] = set()

    async def aclose(self) -> None:
        await self._http.aclose()

    @property
    def rest_base(self) -> str:
        if self.settings.ha_ws_url == SUPERVISOR_WS_URL:
            return "http://supervisor/core"
        return self.settings.ha_base_url.rstrip("/")

    @property
    def configured(self) -> bool:
        return bool(self.settings.ha_token and self.settings.music_browse_entity)

    def _ws(self) -> HomeAssistantWS:
        return HomeAssistantWS(self.settings.ha_websocket_url, self.settings.ha_token)

    def _cached(self, media_id: str = "", media_type: str = "") -> Optional[Dict[str, Any]]:
        return self._cache.get((media_id, media_type), max_age=120)

    def _browse_msg(self, media_id: str = "", media_type: str = "") -> Dict[str, Any]:
        msg: Dict[str, Any] = {"type": "media_player/browse_media", "entity_id": self.settings.music_browse_entity}
        if media_id:
            msg["media_content_id"] = media_id
            msg["media_content_type"] = media_type
        return msg

    async def _browse_node(
        self, media_id: str = "", media_type: str = "", sess: Optional[AuthenticatedWS] = None
    ) -> Dict[str, Any]:
        hit = self._cached(media_id, media_type)
        if hit is not None:
            return hit
        msg = self._browse_msg(media_id, media_type)
        node = await (sess.call(msg) if sess is not None else self._ws().call(msg))
        self._cache.put((media_id, media_type), node)
        return node

    async def _folder(self, tab: str = "", media_id: str = "", media_type: str = "") -> Dict[str, Any]:
        """The whole browse node for a tab root or a folder (cached)."""
        async def browse_tab(sess: Optional[AuthenticatedWS] = None) -> Dict[str, Any]:
            root = await self._browse_node(sess=sess)
            child = find_tab_child(root, tab)
            if child is None:
                raise LookupError(f"no '{tab}' folder in the music library")
            return await self._browse_node(str(child.get("media_content_id") or ""),
                                           str(child.get("media_content_type") or ""), sess=sess)

        if not tab:
            node = await self._browse_node(media_id, media_type)
        elif self._cached() is not None:
            node = await browse_tab()
        else:
            # Reuse one websocket while resolving both levels of a cold library.
            async with self._ws().session() as sess:
                node = await browse_tab(sess)
        return node

    async def browse(self, tab: str = "", media_id: str = "", media_type: str = "",
                     offset: int = 0, limit: int = 7) -> Dict[str, Any]:
        node = await self._folder(tab, media_id, media_type)
        return page(node, max(0, offset), max(1, min(limit, 50)))

    async def now(self, entity_id: str) -> Dict[str, Any]:
        """Now playing on one player, read from HA's REST state (cheap enough to poll every second)."""
        resp = await self._http().get(f"{self.rest_base}/api/states/{entity_id}",
                                      headers={"Authorization": f"Bearer {self.settings.ha_token}"})
        if resp.status_code == 404:
            raise LookupError(entity_id)
        resp.raise_for_status()
        return now_playing(resp.json())

    def _spawn(self, coro: Any) -> None:
        task = asyncio.ensure_future(coro)
        self._tasks.add(task)
        task.add_done_callback(self._tasks.discard)

    async def _service(self, sess: AuthenticatedWS, domain: str, service: str, entity_id: str,
                       **data: Any) -> None:
        await sess.call({"type": "call_service", "domain": domain, "service": service,
                         "service_data": data, "target": {"entity_id": entity_id}})

    async def play(self, entity_id: str, tab: str = "", media_id: str = "", media_type: str = "",
                   index: int = 0, shuffle: bool = False) -> Dict[str, Any]:
        """Start a folder's tracks on a player from `index` on, so playback carries on through the list.

        Music Assistant's play_media takes a list of items; enqueue=replace swaps the player's queue for it.
        The service call runs in the background: resolving a few hundred tracks can outlast the panel's
        HTTP timeout, and the panel follows the result through the now-playing poll anyway.
        """
        node = await self._folder(tab, media_id, media_type)
        ids = track_ids(node, 0 if shuffle else max(0, index))
        if not ids:
            raise LookupError("nothing playable here")

        async def run() -> None:
            try:
                async with HomeAssistantWS(self.settings.ha_websocket_url, self.settings.ha_token,
                                           timeout=30.0).session() as sess:
                    await self._service(sess, "media_player", "shuffle_set", entity_id, shuffle=shuffle)
                    await self._service(sess, "music_assistant", "play_media", entity_id,
                                        media_id=ids, enqueue="replace")
            except Exception as exc:
                LOGGER.warning("music_play_failed on %s: %s", entity_id, exc)

        self._spawn(run())
        return {"ok": True, "n": len(ids)}

    async def players(self) -> Dict[str, Any]:
        """Online Music Assistant players for the panel's speaker picker."""
        hit = self._players_cache.get("p", max_age=3)
        if hit is not None:
            return hit
        async with self._ws().session() as sess:
            registry = await sess.call({"type": "config/entity_registry/list"})
            states = await sess.call({"type": "get_states"})
        result = pick_players(registry, states)
        self._players_cache.put("p", result)
        return result

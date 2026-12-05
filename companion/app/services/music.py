# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

"""Music library browser for the panel, backed by Home Assistant's media browser.

The panel can't browse Music Assistant itself, so the companion asks Home Assistant (websocket
`media_player/browse_media`, the same call HA's own media browser uses) against a Music Assistant player
entity, and returns small, flat pages the panel can render as fixed rows.
"""
from __future__ import annotations

from typing import Any, Dict, List, Optional

from app.config import Settings
from app.services._common import TTLCache, truncate
from app.services.ha_ws import AuthenticatedWS, HomeAssistantWS

TITLE_MAX = 60

# Panel tabs -> how to recognise the matching top-level folder in Music Assistant's browse tree.
TABS = {
    "playlists": ("playlist",),
    "songs": ("track", "song"),
}


def _short(text: Any) -> str:
    text = " ".join(str(text or "").split())
    return truncate(text, TITLE_MAX)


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

    async def browse(self, tab: str = "", media_id: str = "", media_type: str = "",
                     offset: int = 0, limit: int = 7) -> Dict[str, Any]:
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
        return page(node, max(0, offset), max(1, min(limit, 20)))

    async def players(self) -> List[Dict[str, str]]:
        """Music Assistant media_player entities (to pick MUSIC_BROWSE_ENTITY)."""
        entries = await self._ws().call({"type": "config/entity_registry/list"})
        return [
            {"entity_id": e["entity_id"], "name": e.get("name") or e.get("original_name") or ""}
            for e in entries
            if e.get("platform") == "music_assistant" and e.get("entity_id", "").startswith("media_player.")
        ]

# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

import asyncio
import contextlib
import json
import time
from typing import Any, AsyncIterator, Dict

WS_CALL_TIMEOUT_S = 8.0


class AuthenticatedWS:
    """An authenticated Home Assistant websocket session that can issue multiple sequential calls."""

    def __init__(self, ws: Any, timeout: float = WS_CALL_TIMEOUT_S) -> None:
        self._ws = ws
        self._timeout = timeout
        self._next_id = 0

    async def call(self, message: Dict[str, Any]) -> Any:
        self._next_id += 1
        msg_id = self._next_id
        await asyncio.wait_for(self._ws.send(json.dumps({"id": msg_id, **message})), timeout=self._timeout)
        deadline = time.monotonic() + self._timeout
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise asyncio.TimeoutError("Home Assistant websocket reply timed out")
            reply = json.loads(await asyncio.wait_for(self._ws.recv(), timeout=remaining))
            if reply.get("id") == msg_id:
                break
        if not reply.get("success"):
            raise RuntimeError(f"Home Assistant error: {reply.get('error')}")
        return reply.get("result")


class HomeAssistantWS:
    """Minimal Home Assistant websocket client with per-call timeouts and session reuse."""

    def __init__(self, url: str, token: str, timeout: float = WS_CALL_TIMEOUT_S) -> None:
        self.url = url  # full websocket URL, e.g. Settings.ha_websocket_url
        self.token = token
        self.timeout = timeout

    @contextlib.asynccontextmanager
    async def session(self) -> AsyncIterator[AuthenticatedWS]:
        import websockets

        async with websockets.connect(self.url, open_timeout=6, close_timeout=2, max_size=8 * 1024 * 1024) as ws:
            json.loads(await asyncio.wait_for(ws.recv(), timeout=self.timeout))  # auth_required
            await asyncio.wait_for(
                ws.send(json.dumps({"type": "auth", "access_token": self.token})), timeout=self.timeout
            )
            auth = json.loads(await asyncio.wait_for(ws.recv(), timeout=self.timeout))
            if auth.get("type") != "auth_ok":
                raise RuntimeError(f"Home Assistant auth failed: {auth.get('message', auth.get('type'))}")
            yield AuthenticatedWS(ws, timeout=self.timeout)

    async def call(self, message: Dict[str, Any]) -> Any:
        async with self.session() as sess:
            return await sess.call(message)

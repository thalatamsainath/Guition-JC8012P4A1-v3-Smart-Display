# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

import importlib.util
import unittest
from unittest.mock import AsyncMock, patch

from app.config import Settings

HAS_WEB_DEPS = (
    all(importlib.util.find_spec(name) for name in ("fastapi", "httpx"))
    and any(importlib.util.find_spec(name) for name in ("python_multipart", "multipart"))
)


@unittest.skipUnless(HAS_WEB_DEPS, "FastAPI, HTTPX, and python-multipart are required")
class TestCompanionRoutes(unittest.TestCase):
    def setUp(self) -> None:
        from fastapi.testclient import TestClient

        from app import main

        self.main = main
        self.client = TestClient(main.app)
        self.addCleanup(self.client.close)

    def test_action_auth_accepts_both_headers(self) -> None:
        route = "/api/actions/upsnap/wake-nas"
        with patch.object(self.main, "settings", Settings(companion_api_key="action-key")), patch.object(
            self.main.homelab, "wake_synology_via_upsnap", new_callable=AsyncMock, return_value={"ok": True},
        ) as wake:
            self.assertEqual(self.client.post(route).status_code, 401)
            self.assertEqual(self.client.post(route, headers={"X-API-Key": "wrong"}).status_code, 401)
            wake.assert_not_awaited()
            for headers in ({"X-API-Key": "action-key"}, {"Authorization": "Bearer action-key"}):
                result = self.client.post(route, headers=headers)
                self.assertEqual((result.status_code, result.json()), (200, {"ok": True}))
            self.assertEqual(wake.await_count, 2)

    def test_wake_nas_raises_502_on_failure(self) -> None:
        with patch.object(self.main, "settings", Settings(companion_api_key="")), patch.object(
            self.main.homelab, "wake_synology_via_upsnap",
            new_callable=AsyncMock, return_value={"ok": False, "reason": "upsnap_unavailable"},
        ):
            result = self.client.post("/api/actions/upsnap/wake-nas")
        self.assertEqual((result.status_code, result.json()), (502, {"detail": "upsnap_unavailable"}))

    def test_homelab_route_does_not_fetch_legacy_train_board(self) -> None:
        snapshot = {"proxmox": [], "kubernetes": {"longhorn_healthy": None}}
        with patch.object(self.main.homelab, "get_snapshot", new_callable=AsyncMock, return_value=snapshot) as homelab, \
             patch.object(self.main.trains, "get_board", new_callable=AsyncMock) as trains:
            result = self.client.get("/api/homelab?force=true")
        self.assertEqual((result.status_code, result.json()), (200, snapshot))
        homelab.assert_awaited_once_with(force=True)
        trains.assert_not_awaited()

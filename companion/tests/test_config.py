# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

import json
import os
import tempfile
import unittest
from unittest.mock import patch

from app import config
from app.config import SUPERVISOR_WS_URL, Settings, addon_env


class TestSettings(unittest.TestCase):
    def test_defaults_match_without_environment(self) -> None:
        with patch.dict(os.environ, {}, clear=True):
            self.assertEqual(Settings.from_env(), Settings())

    def test_blank_numeric_values_use_defaults(self) -> None:
        with patch.dict(os.environ, {"SYNOLOGY_PORT": "", "RADAR_LAT": "  ", "CAMERA_LIVE_FPS": ""}, clear=True):
            self.assertEqual(Settings.from_env(), Settings())

    def test_invalid_number_names_the_setting(self) -> None:
        with patch.dict(os.environ, {"SYNOLOGY_PORT": "bad"}, clear=True):
            with self.assertRaisesRegex(ValueError, "SYNOLOGY_PORT"):
                Settings.from_env()

    def test_normalizes_board_url_and_infers_provider(self) -> None:
        with patch.dict(os.environ, {
            "TRAIN_PROVIDER": " ",
            "RAILDATA_API_KEY": "key",
            "RAILDATA_BOARD_URL": " https://example.invalid/GetDepartureBoard/ ",
        }, clear=True):
            settings = Settings.from_env()
        self.assertEqual(settings.train_provider, "raildata")
        self.assertEqual(settings.raildata_board_url, "https://example.invalid/GetDepartureBoard")


class TestHomeAssistantConnection(unittest.TestCase):
    def test_websocket_url_derives_from_base_url(self) -> None:
        self.assertEqual(Settings(ha_base_url="https://ha.lan:8123/").ha_websocket_url, "wss://ha.lan:8123/api/websocket")
        self.assertEqual(Settings(ha_base_url="http://192.168.1.10").ha_websocket_url, "ws://192.168.1.10/api/websocket")

    def test_supervisor_token_is_used_without_a_long_lived_token(self) -> None:
        with patch.dict(os.environ, {"SUPERVISOR_TOKEN": "sup"}, clear=True):
            settings = Settings.from_env()
        self.assertEqual(settings.ha_token, "sup")
        self.assertEqual(settings.ha_websocket_url, SUPERVISOR_WS_URL)

    def test_long_lived_token_wins_over_supervisor(self) -> None:
        with patch.dict(os.environ, {"SUPERVISOR_TOKEN": "sup", "HA_TOKEN": "mine"}, clear=True):
            settings = Settings.from_env()
        self.assertEqual(settings.ha_token, "mine")
        self.assertEqual(settings.ha_websocket_url, "ws://192.168.1.10/api/websocket")


class TestAddonOptions(unittest.TestCase):
    def _write(self, options: dict) -> str:
        fh = tempfile.NamedTemporaryFile("w", suffix=".json", delete=False)
        json.dump(options, fh)
        fh.close()
        self.addCleanup(os.unlink, fh.name)
        return fh.name

    def test_missing_file_is_empty(self) -> None:
        self.assertEqual(addon_env("/nonexistent/options.json"), {})

    def test_converts_options_to_environment_values(self) -> None:
        path = self._write({
            "synology_port": 5001,
            "proxmox_verify_tls": True,
            "scrypted_streams": ["front_door=rtsp://a/1", " ", "back=rtsp://a/2"],
            "ha_token": "",
            "radar_lat": 51.5,
        })
        self.assertEqual(addon_env(path), {
            "SYNOLOGY_PORT": "5001",
            "PROXMOX_VERIFY_TLS": "true",
            "SCRYPTED_STREAMS": "front_door=rtsp://a/1,back=rtsp://a/2",
            "RADAR_LAT": "51.5",
        })

    def test_from_env_applies_options_without_mutating_os_environ(self) -> None:
        path = self._write({
            "camera_live_fps": 12,
            "scrypted_streams": ["cam=rtsp://x/1"],
            "ha_token": "",
            "synology_host": "",
            "proxmox_hosts": [],
        })
        env = {"CAMERA_LIVE_FPS": "5"}
        with patch.dict(os.environ, env, clear=True), \
                patch.object(config, "ADDON_OPTIONS_PATH", path):
            settings = Settings.from_env()
            self.assertEqual(os.environ, {"CAMERA_LIVE_FPS": "5"})
        self.assertEqual(settings.camera_live_fps, 12)
        self.assertEqual(settings.scrypted_streams, {"cam": "rtsp://x/1"})
        self.assertEqual(settings.synology_host, "")
        self.assertEqual(settings.proxmox_hosts, {})

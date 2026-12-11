# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

import asyncio
import unittest
import unittest.mock
from unittest.mock import AsyncMock, patch

from app.config import Settings
from app.services.homelab import (
    HomelabAggregator,
    compute_wan_rates_mbps,
    normalize_prometheus_node_metrics,
    parse_cluster_resources,
    parse_drive_temps,
)


class TestHomelabMetrics(unittest.TestCase):
    def test_wan_rate_calculation_and_counter_reset(self) -> None:
        # 12.5 MB in 10s = 10 Mbps
        down, up = compute_wan_rates_mbps((100.0, 0, 0), (110.0, 12_500_000, 2_500_000))
        self.assertEqual(down, 10.0)
        self.assertEqual(up, 2.0)

        # Counter reset returns None safely
        self.assertEqual(compute_wan_rates_mbps((110.0, 500, 500), (120.0, 100, 100)), (None, None))

    def test_parse_drive_temps_ignores_invalid_values(self) -> None:
        self.assertEqual(parse_drive_temps("38, 36, 0, 40, bad, 150, 34"), 37.0)
        self.assertIsNone(parse_drive_temps("0, , -5"))

    def test_prometheus_node_normalization(self) -> None:
        nodes = normalize_prometheus_node_metrics(
            [
                {"metric": {"node": "192.168.1.41"}, "value": [1, "1"]},
                {"metric": {"node": "192.168.1.42"}, "value": [1, "0"]},
                {"metric": {"instance": "192.168.1.43:9100"}, "value": [1, "NaN"]},
            ]
        )
        by_name = {n.name: n for n in nodes}
        self.assertTrue(by_name["192.168.1.41"].online)
        self.assertFalse(by_name["192.168.1.42"].online)
        self.assertFalse(by_name["192.168.1.43"].online)

    def test_synology_push_ingest(self) -> None:
        agg = HomelabAggregator(Settings(state_dir=""))
        res = agg.ingest_synology_push(
            {
                "volume1UsedTB": "5.4",
                "volume1TotalTB": "8",
                "volume1Status": "normal",
                "driveTemps": "38,36,40,34",
                "storageWarnings": "",
            }
        )
        self.assertEqual(res["status"], "AWAKE")
        self.assertEqual(res["avg_drive_temp_c"], 37.0)

        warn = agg.ingest_synology_push({"storageWarnings": "Storage Pool 1: degraded"})
        self.assertEqual(warn["status"], "WARNING")


class TestClusterResources(unittest.TestCase):
    DATA = [
        {"type": "node", "node": "pve1", "status": "online", "cpu": 0.25, "maxcpu": 4, "mem": 24 * 1024**3, "maxmem": 32 * 1024**3},
        {"type": "node", "node": "pve3", "status": "online", "cpu": 0.05, "maxcpu": 8, "mem": 8 * 1024**3, "maxmem": 16 * 1024**3},
        {"type": "node", "node": "pve2", "status": "offline"},
        {"type": "qemu", "status": "running"}, {"type": "qemu", "status": "stopped"},
        {"type": "qemu", "status": "stopped", "template": 1},
        {"type": "lxc", "status": "running"}, {"type": "lxc", "status": "running"}, {"type": "lxc", "status": "stopped"},
        {"type": "storage", "status": "available"},
    ]

    def test_rollup(self) -> None:
        c = parse_cluster_resources(self.DATA, ["pve1", "pve2", "pve3"])
        self.assertEqual((c["nodes_online"], c["nodes_total"], c["cores"]), (2, 3, 12))
        self.assertEqual(c["cpu_pct"], 11.7)  # (0.25*4 + 0.05*8) / 12
        self.assertEqual((c["ram_pct"], c["mem_used_gb"], c["mem_total_gb"]), (66.7, 32.0, 48.0))
        self.assertEqual(c["vms"], {"running": 1, "stopped": 1})
        self.assertEqual(c["lxc"], {"running": 2, "stopped": 1})
        self.assertEqual([n["online"] for n in c["nodes"]], [True, False, True])
        self.assertEqual(c["node_metrics"][0]["cpu_pct"], 25.0)

    def test_unreachable(self) -> None:
        c = parse_cluster_resources(None, ["a", "b"])
        self.assertFalse(c["configured"])
        self.assertIsNone(c["cpu_pct"])


class TestSnapshotCoalescing(unittest.IsolatedAsyncioTestCase):
    async def test_cancelling_snapshot_drains_child_tasks(self) -> None:
        agg = HomelabAggregator(Settings(state_dir=""))
        entered = asyncio.Event()
        tasks = []

        async def block(*_args):
            tasks.append(asyncio.current_task())
            if len(tasks) == 5:
                entered.set()
            await asyncio.Future()

        with patch.multiple(
            agg, _fetch_proxmox=block, _fetch_k8s_prometheus=block,
            _fetch_opnsense_wan=block, _fetch_adguard=block, _refresh_synology=block,
        ):
            snapshot = asyncio.create_task(agg.get_snapshot())
            try:
                await asyncio.wait_for(entered.wait(), timeout=1)
            finally:
                snapshot.cancel()
                await asyncio.gather(snapshot, return_exceptions=True)
        self.assertTrue(all(task.cancelled() for task in tasks))

    async def test_upstream_failures_keep_structured_responses(self) -> None:
        agg = HomelabAggregator(
            Settings(proxmox_api_token="tok", prometheus_url="https://example.invalid", upsnap_device_id="test", state_dir="")
        )
        client = AsyncMock()
        client.get.side_effect = OSError("offline")
        client.post.side_effect = OSError("offline")
        with patch.object(agg, "_http", return_value=client):
            pve, cluster = await agg._fetch_proxmox()
            k8s = await agg._fetch_k8s_prometheus()
            wake = await agg.wake_synology_via_upsnap()
        self.assertTrue(pve)
        self.assertNotIn("node_metrics", cluster)
        self.assertIsNone(k8s["longhorn_healthy"])
        self.assertEqual(wake, {"ok": False, "reason": "upsnap_unavailable"})

    async def test_shutdown_uses_upsnap_shutdown_endpoint(self) -> None:
        agg = HomelabAggregator(Settings(upsnap_url="http://upsnap", upsnap_device_id="dev1", state_dir=""))
        agg._synology.awake = True
        client = AsyncMock()
        client.get.return_value = unittest.mock.Mock(status_code=200)
        with patch.object(agg, "_http", return_value=client), \
                patch.object(agg._dsm, "shutdown", new_callable=AsyncMock) as dsm_shutdown:
            result = await agg.shutdown_synology()
        self.assertEqual(result, {"ok": True})
        self.assertEqual(client.get.call_args.args[0], "http://upsnap/api/upsnap/shutdown/dev1")
        dsm_shutdown.assert_not_called()
        self.assertFalse(agg._synology.awake)

        client.get.return_value = unittest.mock.Mock(status_code=500)
        with patch.object(agg, "_http", return_value=client):
            self.assertEqual(await agg.shutdown_synology(), {"ok": False, "status_code": 500})

    async def test_synology_push_invalidates_snapshot_cache(self) -> None:
        agg = HomelabAggregator(Settings(adguard_primary_url="", adguard_backup_url="", state_dir=""))
        with patch.object(agg, "_http"), patch.object(agg, "_check_tcp", return_value=True):
            before = await agg.get_snapshot()
            agg.ingest_synology_push({"driveTemps": "34,38", "storageWarnings": "Pool degraded"})
            after = await agg.get_snapshot()
        self.assertEqual(before["synology"]["warnings"], "")
        self.assertEqual(after["synology"]["warnings"], "Pool degraded")
        self.assertEqual(after["synology"]["avg_drive_temp_c"], 36.0)

    async def test_concurrent_get_snapshot_fetches_once(self) -> None:
        agg = HomelabAggregator(Settings(summary_refresh_seconds=15, state_dir=""))
        wan_calls = 0

        async def fake_pve():
            await asyncio.sleep(0.02)
            return [], parse_cluster_resources(None, [])

        async def fake_k8s():
            return {"configured": False, "nodes": [], "ready_nodes": 0, "total_nodes": 0, "longhorn_healthy": None}

        async def fake_wan():
            nonlocal wan_calls
            wan_calls += 1
            await asyncio.sleep(0.02)
            return {"configured": True, "down_mbps": 42.5, "up_mbps": 12.0}

        async def fake_adg():
            return {"queries_today": 100, "blocked_today": 20, "blocked_pct": 20.0}

        agg._fetch_proxmox = fake_pve  # type: ignore[method-assign]
        agg._fetch_k8s_prometheus = fake_k8s  # type: ignore[method-assign]
        agg._fetch_opnsense_wan = fake_wan  # type: ignore[method-assign]
        agg._fetch_adguard = fake_adg  # type: ignore[method-assign]
        agg._check_tcp = lambda host, port, timeout=1.2: False  # type: ignore[method-assign]

        s1, s2 = await asyncio.gather(agg.get_snapshot(), agg.get_snapshot())
        self.assertEqual(wan_calls, 1)
        self.assertIs(s1, s2)
        self.assertEqual(s1["wan"]["down_mbps"], 42.5)

    async def test_synology_stats_retries_soon_after_boot_failure(self) -> None:
        agg = HomelabAggregator(
            Settings(synology_username="admin", synology_password="pw", synology_stats_refresh_seconds=600, state_dir="")
        )
        attempts = 0

        async def flaky_stats():
            nonlocal attempts
            attempts += 1
            if attempts == 1:
                raise RuntimeError("dsm booting")
            return {"volume1_used_tb": "3.0", "volume1_total_tb": "8.0"}

        agg._dsm.storage_stats = flaky_stats  # type: ignore[method-assign]
        await agg._refresh_synology_stats(1000.0)
        self.assertEqual(attempts, 1)
        # Still inside 60s failure backoff
        await agg._refresh_synology_stats(1030.0)
        self.assertEqual(attempts, 1)
        # After 60s backoff, retries and succeeds (does NOT wait 600s)
        await agg._refresh_synology_stats(1061.0)
        self.assertEqual(attempts, 2)
        self.assertEqual(agg._synology.volume1_used_tb, "3.0")
        # Now waits the full 600s interval
        await agg._refresh_synology_stats(1500.0)
        self.assertEqual(attempts, 2)


class TestHomelabExtras(unittest.IsolatedAsyncioTestCase):
    def test_parse_uptime_seconds(self) -> None:
        from app.services.homelab import parse_uptime_seconds

        self.assertEqual(parse_uptime_seconds("12 days, 04:13:22"), 12 * 86400 + 4 * 3600 + 13 * 60 + 22)
        self.assertEqual(parse_uptime_seconds("1 day, 3:20"), 86400 + 3 * 3600 + 20 * 60)
        self.assertEqual(parse_uptime_seconds("04:13:22"), 4 * 3600 + 13 * 60 + 22)
        self.assertEqual(parse_uptime_seconds("3600"), 3600)
        self.assertEqual(parse_uptime_seconds(42.9), 42)
        self.assertIsNone(parse_uptime_seconds("soon"))
        self.assertIsNone(parse_uptime_seconds(None))

    def test_parse_gateway_status_picks_wan(self) -> None:
        from app.services.homelab import parse_gateway_status

        data = {"items": [
            {"name": "LAN_GW", "status": "down", "delay": "1 ms", "loss": "100 %"},
            {"name": "WAN_DHCP", "status": "none", "status_translated": "Online", "delay": "9.1 ms", "loss": "0.0 %"},
        ]}
        self.assertEqual(parse_gateway_status(data, "wan"),
                         {"gateway_online": True, "gateway_delay_ms": 9.1, "gateway_loss_pct": 0.0})
        self.assertFalse(parse_gateway_status({"items": [{"name": "WAN_GW", "status": "down"}]}, "wan")["gateway_online"])
        self.assertIsNone(parse_gateway_status({}, "wan")["gateway_online"])
        live = {"items": [
            {"name": "WAN_DHCP6", "address": "fe80::1", "status": "down", "delay": "~", "loss": "~"},
            {"name": "WAN_PPPOE", "address": "84.65.0.1", "status": "none", "delay": "~", "loss": "~"},
        ]}
        self.assertEqual(parse_gateway_status(live, "wan"),
                         {"gateway_online": True, "gateway_delay_ms": None, "gateway_loss_pct": None})

    async def test_opnsense_extras_are_optional(self) -> None:
        agg = HomelabAggregator(Settings(opnsense_api_key="k", opnsense_api_secret="s", state_dir=""))

        def response(payload):
            resp = unittest.mock.MagicMock()
            resp.json.return_value = payload
            return resp

        async def fake_get(url, **_):
            if url.endswith("/interface"):
                return response({"interfaces": {"wan": {"bytes received": "1000", "bytes transmitted": "500"}}})
            if url.endswith("/gateway/status"):
                raise OSError("forbidden")
            return response({"uptime": "2 days, 01:00:00"})

        client = AsyncMock()
        client.get.side_effect = fake_get
        with patch.object(agg, "_http", return_value=client):
            wan = await agg._fetch_opnsense_wan()
        self.assertNotIn("error", wan)
        self.assertEqual(wan["uptime_s"], 2 * 86400 + 3600)
        self.assertIsNone(wan["gateway_online"])

    async def test_opnsense_malformed_or_missing_wan_preserves_sample(self) -> None:
        agg = HomelabAggregator(Settings(opnsense_api_key="k", opnsense_api_secret="s", state_dir=""))
        agg._last_wan_sample = (1000.0, 1234, 5678)

        def response(payload):
            resp = unittest.mock.MagicMock()
            resp.json.return_value = payload
            return resp

        async def fake_malformed(url, **_):
            if url.endswith("/interface"):
                return response({"interfaces": {"wan": {"bytes received": None, "bytes transmitted": "bad"}}})
            raise OSError("skip")

        client = AsyncMock()
        client.get.side_effect = fake_malformed
        with patch.object(agg, "_http", return_value=client):
            wan = await agg._fetch_opnsense_wan()
        self.assertIsNone(wan["down_mbps"])
        self.assertEqual(agg._last_wan_sample, (1000.0, 1234, 5678))

        async def fake_missing(url, **_):
            if url.endswith("/interface"):
                return response({"interfaces": {"lan": {"bytes received": "10", "bytes transmitted": "20"}}})
            raise OSError("skip")

        client.get.side_effect = fake_missing
        with patch.object(agg, "_http", return_value=client):
            wan = await agg._fetch_opnsense_wan()
        self.assertIsNone(wan["up_mbps"])
        self.assertEqual(agg._last_wan_sample, (1000.0, 1234, 5678))

    async def test_adguard_avg_processing_is_query_weighted(self) -> None:
        agg = HomelabAggregator(Settings(adguard_primary_url="http://a", adguard_backup_url="http://b", state_dir=""))

        def response(payload):
            resp = unittest.mock.MagicMock()
            resp.json.return_value = payload
            return resp

        async def fake_get(url, **_):
            if url.endswith("/control/status"):
                return response({"protection_enabled": True})
            if url.startswith("http://a"):
                return response({"num_dns_queries": 300, "num_blocked_filtering": 30, "avg_processing_time": 0.004})
            return response({"num_dns_queries": 100, "num_blocked_filtering": 10, "avg_processing_time": 0.008})

        client = AsyncMock()
        client.get.side_effect = fake_get
        with patch.object(agg, "_http", return_value=client):
            adg = await agg._fetch_adguard()
        self.assertEqual(adg["avg_processing_ms"], 5.0)
        self.assertEqual(adg["queries_today"], 400)
        self.assertIsNone(adg["paused_remaining_s"])

    async def test_adguard_pause_and_resume(self) -> None:
        agg = HomelabAggregator(Settings(adguard_primary_url="http://a", adguard_backup_url="http://b", state_dir=""))

        def response(payload):
            resp = unittest.mock.MagicMock()
            resp.json.return_value = payload
            return resp

        async def fake_get(url, **_):
            if url.endswith("/control/status"):
                return response({"protection_enabled": False, "protection_disabled_duration": 600500})
            return response({"num_dns_queries": 10, "num_blocked_filtering": 1})

        client = AsyncMock()
        client.get.side_effect = fake_get
        client.post.return_value = unittest.mock.MagicMock(status_code=200)
        with patch.object(agg, "_http", return_value=client):
            adg = await agg._fetch_adguard()
            resumed = await agg.resume_adguard()
        self.assertFalse(adg["protection_enabled"])
        self.assertEqual(adg["paused_remaining_s"], 600)
        self.assertEqual(resumed, {"ok": True, "results": {"primary": True, "backup": True}})
        self.assertEqual(client.post.call_args.kwargs["json"], {"enabled": True})

        client.post.return_value = unittest.mock.MagicMock(status_code=500)
        with patch.object(agg, "_http", return_value=client):
            failed_pause = await agg.pause_adguard(minutes=5)
            failed_resume = await agg.resume_adguard()
        self.assertEqual(
            failed_pause,
            {"ok": False, "paused_minutes": 5, "results": {"primary": False, "backup": False}, "reason": "adguard_unavailable"},
        )
        self.assertEqual(
            failed_resume,
            {"ok": False, "results": {"primary": False, "backup": False}, "reason": "adguard_unavailable"},
        )

    async def test_dsm_shutdown_error_hides_raw_exception(self) -> None:
        agg = HomelabAggregator(Settings(synology_host="nas.local", synology_username="u", synology_password="p", state_dir=""))
        with patch.object(agg._dsm, "shutdown", new_callable=AsyncMock, side_effect=RuntimeError("secret stack trace")):
            result = await agg.shutdown_synology()
        self.assertEqual(result, {"ok": False, "reason": "synology_shutdown_failed"})

    def test_synology_storage_survives_restart(self) -> None:
        import tempfile

        with tempfile.TemporaryDirectory() as tmp:
            first = HomelabAggregator(Settings(state_dir=tmp))
            first.ingest_synology_push({"volume2UsedTB": "10.3", "volume2TotalTB": "53.7", "driveTemps": "31,33"})
            second = HomelabAggregator(Settings(state_dir=tmp))
            snap = second._synology.to_dict()
        self.assertFalse(snap["awake"])
        self.assertEqual((snap["volume2_used_tb"], snap["volume2_total_tb"]), ("10.3", "53.7"))
        self.assertEqual(snap["avg_drive_temp_c"], 32.0)
        self.assertIsNotNone(snap["stats_ts"])


class TestKubernetesChecklist(unittest.IsolatedAsyncioTestCase):
    async def test_k8s_checklist_fields(self) -> None:
        agg = HomelabAggregator(Settings(prometheus_url="https://prom", state_dir=""))
        replies = {
            "kube_node_status_condition": [{"metric": {"node": n}, "value": [0, "1"]} for n in ("a", "b", "c")],
            "robustness == 1": [{"metric": {}, "value": [0, "17"]}],
            "robustness == 2": [{"metric": {}, "value": [0, "1"]}],
            "robustness == 3": [{"metric": {}, "value": [0, "0"]}],
            'phase="Running"': [{"metric": {}, "value": [0, "80"]}],
            'phase="Failed"': [{"metric": {}, "value": [0, "2"]}],
            "last_backup_at": [{"metric": {}, "value": [0, "1796380000"]}],
            "ALERTS": [
                {"metric": {"alertname": "KubeJobFailed", "severity": "warning"}, "value": [0, "4"]},
                {"metric": {"alertname": "NodeDown", "severity": "critical"}, "value": [0, "1"]},
            ],
            "omni_exporter_cluster_info": [{"metric": {"talos_version": "1.14.5", "kubernetes_version": "1.37.2"}, "value": [0, "1"]}],
        }

        async def fake_get(url, params=None, timeout=None):
            q = params["query"]
            for key, result in replies.items():
                if key in q:
                    break
            else:
                raise OSError("unexpected query " + q)
            resp = unittest.mock.Mock()
            resp.raise_for_status = lambda: None
            resp.json = lambda: {"data": {"result": result}}
            return resp

        client = AsyncMock()
        client.get.side_effect = fake_get
        with patch.object(agg, "_http", return_value=client):
            k = await agg._fetch_k8s_prometheus()
        self.assertNotIn("error", k)
        self.assertEqual((k["ready_nodes"], k["total_nodes"]), (3, 3))
        self.assertEqual((k["longhorn_healthy"], k["longhorn_degraded"], k["longhorn_faulted"]), (17, 1, 0))
        self.assertEqual((k["pods_running"], k["pods_failed"]), (80, 2))
        self.assertEqual(k["last_backup_ts"], 1796380000.0)
        self.assertEqual((k["alerts_critical"], k["alerts_warning"], k["top_alert"]), (1, 4, "NodeDown"))
        self.assertEqual((k["talos_version"], k["k8s_version"]), ("1.14.5", "1.37.2"))

    async def test_k8s_optional_queries_fail_soft(self) -> None:
        agg = HomelabAggregator(Settings(prometheus_url="https://prom", state_dir=""))

        async def fake_get(url, params=None, timeout=None):
            if "kube_node_status_condition" not in params["query"]:
                raise OSError("down")
            resp = unittest.mock.Mock()
            resp.raise_for_status = lambda: None
            resp.json = lambda: {"data": {"result": [{"metric": {"node": "a"}, "value": [0, "1"]}]}}
            return resp

        client = AsyncMock()
        client.get.side_effect = fake_get
        with patch.object(agg, "_http", return_value=client):
            k = await agg._fetch_k8s_prometheus()
        self.assertNotIn("error", k)
        self.assertEqual(k["ready_nodes"], 1)
        self.assertIsNone(k["pods_failed"])
        self.assertIsNone(k["alerts_warning"])


if __name__ == "__main__":
    unittest.main()

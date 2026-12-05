# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

import unittest

from app.services.homelab import SynologySnapshot
from app.services.synology import format_detail, parse_storage_info, sum_volumes

SAMPLE = {
    "volumes": [
        {"id": "volume_1", "status": "normal", "size": {"total": "7672000000000", "used": "3210000000000"}},
        {"id": "volume_2", "status": "normal", "size": {"total": 2000000000000, "used": 500000000000}},
    ],
    "disks": [{"id": "sata1", "temp": 34}, {"id": "sata2", "temp": "36"}, {"id": "sata3", "temp": 0}],
}


class TestSynologyStats(unittest.TestCase):
    def test_parse_storage_info(self) -> None:
        out = parse_storage_info(SAMPLE)
        self.assertEqual(out["volume1_used_tb"], "3.2")
        self.assertEqual(out["volume1_total_tb"], "7.7")
        self.assertEqual(out["volume1_status"], "normal")
        self.assertEqual(out["volume2_total_tb"], "2.0")
        self.assertEqual(out["avg_drive_temp_c"], 35.0)  # 0 °C reading ignored

    def test_parse_tolerates_empty_payload(self) -> None:
        out = parse_storage_info({})
        self.assertEqual(out["volume1_total_tb"], "")
        self.assertIsNone(out["avg_drive_temp_c"])

    def test_detail_never_shows_none_or_bare_tb(self) -> None:
        self.assertEqual(format_detail("3.2", "7.7", 35.0), "3.2 of 7.7 TB  ·  35 °C")
        self.assertEqual(format_detail("", "", None), "")
        self.assertEqual(format_detail("", "", 34.0), "34 °C")

    def test_detail_sums_all_volumes(self) -> None:
        self.assertEqual(sum_volumes(("0.2", "1.0"), ("10.3", "53.7")), ("10.5", "54.7"))
        self.assertEqual(sum_volumes(("1.0", "2.0"), ("", "")), ("1.0", "2.0"))
        self.assertEqual(sum_volumes(("", ""), ("", "")), ("", ""))
        snap = SynologySnapshot(awake=True, volume1_used_tb="0.2", volume1_total_tb="1.0",
                                volume2_used_tb="10.3", volume2_total_tb="53.7", avg_drive_temp_c=31.9)
        self.assertEqual(snap.to_dict()["detail"], "10.5 of 54.7 TB  ·  32 °C")

    def test_snapshot_detail_only_when_awake(self) -> None:
        snap = SynologySnapshot(awake=False, volume1_used_tb="1.0", volume1_total_tb="2.0")
        self.assertEqual(snap.to_dict()["detail"], "")
        snap.awake = True
        self.assertEqual(snap.to_dict()["detail"], "1.0 of 2.0 TB")


if __name__ == "__main__":
    unittest.main()

# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations

import asyncio
import os
import unittest
from unittest.mock import patch

from app.config import Settings
from app.services import live
from app.services.live import Feed, LiveFeeds, _is_vaapi_error, ffmpeg_args, multipart_part, split_jpegs

A = b"\xff\xd8" + b"aaa\xff\x00bb" + b"\xff\xd9"
B = b"\xff\xd8" + b"cc" + b"\xff\xd9"


class TestSplit(unittest.TestCase):
    def test_complete_and_partial_frames(self) -> None:
        buf = bytearray(b"junk" + A + B + b"\xff\xd8part")
        self.assertEqual(split_jpegs(buf), [A, B])
        self.assertEqual(bytes(buf), b"\xff\xd8part")
        buf += b"ial\xff\xd9"
        self.assertEqual(split_jpegs(buf), [b"\xff\xd8partial\xff\xd9"])
        self.assertEqual(bytes(buf), b"")

    def test_no_marker_drops_garbage(self) -> None:
        buf = bytearray(b"no frames here")
        self.assertEqual(split_jpegs(buf), [])
        self.assertEqual(bytes(buf), b"")

    def test_multipart_part(self) -> None:
        part = multipart_part(A)
        self.assertTrue(part.startswith(b"--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %d\r\n\r\n" % len(A)))
        self.assertTrue(part.endswith(A + b"\r\n"))


class TestConfig(unittest.TestCase):
    def test_cameras_and_ffmpeg_args(self) -> None:
        s = Settings(scrypted_cameras={"front_door": "http://x/snap"}, scrypted_streams={"garden": "rtsp://y/1"})
        feeds = LiveFeeds(s, scrypted=None)  # type: ignore[arg-type]
        self.assertEqual(feeds.cameras(), [
            {"name": "front_door", "title": "Front door", "live": False},
            {"name": "garden", "title": "Garden", "live": True},
        ])
        args = ffmpeg_args("rtsp://y/1", 480, 640, quality=10, hwaccel="none")
        self.assertIn("rtsp://y/1", args)
        vf = args[args.index("-vf") + 1]
        self.assertNotIn("fps=", vf)
        self.assertIn("scale=480:640:force_original_aspect_ratio=decrease:flags=fast_bilinear,", vf)
        self.assertIn("-flush_packets", args)
        self.assertEqual(args[args.index("-q:v") + 1], "10")
        self.assertEqual(args[args.index("-timeout") + 1], "2000000")
        self.assertLess(args.index("-timeout"), args.index("-i"))
        self.assertEqual(args[args.index("-fps_mode") + 1], "passthrough")
        self.assertGreater(args.index("-fps_mode"), args.index("-i"))

        va_args = ffmpeg_args("rtsp://y/1", 480, 640, quality=10, hwaccel="vaapi")
        self.assertIn("-hwaccel", va_args)
        self.assertIn("vaapi", va_args)
        self.assertIn("scale_vaapi=w=480:h=640:force_original_aspect_ratio=decrease,hwdownload,format=nv12,", va_args[va_args.index("-vf") + 1])


class TestFeed(unittest.IsolatedAsyncioTestCase):
    async def test_stop_closes_viewer_waiting_for_first_frame(self) -> None:
        started = asyncio.Event()

        async def produce(_feed: Feed) -> None:
            started.set()
            await asyncio.Future()

        feed = Feed("t", produce)
        frames = feed.frames()
        waiting = asyncio.create_task(frames.__anext__())
        await started.wait()
        await feed.stop()
        with self.assertRaises(StopAsyncIteration):
            await asyncio.wait_for(waiting, timeout=1)
        await frames.aclose()
        self.assertEqual(feed.viewers, 0)

    async def test_viewers_get_newest_frame_and_producer_stops(self) -> None:
        async def produce(feed: Feed) -> None:
            for i in range(3):
                await feed.publish(b"f%d" % i)
                await asyncio.sleep(0.01)
            while feed.viewers:
                await asyncio.sleep(0.01)

        feed = Feed("t", produce)
        got = []
        frames = feed.frames()
        try:
            async for jpeg in frames:
                got.append(jpeg)
                if jpeg == b"f2":
                    break
        finally:
            await frames.aclose()
        self.assertEqual(got[-1], b"f2")
        self.assertEqual(feed.viewers, 0)

    async def test_publish_skips_duplicate_frames(self) -> None:
        feed = Feed("dup", lambda _: asyncio.sleep(0))
        self.assertTrue(await feed.publish(A))
        self.assertEqual(feed.seq, 1)
        self.assertFalse(await feed.publish(A))
        self.assertEqual(feed.seq, 1)
        self.assertTrue(await feed.publish(B))
        self.assertEqual(feed.seq, 2)

    async def test_allowed_sizes_and_shutdown_cleanup(self) -> None:
        self.assertTrue(LiveFeeds.allowed_size(480, 640))
        self.assertTrue(LiveFeeds.allowed_size(900, 540))
        self.assertFalse(LiveFeeds.allowed_size(123, 456))

        s = Settings(scrypted_cameras={"cam": "http://x/snap"})
        feeds = LiveFeeds(s, scrypted=None)  # type: ignore[arg-type]
        stopped = asyncio.Event()

        async def blocking_produce(feed: Feed) -> None:
            try:
                await asyncio.sleep(60)
            finally:
                stopped.set()

        f = Feed("cam@480x640", blocking_produce)
        f.viewers = 1
        feeds._feeds[("cam", 480, 640)] = f
        f._ensure_running()
        await asyncio.sleep(0.02)
        await feeds.shutdown()
        self.assertTrue(stopped.is_set())
        self.assertEqual(feeds._feeds, {})


class _FakeProc:
    def __init__(self, stderr_bytes: bytes, returncode: int = 1) -> None:
        self.stdout = asyncio.StreamReader()
        self.stdout.feed_eof()
        self.stderr = asyncio.StreamReader()
        self.stderr.feed_data(stderr_bytes)
        self.stderr.feed_eof()
        self.returncode = returncode

    def kill(self) -> None:
        pass

    async def wait(self) -> int:
        return self.returncode


class TestVaapiFallback(unittest.IsolatedAsyncioTestCase):
    def test_is_vaapi_error_markers(self) -> None:
        self.assertTrue(_is_vaapi_error("Device creation failed: -542398533.\nFailed to set value '/dev/dri/renderD128' for option 'hwaccel_device'"))
        self.assertTrue(_is_vaapi_error("libva error: vaGetDriverNames() failed with unknown libva error"))
        self.assertFalse(_is_vaapi_error("[rtsp @ 0x123] Connection to tcp://192.168.1.50:554 failed: Connection refused"))
        self.assertFalse(_is_vaapi_error("[rtsp @ 0x123] method DESCRIBE failed: 503 Service Unavailable"))

    async def test_rtsp_failure_does_not_latch_vaapi_failed(self) -> None:
        s = Settings(scrypted_streams={"cam": "rtsp://192.168.1.50:554/stream"}, ffmpeg_hwaccel="auto")
        feeds = LiveFeeds(s, scrypted=None)  # type: ignore[arg-type]
        feed = Feed("cam@480x640", lambda _: asyncio.sleep(0))
        feed.viewers = 1
        proc = _FakeProc(b"Connection to tcp://192.168.1.50:554 failed: Connection refused\n")
        with (
            patch("app.services.live.vaapi_available", return_value=True),
            patch("app.services.live.asyncio.create_subprocess_exec", return_value=proc),
        ):
            with self.assertRaises(RuntimeError):
                await feeds._produce_rtsp(feed, "rtsp://192.168.1.50:554/stream", 480, 640)
            self.assertFalse(feeds._vaapi_failed)
            self.assertEqual(feeds._select_hwaccel(), "vaapi")

    async def test_vaapi_driver_error_latches_cpu_fallback(self) -> None:
        s = Settings(scrypted_streams={"cam": "rtsp://192.168.1.50:554/stream"}, ffmpeg_hwaccel="auto")
        feeds = LiveFeeds(s, scrypted=None)  # type: ignore[arg-type]
        feed = Feed("cam@480x640", lambda _: asyncio.sleep(0))
        feed.viewers = 1
        proc = _FakeProc(b"[AVHWDeviceContext @ 0x1] Device creation failed: -1.\nFailed setup for format vaapi_vld: hwaccel initialisation returned error.\n")
        with (
            patch("app.services.live.vaapi_available", return_value=True),
            patch("app.services.live.asyncio.create_subprocess_exec", return_value=proc),
        ):
            with self.assertRaises(RuntimeError):
                await feeds._produce_rtsp(feed, "rtsp://192.168.1.50:554/stream", 480, 640)
        self.assertTrue(feeds._vaapi_failed)
        self.assertEqual(feeds._select_hwaccel(), "none")
        # The CPU fallback expires, so a transient GPU failure doesn't disable VAAPI until restart.
        assert feeds._vaapi_failed_at is not None
        feeds._vaapi_failed_at -= live.VAAPI_RETRY_S + 1
        with patch("app.services.live.vaapi_available", return_value=True):
            self.assertEqual(feeds._select_hwaccel(), "vaapi")
        self.assertIsNone(feeds._vaapi_failed_at)

    async def test_forced_vaapi_does_not_fall_back_to_cpu_on_vaapi_error(self) -> None:
        s = Settings(scrypted_streams={"cam": "rtsp://192.168.1.50:554/stream"}, ffmpeg_hwaccel="vaapi")
        feeds = LiveFeeds(s, scrypted=None)  # type: ignore[arg-type]
        feed = Feed("cam@480x640", lambda _: asyncio.sleep(0))
        feed.viewers = 1
        proc = _FakeProc(b"Device creation failed: -1.\n")
        with (
            patch("app.services.live.vaapi_available", return_value=True),
            patch("app.services.live.asyncio.create_subprocess_exec", return_value=proc),
        ):
            with self.assertRaises(RuntimeError):
                await feeds._produce_rtsp(feed, "rtsp://192.168.1.50:554/stream", 480, 640)
            self.assertEqual(feeds._select_hwaccel(), "vaapi")

    async def test_already_exited_ffmpeg_cleanup_preserves_runtime_error(self) -> None:
        s = Settings(scrypted_streams={"cam": "rtsp://192.168.1.50:554/stream"}, ffmpeg_hwaccel="none")
        feeds = LiveFeeds(s, scrypted=None)  # type: ignore[arg-type]
        feed = Feed("cam@480x640", lambda _: asyncio.sleep(0))
        feed.viewers = 1

        class _GoneProc(_FakeProc):
            def __init__(self) -> None:
                super().__init__(b"boom\n", returncode=1)
                self.returncode = None  # simulates race before wait() updates returncode

            def kill(self) -> None:
                raise ProcessLookupError

            async def wait(self) -> int:
                self.returncode = 1
                return 1

        with patch("app.services.live.asyncio.create_subprocess_exec", return_value=_GoneProc()):
            with self.assertRaisesRegex(RuntimeError, "ffmpeg exited: boom"):
                await feeds._produce_rtsp(feed, "rtsp://192.168.1.50:554/stream", 480, 640)

    def test_camera_live_fps_defaults_to_15(self) -> None:
        self.assertEqual(Settings().camera_live_fps, 15)
        with patch.dict(os.environ, {}, clear=True):
            self.assertEqual(Settings.from_env().camera_live_fps, 15)


if __name__ == "__main__":
    unittest.main()

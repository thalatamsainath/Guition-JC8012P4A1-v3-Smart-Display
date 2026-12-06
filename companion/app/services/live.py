# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

"""Live camera feeds for the panel as MJPEG (multipart/x-mixed-replace of baseline JPEG frames).

The ESP32-P4 can't decode H.264, so the companion does the video work:
- With an RTSP URL for the camera (SCRYPTED_STREAMS, e.g. Scrypted's Rebroadcast URL), ffmpeg pulls the stream and
  emits frames scaled and padded to the panel's box at CAMERA_LIVE_FPS.
- Without one, the feed falls back to fresh Scrypted snapshots, about one a second.

One producer runs per camera and size, shared by every viewer, and it stops LIVE_IDLE_S after the last viewer leaves.
Slow viewers just skip frames: each one always gets the newest frame.
"""
from __future__ import annotations

import asyncio
import contextlib
from functools import partial
import logging
import os
import time
from typing import AsyncIterator, Awaitable, Callable, Dict, List, Optional, Tuple

from app.config import Settings
from app.services.scrypted import PAD_COLOR, ScryptedProxy

LOGGER = logging.getLogger(__name__)

BOUNDARY = "frame"
LIVE_IDLE_S = 15.0
RTSP_TIMEOUT_US = 2_000_000
STDOUT_TIMEOUT_S = 3.0
FRAME_STALL_TIMEOUT_S = 4.0
# After VAAPI fails to start (in auto mode), decode on the CPU for this long, then try the GPU again: an SR-IOV
# GPU slice can fail transiently, e.g. while another VM's slice is starting up at the same moment.
VAAPI_RETRY_S = 600.0
SOI = b"\xff\xd8"
EOI = b"\xff\xd9"
ALLOWED_LIVE_SIZES = frozenset({(480, 640), (640, 480), (900, 540), (540, 900)})
STDERR_TAIL_BYTES = 512
VAAPI_DEVICE = "/dev/dri/renderD128"


def vaapi_available() -> bool:
    return os.access(VAAPI_DEVICE, os.R_OK | os.W_OK)


_VAAPI_ERR_MARKERS = (
    "vaapi",
    "/dev/dri",
    "vainitialize",
    "hwaccel",
    "scale_vaapi",
    "hwdownload",
    "device creation failed",
    "libva",
    "no va display",
)


def _is_vaapi_error(stderr: str) -> bool:
    low = stderr.lower()
    return any(marker in low for marker in _VAAPI_ERR_MARKERS)


def split_jpegs(buffer: bytearray) -> List[bytes]:
    """Pop every complete JPEG (SOI..EOI) from the front of `buffer`; leave any partial frame in it.

    ffmpeg's MJPEG output is a plain concatenation of baseline JPEGs without thumbnails, and inside entropy-coded
    data 0xFF is always byte-stuffed, so the first EOI after an SOI ends that frame.
    """
    frames: List[bytes] = []
    while True:
        start = buffer.find(SOI)
        if start < 0:
            buffer.clear()
            return frames
        end = buffer.find(EOI, start + 2)
        if end < 0:
            if start:
                del buffer[:start]
            return frames
        frames.append(bytes(buffer[start : end + 2]))
        del buffer[: end + 2]


def multipart_part(jpeg: bytes) -> bytes:
    head = f"--{BOUNDARY}\r\nContent-Type: image/jpeg\r\nContent-Length: {len(jpeg)}\r\n\r\n".encode()
    return head + jpeg + b"\r\n"


def ffmpeg_args(
    rtsp_url: str,
    width: int,
    height: int,
    quality: int = 10,
    hwaccel: str = "none",
) -> List[str]:
    """Build ffmpeg command that turns an RTSP stream into flushed baseline MJPEG frames.

    Deliberately omits `-vf fps=...` (which fabricates duplicate JPEGs and stalls on Reolink's
    variable/jittery RTSP timestamps); rate limiting and deduplication happen in Python instead.
    When `hwaccel == "vaapi"`, H.264/HEVC decode and downscaling run on the Intel iGPU while the
    tiny 480x640 baseline yuvj420p MJPEG encode stays in software for 100% ESP32-P4 HW JPEG compatibility.
    """
    pad = "0x%02X%02X%02X" % PAD_COLOR
    cmd = ["ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error"]
    if hwaccel == "vaapi":
        cmd += ["-hwaccel", "vaapi", "-hwaccel_device", VAAPI_DEVICE, "-hwaccel_output_format", "vaapi"]
        vf = (
            f"scale_vaapi=w={width}:h={height}:force_original_aspect_ratio=decrease,"
            f"hwdownload,format=nv12,"
            f"pad={width}:{height}:(ow-iw)/2:(oh-ih)/2:color={pad},format=yuvj420p"
        )
    else:
        vf = (
            f"scale={width}:{height}:force_original_aspect_ratio=decrease:flags=fast_bilinear,"
            f"pad={width}:{height}:(ow-iw)/2:(oh-ih)/2:color={pad},format=yuvj420p"
        )
    cmd += [
        "-rtsp_transport", "tcp",
        "-timeout", str(RTSP_TIMEOUT_US),
        "-fflags", "+nobuffer+discardcorrupt", "-flags", "low_delay",
        "-probesize", "524288", "-analyzeduration", "500000",
        "-i", rtsp_url,
        "-an", "-vf", vf,
        "-fps_mode", "passthrough",
        "-c:v", "mjpeg", "-q:v", str(quality),
        "-flush_packets", "1",
        "-f", "mjpeg", "pipe:1",
    ]
    return cmd


class Feed:
    """Newest frame of one camera at one size, plus the producer task that keeps it fresh."""

    def __init__(
        self,
        key: str,
        produce: Callable[["Feed"], Awaitable[None]],
        on_stop: Optional[Callable[["Feed"], None]] = None,
    ) -> None:
        self.key = key
        self._produce = produce
        self._on_stop = on_stop
        self.frame: Optional[bytes] = None
        self.seq = 0
        self.viewers = 0
        self.last_viewer_left = 0.0
        self._cond = asyncio.Condition()
        self._task: Optional[asyncio.Task] = None
        self._stopped = False

    async def publish(self, jpeg: bytes) -> bool:
        async with self._cond:
            if jpeg == self.frame:
                return False
            self.frame = jpeg
            self.seq += 1
            self._cond.notify_all()
            return True

    def wanted(self) -> bool:
        return self.viewers > 0 or time.monotonic() - self.last_viewer_left < LIVE_IDLE_S

    def _ensure_running(self) -> None:
        if self._task is None or self._task.done():
            self._task = asyncio.create_task(self._run())

    async def stop(self) -> None:
        async with self._cond:
            self._stopped = True
            self._cond.notify_all()
        task = self._task
        if task is not None and not task.done():
            task.cancel()
            with contextlib.suppress(asyncio.CancelledError, Exception):
                await task

    async def _run(self) -> None:
        consecutive_errors = 0
        try:
            while self.wanted():
                seq_before = self.seq
                try:
                    await self._produce(self)
                    consecutive_errors = 0
                    continue
                except asyncio.CancelledError:
                    raise
                except Exception as exc:  # camera offline, ffmpeg died, ...: retry while someone watches
                    if self.seq != seq_before:
                        consecutive_errors = 0
                    consecutive_errors += 1
                    LOGGER.warning("live feed %s: %s", self.key, str(exc) or type(exc).__name__)
                if self.wanted():
                    await asyncio.sleep(0.5 if consecutive_errors == 1 else 2.0)
        finally:
            self.frame = None
            if self._on_stop is not None and self.viewers == 0:
                self._on_stop(self)
            LOGGER.info("live feed %s stopped", self.key)

    async def frames(self) -> AsyncIterator[bytes]:
        if self._stopped:
            return
        self.viewers += 1
        self._ensure_running()
        last = -1
        try:
            while True:
                async with self._cond:
                    await self._cond.wait_for(lambda: self._stopped or (self.seq != last and self.frame is not None))
                    if self._stopped:
                        return
                    last, jpeg = self.seq, self.frame
                yield jpeg
        finally:
            self.viewers -= 1
            if self.viewers == 0:
                self.last_viewer_left = time.monotonic()


async def _drain_stderr(stream: Optional[asyncio.StreamReader], tail: bytearray) -> None:
    """Continuously drain ffmpeg's stderr pipe so a burst of logs can never fill the OS pipe and stall ffmpeg."""
    if stream is None:
        return
    try:
        while True:
            chunk = await stream.read(4096)
            if not chunk:
                break
            tail += chunk
            if len(tail) > STDERR_TAIL_BYTES * 2:
                del tail[: len(tail) - STDERR_TAIL_BYTES]
    except asyncio.CancelledError:
        raise
    except Exception:
        pass


class LiveFeeds:
    def __init__(self, settings: Settings, scrypted: ScryptedProxy) -> None:
        self.settings = settings
        self.scrypted = scrypted
        self._feeds: Dict[Tuple[str, int, int], Feed] = {}
        self._vaapi_failed_at: Optional[float] = None
        self._vaapi_missing_warned = False

    def cameras(self) -> List[Dict[str, object]]:
        names = sorted(set(self.settings.scrypted_cameras) | set(self.settings.scrypted_streams))
        return [
            {"name": n, "title": n.replace("_", " ").capitalize(), "live": n in self.settings.scrypted_streams}
            for n in names
        ]

    def known(self, name: str) -> bool:
        return name in self.settings.scrypted_cameras or name in self.settings.scrypted_streams

    @staticmethod
    def allowed_size(width: int, height: int) -> bool:
        return (width, height) in ALLOWED_LIVE_SIZES

    def _evict(self, key: Tuple[str, int, int], feed: Feed) -> None:
        if self._feeds.get(key) is feed:
            self._feeds.pop(key, None)

    def feed(self, name: str, width: int, height: int) -> Feed:
        key = (name, width, height)
        if key not in self._feeds:
            rtsp = self.settings.scrypted_streams.get(name)
            produce: Callable[[Feed], Awaitable[None]] = (
                partial(self._produce_rtsp, rtsp_url=rtsp, width=width, height=height)
                if rtsp
                else partial(self._produce_snapshots, name=name, width=width, height=height)
            )
            self._feeds[key] = Feed(
                f"{name}@{width}x{height}",
                produce,
                on_stop=partial(self._evict, key),
            )
        return self._feeds[key]

    async def shutdown(self) -> None:
        feeds = list(self._feeds.values())
        self._feeds.clear()
        if feeds:
            await asyncio.gather(*(f.stop() for f in feeds), return_exceptions=True)

    @property
    def _vaapi_failed(self) -> bool:
        return self._vaapi_failed_at is not None and time.monotonic() - self._vaapi_failed_at < VAAPI_RETRY_S

    def _select_hwaccel(self) -> str:
        mode = self.settings.ffmpeg_hwaccel
        if mode == "none":
            return "none"
        if mode == "vaapi":
            if vaapi_available():
                return "vaapi"
            if not self._vaapi_missing_warned:
                LOGGER.warning("FFMPEG_HWACCEL=vaapi requested, but %s is unavailable; using CPU decode", VAAPI_DEVICE)
                self._vaapi_missing_warned = True
            return "none"
        if self._vaapi_failed:
            return "none"
        if self._vaapi_failed_at is not None:
            LOGGER.info("retrying VAAPI after %.0f s on CPU decode", VAAPI_RETRY_S)
            self._vaapi_failed_at = None
        return "vaapi" if vaapi_available() else "none"

    async def _produce_rtsp(self, feed: Feed, rtsp_url: str, width: int, height: int) -> None:
        hwaccel = self._select_hwaccel()
        proc = await asyncio.create_subprocess_exec(
            *ffmpeg_args(
                rtsp_url,
                width,
                height,
                quality=self.settings.camera_live_quality,
                hwaccel=hwaccel,
            ),
            stdout=asyncio.subprocess.PIPE,
            stderr=asyncio.subprocess.PIPE,
        )
        LOGGER.info("live feed %s: ffmpeg started (hwaccel=%s, q=%d, max_fps=%d)",
                    feed.key, hwaccel, self.settings.camera_live_quality, self.settings.camera_live_fps)
        stderr_tail = bytearray()
        stderr_task = asyncio.create_task(_drain_stderr(proc.stderr, stderr_tail))
        buf = bytearray()
        fps_cap = float(max(1, self.settings.camera_live_fps))
        tokens = 1.0
        last_tok = time.monotonic()
        last_unique = last_tok
        published_any = False
        try:
            assert proc.stdout is not None
            while feed.wanted():
                try:
                    chunk = await asyncio.wait_for(proc.stdout.read(65536), timeout=STDOUT_TIMEOUT_S)
                except asyncio.TimeoutError as exc:
                    raise RuntimeError(f"ffmpeg stdout stalled ({STDOUT_TIMEOUT_S:.0f}s)") from exc
                if not chunk:
                    with contextlib.suppress(Exception):
                        await asyncio.wait_for(proc.wait(), timeout=2.0)
                    with contextlib.suppress(Exception):
                        await asyncio.wait_for(stderr_task, timeout=1.0)
                    err = stderr_tail.decode(errors="replace").strip()
                    if hwaccel == "vaapi" and not published_any and _is_vaapi_error(err):
                        if self.settings.ffmpeg_hwaccel == "auto":
                            LOGGER.warning("live feed %s: VAAPI failed on startup, using CPU for %.0f s: %s",
                                           feed.key, VAAPI_RETRY_S, err[-300:] or proc.returncode)
                            self._vaapi_failed_at = time.monotonic()
                        else:
                            LOGGER.warning("live feed %s: forced VAAPI failed on startup: %s",
                                           feed.key, err[-300:] or proc.returncode)
                    raise RuntimeError(f"ffmpeg exited: {err[-300:] or proc.returncode}")
                buf += chunk
                if len(buf) > 4 * 1024 * 1024:  # garbage without frame markers
                    buf.clear()
                frames = split_jpegs(buf)
                now = time.monotonic()
                if frames:
                    tokens = min(1.5, tokens + (now - last_tok) * fps_cap)
                    last_tok = now
                    if tokens >= 1.0:
                        tokens -= 1.0
                        published_any = True
                        if await feed.publish(frames[-1]):
                            last_unique = now
                if now - last_unique > FRAME_STALL_TIMEOUT_S:
                    raise RuntimeError(f"ffmpeg produced no new frames ({FRAME_STALL_TIMEOUT_S:.0f}s)")
        finally:
            try:
                if proc.returncode is None:
                    with contextlib.suppress(ProcessLookupError):
                        proc.kill()
                    with contextlib.suppress(Exception):
                        await proc.wait()
            finally:
                stderr_task.cancel()
                with contextlib.suppress(asyncio.CancelledError, Exception):
                    await stderr_task

    async def _produce_snapshots(self, feed: Feed, name: str, width: int, height: int) -> None:
        while feed.wanted():
            started = time.monotonic()
            jpeg = await self.scrypted.get_snapshot_jpeg(name, max_age_s=0.0, width=width, height=height)
            if jpeg is None:
                raise RuntimeError("unknown camera")
            await feed.publish(jpeg)
            await asyncio.sleep(max(0.0, 1.0 - (time.monotonic() - started)))

    async def stream(self, name: str, width: int, height: int) -> AsyncIterator[bytes]:
        # aclosing: a viewer that goes away is counted out at once, not whenever the generator is collected.
        async with contextlib.aclosing(self.feed(name, width, height).frames()) as frames:
            async for jpeg in frames:
                yield multipart_part(jpeg)

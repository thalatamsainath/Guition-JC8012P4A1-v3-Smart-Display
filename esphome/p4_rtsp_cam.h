// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

// Core 0 MIPI-CSI + ISP + Hardware H.264 RTSP server for Guition JC8012P4A1 (ESP32-P4).
//
// Video-only, on-demand pipeline:
//   - When disabled: no listening sockets, frame buffers or capture pipeline.
//   - When enabled: listens on TCP port 554 (rtsp://<ip>:554/stream), supporting both
//     RTP-over-TCP interleaved (Scrypted default) and RTP-over-UDP unicast (VLC/ffplay).
//   - Opens /dev/video0 (MIPI-CSI + ISP YUV420) and /dev/video11 (HW H.264) lazily when
//     the first RTSP client connects, downscales O_UYY_E_VYY to 640x360 in PSRAM (keeping
//     the HW H.264 internal SRAM reference strip at ~46 KB), and tears the pipeline down
//     3 s after the last client disconnects.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace p4_rtsp_cam {

struct Stats {
  bool enabled{false};
  bool active{false};  // true whenever MIPI-CSI/ISP camera hardware is powered on (from DESCRIBE until teardown)
  bool streaming{false};
  int clients{0};
  uint32_t fps{0};
  uint32_t kbps{0};
  char sensor[32]{};
  char error[64]{};
};

}  // namespace p4_rtsp_cam

#ifdef USE_ESP32_VARIANT_ESP32P4

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <iterator>
#include <fcntl.h>
#include <new>
#include <string_view>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <unistd.h>

#include "driver/i2c_master.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_video_device.h"
#include "esp_video_init.h"
#include "esphome/core/log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "panel_task.h"
#include "linux/videodev2.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

namespace p4_rtsp_cam {

namespace detail {

static constexpr const char *TAG = "p4_rtsp_cam";
static constexpr uint16_t RTSP_PORT = 554;
static constexpr int MAX_CLIENTS = 2;
static constexpr uint32_t ENC_W = 640;
static constexpr uint32_t ENC_H = 360;
static constexpr uint32_t TARGET_FPS = 15;
static constexpr uint32_t TARGET_BITRATE = 750000;  // 750 kbps crisp 640x360 H.264
static constexpr uint32_t GOP_FRAMES = 15;          // 1 s keyframe interval for fast Scrypted/HomeKit lock
static constexpr size_t RTP_MAX_PAYLOAD = 1400;
static constexpr int CAP_BUFS = 2;

struct Client {
  int fd{-1};
  int udp_fd{-1};
  struct sockaddr_in peer{};
  uint16_t udp_rtp_port{0};
  bool tcp_interleaved{true};
  uint8_t tcp_rtp_ch{0};
  bool setup_done{false};
  bool playing{false};
  bool waiting_idr{true};
  uint32_t session_id{0};
  uint16_t rtp_seq{0};
  uint32_t rtp_ssrc{0};
  uint32_t last_rx_ms{0};
  size_t rx_len{0};
};

// Used only by the RTSP worker while the camera server is enabled.
struct Workspace {
  char rx[MAX_CLIENTS][1024];
  char request[1024];
  char response[1024];
  char sdp[512];
  uint8_t rtp[4 + 12 + RTP_MAX_PAYLOAD];
};

struct State {
  int i2c_port{0};
  std::atomic<bool> enabled{false};
  bool initialized{false};
  TaskHandle_t task{nullptr};
  portMUX_TYPE stats_mux = portMUX_INITIALIZER_UNLOCKED;
  Stats stats{};

  bool video_inited{false};
  int listen_fd{-1};

  // On-demand V4L2 capture + H.264 pipeline
  bool pipe_open{false};
  int cam_fd{-1};
  int h264_fd{-1};
  uint32_t src_w{0};
  uint32_t src_h{0};
  uint8_t *cap_buf[CAP_BUFS]{};
  size_t cap_len[CAP_BUFS]{};
  uint8_t *h264_buf{nullptr};
  size_t h264_len{0};
  uint8_t *scaled_yuv{nullptr};
  size_t scaled_yuv_size{0};

  // Cached H.264 parameter sets (raw NAL bytes without start code)
  uint8_t sps[96]{};
  size_t sps_len{0};
  uint8_t pps[64]{};
  size_t pps_len{0};

  Client clients[MAX_CLIENTS]{};
  uint32_t next_session{0x1A2B3C4D};
  uint32_t last_client_ms{0};
  uint32_t last_open_fail_ms{0};
  uint32_t rtp_ts{0};
  int64_t last_frame_us{0};
  int64_t last_enc_us{0};

  // Rate counters (updated every 1 s)
  uint32_t stat_window_ms{0};
  uint32_t stat_frames{0};
  uint32_t stat_bytes{0};

  Workspace *workspace{nullptr};

  // Optional HTTP Basic credential ("user:pass" base64-encoded). Empty disables auth.
  std::string auth_b64{};
};

inline State &st() {
  static State s{};
  return s;
}

inline uint32_t now_ms() { return static_cast<uint32_t>(esp_timer_get_time() / 1000LL); }

inline void set_error(const char *msg) {
  auto &s = st();
  portENTER_CRITICAL(&s.stats_mux);
  std::snprintf(s.stats.error, sizeof(s.stats.error), "%s", msg ? msg : "");
  portEXIT_CRITICAL(&s.stats_mux);
}

inline void set_active(bool a) {
  auto &s = st();
  portENTER_CRITICAL(&s.stats_mux);
  s.stats.active = a;
  portEXIT_CRITICAL(&s.stats_mux);
}

inline void update_stats(bool streaming, int clients, uint32_t fps, uint32_t kbps, const char *sensor = nullptr) {
  auto &s = st();
  portENTER_CRITICAL(&s.stats_mux);
  s.stats.enabled = s.enabled.load(std::memory_order_relaxed);
  s.stats.active = s.pipe_open;
  s.stats.streaming = streaming;
  s.stats.clients = clients;
  s.stats.fps = fps;
  s.stats.kbps = kbps;
  if (sensor != nullptr && sensor[0] != '\0') {
    std::snprintf(s.stats.sensor, sizeof(s.stats.sensor), "%s", sensor);
  }
  portEXIT_CRITICAL(&s.stats_mux);
}

inline std::string base64_encode(const uint8_t *data, size_t len) {
  static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((len + 2) / 3) * 4);
  for (size_t i = 0; i < len; i += 3) {
    const uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                       ((i + 1 < len ? static_cast<uint32_t>(data[i + 1]) : 0U) << 8) |
                       (i + 2 < len ? static_cast<uint32_t>(data[i + 2]) : 0U);
    out.push_back(tbl[(v >> 18) & 0x3F]);
    out.push_back(tbl[(v >> 12) & 0x3F]);
    out.push_back(i + 1 < len ? tbl[(v >> 6) & 0x3F] : '=');
    out.push_back(i + 2 < len ? tbl[v & 0x3F] : '=');
  }
  return out;
}

inline bool set_ext_ctrl(int fd, uint32_t id, int32_t val) {
  struct v4l2_ext_control c{};
  c.id = id;
  c.value = val;
  struct v4l2_ext_controls cs{};
  cs.ctrl_class = V4L2_CID_CODEC_CLASS;
  cs.count = 1;
  cs.controls = &c;
  return ioctl(fd, VIDIOC_S_EXT_CTRLS, &cs) == 0;
}

inline bool ensure_video_inited() {
  auto &s = st();
  if (s.video_inited) return true;

  i2c_master_bus_handle_t bus_h = nullptr;
  esp_err_t err = i2c_master_get_bus_handle(static_cast<i2c_port_num_t>(s.i2c_port), &bus_h);
  if (err != ESP_OK || bus_h == nullptr) {
    ESP_LOGE(TAG, "i2c_master_get_bus_handle(%d) failed: %s", s.i2c_port, esp_err_to_name(err));
    set_error("I2C bus handle failed");
    return false;
  }

  esp_video_init_csi_config_t csi_cfg{};
  csi_cfg.sccb_config.init_sccb = false;
  csi_cfg.sccb_config.i2c_handle = bus_h;
  csi_cfg.sccb_config.freq = 400000;
  csi_cfg.reset_pin = GPIO_NUM_NC;
  csi_cfg.pwdn_pin = GPIO_NUM_NC;
  csi_cfg.dont_init_ldo = true;  // LDO3 2.5V is already owned by esp_ldo / MIPI-DSI

  esp_video_init_config_t vcfg{};
  vcfg.csi = &csi_cfg;

  const uint32_t flags = ESP_VIDEO_INIT_FLAGS_MIPI_CSI | ESP_VIDEO_INIT_FLAGS_ISP | ESP_VIDEO_INIT_FLAGS_H264;
  err = esp_video_init_with_flags(&vcfg, flags);
  // Prebuilt libesp_ipa.a calls esp_log_level_set(..., ESP_LOG_DEBUG) inside esp_ipa_pipeline_create(),
  // which raises esp_log_default_level to DEBUG when CONFIG_LOG_TAG_LEVEL_IMPL_NONE=y. Reset it to ERROR
  // immediately so isp_task cannot flood UART0 (~180 lines/s) and starve the task watchdog.
  esp_log_level_set("*", ESP_LOG_ERROR);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_video_init_with_flags failed: %s", esp_err_to_name(err));
    set_error("Camera sensor not detected");
    return false;
  }

  s.video_inited = true;
  set_error("");
  ESP_LOGI(TAG, "esp_video initialized (MIPI-CSI + ISP + HW H.264)");
  return true;
}

inline void close_pipeline() {
  auto &s = st();
  if (s.h264_fd >= 0) {
    int cap_type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    int out_type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    ioctl(s.h264_fd, VIDIOC_STREAMOFF, &out_type);
    ioctl(s.h264_fd, VIDIOC_STREAMOFF, &cap_type);
    if (s.h264_buf != nullptr && s.h264_buf != MAP_FAILED) {
      munmap(s.h264_buf, s.h264_len);
    }
    s.h264_buf = nullptr;
    s.h264_len = 0;
    close(s.h264_fd);
    s.h264_fd = -1;
  }
  if (s.cam_fd >= 0) {
    int cap_type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    ioctl(s.cam_fd, VIDIOC_STREAMOFF, &cap_type);
    for (int i = 0; i < CAP_BUFS; i++) {
      if (s.cap_buf[i] != nullptr && s.cap_buf[i] != MAP_FAILED) {
        munmap(s.cap_buf[i], s.cap_len[i]);
      }
      s.cap_buf[i] = nullptr;
      s.cap_len[i] = 0;
    }
    close(s.cam_fd);
    s.cam_fd = -1;
  }
  if (s.scaled_yuv != nullptr) {
    heap_caps_free(s.scaled_yuv);
    s.scaled_yuv = nullptr;
    s.scaled_yuv_size = 0;
  }
  s.pipe_open = false;
  set_active(false);
  ESP_LOGI(TAG, "Camera + H.264 pipeline closed (internal SRAM free: %u KB)",
           static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024U));
}

// Downscale ESP32-P4 ISP O_UYY_E_VYY (V4L2_PIX_FMT_YUV420) to ENC_W x ENC_H (640x360).
// Even rows store [U, Y0, Y1] per pixel pair (stride = w * 3 / 2); odd rows store [V, Y0, Y1].
inline void downscale_ouyy_evyy(const uint8_t *src, uint32_t sw, uint32_t sh, uint8_t *dst) {
  const uint32_t src_stride = (sw * 3U) / 2U;
  const uint32_t dst_stride = (ENC_W * 3U) / 2U;
  const uint32_t dst_pairs = ENC_W / 2U;

  if (sw == 1920U && sh == 1080U) {
    // Exact 3:1 integer downscale — preserves 100% of OV02C10 wide FOV.
    for (uint32_t dy = 0; dy < ENC_H / 2U; dy++) {
      const uint8_t *se = src + (dy * 6U) * src_stride;
      const uint8_t *so = src + (dy * 6U + 3U) * src_stride;
      uint8_t *de = dst + (dy * 2U) * dst_stride;
      uint8_t *do_ = dst + (dy * 2U + 1U) * dst_stride;
      for (uint32_t dx = 0; dx < dst_pairs; dx++) {
        const uint8_t *pe = se + dx * 9U;
        const uint8_t *po = so + dx * 9U;
        de[0] = pe[3];
        de[1] = pe[1];
        de[2] = pe[5];
        do_[0] = po[3];
        do_[1] = po[1];
        do_[2] = po[5];
        de += 3;
        do_ += 3;
      }
    }
  } else if (sw >= ENC_W * 2U && sh >= ENC_H * 2U && sw <= ENC_W * 2U + 16U) {
    // Exact 2:1 center-cropped downscale (e.g. 1288x728 or 1280x720 -> 640x360).
    const uint32_t x_pair_off = ((sw - ENC_W * 2U) / 4U) * 3U;
    const uint32_t y_off = ((sh - ENC_H * 2U) / 2U) & ~1U;
    for (uint32_t dy = 0; dy < ENC_H / 2U; dy++) {
      const uint8_t *se = src + (y_off + dy * 4U) * src_stride + x_pair_off;
      const uint8_t *so = src + (y_off + dy * 4U + 1U) * src_stride + x_pair_off;
      uint8_t *de = dst + (dy * 2U) * dst_stride;
      uint8_t *do_ = dst + (dy * 2U + 1U) * dst_stride;
      for (uint32_t dx = 0; dx < dst_pairs; dx++) {
        const uint8_t *pe = se + dx * 6U;
        const uint8_t *po = so + dx * 6U;
        de[0] = pe[0];
        de[1] = pe[1];
        de[2] = pe[4];
        do_[0] = po[0];
        do_[1] = po[1];
        do_[2] = po[4];
        de += 3;
        do_ += 3;
      }
    }
  } else {
    // Generic nearest-pair scaler for any other sensor resolution.
    const uint32_t src_pairs = sw / 2U;
    for (uint32_t dy = 0; dy < ENC_H / 2U; dy++) {
      uint32_t sy = (dy * 2U * sh) / ENC_H;
      sy &= ~1U;
      if (sy + 1U >= sh) sy = sh - 2U;
      const uint8_t *se = src + sy * src_stride;
      const uint8_t *so = src + (sy + 1U) * src_stride;
      uint8_t *de = dst + (dy * 2U) * dst_stride;
      uint8_t *do_ = dst + (dy * 2U + 1U) * dst_stride;
      for (uint32_t dx = 0; dx < dst_pairs; dx++) {
        const uint32_t sp = ((dx * src_pairs) / dst_pairs) * 3U;
        de[0] = se[sp];
        de[1] = se[sp + 1U];
        de[2] = se[sp + 2U];
        do_[0] = so[sp];
        do_[1] = so[sp + 1U];
        do_[2] = so[sp + 2U];
        de += 3;
        do_ += 3;
      }
    }
  }
}

inline size_t find_nal_start(const uint8_t *buf, size_t len, size_t pos, size_t &prefix) {
  for (; pos + 2 < len; ++pos) {
    if (buf[pos] != 0 || buf[pos + 1] != 0) continue;
    if (buf[pos + 2] == 1) {
      prefix = 3;
      return pos;
    }
    if (buf[pos + 2] == 0 && pos + 3 < len && buf[pos + 3] == 1) {
      prefix = 4;
      return pos;
    }
  }
  return len;
}

template<typename Visitor>
inline void for_each_nal(const uint8_t *buf, size_t len, Visitor visit) {
  size_t prefix = 0;
  for (size_t marker = find_nal_start(buf, len, 0, prefix); marker < len;) {
    const size_t start = marker + prefix;
    marker = find_nal_start(buf, len, start, prefix);
    if (marker > start) visit(buf + start, marker - start, buf[start] & 0x1FU);
  }
}

inline void cache_parameter_set(State &s, const uint8_t *buf, size_t len, uint8_t type) {
  if (type == 7 && len <= sizeof(s.sps)) {
    std::memcpy(s.sps, buf, len);
    s.sps_len = len;
  } else if (type == 8 && len <= sizeof(s.pps)) {
    std::memcpy(s.pps, buf, len);
    s.pps_len = len;
  }
}

inline void requeue_h264_cap() {
  auto &s = st();
  if (s.h264_fd < 0) return;
  struct v4l2_buffer hcap{};
  hcap.index = 0;
  hcap.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  hcap.memory = V4L2_MEMORY_MMAP;
  ioctl(s.h264_fd, VIDIOC_QBUF, &hcap);
}

// Grab one frame from /dev/video0, downscale to 640x360, encode via /dev/video11 HW H.264.
// Returns pointer + length in h264_buf (valid until next encode call), or false on error.
inline bool capture_and_encode(const uint8_t **out_ptr, size_t *out_len) {
  auto &s = st();
  *out_ptr = nullptr;
  *out_len = 0;

  struct v4l2_buffer cbuf{};
  cbuf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  cbuf.memory = V4L2_MEMORY_MMAP;
  if (ioctl(s.cam_fd, VIDIOC_DQBUF, &cbuf) != 0) {
    return false;
  }
  if (cbuf.index >= CAP_BUFS || s.cap_buf[cbuf.index] == nullptr) {
    ioctl(s.cam_fd, VIDIOC_QBUF, &cbuf);
    return false;
  }

  const uint8_t *raw = s.cap_buf[cbuf.index];
  // Pace to TARGET_FPS while keeping CSI/ISP draining smoothly at sensor native rate.
  const int64_t now_us = esp_timer_get_time();
  const int64_t min_interval_us = 1000000LL / static_cast<int64_t>(TARGET_FPS);
  if (s.last_enc_us != 0 && (now_us - s.last_enc_us) < (min_interval_us - 4000LL)) {
    ioctl(s.cam_fd, VIDIOC_QBUF, &cbuf);
    return false;
  }
  s.last_enc_us = now_us;

  downscale_ouyy_evyy(raw, s.src_w, s.src_h, s.scaled_yuv);
  // Immediately return capture buffer to MIPI-CSI DMA ring before running H.264 encode.
  ioctl(s.cam_fd, VIDIOC_QBUF, &cbuf);

  esp_cache_msync(s.scaled_yuv, (s.scaled_yuv_size + 63U) & ~63U,
                  ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);

  struct v4l2_buffer hout{};
  hout.index = 0;
  hout.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
  hout.memory = V4L2_MEMORY_USERPTR;
  hout.m.userptr = reinterpret_cast<unsigned long>(s.scaled_yuv);
  hout.length = s.scaled_yuv_size;
  if (ioctl(s.h264_fd, VIDIOC_QBUF, &hout) != 0) {
    return false;
  }

  struct v4l2_buffer hcap{};
  hcap.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  hcap.memory = V4L2_MEMORY_MMAP;
  if (ioctl(s.h264_fd, VIDIOC_DQBUF, &hcap) != 0) {
    ioctl(s.h264_fd, VIDIOC_DQBUF, &hout);
    return false;
  }
  ioctl(s.h264_fd, VIDIOC_DQBUF, &hout);

  const size_t nbytes = (hcap.flags & V4L2_BUF_FLAG_DONE) ? hcap.bytesused : 0;
  if (nbytes == 0) {
    requeue_h264_cap();
    return false;
  }
  *out_ptr = s.h264_buf;
  *out_len = nbytes;
  return true;
}

inline bool open_pipeline() {
  auto &s = st();
  if (s.pipe_open) return true;
  // Back off 5 s after a failed open so aggressive RTSP clients (e.g. Scrypted) cannot hammer I2C/CSI.
  const uint32_t t_now = now_ms();
  if (s.last_open_fail_ms != 0 && (t_now - s.last_open_fail_ms) < 5000U) {
    return false;
  }
  auto fail = [&](const char *msg) -> bool {
    s.last_open_fail_ms = now_ms();
    set_error(msg);
    close_pipeline();
    return false;
  };
  if (!ensure_video_inited()) {
    s.last_open_fail_ms = now_ms();
    return false;
  }

  s.cam_fd = open(ESP_VIDEO_MIPI_CSI_DEVICE_NAME, O_RDONLY);
  if (s.cam_fd < 0) {
    ESP_LOGE(TAG, "open(%s) failed: errno=%d", ESP_VIDEO_MIPI_CSI_DEVICE_NAME, errno);
    return fail("CSI device open failed");
  }

  struct v4l2_capability cap{};
  char sensor_name[32] = "MIPI-CSI";
  if (ioctl(s.cam_fd, VIDIOC_QUERYCAP, &cap) == 0 && cap.card[0] != '\0') {
    std::snprintf(sensor_name, sizeof(sensor_name), "%.31s", reinterpret_cast<const char *>(cap.card));
  }

  struct v4l2_format fmt{};
  fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  if (ioctl(s.cam_fd, VIDIOC_G_FMT, &fmt) != 0) {
    ESP_LOGE(TAG, "CSI VIDIOC_G_FMT failed");
    return fail("CSI format query failed");
  }
  s.src_w = fmt.fmt.pix.width;
  s.src_h = fmt.fmt.pix.height;
  fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_YUV420;
  if (ioctl(s.cam_fd, VIDIOC_S_FMT, &fmt) != 0) {
    ESP_LOGE(TAG, "CSI VIDIOC_S_FMT YUV420 %ux%u failed", (unsigned) s.src_w, (unsigned) s.src_h);
    return fail("CSI YUV420 format failed");
  }
  s.src_w = fmt.fmt.pix.width;
  s.src_h = fmt.fmt.pix.height;

  struct v4l2_requestbuffers req{};
  req.count = CAP_BUFS;
  req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  req.memory = V4L2_MEMORY_MMAP;
  if (ioctl(s.cam_fd, VIDIOC_REQBUFS, &req) != 0 || req.count < 1) {
    ESP_LOGE(TAG, "CSI VIDIOC_REQBUFS failed");
    return fail("CSI buffer alloc failed");
  }
  for (uint32_t i = 0; i < std::min<uint32_t>(req.count, CAP_BUFS); i++) {
    struct v4l2_buffer b{};
    b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    b.memory = V4L2_MEMORY_MMAP;
    b.index = i;
    if (ioctl(s.cam_fd, VIDIOC_QUERYBUF, &b) != 0) {
      return fail("CSI querybuf failed");
    }
    s.cap_buf[i] = static_cast<uint8_t *>(mmap(nullptr, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, s.cam_fd, b.m.offset));
    s.cap_len[i] = b.length;
    if (s.cap_buf[i] == MAP_FAILED || s.cap_buf[i] == nullptr) {
      return fail("CSI mmap failed");
    }
    if (ioctl(s.cam_fd, VIDIOC_QBUF, &b) != 0) {
      return fail("CSI qbuf failed");
    }
  }
  int cap_type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  if (ioctl(s.cam_fd, VIDIOC_STREAMON, &cap_type) != 0) {
    ESP_LOGE(TAG, "CSI VIDIOC_STREAMON failed");
    return fail("CSI streamon failed");
  }
  set_active(true);
  esp_log_level_set("*", ESP_LOG_ERROR);

  // Allocate scaled YUV420 buffer in PSRAM (64-byte cache-line aligned).
  s.scaled_yuv_size = ENC_W * ENC_H * 3U / 2U;
  s.scaled_yuv = static_cast<uint8_t *>(
      heap_caps_aligned_alloc(64, (s.scaled_yuv_size + 63U) & ~63U, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (s.scaled_yuv == nullptr) {
    return fail("PSRAM alloc failed");
  }

  // Open hardware H.264 M2M encoder (/dev/video11).
  s.h264_fd = open(ESP_VIDEO_H264_DEVICE_NAME, O_RDWR);
  if (s.h264_fd < 0) {
    ESP_LOGE(TAG, "open(%s) failed: errno=%d", ESP_VIDEO_H264_DEVICE_NAME, errno);
    return fail("H.264 device open failed");
  }

  set_ext_ctrl(s.h264_fd, V4L2_CID_MPEG_VIDEO_H264_I_PERIOD, static_cast<int32_t>(GOP_FRAMES));
  set_ext_ctrl(s.h264_fd, V4L2_CID_MPEG_VIDEO_BITRATE, static_cast<int32_t>(TARGET_BITRATE));
  set_ext_ctrl(s.h264_fd, V4L2_CID_MPEG_VIDEO_H264_MIN_QP, 22);
  set_ext_ctrl(s.h264_fd, V4L2_CID_MPEG_VIDEO_H264_MAX_QP, 38);

  struct v4l2_format hfmt{};
  hfmt.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
  hfmt.fmt.pix.width = ENC_W;
  hfmt.fmt.pix.height = ENC_H;
  hfmt.fmt.pix.pixelformat = V4L2_PIX_FMT_YUV420;
  if (ioctl(s.h264_fd, VIDIOC_S_FMT, &hfmt) != 0) {
    ESP_LOGE(TAG, "H.264 S_FMT OUTPUT failed");
    return fail("H.264 input fmt failed");
  }

  struct v4l2_requestbuffers hreq{};
  hreq.count = 1;
  hreq.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
  hreq.memory = V4L2_MEMORY_USERPTR;
  if (ioctl(s.h264_fd, VIDIOC_REQBUFS, &hreq) != 0) {
    return fail("H.264 output reqbufs failed");
  }

  hfmt = {};
  hfmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  hfmt.fmt.pix.width = ENC_W;
  hfmt.fmt.pix.height = ENC_H;
  hfmt.fmt.pix.pixelformat = V4L2_PIX_FMT_H264;
  if (ioctl(s.h264_fd, VIDIOC_S_FMT, &hfmt) != 0) {
    ESP_LOGE(TAG, "H.264 S_FMT CAPTURE failed");
    return fail("H.264 output fmt failed");
  }

  hreq = {};
  hreq.count = 1;
  hreq.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  hreq.memory = V4L2_MEMORY_MMAP;
  if (ioctl(s.h264_fd, VIDIOC_REQBUFS, &hreq) != 0) {
    return fail("H.264 cap reqbufs failed");
  }

  struct v4l2_buffer hb{};
  hb.index = 0;
  hb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  hb.memory = V4L2_MEMORY_MMAP;
  if (ioctl(s.h264_fd, VIDIOC_QUERYBUF, &hb) != 0) {
    return fail("H.264 querybuf failed");
  }
  s.h264_buf = static_cast<uint8_t *>(mmap(nullptr, hb.length, PROT_READ | PROT_WRITE, MAP_SHARED, s.h264_fd, hb.m.offset));
  s.h264_len = hb.length;
  if (s.h264_buf == MAP_FAILED || s.h264_buf == nullptr) {
    return fail("H.264 mmap failed");
  }
  if (ioctl(s.h264_fd, VIDIOC_QBUF, &hb) != 0) {
    return fail("H.264 qbuf failed");
  }

  int hcap_type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  int hout_type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
  if (ioctl(s.h264_fd, VIDIOC_STREAMON, &hcap_type) != 0 || ioctl(s.h264_fd, VIDIOC_STREAMON, &hout_type) != 0) {
    ESP_LOGE(TAG, "H.264 STREAMON failed (free internal SRAM: %u KB, largest block: %u KB)",
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024U),
             static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024U));
    return fail("H.264 start failed (low SRAM)");
  }

  s.last_open_fail_ms = 0;
  s.pipe_open = true;
  s.last_enc_us = 0;
  s.last_frame_us = esp_timer_get_time();
  set_error("");
  update_stats(false, 0, 0, 0, sensor_name);

  // Warm up 2 ISP frames and encode 1 IDR frame so SPS/PPS are ready for DESCRIBE SDP.
  for (int i = 0; i < 2; i++) {
    struct v4l2_buffer wb{};
    wb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    wb.memory = V4L2_MEMORY_MMAP;
    if (ioctl(s.cam_fd, VIDIOC_DQBUF, &wb) == 0) ioctl(s.cam_fd, VIDIOC_QBUF, &wb);
  }
  const uint8_t *p = nullptr;
  size_t n = 0;
  s.sps_len = s.pps_len = 0;
  if (capture_and_encode(&p, &n)) {
    for_each_nal(p, n, [&](const uint8_t *nal, size_t len, uint8_t type) { cache_parameter_set(s, nal, len, type); });
    requeue_h264_cap();
  }

  ESP_LOGI(TAG, "Pipeline open: %s %ux%u -> H.264 %ux%u @ %u fps (SPS=%u PPS=%u, free SRAM=%u KB, stack HWM=%u B)",
           sensor_name, (unsigned) s.src_w, (unsigned) s.src_h, (unsigned) ENC_W, (unsigned) ENC_H,
           (unsigned) TARGET_FPS, (unsigned) s.sps_len, (unsigned) s.pps_len,
           static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024U),
           static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr) * sizeof(StackType_t)));
  return true;
}

inline void close_client(Client &c) {
  if (c.fd >= 0) {
    close(c.fd);
    c.fd = -1;
  }
  if (c.udp_fd >= 0) {
    close(c.udp_fd);
    c.udp_fd = -1;
  }
  c.setup_done = false;
  c.playing = false;
  c.waiting_idr = true;
  c.rx_len = 0;
}

inline bool send_all(int fd, const uint8_t *data, size_t len) {
  size_t off = 0;
  while (off < len) {
    const ssize_t n = send(fd, data + off, len - off, MSG_NOSIGNAL);
    if (n <= 0) return false;
    off += static_cast<size_t>(n);
  }
  return true;
}

inline bool send_rtp_packet(Client &c, size_t plen, uint32_t ts, bool marker) {
  auto *pkt = st().workspace->rtp;
  const size_t rtp_len = 12U + plen;
  uint8_t *rtp = pkt + 4;

  rtp[0] = 0x80;  // V=2, P=0, X=0, CC=0
  rtp[1] = static_cast<uint8_t>((marker ? 0x80U : 0x00U) | 96U);
  const uint16_t seq = c.rtp_seq++;
  rtp[2] = static_cast<uint8_t>(seq >> 8);
  rtp[3] = static_cast<uint8_t>(seq & 0xFF);
  rtp[4] = static_cast<uint8_t>(ts >> 24);
  rtp[5] = static_cast<uint8_t>((ts >> 16) & 0xFF);
  rtp[6] = static_cast<uint8_t>((ts >> 8) & 0xFF);
  rtp[7] = static_cast<uint8_t>(ts & 0xFF);
  rtp[8] = static_cast<uint8_t>(c.rtp_ssrc >> 24);
  rtp[9] = static_cast<uint8_t>((c.rtp_ssrc >> 16) & 0xFF);
  rtp[10] = static_cast<uint8_t>((c.rtp_ssrc >> 8) & 0xFF);
  rtp[11] = static_cast<uint8_t>(c.rtp_ssrc & 0xFF);

  if (c.tcp_interleaved) {
    pkt[0] = '$';
    pkt[1] = c.tcp_rtp_ch;
    pkt[2] = static_cast<uint8_t>(rtp_len >> 8);
    pkt[3] = static_cast<uint8_t>(rtp_len & 0xFF);
    return send_all(c.fd, pkt, 4U + rtp_len);
  }
  if (c.udp_fd < 0) return false;
  struct sockaddr_in dst = c.peer;
  dst.sin_port = htons(c.udp_rtp_port);
  return sendto(c.udp_fd, rtp, rtp_len, 0, reinterpret_cast<struct sockaddr *>(&dst), sizeof(dst)) >= 0;
}

inline bool send_nal_rtp(Client &c, const uint8_t *nal, size_t len, uint32_t ts, bool last_nal_of_au) {
  if (len == 0) return true;
  auto *payload = st().workspace->rtp + 4 + 12;
  if (len <= RTP_MAX_PAYLOAD) {
    std::memcpy(payload, nal, len);
    return send_rtp_packet(c, len, ts, last_nal_of_au);
  }
  // RFC 6184 FU-A fragmentation
  const uint8_t nal_hdr = nal[0];
  const uint8_t fu_ind = static_cast<uint8_t>((nal_hdr & 0xE0U) | 28U);
  const uint8_t nal_type = nal_hdr & 0x1FU;
  const uint8_t *p = nal + 1;
  size_t rem = len - 1;
  const size_t max_frag = RTP_MAX_PAYLOAD - 2U;
  bool first = true;
  while (rem > 0) {
    const size_t chunk = std::min(rem, max_frag);
    const bool last = (chunk == rem);
    payload[0] = fu_ind;
    payload[1] = static_cast<uint8_t>((first ? 0x80U : 0x00U) | (last ? 0x40U : 0x00U) | nal_type);
    std::memcpy(payload + 2, p, chunk);
    if (!send_rtp_packet(c, chunk + 2U, ts, last && last_nal_of_au)) return false;
    p += chunk;
    rem -= chunk;
    first = false;
  }
  return true;
}

inline void broadcast_annexb(const uint8_t *buf, size_t len, uint32_t ts) {
  auto &s = st();
  struct NalSlice {
    const uint8_t *ptr;
    size_t len;
  };
  NalSlice nals[16];
  size_t ncount = 0;
  bool has_idr = false;
  bool has_sps = false;
  bool has_pps = false;

  for_each_nal(buf, len, [&](const uint8_t *nal, size_t size, uint8_t type) {
    cache_parameter_set(s, nal, size, type);
    if (ncount == std::size(nals)) return;
    has_idr |= type == 5;
    has_sps |= type == 7;
    has_pps |= type == 8;
    nals[ncount++] = {nal, size};
  });
  if (ncount == 0) return;

  for (int ci = 0; ci < MAX_CLIENTS; ci++) {
    auto &c = s.clients[ci];
    if (c.fd < 0 || !c.playing) continue;
    if (c.waiting_idr) {
      if (!has_idr) continue;
      c.waiting_idr = false;
    }
    bool ok = true;
    // Always prepend cached SPS + PPS before an IDR if the encoder didn't emit them inline.
    if (has_idr) {
      if (!has_sps && s.sps_len > 0) ok = send_nal_rtp(c, s.sps, s.sps_len, ts, false);
      if (ok && !has_pps && s.pps_len > 0) ok = send_nal_rtp(c, s.pps, s.pps_len, ts, false);
    }
    for (size_t k = 0; k < ncount && ok; k++) {
      ok = send_nal_rtp(c, nals[k].ptr, nals[k].len, ts, k == ncount - 1);
    }
    if (!ok) {
      ESP_LOGW(TAG, "RTSP client %d send failed, closing", ci);
      close_client(c);
    }
  }
}

inline std::string_view find_header(std::string_view request, std::string_view name) {
  size_t eol = request.find('\n');
  while (eol != std::string_view::npos) {
    request.remove_prefix(eol + 1);
    eol = request.find('\n');
    auto line = request.substr(0, eol);
    if (line.empty() || line == "\r") break;
    if (line.size() <= name.size() || line[name.size()] != ':' ||
        strncasecmp(line.data(), name.data(), name.size()) != 0) continue;
    line.remove_prefix(name.size() + 1);
    const size_t start = line.find_first_not_of(" \t\r");
    if (start == std::string_view::npos) return {};
    return line.substr(start, line.find_last_not_of(" \t\r") + 1 - start);
  }
  return {};
}

inline bool check_auth(std::string_view request) {
  const auto &expected = st().auth_b64;
  if (expected.empty()) return true;
  auto value = find_header(request, "Authorization");
  if (value.size() < 6 || strncasecmp(value.data(), "Basic ", 6) != 0) return false;
  value.remove_prefix(6);
  const size_t start = value.find_first_not_of(" \t");
  if (start == std::string_view::npos) return false;
  value.remove_prefix(start);
  if (value.size() != expected.size()) return false;
  uint8_t diff = 0;
  for (size_t i = 0; i < value.size(); ++i) {
    diff |= static_cast<uint8_t>(value[i]) ^ static_cast<uint8_t>(expected[i]);
  }
  return diff == 0;
}

inline void handle_rtsp_request(Client &c, const char *req, size_t req_len) {
  auto &s = st();
  c.last_rx_ms = now_ms();

  char method[24]{};
  char url[160]{};
  if (std::sscanf(req, "%23s %159s", method, url) != 2) return;

  const std::string_view request(req, req_len);
  const auto sequence = find_header(request, "CSeq");
  int cseq = 0;
  if (!sequence.empty()) {
    const auto result = std::from_chars(sequence.data(), sequence.data() + sequence.size(), cseq);
    if (result.ec != std::errc{}) cseq = 0;
  }

  auto &resp = s.workspace->response;
  int rlen = 0;
  bool teardown = false;

  if (std::strcmp(method, "OPTIONS") == 0) {
    rlen = std::snprintf(resp, sizeof(resp),
                         "RTSP/1.0 200 OK\r\n"
                         "CSeq: %d\r\n"
                         "Public: OPTIONS, DESCRIBE, SETUP, PLAY, PAUSE, GET_PARAMETER, TEARDOWN\r\n\r\n",
                         cseq);
  } else if (!check_auth(request)) {
    rlen = std::snprintf(resp, sizeof(resp),
                         "RTSP/1.0 401 Unauthorized\r\n"
                         "CSeq: %d\r\n"
                         "WWW-Authenticate: Basic realm=\"Guition Camera\"\r\n\r\n",
                         cseq);
  } else if (std::strcmp(method, "DESCRIBE") == 0) {
    // Open pipeline on DESCRIBE so SDP includes real SPS/PPS sprop-parameter-sets.
    if (!open_pipeline()) {
      rlen = std::snprintf(resp, sizeof(resp),
                           "RTSP/1.0 503 Service Unavailable\r\nCSeq: %d\r\n\r\n", cseq);
    } else {
      struct sockaddr_in loc{};
      socklen_t loc_len = sizeof(loc);
      char ip_str[32] = "0.0.0.0";
      if (getsockname(c.fd, reinterpret_cast<struct sockaddr *>(&loc), &loc_len) == 0) {
        inet_ntoa_r(loc.sin_addr, ip_str, sizeof(ip_str));
      }
      std::string fmtp = "a=fmtp:96 packetization-mode=1";
      if (s.sps_len >= 4) {
        char plid[16];
        std::snprintf(plid, sizeof(plid), "%02X%02X%02X", s.sps[1], s.sps[2], s.sps[3]);
        fmtp += ";profile-level-id=";
        fmtp += plid;
      }
      if (s.sps_len > 0 && s.pps_len > 0) {
        fmtp += ";sprop-parameter-sets=" + base64_encode(s.sps, s.sps_len) + "," + base64_encode(s.pps, s.pps_len);
      }
      auto &sdp = s.workspace->sdp;
      const int sdplen = std::snprintf(sdp, sizeof(sdp),
                                       "v=0\r\n"
                                       "o=- %u 1 IN IP4 %s\r\n"
                                       "s=Guition ESP32-P4 Camera\r\n"
                                       "t=0 0\r\n"
                                       "m=video 0 RTP/AVP 96\r\n"
                                       "c=IN IP4 0.0.0.0\r\n"
                                       "a=rtpmap:96 H264/90000\r\n"
                                       "%s\r\n"
                                       "a=control:track0\r\n",
                                       static_cast<unsigned>(s.next_session), ip_str, fmtp.c_str());
      if (sdplen < 0 || static_cast<size_t>(sdplen) >= sizeof(sdp)) {
        close_client(c);
        return;
      }
      rlen = std::snprintf(resp, sizeof(resp),
                           "RTSP/1.0 200 OK\r\n"
                           "CSeq: %d\r\n"
                           "Content-Base: %s/\r\n"
                           "Content-Type: application/sdp\r\n"
                           "Content-Length: %d\r\n\r\n%s",
                           cseq, url, sdplen, sdp);
    }
  } else if (std::strcmp(method, "SETUP") == 0) {
    const std::string tr_line(find_header(request, "Transport"));
    if (c.session_id == 0) c.session_id = s.next_session++;
    c.rtp_ssrc = c.session_id ^ 0x5A5AA5A5U;
    c.rtp_seq = static_cast<uint16_t>(now_ms() & 0xFFFFU);

    if (tr_line.find("TCP") != std::string::npos || tr_line.find("interleaved") != std::string::npos) {
      c.tcp_interleaved = true;
      int ch0 = 0, ch1 = -1;
      const size_t pos = tr_line.find("interleaved=");
      if (pos != std::string::npos) std::sscanf(tr_line.c_str() + pos + 12, "%d-%d", &ch0, &ch1);
      c.tcp_rtp_ch = static_cast<uint8_t>(std::max(0, std::min(254, ch0)));
      const int rsp_ch0 = static_cast<int>(c.tcp_rtp_ch);
      const int rsp_ch1 = rsp_ch0 + 1;
      c.setup_done = true;
      rlen = std::snprintf(resp, sizeof(resp),
                           "RTSP/1.0 200 OK\r\n"
                           "CSeq: %d\r\n"
                           "Transport: RTP/AVP/TCP;unicast;interleaved=%d-%d\r\n"
                           "Session: %08X;timeout=60\r\n\r\n",
                           cseq, rsp_ch0, rsp_ch1, static_cast<unsigned>(c.session_id));
    } else {
      c.tcp_interleaved = false;
      int cp0 = 0, cp1 = 0;
      const size_t pos = tr_line.find("client_port=");
      if (pos != std::string::npos) std::sscanf(tr_line.c_str() + pos + 12, "%d-%d", &cp0, &cp1);
      if (cp0 <= 0 || cp0 > 65534) {
        rlen = std::snprintf(resp, sizeof(resp), "RTSP/1.0 461 Unsupported Transport\r\nCSeq: %d\r\n\r\n", cseq);
      } else {
        const int rtcp_cp = (cp1 > 0 && cp1 <= 65535) ? cp1 : (cp0 + 1);
        c.udp_rtp_port = static_cast<uint16_t>(cp0);
        if (c.udp_fd >= 0) {
          close(c.udp_fd);
          c.udp_fd = -1;
        }
        c.udp_fd = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        uint16_t srv_port = 0;
        bool bound = false;
        if (c.udp_fd >= 0) {
          struct sockaddr_in bind_addr{};
          bind_addr.sin_family = AF_INET;
          bind_addr.sin_addr.s_addr = INADDR_ANY;
          bind_addr.sin_port = 0;
          if (bind(c.udp_fd, reinterpret_cast<struct sockaddr *>(&bind_addr), sizeof(bind_addr)) == 0) {
            socklen_t bl = sizeof(bind_addr);
            if (getsockname(c.udp_fd, reinterpret_cast<struct sockaddr *>(&bind_addr), &bl) == 0) {
              srv_port = ntohs(bind_addr.sin_port);
              bound = true;
            }
          }
          if (!bound) {
            close(c.udp_fd);
            c.udp_fd = -1;
          }
        }
        if (!bound) {
          c.setup_done = false;
          rlen = std::snprintf(resp, sizeof(resp), "RTSP/1.0 500 Internal Server Error\r\nCSeq: %d\r\n\r\n", cseq);
        } else {
          c.setup_done = true;
          rlen = std::snprintf(resp, sizeof(resp),
                               "RTSP/1.0 200 OK\r\n"
                               "CSeq: %d\r\n"
                               "Transport: RTP/AVP;unicast;client_port=%d-%d;server_port=%u-%u\r\n"
                               "Session: %08X;timeout=60\r\n\r\n",
                               cseq, cp0, rtcp_cp, static_cast<unsigned>(srv_port),
                               static_cast<unsigned>(srv_port + 1U), static_cast<unsigned>(c.session_id));
        }
      }
    }
  } else if (std::strcmp(method, "PLAY") == 0) {
    if (!c.setup_done || !open_pipeline()) {
      rlen = std::snprintf(resp, sizeof(resp), "RTSP/1.0 455 Method Not Valid In This State\r\nCSeq: %d\r\n\r\n", cseq);
    } else {
      c.playing = true;
      c.waiting_idr = true;
      rlen = std::snprintf(resp, sizeof(resp),
                           "RTSP/1.0 200 OK\r\n"
                           "CSeq: %d\r\n"
                           "Session: %08X\r\n"
                           "Range: npt=0.000-\r\n"
                           "RTP-Info: url=%s;seq=%u;rtptime=%u\r\n\r\n",
                           cseq, static_cast<unsigned>(c.session_id), url,
                           static_cast<unsigned>(c.rtp_seq), static_cast<unsigned>(s.rtp_ts));
      ESP_LOGI(TAG, "RTSP PLAY started (%s)", c.tcp_interleaved ? "TCP interleaved" : "UDP");
    }
  } else if (std::strcmp(method, "PAUSE") == 0 || std::strcmp(method, "GET_PARAMETER") == 0 ||
             std::strcmp(method, "TEARDOWN") == 0) {
    if (method[0] == 'P') c.playing = false;
    else if (method[0] == 'T') teardown = true;
    rlen = std::snprintf(resp, sizeof(resp), "RTSP/1.0 200 OK\r\nCSeq: %d\r\nSession: %08X\r\n\r\n",
                         cseq, static_cast<unsigned>(c.session_id));
  } else {
    rlen = std::snprintf(resp, sizeof(resp), "RTSP/1.0 501 Not Implemented\r\nCSeq: %d\r\n\r\n", cseq);
  }

  const bool sent = rlen > 0 && static_cast<size_t>(rlen) < sizeof(resp) &&
                    send_all(c.fd, reinterpret_cast<const uint8_t *>(resp), static_cast<size_t>(rlen));
  if (!sent || teardown) close_client(c);
}

inline void poll_client_rx(Client &c, char (&rx)[1024]) {
  if (c.fd < 0) return;
  const ssize_t n = recv(c.fd, rx + c.rx_len, sizeof(rx) - 1U - c.rx_len, MSG_DONTWAIT);
  if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
    close_client(c);
    return;
  }
  if (n <= 0) return;
  c.rx_len += static_cast<size_t>(n);
  rx[c.rx_len] = '\0';

  while (c.fd >= 0 && c.rx_len > 0) {
    // Discard any interleaved RTCP packets from the client (e.g. RR frames starting with '$').
    if (rx[0] == '$') {
      if (c.rx_len < 4) break;
      const uint16_t plen = (static_cast<uint16_t>(static_cast<uint8_t>(rx[2])) << 8) |
                            static_cast<uint8_t>(rx[3]);
      const size_t total = 4U + plen;
      if (total > sizeof(rx) - 1U) {
        close_client(c);
        break;
      }
      if (c.rx_len < total) break;
      c.last_rx_ms = now_ms();
      std::memmove(rx, rx + total, c.rx_len - total);
      c.rx_len -= total;
      rx[c.rx_len] = '\0';
      continue;
    }
    const char *end = std::strstr(rx, "\r\n\r\n");
    if (end == nullptr) {
      if (c.rx_len >= sizeof(rx) - 2U) {
        close_client(c);
      }
      break;
    }
    const size_t req_len = static_cast<size_t>((end + 4) - rx);
    auto &copy = st().workspace->request;
    if (req_len >= sizeof(copy)) {
      close_client(c);
      break;
    }
    std::memcpy(copy, rx, req_len);
    copy[req_len] = '\0';
    std::memmove(rx, rx + req_len, c.rx_len - req_len);
    c.rx_len -= req_len;
    rx[c.rx_len] = '\0';
    handle_rtsp_request(c, copy, req_len);
  }
}

inline bool ensure_listener() {
  auto &s = st();
  if (s.listen_fd >= 0) return true;
  int fd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (fd < 0) return false;
  int one = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  struct sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = INADDR_ANY;
  addr.sin_port = htons(RTSP_PORT);
  if (bind(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) != 0 || listen(fd, 2) != 0) {
    close(fd);
    return false;
  }
  fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
  s.listen_fd = fd;
  ESP_LOGI(TAG, "RTSP server listening on port %u", static_cast<unsigned>(RTSP_PORT));
  return true;
}

inline void close_all_and_stop() {
  auto &s = st();
  for (int i = 0; i < MAX_CLIENTS; i++) close_client(s.clients[i]);
  if (s.listen_fd >= 0) {
    close(s.listen_fd);
    s.listen_fd = -1;
  }
  if (s.pipe_open) close_pipeline();
  update_stats(false, 0, 0, 0);
}

inline void worker_task(void *) {
  auto &s = st();
  while (true) {
    if (!s.enabled.load(std::memory_order_acquire)) {
      if (s.workspace != nullptr) {
        close_all_and_stop();
        heap_caps_free(s.workspace);
        s.workspace = nullptr;
      }
      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      continue;
    }

    if (s.workspace == nullptr) {
      void *storage = heap_caps_malloc(sizeof(Workspace), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      if (storage == nullptr) {
        set_error("RTSP workspace allocation failed");
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        continue;
      }
      s.workspace = new (storage) Workspace;
      set_error("");
    }
    if (!ensure_listener()) {
      ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));
      continue;
    }

    // Count connected / playing clients
    int connected = 0;
    int playing = 0;
    const uint32_t t_ms = now_ms();
    for (int i = 0; i < MAX_CLIENTS; i++) {
      if (s.clients[i].fd >= 0) {
        if (!s.clients[i].playing && (t_ms - s.clients[i].last_rx_ms) > 30000U) {
          close_client(s.clients[i]);
          continue;
        }
        connected++;
        if (s.clients[i].playing) playing++;
      }
    }
    if (connected > 0) s.last_client_ms = t_ms;

    // Tear down camera + H.264 hardware 3 s after the last client disconnects.
    if (s.pipe_open && connected == 0 && (t_ms - s.last_client_ms) >= 3000U) {
      close_pipeline();
      s.stat_frames = 0;
      s.stat_bytes = 0;
      update_stats(false, 0, 0, 0);
    }

    // Poll listener + client sockets briefly via select()
    fd_set rfds;
    FD_ZERO(&rfds);
    int maxfd = s.listen_fd;
    FD_SET(s.listen_fd, &rfds);
    for (int i = 0; i < MAX_CLIENTS; i++) {
      if (s.clients[i].fd >= 0) {
        FD_SET(s.clients[i].fd, &rfds);
        if (s.clients[i].fd > maxfd) maxfd = s.clients[i].fd;
      }
    }
    struct timeval tv{};
    tv.tv_usec = playing > 0 ? 3000 : 40000;
    if (::select(maxfd + 1, &rfds, nullptr, nullptr, &tv) > 0) {
      if (FD_ISSET(s.listen_fd, &rfds)) {
        struct sockaddr_in peer{};
        socklen_t plen = sizeof(peer);
        int cfd = accept(s.listen_fd, reinterpret_cast<struct sockaddr *>(&peer), &plen);
        if (cfd >= 0) {
          int slot = -1;
          for (int i = 0; i < MAX_CLIENTS; i++) {
            if (s.clients[i].fd < 0) {
              slot = i;
              break;
            }
          }
          if (slot < 0) {
            close(cfd);
          } else {
            int nodelay = 1;
            setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
            struct timeval snd_tv{};
            snd_tv.tv_usec = 300000;  // 300 ms send timeout so dead clients drop quickly
            setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &snd_tv, sizeof(snd_tv));
            // A UDP viewer that vanishes (power or network loss) never fails a send. Probe the RTSP connection
            // so it errors out about 30 s later and the camera can stop; a live but quiet viewer still answers.
            const int keepalive = 1, idle_s = 15, interval_s = 5, probes = 3;
            if (setsockopt(cfd, SOL_SOCKET, SO_KEEPALIVE, &keepalive, sizeof(keepalive)) != 0 ||
                setsockopt(cfd, IPPROTO_TCP, TCP_KEEPIDLE, &idle_s, sizeof(idle_s)) != 0 ||
                setsockopt(cfd, IPPROTO_TCP, TCP_KEEPINTVL, &interval_s, sizeof(interval_s)) != 0 ||
                setsockopt(cfd, IPPROTO_TCP, TCP_KEEPCNT, &probes, sizeof(probes)) != 0) {
              ESP_LOGW(TAG, "RTSP keepalive not set (errno %d)", errno);
            }
            auto &c = s.clients[slot];
            c = Client{};
            c.fd = cfd;
            c.peer = peer;
            c.last_rx_ms = now_ms();
            s.last_client_ms = c.last_rx_ms;
          }
        }
      }
      for (int i = 0; i < MAX_CLIENTS; i++) {
        if (s.clients[i].fd >= 0 && FD_ISSET(s.clients[i].fd, &rfds)) {
          poll_client_rx(s.clients[i], s.workspace->rx[i]);
        }
      }
    }

    // Capture, encode, and broadcast H.264 frame while at least one client is playing.
    playing = 0;
    for (int i = 0; i < MAX_CLIENTS; i++) {
      if (s.clients[i].fd >= 0 && s.clients[i].playing) playing++;
    }
    if (s.pipe_open) {
      if (playing > 0) {
        const uint8_t *h264_data = nullptr;
        size_t h264_len = 0;
        if (capture_and_encode(&h264_data, &h264_len)) {
          const int64_t now_us = esp_timer_get_time();
          const int64_t dt_us = std::max<int64_t>(1000, std::min<int64_t>(500000, now_us - s.last_frame_us));
          s.last_frame_us = now_us;
          s.rtp_ts += static_cast<uint32_t>((dt_us * 90000LL) / 1000000LL);
          broadcast_annexb(h264_data, h264_len, s.rtp_ts);
          requeue_h264_cap();
          s.stat_frames++;
          s.stat_bytes += static_cast<uint32_t>(h264_len);
        }
        // Always yield at least 1 tick so Core 0 IDLE task feeds the task watchdog cleanly.
        vTaskDelay(1);
      } else {
        // Keep draining MIPI-CSI while waiting between DESCRIBE->PLAY or during the 3 s teardown grace period.
        struct v4l2_buffer db{};
        db.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        db.memory = V4L2_MEMORY_MMAP;
        if (ioctl(s.cam_fd, VIDIOC_DQBUF, &db) == 0) {
          ioctl(s.cam_fd, VIDIOC_QBUF, &db);
        }
        vTaskDelay(1);
      }
    }

    const uint32_t now2 = now_ms();
    if (s.stat_window_ms == 0) s.stat_window_ms = now2;
    const uint32_t elapsed = now2 - s.stat_window_ms;
    if (elapsed >= 1000U) {
      const uint32_t fps = (s.stat_frames * 1000U + elapsed / 2U) / elapsed;
      const uint32_t kbps = static_cast<uint32_t>((static_cast<uint64_t>(s.stat_bytes) * 8ULL) / elapsed);
      s.stat_frames = 0;
      s.stat_bytes = 0;
      s.stat_window_ms = now2;
      update_stats(s.pipe_open && playing > 0, playing, fps, kbps);
    }
  }
}

}  // namespace detail

inline void init(int i2c_port, const char *user = nullptr, const char *pass = nullptr) {
  auto &s = detail::st();
  if (s.initialized) return;
  s.i2c_port = i2c_port;
  if (pass != nullptr && pass[0] != '\0') {
    const std::string creds = std::string((user != nullptr && user[0] != '\0') ? user : "admin") + ":" + pass;
    s.auth_b64 = detail::base64_encode(reinterpret_cast<const uint8_t *>(creds.data()), creds.size());
  } else {
    s.auth_b64.clear();
  }
  s.initialized = true;
  if (s.enabled.load(std::memory_order_acquire) && s.task == nullptr &&
      !panel_task::start(detail::worker_task, "p4_rtsp_cam", 10240, 2, &s.task)) {
    detail::set_error("RTSP task creation failed");
  }
}

inline void set_enabled(bool en) {
  auto &s = detail::st();
  s.enabled.store(en, std::memory_order_release);
  portENTER_CRITICAL(&s.stats_mux);
  s.stats.enabled = en;
  if (!en) {
    s.stats.streaming = false;
    s.stats.error[0] = '\0';
  }
  portEXIT_CRITICAL(&s.stats_mux);
  if (s.task != nullptr) {
    xTaskNotifyGive(s.task);
  } else if (en && s.initialized && !panel_task::start(detail::worker_task, "p4_rtsp_cam", 10240, 2, &s.task)) {
    detail::set_error("RTSP task creation failed");
  }
}

inline Stats get_stats() {
  auto &s = detail::st();
  Stats copy{};
  portENTER_CRITICAL(&s.stats_mux);
  copy = s.stats;
  portEXIT_CRITICAL(&s.stats_mux);
  return copy;
}

inline bool is_active() { return get_stats().active; }

}  // namespace p4_rtsp_cam

#else  // Host preview stub

namespace p4_rtsp_cam {

inline void init(int, const char * = nullptr, const char * = nullptr) {}
inline void set_enabled(bool) {}
inline Stats get_stats() { return {}; }
inline bool is_active() { return false; }

}  // namespace p4_rtsp_cam

#endif

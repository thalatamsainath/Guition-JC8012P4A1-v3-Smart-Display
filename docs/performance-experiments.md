# ESP32-P4 Rendering & Performance Experiments

Measured optimization log for the **Guition JC8012P4A1 v3** homelab dashboard. Every change was benchmarked on live hardware (`192.168.1.50`) and only changes that produced a repeatable speedup without compromising 24/7 stability were kept.

## Test Hardware & Methodology

- **Board:** Guition JC8012P4A1 v3 (ESP32-P4 rev3.2 @ 400 MHz, 16 MB Flash, 32 MB Hex PSRAM @ 250 MHz — 200 MHz through #11, ESP32-C6 Wi-Fi via SDIO `esp32_hosted`)
- **Display:** 10.1" 800×1280 MIPI-DSI (`JD9365`, `JC8012P4A1-V2`), rotated 90° to 1280×800 landscape (`color_depth: 16`, RGB565)
- **Software:** ESPHome `2026.11.1`, ESP-IDF `5.5.6`, LVGL 9, `-O2` (`compiler_optimization: PERF`), `buffer_size: 12%` (250 KB internal SRAM draw buffer)
- **Benchmark:** Diagnostic buttons from the optional package [`esphome/packages/benchmark_redraw.yaml`](../esphome/packages/benchmark_redraw.yaml) backed by [`esphome/lvgl_bench.h`](../esphome/lvgl_bench.h) (uncomment `benchmark:` under `packages:` in `guition-hub.yaml`). `Benchmark Redraw` switches to the Home tile, invalidates 1280×800 5 times in a row, and reports `draw` / `flush` plus cycle-counted blend splits (`solid`, `opa`, 4-bucket `mask` width breakdown `<8` / `8..15` / `16..31` / `>=32`, `img`). `Benchmark Pages` sweeps all 6 tiles, `Benchmark Page` switches pages cleanly via `page_slide::go_to()`, and `Benchmark Dirty Regions` monitors live invalidations and partial vs. full redraws over a 16 s window. The always-on `Display Rotation` sensor also counts PPA vs. CPU bands and PPA timeouts.
- **Settling caveat:** Benchmarking ~6 s after an OTA reboot (before Home Assistant populates all Home card labels/states) reads **~2–3 ms faster** than the fully populated Home screen (~20–30 s after boot). Settled post-HA timings are noted explicitly below.

---

## Summary Progression

| # | Experiment | Buffer / Bands | Total (avg / best) | Draw | Rotate | Copy | Status |
|---|---|---|---:|---:|---:|---:|---|
| 0 | Stock SW 90° rotate (baseline, post-`-O2`/400 MHz/SRAM) | `1 × 250 KB` SRAM (8 bands) | **152.9 ms** (151.7) | 66.7 ms | 60.2 ms | 26.0 ms | Baseline |
| 1 | 32×32 L1-tiled CPU 90° rotation | `1 × 250 KB` SRAM (8 bands) | **127.8 ms** (126.9) | 65.1 ms | 36.6 ms | 26.1 ms | Superseded by #6 |
| 2 | Safe non-blocking buffered PPA SRM (IDF 5.5.6 guards) | `1 × 250 KB` SRAM (8 bands) | **79.9 ms** (78.7) | 45.7 ms | 14.7 ms | 19.5 ms | Superseded by #3 |
| 3 | Zero-copy PPA SRM directly into MIPI-DSI DPI framebuffer | `1 × 250 KB` SRAM (8 bands) | **57.4 ms** (56.5) *(pre-HA)* | 42.7 ms | 14.7 ms | **0.0 ms** | **Kept** |
| 4 | Ping-pong SRAM (`2 × 120 KB`) + async pipelined zero-copy PPA | `2 × 120 KB` SRAM (17 bands) | **58.1 ms** (56.6) | 55.8 ms | **2.3 ms** *(2.2 sub + 0.1 wait)* | 0.0 ms | **Reverted** |
| 5a | `L2_CACHE_LINE_128B=y` + `CIRCLE_CACHE_SIZE=12` (settled) | `1 × 250 KB` SRAM (8 bands) | **61.7 ms** (60.3) | 46.2 ms | 15.5 ms | 0.0 ms | **Dropped** |
| 5c | `L2_CACHE_LINE_64B=y` + `CIRCLE_CACHE_SIZE=12`, Flash XIP (settled) | `1 × 250 KB` SRAM (8 bands) | **60.6 ms** (59.5) | 45.6 ms | 15.0 ms | 0.0 ms | Reference |
| 5b | `L2_CACHE_LINE_64B=y` + `CIRCLE_CACHE_SIZE=12` + `execute_from_psram: true` (settled) | `1 × 250 KB` SRAM (8 bands) | **57.5 ms** (57.2) *(55.5 pre-HA)* | 43.6 ms | 13.9 ms | 0.0 ms | Superseded by #9 |
| 6 | CPU fallback straight into the framebuffer (`PPA Rotation` off) | `1 × 250 KB` SRAM (8 bands) | **96 ms** | 48 ms | 47 ms *(rotate + cache flush)* | 0.0 ms | **Kept (fallback)** |
| 9 | Tonal borderless cards (`ui_bg: 0xEFEBE2`, `border_width: 0`) | `1 × 250 KB` SRAM (8 bands) | **46.9–48.3 ms** (46.6) | **33.0–34.4 ms** | **13.9 ms** | **0.0 ms** | **Kept** |
| 10 | Core 0 async JPEG worker (`async_image.h`) + `544×460` `/api/radar.jpg` | Core 0 PSRAM double-buf | **0 ms UI stall** *(659 ms cam fetch on Core 0)* | — | — | — | **Kept (Live)** |
| 11 | L2 cache PSRAM autoload (`Cache_Enable_L2_Cache_Autoload`) | `1 × 250 KB` SRAM (8 bands) | **49.6 ms** *(vs 49.5 ms off)* | 35.7 ms | 13.9 ms | 0.0 ms | **Reverted** |
| 12 | PIE 128-bit SIMD solid fill (`lvgl_pie_blend.h`) + 250 MHz PSRAM | `1 × 250 KB` SRAM (8 bands) | **45.8 ms** (45.2) | **31.9 ms** *(blend 8.4)* | **13.8 ms** | **0.0 ms** | **Kept (Live)** |
| 13 | Core 0 snapshot page-slide compositor (`page_slide.h`, DMA2D M2M 128B) | `2 × 2.0 MB` PSRAM snapshots | **60.0 fps** *(10.8–11.6 ms blit/f)* | **0.0 ms** *(during slide)* | **0.0 ms** | **11.0 ms** *(DMA2D 0°)* | **Kept (Live)** |
| 14 | Core 0 async JSON worker (`async_http.h`, removed blocking `http_request`) | `16 KB` PSRAM rx buf (6 slots originally; now 8 with Today & Health) | **0 ms UI stall** *(1,261 ms cold `/api/homelab`, 248 ms Transit on Core 0)* | — | — | — | **Kept (Live)** |
| 15 | `kodediy/kode-sdk` `sdkconfig` pass (`SPIRAM_MEMTEST=n`, flash yield 10ms/5t, `LV_COLOR_MIX_ROUND_OFS=128`) | `1 × 250 KB` SRAM | **Faster boot + smoother flash writes** | — | — | — | **Kept (Live)** *(reverted `ONLY_IF_NECESSARY`; `DFLT_TASK_FROM_SPIRAM` re-enabled later)* |
| 16 | PIE 128-bit SIMD masked & translucent blend exploration ([`lvgl_pie_blend.h`](../esphome/lvgl_pie_blend.h)) | `1 × 250 KB` SRAM (8 bands) | **57.4 ms** (57.1) *(vs 59.4 off; v1 60.5 / v2 58.3)* | **43.5 ms** *(blend 10.0)* | **13.9 ms** | **0.0 ms** | **Partial keep** *(kept solid + `fill_opa_pie`; dropped masked PIE)* |
| 17 | Tight LVGL dirty-region invalidations & partial redraws | `16 s` live dirty windows | **61 ms refr** *(was 419 ms on Home→Homelab)* | — | **3 → 1 full** | **4.21 → 1.03 Mpx** | **Kept (Live)** |

**Net result:** Full-screen Home redraw dropped from **152.9 ms → 45.8 ms** settled (best **45.2 ms**, **~3.3× faster**), page transitions jumped from **18.6–25.9 fps → locked 60.0 fps** across the 6-page dashboard via Core 0 DMA2D M2M snapshot compositing, and **all** companion HTTP image and JSON requests (**~659 ms** camera fetch, **1,261 ms** cold `/api/homelab` fetch, **248–374 ms** Transit fetch, **~3.6 ms** HW JPEG live video) now run completely off `loopTask` on Core 0 with **0 HTTP stall warnings**.

---

## Experiment Details

### 0. Instrumentation (`draw / rotate / copy` split)

Before changing anything, `Benchmark Redraw` was instrumented inside the rotation header (then `esphome/lvgl_no_ppa.h`, now [`esphome/lvgl_rotation.h`](../esphome/lvgl_rotation.h)) by hooking `lv_display_set_flush_cb()` to time rotation and `draw_pixels_at()` separately from `lv_refr_now()`.

- **Baseline split (`152.9 ms`):** `draw 66.7 ms (44%)`, `rotate 60.2 ms (39%)`, `copy 26.0 ms (17%)`.
- This confirmed rotation + copy accounted for **56% (86.2 ms)** of every full redraw, making rotation and the extra PSRAM copy the top targets.

### 1. 32×32 L1-Tiled CPU 90° Rotation

ESPHome's stock SW 90° rotation writes one `uint16_t` pixel at a time across a strided PSRAM destination buffer, causing poor cache/write-combining behavior.

- Replaced the inner loop with a 32×32 tiled transpose (`rotate90_tiled`) with 32-bit paired writes (`uint32_t`).
- Verified pixel-for-pixel equivalence against ESPHome's original formula across 7 geometries (including odd dimensions and rounded strides) on host before flashing.
- **Result:** `rotate` dropped **60.2 ms → 36.6 ms** (**1.65× faster**, **-23.6 ms**), bringing total redraw to **127.8 ms**.
- Kept, now writing straight into the framebuffer (see #6).

### 2. Root-Causing the ESP-IDF 5.5.6 PPA SRM Deadlock & Safe Non-Blocking Buffered PPA

Stock ESPHome PPA rotation froze `loopTask` inside `ppa_do_operation` (`ppa_core.c:496`) within 1–4 taps of the 128 px round button (see [`docs/upstream/ppa-rotation-hang/ISSUE.md`](upstream/ppa-rotation-hang/ISSUE.md)). Auditing ESP-IDF 5.5.6's `esp_driver_ppa` source (`ppa_core.c` and `ppa_srm.c`) identified three suspected contributors. The source lines match (`<` at `ppa_srm.c:176`; the semaphore order around `ppa_core.c:560–584`), but the ESP-IDF issue numbers come from that audit and have not been cross-checked, and none of the three is proven to be *the* cause of the original freeze (that stack dump showed a job that never completed). The firmware therefore treats them as precautions: avoid the geometries, never wait without a timeout, and keep a CPU fallback that doesn't depend on the PPA or DMA2D.

1. **ESP-IDF #19462 (`DIG-734` off-by-one at `ppa_srm.c:176`):** Checks `(w_left * h_left * out_pixel_depth) < dma2d_fifo_depth_bits` (`<` instead of `<=`, where `dma2d_fifo_depth_bits = 1536` bits = 96 RGB565 pixels). Exact 96-pixel tails leave `bypass_mb_order = false`, stalling the PPA SRM engine permanently.
2. **ESP-IDF #19096 (alignment stall during concurrent MIPI-DSI scanout):** 90°/270° RGB565 rotations with `out.block_offset_x % 4 == 2` or `out_w % 4 == 2` can lock up PPA while MIPI-DSI is scanning out from PSRAM.
3. **Blocking-mode race + unbounded wait (`ppa_core.c:560` vs `573`):** `PPA_TRANS_MODE_BLOCKING` waits with `portMAX_DELAY` and signals `trans_elm->sem` at line 560 *before* releasing `engine_base->sem` at line 573. Using `PPA_TRANS_MODE_NON_BLOCKING` with `on_trans_done` (`done_cb`) fires at line 584—strictly *after* `engine_base->sem` is released and the transaction descriptor is recycled—and lets us wait on a binary semaphore with a bounded **25 ms timeout** and automatic fallback to `rotate90_tiled`.

- **Result (buffered into `rotate_buf_` + DMA2D `draw_pixels_at`):** **79.9 ms** (best **78.7 ms**) — `draw 45.7 ms`, `rotate 14.7 ms`, `copy 19.5 ms`.
- Verified with 160 PPA bands across 4 benchmark runs plus repeated physical taps on the 128 px round button: **0 freezes, 0 timeouts, 0 errors**.

### 3. Zero-Copy PPA SRM Directly into the MIPI-DSI DPI Framebuffer

In Experiment 2, PPA wrote rotated bands into `rotate_buf_` (PSRAM), and `draw_pixels_at()` immediately DMA2D-copied those same bands from `rotate_buf_` into the MIPI-DSI DPI framebuffer (PSRAM), costing **19.5 ms**.

- Extracted the live DPI framebuffer pointer via `esp_lcd_dpi_panel_get_frame_buffer(handle, 1, &fb0)` using `MipiDsi::handle_` and pointed PPA SRM's `out.buffer` directly at `fb0` with `out.block_offset_x = x1`, `out.block_offset_y = y1`, and `out.pic_w/pic_h = 800×1280` (guarded by `x1 % 4 == 0 && height % 4 == 0`, `#19462` tail guard, and L2 cache-line alignment).
- **Result:** Eliminated the entire `copy` pass (**19.5 ms → 0.0 ms**), dropping total redraw from **79.9 ms → 57.4 ms** (pre-HA, `draw 42.7 ms`, `rot 14.7 ms`, `copy 0.0 ms`, `zc=40 ppa=0 cpu=0`).
- **Kept** in [`esphome/lvgl_rotation.h`](../esphome/lvgl_rotation.h).

### 4. Ping-Pong SRAM Draw Buffers + Async Pipelined Zero-Copy PPA (Reverted)

Hypothesis: splitting the 250 KB internal SRAM draw buffer into two 16-row-aligned halves (`2 × 120 KB`, 48 rows/band = 17 bands/frame) and registering `lv_display_set_flush_wait_cb()` would let LVGL draw Band N+1 on Core 1 in parallel while PPA rotated Band N into the DPI framebuffer, hiding the ~14 ms rotation time.

- **Measured result:** **58.1 ms** (best **56.6 ms**) — `draw 55.8 ms`, `rot 2.3 ms (sub 2.2 + wait 0.1)`, `copy 0.0 ms` (340 async bands, 0 timeouts).
- **Why it was a wash (+0.7 ms slower overall):**
  - The pipeline *did* hide PPA completion (`wait` dropped to **0.1 ms**, saving **12.4 ms** on `rot`).
  - However, `draw` jumped by **+13.1 ms** (`42.7 ms → 55.8 ms`), canceling out the gain because:
    1. **More than 2× the bands (8 → 17 bands/frame):** LVGL traversed the widget tree, clipped widgets, and computed rounded-corner masks more than twice as often per frame, and `ppa_do_scale_rotate_mirror()` called `esp_cache_msync` over the 2 MB DPI framebuffer window (`ppa_srm.c:287–291`) 17 times instead of 8 (`sub = 2.2 ms`).
    2. **Concurrent SRAM/PSRAM bus contention:** PPA DMA reading SRAM and writing PSRAM concurrently with Core 1 drawing Band N+1 (and MIPI-DSI reading ~119 MB/s from PSRAM) slowed Core 1 down directly inside `draw`.
- **Action:** Reverted the 120 KB buffer split back to single-buffer `1 × 250 KB` zero-copy PPA. *(Future note: if revisited later, testing `2 × 200 KB` or `2 × 240 KB` if free HP SRAM permits would isolate band count vs. bus contention.)*

### 5. `sdkconfig` & Execution A/B Pass (Settled after HA Load)

All three builds below were tested with the reverted single-buffer `250 KB` SRAM zero-copy PPA and measured **20–30 s after boot** once Home Assistant had populated all Home screen entities:

| Variant | `L2_CACHE_LINE` | `CIRCLE_CACHE_SIZE` | `execute_from_psram` | Avg / Best | Draw | Rotate | Copy |
|---|---:|---:|---|---:|---:|---:|---:|
| **5a** | `128 B` | `12` | `false` | **61.7 ms** (60.3) | 46.2 ms | 15.5 ms | 0.0 ms |
| **5c** | `64 B` | `12` | `false` | **60.6 ms** (59.5) | 45.6 ms | 15.0 ms | 0.0 ms |
| **5b** | `64 B` | `12` | **`true`** | **57.5 ms** (57.2) | **43.6 ms** | **13.9 ms** | 0.0 ms |

- **`CONFIG_CACHE_L2_CACHE_LINE_128B: "y"` (Dropped):** Regressed total time by **+1.1 ms** (`60.6 → 61.7 ms`), hurting both `draw` (+0.6 ms) and `rot` (+0.5 ms). With a fixed 128 KB L2 cache, 128 B lines halve the total line count (2048 → 1024), increasing conflict misses and wasted fetch bandwidth on LVGL's scattered reads (glyphs, styles, widget structs).
- **`CONFIG_LV_DRAW_SW_CIRCLE_CACHE_SIZE: "12"` (Kept):** Confirmed to propagate into `build/config/sdkconfig.h` (`#define CONFIG_LV_DRAW_SW_CIRCLE_CACHE_SIZE 12`); cheap and harmless for the card-heavy rounded UI.
- **`execute_from_psram: true` (Kept):** Enables `CONFIG_SPIRAM_XIP_FROM_PSRAM=y` and `CONFIG_SPIRAM_RODATA=y`, executing firmware code and font/icon `rodata` from 200 MHz Hex PSRAM instead of Quad SPI Flash. Delivered a **-3.1 ms (-5.1%)** settled speedup (`60.6 → 57.5 ms`), speeding up both `draw` (**-2.0 ms**) and `rot` (**-1.1 ms**), tightening frame-to-frame jitter (`57.2–57.5 ms`), and eliminating Flash cache-miss stalls on cold page swipes.

---

### 6. CPU Fallback Straight into the Framebuffer + Runtime Switch (Kept)

Review concern with #3: after a PPA timeout, the fallback still copied through `draw_pixels_at()` → `esp_lcd_panel_draw_bitmap()`, which uses DMA2D (`use_dma2d = true`) and waits on `io_lock_` with `portMAX_DELAY`. A PPA job stuck in the shared 2D-DMA engine could therefore still block that copy, and the timeout path had never actually run.

- The CPU fallback now writes the tiled 90° rotation **directly into the DPI framebuffer** (stride 800) and then `esp_cache_msync(C2M | INVALIDATE)`s the touched rows: no rotate buffer, no DMA2D, no unbounded wait. Invalidating matters because PPA writes the same framebuffer by DMA; a stale clean cache line would otherwise overwrite newer PPA pixels on the next CPU write.
- The buffered PPA path (#2) was removed. ESPHome's own route (rotate buffer + `draw_pixels_at`) remains only if the framebuffer can't be located.
- A PPA timeout now turns the PPA off until it is re-armed; the **`PPA Rotation`** switch (restored across reboots) turns it off/on from Home Assistant, and turning it on re-arms it. The **`Display Rotation`** diagnostic sensor shows the active path, PPA vs CPU band counts and the timeout count.
- **Result** (same Home benchmark, settled): PPA on **57 ms** (`draw 43–44`, `flush 14`); switch off, every band on the CPU **95–96 ms** (`draw 48`, `flush 47–48`), versus 127.8 ms for #1's tiled rotation + DMA2D copy. Toggled off/on twice with no errors; normal use shows small partial redraws on the CPU by design (e.g. `414 PPA / 331 CPU bands · 0 timeouts`).
- **Status:** PPA path under observation (stable for several hours of normal use before this change). If a timeout ever appears, the panel keeps working on the CPU at ~96 ms per full redraw.

### 7. Two-Core LVGL Drawing (Reverted)

Page-slide frame rates were measured with an animated `lv_tileview_set_tile()` between neighbouring pages (driving `lv_timer_handler()` as the main loop does). Single-core baseline: Home→Homelab **18.6 fps** (51 ms frames), Homelab→Music 22.0, Music→Transit 25.9, Transit→Cameras 24.4, Cameras→Home 19.9. Frames are drawn back to back, so slides are purely draw-bound. A destructive style experiment on the Home page (57.5 ms) attributed **14.4 ms to text, 8.1 ms to card borders, 7.8 ms to rounded corners, 3.2 ms to backgrounds**, leaving a ~24 ms floor (screen fill + 14 ms PPA flush). Free internal RAM was 147 KB (largest block 108 KB), too little for a second 250 KB draw buffer.

Core 0 idles while LVGL draws, so a local component (`lvgl_draw_threads`, wrapping ESPHome's lvgl `add_define`) set `LV_USE_OS = LV_OS_FREERTOS` and `LV_DRAW_SW_DRAW_UNIT_CNT = 2`:

| Variant | Home full redraw | Slides (fps) |
|---|---:|---|
| 1 draw unit (baseline) | **57.5 ms** | 18.6 / 22.0 / 25.9 / 24.4 / 19.9 |
| 2 units, semaphore sync | 83.4 ms | 19.7 / 23.4 / 26.4 / 24.6 / 21.1 |
| 2 units, `LV_USE_FREERTOS_TASK_NOTIFY=1` | 75.8 ms | 14.4 / 17.3 / 20.0 / 18.9 / 15.7 |

Thread coordination costs about as much as the parallel drawing saves: slides gained at most 1–2 fps in one variant and lost 4–5 fps in the other, while one-off full redraws got 30–45% slower. **Reverted**; the component was removed.

### 8. Cycle-Counted `lv_draw_sw_blend` Split (Evaluating ESP32-P4 PIE SIMD)

To check whether hand-writing an ESP32-P4 PIE SIMD blend handler via `lv_draw_sw_register_blend_handler()` would be worthwhile, [`esphome/lvgl_bench.h`](../esphome/lvgl_bench.h) timed `lv_draw_sw_blend_color_to_rgb565` using the 1-cycle RISC-V `esp_cpu_get_cycle_count()` counter on the 57.5 ms Home screen (`43.6 ms` draw):

- **Inside `lv_draw_sw_blend`: `12.2 ms` (28% of draw)** — `solid=3.8 ms` (123/f, 1.43 Mpx @ ~750 MB/s), `mask_w>=8=8.1 ms` (5,096 calls/f, 0.59 Mpx ≈ 116 px/call), `mask_w<8=0.2 ms` (95/f).
- **Outside `lv_draw_sw_blend`: `31.4 ms` (72% of draw)** — widget-tree traversal, clipping, row-by-row radius/border mask generation, and 4-bpp glyph unpacking.
- **Verdict:** Because 72% of CPU draw never enters `lv_draw_sw_blend` and masked fills are split across ~5,100 tiny calls/frame, a PIE SIMD blend handler has a small realistic ceiling (~3–6 ms). Skipped in favor of higher-leverage wins (#9 and #10).

### 9. Tonal Borderless Cards (Kept)

Experiment 7 showed `border_width: 1` on rounded cards cost ~8.1 ms/frame because each bordered rounded card runs an extra corner-mask pass. In [`esphome/packages/ui_theme_shell.yaml`](../esphome/packages/ui_theme_shell.yaml), deepened the warm paper canvas (`ui_bg: 0xFDFCF8 → 0xEFEBE2`) for crisp tonal separation behind pure white `#FFFFFF` cards and set `border_width: 0` on `style_material_card`, `topbar_navigation`, and the Assist pill button.

- **Home full redraw:** **57.5 ms → 46.9–48.3 ms** (**−9.2 to −10.6 ms / −16–18%**; `mask_w>=8` calls cut in half from `5,096 → 2,625/frame`, `non-blend` dropped `31.4 → 22.7–24.0 ms`).
- **Page redraws:** Home **46.1 ms**, Homelab **38.9 ms**, Music **33.9 ms**, Transit **29.8 ms**, Cameras **35.1 ms**.
- **Animated page slides:** Home→Homelab **21.1 fps** *(was 18.6)*, Homelab→Music **24.0** *(22.0)*, Music→Transit **28.1** *(25.9)*, Transit→Cameras **26.6** *(24.4)*, Cameras→Home **22.9** *(19.9)*.

### 10. Off-Loop Core 0 Async JPEG Worker + Exact-Size Companion Radar (Kept)

ESPHome's `online_image` downloads and decodes images on `loopTask` (Core 1), causing 200–970 ms UI/touch stalls on album art updates, camera snapshots, and radar refreshes.

- **Companion (`192.168.1.20:8088`):** Matched `RADAR_WIDTH=544` / `RADAR_HEIGHT=460` to `radar_img_widget` and added `/api/radar.jpg` (27 KB baseline JPEG vs ~150 KB PNG, keeping `/api/radar.png` intact).
- **Panel ([`esphome/async_image.h`](../esphome/async_image.h)):** Added a persistent FreeRTOS worker task pinned to **Core 0** using `esp_http_client` + `JPEGDEC` into double-buffered PSRAM RGB565 slots (`radar` 544×460, `camera` 480×640, `art` 280×280 — zero internal SRAM, zero DMA2D/PPA interaction). Core 1 enqueues URLs in <10 µs via `async_image::fetch()` and polls every 50 ms via `async_image::take_ready()` to swap `lv_image_set_src()` safely on the UI thread.
- **Live verification (`192.168.1.50`):** `show_camera_popup` logged `camera loaded 480x640 (44511 B) in 659 ms [http 589 + dec 70] on Core 0` with **0 `loopTask` stall warnings**.

### 11. ESP32-P4 L2 Cache Autoload (Reverted) + DSI Cache-Safe ISR, mbedTLS PSRAM & Live Framebuffer Capture (Kept)

Evaluated low-level ESP32-P4 optimizations inspired by `Keralots/TouchDeck`:

- **L2 cache PSRAM hardware prefetcher (`Cache_Config_L2_Cache_Autoload` / `Cache_Enable_L2_Cache_Autoload`):** A/B tested on live hardware (`192.168.1.50`) with a runtime toggle:
  - **PPA ON (normal mode):** Home full redraw **49.6 ms** ON vs **49.5 ms** OFF (`draw 35.7 ms [blend 10.6], flush 13.9 ms` for both); animated page slides identical (`20 / 23 / 27 / 22 / 21 fps`), Cameras page 44 vs 45 ms. Because LVGL draws into internal SRAM and PPA rotates SRAM → PSRAM via DMA (bypassing L2), sequential PSRAM prefetch gives no gain on the PPA path.
  - **PPA OFF (CPU fallback):** **82 ms** ON vs **88 ms** OFF (`flush 43` vs `48 ms`, **−6 ms**).
  - **Stability risk:** Calling ESP-ROM L2 cache control functions from `execute_from_psram: true` code triggered a Core 1 `Abort` panic during a runtime toggle and a transient `103 ms` (`blend 43 ms`) slowdown. **Reverted.**
- **`CONFIG_LCD_DSI_ISR_CACHE_SAFE: "y"` (Kept):** Places the MIPI-DSI & DW-GDMA restart ISRs in IRAM (`CONFIG_LCD_DSI_ISR_HANDLER_IN_IRAM=1`, `CONFIG_DW_GDMA_ISR_IRAM_SAFE=1`) so NVS/flash writes never cause green/corrupted frames.
- **`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC: "y"` (Kept):** Routes mbedTLS buffers to PSRAM instead of internal HP SRAM.
- **Live hardware screenshots ([`esphome/screen_capture.h`](../esphome/screen_capture.h), Kept):** Registers `/screen.jpg` (un-rotates `dpi_fb` 800×1280 → 1280×800 and runs the ESP32-P4 hardware JPEG encoder at quality 85: **~89 KB in ~403 ms**, zero redraw regression) and `/screen.bmp` (3.07 MB row-streamed 24-bit BMP in ~2.15 s) behind `web_server_base` Digest auth.

### 12. Native Ceiling Pass: PIE 128-bit SIMD Blend, 250 MHz PSRAM, 2-bpp Small Fonts & Dual SRAM Ping-Pong

Tested all remaining native full-screen LVGL redraw optimizations on `192.168.1.50`:

- **ESP32-P4 PIE 128-bit SIMD solid fill ([`esphome/lvgl_pie_blend.h`](../esphome/lvgl_pie_blend.h), Kept):** Runs `esp.vldbc.16.ip` + 4× unrolled `esp.vst.128.ip` from IRAM for unmasked full-opacity RGB565 fills (delegating masked/glyph fills to LVGL's scalar 32-bit mask loop, since a custom 64-bit PIE masked loop regressed `mask_w>=8` from `6.6 → 8.2 ms` on narrow glyphs).
  - **Measured A/B (`PIE ON` vs `OFF`, same build):** `solid` dropped **3.8–3.9 ms → 1.8 ms (2.1× faster)**, saving **−2.0 to −2.8 ms on every page** (Home `47.5 → 45.5 ms`, Homelab `43.3 → 40.7 ms`, Music `41.1 → 38.6 ms`, Transit `40.0 → 37.7 ms`, Cameras `43.8 → 41.0 ms`).
- **250 MHz Hex PSRAM (`CONFIG_SPIRAM_SPEED_250M: "y"`):** Booted cleanly (`31.0 °C` die temp), saved **~1.6 ms** on `non-blend` draw (`25.1 → 23.5 ms`) and sped up `/screen.jpg` (`403 → 229–334 ms`). PPA 90° flush stayed flat at **13.8 ms** (internally engine-bound rather than PSRAM-bandwidth-bound). (`bpp: 2` on `font_caption` / `font_sm` / `font_mono` was reverted back to `bpp: 4` for crisp small text.)
- **`2 × 160 KB` async ping-pong SRAM buffers (Reverted):** ESPHome clamps `buffer_size: 8%` to `1/8` (`256 KB`), and the 515 KB internal DIRAM heap is split across non-contiguous regions (~260 KB + ~120 KB), so two contiguous 160 KB SRAM buffers could not be allocated (fallback to PSRAM draw buffer regressed Home to `109.6 ms`). Slicing the single 256 KB block into `2 × 120 KB` (17 bands) was already shown slower in Exp #4.
- **Net native floor:** Home full redraw **49.6 → 45.8 ms** (best **45.2 ms**, ~22 fps; `draw 31.9 ms [blend 8.4], flush 13.8 ms`). Reaching 60 fps page transitions required snapshot-based compositing (#13) rather than live full-widget LVGL redraws.

### 13. Locked 60 fps Snapshot Page-Slide Compositor via Raw 2D-DMA M2M (Kept)

Because the native MIPI-DSI framebuffer (`dpi_fb`) is `800×1280` portrait RGB565 where landscape `X` (`0..1279`) is the row index and landscape `Y` (`0..799`) is column `(799 - ly)`, a horizontal landscape page slide is a pure vertical row shift over the content strip (`cols 0..719`, landscape `y = 80..799`) while keeping the fixed top bar (`cols 720..799`, `y = 0..79`) stationary.

- **Architecture ([`esphome/page_slide.h`](../esphome/page_slide.h) + [`esphome/lvgl_rotation.h`](../esphome/lvgl_rotation.h)):**
  - Pre-allocates two 64-byte-aligned PSRAM snapshots (`snap_a`, `snap_b`, `2 × 2.0 MB`, leaving **19.3 MB** free PSRAM and **121.8 KB** free internal SRAM).
  - On tab tap, Home Now Playing shortcut, or horizontal finger drag (`16 ms` pointer polling on Core 1, disabled while any modal is visible, in the top bar, on sliders/keyboards/arcs, or on vertical scroll gestures): copies `dpi_fb` content into `snap_a`, redirects `lvgl_rotation` to render the incoming page once offscreen into `snap_b` (keeping `dpi_fb` frozen), pauses live LVGL `dpi_fb` flushes, and wakes a dedicated Core 0 task (`page_slide`, priority 5) to composite `snap_a` + `snap_b` into `dpi_fb` — either 1:1 tracking your finger live at ~60 Hz followed by a velocity-aware 60.0 fps spring commit (`>=25%` or `>=450 px/s` flick) / snap-back, or a ~320 ms cubic ease-out glide on tab taps.
- **PPA SRM 0° vs. Raw 2D-DMA M2M (`DMA2D_TRIG_PERIPH_M2M`) A/B on `192.168.1.50`:**
  - **Iteration 1 (PPA SRM `PPA_SRM_ROTATION_ANGLE_0`):** **50.0 fps** (`13 f in 260 ms`, **18.9–19.7 ms** blit/frame). Auditing ESP-IDF `ppa_srm.c:285–291` revealed why: PPA SRM routes pixels through its 32×32 macroblock engine and forces `esp_cache_msync` on the full extended input + output windows on every call (~3.7 MB of L2 cache syncs per frame across the two strips).
  - **Iteration 2 (Raw `DMA2D_TRIG_PERIPH_M2M`, 128-byte AXI bursts, zero per-frame framebuffer cache sync):** Cut blit time by **−42% (−8.0 ms/frame)** to **10.8–11.6 ms/frame** (~91 fps raw DMA headroom, 1-pixel ease-out precision, zero PPA SRM 96-pixel tail hazard), locking every transition at **60.0 fps (15 frames in 250 ms)**:
    - Home→Homelab: **60.0 fps** (`10.9–11.0 ms` blit)
    - Homelab→Music: **60.0 fps** (`10.8–11.1 ms` blit, even while Core 0 fetched album art)
    - Music→Transit: **60.0 fps** (`10.9–11.0 ms` blit, even while `http_request` blocked Core 1 for 374 ms)
    - Transit→Cameras: **60.0 fps** (`11.1 ms` blit, even while live MJPEG connected)
    - Cameras→Home: **60.0 fps** (`11.4–11.6 ms` blit)
  - Verified zero heap/PSRAM drift (`121,824 B` / `19,290,668 B`), zero timeouts, and pixel-perfect post-slide `/screen.jpg`.

### 14. Off-Loop Core 0 Async JSON Worker (`async_http.h`, Kept)

All companion JSON endpoints (`/api/cameras`, `/api/homelab` — originally `/api/proxmox` — `/api/rail/board`, `/api/stations`, `/api/rail/train`, `/api/music/browse`, plus `/healthz` and `/api/today` added later) previously ran or would run via synchronous `http_request.get` on `loopTask` (Core 1), blocking LVGL and touch for `250–1,260 ms` whenever the companion had a cold query or slow response.

- **Implementation ([`esphome/async_http.h`](../esphome/async_http.h)):** Dedicated Core 0 FreeRTOS worker (priority 2, 6 KB stack, single PSRAM receive buffer per active request) with 8 coalescing slots, per-slot sequence numbers to discard stale in-flight responses, and an atomic `ready_mask` polled in the existing 16 ms Core 1 interval. Removed ESPHome's `http_request:` component completely (explicitly declaring `json:`).
- **Live verification (`192.168.1.50`):** Initial 5-page sweep logged `HTTP 200 (303 B) in 1261 ms on Core 0` and `rail_board HTTP 200 (1148 B) in 248 ms / 99 ms on Core 0` with **0 HTTP `loopTask` stall warnings**, **0 bytes heap/PSRAM drift** (`115,748 B` / `19,281,568 B`), and locked **60.0 fps** (`19 f in 316 ms`, `10.9–11.6 ms` blit) across every transition.

### 15. `kodediy/kode-sdk` & `KodeOS` ESP32-P4 Audit + `sdkconfig` Pass (Partial Keep)

Audited all 26 repositories in `kodediy` (`kode-sdk` and `KodeOS`, targeting ESP32-P4 rev3 + LVGL + ES8311) and tested applicable ESP-IDF 5.5.6 `sdkconfig` options in [`esphome/packages/hardware_jc8012p4a1_v3.yaml`](../esphome/packages/hardware_jc8012p4a1_v3.yaml):

- **Kept & live-verified (`192.168.1.50`, `Free Heap 116.5 KB`, `Free PSRAM 19.3 MB`, `31.0 °C`, automatic OTA reconnect):**
  - **`CONFIG_SPIRAM_MEMTEST: "n"`:** Skips walking all 32 MB of PSRAM on every reboot (~1 s faster boot/OTA restart).
  - **`CONFIG_SPI_FLASH_ERASE_YIELD_DURATION_MS: "10"` & `CONFIG_SPI_FLASH_ERASE_YIELD_TICKS: "5"`:** Breaks flash erase bursts into 10 ms chunks with 5 ms yields so LVGL/MIPI-DSI stays smoother during NVS/OTA writes.
  - **`CONFIG_LV_COLOR_MIX_ROUND_OFS: "128"`:** Rounds RGB565 alpha/font blends half-up instead of truncating down (matches LVGL 9.5 default, 0 CPU cost).
- **Tested & reverted (`CONFIG_ESP_HOSTED_HOST_CP_RESET_STRATEGY_ONLY_IF_NECESSARY: "y"`):**
  - On live OTA reboot, `ONLY_IF_NECESSARY` left the ESP32-C6 coprocessor stuck in its pre-reboot SDIO session (Wi-Fi stayed disconnected until a cold power-cycle).
  - Auditing `kode-sdk/components/kdrv/radio/src/kdrv_radio.c` (`radio_c5_decide()`) explained why it works for Kode: they still hard-reset their C5 in C on every normal boot, and only skip the reset during controlled `kodeOS ↔ app` handovers by cleanly parking the slave (`esp_hosted_deinit()` + custom `kode_slave_c5` firmware) and writing a magic handover note to an LP/RTC scratch register. Stock ESPHome `App.safe_reboot()` has no slave-parking protocol, so `ALWAYS` reset must be kept.
  - Note: `CONFIG_ESP_HOSTED_DFLT_TASK_FROM_SPIRAM: "y"` was later re-enabled on its own in [`hardware_jc8012p4a1_v3.yaml`](../esphome/packages/hardware_jc8012p4a1_v3.yaml) to keep `esp_hosted` task stacks out of internal SRAM (even though DIRAM fragmentation still prevents allocating two contiguous `160 KB` SRAM ping-pong draw buffers).

### 16. Expanding ESP32-P4 PIE 128-bit SIMD to Masked & Translucent Blends (Partial Keep)

To test whether ESP32-P4 PIE (`xesppie` 128-bit SIMD) could accelerate the remaining `~7.9 ms` of masked blends (text glyphs and rounded-corner strips) and translucent unmasked fills, [`esphome/lvgl_bench.h`](../esphome/lvgl_bench.h) was extended to split `lv_draw_sw_blend_color_to_rgb565` into four mask-width buckets (`<8`, `8..15`, `16..31`, `>=32`) plus `opa` and `img`.

- **Settled Home baseline on current 6-page UI (`192.168.1.50`, Light theme, `Sage` accent):**
  - **PIE ON (solid only):** `57.3 ms` avg (best `57.2 ms`) | `draw 43.5 ms (76%)`, `flush 13.9 ms (24%)` | `blend=10.0 ms` (`solid=2.1 ms` [65/f, 1.58 Mpx], `opa=0.0 ms`, `mask_all=7.9 ms`, `img=0.0 ms`) | `non-blend=33.5 ms`.
  - **PIE OFF:** `59.6 ms` avg (best `59.3 ms`) | `draw 45.7 ms`, `flush 13.9 ms` (`solid=4.2 ms`, `mask_all=7.8 ms`).
  - **Mask bucket split (baseline PIE ON):** `<8 = 0.34 ms` (153/f, 0.007 Mpx) | `8..15 = 1.77 ms` (385/f, 0.044 Mpx) | `16..31 = 0.49 ms` (51/f, 0.015 Mpx) | `>=32 = 5.26 ms` (2,751/f, 0.510 Mpx).

| Variant (`lvgl_pie_blend.h`) | Home Avg / Best | Draw | Solid | `<8 px` | `8..15 px` | `16..31 px` | `>=32 px` | `mask_all` |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| **Baseline** (PIE solid + LVGL mask) | **57.3 ms** (57.2) | 43.5 ms | 2.1 ms | 0.34 ms | 1.77 ms | 0.49 ms | **5.26 ms** | 7.9 ms |
| **v1** (8-px PIE `QACC` mask `w>=16` + IRAM scalar `<16`) | 60.5 ms | — | — | 0.42 ms | 2.15 ms | 0.59 ms | 8.20 ms | — |
| **v2** (QACC-free `0xFF`-burst PIE `w>=32` + LVGL `<32`) | 58.3 ms | — | — | — | — | — | 6.26 ms *(vs 5.23 ms off)* | — |
| **Final kept (PIE ON, post Track A+B)** | **57.4 ms** (57.1) | **43.5 ms** | **2.1 ms** | 0.33 ms | 1.79 ms | 0.50 ms | 5.28 ms | 7.9 ms |
| **Final kept (PIE OFF, same build)** | **59.4 ms** (59.2) | 45.5 ms | 4.2 ms | 0.33 ms | 1.78 ms | 0.49 ms | 5.24 ms | 7.8 ms |

*(Bonus double-draw observation while Nightstand overlay covered Home (`3.17 Mpx` solid): PIE OFF `87.7 ms` [`solid 8.5 ms`] → PIE ON `83.4 ms` [`solid 4.2 ms`, **−4.3 ms**].)*

- **Why masked PIE lost on this UI:**
  - `67%` of masked blend time (`5.26 / 7.9 ms`) is in `w >= 32` across **2,751 `h=1` rounded-corner scanline strips/frame** averaging ~185 px. Head alignment (`0..7 px`), unaligned `m64` mask loads, and per-call setup overhead cost more than the saved stores over ~150 solid interior pixels in fast internal SRAM (`+1.00–2.94 ms` slower than LVGL's scalar `mask32` loop).
  - `22%` (`1.77 / 7.9 ms`) is `w = 8..15` glyphs (`385/f`, ~10×11 px), where anti-aliased edges dominate and LVGL's `-O2` scalar loop wins cleanly (`1.77` vs `2.15 ms`).
- **What was kept in [`esphome/lvgl_pie_blend.h`](../esphome/lvgl_pie_blend.h):**
  - 4× unrolled 128-bit PIE solid fill (`esp.vldbc.16.ip` + `esp.vst.128.ip`, `4.2 → 2.1 ms`).
  - 8-pixel PIE `QACC` RB+G unsigned MAC translucent fill (`fill_opa_pie` for `mask == nullptr && opa < LV_OPA_MAX`), using `esp.srcmb.u16.qacc` shift `5` (`opa_pie=ok` verified within `≤ 1` LSB at boot/toggle via `self_test()`).
  - All `mask != nullptr` calls delegate straight back to LVGL's `lv_draw_sw_blend_color_to_rgb565(dsc)`.
- **Full 6-page sweep (`Benchmark Pages`, PIE ON after Track A+B):** Today **47 ms**, Home **56 ms**, Homelab **49 ms**, Music **33 ms**, Transit **28 ms**, Cameras **30 ms** (native LVGL slides `17 / 17 / 22 / 29 / 30 / 21 fps`; production transitions stay locked at **60.0 fps** via `page_slide.h`).

### 17. Tight LVGL Dirty-Region Invalidations & Partial Redraws (Kept)

Using the `16 s` `Benchmark Dirty Regions` hook in [`esphome/lvgl_bench.h`](../esphome/lvgl_bench.h), live invalidations were audited across transitions and idle windows. On the baseline panel, sliding from **Home → Homelab** triggered **3 full-screen 1280×800 redraws (4.21 Mpx / 419 ms total `refr`)**: (1) `page_slide` offscreen `snap_b` render (`54.0 ms`), (2) `page_slide::poll_timer_cb` invalidating the entire active screen on landing (`58.5 ms`), and (3) `homelab.yaml` `pve_apply` issuing >32 unguarded setter calls in one 16 ms tick—overflowing LVGL's `LV_INV_BUF_SIZE = 32` buffer and promoting the entire refresh to a **1280×800 full redraw (`88.3 ms`)**.

| 16 s Window (`192.168.1.50`) | Before (Track B) | After (Track B) | Delta |
|---|---|---|---|
| **Home → Homelab slide** | `20 f`: **3 full** / 17 partial, **4.21 Mpx** (avg 211 kpx/f), **419 ms** `refr` *(max 88.3 ms / 1.024 Mpx)* | `3 f`: **1 full** / 2 partial, **1.03 Mpx** (avg 344 kpx/f), **61 ms** `refr` | **3 → 1 full**, **−85%** frames, **−75.5%** px, **−85.4%** `refr` ms |
| **Homelab idle** *(captures 15 s poll)* | `2 f`: 0 full / 2 partial, 0.05 Mpx (avg 27 kpx/f), 18 ms `refr` *(missed 15 s poll edge)* | `3 f`: **0 full** / 3 partial, **0.02 Mpx** (avg 8 kpx/f), **13 ms** `refr` | **0 full** through live `pve_apply` poll (**avg 4.3 ms/frame**) |
| **Today idle** | `1 f`: 0 full / 1 partial, 0.07 Mpx (avg 65 kpx/f), 10 ms `refr` | `0 f`: **0 full / 0 partial, 0.00 Mpx, 0 ms `refr`** | Zero spurious redraws |
| **Home idle** | `1 f`: 0 full / 1 partial, 0.02 Mpx (avg 21 kpx/f), 5 ms `refr` | `0 f`: **0 full / 0 partial, 0.00 Mpx, 0 ms `refr`** | Zero spurious redraws |

- **Implemented dirty-region fixes:**
  1. **Post-slide bounding box & content-strip drag render ([`esphome/lvgl_rotation.h`](../esphome/lvgl_rotation.h), [`esphome/page_slide.h`](../esphome/page_slide.h)):** Replaced the boolean `dirty_while_paused` flag with a tight union bounding box (`paused_dirty_area`) so slide landing only calls `lv_inv_area(disp, &dirty)` instead of `lv_obj_invalidate(scr)` (eliminating the `58.5 ms` post-slide full redraw); offscreen `snap_b` drag renders now invalidate only `{0, TOPBAR_W, st.fb_h - 1, st.fb_w - 1}`.
  2. **Per-row partial `esp_cache_msync` on CPU rotation fallback ([`esphome/lvgl_rotation.h`](../esphome/lvgl_rotation.h)):** Small partial bands (`height * 2 < dpi_w && width <= 128`) sync only `[x1, x1 + height)` per touched portrait row instead of full 800-px rows (Homelab partial refreshes averaged **4.3 ms**).
  3. **Change-checked LVGL style & label helpers ([`esphome/panel_label.h`](../esphome/panel_label.h)):** Extended `panel_label` with equality-checked `set_opa`, `set_bg_opa`, `set_border_color`, `set_border_width`, and `lv_color_t` overloads alongside `set_text` / `set_text_color` / `set_bg_color`, then converted high-churn scripts and entity handlers across [`esphome/packages/homelab.yaml`](../esphome/packages/homelab.yaml) (`pve_apply`, `nas_power_refresh`, `nas_shutdown_armed`, 24-bar `ha_rack_power_day` — eliminating the `88.3 ms` `LV_INV_BUF_SIZE=32` overflow), [`tools/ui/gen_home.py`](../tools/ui/gen_home.py), [`tools/ui/gen_rail_page.py`](../tools/ui/gen_rail_page.py), [`esphome/net_panel.h`](../esphome/net_panel.h), and [`esphome/packages/network_settings.yaml`](../esphome/packages/network_settings.yaml).
  4. **Today & Rail payload/section caching ([`esphome/today_page.h`](../esphome/today_page.h), [`esphome/guition-hub.yaml`](../esphome/guition-hub.yaml), [`esphome/packages/ui_theme_shell.yaml`](../esphome/packages/ui_theme_shell.yaml), [`tools/ui/gen_rail_page.py`](../tools/ui/gen_rail_page.py)):** Split `today_page::apply` with per-section FNV-1a hashes (hourly, week, calendar, to-do, notifications) and added `apply_or_defer()` / `flush_pending()` so background `/api/today` polls defer DOM rebuilds while `tile_today` is off-screen; added FNV-1a body hashing, single-pass `border_width`, and guarded `lv_obj_update_layout(rail_due)` in `rail_apply_board`.
  5. **Settings > Advanced 1 Hz loop fix ([`esphome/packages/panel_settings.yaml`](../esphome/packages/panel_settings.yaml)):** Throttled `set_rot_val` (`lvgl_rotation::status()`) updates to switch changes or `>= 10 s` so live band counters no longer re-trigger a 1 Hz redraw of themselves.
  6. **Fixed dynamic label widths (preventing `LV_SIZE_CONTENT` parent/screen relayout cascades):** `topbar_clock` (`72 px`) & `topbar_temp` (`66 px`) in `ui_theme_shell.yaml`, `today_clock` (`310 px`) in `page_0_today.yaml`, `hl_pve_cpu` (`136 px`) in `gen_homelab.py`, `cam_time_pill` (`112 px`) / `cam_time_lbl` (`84 px`) in `page_5_scrypted.yaml`, `music_elapsed_lbl` / `music_duration_lbl` (`56 px`) in `gen_music_page.py`, `clean_countdown_lbl` (`140 px`) in `overlay_clean.yaml`, and `conn_comp_sub` (`height: 24`) in `overlay_connections.yaml`.
  7. **Image & flip-clock guards ([`esphome/guition-hub.yaml`](../esphome/guition-hub.yaml), [`esphome/htc_flip_clock.h`](../esphome/htc_flip_clock.h)):** Gated `radar_img_widget` `lv_image_set_src()` on `radar_changed`, replaced `lv_obj_align` in flip animation ticks with `lv_obj_set_y`, guarded `lv_obj_set_style_radius()`, and early-returned on unchanged `set_light()`.
- **Visual verification:** Live `/screen.jpg` captures inspected on **Home**, **Homelab**, and **Today** showed crisp rendering with zero text clipping or visual artifacts.

## Hardware & Framework Findings (Evaluated & Intentionally Skipped)

- **LVGL `LV_USE_PPA` draw unit:** Disabled in ESPHome and unsuitable for this UI—its `lv_draw_ppa_fill` rejects rounded corners (`radius != 0`) and has an `opa <= LV_OPA_MAX` bug in this LVGL build.
- **LVGL RISC-V Vector (`riscv_v`) & masked PIE SIMD:** ESP32-P4 uses Espressif's proprietary PIE rather than RVV 1.0 (`CONFIG_LV_DRAW_SW_ASM_NONE=y`). Unmasked PIE 128-bit solid fill (#12) and translucent `fill_opa_pie` (#16) were implemented and kept (`4.2 → 2.1 ms` solid on current Home UI), while multiple masked PIE loops regressed (`5.26 → 8.20 ms` in v1 and `6.26 ms` in v2 on `>=32 px` rounded-corner strips) and were dropped.
- **Dual-core LVGL rendering:** Tested via local component and reverted (see #7).
- **L2 cache PSRAM autoload (`Cache_Enable_L2_Cache_Autoload`):** Zero gain on the PPA path and caused a Core 1 panic when toggled from `execute_from_psram` code; reverted (see #11).
- **Dual `2 × 160 KB` / `2 × 120 KB` SRAM ping-pong buffers:** DIRAM fragmentation prevents two contiguous 160 KB blocks (#12), and `2 × 120 KB` regressed from 17-band overhead (#4); reverted.
- **Lowering MIPI-DSI `pclk_frequency`:** Risks panel flicker or blanking outside tested timings for minimal gain; skipped.
- **2-bpp small fonts / trimming LVGL color formats / standardizing corner radii:** Minor savings with visual/regression trade-offs; `bpp: 2` was tested and reverted back to `bpp: 4` (#12).
- **`CONFIG_ESP_HOSTED_HOST_CP_RESET_STRATEGY_ONLY_IF_NECESSARY`:** Breaks ESP32-C6 Wi-Fi bringup after P4 soft/OTA reboots without custom slave-parking firmware and RTC handover notes; reverted to `ALWAYS` (#15).

---

## Remaining Opportunities

- **Full-screen live camera expand:** Tapping the `480×640` live camera feed on the Cameras page to expand full-screen.
- **Voice Assist timers & chime:** Top-bar countdown pill for active Home Assistant timers with an ES8311 chime and Dismiss action.

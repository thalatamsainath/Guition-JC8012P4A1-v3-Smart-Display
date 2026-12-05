<!-- Draft for https://github.com/esphome/esphome/issues/new?template=bug_report.yml
     Title: -->
# [lvgl] ESP32-P4: PPA rotation blocks the loop task forever, task watchdog resets the device

### The problem

On an ESP32-P4 with LVGL `rotation: 90`, the device occasionally freezes completely and is reset by the task
watchdog a few seconds later. On my dashboard it is very reproducible: pressing a large (128 px) round button
froze the device within 1–4 presses, every time.

The loop task is not spinning, it is **blocked**: the task watchdog dump shows both CPUs idle. A backtrace read
from the blocked `loopTask`'s saved stack frame shows it waiting forever inside the PPA rotation that
`LvglComponent` uses for software rotation on P4 (added in #15453):

```
refr_invalid_areas          (lvgl/src/core/lv_refr.c:844)
 -> call_flush_cb           (lvgl/src/core/lv_refr.c:1481)
 -> esphome::lvgl::LvglComponent::flush_cb_
 -> esphome::lvgl::LvglComponent::draw_buffer_
 -> esphome::lvgl::LvglComponent::ppa_rotate_
 -> ppa_do_scale_rotate_mirror  (esp_driver_ppa/src/ppa_srm.c:335)
 -> ppa_do_operation            (esp_driver_ppa/src/ppa_core.c:496)
 -> xQueueSemaphoreTake         (FreeRTOS queue.c:1727)   <- never returns
```

`ppa_core.c:496` (ESP-IDF 5.5.6) is the engine acquisition, not the completion wait:

```c
TickType_t ticks_to_wait = (mode == PPA_TRANS_MODE_NON_BLOCKING) ? 0 : portMAX_DELAY;
if (xSemaphoreTake(ppa_engine_base->sem, ticks_to_wait) == pdTRUE) {
```

`ppa_rotate_()` submits with `PPA_TRANS_MODE_BLOCKING`, so this waits with `portMAX_DELAY`. LVGL is the only
PPA client in the firmware (one client, `PPA_OPERATION_SRM`, `max_pending_trans_num = 1`, nothing else calls
`ppa_*`), so the engine was left held by one of LVGL's own earlier rotations. That previous blocking call had
already returned to ESPHome. The underlying cause therefore looks like an ESP-IDF PPA driver issue or a lost
completion interrupt. But because ESPHome waits without a timeout and has no fallback, a single stuck PPA
operation turns into a frozen UI and a watchdog reset.

`ppa_rotate_()` is unchanged on `dev`.

**Workaround / evidence that this is the cause:** releasing ESPHome's PPA client at boot makes `draw_buffer_()`
take its existing software rotation path (`ppa_client_ == nullptr`). With that single change, the same press
sequence ran 18/18 presses with no freeze and no task-watchdog events on the serial console (previously: frozen
within 1–4 presses). The device has been stable since.

```cpp
// on_boot (priority -100), after LVGL setup. ppa_client_ reached via the explicit-instantiation access idiom.
auto &client = lv->*member(PpaClientTag{});
if (client != nullptr) { ppa_unregister_client(client); client = nullptr; }
```

**Update:** the dashboard now uses the PPA again through its own flush callback: jobs submitted with
`PPA_TRANS_MODE_NON_BLOCKING`, completion signalled from `on_trans_done`, a 25 ms bounded wait, a CPU rotation
fallback that doesn't use DMA2D, and some band geometries kept off the PPA as a precaution. It has run without a
freeze or a single timeout so far (several hours of normal use plus repeated presses of the button that used to
freeze it within 1–4 presses). That supports the fix suggested below; it doesn't pin down the root cause.

**Suggested fix:** don't let a stuck PPA operation block the loop forever. For example, submit the SRM job
non-blocking (or call with a bounded wait) and fall back to the software rotation on timeout. Optionally, add a
config option to disable PPA rotation. The software fallback already exists in `draw_buffer_()`.

**Minimal reproduction:** I could not trigger it with a stripped-down config on the same board (stock 2026.11.1).
A 128 px button whose pressed state was toggled every 300 ms ran 565 toggles without freezing. Adding a
480×640 JPEG `online_image` re-downloaded every 3 s ran 662 toggles and 74 downloads without freezing. The full
dashboard (tileview with 5 pages, ~60 widgets, top-layer overlays, online images, Home Assistant traffic over
ESP-Hosted SDIO Wi-Fi) froze within 1–4 presses every time. So it seems to need additional load or specific
flush areas. I'm happy to run debug builds.

### Which version of ESPHome has the issue?

2026.11.1 (also checked: `ppa_rotate_()` identical on `dev`). ESP-IDF 5.5.6.

### What type of installation are you using?

pip (CLI)

### What platform are you using?

ESP32-IDF (ESP32-P4)

### Board

Guition JC8012P4A1 v3: ESP32-P4 rev3.2, 10.1" 800x1280 MIPI-DSI (`mipi_dsi`, model `JC8012P4A1-V2`), 32 MB
PSRAM (hex, 200 MHz), ESP32-C6 Wi-Fi via `esp32_hosted` (SDIO).

### Component causing the issue

lvgl

### YAML Config

```yaml
esp32:
  board: esp32-p4_r3
  variant: esp32p4
  cpu_frequency: 360MHz
  flash_size: 16MB
  framework:
    type: esp-idf

psram:
  mode: hex
  speed: 200MHz

display:
  - platform: mipi_dsi
    id: main_display
    model: JC8012P4A1-V2
    reset_pin: GPIO27
    auto_clear_enabled: false
    update_interval: never

lvgl:
  displays:
    - main_display
  touchscreens:
    - main_touch
  rotation: 90
  color_depth: 16
  buffer_size: 25%
  # ... tileview with 5 pages; the freezing button:
  #   - button: {width: 128, height: 128, radius: 64, bg_color: 0xFFB7B2, pressed: {bg_color: 0xF7A49E}}
```

The full configuration is a few hundred lines and I can share it if useful. The stripped-down config that did
**not** reproduce is attached as `repro.yaml`.

### Anything in the logs that might be useful for us?

Serial (USB) at the moment of the freeze:

```
E (36727) task_wdt: Task watchdog got triggered. The following tasks/users did not reset the watchdog in time:
E (36727) task_wdt:  - loopTask (CPU 1)
E (36727) task_wdt: Tasks currently running:
E (36727) task_wdt: CPU 0: IDLE0
E (36727) task_wdt: CPU 1: IDLE1
E (36727) task_wdt: Aborting.
```

ESPHome's crash handler on the next boot only records the idle core:

```
[E][esp32.crash]: Reason: Task wdt
[E][esp32.crash]: Crashed core: 1
[E][esp32.crash]: PC: 0x4FF23140 (esp_cpu_wait_for_intr, cpu.c:64)
[E][esp32.crash]: BT2: 0x401489B0 (prvIdleTask)
```

Backtrace of the blocked `loopTask`, read from its saved RISC-V frame (MEPC, RA, then a stack scan for code
addresses) by a small watchdog task, then decoded with `riscv32-esp-elf-addr2line` against the matching ELF:

```
0x4FF28C9C vPortClearInterruptMaskFromISR / vPortExitCriticalMultiCore  port.c:516
0x4014DA96 xQueueSemaphoreTake                                           queue.c:1727
0x400CDBF4 ppa_do_operation                                              ppa_core.c:496
0x400CED7E ppa_do_scale_rotate_mirror                                    ppa_srm.c:335
0x4003A188 esphome::lvgl::LvglComponent::ppa_rotate_(...)
0x4003A328 esphome::lvgl::LvglComponent::draw_buffer_(lv_area_t const*, unsigned short*)
0x4003A40C esphome::lvgl::LvglComponent::flush_cb_(_lv_display_t*, lv_area_t const*, unsigned char*)
0x400AD806 call_flush_cb                                                 lv_refr.c:1481
0x400AEB34 refr_invalid_areas                                            lv_refr.c:844
```

(Unresolved stack-scan addresses in 0x4FF3xxxx/0x4FF4xxxx omitted; they're data/stack pointers.)

### Additional information

- Ruled out on the way: the `mipi_dsi` DMA2D path (freeze persisted with `use_dma2d = false`), album-art JPEG
  decoding, Home Assistant actions, and LVGL's own logging (LVGL logs nothing before the hang).
- Separate, smaller finding in `mipi_dsi`: `MipiDsi::write_to_display_()` calls
  `xSemaphoreTake(io_lock_, portMAX_DELAY)` even when `esp_lcd_panel_draw_bitmap()` returned an error and started
  no transfer, which would also block forever. It was not the cause here; I'll file that separately if useful.

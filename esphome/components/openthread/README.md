# openthread (ESPHome external component)

A copy of ESPHome's `openthread` component, extended for this panel:

- `radio: esp32_hosted`: the onboard ESP32-C6 is the 802.15.4 radio (an OpenThread RCP), reached over the
  existing ESP-Hosted SDIO link instead of a native radio.
- A runtime switch for border routing, so the panel can run as a plain router or a border router.

Loaded by `packages/thread_router.yaml` as a local external component. It is only used when Thread is enabled
(see `docs/thread.md`).

Upstream: https://github.com/esphome/esphome/tree/dev/esphome/components/openthread. ESPHome's licensing
applies to these files (C/C++: GPL-3.0, Python: MIT); see `NOTICE` at the repository root.

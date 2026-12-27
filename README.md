# winject-radio-esp32c6

**winject radio** firmware for the **ESP32-C6** as the radio coprocessor of an **ESP32-P4** board (first target: Waveshare ESP32-P4-WIFI6-DEV-KIT, C6 on SDIO). The C6 does raw 802.11 inject and promiscuous receive; the m-plane and d-plane run over SDIO to the P4 instead of UDP over Ethernet. Built with native **ESP-IDF v5.5**.

The m-plane commands and the d-plane datagrams are the same as in [winject-radio-esp32](https://github.com/winject-wireless/winject-radio-esp32) ([m-plane](https://github.com/winject-wireless/winject-radio-esp32/blob/main/docs/mplane.md), [radio architecture](https://github.com/winject-wireless/winject-radio-esp32/blob/main/docs/winject.md)). SDIO adds only a 4-byte header that says which plane a message belongs to and how long it is: [docs/sdio-link.md](docs/sdio-link.md).

```
 winject-manager ──UDP 22 / 9000──▶ P4 proxy ──SDIO (plane + len header)──▶ C6: m-plane, wifi_tx ─▶ air
 (winject-l3)    ◀─────────────────  (lwIP)  ◀──────────────────────────────  C6: wifi_rx         ◀─ air
```

On the P4, a proxy ([winject-radio-esp32-sdio-proxy](https://github.com/winject-wireless/winject-radio-esp32-sdio-proxy)) exposes the radio's usual UDP ports (m-plane 22, d-plane 9000), so **winject-manager** talks to it exactly as it does to an Ethernet radio. This repo holds the C6 firmware and the SDIO wire format (`sdio_msg`), which the proxy fetches from here.

The C6 runs no IP stack: lwIP over SDIO cost about 13–14% of its single 160 MHz core per 1000 packets/s on the bench, the raw SDIO link about 3%.

## Status

Working end to end on the bench (2026-10-15): winject-manager drives the C6 radio through the P4 at 192.168.253.x like an Ethernet radio (version check, `radio_caps_info`, `radio_tx`, domain filter, `save`), with iperf traffic both ways against an RTL8811AU radio (`winject-radio-realtek`):

| iperf UDP, 1400 B, OFDM_24M, ch 1 | C6 injects (A→B) | C6 receives (B→A) |
|---|---|---|
| 5 Mbit/s | 0.55% loss | 0.18% |
| 10 Mbit/s | 0.44% (3.2% in another run) | 0.12–0.15% |
| 15 Mbit/s | 0.88% | 0.20% |

In the 10 + 15 Mbit/s run the C6 dropped 1 of 28,095 inject frames (`dropped_tx_queue`) and forwarded every received frame; the rest of the loss is on air.

Open issues are tracked in [docs/open-issues.md](docs/open-issues.md). Known limits (see [docs/sdio-link.md](docs/sdio-link.md#bus)):
- Inject over SDIO reaches the channel limit at OFDM_54M: 3000 frames/s (33.6 Mbit/s) with 0.4% inject-queue drops and 0.7% air loss to the 8811AU.
- The P4 re-establishes the link when the C6 reboots (m-plane `reset`, crash); a silent C6 is reset only after 30 s.
- Firmware update through the P4 over udp_ota (UDP 3232, the proxy's `tools/udp_ota.py`): the P4's own app, and the C6 (staged on the P4, then written over SDIO; a 957 KB image took 3–6 s over SDIO when measured through the former HTTP path). There is no HTTP server any more.

## Layout

```
docs/sdio-link.md                 SDIO message format, bring-up, P4 proxy behaviour, measurements
components/sdio_msg/              Message encode/parse, shared by both chips (no IDF dependencies)
components/sdio_link_slave/       C6: SDIO slave link
c6/                               C6 radio firmware (radio, m-plane, settings from winject-radio-esp32)
test/host/                        Host unit tests for sdio_msg
test/winject_host/                Host unit tests carried over from winject-radio-esp32 (GoogleTest)
```

## Build and flash

Native ESP-IDF v5.5 (`. ~/esp/esp-idf-v5.5.5/export.sh`). Normal updates go over SDIO (`udp_ota.py <P4 IP>:3232 flash-c6`); a UART flash needs the C6's UART0 and boot strap, which each board wires differently:

| Board | C6 `U0RXD` / `U0TXD` | C6 `GPIO9` (boot) | UART flash |
|---|---|---|---|
| Waveshare ESP32-P4-WIFI6-DEV-KIT (rover) | P4 GPIO33 / GPIO32 | P4 GPIO22 | gnd-esp32p4's `tools/c6-uart-bridge`, Waveshare build (`sdkconfig.defaults.waveshare`), on the board's USB-UART |
| Guition JC-ESP32P4-M3-DEV (ground) | P4 GPIO32 / GPIO33 (JP1 20 / 22) | P4 GPIO45 (JP1 24) | gnd-esp32p4's `tools/c6-uart-bridge` on the CH340 port |

With the bridge on the P4, the C6 is in its ROM downloader on `<C6 UART>` = the P4's USB-UART at 115200.

```bash
# C6: enter the ROM downloader with `udp_ota.py <P4 IP>:3232 c6-download` (the P4
# holds the C6's GPIO9 strap low; works with no bootable image) or by sending "dl" on
# its UART (running firmware only), then
cd c6 && idf.py build && cd build && \
  python -m esptool --chip esp32c6 -p <C6 UART> --before no_reset --after no_reset write_flash @flash_args
# and boot it: udp_ota.py <P4 IP>:3232 c6-reset
```

The P4 side (proxy image, or an app that includes it such as rov-esp32p4) is built from [winject-radio-esp32-sdio-proxy](https://github.com/winject-wireless/winject-radio-esp32-sdio-proxy).

After that, update both over udp_ota through the P4 (`tools/udp_ota.py` in winject-radio-esp32-sdio-proxy, Python stdlib only); each keeps its previous image until the new one proves itself:

```bash
udp_ota.py <P4 IP>:3232 flash-c6 c6/build/winject-esp32c6.bin   # C6: staged on the P4, written over SDIO, kept once it answers the P4
udp_ota.py <P4 IP>:3232 flash winject-p4-proxy.bin --reboot     # P4: kept once reached over the network
udp_ota.py <P4 IP>:3232 status                                  # P4 image, c6=writing/ok/failed, link state
```

The same works over the air on a rover (rov-esp32p4), through the ground's UDP 2430.

Flash the C6 over its UART only while the P4 runs a firmware with the 30 s quiet window (any build from 71eb94a on): older ones reset a silent C6 mid-flash.

The P4 resets the C6 at boot, gets an address by DHCP (hostname `winject-esp32c6`, printed as `WINJECT_P4_IP ip=…`) and serves the radio on UDP 22 / 9000 of that address. Point winject-manager at it like an ESP32 radio (`winject.device = <P4 IP>`, `console = 22`, `dplane_port = 9000`, `radio_fcs = signal`). The P4 prints proxy and link counters every 10 s (`WINJECT_P4_STATS`).

## Differences from winject-radio-esp32

| Topic | C6 radio |
|---|---|
| Host link | SDIO to the P4 (20 MHz, 4-bit); the P4 proxy owns the IP address and UDP ports |
| Version | `v1.0.x`: same manager ↔ radio protocol (1.0) |
| `network` | Set replies `NOK ENOTSUP`; the stored values are still carried in slots |
| `test_ether_*` | `NOK ENOTSUP` |
| Firmware update | udp_ota on the P4 (UDP 3232: `flash-c6`, `flash`), two slots + rollback on both chips; `c6-download` (P4 holds GPIO9 low) or UART `dl`, then esptool, for the first flash. `reset mode=OTA` boots with the radio off |
| Cores | One core: WiFi driver (23) > `wifi_tx` (20) > SDIO receive (19) > d-plane forward (17) > m-plane (5) |
| CCA | On by default (`config_types.h`) and must stay on: listen-before-talk is a regulatory requirement. On this chip `cca=0` also stops reception (measured 2026-10-27: the rover received no frames with it off), so never set `radio.cca = 0` or `radio_tx cca=0` |
| TX power | `tx_power` is dBm at the antenna connector (−30..30 accepted). The C6's driver value is not dBm (about 2 dB per 4 units, different per rate group), so each group has a calibration curve (`radio/tx_power_map.h`); the radio applies the nearest level it can and reports it as `tx_power_applied=` on the `radio_tx` line. Driver values above the API's 84 (up to 88) are set through libphy/libpp internals; 96 and above stop all TX |
| `radio_tx_cal\|rtc` | Per-board calibration, kept in NVS (`txcal`, not in the slots): no arguments lists the curves (`dsss`, `cck`, `ofdm_low`, `ofdm`, `ofdm_64qam`); `group=<g> points=<drv:dBm,...>` (≤ 12 points), `group=<g> scale=<dB/dB> offset=<dBm>` (a line) or `[group=<g>] reset=true` |
| `radio_tx_edca\|rte` | Channel access of injected frames. The driver sends every raw frame as WMM voice: after the medium goes idle it waits SIFS + 2 slots + a random 0–3 slots, so two C6s waiting for the same frame to end pick the same slot 1 time in 4 and collide, CCA or not. `aifsn=<2-15>` and `cwmin=<3\|7\|15\|…\|1023>` change that; `aifsn=6` on one end puts its slots after the other end's 0–3 (about 80 µs per CCK frame; bench 2026-12-27, ch 14 CCK_11M_L, 125 extra uplink frames/s: video air loss 3.9 → 0.2 %, uplink 12.3 → 0.6 %). Set it on one end only: that end then yields to the other. With the peer filling the air (9 Mbit/s offered at CCK_11M_L) it got 115 of 500 frames/s out instead of 233; at 3 and 5 Mbit/s it delivered about 13 % more than with the defaults. `cca_reg=<0\|1>` is a diagnostic: the value written to the MAC's CCA field while CCA is on (1 so far, the driver itself uses 0); `cca_reg_now` is read from the chip. No arguments: show; `reset=true`: defaults. `aifsn` and `cwmin` are kept per board in NVS (`txedca`, not in the slots); `cca_reg` is not saved. Uses the undocumented libpp symbol `ic_set_ac_param` (IDF 5.5.5). From the L3 console: `rmp rte aifsn=6` |
| Calibration caveats | Defaults measured on the rover C6 (2026-11-04) with the `low88` PHY init data in the `phy_init` partition (lower-rate targets 0x58), which the default build does not flash yet. The C6's output also moves by 3–5 dB between states lasting minutes (higher after boot), so expect about ±2.5 dB |
| Rate setting | The C6 driver ignores `esp_wifi_config_80211_tx_rate` (returns OK, rate unchanged); the firmware uses `esp_wifi_config_80211_tx` (phy mode + rate), which applies while running |
| A-MPDU | The C6's rx_ctrl has no A-MPDU fields, so multi-subframe A-MPDUs are not dropped (winject never sends them) |
| LEDs | None (the WT32 LED pins are the C6's UART) |
| TX pacing | The Ethernet radio's constants (in-flight cap 4, bursts of 8): they do not limit rate here (3000+ frames/s at OFDM_54M) |
| Diagnostics | UART `mon 1`: inject-path rates (`in`, `air`, `submit`, `nomem`, `slotwait`, `dropq`), queue, in-flight, heap, per-task CPU once a second |
| `test_tx_drop\|ttd`, `test_tx_drop_stat\|ttds` | TX-side packet dropper for loss tests: `burst_size_low=` / `burst_size_high=` (1–1000, default 1 / low) pick a random run length per drop; `fixed_drop_rate=` drops that many pkt/s, runs kept within the range; `max_rate=` passes at most that many pkt/s, dropping at least a burst at a time (heavy overload chains bursts). Light traffic caps `fixed_drop_rate` (one frame passes between bursts); neither rate catches up after a pause over 100 ms; `max_rate` starts with one frame and lets up to `burst_size_high` frames (or 100 ms of the rate) through after idle. Each command replaces all settings; no rate = off, and burst sizes without a rate are rejected; never saved. `test_wifi_tx` counts frames the dropper took as sent. Applies to every injected frame, including ones a remote m-plane depends on. Stats: `passed`, `dropped_fixed`, `dropped_rate`, `bursts` (`clear=true`) |
| `test_sdio\|tsd`, `test_sdio_stat\|tsds` | SDIO link test against the P4 proxy: capacity per direction, CPU on both chips, memory-bus contention, P4 AXI port load where the P4 has the monitor ([docs/sdio-link.md](docs/sdio-link.md#test-plane)) |

## Host unit tests

```bash
cmake -S test/host -B build_host_test && cmake --build build_host_test && ctest --test-dir build_host_test
cmake -S test/winject_host -B build_winject_host_test && cmake --build build_winject_host_test && ctest --test-dir build_winject_host_test
```

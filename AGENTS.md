# AGENTS.md

Hardware project: battery-powered single-station ESP32 internet radio (WeMos Lolin32 Lite + MAX98357A I2S amp). The only "code" is ESP32 firmware; there is no CI, no host-side test suite, and no linter. Verification means compiling the firmware.

## Dual firmware trees — keep in sync

The same firmware exists in two places and changes must be mirrored to both:

| Arduino IDE (`Firmware/Arduino/MWR/`) | PlatformIO (`Firmware/PlatformIO/MWR/`) |
| --- | --- |
| `MWR.ino` | `src/MWR.cpp` |
| `mwr_radio.{h,cpp}`, `mwr_config.{h,cpp}` | `lib/mwr_radio/`, `lib/mwr_config/` |
| `data/` (SPIFFS) | `data/` (SPIFFS) |

Functionally they must stay equivalent, **but the two toolchains are different and use different WiFi event APIs**:

- Arduino tree: README pins IDE 1.8.16 + ESP32 core 1.0.6 + ESP32-audioI2S 2.0.6 → `SYSTEM_EVENT_STA_DISCONNECTED`, handler reads `info.disconnected.reason`.
- PlatformIO tree: `platform = espressif32@7.1.3` (arduino-esp32 4.20017, ESP-IDF 4.4.7; legacy I2S driver) + audioI2S `#2.0.6` → `ARDUINO_EVENT_WIFI_STA_DISCONNECTED`, handler reads `info.wifi_sta_disconnected.reason`, and `getParam()` returns `const AsyncWebParameter*`.
- **Both pins are load-bearing — do not let them float.** Platform 8.x (core 4.3xxx / IDF 5) reboots every 1-2 minutes while streaming: heap corruption detected in the WiFi TX path (`ppTask` → `ppProcTxDone` → `free` → TLSF `block_merge_prev` assert), same signature as esp-idf#12307 / IDFGH-11138; its prebuilt libs leave no sdkconfig to tune. Its I2S headers also use the new `i2s_channel_*` API that 2.0.6 cannot use, while platform 7.1.3's core lacks that API — so 3.x audioI2S only compiles on 8.x, and 2.0.6 only on 7.1.3. audioI2S ≥3.3 additionally OOMs the no-PSRAM classic ESP32 (3.3.0 dropped the RAM fallback in `AudioBuffer::init()`; 3.4+/4.x default to a ~704KB buffer). Note: the 2.0.6 tag's `library.properties` still reports `version=2.0.0` — PlatformIO shows that stale version, which is expected.

When changing firmware behavior, mirror the logic to both trees but keep each tree's toolchain-specific API. The PlatformIO tree must compile (`pio run` + `pio run -t buildfs`) — it was the only verifiable build. `pio` lives in `~/.platformio/penv/bin/`.

## Building

PlatformIO (preferred, run from `Firmware/PlatformIO/MWR`):

- `pio run` — compile (env `lolin32_lite`; `lib_deps` pull ESP32-audioI2S and ESPAsyncWebServer from GitHub URLs, so network access is needed on first build)
- `pio run -t buildfs` — build the SPIFFS image without flashing
- `pio run -t upload` — flash firmware
- `pio run -t uploadfs` — flash the `data/` SPIFFS files

`platformio.ini` sets `board_build.partitions = huge_app.csv` (3 MB app + 896 KB SPIFFS); the default 1.25 MB app partition is too small for this firmware on core 3.x.

Arduino IDE: README pins the toolchain to IDE 1.8.16 + ESP32 core 1.0.6 (ESPAsyncWebServer breaks under 2.x, which also lacks a SPIFFS upload tool; the `data/` SPIFFS is flashed with the arduino-esp32fs plugin, not the regular upload).

## Firmware behavior

- Pin map lives at the top of `MWR.cpp` / `MWR.ino` (I2S 27/26/25, gain 14, shutdown 12, LEDs 5/18, volume pot 34, mode pins 13/15, battery sense 33).
- Boot mode: pin 15 shorted to pin 13 (jumper) → config mode; otherwise radio mode.
- The web config page (SPIFFS `index.html`, prefilled from on-disk values) is served in **both** modes: config mode via the AP (`MWR-WIFI-SETUP`, 192.168.4.1) and radio mode on the device's LAN IP (`mConfig.startServer()` is called from both paths). Saving the form writes config back to SPIFFS and reboots; leaving the password blank keeps the current one.
- `GET /station?i=N` sets the active stream to the Nth line of `stations.txt` and hot-swaps it while playing (via the `applyStation` callback set in `MWR.cpp`/`MWR.ino`) — no reboot.
- Radio mode: connects to WiFi using SPIFFS text files and streams the URL from `url.txt` over I2S.
- **Audio RAM budget is tight.** audioI2S 2.0.6 allocates its input buffer (8KB) and I2S DMA buffers from internal RAM by default; `MWRadio::init()` does no buffer sizing. While playing a 320kbps stream the device settles at ~112-115KB free heap / ~61-65KB largest block. Do not raise any library buffer without re-checking decoder init and the `Mem:` line on serial.
- The 2.0.6 library has no log callbacks (its `log_i`/`log_e` are compiled out at the default log level), so the library is silent on Serial — do not add an `audio_info()` override expecting output. `diagnoseStream()` (boot: DNS/TCP/TLS per layer; TLS is skipped for http streams) and the periodic `Mem: free / largest` line in `loop()` are the intentional diagnostics — keep them.
- **Volume knob (pin 34) at minimum is a "charge-only" mode on V1 hardware** (battery is behind a mechanical switch): `loop()` only calls `mRadio.play()` when `getVolume() > 1`. A raw reading of 0 means the knob is fully down and no audio will play even if the stream is connected.
- WiFi failover: if the station link fails at boot after `WIFI_CONNECT_TIMEOUT_MS` (30 s) or stays down longer than `WIFI_FAILOVER_MS` (5 min) at runtime, the device drops into config mode via `enterConfigMode()`. A saved config reboots the device back to radio mode.
- `data/` files (`host.txt`, `ssid.txt`, `pass.txt`, `url.txt`, `stations.txt` — saved streams, one per line — `index.html`, `styles.css`) are the on-device configuration; edits to them require `uploadfs` to reach hardware.
- Battery monitoring runs as a separate FreeRTOS task; it deep-sleeps the device at ≤3.1 V.

## Non-code directories

`CAD/` (STEP/STL enclosure), `Schematics/`, `Documentation/` (PDFs), `_github/` (README images). Not build inputs.

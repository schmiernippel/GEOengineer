# GEOengineer — Flipper Zero (RogueMaster 420)

**GEOengineer** is a Flipper Zero Sub-GHz weather station signal editor and transmitter supporting **29 protocols** — built on the `RogueMaster/flipperzero-firmware-wPlugins` (branch `420`) `weather_station` foundation with an added `Nexus-T` encoder ported from `rtl_433` (`nexus.c`).

> *And yes, the name is a tongue-in-cheek nod to "geoengineering" — because if you can't control the real weather, you might as well spoof a thermometer on your own desk.*

## What It Does
- **Dynamic protocol-aware editor:** Automatically shows only the fields supported by the selected sensor protocol:
  - **Temperature** (`-999.0` to `+999.0 °C`, Left/Right in `0.5 °C` steps or press **OK** for exact input)
  - **Humidity** (`0–100%`)
  - **Wind speed** (raw `0–255`, shown in `km/h` or `m/s`) & **Wind direction** (16-point compass)
  - **Rain** (tips `0–16383`, shown in `mm`)
  - **Msg Type** (`Acurite 5n1`: `0x38` T/H/W or `0x31` W/D/R; `LaCrosse_TX`: `0x00` Temp or `0x0E` Hum)
  - **Channel**, **Sensor ID** (decimal or `0xHEX` via **OK**), **Battery** (`OK` / `LOW`), and **Button** flag
- **Frequency selector:** All 16 standard Flipper Sub-GHz presets (`300.00` – `925.00 MHz`, default `433.92 MHz`), or press **OK** to enter any custom frequency in MHz or Hz. *(Note: some bands may be blocked by your Flipper firmware's regional lock.)*
- **Adjustable repeats:** `1×` to `12×` frame repetitions per burst (default `8×` for reliable decoding across receivers).
- **Auto-interval transmit:** Send a single burst (`Off`) or repeat automatically every `5 s`, `10 s`, `15 s`, `30 s`, `1 min`, `2 min`, `5 min`, `10 min`, `15 min`, `30 min`, `1 h`, or any custom duration (`0–86400 s` via **OK**).
- **Internal & External CC1101 support:** Select **Radio** (`Auto`, `Ext`, or `Int`). `Auto` detects a connected external CC1101 (with automatic 5V OTG power management), falls back cleanly to internal if none is attached, and shows **`[EXT]`** or **`[INT]`** clearly on screen while transmitting and during interval countdowns.

## How It Works
1. Pick a protocol and adjust the sensor values, frequency, repeats, optional transmit interval, and radio (`Auto` / `Ext` / `Int`) directly on the Flipper Zero.
2. Select **`>> Send <<`** to encode the packet with valid checksums/CRC/parity bits (matching the real wire format for each protocol) into an OOK pulse buffer.
3. The app automatically initializes the chosen CC1101 transceiver via the RogueMaster 420 `subghz_devices_*` API (powering 5V OTG safely when needed for external modules) and displays **`[EXT]`** or **`[INT]`**.
4. When an interval is active, a periodic `FuriTimer` manages scheduling: the first burst fires immediately, the CC1101 goes cleanly to sleep between bursts with a live countdown on screen, overlapping bursts are prevented, and pressing **Back** stops the timer, radio, and OTG power immediately.

## Supported Protocols (29)
28 protocols from RogueMaster 420 `weather_station` + **Nexus-T** ported from `rtl_433` (`nexus.c`):

| # | Protocol | # | Protocol |
|---|----------|---|----------|
| 1 | inFactory-TH | 16 | Auriol HG06061 |
| 2 | ThermoPRO-TX4 | 17 | Auriol HG02832 |
| 3 | Nexus-TH | 18 | Oregon-v1 |
| 4 | GT-WT02 | 19 | TX8300 |
| 5 | GT-WT03 | 20 | Wendox W6726 |
| 6 | Acurite-606TX | 21 | Auriol AHFL |
| 7 | Acurite-609TXC | 22 | Kedsum-TH |
| 8 | Acurite-986 | 23 | EMOS E601x |
| 9 | Bresser-3CH | 24 | Acurite 5n1 |
| 10 | LaCrosse_TX | 25 | Vauno-EN8822C |
| 11 | TX141THBv2 | 26 | BL999 |
| 12 | Oregon2 | 27 | Solight TE44 |
| 13 | Oregon3 | 28 | Xmart SWS-S003 |
| 14 | Acurite 592TXR | 29 | Nexus-T *(temp-only, `rtl_433`)* |
| 15 | Ambient_Weather | | |

*Note: Some sensors are known by a slightly different name in `rtl_433` (for example, `ThermoPRO-TX4` often decodes as `Prologue-TH`).*

## Included files
- `application.fam` — Original manifest (`name="GEOengineer"`, `stack_size=4 * 1024`, `fap_icon="weather_station_10px.png"`)
- `weather_station_10px.png` — Original 10×10 icon from RogueMaster 420
- `helpers/ws_tx_encoder.{h,c}` — All 29 encoders + checksum verification + pulse builder + per-protocol ID/channel limits (`gcc -std=c11 -Wall -Wextra -Werror`)
- `scenes/weather_station_scene_edit.c` — Dynamic protocol-aware on-device editor (Temp/Humidity/Wind/Wind Dir/Rain/Msg Type/Channel/ID/Battery/Button/Frequency/Repeats/Interval/Radio)
- `scenes/weather_station_scene_tx.c` — Real RogueMaster 420 `subghz_devices_*` async TX scene with internal/external CC1101 selection (`[EXT]`/`[INT]` display badge, safe 5V OTG power), auto-repeat interval (`FuriTimer`, CC1101 sleep between bursts, live countdown, Back stops cleanly)
- `tests/host_test_encoders.c` — Self-test across all 29 protocols (incl. Nexus-T, Acurite 5n1 `0x31`/`0x38`, EMOS wind/dir/batt, LaCrosse parity, -999/999 °C clamps)
- `.github/workflows/build-fap.yml` — Automatically builds the compiled `weather_station.fap` on GitHub Actions

## Why is there no prebuilt .fap in the browser?
This build environment does not include the ARM cross-compiler (`arm-none-eabi-gcc` / `ufbt`). Instead of shipping a fake binary, you get:
1. Ready-to-use Flipper `.sub` files directly from the **Signal Editor**
2. This verified C project ZIP for one-click builds via GitHub Actions (`ufbt`) or local compile

## Disclaimer
Intended for educational use, testing your own weather stations, and debugging `rtl_433` setups. Always comply with local RF regulations and duty-cycle limits.

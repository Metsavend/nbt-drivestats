# NBT-DriveStats

[![Website](https://img.shields.io/badge/Website-nbt.metsavend.ee-1c69d4?style=for-the-badge&logo=googlechrome&logoColor=white)](https://nbt.metsavend.ee)
[![Buy Me a Coffee](https://img.shields.io/badge/Support-Buy%20Me%20a%20Coffee-ff7a18?style=for-the-badge&logo=paypal&logoColor=white)](https://paypal.me/RainerTok)

> **Website, Guides & BMW NBT Manager (Android APK):** **[https://nbt.metsavend.ee](https://nbt.metsavend.ee)**

![NBT-DriveStats Live on BMW F11 NBT](docs/drivestats-showcase.jpg)

Standalone **BMW NBT (iDrive 4, QNX 6.5.0 x86)** native iDrive app under **Vehicle information** providing live telemetry, BMW Car X-Ray with **xDrive torque**, **50 auto-detected BMW F-Series ECU profiles**, Fuel History, Engine & DPF monitoring + regeneration request, 200 ms Boost Gauges / M-Grid / Trace, Performance Timer, Injectors, Battery & IBS, and **26-ECU Fault Diagnostics** with a 197,884-record BMW DTC dictionary.

> **100% OBD-Free Native MOST Diagnostics:** CarDataService (CDS) telemetry and multi-ECU UDS diagnostics run directly over the head unit's internal BMW MOST bus (`06/F0/050`) — no OBD dongle, ENET cable, PC, or external database required during driving.

---

## Key Features (`v0.5.4` / R5.4)

### 1. BMW Car X-Ray & Live xDrive (VTG) Torque
- Full-screen vehicle X-Ray overview showing live coolant, engine oil, gearbox oil, boost, RPM / DPF soot, and battery telemetry.
- **xDrive Transfer Case Tile (`0x19`):** Auto-detects the transfer case controller (`LMV_01`, `LMV_F45`, `LMV_G11`, `LMV_G70`, `LMV_U06`) when X-Ray opens and displays live front-axle torque in **Nm** and **`% OF REQ`** every `500 ms`. Automatically hidden on RWD cars or unrecognized controllers.

| Controller | `F150` ID (`0x19`) | Torque DIDs | Display |
|---|---|---|---|
| `LMV_01` | `0F1480` | `4003`, `4002` | Actual front-axle Nm + `% OF REQ` |
| `LMV_F45` | `0F2190` | `401D`, `DB31` (`401F`/`4020`) | Estimated Nm + `% OF REQ` |
| `LMV_G11` | `0F2180` | `DB32` | Actual front-axle Nm + `% OF REQ` |
| `LMV_G70` | `0F29E0` | `DB32` | Actual front-axle Nm + `% OF REQ` |
| `LMV_U06` | `0F29D0` | `4022`, `4020` | Requested Nm (`REQUESTED`) |

### 2. Automatic BMW `F150` Powertrain Detection (50 Profiles / 91 Routes)
- Automatically identifies engine (`0x12`, plus dual-ECU `0x13` where equipped) and transmission (`0x18`, ZF 8HP) via BMW `F150` diagnostic index — no manual engine selection or VIN storage required.
- Covers **50 profiles across 91 combinations** (N47, N57, B47, B57, N20, N55, B48, B58, S55, N63, S63 & more).
- Full verified mappings: [docs/profiles/coverage.csv](docs/profiles/coverage.csv) and [docs/profiles/signals.csv](docs/profiles/signals.csv).

### 3. Diesel DPF Monitor & Confirmed On-Road Regeneration Request
- Dedicated fast diesel DPF view (`500 ms` differential pressure, `2 s` exhaust temperature, soot/ash mass, distance since last regen).
- **5 Live DPF States:** `Inactive`, `Requested`, `Active`, `Blocked`, `Interrupted`.
- **On-Road DPF Regeneration Request (7 diesel profiles / 22 diagnostic IDs: `D70BX7A0`, `D75BX7A0`, `D72N47A0`, `D73N57A0`, `D73N57E0`, `D83BX7C0`, `D94BX7A0`):**
  - Strictly gated by safety interlocks: vehicle must be stationary, matched ECU identity, fresh readings, `>= 10 L` fuel, no active engine faults, no lockout/pending cycle, **1–8 s double-press confirmation**, and a `60 s` cooldown guard.
  - Requests an on-road regeneration cycle for the next drive (the DDE decides when driving conditions permit; no stationary burn or fault/lock override).

### 4. Sport Gauges, 200 ms Boost Trace, Injectors, Battery & Fuel History
- **200 ms Live Boost Polling** on Gauges, M-Grid, and Boost/Rail Trace (deduplicated timestamped samples).
- **Fuel History (ID6/ID7 M-Performance 15-bar graph):** Instant `1 km` / `10 km` switching recorded simultaneously in the background and persisted across drives.
- **Injectors & Cylinder Roughness:** Supports 3, 4, 6, 8, and 12 cylinder layouts (including DDE7 `F303` smooth-running corrections on N47/N57).
- **Battery & IBS:** Live voltage, current, state of charge (`SoC`), temperature, capacity, and health estimate where supported.
- **Performance Sprint Timer & Warm-Up Thermal History.**

### 5. 26-ECU OBD-Free Fault Scanner & 197,884-Record BMW DTC Dictionary
- Scans 26 BMW F-Series ECUs natively over MOST with an embedded binary fault dictionary ([data/bmw-dtc.bin](data/bmw-dtc.bin)): **614 exact controller routes**, **122 address fallbacks**, and **197,884 records** (`Exact` / `Täpne` indicator for exact module matches).
- Paginated in-car fault list and dedicated **Clear All Faults** button backed by a safe volatile RAM mailbox.

### 6. Regional Speed-Lock Bypass
- Built-in `CSpecialAppsHelper` hook keeps `NBT-DriveStats` accessible while driving even in speed-locked regions (Australia, Hong Kong, Taiwan, Japan, US).

---

## BMW NBT Manager (Android Companion App)

Pair `NBT-DriveStats` with the free **[BMW NBT Manager](https://nbt.metsavend.ee)** Android app over your car's Wi-Fi (`http://192.168.105.1:8000`) for:
- **1-Click Wireless Installs & Updates** with safe A/B slots and Dual-Network 4G/5G + Car Wi-Fi routing.
- **Phone Fault Scanner & M-Sport Live Cockpit (`DTC` tab)** with full EN/ET descriptions and 1-tap report export.

---

## Installation

1. **Windows Installer (ENET cable):** Download `NBT-DriveStats-Installer-v0.5.4.exe` from [Releases](https://github.com/Metsavend/nbt-drivestats/releases) and click **Install / Update**.
2. **BMW NBT Manager / WebUI / USB:** Download `NBT-DriveStats-v0.5.4.zip` and install wirelessly via the app or WebUI.
3. **Python / Manual ENET Install:** See [installer/INSTALL.md](installer/INSTALL.md).

---

## Coexistence & Safety
- Uses **Etch ID `219`** — zero conflict with `NbtAndroidAuto` (`211`) or `myNBT Apps` (`214`).
- Safe **A/B slot loader** (`libNbtDriveStats.so`) with 2-minute `proven` auto-rollback watchdog and USB kill-switch (`disable_drivestats.txt`).
- All monitoring screens are **100% read-only**; only explicit user-confirmed actions (*Clear All Faults* / *Request DPF Regeneration*) send diagnostic write/routine requests.

---

## Verification & Building

Verify the built payload offline (Python 3.10+):
```powershell
py -B tests\verify_package.py --payload-only
```

Rebuild from source (requires QNX 6.5.0 x86 toolchain at `C:\QNX650` and NBT HMI link libraries via `NBT_HMI_LIBS` / `NBT_MOST_REF`):
```powershell
py -B scripts\build_all.py
.\installer\build_windows.ps1
```

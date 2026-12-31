# NBT-DriveStats

[![Website](https://img.shields.io/badge/Website-nbt.metsavend.ee-1c69d4?style=for-the-badge&logo=googlechrome&logoColor=white)](https://nbt.metsavend.ee)
[![Buy Me a Coffee](https://img.shields.io/badge/Support-Buy%20Me%20a%20Coffee-ff7a18?style=for-the-badge&logo=paypal&logoColor=white)](https://paypal.me/RainerTok)

> **Website, Guides & BMW NBT Manager (Android APK):** **[https://nbt.metsavend.ee](https://nbt.metsavend.ee)**

![NBT-DriveStats v0.7.2 — 7x 3D Widescreen Studio Views & Official BMW ISTA Service](docs/drivestats-3d-showcase.jpg)

![NBT-DriveStats v0.7.2 — Native 3D Metallic Bevelled Fuel History](docs/drivestats-fuel-3d.png)

![NBT-DriveStats Live on BMW F11 NBT](docs/drivestats-showcase.jpg)

Standalone **BMW NBT (iDrive 4, QNX 6.5.0 x86)** native iDrive app under **Vehicle information** providing **7× native 3D Widescreen Studio views** (Turbo, 3D Metallic Fuel History, Engine, DPF, Dynamic 4/6/8 Injectors, Battery/IBS, ZF 8HP Gearbox), a **Complete Official BMW ISTA Service Suite** (ZF 8HP Clutches, EMF Parking Brake, Battery Registration, CBS Resets, Diesel Fuel Bleed, EHC Air Suspension, FRM3/FEM Headlight & Window Init, Sunroof, IHKA Flaps, Steering Angle), **BMW Car X-Ray with live xDrive torque**, **50 auto-detected BMW F-Series ECU profiles**, 200 ms Boost Gauges / M-Grid / Trace, Performance Timer, and **30-ECU OBD-Free Fault Diagnostics** with a 197,884-record BMW DTC dictionary.

> **100% OBD-Free Native MOST Diagnostics:** CarDataService (CDS) telemetry, multi-ECU UDS diagnostics, and all BMW ISTA service routines run directly over the head unit's internal BMW MOST bus (`06/F0/050`) — no OBD dongle, ENET cable, PC, or phone required during driving.

---

## Key Features (`v0.7.2` / R7.2)

### 1. 7× Native 3D Widescreen Studio Views (`960×385` ID4, 11 Tabs)
- **Turbo 3D (`TURBO`)** — 3D Twin-Scroll Turbocharger + live Boost (`bar`), Peak Boost, Intake Air (`°C`), RPM, Rail Pressure (`bar`), Engine Oil (`°C`), and smooth Instant Fuel (`L/100`).
- **3D Metallic Fuel History (`FUEL`)** — Native `944×342` widescreen 15-bar chart with **3D metallic bevelled bars**, specular top caps, recessed tracks, dashed average line, `1 km` / `10 km` persisted switching, and 4 studio stat cards (`INTERVAL`, `AVERAGE`, `MINIMUM`, `MAXIMUM`).
- **Engine 3D (`ENGINE`)** — 3D metallic turbo engine + Oil `°C`, Coolant `°C`, **Fuel Temp (`0x4459`, `°C`)**, RPM, Boost (`bar`), Rail (`bar`), and **Oil Pressure (`0x4B5E`, `bar`, when sensor fitted)** or DPF Soot & Diff Pressure.
- **DPF 3D (`DPF`)** — 3D stainless DPF canister + Soot (`g`), **DPF Differential Pressure (`0x44F8`, `hPa`)**, Ash (`g`), Exhaust Temp (`°C`), km since last regen, and live Regen status.
- **Dynamic 4 / 6 / 8 Injectors 3D (`INJ`)** — brushed stainless Common-Rail + **exact 4, 6, or 8 3D piezo injectors** matching your engine's cylinder count directly above color-coded `CYL 1..N` (`mg/hub`) cards + **Current Injection Qty (`0x45D4`, `mg/hub`)**, Fuel Temp (`°C`), Rail, smooth Instant/Avg Fuel, and RPM.
- **Battery / IBS 3D (`BATT`)** — 3D BMW AGM battery + live `SoC %` progress bar (`0x4023` + `0x42A2` fallback), IBS Voltage (`V`), Battery Temp (`°C`), corrected IBS Current (`+A` = Charging / `-A` = Discharging), Charge State, Outside Temp, and RPM.
- **ZF 8HP Gearbox 3D (`ZF 8HP`)** — 3D ZF 8HP automatic transmission + ATF Oil (`°C`) & Gear + live **Clutch A–E Fill Pressures (`mbar`, `22 41 3A`)** and **Rapid Fill Times (`ms`, `22 41 40`)** with automatic health color-coding.

---

### 2. Complete Official BMW ISTA Service Suite (*Service & Gearbox (ISTA)*)
All routines are verified byte-for-byte from BMW F-series SGBD (`.prg`) definitions and work **directly in iDrive** (no phone required) **and** wirelessly from **BMW NBT Manager v1.8.0+**:

| Function | BMW ECU | UDS Routine / DID | Notes |
|---|---|---|---|
| **ZF 8HP Clutch Health** | `EGS (0x18)` | `22 41 3A` / `22 41 40` | Clutches A–E `mbar` & `ms` + `OK` / `WARN` / `WEAR` grading |
| **Electric Parking Brake (EMF)** | `EMF (0x2A)` | `22 D8 0F`, `2E D8 0F`, `31 01 A8 03 02` | Workshop Mode **ON** (retract rear pads) & **OFF** (normal) |
| **Battery Replacement Reg.** | `DDE/DME (0x12)` | `31 01 F0 30 00 10 00` | Official IBS battery swap registration + coded `Ah` & `SOH %` |
| **CBS Service Interval Resets** | `KOMBI (0x60)` | `2E 10 01 <ID> ...` | Engine Oil, Front/Rear Brakes, Brake Fluid, Vehicle Check |
| **Diesel Fuel System Bleed** | `DDE (0x12)` | `2F 60 FF` / `2F 60 D8` | EKP fuel pump bleed ON (80%) / OFF after fuel filter swap |
| **Rear Air Suspension (EHC)** | `EHC (0x29)` | `22 DB 6D`, `22 DB 6B`, `31 01 AB 79` | Live RL/RR heights (`mm`), mode & Low-Tol mode (F11/F07/F15) |
| **DPF Regen Blocker Check** | `DDE (0x12)` | `0x44C2` | Shows immediately if DPF regen is Free or Blocked by ECU |
| **Pre-LCI Headlight TMS Init** | `FRM3 (0x72)` | `31 01 10 09 ... 2F FD B0/83/84` | Left/Right LED teach-in + LWR/AHL ref runs + TMS Reset |
| **Power Window Initialization** | `FRM3 (0x72)` / `FEM (0x40)` | `31 01 A1 79` / `31 01 A1 7B` | Auto-detects FRM3 & FEM (All 4 / Front L+R / Rear L+R) |
| **Sunroof / Panorama Init** | `FZD (0x56)` | `31 01 A1 7C B0/A1 02` | Official `SHD + ESH` teach-in |
| **Climate Flaps Addressing** | `IHKA (0x78)` | `2F D9 81 03` | Fixes left/right mixed hot/cold air flap desync |
| **Steering Angle Calibration** | `ICM (0x1C)` | `31 01 A0 8D 00 00` | Calibrates LWS offset to `0.0°` (wheels straight ahead) |

> **Hard Safety Interlocks:** Every write/service command enforces **0 km/h (vehicle stopped)** in both the iDrive UI and the background UDS engine, plus a **2-press confirmation (8 s)** in iDrive (and safety dialog in BMW NBT Manager). Requires **PARK (P), Ignition ON, Engine OFF**.

---

### 3. BMW Car X-Ray & Live xDrive (VTG) Torque
- Full-screen vehicle X-Ray overview showing live coolant, engine oil, gearbox oil, boost, RPM / DPF soot, and battery telemetry.
- **xDrive Transfer Case Tile (`0x19`):** Auto-detects the transfer case controller (`LMV_01`, `LMV_F45`, `LMV_G11`, `LMV_G70`, `LMV_U06`) and displays live front-axle torque in **Nm** and **`% OF REQ`** every `500 ms`. Automatically hidden on RWD cars.

### 4. Automatic BMW `F150` Powertrain Detection (50 Profiles / 91 Routes)
- Automatically identifies engine (`0x12`, plus dual-ECU `0x13`) and transmission (`0x18`, ZF 8HP) via BMW `F150` diagnostic index — covering N47, N57, B47, B57, N20, N55, B48, B58, S55, N63, S63 & more.
- Full verified mappings: [docs/profiles/coverage.csv](docs/profiles/coverage.csv) and [docs/profiles/signals.csv](docs/profiles/signals.csv).

### 5. Diesel DPF Monitor, On-Road Regen Request & Smooth Fuel History
- Dedicated fast diesel DPF view (`500 ms` differential pressure, `2 s` exhaust temperature, soot/ash mass, distance since last regen, 5 live DPF states) + safety-gated **On-Road DPF Regeneration Request**.
- **Fuel History (ID6/ID7 M-Performance 15-bar graph):** `1 km` / `10 km` switching persisted across drives + smooth 1.2 s EMA-filtered Instant Fuel (`L/100`).
- **200 ms Live Boost Polling** on Gauges, M-Grid, and Boost/Rail Trace + **0–60 / 0–100 / 80–120 Performance Sprint Timer**.

### 6. 30-ECU OBD-Free Fault Scanner & 197,884-Record BMW DTC Dictionary
- Scans BMW F-Series ECUs natively over MOST with an embedded binary fault dictionary ([data/bmw-dtc.bin](data/bmw-dtc.bin)): **614 exact controller routes**, **122 address fallbacks**, and **197,884 records** (`Exact` / `Täpne` indicator).
- Paginated in-car fault list and dedicated **Clear All Faults** button backed by a safe volatile RAM mailbox.

### 7. Regional Speed-Lock Bypass
- Built-in `CSpecialAppsHelper` hook keeps `NBT-DriveStats` accessible while driving even in speed-locked regions (Australia, Hong Kong, Taiwan, Japan, US).

---

## BMW NBT Manager v1.8.0 (Android Companion App)

Pair `NBT-DriveStats v0.7.2` with the free **[BMW NBT Manager](https://nbt.metsavend.ee)** Android app over your car's Wi-Fi (`http://192.168.105.1:8000`) for:
- **1-Click Wireless Installs & Updates** with safe A/B slots and Dual-Network 4G/5G + Car Wi-Fi routing.
- **1-Click Shareable Car Health Report** — combines 30-ECU DTCs + ZF 8HP Clutches + Injectors + DPF + Battery Ah/SOH + EHC Air Suspension heights into one clean report ready to share via WhatsApp/Telegram.
- **Sub-Tabbed `Car` (Faults / Live Cockpit / Service) & `Settings` (App & Car / SSH & ENET / ISTA Pack)** views with photorealistic 3D hardware visuals and full EN/ET UI.

---

## Installation

1. **1-Click Wireless (Recommended):** Open **BMW NBT Manager v1.8.0** → **Add-ons** → **1. Download** → **2. Install to Car** → **Reboot NBT**.
2. **Manual Zip:** Download `NBT-DriveStats-v0.7.2-Addon.zip` from [Releases](https://github.com/Metsavend/nbt-drivestats/releases) and install via **Local .zip** in BMW NBT Manager or the NBT WebUI.
3. **Python / Manual ENET Install:** See [installer/INSTALL.md](installer/INSTALL.md).

---

## Coexistence & Safety
- Uses **Etch ID `219`** — zero conflict with `NbtAndroidAuto` (`211`) or `myNBT Apps` (`214`).
- Safe **A/B slot loader** (`libNbtDriveStats.so`) with 2-minute `proven` auto-rollback watchdog and USB kill-switch (`disable_drivestats.txt`).
- All monitoring screens are **100% read-only**; write/service routines are strictly gated behind explicit user confirmation and 0 km/h speed interlocks.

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

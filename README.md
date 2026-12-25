# NBT-DriveStats

[![Website](https://img.shields.io/badge/Website-nbt.metsavend.ee-1c69d4?style=for-the-badge&logo=googlechrome&logoColor=white)](https://nbt.metsavend.ee)
[![Buy Me a Coffee](https://img.shields.io/badge/Support-Buy%20Me%20a%20Coffee-ff7a18?style=for-the-badge&logo=paypal&logoColor=white)](https://paypal.me/RainerTok)

> **Website, Downloads & BMW NBT Manager (Android APK):** **[https://nbt.metsavend.ee](https://nbt.metsavend.ee)**

![NBT-DriveStats Live on BMW F11 NBT](docs/drivestats-showcase.jpg)

Standalone BMW NBT (ID4, QNX 6.5.0 x86) iDrive app under **Vehicle information** providing live telemetry, BMW F11 Car X-Ray, Fuel History, Engine/DPF, Sport & Turbo, Performance Timer, Injectors, Battery & IBS, and Read-Only Fault Codes (DTC):

> **OBD-Free MOST Diagnostics:** CDS telemetry (Fuel History, Coolant/Oil temps, Speed, Performance Timer, Sport G-Meter) and **26-ECU UDS fault scanning / live DDE + ZF 8HP telemetry** run natively over the head unit's internal BMW MOST bus (`06/F0/050`) — no OBD adapter or ENET cable required.

1. **Fuel History (Volvo-style 15-bar graph)**
   - Live 15-bar fuel consumption chart with instant **`1 km` / `10 km`** interval switching (both intervals record simultaneously in the background).
   - Reads live fuel consumption & speed directly from BMW NBT `CarDataService` (CDS) — no OBD adapter required.
   - Persistent history saved to `/var/opt/hmi/data/rw/NbtDriveStatsRT/fuel_history.dat` across drives.
2. **Engine & DPF Live Monitor (N47 / N57 / B47)**
   - Live coolant & engine oil temperatures from CDS.
   - Read-only UDS (`0x22 ReadDataByIdentifier`) diagnostics over internal MOST / HSFZ to **DDE (`0x12`)** and **EGS (`0x18`, ZF 8HP)**:
     - DPF soot mass (g / %), ash mass (g), distance since last regeneration (km), regen status (`Idle` / `REGEN ACTIVE`), exhaust temp before DPF (°C)
     - Boost pressure (bar), rail pressure (bar), battery voltage/IBS SoC (V / A / %), ZF 8HP gear, lockup & oil temp (°C), injector balance (4/6 cyl)
   - Includes a standalone read-only `nbt_dpf_probe` CLI tool to verify exact DIDs on your car's DDE in 3 seconds.
3. **26-ECU OBD-Free Fault Scanner (iDrive + Android Phone)**
   - Scans 26 BMW F-Series ECUs (DDE/DME, EGS, DSC, KOMBI, HU_NBT, FEM/CAS, IHKA, ZGM, EPS, etc.) over native MOST with 346 built-in BMW DTC descriptions (EN + ET).

## BMW NBT Manager (Android Companion App)

Pair `NBT-DriveStats` with the free **[BMW NBT Manager](https://nbt.metsavend.ee)** Android app over the car's Wi-Fi (`http://192.168.105.1:8000`) to unlock:

- **26-ECU OBD-Free Fault Scanner on Your Phone (`DTC` tab):** Trigger live scans, browse collapsible per-ECU fault cards with `[ACTIVE]` / `[STORED]` status and full EN/ET descriptions, and copy a complete diagnostic report in 1 tap.
- **BMW M-Sport Visual Cockpit (`DTC` tab):** Live radial Boost / Oil / Coolant gauges, ZF 8HP Gear & Lockup tile, Battery IBS SoC bar, DPF Soot bar, Injector balance chart, and 0–60 / 0–100 / 80–120 performance strip (opt-in 2s polling — zero background load when off).
- **1-Click Wireless Installs & Updates:** Install/update `NBT-DriveStats` and `nbt-aacp` directly from your phone with safe A/B slots and Dual-Network 4G/5G + Car Wi-Fi routing.

## Coexistence & Safety
- Uses **Etch ID `219`** — zero conflict with `NbtAndroidAuto` (`211`) or `myNBT Apps` (`214`).
- A/B slot loader (`libNbtDriveStats.so`) with 2-minute `proven` watchdog and USB kill-switch (`disable_drivestats.txt`).
- 100% read-only diagnostics (never writes to DDE/EGS).

## Building
Requires the QNX 6.5.0 x86 toolchain (`C:\QNX650`):
```powershell
python scripts\build_all.py
.\installer\build_windows.ps1
```

# NBT-DriveStats

[![Website](https://img.shields.io/badge/Website-nbt.metsavend.ee-1c69d4?style=for-the-badge&logo=googlechrome&logoColor=white)](https://nbt.metsavend.ee)
[![Buy Me a Coffee](https://img.shields.io/badge/Support-Buy%20Me%20a%20Coffee-ff7a18?style=for-the-badge&logo=paypal&logoColor=white)](https://paypal.me/RainerTok)

> **Website, Downloads & BMW NBT Manager (Android APK):** **[https://nbt.metsavend.ee](https://nbt.metsavend.ee)**

![NBT-DriveStats Live on BMW F11 NBT](docs/drivestats-showcase.jpg)

Standalone BMW NBT (ID4, QNX 6.5.0 x86) iDrive app under **Vehicle information** providing live telemetry, BMW F11 Car X-Ray, Fuel History, Engine/DPF, Sport & Turbo, Performance Timer, Injectors, Battery & IBS, and Read-Only Fault Codes (DTC):

> **Early Preview / Calibration Note:** CDS telemetry (Fuel History, Coolant/Oil temps, Speed, Performance Timer, Sport G-Meter) works out of the box with no OBD adapter. UDS diagnostics (DPF, Boost, Rail Pressure, ZF 8HP ATF, Battery/IBS, Injectors, DTCs) require ZGW/HSFZ access and DID scaling is actively being calibrated across N47/N57/B47 DDE variants.

1. **Fuel History (Volvo-style 15-bar graph)**
   - Live 15-bar fuel consumption chart with instant **`1 km` / `10 km`** interval switching (both intervals record simultaneously in the background).
   - Reads live fuel consumption & speed directly from BMW NBT `CarDataService` (CDS) — no OBD adapter required.
   - Persistent history saved to `/var/opt/hmi/data/rw/NbtDriveStatsRT/fuel_history.dat` across drives.
2. **Engine & DPF Live Monitor (N47 / N57 / B47)**
   - Live coolant & engine oil temperatures from CDS.
   - Read-only UDS (`0x22 ReadDataByIdentifier`) diagnostics over BMW HSFZ (auto-discovers ZGW gateway) to **DDE (`0x12`)** and **EGS (`0x18`, ZF 8HP)**:
     - DPF soot mass (g / %), ash mass (g), distance since last regeneration (km), regen status (`Idle` / `REGEN ACTIVE`), exhaust temp before DPF (°C)
     - Boost pressure (bar), rail pressure (bar), battery voltage (V), ZF 8HP gearbox oil temperature (°C)
   - Includes a standalone read-only `nbt_dpf_probe` CLI tool to verify exact DIDs on your car's DDE in 3 seconds.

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

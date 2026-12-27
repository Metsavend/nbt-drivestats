# DriveStats R5.2 for original BMW NBT

R5.2 removes boost, rail pressure and battery readings from the diesel DPF page and its dedicated polling cycle. Gauges, M-Grid and Trace request boost every 200 ms when the controller supports it. A slow reply can delay the next request. The graph counts each timestamped sample once. Engine and transmission identities are kept in memory after the first successful lookup for the life of the service. They are checked again on a new start.

This is the full DriveStats project with the F-series controller profiles and the module-specific BMW fault dictionary. It includes a prebuilt QNX 6.5 x86 payload for a compatible original NBT running iDrive 4. No files from another car, connected PC or external database are required during use.

## Install on another NBT

Read [INSTALL.md](installer/INSTALL.md). Keep the entire installer directory together. The Python installer, manifest and ten runtime files are included. No firmware flash or new coding dataset is included. This build has been tested offline. Compatibility with a particular head unit and its controllers needs a parked check.

## Data and detection

DriveStats requests the BMW F150 diagnostic index separately from the primary engine at address 12 and gearbox at 18, in hexadecimal. Eligible paired engines also check the second controller at 13. The reporting address and full diagnostic index select a profile. No VIN or manually chosen engine model is stored. The built-in mapping covers 91 combinations across 50 profiles. Some apply to multiple models. Actual sensor coverage depends on the responding controllers.

- [Controller profiles](docs/profiles/coverage.csv) lists accepted IDs, controller family, temperature type, cylinder channels and available data IDs. Series candidates are informational. A missing measurement ID means that this profile has no verified mapping for the field.
- [Signal definitions](docs/profiles/signals.csv) lists widths, offsets and scaling. A negative width denotes a signed integer. Fields use big-endian byte order. The displayed value uses the raw value times the multiplier plus the offset.
- The diesel screen retains the 500 ms pressure and 2 s exhaust temperature targets. Slower responses can affect real refresh intervals. Petrol profiles use the corresponding engine and cylinder roughness screens. The cylinder display supports 3, 4, 6, 8 and 12 positions where applicable.
- The battery page can show 12 V voltage, current, charge and temperature plus capacity, previous-day charge and a positive health estimate where available. Some older petrol variants lack a verified current signal. A TCU reading represents the transmission controller's temperature. The oil and controller temperatures are distinct measurements.
- The binary fault dictionary contains 614 exact controller routes and 122 address fallback groups. It is the same dictionary as R4. An exact module and fault-code match is marked **Exact** in English or **Tapne** in Estonian. Address-only and ambiguous results retain their original handling. No matches were broadened or removed.

## Checking live timing

Test one page at a time with other diagnostic clients disconnected. On compatible controllers DriveStats briefly reuses an existing two-channel measurement list for identical requests on MOST. It resets the list on changes to the requested fields and falls back to fresh setup after a failed repeat. Other diagnostic clients may overwrite the list.

The existing RAM snapshot at `/fs/ram3/nbt-ds-state.txt` includes `dpf_timing` or `boost_timing` while that view is active. Each page change resets these counters. No timing log is saved. The values describe requests by the service and exclude time spent rendering the screen.

- `last_ms`, `avg_ms` and `max_ms` measure the interval from starting the measurement group through receipt of a valid pressure sample, including any list setup.
- `period_ms` and `avg_period_ms` measure the interval between the starts of successful measurements. Use these after at least two valid replies.
- `ok` and `miss` count successful measurements and attempted groups that produced no fresh sample. A connection failure before the group starts can extend the period without increasing the miss count.

## Source and build

The files under src/ implement the original slot loader, iDrive screens, diagnostics, local service and resources. The project is based on [Metsavend/nbt-drivestats](https://github.com/Metsavend/nbt-drivestats). Existing source license notices are retained.

The two CSV files and data/bmw-dtc.bin are the complete diagnostic data inputs. The build reproduces src/engine/powertrain_data.inc from the CSVs and checks the dictionary's SHA-256 before copying it into the payload. It uses no source diagnostic suite, ECU program files, SQLite database or vehicle logs.

For an offline check of the shipped files, run the following in the project root using Python 3.10 or later.

```powershell
python -B tests\verify_package.py --payload-only
```

To rebuild, use the QNX 6.5 x86 toolchain with the matching NBT framework link libraries and MOST reference sources. Set NBT_HMI_LIBS and NBT_MOST_REF to those directories. The local LLVM workflow additionally needs the existing development workspace pointed to by NBT_WORKSPACE_ROOT. SDKs, firmware, link libraries, private emulator images and the external toolchains are not distributed.

```powershell
python -B scripts\build_all.py
```

For the existing local development environment, the equivalent build and isolated VM tests are below. The VM tests use a private NBT baseline with simulated diagnostic replies. They are unnecessary for installing the precompiled files.

```powershell
python -B scripts\build_all.py --local
python -B scripts\test_local_qnx.py smoke
python -B scripts\test_local_qnx.py lookup
```

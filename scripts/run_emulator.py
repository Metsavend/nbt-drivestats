"""Pack NBT-DriveStats into a copy of BMW-NBT-Emulator's native IFS image and launch it.

Usage:
    python scripts/run_emulator.py [C:\\Users\\raine\\BMW-NBT-Emulator]
"""
import importlib.util
import os
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PAYLOAD = ROOT / "installer" / "payload"
EMU_OUT = ROOT / "local" / "emulator"
NATIVE_IFS = "work/bridge-v2/ifs/walthread_keyboard_dma_v2_native.ifs"
RUNNER = "work/graphics-port/hmi-runner"
ANCHOR = b"echo HMI_ORIGINAL_RUN_TEST;"

PLUGIN_FILES = ("libNbtDriveStats.so", "NbtDriveStats.manifest")
SLOT_FILES = (
    "libNbtDriveStatsMain.so",
    "NbtDriveStats.xml",
    "NbtDriveStats_ALL_Texts.zip",
    "NbtDriveStats_ALL_Images.zip",
    "ds-boot.sh",
)
IMAGE_DIR = "/boot/ds/NbtDriveStats"
PLUGIN_DIR = "/var/opt/hmi/data/rw/Plugins/NbtDriveStats"
RT_DIR = "/var/opt/hmi/data/rw/NbtDriveStatsRT"

DEMO_STATE = """hub_summary=Live 6.2 L/100 | Cool 89C | Oil 93C | DPF OK
fuel_hdr_1=Avg: 6.4 L | Live: 5.8 L | Tank: 52 L
fuel_hdr_10=Avg: 6.7 L | Live: 5.8 L | Range: 780 km
v1=5.80,6.20,7.40,8.90,6.50,5.40,5.10,6.80,7.20,6.00,5.50,6.90,8.10,6.30,5.90
v10=6.10,6.80,7.50,6.30,5.90,6.40,7.10,6.60,6.20,6.90,7.80,6.50,6.00,6.70,6.30
eng_raw=89.0,93.0,4.5,74.0,1,0,14.2,18.5,318,245,1.42,620,14.3
perf_raw=0.0,1,0.00,3.62,7.84,5.41,3.48,7.61,5.18
sport_raw=1.65,93.0,89.0,84.0,0.42,0.68,6.2
inj_raw=4,1,-0.34,0.62,-0.18,1.14,0.00,0.00
batt_raw=1,14.32,12.4,86,14
dtc_raw=1,2,DDE:244C00:24,EGS:420311:01
"""

VIEWER = """
import sys
from pathlib import Path
runner, image = sys.argv[1:3]
sys.path[0:0] = [runner, str(Path(runner).parent / "native-controls")]
import viewer
viewer.NATIVE_IFS = Path(image)
sys.argv = [viewer.__file__, "--native"]
viewer.main()
"""


def load_tool(emulator, name):
    spec = importlib.util.spec_from_file_location(name, emulator / "tools" / (name + ".py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def patch_startup(data, has_hmi_start=False):
    slot = RT_DIR + "/slot-a"
    fast = f"/boot/bin/on -p 30 {IMAGE_DIR}/nbt_hmi_start & " if has_hmi_start else ""
    cmd = (
        f"echo NBT_DS_PLUGIN_INSTALL; /boot/bin/mkdir -p {PLUGIN_DIR} {slot} /fs/sda1/ram3; "
        f"/boot/bin/ln -sP /fs/sda1/ram3 /fs/ram3; "
        f"/boot/bin/cp {' '.join(IMAGE_DIR + '/' + n for n in SLOT_FILES)} {slot}/; "
        f"/boot/bin/cp {' '.join(IMAGE_DIR + '/' + n for n in PLUGIN_FILES)} {PLUGIN_DIR}/; "
        f"/boot/bin/cp {IMAGE_DIR}/demo-state.txt /fs/ram3/nbt-ds-state.txt; "
        f"echo a > {RT_DIR}/slot; echo ok > {slot}/proven; "
        f"/boot/bin/ls -l {PLUGIN_DIR} {slot}; {fast}"
        f"/boot/bin/on -p 13 /boot/bin/sh -c '/boot/bin/sleep 25; echo NBT_DS_SLOT_INFO_BEGIN; "
        f"/boot/bin/cat /fs/ram3/nbt-ds-slot-info; echo NBT_DS_SLOT_INFO_END' & "
    ).encode("ascii")

    result, offset, patched = bytearray(), 0, 0
    while offset + 4 <= len(data):
        size = struct.unpack_from("<H", data, offset)[0]
        if not size:
            result.extend(data[offset:])
            break
        record = data[offset:offset + size]
        if ANCHOR in record:
            record = record.replace(ANCHOR, cmd + ANCHOR)
            record = bytearray(record)
            record.extend(b"\0" * (-len(record) % 4))
            struct.pack_into("<H", record, 0, len(record))
            patched += 1
        result.extend(record)
        offset += size
    if patched != 1:
        raise SystemExit(f"Expected 1 HMI start record, patched {patched}")
    return bytes(result)


def main():
    emu = Path(sys.argv[1] if len(sys.argv) > 1 else r"C:\Users\raine\BMW-NBT-Emulator").resolve()
    src_ifs = emu / NATIVE_IFS
    if not src_ifs.is_file():
        raise SystemExit(f"Emulator native IFS not found: {src_ifs}")

    EMU_OUT.mkdir(parents=True, exist_ok=True)
    sys.path.insert(0, str(emu / "tools"))
    from inspect_nbt_ifs import find_imagefs
    from repack_nbt_ifs import repack

    hmi_start = Path(r"C:\Users\raine\nbt-aacp-testnext\local\emulator\out\nbt_hmi_start")
    has_fast = hmi_start.is_file()

    data = src_ifs.read_bytes()
    entry = next(e for e in find_imagefs(data)["entries"] if e["path"] == "proc/boot/.startupscript")
    script = EMU_OUT / "startupscript.bin"
    script.write_bytes(patch_startup(data[entry["absolute_offset"]:entry["absolute_offset"] + entry["size"]], has_fast))

    demo_file = EMU_OUT / "demo-state.txt"
    demo_file.write_text(DEMO_STATE, encoding="ascii", newline="\n")

    out_ifs = EMU_OUT / "native_drivestats.ifs"
    out_ifs.unlink(missing_ok=True)

    add = {f"{IMAGE_DIR.lstrip('/')}/{n}": PAYLOAD / "plugin" / n for n in PLUGIN_FILES}
    for n in SLOT_FILES:
        add[f"{IMAGE_DIR.lstrip('/')}/{n}"] = PAYLOAD / "slot" / n
    add[f"{IMAGE_DIR.lstrip('/')}/demo-state.txt"] = demo_file
    if has_fast:
        add[f"{IMAGE_DIR.lstrip('/')}/nbt_hmi_start"] = hmi_start

    repack(src_ifs, out_ifs, {"proc/boot/.startupscript": script}, add, add_mode=0o755)
    print(f"Built emulator image: {out_ifs} ({out_ifs.stat().st_size} bytes)")

    runner = emu / RUNNER
    sys.path.insert(0, str(runner))
    from webui import viewer_python, current
    if current()[0]:
        raise SystemExit("BMW-NBT-Emulator is already running — close its window first and re-run!")
    py = viewer_python()
    pyw = py.with_name("pythonw.exe")
    flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    subprocess.Popen(
        [str(pyw if pyw.is_file() else py), "-c", VIEWER, str(runner), str(out_ifs)],
        cwd=str(emu), stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL, creationflags=flags,
    )
    print("BMW-NBT-Emulator launched! Wait ~30-90s for iDrive to boot, then open Vehicle information -> DriveStats.")


if __name__ == "__main__":
    main()

"""Generate NbtDriveStats_ALL_Texts.zip and NbtDriveStats_ALL_Images.zip for BMW NBT RHMI."""
import pathlib
import struct
import sys
import zipfile


def make_text_db(strings):
    """Build BMW NBT binary text DB (same format as NbtAndroidAuto)."""
    # Simple UTF-16LE BMW text DB table (compatible with PluginApp TextID)
    entries = []
    for tid, text in strings:
        enc = text.encode("utf-16-le") + b"\x00\x00"
        entries.append((tid, enc))
    header = struct.pack("<II", 1, len(entries))
    offset = len(header) + len(entries) * 8
    table = bytearray()
    blob = bytearray()
    for tid, enc in entries:
        table += struct.pack("<II", tid, offset + len(blob))
        blob += enc
    return bytes(header + table + blob)


def build_resources(out_dir):
    out = pathlib.Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)
    src_dir = pathlib.Path(__file__).resolve().parent

    (out / "NbtDriveStats.xml").write_bytes((src_dir / "NbtDriveStats.xml").read_bytes())
    (out / "NbtDriveStats.manifest").write_bytes((src_dir / "NbtDriveStats.manifest").read_bytes())

    strings = [
        (3, "DriveStats"),
        (100, "DriveStats"),
        (101, "Fuel History (1 km / 10 km)"),
        (102, "Engine & DPF (N47 / N57)"),
        (200, "Fuel History"),
        (203, "Reset Current History"),
        (300, "Engine & DPF"),
        (307, "Refresh UDS Now"),
    ]
    db = make_text_db(strings)
    with zipfile.ZipFile(out / "NbtDriveStats_ALL_Texts.zip", "w", zipfile.ZIP_DEFLATED) as zf:
        for lang in ("en_GB", "en_US", "de_DE", "default"):
            zf.writestr(f"{lang}.bin", db)

    with zipfile.ZipFile(out / "NbtDriveStats_ALL_Images.zip", "w", zipfile.ZIP_DEFLATED):
        pass
    print(f"DriveStats RHMI resources written to {out}")


if __name__ == "__main__":
    build_resources(sys.argv[1] if len(sys.argv) > 1 else ".")

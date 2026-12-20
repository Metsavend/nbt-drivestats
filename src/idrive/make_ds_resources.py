"""Generate NbtDriveStats_ALL_Texts.zip and NbtDriveStats_ALL_Images.zip for BMW NBT RHMI."""
import pathlib
import sys
import zipfile
import xml.etree.ElementTree as ET


def build_resources(out_dir):
    out = pathlib.Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)
    src_dir = pathlib.Path(__file__).resolve().parent

    for name in ("NbtDriveStats.xml", "NbtDriveStats.manifest"):
        ET.parse(src_dir / name)
        (out / name).write_bytes((src_dir / name).read_bytes())

    texts = {
        3: "Drive Stats",
        100: "Drive Stats",
        101: "Fuel History (1 km / 10 km)",
        102: "Engine & DPF (N47 / N57)",
        104: "Performance Timer (0-100)",
        105: "Sport & Turbo (Boost / G)",
        106: "Injectors (N47 / N57)",
        107: "Battery & IBS",
        108: "Fault Codes (DTC Reader)",
        200: "Fuel History",
        203: "Reset Current History",
        300: "Engine & DPF",
        307: "Refresh UDS Now",
        400: "Performance Timer",
        401: "Reset Best Times",
        500: "Sport & Turbo",
        600: "Injectors",
        700: "Battery & IBS",
        800: "Fault Codes",
        801: "Scan Fault Codes (Read-Only)",
    }
    languages = ["de", "en-UK", "en-US", "es-US", "es-ES", "fr-FR", "fr-CA", "it", "pt", "ru"]
    with zipfile.ZipFile(out / "NbtDriveStats_ALL_Texts.zip", "w", zipfile.ZIP_DEFLATED) as zf:
        for lang in languages:
            body = "100000=" + lang + "\n" + "".join(f"{k}={v}\n" for k, v in sorted(texts.items()))
            zf.writestr(lang + ".txt", body)

    with zipfile.ZipFile(out / "NbtDriveStats_ALL_Images.zip", "w"):
        pass
    print(f"DriveStats RHMI resources written to {out}")


if __name__ == "__main__":
    build_resources(sys.argv[1] if len(sys.argv) > 1 else ".")

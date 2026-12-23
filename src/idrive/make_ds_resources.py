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
        # English (offset 0)
        100: "Drive Stats",
        101: "Fuel History (1 km / 10 km)",
        102: "Engine & DPF (N47 / N57)",
        104: "Performance Timer (0-100)",
        105: "Sport & Turbo (Boost / G)",
        106: "Injectors (N47 / N57)",
        107: "Battery & IBS",
        108: "Fault Codes (DTC Reader)",
        1090: "Car X-Ray (Live Overview)",
        200: "Fuel History",
        203: "Reset Current History",
        204: "10 km interval (off = 1 km)",
        300: "Engine & DPF",
        307: "Refresh UDS Now",
        400: "Performance Timer",
        401: "Reset Best Times",
        500: "Sport & Turbo",
        600: "Injectors",
        700: "Battery & IBS",
        800: "Fault Codes",
        801: "Scan All Modules (Read-Only)",
        850: "Module Faults",
        900: "Car X-Ray",
        # Estonian (offset +1000)
        1100: "Sõidustatistika",
        1101: "Kütusekulu (1 km / 10 km)",
        1102: "Mootor ja DPF (N47 / N57)",
        1104: "Kiirendustaimer (0-100)",
        1105: "Sport ja Turbo (Rõhk / G)",
        1106: "Pihustid (N47 / N57)",
        1107: "Aku ja IBS",
        1108: "Veakoodid (DTC lugeja)",
        2090: "Auto ülevaade (Röntgen)",
        1200: "Kütusekulu",
        1203: "Nulli praegune ajalugu",
        1204: "10 km intervall (väljas = 1 km)",
        1300: "Mootor ja DPF",
        1307: "Uuenda andmeid kohe",
        1400: "Kiirendustaimer",
        1401: "Nulli parimad ajad",
        1500: "Sport ja Turbo",
        1600: "Pihustid",
        1700: "Aku ja IBS",
        1800: "Veakoodid",
        1801: "Skänni kõik moodulid (Read-Only)",
        1850: "Mooduli veakoodid",
        1900: "Auto ülevaade",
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

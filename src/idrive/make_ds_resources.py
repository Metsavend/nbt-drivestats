"""Generate NbtDriveStats_ALL_Texts.zip and NbtDriveStats_ALL_Images.zip for BMW NBT RHMI."""
import math
import pathlib
import struct
import sys
import zipfile
import zlib
import xml.etree.ElementTree as ET


def _png_rgba(w, h, rgba):
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        raw.extend(rgba[y * w * 4:(y + 1) * w * 4])
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")


def _make_toolbar_icons():
    """Generate six white-on-transparent 48x48 RGBA toolbar icons:
    Next, previous, refresh, speed, interval and particulate filter.
    """
    W = H = 48

    def render(fn):
        buf = bytearray(W * H * 4)
        for y in range(H):
            for x in range(W):
                a = fn(x + 0.5, y + 0.5)
                if a > 0.0:
                    ai = min(255, max(0, int(a * 255 + 0.5)))
                    o = (y * W + x) * 4
                    buf[o] = 245; buf[o + 1] = 247; buf[o + 2] = 250; buf[o + 3] = ai
        return _png_rgba(W, H, buf)

    def dist_seg(px, py, x1, y1, x2, y2):
        dx, dy = x2 - x1, y2 - y1
        l2 = dx * dx + dy * dy
        t = 0.0 if l2 == 0 else max(0.0, min(1.0, ((px - x1) * dx + (py - y1) * dy) / l2))
        return math.hypot(px - (x1 + t * dx), py - (y1 + t * dy))

    def cov(d, r):
        return max(0.0, min(1.0, r + 0.6 - d))

    # 1: Next chevron (>)
    icon_next = render(lambda x, y: max(
        cov(dist_seg(x, y, 18, 12, 31, 24), 2.3),
        cov(dist_seg(x, y, 31, 24, 18, 36), 2.3),
    ))
    # 2: Prev chevron (<)
    icon_prev = render(lambda x, y: max(
        cov(dist_seg(x, y, 30, 12, 17, 24), 2.3),
        cov(dist_seg(x, y, 17, 24, 30, 36), 2.3),
    ))
    # 3: Refresh circular arrow
    def fn_refresh(x, y):
        cx, cy = 24.0, 24.0
        r = math.hypot(x - cx, y - cy)
        ang = math.degrees(math.atan2(y - cy, x - cx))  # -180..180
        ring = cov(abs(r - 12.0), 2.0) if not (-65.0 < ang < 10.0) else 0.0
        # Arrowhead near top-right (~-65 deg)
        ax, ay = cx + 12.0 * math.cos(math.radians(-65)), cy + 12.0 * math.sin(math.radians(-65))
        head = max(
            cov(dist_seg(x, y, ax + 2, ay + 1, ax - 5, ay - 3), 2.0),
            cov(dist_seg(x, y, ax + 2, ay + 1, ax - 3, ay + 6), 2.0),
        )
        return max(ring, head)
    icon_refresh = render(fn_refresh)

    # 4: Speed / Turbo Live lightning bolt
    def fn_bolt(x, y):
        return max(
            cov(dist_seg(x, y, 27, 10, 17, 25), 2.4),
            cov(dist_seg(x, y, 17, 25, 25, 25), 2.4),
            cov(dist_seg(x, y, 25, 25, 21, 38), 2.4),
            cov(dist_seg(x, y, 21, 38, 31, 22), 2.2),
            cov(dist_seg(x, y, 31, 22, 24, 22), 2.2),
        )
    icon_rate = render(fn_bolt)

    # 5: 1/10 km interval toggle icon (crisp "1/10" slash + bar)
    def fn_interval(x, y):
        return max(
            # "1" on top-left
            cov(dist_seg(x, y, 14, 11, 14, 23), 2.1),
            cov(dist_seg(x, y, 11, 14, 14, 11), 2.0),
            # diagonal slash "/"
            cov(dist_seg(x, y, 16, 36, 32, 12), 2.0),
            # "0" / small circle on bottom-right for "10"
            cov(abs(math.hypot(x - 33.5, y - 31.0) - 5.5), 2.0),
        )
    icon_interval = render(fn_interval)
    # 6: Particulate filter with inlet, outlet and a dotted ceramic core.
    def fn_filter(x, y):
        ax, ay = abs(x - 24), abs(y - 24)
        edge = max(ax - 10.5, ay - 12)
        body = cov(abs(edge), 1.55)
        pipe = cov(dist_seg(ax, ay, 11, 4, 18, 4), 1.45)
        dots = cov(math.hypot(abs(ax - 3), min(ay, abs(ay - 6))), 1.6)
        return max(body, pipe, dots)

    return {1: icon_next, 2: icon_prev, 3: icon_refresh, 4: icon_rate,
            5: icon_interval, 6: render(fn_filter)}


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
        102: "Engine & Gearbox",
        104: "Performance Timer (0-100)",
        105: "Sport & Turbo (Boost / G)",
        106: "Cylinder Balance",
        107: "Battery & IBS",
        108: "Fault Codes (DTC Reader)",
        1090: "Car X-Ray (Live Overview)",
        1095: "Live Cockpit (All Views)",
        1096: "Live Rate: 1.0s (Normal)",
        1097: "Live Rate: 0.5s (2 Hz Fast)",
        1098: "Live Rate: 0.25s (4 Hz Turbo)",
        1099: "Live Rate: 2.0s (Eco)",
        200: "Fuel History",
        203: "Reset Current History",
        204: "10 km interval (off = 1 km)",
        300: "Engine & Gearbox",
        301: "Engine & DPF",
        307: "Refresh UDS Now",
        330: "Request DPF regeneration",
        331: "Press again to confirm the request",
        332: "Checking request...",
        333: "DPF request unavailable",
        400: "Performance Timer",
        401: "Reset Best Times",
        500: "Sport & Turbo",
        600: "Cylinder Balance",
        601: "Injector Corrections",
        602: "Rough Running",
        700: "Battery & IBS",
        800: "Fault Codes",
        801: "Scan All Modules (Read-Only)",
        804: "Clear All Faults...",
        805: "Press again to confirm clearing",
        806: "Clearing faults...",
        850: "Module Faults",
        880: "Service & Gearbox (ISTA)",
        900: "Car X-Ray",
        950: "Drive Stats",
        963: "Next View",
        966: "Previous View",
        970: "Exit Fullscreen",
        # Estonian (offset +1000)
        1100: "Sõidustatistika",
        1101: "Kütusekulu (1 km / 10 km)",
        1102: "Mootor ja käigukast",
        1104: "Kiirendustaimer (0-100)",
        1105: "Sport ja Turbo (Rõhk / G)",
        1106: "Silindrite tasakaal",
        1107: "Aku ja IBS",
        1108: "Veakoodid (DTC lugeja)",
        2090: "Auto ülevaade (Röntgen)",
        2095: "Live kokpit (kõik vaated)",
        2096: "Live kiirus: 1.0s (Tavaline)",
        2097: "Live kiirus: 0.5s (2 Hz Kiire)",
        2098: "Live kiirus: 0.25s (4 Hz Turbo)",
        2099: "Live kiirus: 2.0s (Öko)",
        1200: "Kütusekulu",
        1203: "Nulli praegune ajalugu",
        1204: "10 km intervall (väljas = 1 km)",
        1300: "Mootor ja käigukast",
        1301: "Mootor ja DPF",
        1307: "Uuenda andmeid kohe",
        1330: "Taotle DPF-i regeneratsiooni",
        1331: "Taotluse kinnitamiseks vajuta uuesti",
        1332: "Kontrollin taotlust...",
        1333: "DPF-i taotlus pole saadaval",
        1400: "Kiirendustaimer",
        1401: "Nulli parimad ajad",
        1500: "Sport ja Turbo",
        1600: "Silindrite tasakaal",
        1601: "Pihustite korrektsioon",
        1602: "Mootori tööühtlus",
        1700: "Aku ja IBS",
        1800: "Veakoodid",
        1801: "Skänni kõik moodulid (Read-Only)",
        1804: "Kustuta kõik vead...",
        1805: "Kinnitamiseks vajuta uuesti",
        1806: "Kustutan vigu...",
        1850: "Mooduli veakoodid",
        1880: "Hooldus ja käigukast (ISTA)",
        1900: "Auto ülevaade",
        1950: "Sõidustatistika",
        1963: "Järgmine vaade",
        1966: "Eelmine vaade",
        1970: "Välju täisekraanist",
    }
    languages = ["de", "en-UK", "en-US", "es-US", "es-ES", "fr-FR", "fr-CA", "it", "pt", "ru"]
    with zipfile.ZipFile(out / "NbtDriveStats_ALL_Texts.zip", "w", zipfile.ZIP_DEFLATED) as zf:
        for lang in languages:
            body = "100000=" + lang + "\n" + "".join(f"{k}={v}\n" for k, v in sorted(texts.items()))
            zf.writestr(lang + ".txt", body)

    icons = _make_toolbar_icons()
    with zipfile.ZipFile(out / "NbtDriveStats_ALL_Images.zip", "w", zipfile.ZIP_DEFLATED) as zf:
        for img_id, png_bytes in icons.items():
            zf.writestr(f"{img_id}.png", png_bytes)
    print(f"DriveStats RHMI resources written to {out}")


if __name__ == "__main__":
    build_resources(sys.argv[1] if len(sys.argv) > 1 else ".")

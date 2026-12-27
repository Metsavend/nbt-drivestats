"""Verify the standalone payload and simulated ENET installs offline.

Run with --payload-only to skip optional inspection of a packaged Windows EXE.
The catalog, payload and simulated installs require only the standard library.
"""
import hashlib
import importlib.util
import io
import json
import re
import struct
import sys
import types
import zipfile
from pathlib import Path
from unittest.mock import patch
from xml.etree import ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
PAYLOAD = ROOT / "installer/payload"
CATALOG_SHA256 = "a4bb282c9a6a2ad40b3379b90d6a8ad9d4bc36b9b933425d53e671cffeefa31a"
HEADER = struct.Struct("<8s4I")
DIRECTORY = struct.Struct("<3I")
RECORD = struct.Struct("<2I")
RUNTIME = "/var/opt/hmi/data/rw/NbtDriveStatsRT"
PLUGIN = "/var/opt/hmi/data/rw/Plugins/NbtDriveStats"
FILES = {
    "plugin/libNbtDriveStats.so": "755",
    "plugin/NbtDriveStats.manifest": "644",
    "slot/libNbtDriveStatsMain.so": "755",
    "slot/nbt_drivestats_svc": "755",
    "slot/nbt_dpf_probe": "755",
    "slot/bmw-dtc.bin": "644",
    "slot/ds-boot.sh": "755",
    "slot/NbtDriveStats.xml": "644",
    "slot/NbtDriveStats_ALL_Texts.zip": "644",
    "slot/NbtDriveStats_ALL_Images.zip": "644",
}


def verify_catalog(raw):
    magic, size, groups, records, text_size = HEADER.unpack_from(raw)
    assert magic == b"DSDTC01\0" and size == len(raw) == 7191325
    assert (groups, records, text_size) == (736, 197884, 5599397)
    index = HEADER.size + DIRECTORY.size * groups
    pool = index + RECORD.size * records
    assert pool + text_size == size and raw[pool] == raw[-1] == 0

    # Offset zero marks an ambiguous address-only fallback. Every other
    # pointer must be the first byte of a complete printable label.
    starts = {0}
    pos = pool + 1
    while pos < size:
        end = raw.index(b"\0", pos)
        assert re.fullmatch(rb"[ -~]{1,620}", raw[pos:end]), pos - pool
        starts.add(pos - pool)
        pos = end + 1
    assert len(starts) == 75913

    directory = {}
    previous = -1
    for key, start, count in DIRECTORY.iter_unpack(raw[HEADER.size:index]):
        assert key > previous and start + count <= records, hex(key)
        previous = key
        directory[key] = (start, count)
    exact = {key for key in directory if key & 0xFFFFFF}
    assert len(exact) == 614 and len(directory.keys() - exact) == 122
    assert all((key >> 16) & 255 == 0x0F for key in exact)
    assert len({key >> 24 for key in directory}) == 123
    assert {k for k, (_, n) in directory.items() if not n} == {0x1F0F8B55, 0x320F20B8}
    assert sum(directory[key][1] for key in exact) == 264910

    # Several routes may share one whole block. Partial overlaps, holes and
    # unreferenced records must never be treated as valid deduplication.
    blocks = sorted({block for block in directory.values() if block[1]})
    exact_blocks = {directory[key] for key in exact}
    assert len(blocks) == 645
    used = set()
    cursor = 0
    for first, count in blocks:
        assert first == cursor
        cursor += count
        previous = -1
        for i in range(first, cursor):
            code, offset = RECORD.unpack_from(raw, index + RECORD.size * i)
            assert previous < code <= 0xFFFFFF and offset in starts, (i, code, offset)
            assert offset or (first, count) not in exact_blocks, i
            previous = code
            used.add(offset)
    assert cursor == records and used == starts

    def label(key, code):
        first, count = directory[key]
        for i in range(first, first + count):
            entry, offset = RECORD.unpack_from(raw, index + RECORD.size * i)
            if entry == code:
                pos = pool + offset
                return raw[pos:raw.index(b"\0", pos)].decode("ascii")
        return None

    assert "Measured air mass too low" in label(0x120F1F90, 0x290B00)
    assert "GPS aerial" in label(0x630F1A30, 0xB7F80F)
    assert "Transport mode" in label(0x630F1A30, 0x026300)
    alternatives = label(0x120F1F90, 0x267600)
    assert alternatives.startswith("Alternatives:") and " / " in alternatives
    assert label(0x12000000, 0x267600) == ""
    assert label(0x630F1A30, 0x290B00) is None
    assert label(0, 0x020000) == "JBE: transport mode active"
    assert hashlib.sha256(raw).hexdigest() == CATALOG_SHA256
    print("OK: 614 exact routes, 122 address fallbacks, 645 blocks, 197884 records")


def verify_payload(raw):
    manifest = json.loads((PAYLOAD / "manifest.json").read_bytes())
    assert manifest["rt_dir"] == RUNTIME and manifest["plugin_dir"] == PLUGIN
    assert manifest["version"] and len(manifest["files"]) == len(FILES)
    assert {row["source"] for row in manifest["files"]} == set(FILES)
    actual = {p.relative_to(PAYLOAD).as_posix() for p in PAYLOAD.rglob("*") if p.is_file()}
    assert actual == set(FILES) | {"manifest.json"}, actual
    for row in manifest["files"]:
        rel = row["source"]
        folder, name = rel.split("/")
        target = (PLUGIN if folder == "plugin" else "{slot}") + "/" + name
        assert row["target"] == target and row["mode"] == FILES[rel], rel
        data = (PAYLOAD / rel).read_bytes()
        assert 0 < len(data) == row["size"] and hashlib.sha256(data).hexdigest() == row["sha256"], rel
        if rel.endswith(".sh"):
            assert data.startswith(b"#!/bin/sh\n") and b"\r" not in data
        elif row["mode"] == "755":
            assert data[:6] == b"\x7fELF\x01\x01" and data[18:20] == b"\x03\0", rel
        elif rel.endswith(".zip"):
            with zipfile.ZipFile(io.BytesIO(data)) as archive:
                assert archive.namelist() and archive.testzip() is None
        elif rel.endswith((".manifest", ".xml")):
            ET.fromstring(data)
    assert (PAYLOAD / "slot/bmw-dtc.bin").read_bytes() == raw
    plugin = (PAYLOAD / "slot/libNbtDriveStatsMain.so").read_bytes()
    assert b"/fs/ram3/nbt-ds-slot/bmw-dtc.bin\0" in plugin and b"SGBD " in plugin
    assert b"SGBD %06X" in (PAYLOAD / "slot/nbt_drivestats_svc").read_bytes()
    print("OK: all 10 payload files, modes, target paths and manifest digests")


def verify_staging():
    # Never instantiate a real SSH client or GUI, even on a developer PC
    # where those optional packages happen to be installed.
    gui = types.ModuleType("tkinter")
    gui.ttk = types.ModuleType("ttk")
    gui.scrolledtext = types.ModuleType("scrolledtext")
    modules = {"paramiko": types.ModuleType("paramiko"), "tkinter": gui}
    path = ROOT / "installer/nbt_drivestats_installer.py"
    spec = importlib.util.spec_from_file_location("offline_installer", path)
    app = importlib.util.module_from_spec(spec)
    with patch.dict(sys.modules, modules):
        spec.loader.exec_module(app)
        for current, other in (("", "a"), ("a", "b"), ("b", "a")):
            slot = RUNTIME + "/slot-" + other
            commands, uploads = [], {}
            expected = {}
            for rel, mode in FILES.items():
                folder, name = rel.split("/")
                dest = (PLUGIN if folder == "plugin" else slot) + "/" + name
                expected[dest] = ((PAYLOAD / rel).read_bytes(), mode)

            class Fake:
                closed = False

                def close(self):
                    self.closed = True

            fake = Fake()

            def run(client, cmd, timeout=20):
                assert client is fake and not fake.closed
                commands.append(cmd)
                if cmd.startswith("cat " + RUNTIME + "/slot"):
                    return (current + "\n" if current else ""), ""
                if " > " + RUNTIME + "/slot" in cmd:
                    assert uploads == expected, "Slot switched before staging finished"
                return "", ""

            def put(client, data, dest, mode):
                assert client is fake and not fake.closed and dest not in uploads
                assert expected[dest] == (data, mode), dest
                uploads[dest] = (data, mode)

            app.connect_ssh = lambda *args, **kwargs: fake
            app.run_ssh = run
            app.upload_bytes = put
            app.do_install("offline", 22, "test", "", log=lambda text: None)
            assert fake.closed and uploads == expected
            assert commands[0].startswith("cat " + RUNTIME + "/slot")
            assert any("mkdir -p" in cmd and slot in cmd and PLUGIN in cmd for cmd in commands)
            assert f"echo {other} > {RUNTIME}/slot && sync" in commands[-1]
            assert all(not re.search(r"NbtAndroidAuto|reboot|shutdown", cmd, re.I) for cmd in commands)
            assert not current or all(RUNTIME + "/slot-" + current not in cmd for cmd in commands)
    print("OK: 3 offline ENET plans covering clean install, A to B and B to A")


def verify_exe(exe):
    from PyInstaller.archive.readers import CArchiveReader
    reader = CArchiveReader(str(exe))
    embedded = {name.replace("\\", "/"): name for name in reader.toc}
    for rel in set(FILES) | {"manifest.json"}:
        assert (PAYLOAD / rel).read_bytes() == reader.extract(embedded["payload/" + rel])
    assert not any("connection.local" in k or "known_hosts" in k or k.endswith("password.txt") for k in embedded)
    print("OK: packaged payload and manifest re-read from EXE")


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Run verification without Python optimization flags.")
    catalog = (ROOT / "data/bmw-dtc.bin").read_bytes()
    verify_catalog(catalog)
    verify_payload(catalog)
    verify_staging()
    exe = ROOT / "build/installer-dist/NBT-DriveStats-Installer.exe"
    if exe.is_file() and "--payload-only" not in sys.argv:
        verify_exe(exe)

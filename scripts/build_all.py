"""Build all QNX 6.5.0 x86 binaries and installer payload for NBT-DriveStats."""
import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
BUILD_DIR = ROOT / "build" / "qnx"
PAYLOAD_DIR = ROOT / "installer" / "payload"


def qnx_env():
    env = os.environ.copy()
    env["QNX_HOST"] = r"C:\QNX650\host\win32\x86"
    env["QNX_TARGET"] = r"C:\QNX650\target\qnx6"
    env["QNX_CONFIGURATION"] = r"C:\Program Files (x86)\QNX Software Systems"
    env["PATH"] = r"C:\QNX650\host\win32\x86\usr\bin;" + env.get("PATH", "")
    return env


def run(cmd, env):
    print("+", " ".join(str(c) for c in cmd))
    subprocess.check_call(cmd, env=env)


def build_qcc():
    env = qnx_env()
    qcc = r"C:\QNX650\host\win32\x86\usr\bin\qcc.EXE"
    BUILD_DIR.mkdir(parents=True, exist_ok=True)

    # 1. A/B slot safe loader (libNbtDriveStats.so) - pure C, zero external dependencies
    run([
        qcc, "-V4.4.2,gcc_ntox86", "-O2", "-Wall", "-Wextra",
        "-shared", "-fPIC", "-nostdlib",
        "-Wl,-soname,libNbtDriveStats.so",
        str(ROOT / "src" / "idrive" / "ds_loader.c"),
        "-o", str(BUILD_DIR / "libNbtDriveStats.so"),
    ], env)

    # 2. Main RHMI plugin (libNbtDriveStatsMain.so) - exact BMW HmiMain3D C++ ABI (-ne + AppFramework/CoreFramework)
    hmi_libs = pathlib.Path(os.environ.get("NBT_HMI_LIBS", r"C:\Users\raine\nbt-aacp-testnext\local\hmi-libs"))
    if not (hmi_libs / "libAppFramework.A.so").is_file():
        raise SystemExit(f"Missing BMW HMI link libs in {hmi_libs} (set NBT_HMI_LIBS)")
    run([
        qcc, "-V4.4.2,gcc_ntox86_cpp-ne", "-O2", "-Wall", "-Wextra",
        "-shared", "-fPIC", "-fno-exceptions", "-fno-rtti",
        "-Wl,-z,defs", "-Wl,-soname,libNbtDriveStatsMain.so",
        str(ROOT / "src" / "idrive" / "ds_plugin.cpp"),
        "-L" + hmi_libs.as_posix(), "-lAppFramework.A", "-lCoreFramework.A", "-lm",
        "-o", str(BUILD_DIR / "libNbtDriveStatsMain.so"),
    ], env)

    # 3. Background Fuel History + OBD-free MOST 06/F0/050 & HSFZ UDS service
    most_ref = pathlib.Path(os.environ.get("NBT_MOST_REF", r"C:\Users\raine\nbt-aacp-testnext\src\android_auto\knob\ref"))
    run([
        qcc, "-V4.4.2,gcc_ntox86_cpp", "-lang-c++", "-O2", "-Wall", "-Wextra",
        "-I" + most_ref.as_posix(),
        str(ROOT / "src" / "engine" / "nbt_drivestats_svc.cpp"),
        str(most_ref / "dsi_client.cpp"),
        str(most_ref / "most" / "client.cpp"),
        "-lsocket", "-lm",
        "-o", str(BUILD_DIR / "nbt_drivestats_svc"),
    ], env)

    # 4. Standalone read-only N47 / N57 DPF + EGS CLI probe
    run([
        qcc, "-V4.4.2,gcc_ntox86", "-O2", "-Wall", "-Wextra",
        str(ROOT / "src" / "engine" / "nbt_dpf_probe.c"),
        "-lsocket",
        "-o", str(BUILD_DIR / "nbt_dpf_probe"),
    ], env)

def build_all():
    from build_powertrain import compile_profiles
    compile_profiles()
    catalog = ROOT / "data/bmw-dtc.bin"
    expected = "a4bb282c9a6a2ad40b3379b90d6a8ad9d4bc36b9b933425d53e671cffeefa31a"
    if hashlib.sha256(catalog.read_bytes()).hexdigest() != expected:
        raise ValueError("The included DriveStats fault dictionary has changed.")
    env = qnx_env()
    if "--local" in sys.argv:
        from build_local import compile_local
        compile_local(BUILD_DIR)
        env = os.environ.copy()
    else:
        build_qcc()
    shutil.copyfile(catalog, BUILD_DIR / "bmw-dtc.bin")

    # 5. Generate RHMI resources
    res_dir = BUILD_DIR / "resources"
    run([sys.executable, str(ROOT / "src" / "idrive" / "make_ds_resources.py"), str(res_dir)], env)

    # 6. Assemble installer/payload
    if PAYLOAD_DIR.exists():
        shutil.rmtree(PAYLOAD_DIR)
    PAYLOAD_DIR.mkdir(parents=True)

    PLUGIN_DIR = "/var/opt/hmi/data/rw/Plugins/NbtDriveStats"
    RT_DIR = "/var/opt/hmi/data/rw/NbtDriveStatsRT"
    SLOT = "{slot}"

    files = [
        (BUILD_DIR / "libNbtDriveStats.so", "plugin/libNbtDriveStats.so", PLUGIN_DIR + "/libNbtDriveStats.so", "755"),
        (res_dir / "NbtDriveStats.manifest", "plugin/NbtDriveStats.manifest", PLUGIN_DIR + "/NbtDriveStats.manifest", "644"),
        (BUILD_DIR / "libNbtDriveStatsMain.so", "slot/libNbtDriveStatsMain.so", SLOT + "/libNbtDriveStatsMain.so", "755"),
        (BUILD_DIR / "nbt_drivestats_svc", "slot/nbt_drivestats_svc", SLOT + "/nbt_drivestats_svc", "755"),
        (BUILD_DIR / "nbt_dpf_probe", "slot/nbt_dpf_probe", SLOT + "/nbt_dpf_probe", "755"),
        (BUILD_DIR / "bmw-dtc.bin", "slot/bmw-dtc.bin", SLOT + "/bmw-dtc.bin", "644"),
        (ROOT / "scripts" / "ds-boot.sh", "slot/ds-boot.sh", SLOT + "/ds-boot.sh", "755"),
        (res_dir / "NbtDriveStats.xml", "slot/NbtDriveStats.xml", SLOT + "/NbtDriveStats.xml", "644"),
        (res_dir / "NbtDriveStats_ALL_Texts.zip", "slot/NbtDriveStats_ALL_Texts.zip", SLOT + "/NbtDriveStats_ALL_Texts.zip", "644"),
        (res_dir / "NbtDriveStats_ALL_Images.zip", "slot/NbtDriveStats_ALL_Images.zip", SLOT + "/NbtDriveStats_ALL_Images.zip", "644"),
    ]

    manifest = {"version": "0.7.1", "rt_dir": RT_DIR, "plugin_dir": PLUGIN_DIR, "files": []}
    for src, rel, target, mode in files:
        data = src.read_bytes()
        if rel.endswith(".sh"):
            data = data.replace(b"\r\n", b"\n")
        dst = PAYLOAD_DIR / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes(data)
        manifest["files"].append({
            "source": rel,
            "target": target,
            "mode": mode,
            "size": len(data),
            "sha256": hashlib.sha256(data).hexdigest(),
        })
        print(f"  {rel:38s} {len(data):8d} bytes")

    (PAYLOAD_DIR / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    print(f"\nBuild complete! Payload ready at {PAYLOAD_DIR}")


if __name__ == "__main__":
    build_all()

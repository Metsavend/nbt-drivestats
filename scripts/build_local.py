"""Offline x86 QNX 6.5 build using LLVM and the local NBT development tree.

Set NBT_WORKSPACE_ROOT to the directory containing work/ if building from
a copy. The compiler, SDK and BMW shared objects are local build inputs
only. They are never copied to the installer. NBT_MOST_REF may point to
an existing Valinet src/android_auto/knob/ref tree instead of the source ZIP.
"""
from pathlib import Path
from zipfile import ZipFile
from hashlib import sha256
import os
import subprocess

ROOT = Path(__file__).resolve().parents[1]
WORK = Path(os.environ.get("NBT_WORKSPACE_ROOT", ROOT.parents[2])).resolve() / "work"
LLVM = WORK / "nbt-vm/tools/llvm/bin"
SDK = WORK / "nbt-toolchains/qnx650-x86-minimal"
TARGET = SDK / "target/qnx6"
INC = TARGET / "usr/include"
CRT = TARGET / "x86/lib"
LIBGCC = SDK / "host/win32/x86/usr/lib/gcc/i486-pc-nto-qnx6.5.0/4.4.2/libgcc.a"
OEM = WORK / "nbt-private-backups/sda0-20261106T204112Z/working-tree/sda0"
HMI = Path(os.environ.get("NBT_HMI_LIBS", OEM / "opt/hmi/lib"))
LIB = OEM / "lib"
LIBC = WORK / "nbt-carplay-native/runtime/build/LINK_ONLY_DO_NOT_INSTALL_libc.so.3.live"
SRC = ROOT / "src"
REF_HASH = "7845ea09cd40394065accdda14a611b801cd4a7c264027f07ff0a3c5b930d70b"

def most_ref():
    if os.environ.get("NBT_MOST_REF"):
        return Path(os.environ["NBT_MOST_REF"]).resolve()
    src = WORK / "nbt-integration/valinet-ready-136/source-634383b2.zip"
    dst = WORK / "nbt-integration/drivestats-tooling/valinet-634383b2"
    if sha256(src.read_bytes()).hexdigest() != REF_HASH:
        raise RuntimeError("Unexpected Valinet reference source ZIP")
    prefix = "nbt-aacp-634383b2ce003399214c25ab66c0b18c38e43eab/src/android_auto/knob/ref/"
    with ZipFile(src) as z:
        for rel in ("dsi_client.cpp", "dsi_client.hpp", "most/client.cpp", "most/client.hpp",
                    "most/msg.hpp", "most/reassembler.hpp", "most/router.hpp", "most/ids.hpp"):
            data = z.read(prefix + rel)
            path = dst / rel
            if not path.is_file() or path.read_bytes() != data:
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
    return dst

def _call(cmd):
    p = subprocess.run(list(map(str, cmd)), capture_output=True, timeout=180)
    if p.returncode:
        raise RuntimeError(" ".join(map(str, cmd)) + "\n" +
                           (p.stdout + p.stderr).decode("utf-8", "replace"))
    return p.stdout.decode("utf-8", "replace")

def toolchain(build_dir):
    """Provide the compiler and linker also used for isolated CLI tests."""
    out = Path(build_dir).resolve()
    out.mkdir(parents=True, exist_ok=True)
    ref = most_ref()
    common = ["--target=i386-unknown-none-elf", "-march=pentium4", "-O2",
              "-fno-stack-protector", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables",
              "-mstackrealign", "-mstack-alignment=16", "-nostdinc", "-ffunction-sections",
              "-fdata-sections", "-Wall", "-Wextra", "-D__QNX__=1", "-D__QNXNTO__=1",
              "-D__X86__=1", "-D__LITTLEENDIAN__=1", "-D_QNX_SOURCE=1",
              "-D__unix__=1", "-D__unix=1", "-isystem", INC]
    cpp = ["-std=gnu++98", "-D_NO_EX", "-fno-exceptions", "-fno-rtti", "-fno-builtin",
           "-fno-use-cxa-atexit", "-isystem", INC / "cpp/c", "-isystem", INC / "cpp"]
    def compile_obj(src, pic=False):
        obj = out / (src.stem + ".o")
        flags = cpp if src.suffix == ".cpp" else ["-std=gnu99", "-ffreestanding", "-fno-builtin"]
        flags = flags + (["-fPIC"] if pic else ["-fno-pic", "-fno-pie"])
        _call([LLVM / "clang.exe", *common, *flags, "-I", ref, "-c", src, "-o", obj])
        return obj
    def link(name, objs, libs):
        shared = name.endswith(".so")
        options = ["-shared", "-soname", name, "-Bsymbolic"] if shared else [
            "-e", "_start", "--dynamic-linker", "/usr/lib/ldqnx.so.2", CRT / "crt1.o",
            CRT / "crti.o", CRT / "crtbegin.o"]
        tail = [] if shared else [CRT / "crtend.o", CRT / "crtn.o"]
        _call([LLVM / "ld.lld.exe", "-m", "elf_i386", "--nostdlib", "--hash-style=sysv",
               "--build-id=none", "--no-rosegment", "-z", "max-page-size=4096",
               "--no-undefined", "--allow-shlib-undefined", "--gc-sections",
               *options, "-o", out / name, *objs, *libs, LIBC, LIBGCC, *tail])
        print("  built", name, (out / name).stat().st_size, "bytes", flush=True)
    return compile_obj, link

def compile_local(build_dir):
    """Compile the loader, HMI app, MOST worker and separate read-only probe."""
    ref = most_ref()
    compile_obj, link = toolchain(build_dir)
    link("libNbtDriveStats.so", [compile_obj(SRC / "idrive/ds_loader.c", True)], [])
    link("libNbtDriveStatsMain.so", [compile_obj(SRC / "idrive/ds_plugin.cpp", True)],
         [HMI / "libAppFramework.A.so", HMI / "libCoreFramework.A.so",
          LIB / "libcpp-ne.so.4", LIB / "libm.so.2"])
    link("nbt_drivestats_svc", [compile_obj(SRC / "engine/nbt_drivestats_svc.cpp"),
         compile_obj(ref / "dsi_client.cpp"), compile_obj(ref / "most/client.cpp")],
         [LIB / "libcpp-ne.so.4", LIB / "libsocket.so.3", LIB / "libm.so.2"])
    link("nbt_dpf_probe", [compile_obj(SRC / "engine/nbt_dpf_probe.c")],
         [LIB / "libsocket.so.3"])

if __name__ == "__main__":
    compile_local(ROOT / "build/test-qnx")

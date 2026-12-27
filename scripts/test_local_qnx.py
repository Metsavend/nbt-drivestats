"""Run offline QNX tests in the existing NBT backup VM, never on a radio.

python -B scripts/test_local_qnx.py smoke
python -B scripts/test_local_qnx.py lookup [--db PATH]

Requires the owner's private local VM profile and QNX/LLVM development tree.
All scratch files stay under build/test-qnx. No radio, physical media,
USB forwarding, telematics or guest network interfaces are attached.
"""
import argparse
import sys
from pathlib import Path
from build_local import WORK, LIB, ROOT, compile_local, toolchain

TEST = ROOT / "build/test-qnx"
BASE = WORK / "nbt-carplay-native/upgrade-20261125/decoder/build/qnx-test-baseline.ifs"
SMOKE = r"""
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/pathmgr.h>
#include <sys/stat.h>
#include <signal.h>
#include <spawn.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include "../../tests/clear_qnx.hpp"
#include "ds_clear_ui.hpp"
#include "../../tests/d70_qnx.hpp"
#include "dpf_timing.hpp"
#include "profile_worker.hpp"
#include "../../tests/dpf_request_qnx.hpp"
#include "../../tests/xdrive_qnx.hpp"
#include "xdrive_ui.hpp"
static int check_exit(pid_t pid, int expected) {
    int status;
    if (pid < 0 || waitpid(pid, &status, 0) != pid) {
        printf("DS_WAIT_FAIL %s\n", strerror(errno));
        return 0;
    }
    printf("DS_EXIT %d expected=%d\n", status, expected);
    return WIFEXITED(status) && WEXITSTATUS(status) == expected;
}
int main(void) {
    char probe_path[] = "/boot/bin/ds-probe", loopback[] = "127.0.0.1";
    char worker_path[] = "/boot/bin/ds-worker";
    char *probe[] = {probe_path, loopback, NULL};
    char *worker[] = {worker_path, NULL};
    int i, ok=0;
    pid_t pid;
    if (!check_exit(spawn(probe[0],0,NULL,NULL,probe,environ), 1)) return 3;
    /* This test VM has a writable QNX6 RAM volume at /var, but no BMW ram3.
       Plain /dev/shmem does not support the service's atomic file rename. */
    if (access("/fs/ram3", F_OK) != 0 && pathmgr_symlink("/var/tmp", "/fs/ram3") != 0) {
        perror("DS_RAM_LINK"); return 6;
    }
    if (access("/fs/ram3", W_OK) != 0) {perror("DS_RAM_WRITE");return 7;}
    if (!clear_test::run()) return 8;
    if (!clear_ui_test::run()) return 9;
    if (!d70_test::run()) return 10;
    if (!dpf_timing_test::run()) return 11;
    if (!profile_request_test::run()) return 12;
    if (!dpf_test::run()) return 13;
    if (!xdrive_test::run()) return 14;
    if (!xdrive_ui_test::run()) return 15;
    pid=spawn(worker[0],0,NULL,NULL,worker,environ);
    if (pid < 0) { printf("DS_SPAWN_FAIL %s\n", strerror(errno)); return 4; }
    for (i=0;i<80;i++) {
        char line[256];
        FILE* file;
        usleep(100000);
        file=fopen("/fs/ram3/nbt-ds-state.txt", "r");
        if (file) {
            while (fgets(line,sizeof(line),file))
                if (strncmp(line, "hub_summary=", 12)==0) {ok=1;break;}
            fclose(file);
        }
        if (ok) break;
    }
    printf("DS_WORKER_STATE %d\n", ok);
    kill(pid,SIGTERM);
    if (!check_exit(pid, 0) || !ok) return 5;
    puts("DS_SMOKE_OK");
    return 0;
}
"""

def prepare_clear_ui():
    plugin = (ROOT / "src/idrive/ds_plugin.cpp").read_text(encoding="utf-8")
    sections = [
        ("struct UiEcuFaults {", "static ds_catalog::Catalog"),
        ("static bool loadFaultScan() {", "static long long nowMs() {"),
        ("static long long g_armedAt=", "static void refreshFaultLists(bool force) {"),
        ("static bool onClearDtc(", "static bool onFaultRowClick("),
    ]
    fragments = []
    for begin, end in sections:
        start = plugin.index(begin)
        fragments.append(plugin[start:plugin.index(end, start)])
    template = (ROOT / "tests/clear_ui_qnx.hpp").read_text(encoding="utf-8")
    text = template.replace("// CLEAR_UI_PRODUCTION_HANDLERS", "\n".join(fragments))
    (TEST / "ds_clear_ui.hpp").write_text(text, encoding="utf-8")
    ui=(ROOT/"tests/xdrive_ui_qnx.hpp").read_text(encoding="utf-8")
    for marker,begin,end in [
        ("PARSER", "struct XDriveReading {", "/* A short RAM-only lease"),
        ("FRESHNESS", "if (xdriveValues!=1) g_xdrive.reset();", "parseTelemetrySnapshot();")
    ]:
        start=plugin.index(begin)
        ui=ui.replace("// INSERT_XDRIVE_"+marker,plugin[start:plugin.index(end,start)])
    start=plugin.index('else if (xray && strncmp(line, "xdrive=",')
    ui=ui.replace("// INSERT_XDRIVE_LINES",plugin[start:plugin.index('else if (strncmp(line, "perf_raw=',start)])
    svc=(ROOT/"src/engine/nbt_drivestats_svc.cpp").read_text(encoding="utf-8")
    start=svc.index("const xdrive::Reading& r=g_drive.sample;")
    ui=ui.replace("// INSERT_XDRIVE_OUTPUT",svc[start:svc.index("\n    }",start)])
    (TEST/"xdrive_ui.hpp").write_text(ui,encoding="utf-8")

def run_test(test, db):
    sys.path.insert(0, str(WORK / "nbt-backup-emulator"))
    import test_native_program as vm
    TEST.mkdir(parents=True, exist_ok=True)
    (TEST / "latest.json").write_text("{}\n")
    vm.HERE = TEST
    vm.run_hmi.HERE = TEST
    compile_obj, link = toolchain(TEST)
    program = TEST / ("ds-test-" + test)
    argv = ["test_native_program", "--program", str(program),
            "--baseline", str(BASE), "--cpu", "core2duo", "--timeout", "110",
            "--expect", "DS_" + test.upper() + "_OK"]
    for lib in ("libcpp-ne.so.4", "libm.so.2", "libsocket.so.3"):
        argv.extend(["--library", lib+"="+str(LIB/lib)])
    if test == "smoke":
        compile_local(TEST)
        prepare_clear_ui()
        svc=(ROOT/"src/engine/nbt_drivestats_svc.cpp").read_text(encoding="utf-8")
        body=svc[svc.index("static bool pollDpfView("):svc.index("static dpf_service::Status g_filter")]
        fixture=(ROOT/"tests/dpf_timing_qnx.hpp").read_text(encoding="utf-8")
        (TEST/"dpf_timing.hpp").write_text(fixture.replace("// INSERT_DPF_POLL",body),encoding="utf-8")
        body=svc[svc.index("struct UdsData {"):svc.index("static ds_dpf::View pageRequest(")]
        fixture=(ROOT/"tests/powertrain_requests_qnx.hpp").read_text(encoding="utf-8")
        (TEST/"profile_worker.hpp").write_text(fixture.replace("// INSERT_PROFILE_WORKER",body),encoding="utf-8")
        source = TEST / "ds_smoke.cpp"
        source.write_text(SMOKE, encoding="utf-8")
        link(program.name, [compile_obj(source)], [])
        argv.extend(["--asset", "boot/bin/ds-probe="+str(TEST / "nbt_dpf_probe"),
                     "--asset", "boot/bin/ds-worker="+str(TEST / "nbt_drivestats_svc"),
                     "--expect", "DS_CLEAR_OK",
                     "--expect", "DS_D70_OK",
                     "--expect", "DS_DPF_TIME_OK",
                     "--expect", "DS_PROFILE_REQUESTS_OK",
                     "--expect", "DS_BOOST_OK",
                     "--expect", "DS_REGEN_UI_OK",
                     "--expect", "DS_REGEN_OK",
                     "--expect", "DS_XDRIVE_OK",
                     "--expect", "DS_XDRIVE_UI_OK",
                     "--expect", "DS_CLEAR_UI_OK",
                     "--expect", "ERROR: No HSFZ gateway reachable."])
    else:
        # Exercise the unchanged scan-file parser from this exact plugin, with
        # a synthetic scan at a read-only test path. No access to any ECU.
        original=(ROOT/"src/idrive/ds_plugin.cpp").read_text(encoding="utf-8")
        parser=original[original.index("struct UiEcuFaults {"):original.index("static long long nowMs() {")]
        sample=TEST/"sample-scan.txt"
        sample.write_bytes(b"SCAN 1 57 57 2 2 4\nECU 12 DDE Engine 3\nSGBD 0F1F90\nDTC 290B00 09\nDTC 244C00 08\nDTC 245700 09\nECU 63 HU HeadUnit 1\nSGBD 0F1A30\nDTC B7F80F 08\n")
        source=TEST/"lookup_qnx.cpp"
        text=(ROOT/"tests/lookup_qnx.cpp").read_text(encoding="utf-8").replace("../src/idrive/",(ROOT/"src/idrive").as_posix()+"/")
        source.write_text(text.replace("// SCAN_TEST_INCLUDE", '#define WITH_SCAN_SAMPLE\nconst char* kFaultsFile="/boot/etc/sample-scan.txt";\n'+parser),encoding="utf-8")
        argv.extend(["--asset","boot/etc/sample-scan.txt="+str(sample)])
        link(program.name, [compile_obj(source)], [LIB / "libcpp-ne.so.4", LIB / "libm.so.2"])
        argv.extend(["--asset", "boot/etc/bmw-dtc.bin="+str(db.resolve(strict=True))])
    sys.argv = argv
    vm.main()

if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("test", choices=["smoke","lookup"])
    cli.add_argument("--db", type=Path, default=ROOT / "build/qnx/bmw-dtc.bin")
    params = cli.parse_args()
    run_test(params.test, params.db)

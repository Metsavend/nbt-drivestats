/* SPDX-License-Identifier: GPL-3.0-only
 * nbt_drivestats_svc.cpp - Background service for NBT-DriveStats (QNX 6.5.0 x86).
 *
 * Responsibilities:
 *   1. Reads live BMW CDS telemetry from /fs/ram3/nbt-ds-cds.txt (written by ds_plugin.cpp).
 *   2. Maintains two independent 15-bar Volvo-style fuel consumption ring buffers:
 *        - 1 km interval (15 bars = last 15 km)
 *        - 10 km interval (15 bars = last 150 km)
 *      Persists both to /var/opt/hmi/data/rw/NbtDriveStatsRT/fuel_history.dat.
 *   3. Polls BMW N47 / N57 DDE (0x12) + ZF 8HP EGS (0x18) via read-only HSFZ UDS (0x22).
 *   4. Atomically writes /fs/ram3/nbt-ds-state.txt for ds_plugin.cpp to render on iDrive.
 */
#include "../common/hsfz_ecu.h"
#include "../common/most_uds.hpp"
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static const char* kCdsFile = "/fs/ram3/nbt-ds-cds.txt";
static const char* kCmdFile = "/fs/ram3/nbt-ds-cmd";
static const char* kStateFile = "/fs/ram3/nbt-ds-state.txt";
static const char* kStateTmp = "/fs/ram3/nbt-ds-state.tmp";
static const char* kHistFile = "/var/opt/hmi/data/rw/NbtDriveStatsRT/fuel_history.dat";
static const char* kPerfFile = "/var/opt/hmi/data/rw/NbtDriveStatsRT/perf_best.dat";

static const int kMaxBars = 15;
static volatile sig_atomic_t g_stop = 0;
static MostUds g_mostUds;
static int g_fastPollMs = 1000;

static int udsReadObdPid(int s, uint8_t ecu, uint8_t pid, unsigned char* out, size_t outMax, int ms) {
    if (s < 0) { usleep(g_fastPollMs <= 500 ? 15000 : 60000); return g_mostUds.readObdPid(ecu, pid, out, outMax, ms); }
    return hsfz_read_obd_pid(s, ecu, pid, out, outMax, ms);
}

static int udsReadDid(int s, uint8_t ecu, uint16_t did, unsigned char* out, size_t outMax, int ms) {
    if (s < 0) { usleep(g_fastPollMs <= 500 ? 15000 : 60000); return g_mostUds.readDid(ecu, did, out, outMax, ms); }
    return hsfz_read_did(s, ecu, did, out, outMax, ms);
}

static int udsReadDtcs(int s, uint8_t ecu, uint8_t mask, unsigned int* codes, unsigned char* st, int maxN, int ms) {
    if (s < 0) { usleep(60000); return g_mostUds.readDtcs(ecu, mask, codes, st, maxN, ms); }
    return hsfz_read_dtcs(s, ecu, mask, codes, st, maxN, ms);
}

static int udsClearDtcs(int s, uint8_t ecu, int ms) {
    if (s < 0) { usleep(80000); return g_mostUds.clearDtcs(ecu, ms); }
    return hsfz_clear_dtcs(s, ecu, ms);
}

static int udsStartRoutine(int s, uint8_t ecu, uint16_t rid, int ms) {
    if (s < 0) { usleep(80000); return g_mostUds.startRoutine(ecu, rid, ms); }
    return hsfz_start_routine(s, ecu, rid, ms);
}

static int udsReadDidList(int s, uint8_t ecu, uint16_t did, uint8_t len, unsigned char* out, size_t outMax, int ms) {
    if (s < 0) { usleep(60000); return g_mostUds.readDidList(ecu, did, len, out, outMax, ms); }
    return hsfz_read_did_list(s, ecu, did, len, out, outMax, ms);
}

static void onSig(int) { g_stop = 1; }

static long long nowMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

struct FuelRing {
    double stepKm;           /* 1.0 or 10.0 */
    double bars[kMaxBars];   /* L/100km, index 0 = most recent completed bar; < 0 = empty */
    int count;
    double curDistKm;        /* distance accumulated in current active bucket */
    double curFuelMl;        /* fuel (mL) accumulated in current active bucket */
};

static void ringInit(FuelRing& r, double stepKm) {
    r.stepKm = stepKm;
    r.count = 0;
    r.curDistKm = 0.0;
    r.curFuelMl = 0.0;
    for (int i = 0; i < kMaxBars; ++i) r.bars[i] = -1.0;
}

static void ringPush(FuelRing& r, double l100) {
    if (l100 < 0.0) l100 = 0.0;
    if (l100 > 30.0) l100 = 30.0;
    for (int i = kMaxBars - 1; i > 0; --i) r.bars[i] = r.bars[i - 1];
    r.bars[0] = l100;
    if (r.count < kMaxBars) ++r.count;
}

static bool ringAdd(FuelRing& r, double distKm, double fuelMl) {
    if (distKm <= 0.0) return false;
    r.curDistKm += distKm;
    r.curFuelMl += fuelMl;
    bool pushed = false;
    while (r.curDistKm >= r.stepKm) {
        double frac = r.stepKm / r.curDistKm;
        double usedMl = r.curFuelMl * frac;
        /* mL per stepKm -> L/100km = (usedMl / 1000.0) * (100.0 / stepKm) = usedMl / (10.0 * stepKm) */
        double l100 = usedMl / (10.0 * r.stepKm);
        ringPush(r, l100);
        r.curDistKm -= r.stepKm;
        r.curFuelMl -= usedMl;
        if (r.curFuelMl < 0.0) r.curFuelMl = 0.0;
        pushed = true;
    }
    return pushed;
}

static double ringAvg(const FuelRing& r) {
    if (r.count <= 0) return -1.0;
    double sum = 0.0;
    for (int i = 0; i < r.count; ++i) sum += r.bars[i];
    return sum / (double)r.count;
}

static void saveHistory(const FuelRing& r1, const FuelRing& r10) {
    char tmp[160];
    snprintf(tmp, sizeof(tmp), "%s.tmp", kHistFile);
    FILE* f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "V1\n");
    fprintf(f, "R1 %d %.4f %.4f", r1.count, r1.curDistKm, r1.curFuelMl);
    for (int i = 0; i < kMaxBars; ++i) fprintf(f, " %.2f", r1.bars[i]);
    fprintf(f, "\nR10 %d %.4f %.4f", r10.count, r10.curDistKm, r10.curFuelMl);
    for (int i = 0; i < kMaxBars; ++i) fprintf(f, " %.2f", r10.bars[i]);
    fprintf(f, "\n");
    fclose(f);
    rename(tmp, kHistFile);
}

static void loadHistory(FuelRing& r1, FuelRing& r10) {
    FILE* f = fopen(kHistFile, "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        FuelRing* dst = NULL;
        const char* p = NULL;
        if (strncmp(line, "R1 ", 3) == 0) { dst = &r1; p = line + 3; }
        else if (strncmp(line, "R10 ", 4) == 0) { dst = &r10; p = line + 4; }
        if (!dst || !p) continue;
        char* end = NULL;
        int cnt = (int)strtol(p, &end, 10);
        if (cnt < 0) cnt = 0;
        if (cnt > kMaxBars) cnt = kMaxBars;
        dst->count = cnt;
        dst->curDistKm = strtod(end, &end);
        dst->curFuelMl = strtod(end, &end);
        for (int i = 0; i < kMaxBars; ++i) {
            dst->bars[i] = strtod(end, &end);
        }
    }
    fclose(f);
}

struct CdsData {
    double speedKmh;
    int haveCons;
    unsigned consRaw;
    double avg1;
    double rangeKm;
    double tankL;
    double coolantC;
    double oilC;
    double extC;
};

static bool readCds(CdsData& out) {
    FILE* f = fopen(kCdsFile, "r");
    if (!f) return false;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "speed=", 6) == 0) out.speedKmh = atof(line + 6);
        else if (strncmp(line, "cons=", 5) == 0) { out.consRaw = (unsigned)strtoul(line + 5, NULL, 10); out.haveCons = 1; }
        else if (strncmp(line, "avg1=", 5) == 0) out.avg1 = atof(line + 5);
        else if (strncmp(line, "range=", 6) == 0) out.rangeKm = atof(line + 6);
        else if (strncmp(line, "tank=", 5) == 0) out.tankL = atof(line + 5);
        else if (strncmp(line, "coolant=", 8) == 0) out.coolantC = atof(line + 8);
        else if (strncmp(line, "oil=", 4) == 0) out.oilC = atof(line + 4);
        else if (strncmp(line, "ext=", 4) == 0) out.extC = atof(line + 4);
    }
    fclose(f);
    return true;
}

struct UdsData {
    bool connected;
    char zgwIp[32];
    double sootG;
    double ashG;
    double dpfTempC;
    double lastRegenKm;
    int regenActive;
    double boostBar;
    double railBar;
    double battV;
    double battCurrentA;
    double battSocPct;
    double battTempC;
    double egsOilC;
    char egsGear[16];
    char egsLockup[16];
    double iatC;
    double ambC;
    int cylCount;
    double injCorr[6];
    bool dtcScanned;
    int dtcCount;
    char dtcEcu[6][8];
    unsigned int dtcCode[6];
    unsigned char dtcStatus[6];
    bool probeDone;
    char probeSummary[1024];
};

static void runDidProbe(UdsData& u) {
    char err[64];
    bool useMost = g_mostUds.ready();
    int s = -1;
    if (!useMost) {
        if (u.zgwIp[0]) s = hsfz_connect(u.zgwIp, HSFZ_PORT, 800, err, sizeof(err));
        if (s < 0) {
            char disc[32] = "";
            if (hsfz_discover_zgw(disc, sizeof(disc), 600))
                s = hsfz_connect(disc, HSFZ_PORT, 800, err, sizeof(err));
        }
        if (s < 0) return;
    }

    size_t pos = 0;
    pos += (size_t)snprintf(u.probeSummary + pos, sizeof(u.probeSummary) - pos,
                            "via=%s", useMost ? "MOST" : "HSFZ");

    unsigned char b[32];
    FILE* plog = fopen("/fs/ram3/nbt-ds-probe.log", "w");
    if (plog) fprintf(plog, "=== DriveStats Read-Only UDS/OBD Probe (via=%s) ===\n", useMost ? "MOST" : "HSFZ");

    static const uint8_t kObdPids[] = {
        0x04, 0x05, 0x0B, 0x0C, 0x0F, 0x10, 0x11, 0x23, 0x33, 0x3C, 0x42, 0x46, 0x5C, 0x6B, 0x78, 0x7A, 0x7C
    };
    for (size_t i = 0; i < sizeof(kObdPids); ++i) {
        int n = udsReadObdPid(s, HSFZ_ECU_DDE, kObdPids[i], b, sizeof(b), 250);
        if (n > 0) {
            if (plog) {
                fprintf(plog, "OBD P%02X (%d B):", kObdPids[i], n);
                for (int j = 0; j < n && j < 16; ++j) fprintf(plog, " %02X", b[j]);
                fprintf(plog, "\n");
            }
            if (pos + 24 < sizeof(u.probeSummary)) {
                pos += (size_t)snprintf(u.probeSummary + pos, sizeof(u.probeSummary) - pos, " P%02X=", kObdPids[i]);
                for (int j = 0; j < n && j < 4 && pos + 4 < sizeof(u.probeSummary); ++j)
                    pos += (size_t)snprintf(u.probeSummary + pos, sizeof(u.probeSummary) - pos, "%02X", b[j]);
            }
        }
    }

    struct ProbeItem { uint8_t ecu; uint16_t did; };
    static const ProbeItem kDids[] = {
        /* DDE 0x12: Bosch DDE7/DDE8 known F-series ranges (DPF, injectors, IBS, rail, boost) */
        {0x12, 0x4021}, {0x12, 0x4022}, {0x12, 0x4023}, {0x12, 0x402A}, {0x12, 0x402B}, {0x12, 0x402C},
        {0x12, 0x4501}, {0x12, 0x4511}, {0x12, 0x4512}, {0x12, 0x4513}, {0x12, 0x4514}, {0x12, 0x4515}, {0x12, 0x4516},
        {0x12, 0x4601}, {0x12, 0x4602}, {0x12, 0x4603}, {0x12, 0x4604}, {0x12, 0x4605}, {0x12, 0x4606},
        {0x12, 0x4201}, {0x12, 0x4202}, {0x12, 0x4203}, {0x12, 0x4204}, {0x12, 0x4205}, {0x12, 0x4206},
        /* JBBF (0x00) & FEM/BDC (0x40): Battery IBS SoC%, Current, Temp */
        {0x00, 0x4020}, {0x00, 0x4021}, {0x00, 0x4022}, {0x00, 0x4023}, {0x00, 0x4024}, {0x00, 0xD100}, {0x00, 0xD101},
        {0x40, 0x4020}, {0x40, 0x4021}, {0x40, 0x4022}, {0x40, 0x4023}, {0x40, 0xD100}, {0x40, 0xD101},
        {0x12, 0x4207}, {0x12, 0x4208}, {0x12, 0x4209}, {0x12, 0x420A}, {0x12, 0x420B}, {0x12, 0x420C},
        /* MEVD172 petrol (N20/N55/S55) & DDE7 list DIDs (ref: Kamil Bugla / myNBT-iD4-Apps, GPL-3.0) */
        {0x12, 0x4300}, {0x12, 0x4402}, {0x12, 0x4807}, {0x12, 0x4AB1}, {0x12, 0x580F},
        {0x12, 0x4841}, {0x12, 0x4CF0},
        {0x12, 0x4301}, {0x12, 0x4302}, {0x12, 0x4303}, {0x12, 0x4304}, {0x12, 0x4305}, {0x12, 0x4306},
        {0x12, 0x4403}, {0x12, 0x4404}, {0x12, 0x4405}, {0x12, 0x4406},
        {0x12, 0x4600}, {0x12, 0x4601}, {0x12, 0x4602}, {0x12, 0x4603}, {0x12, 0x4604}, {0x12, 0x4605},
        {0x12, 0x4A00}, {0x12, 0x4A01}, {0x12, 0x4A02}, {0x12, 0x4A03}, {0x12, 0x4A04},
        {0x12, 0xD000}, {0x12, 0xD001}, {0x12, 0xD002}, {0x12, 0xD003}, {0x12, 0xD004}, {0x12, 0xD005},
        {0x12, 0xD006}, {0x12, 0xD007}, {0x12, 0xD008}, {0x12, 0xD010}, {0x12, 0xD011}, {0x12, 0xD012},
        {0x12, 0xD013}, {0x12, 0xD014}, {0x12, 0xD015}, {0x12, 0xD020}, {0x12, 0xD100}, {0x12, 0xD101},
        /* EGS 0x18 (ZF 8HP ATF oil temp & live status) */
        {0x18, 0x2000}, {0x18, 0x2004}, {0x18, 0x2005}, {0x18, 0x2006}, {0x18, 0x2007}, {0x18, 0x2008},
        {0x18, 0x2010}, {0x18, 0x2015}, {0x18, 0x201A}, {0x18, 0x4003}, {0x18, 0x4004}, {0x18, 0x4005},
        {0x18, 0xD000}, {0x18, 0xD006}, {0x18, 0xD007}, {0x18, 0xD010}, {0x18, 0xDA12},
        /* JBBF 0x00 / ZGW 0x10 / CAS 0x40 (Battery IBS SoC / Current) */
        {0x00, 0x4002}, {0x00, 0x4003}, {0x00, 0x4004}, {0x00, 0x4005}, {0x00, 0xD002}, {0x00, 0xD003},
        {0x10, 0x4000}, {0x10, 0x4001}, {0x10, 0xD000}, {0x10, 0xD001},
        {0x40, 0x4001}, {0x40, 0x4002}, {0x40, 0xD001}, {0x40, 0xD002},
        /* VTG 0x19 (xDrive ATC35L/ATC45L live clutch engagement / torque / wear) */
        {0x19, 0x2000}, {0x19, 0x2001}, {0x19, 0x2002}, {0x19, 0x2003}, {0x19, 0x2004},
        {0x19, 0x4000}, {0x19, 0x4001}, {0x19, 0x4002}, {0x19, 0x4003},
        {0x19, 0xD000}, {0x19, 0xD001}, {0x19, 0xD002}, {0x19, 0xD003}
    };
    for (size_t i = 0; i < sizeof(kDids) / sizeof(kDids[0]); ++i) {
        int n = udsReadDid(s, kDids[i].ecu, kDids[i].did, b, sizeof(b), 200);
        if (n > 0) {
            if (plog) {
                fprintf(plog, "UDS %02X:%04X (%d B):", kDids[i].ecu, kDids[i].did, n);
                for (int j = 0; j < n && j < 16; ++j) fprintf(plog, " %02X", b[j]);
                fprintf(plog, "\n");
            }
            if (pos + 24 < sizeof(u.probeSummary)) {
                pos += (size_t)snprintf(u.probeSummary + pos, sizeof(u.probeSummary) - pos,
                                        " %02X:%04X=", kDids[i].ecu, kDids[i].did);
                for (int j = 0; j < n && j < 6 && pos + 4 < sizeof(u.probeSummary); ++j)
                    pos += (size_t)snprintf(u.probeSummary + pos, sizeof(u.probeSummary) - pos, "%02X", b[j]);
            }
        }
    }
    if (plog) fclose(plog);
    if (s >= 0) close(s);
    u.probeDone = true;
    printf("[DriveStats Probe] %s\n", u.probeSummary);
    fflush(stdout);
}

static void pollUds(UdsData& u, bool includeSlow) {
    char err[64];
    bool useMost = g_mostUds.ready();
    int s = -1;
    if (!useMost) {
        if (u.zgwIp[0]) s = hsfz_connect(u.zgwIp, HSFZ_PORT, 800, err, sizeof(err));
        if (s < 0) {
            char disc[32] = "";
            if (hsfz_discover_zgw(disc, sizeof(disc), 600)) {
                s = hsfz_connect(disc, HSFZ_PORT, 800, err, sizeof(err));
                if (s >= 0) snprintf(u.zgwIp, sizeof(u.zgwIp), "%s", disc);
            }
        }
        if (s < 0) {
            u.zgwIp[0] = '\0';
            u.connected = false;
            return;
        }
    }

    unsigned char b[32];
    int n;
    bool any = false;
    static int baroKpa = 100;

    /* === FAST LIVE TIER: Boost, Rail, ZF 8HP Gear (+ BattV & Lockup when >= 1s or slow cycle) === */
    const bool turboFast = (g_fastPollMs <= 500) && !includeSlow;
    n = udsReadObdPid(s, HSFZ_ECU_DDE, 0x0B, b, sizeof(b), turboFast ? 180 : 350);
    if (n >= 1) {
        u.boostBar = ((double)b[0] - (double)baroKpa) * 0.01;
        any = true;
    } else {
        /* Petrol BMW (MEVD172: N20/N55/S55) fallback DID 0x4205 (raw * 0.078125 hPa; ref: myNBT-iD4-Apps) */
        n = udsReadDid(s, HSFZ_ECU_DDE, 0x4205, b, sizeof(b), turboFast ? 180 : 350);
        if (n >= 2) {
            double hpa = (double)(((unsigned)b[0] << 8) | b[1]) * 0.078125;
            if (hpa >= 200.0 && hpa <= 4500.0) {
                u.boostBar = (hpa - (double)baroKpa * 10.0) * 0.001;
                any = true;
            }
        }
    }
    n = udsReadObdPid(s, HSFZ_ECU_DDE, 0x23, b, sizeof(b), turboFast ? 180 : 350);
    if (n >= 2) { u.railBar = (((unsigned)b[0] << 8) | b[1]) * 0.1; any = true; }
    if (!turboFast) {
        n = udsReadObdPid(s, HSFZ_ECU_DDE, 0x42, b, sizeof(b), 350);
        if (n >= 2) { u.battV = (((unsigned)b[0] << 8) | b[1]) * 0.001; any = true; }
    }

    n = udsReadDid(s, HSFZ_ECU_EGS, 0x4004, b, sizeof(b) - 1, turboFast ? 180 : 350);
    if (n >= 1) {
        b[n] = 0;
        const char* gs = (const char*)b;
        if (gs[0] >= '1' && gs[0] <= '8') snprintf(u.egsGear, sizeof(u.egsGear), "%cG", gs[0]);
        else if (strstr(gs, "R") || strstr(gs, "r")) snprintf(u.egsGear, sizeof(u.egsGear), "R");
        else if (strstr(gs, "N") || strstr(gs, "n")) snprintf(u.egsGear, sizeof(u.egsGear), "N");
        else if (strstr(gs, "P") || strstr(gs, "p")) snprintf(u.egsGear, sizeof(u.egsGear), "P");
        else snprintf(u.egsGear, sizeof(u.egsGear), "%.6s", gs);
        any = true;
    }

    n = udsReadDid(s, HSFZ_ECU_EGS, 0x4003, b, sizeof(b) - 1, 350);
    if (n >= 2) {
        b[n] = 0;
        const char* lk = (const char*)b;
        if (strstr(lk, "geschlossen") || strstr(lk, "zu") || strstr(lk, "LOCK"))
            snprintf(u.egsLockup, sizeof(u.egsLockup), "LOCK");
        else if (strstr(lk, "schlupf") || strstr(lk, "geregelt") || strstr(lk, "SLIP"))
            snprintf(u.egsLockup, sizeof(u.egsLockup), "SLIP");
        else if (strstr(lk, "geoeffnet") || strstr(lk, "offen") || strstr(lk, "OPEN"))
            snprintf(u.egsLockup, sizeof(u.egsLockup), "OPEN");
        else
            snprintf(u.egsLockup, sizeof(u.egsLockup), "%.6s", lk);
        any = true;
    }

    if (!includeSlow) {
        if (s >= 0) close(s);
        if (any) u.connected = true;
        return;
    }

    /* === SLOW 10s DIAGNOSTICS TIER: Baro, DPF, Temps, EGS Oil, Injectors, IBS === */
    n = udsReadObdPid(s, HSFZ_ECU_DDE, 0x33, b, sizeof(b), 500);
    if (n >= 1 && b[0] >= 70 && b[0] <= 115) {
        baroKpa = (int)b[0];
        any = true;
    } else {
        /* Petrol BMW (MEVD172) fallback ambient pressure DID 0x4201 (raw * 0.0390625 hPa; ref: myNBT-iD4-Apps) */
        n = udsReadDid(s, HSFZ_ECU_DDE, 0x4201, b, sizeof(b), 500);
        if (n >= 2) {
            double kpa = (double)(((unsigned)b[0] << 8) | b[1]) * 0.00390625;
            if (kpa >= 50.0 && kpa <= 115.0) { baroKpa = (int)(kpa + 0.5); any = true; }
        }
    }
    n = udsReadObdPid(s, HSFZ_ECU_DDE, 0x3C, b, sizeof(b), 500);
    if (n >= 2) { u.dpfTempC = (((unsigned)b[0] << 8) | b[1]) * 0.1 - 40.0; any = true; }
    n = udsReadObdPid(s, HSFZ_ECU_DDE, 0x0F, b, sizeof(b), 500);
    if (n >= 1) { u.iatC = (double)b[0] - 40.0; any = true; }
    n = udsReadObdPid(s, HSFZ_ECU_DDE, 0x46, b, sizeof(b), 500);
    if (n >= 1) { u.ambC = (double)b[0] - 40.0; any = true; }

    /* DDE 0x12: DPF soot mass (try 0x4530 then 0x5821) */
    n = udsReadDid(s, HSFZ_ECU_DDE, 0x4530, b, sizeof(b), 600);
    if (n < 2) n = udsReadDid(s, HSFZ_ECU_DDE, 0x5821, b, sizeof(b), 600);
    if (n >= 2) { u.sootG = (((unsigned)b[0] << 8) | b[1]) * 0.01; any = true; }

    /* DDE 0x12: DPF ash mass */
    n = udsReadDid(s, HSFZ_ECU_DDE, 0x4531, b, sizeof(b), 600);
    if (n < 2) n = udsReadDid(s, HSFZ_ECU_DDE, 0x5822, b, sizeof(b), 600);
    if (n >= 2) { u.ashG = (((unsigned)b[0] << 8) | b[1]) * 0.01; any = true; }

    /* DDE 0x12: Exhaust temp before DPF */
    n = udsReadDid(s, HSFZ_ECU_DDE, 0x4532, b, sizeof(b), 600);
    if (n < 2) n = udsReadDid(s, HSFZ_ECU_DDE, 0x5824, b, sizeof(b), 600);
    if (n >= 2) { u.dpfTempC = (((unsigned)b[0] << 8) | b[1]) * 0.1 - 273.15; any = true; }

    /* DDE 0x12: Distance since last regen */
    n = udsReadDid(s, HSFZ_ECU_DDE, 0x4534, b, sizeof(b), 600);
    if (n < 2) n = udsReadDid(s, HSFZ_ECU_DDE, 0x5826, b, sizeof(b), 600);
    if (n >= 2) { u.lastRegenKm = (double)(((unsigned)b[0] << 8) | b[1]); any = true; }

    /* DDE 0x12: Regen active status */
    n = udsReadDid(s, HSFZ_ECU_DDE, 0x4535, b, sizeof(b), 600);
    if (n < 1) n = udsReadDid(s, HSFZ_ECU_DDE, 0x5825, b, sizeof(b), 600);
    if (n >= 1) { u.regenActive = (b[0] != 0) ? 1 : 0; any = true; }

    /* DDE 0x12: Fallback Boost / Rail / Battery DIDs */
    n = udsReadDid(s, HSFZ_ECU_DDE, 0x5803, b, sizeof(b), 500);
    if (n >= 2) { u.boostBar = (((unsigned)b[0] << 8) | b[1]) * 0.001; any = true; }
    n = udsReadDid(s, HSFZ_ECU_DDE, 0x5805, b, sizeof(b), 500);
    if (n >= 2) { u.railBar = (((unsigned)b[0] << 8) | b[1]) * 0.1; any = true; }
    n = udsReadDid(s, HSFZ_ECU_DDE, 0x580D, b, sizeof(b), 500);
    if (n >= 2) { u.battV = (((unsigned)b[0] << 8) | b[1]) * 0.001; any = true; }

    /* EGS 0x18: ZF 8HP Gearbox oil temp */
    n = udsReadDid(s, HSFZ_ECU_EGS, 0x5903, b, sizeof(b), 600);
    if (n < 1) n = udsReadDid(s, HSFZ_ECU_EGS, 0x5904, b, sizeof(b), 600);
    if (n >= 1) { u.egsOilC = (double)b[0] - 40.0; any = true; }

    /* DDE 0x12: Injector smooth-running corrections (4-cyl N47 or 6-cyl N57, signed 16-bit * 0.01 mg/hub) */
    int foundCyls = 0;
    for (int ci = 0; ci < 6; ++ci) {
        unsigned short did = (unsigned short)(0x5811 + ci);
        n = udsReadDid(s, HSFZ_ECU_DDE, did, b, sizeof(b), 500);
        if (n >= 2) {
            int16_t sv = (int16_t)(((unsigned)b[0] << 8) | b[1]);
            u.injCorr[ci] = (double)sv * 0.01;
            foundCyls = ci + 1;
            any = true;
        }
    }
    /* DDE7 N47/N57 fallback via F303 temporary list: 0x5956 (Epm_numCyl) & 0x5591..0x5596 (injectors).
     * Ref: myNBT-iD4-Apps PR #73 (GPL-3.0). */
    if (foundCyls == 0) {
        int maxCyl = (u.cylCount == 6) ? 6 : 4;
        n = udsReadDidList(s, HSFZ_ECU_DDE, 0x5956, 1, b, sizeof(b), 500);
        if (n >= 1 && (b[0] == 4 || b[0] == 6)) {
            maxCyl = (int)b[0];
            u.cylCount = maxCyl;
        }
        for (int ci = 0; ci < maxCyl; ++ci) {
            unsigned short did = (unsigned short)(0x5591 + ci);
            n = udsReadDidList(s, HSFZ_ECU_DDE, did, 2, b, sizeof(b), 500);
            if (n >= 2) {
                int16_t sv = (int16_t)(((unsigned)b[0] << 8) | b[1]);
                double v = (double)sv * 0.01;
                if (v >= -10.0 && v <= 10.0) {
                    u.injCorr[ci] = v;
                    foundCyls = ci + 1;
                    any = true;
                }
            }
        }
    }
    if (foundCyls >= 6) u.cylCount = 6;
    else if (foundCyls >= 4) u.cylCount = 4;
    else if (u.cylCount == 0) u.cylCount = 4;

    /* Battery IBS (SoC / Current / Temp from DDE/FEM):
     * DDE7 N47/N57 reports Battery SoC % at byte 17 of DID 0x4023 (ref: myNBT-iD4-Apps PR #73). */
    n = udsReadDid(s, HSFZ_ECU_DDE, 0x4023, b, sizeof(b), 600);
    if (n >= 18 && b[17] <= 100) {
        u.battSocPct = (double)b[17];
        any = true;
    } else {
        n = udsReadDid(s, HSFZ_ECU_DDE, 0x5840, b, sizeof(b), 500);
        if (n >= 1 && b[0] <= 100) { u.battSocPct = (double)b[0]; any = true; }
    }
    n = udsReadDid(s, HSFZ_ECU_DDE, 0x5841, b, sizeof(b), 500);
    if (n >= 2) {
        int16_t sv = (int16_t)(((unsigned)b[0] << 8) | b[1]);
        u.battCurrentA = (double)sv * 0.1;
        any = true;
    }
    n = udsReadDid(s, HSFZ_ECU_DDE, 0x5842, b, sizeof(b), 500);
    if (n >= 1) { u.battTempC = (double)b[0] - 40.0; any = true; }

    if (s >= 0) close(s);
    u.connected = any;
}

static const char* const kFaultsFile = "/fs/ram3/nbt-ds-faults.txt";
static const char* const kFaultsTmp  = "/fs/ram3/nbt-ds-faults.tmp";
static const char* const kClearFile  = "/fs/ram3/nbt-ds-clear.txt";
static const char* const kRegenFile  = "/fs/ram3/nbt-ds-regen.txt";

struct EcuFaultRec {
    unsigned char addr;
    char tag[10];
    char name[28];
    bool responded;
    unsigned int sgbd;
    int count;
    unsigned int codes[32];
    unsigned char status[32];
};

static void writeFaultsFile(int state, int done, int total, const EcuFaultRec* recs, int nRecs) {
    FILE* f = fopen(kFaultsTmp, "w");
    if (!f) return;
    int found = 0, faulty = 0, totalDtcs = 0;
    for (int i = 0; i < nRecs; ++i) {
        if (!recs[i].responded) continue;
        ++found;
        if (recs[i].count > 0) { ++faulty; totalDtcs += recs[i].count; }
    }
    fprintf(f, "SCAN %d %d %d %d %d %d\n", state, done, total, found, faulty, totalDtcs);
    /* Write faulty modules first, then OK modules */
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < nRecs; ++i) {
            if (!recs[i].responded) continue;
            if ((pass == 0) != (recs[i].count > 0)) continue;
            fprintf(f, "ECU %02X %s %s %d\n", (unsigned)recs[i].addr, recs[i].tag, recs[i].name, recs[i].count);
            if (recs[i].sgbd) {
                fprintf(f, "SGBD %06X\n", recs[i].sgbd & 0xFFFFFFu);
            }
            for (int j = 0; j < recs[i].count; ++j) {
                fprintf(f, "DTC %06X %02X\n", recs[i].codes[j] & 0xFFFFFFu, (unsigned)recs[i].status[j]);
            }
        }
    }
    fclose(f);
    rename(kFaultsTmp, kFaultsFile);
}

static unsigned int parseSgbdF150(const unsigned char* b, int n) {
    if (!b || n < 3) return 0;
    if (b[0] == 0x0F) return ((unsigned int)b[0] << 16) | ((unsigned int)b[1] << 8) | (unsigned int)b[2];
    if (n >= 4 && b[0] == 0x00 && b[1] == 0x0F)
        return ((unsigned int)b[1] << 16) | ((unsigned int)b[2] << 8) | (unsigned int)b[3];
    return ((unsigned int)b[0] << 16) | ((unsigned int)b[1] << 8) | (unsigned int)b[2];
}

static void scanDtcs(UdsData& u) {
    char err[64];
    bool useMost = g_mostUds.ready();
    int s = -1;
    if (!useMost) {
        if (u.zgwIp[0]) s = hsfz_connect(u.zgwIp, HSFZ_PORT, 800, err, sizeof(err));
        if (s < 0) {
            char disc[32] = "";
            if (hsfz_discover_zgw(disc, sizeof(disc), 600))
                s = hsfz_connect(disc, HSFZ_PORT, 800, err, sizeof(err));
        }
        if (s < 0) s = hsfz_connect("169.254.199.99", HSFZ_PORT, 600, err, sizeof(err));
    }

    struct Target { unsigned char ecu; const char* tag; const char* name; };
    static const Target kTargets[] = {
        /* Core powertrain & chassis (all BMW F-Series & MINI F56) */
        {0x12, "DDE",   "Engine"},
        {0x13, "DME2",  "EngineBank2"},
        {0x18, "EGS",   "Gearbox"},
        {0x19, "VTG",   "xDrive"},
        {0x29, "DSC",   "Stability"},
        {0x2A, "EMF",   "ParkingBrake"},
        {0x30, "EPS",   "Steering"},
        {0x1C, "ICM",   "Chassis"},
        {0x17, "EKP",   "FuelPump"},
        {0x0B, "SCR",   "AdBlue"},
        {0x0F, "GHAS",  "ActiveDiff"},
        {0x0E, "SVT",   "Servotronic"},
        {0x16, "AL",    "ActiveSteer"},
        {0x2B, "HSR",   "RearSteer"},
        {0x38, "EHC",   "AirSusp"},
        {0x39, "VDM",   "DynChassis"},
        {0x76, "EDC",   "Dampers"},
        {0x5E, "GWS",   "GearSelector"},
        {0x20, "RDC",   "TyrePressure"},
        /* Body, safety, access & climate */
        {0x01, "ACSM",  "Airbag"},
        {0x00, "JBBF",  "JunctionBox"},
        {0x10, "ZGW",   "Gateway"},
        {0x40, "CAS",   "CAS_FEM_BDC"},
        {0x72, "FRM",   "FRM_REM"},
        {0x02, "SZL",   "SteerColumn"},
        {0x78, "IHKA",  "Climate"},
        {0x79, "FKA",   "RearClimate"},
        {0x0D, "HKFM",  "Tailgate"},
        {0x6B, "HKL",   "TailgateAlt"},
        {0x56, "FZD",   "Roof"},
        {0x24, "CVM",   "Convertible"},
        {0x50, "SINE",  "AlarmSiren"},
        {0x71, "AHM",   "TowHitch"},
        {0x6D, "SMFA",  "DriverSeat"},
        {0x6E, "SMBF",  "PassSeat"},
        /* Lighting */
        {0x41, "STML",  "HeadlightL"},
        {0x42, "STMR",  "HeadlightR"},
        {0x43, "FLEL",  "LEDModuleL"},
        {0x44, "FLER",  "LEDModuleR"},
        {0x5F, "FLA",   "HighBeam"},
        /* Displays, audio & telematics */
        {0x60, "KOMBI", "Cluster"},
        {0x3D, "HUD",   "HeadUpDisplay"},
        {0x63, "HU",    "HeadUnit"},
        {0x67, "ZBE",   "iDriveKnob"},
        {0x35, "TBX",   "Touchbox"},
        {0x37, "AMP",   "Amplifier"},
        {0x3F, "ASD",   "ActiveSound"},
        {0x61, "TCB",   "Telematics"},
        {0x36, "CBX",   "ComboxMedia"},
        {0x26, "RSE",   "RearEnt"},
        /* Driver assistance & parking */
        {0x64, "PDC",   "ParkingSensors"},
        {0x2C, "PMA",   "ParkAssist"},
        {0x06, "TRSVC", "Cameras"},
        {0x5D, "KAFAS", "DriverCam"},
        {0x08, "SWW",   "BlindSpot"},
        {0x21, "ACC",   "RadarCruise"},
        {0x57, "NVE",   "NightVision"}
    };
    const int kN = (int)(sizeof(kTargets) / sizeof(kTargets[0]));
    static EcuFaultRec recs[64];
    memset(recs, 0, sizeof(recs));
    for (int i = 0; i < kN; ++i) {
        recs[i].addr = kTargets[i].ecu;
        snprintf(recs[i].tag, sizeof(recs[i].tag), "%s", kTargets[i].tag);
        snprintf(recs[i].name, sizeof(recs[i].name), "%s", kTargets[i].name);
    }

    writeFaultsFile(2, 0, kN, recs, kN); /* state=2: scanning */
    u.dtcCount = 0;

    for (int t = 0; t < kN; ++t) {
        int n = -1;
        unsigned char sgbdBuf[16];
        if (kTargets[t].ecu == HSFZ_ECU_HU) {
            int hs = hsfz_connect("127.0.0.1", HSFZ_PORT, 350, err, sizeof(err));
            if (hs >= 0) {
                n = hsfz_read_dtcs(hs, HSFZ_ECU_HU, 0x0C, recs[t].codes, recs[t].status, 32, 600);
                if (n >= 0) {
                    int sn = hsfz_read_did(hs, HSFZ_ECU_HU, 0xF150, sgbdBuf, sizeof(sgbdBuf), 250);
                    if (sn >= 3) recs[t].sgbd = parseSgbdF150(sgbdBuf, sn);
                }
                close(hs);
            }
        } else if (useMost || s >= 0) {
            int ms = (kTargets[t].ecu == HSFZ_ECU_DDE || kTargets[t].ecu == HSFZ_ECU_EGS) ? 650 : 200;
            n = udsReadDtcs(s, kTargets[t].ecu, 0x0C, recs[t].codes, recs[t].status, 32, ms);
            if (n < 0 && (kTargets[t].ecu == HSFZ_ECU_DDE || kTargets[t].ecu == HSFZ_ECU_EGS)) {
                n = udsReadDtcs(s, kTargets[t].ecu, 0x0F, recs[t].codes, recs[t].status, 32, 650);
            }
            if (n >= 0) {
                int sn = udsReadDid(s, kTargets[t].ecu, 0xF150, sgbdBuf, sizeof(sgbdBuf), 220);
                if (sn >= 3) recs[t].sgbd = parseSgbdF150(sgbdBuf, sn);
            }
        }
        if (n >= 0) {
            recs[t].responded = true;
            recs[t].count = n > 32 ? 32 : n;
            for (int i = 0; i < recs[t].count && u.dtcCount < 6; ++i) {
                snprintf(u.dtcEcu[u.dtcCount], sizeof(u.dtcEcu[0]), "%s", recs[t].tag);
                u.dtcCode[u.dtcCount] = recs[t].codes[i];
                u.dtcStatus[u.dtcCount] = recs[t].status[i];
                ++u.dtcCount;
            }
        }
        if ((t & 3) == 3) writeFaultsFile(2, t + 1, kN, recs, kN);
        usleep(25000);
    }
    writeFaultsFile(1, kN, kN, recs, kN); /* state=1: done */
    u.dtcScanned = true;
    if (s >= 0) close(s);
}

static void writeClearStatus(const char* status, const char* msg) {
    FILE* f = fopen(kClearFile, "w");
    if (!f) return;
    fprintf(f, "%s %s\n", status, msg);
    fclose(f);
    chmod(kClearFile, 0644);
}

static void writeRegenStatus(const char* status, const char* msg) {
    FILE* f = fopen(kRegenFile, "w");
    if (!f) return;
    fprintf(f, "%s %s\n", status, msg);
    fclose(f);
    chmod(kRegenFile, 0644);
}

static void dpfRegenCmd(UdsData& u) {
    char err[64];
    bool useMost = g_mostUds.ready();
    int s = -1;
    if (!useMost) {
        if (u.zgwIp[0]) s = hsfz_connect(u.zgwIp, HSFZ_PORT, 800, err, sizeof(err));
        if (s < 0) {
            char disc[32] = "";
            if (hsfz_discover_zgw(disc, sizeof(disc), 600)) {
                s = hsfz_connect(disc, HSFZ_PORT, 800, err, sizeof(err));
                if (s >= 0) snprintf(u.zgwIp, sizeof(u.zgwIp), "%s", disc);
            }
        }
        if (s < 0) {
            writeRegenStatus("ERR", "No diagnostic connection (ZGW/MOST unreachable).");
            return;
        }
    }
    /* Known Bosch DDE7/DDE8 F-series Request DPF Regeneration Routine IDs (UDS 0x31 01) */
    static const uint16_t kRids[] = { 0xAB91, 0xF001, 0x0206 };
    char detail[160] = "";
    bool ok = false;
    uint16_t okRid = 0;
    for (size_t i = 0; i < sizeof(kRids) / sizeof(kRids[0]); ++i) {
        int rc = udsStartRoutine(s, HSFZ_ECU_DDE, kRids[i], 1500);
        if (rc == 0) {
            ok = true;
            okRid = kRids[i];
            break;
        }
        char item[32];
        if (rc < -1) snprintf(item, sizeof(item), " %04X:NRC%02X", (unsigned)kRids[i], (unsigned)(-rc));
        else snprintf(item, sizeof(item), " %04X:TO", (unsigned)kRids[i]);
        if (strlen(detail) + strlen(item) + 1 < sizeof(detail)) strcat(detail, item);
    }
    if (s >= 0) close(s);
    if (ok) {
        char msg[160];
        snprintf(msg, sizeof(msg), "DPF regeneration requested (DDE 0x%04X)! Drive steadily (>60 km/h, coolant >75C, fuel >10L).", (unsigned)okRid);
        writeRegenStatus("OK", msg);
    } else {
        char msg[192];
        snprintf(msg, sizeof(msg), "DDE did not accept regen request:%s", detail);
        writeRegenStatus("ERR", msg);
    }
}

static void clearDtcsCmd(UdsData& u, const CdsData& cds, const char* arg) {
    /* Hard safety interlock: NEVER clear fault memory while moving! */
    if (cds.speedKmh > 0.5) {
        writeClearStatus("ERR", "Vehicle is moving! Stop car, shift to Park (P), ignition ON / engine OFF.");
        return;
    }
    char err[64];
    bool useMost = g_mostUds.ready();
    int s = -1;
    if (!useMost) {
        if (u.zgwIp[0]) s = hsfz_connect(u.zgwIp, HSFZ_PORT, 800, err, sizeof(err));
        if (s < 0) {
            if (hsfz_discover_zgw(u.zgwIp, sizeof(u.zgwIp), 800))
                s = hsfz_connect(u.zgwIp, HSFZ_PORT, 800, err, sizeof(err));
        }
    }
    int okCount = 0, tryCount = 0;
    char failDetail[96] = "";
    size_t fpos = 0;
    if (arg && strncmp(arg, "all", 3) == 0) {
        /* Clear every ECU that had faults in the last scan (read from kFaultsFile) */
        FILE* ff = fopen(kFaultsFile, "r");
        unsigned char addrs[64];
        int nAddrs = 0;
        if (ff) {
            char line[128];
            while (fgets(line, sizeof(line), ff) && nAddrs < 64) {
                unsigned int addr = 0;
                int cnt = 0;
                char tag[16], nm[48];
                if (strncmp(line, "ECU ", 4) == 0) {
                    /* Last token on ECU line is fault count */
                    char* lastSp = strrchr(line, ' ');
                    if (lastSp && sscanf(line, "ECU %x %15s", &addr, tag) == 2 && sscanf(lastSp + 1, "%d", &cnt) == 1 && cnt > 0) {
                        (void)nm;
                        addrs[nAddrs++] = (unsigned char)addr;
                    }
                }
            }
            fclose(ff);
        }
        for (int i = 0; i < nAddrs; ++i) {
            ++tryCount;
            int rc = -1;
            if (addrs[i] == HSFZ_ECU_HU) {
                int hs = hsfz_connect("127.0.0.1", HSFZ_PORT, 400, err, sizeof(err));
                if (hs >= 0) { rc = hsfz_clear_dtcs(hs, HSFZ_ECU_HU, 1500); close(hs); }
            } else if (useMost || s >= 0) {
                rc = udsClearDtcs(s, addrs[i], 1500);
            }
            if (rc == 0) ++okCount;
            else if (fpos + 16 < sizeof(failDetail)) {
                if (rc < -1) fpos += (size_t)snprintf(failDetail + fpos, sizeof(failDetail) - fpos, " %02X:NRC%02X", (unsigned)addrs[i], (unsigned)(-rc));
                else fpos += (size_t)snprintf(failDetail + fpos, sizeof(failDetail) - fpos, " %02X:TO", (unsigned)addrs[i]);
            }
            usleep(80000);
        }
    } else if (arg && arg[0]) {
        unsigned int addr = 0;
        if (sscanf(arg, "%x", &addr) == 1 && addr <= 0xFFu) {
            tryCount = 1;
            int rc = -1;
            if ((unsigned char)addr == HSFZ_ECU_HU) {
                int hs = hsfz_connect("127.0.0.1", HSFZ_PORT, 400, err, sizeof(err));
                if (hs >= 0) { rc = hsfz_clear_dtcs(hs, HSFZ_ECU_HU, 1500); close(hs); }
            } else if (useMost || s >= 0) {
                rc = udsClearDtcs(s, (unsigned char)addr, 1500);
            }
            if (rc == 0) okCount = 1;
            else if (rc < -1) snprintf(failDetail, sizeof(failDetail), " %02X:NRC%02X", (unsigned)addr, (unsigned)(-rc));
            else snprintf(failDetail, sizeof(failDetail), " %02X:TO", (unsigned)addr);
        }
    }
    if (s >= 0) close(s);
    char msg[160];
    snprintf(msg, sizeof(msg), "Cleared %d/%d ECU(s)%s%s", okCount, tryCount,
             failDetail[0] ? " |" : "", failDetail);
    writeClearStatus(okCount > 0 ? "OK" : "ERR", msg);
    if (okCount > 0) {
        usleep(400000);
        scanDtcs(u);
    }
}

struct PerfState {
    int state;        /* 0=wait0, 1=armed, 2=running, 3=done */
    long long t0;
    long long t80;
    bool got60;
    bool running80;
    double curSec;
    double last0_60, last0_100, last80_120;
    double best0_60, best0_100, best80_120;
    double prevSpeed;
    double gLong;
    double maxG;
};

static void loadPerfBest(PerfState& p) {
    FILE* f = fopen(kPerfFile, "r");
    if (!f) return;
    if (fscanf(f, "%lf %lf %lf", &p.best0_60, &p.best0_100, &p.best80_120) != 3) {
        p.best0_60 = p.best0_100 = p.best80_120 = 0.0;
    }
    fclose(f);
}

static void savePerfBest(const PerfState& p) {
    char tmp[160];
    snprintf(tmp, sizeof(tmp), "%s.tmp", kPerfFile);
    FILE* f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "%.3f %.3f %.3f\n", p.best0_60, p.best0_100, p.best80_120);
    fclose(f);
    rename(tmp, kPerfFile);
}

static void updatePerf(PerfState& p, double speedKmh, double dtSec, long long now) {
    /* Longitudinal G = (dv_m_s / dt) / 9.80665 */
    double dvMs = (speedKmh - p.prevSpeed) / 3.6;
    p.prevSpeed = speedKmh;
    double g = (dtSec > 0.05) ? (dvMs / dtSec / 9.80665) : 0.0;
    p.gLong = p.gLong * 0.5 + g * 0.5;
    double ag = fabs(p.gLong);
    if (ag > p.maxG && ag < 2.5) p.maxG = ag;

    /* 0-60 / 0-100 state machine */
    if (speedKmh < 0.8) {
        p.state = 1; /* ARMED */
        p.curSec = 0.0;
        p.got60 = false;
    } else if (p.state == 1 && speedKmh >= 1.5) {
        p.state = 2; /* RUNNING */
        p.t0 = now;
        p.curSec = 0.0;
        p.got60 = false;
    } else if (p.state == 2) {
        p.curSec = (double)(now - p.t0) / 1000.0;
        if (!p.got60 && speedKmh >= 60.0) {
            p.got60 = true;
            p.last0_60 = p.curSec;
            if (p.best0_60 <= 0.0 || p.curSec < p.best0_60) { p.best0_60 = p.curSec; savePerfBest(p); }
        }
        if (speedKmh >= 100.0) {
            p.last0_100 = p.curSec;
            if (p.best0_100 <= 0.0 || p.curSec < p.best0_100) { p.best0_100 = p.curSec; savePerfBest(p); }
            p.state = 3; /* DONE */
        } else if (p.curSec > 35.0) {
            p.state = 0;
        }
    }

    /* Independent 80-120 rolling sprint */
    if (speedKmh < 78.0) {
        p.running80 = false;
    } else if (!p.running80 && speedKmh >= 80.0 && speedKmh < 86.0) {
        p.running80 = true;
        p.t80 = now;
    } else if (p.running80 && speedKmh >= 120.0) {
        double dt = (double)(now - p.t80) / 1000.0;
        p.running80 = false;
        if (dt > 1.0 && dt < 30.0) {
            p.last80_120 = dt;
            if (p.best80_120 <= 0.0 || dt < p.best80_120) { p.best80_120 = dt; savePerfBest(p); }
        }
    }
}

static void writeState(const FuelRing& r1, const FuelRing& r10, const CdsData& cds,
                       const UdsData& uds, const PerfState& perf, double liveL100) {
    FILE* f = fopen(kStateTmp, "w");
    if (!f) return;

    double avg1 = ringAvg(r1);
    double avg10 = ringAvg(r10);
    fprintf(f, "hub_summary=Live %.1f L/100 | Cool %.0fC | Oil %.0fC | DPF %s\n",
            liveL100 >= 0.0 ? liveL100 : cds.avg1,
            cds.coolantC, cds.oilC,
            uds.connected ? (uds.regenActive ? "REGEN!" : "OK") : "--");
    fprintf(f, "fuel_hdr_1=Avg: %.1f L | Live: %.1f L | Tank: %.0f L\n",
            avg1 >= 0.0 ? avg1 : cds.avg1,
            liveL100 >= 0.0 ? liveL100 : 0.0,
            cds.tankL);
    fprintf(f, "fuel_hdr_10=Avg: %.1f L | Live: %.1f L | Range: %.0f km\n",
            avg10 >= 0.0 ? avg10 : cds.avg1,
            liveL100 >= 0.0 ? liveL100 : 0.0,
            cds.rangeKm);

    fprintf(f, "v1=");
    for (int i = 0; i < kMaxBars; ++i) fprintf(f, "%s%.2f", i ? "," : "", r1.bars[i]);
    fprintf(f, "\nv10=");
    for (int i = 0; i < kMaxBars; ++i) fprintf(f, "%s%.2f", i ? "," : "", r10.bars[i]);
    fprintf(f, "\n");

    fprintf(f, "eng_raw=%.1f,%.1f,%.1f,%.1f,%d,%d,%.1f,%.1f,%.0f,%.0f,%.2f,%.0f,%.1f\n",
            cds.coolantC, cds.oilC, cds.extC, uds.egsOilC,
            uds.connected ? 1 : 0, uds.regenActive,
            uds.sootG, uds.ashG, uds.dpfTempC, uds.lastRegenKm,
            uds.boostBar, uds.railBar, uds.battV);
    fprintf(f, "egs_raw=%s,%s,%.1f\n",
            uds.egsGear[0] ? uds.egsGear : "-",
            uds.egsLockup[0] ? uds.egsLockup : "-",
            uds.iatC);
    fprintf(f, "perf_raw=%.1f,%d,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f\n",
            cds.speedKmh, perf.state, perf.curSec,
            perf.last0_60, perf.last0_100, perf.last80_120,
            perf.best0_60, perf.best0_100, perf.best80_120);
    fprintf(f, "sport_raw=%.2f,%.1f,%.1f,%.1f,%.2f,%.2f,%.1f\n",
            uds.boostBar, cds.oilC, cds.coolantC, cds.speedKmh,
            perf.gLong, perf.maxG, liveL100 >= 0.0 ? liveL100 : cds.avg1);
    fprintf(f, "inj_raw=%d,%d,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f\n",
            uds.cylCount ? uds.cylCount : 4, uds.connected ? 1 : 0,
            uds.injCorr[0], uds.injCorr[1], uds.injCorr[2],
            uds.injCorr[3], uds.injCorr[4], uds.injCorr[5]);
    fprintf(f, "batt_raw=%d,%.2f,%.1f,%.0f,%.0f\n",
            uds.connected ? 1 : 0, uds.battV, uds.battCurrentA, uds.battSocPct, uds.battTempC);
    fprintf(f, "dtc_raw=%d,%d", uds.dtcScanned ? 1 : 0, uds.dtcCount);
    for (int i = 0; i < uds.dtcCount && i < 6; ++i) {
        fprintf(f, ",%s:%06X:%02X", uds.dtcEcu[i], uds.dtcCode[i] & 0xFFFFFFu, (unsigned)uds.dtcStatus[i]);
    }
    fprintf(f, "\npoll_ms=%d\n", g_fastPollMs);
    if (uds.probeSummary[0]) {
        fprintf(f, "probe=%s\n", uds.probeSummary);
    }

    fclose(f);
    chmod(kStateTmp, 0644);
    rename(kStateTmp, kStateFile);
}

int main() {
    signal(SIGINT, onSig);
    signal(SIGTERM, onSig);
    signal(SIGPIPE, SIG_IGN);

    /* Start OBD-free internal MOST 06/F0/050 diagnostic tunnel client */
    g_mostUds.start();

    FuelRing r1, r10;
    ringInit(r1, 1.0);
    ringInit(r10, 10.0);
    loadHistory(r1, r10);

    CdsData cds;
    memset(&cds, 0, sizeof(cds));
    UdsData uds;
    memset(&uds, 0, sizeof(uds));
    PerfState perf;
    memset(&perf, 0, sizeof(perf));
    loadPerfBest(perf);

    long long lastTick = nowMs();
    long long nextUds = lastTick + 3000LL;
    long long nextUdsSlow = lastTick + 3000LL;
    bool havePrevCons = false;
    unsigned prevCons = 0;
    double liveL100 = -1.0;

    while (!g_stop) {
        int sleepUs = (g_fastPollMs <= 250) ? 200000 : ((g_fastPollMs <= 500) ? 250000 : 500000);
        usleep(sleepUs);
        long long now = nowMs();
        double dtSec = (double)(now - lastTick) / 1000.0;
        if (dtSec < 0.05 || dtSec > 10.0) dtSec = 0.5;
        lastTick = now;

        /* Check commands from iDrive plugin */
        if (access(kCmdFile, F_OK) == 0) {
            char cmd[32] = "";
            FILE* cf = fopen(kCmdFile, "r");
            if (cf) {
                if (fgets(cmd, sizeof(cmd), cf) == NULL) cmd[0] = '\0';
                fclose(cf);
            }
            unlink(kCmdFile);
            if (strncmp(cmd, "reset10", 7) == 0) { ringInit(r10, 10.0); saveHistory(r1, r10); }
            else if (strncmp(cmd, "reset1", 6) == 0) { ringInit(r1, 1.0); saveHistory(r1, r10); }
            else if (strncmp(cmd, "reset_perf", 10) == 0) {
                perf.last0_60 = perf.last0_100 = perf.last80_120 = 0.0;
                perf.best0_60 = perf.best0_100 = perf.best80_120 = 0.0;
                perf.maxG = 0.0;
                savePerfBest(perf);
            }
            else if (strncmp(cmd, "scan_dtc", 8) == 0) { scanDtcs(uds); }
            else if (strncmp(cmd, "clear_dtc", 9) == 0) {
                const char* arg = cmd + 9;
                while (*arg == ' ') ++arg;
                clearDtcsCmd(uds, cds, arg);
            }
            else if (strncmp(cmd, "dpf_regen", 9) == 0) {
                dpfRegenCmd(uds);
            }
            else if (strncmp(cmd, "poll", 4) == 0) {
                if (!uds.probeDone) runDidProbe(uds);
                nextUds = now;
                nextUdsSlow = now;
            }
            else if (strncmp(cmd, "rate", 4) == 0) {
                int req = atoi(cmd + 4);
                if (req < 250) req = 250;
                if (req > 2000) req = 2000;
                g_fastPollMs = req;
                nextUds = now;
            }
        }

        if (readCds(cds)) {
            updatePerf(perf, cds.speedKmh, dtSec, now);
            double distKm = (cds.speedKmh * dtSec) / 3600.0;
            double fuelMl = 0.0;
            if (cds.haveCons) {
                if (havePrevCons) {
                    unsigned delta = (cds.consRaw - prevCons) & 0xFFFFu;
                    /* BMW NBT engine.consumption counter: ~1 uL per count (0.001 mL) */
                    fuelMl = (double)delta * 0.001;
                }
                prevCons = cds.consRaw;
                havePrevCons = true;
            }
            if (distKm > 0.0005 && fuelMl >= 0.0) {
                liveL100 = fuelMl / (10.0 * distKm);
                if (liveL100 > 30.0) liveL100 = 30.0;
            }
            bool p1 = ringAdd(r1, distKm, fuelMl);
            bool p10 = ringAdd(r10, distKm, fuelMl);
            if (p1 || p10) saveHistory(r1, r10);
        }

        if (now >= nextUds) {
            bool doSlow = (now >= nextUdsSlow) || !uds.connected;
            pollUds(uds, doSlow);
            nextUds = now + (uds.connected ? (long long)g_fastPollMs : 10000LL);
            if (doSlow) nextUdsSlow = now + 10000LL;
        }

        writeState(r1, r10, cds, uds, perf, liveL100);
    }

    saveHistory(r1, r10);
    return 0;
}

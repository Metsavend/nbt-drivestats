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

static const int kMaxBars = 15;
static volatile sig_atomic_t g_stop = 0;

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
    double egsOilC;
};

static void pollUds(UdsData& u) {
    char err[64];
    int s = -1;
    if (u.zgwIp[0]) {
        s = hsfz_connect(u.zgwIp, HSFZ_PORT, 800, err, sizeof(err));
    }
    if (s < 0) {
        char disc[32] = "";
        if (hsfz_discover_zgw(disc, sizeof(disc), 600)) {
            s = hsfz_connect(disc, HSFZ_PORT, 800, err, sizeof(err));
            if (s >= 0) snprintf(u.zgwIp, sizeof(u.zgwIp), "%s", disc);
        }
    }
    if (s < 0) {
        s = hsfz_connect("169.254.199.99", HSFZ_PORT, 600, err, sizeof(err));
        if (s >= 0) snprintf(u.zgwIp, sizeof(u.zgwIp), "169.254.199.99");
    }
    if (s < 0) {
        u.connected = false;
        return;
    }

    unsigned char b[32];
    int n;
    bool any = false;

    /* DDE 0x12: DPF soot mass (try 0x4530 then 0x5821) */
    n = hsfz_read_did(s, HSFZ_ECU_DDE, 0x4530, b, sizeof(b), 600);
    if (n < 2) n = hsfz_read_did(s, HSFZ_ECU_DDE, 0x5821, b, sizeof(b), 600);
    if (n >= 2) { u.sootG = (((unsigned)b[0] << 8) | b[1]) * 0.01; any = true; }

    /* DDE 0x12: DPF ash mass */
    n = hsfz_read_did(s, HSFZ_ECU_DDE, 0x4531, b, sizeof(b), 600);
    if (n < 2) n = hsfz_read_did(s, HSFZ_ECU_DDE, 0x5822, b, sizeof(b), 600);
    if (n >= 2) { u.ashG = (((unsigned)b[0] << 8) | b[1]) * 0.01; any = true; }

    /* DDE 0x12: Exhaust temp before DPF */
    n = hsfz_read_did(s, HSFZ_ECU_DDE, 0x4532, b, sizeof(b), 600);
    if (n < 2) n = hsfz_read_did(s, HSFZ_ECU_DDE, 0x5824, b, sizeof(b), 600);
    if (n >= 2) { u.dpfTempC = (((unsigned)b[0] << 8) | b[1]) * 0.1 - 273.15; any = true; }

    /* DDE 0x12: Distance since last regen */
    n = hsfz_read_did(s, HSFZ_ECU_DDE, 0x4534, b, sizeof(b), 600);
    if (n < 2) n = hsfz_read_did(s, HSFZ_ECU_DDE, 0x5826, b, sizeof(b), 600);
    if (n >= 2) { u.lastRegenKm = (double)(((unsigned)b[0] << 8) | b[1]); any = true; }

    /* DDE 0x12: Regen active status */
    n = hsfz_read_did(s, HSFZ_ECU_DDE, 0x4535, b, sizeof(b), 600);
    if (n < 1) n = hsfz_read_did(s, HSFZ_ECU_DDE, 0x5825, b, sizeof(b), 600);
    if (n >= 1) { u.regenActive = (b[0] != 0) ? 1 : 0; any = true; }

    /* DDE 0x12: Boost / Rail / Battery */
    n = hsfz_read_did(s, HSFZ_ECU_DDE, 0x5803, b, sizeof(b), 600);
    if (n >= 2) { u.boostBar = (((unsigned)b[0] << 8) | b[1]) * 0.001; any = true; }
    n = hsfz_read_did(s, HSFZ_ECU_DDE, 0x5805, b, sizeof(b), 600);
    if (n >= 2) { u.railBar = (((unsigned)b[0] << 8) | b[1]) * 0.1; any = true; }
    n = hsfz_read_did(s, HSFZ_ECU_DDE, 0x580D, b, sizeof(b), 600);
    if (n >= 2) { u.battV = (((unsigned)b[0] << 8) | b[1]) * 0.001; any = true; }

    /* EGS 0x18: ZF 8HP Gearbox oil temp */
    n = hsfz_read_did(s, HSFZ_ECU_EGS, 0x5903, b, sizeof(b), 600);
    if (n < 1) n = hsfz_read_did(s, HSFZ_ECU_EGS, 0x5904, b, sizeof(b), 600);
    if (n >= 1) { u.egsOilC = (double)b[0] - 40.0; any = true; }

    close(s);
    u.connected = any;
}

static void formatBar(char* out, size_t sz, int idx, double stepKm, double val) {
    char meter[17];
    int filled = 0;
    if (val >= 0.0) {
        filled = (int)(val + 0.5); /* 1 block = 1 L/100km, max 16 blocks */
        if (filled < 1 && val > 0.1) filled = 1;
        if (filled > 16) filled = 16;
    }
    for (int i = 0; i < 16; ++i) meter[i] = (i < filled) ? '#' : '-';
    meter[16] = '\0';

    int distStart = (idx + 1) * (int)stepKm;
    if (val >= 0.0) {
        snprintf(out, sz, "-%3d km  [%s]  %4.1f L/100", distStart, meter, val);
    } else {
        snprintf(out, sz, "-%3d km  [----------------]   --.-", distStart);
    }
}

static void writeState(const FuelRing& r1, const FuelRing& r10, const CdsData& cds,
                       const UdsData& uds, double liveL100) {
    FILE* f = fopen(kStateTmp, "w");
    if (!f) return;

    double avg1 = ringAvg(r1);
    double avg10 = ringAvg(r10);
    fprintf(f, "hub_summary=Live %.1f L/100 | Cool %.0fC | Oil %.0fC | DPF %s\n",
            liveL100 >= 0.0 ? liveL100 : cds.avg1,
            cds.coolantC, cds.oilC,
            uds.connected ? (uds.regenActive ? "REGEN!" : "OK") : "--");
    fprintf(f, "fuel_hdr_1=1 km avg: %.1f L | Live: %.1f | Cur: %.2f/1.0 km | Tank: %.0fL\n",
            avg1 >= 0.0 ? avg1 : cds.avg1,
            liveL100 >= 0.0 ? liveL100 : 0.0,
            r1.curDistKm, cds.tankL);
    fprintf(f, "fuel_hdr_10=10 km avg: %.1f L | Live: %.1f | Cur: %.1f/10 km | Range: %.0f km\n",
            avg10 >= 0.0 ? avg10 : cds.avg1,
            liveL100 >= 0.0 ? liveL100 : 0.0,
            r10.curDistKm, cds.rangeKm);

    char line[96];
    for (int i = 0; i < kMaxBars; ++i) {
        formatBar(line, sizeof(line), i, 1.0, r1.bars[i]);
        fprintf(f, "b1_%02d=%s\n", i, line);
    }
    for (int i = 0; i < kMaxBars; ++i) {
        formatBar(line, sizeof(line), i, 10.0, r10.bars[i]);
        fprintf(f, "b10_%02d=%s\n", i, line);
    }

    fprintf(f, "eng_temps=Coolant: %.0f C  |  Engine Oil: %.0f C  |  Ext: %.1f C\n",
            cds.coolantC, cds.oilC, cds.extC);
    if (uds.connected) {
        double sootPct = (uds.sootG / 45.0) * 100.0;
        if (sootPct > 100.0) sootPct = 100.0;
        fprintf(f, "dpf_status=DPF Status: %s  (ZGW %s)\n",
                uds.regenActive ? "REGEN ACTIVE!" : "Idle (Normal)", uds.zgwIp);
        fprintf(f, "dpf_mass=DPF Soot: %.1f g (%.0f%%)  |  Ash: %.1f g\n",
                uds.sootG, sootPct, uds.ashG);
        fprintf(f, "dpf_temp=DPF Temp: %.0f C  |  Last Regen: %.0f km ago\n",
                uds.dpfTempC, uds.lastRegenKm);
        fprintf(f, "eng_press=Boost: %.2f bar  |  Rail: %.0f bar  |  Batt: %.1f V\n",
                uds.boostBar, uds.railBar, uds.battV);
        fprintf(f, "egs_oil=Gearbox Oil (ZF 8HP): %.0f C\n", uds.egsOilC);
    } else {
        fprintf(f, "dpf_status=DPF / DDE UDS: waiting for ZGW gateway (0x12)\n");
        fprintf(f, "dpf_mass=DPF Soot: -- g  |  Ash: -- g\n");
        fprintf(f, "dpf_temp=DPF Temp: -- C  |  Last Regen: -- km\n");
        fprintf(f, "eng_press=Boost: -- bar  |  Rail: -- bar  |  Batt: -- V\n");
        fprintf(f, "egs_oil=Gearbox Oil (ZF 8HP): -- C\n");
    }

    fclose(f);
    chmod(kStateTmp, 0644);
    rename(kStateTmp, kStateFile);
}

int main() {
    signal(SIGINT, onSig);
    signal(SIGTERM, onSig);
    signal(SIGPIPE, SIG_IGN);

    FuelRing r1, r10;
    ringInit(r1, 1.0);
    ringInit(r10, 10.0);
    loadHistory(r1, r10);

    CdsData cds;
    memset(&cds, 0, sizeof(cds));
    UdsData uds;
    memset(&uds, 0, sizeof(uds));

    long long lastTick = nowMs();
    long long nextUds = lastTick + 3000LL;
    bool havePrevCons = false;
    unsigned prevCons = 0;
    double liveL100 = -1.0;

    while (!g_stop) {
        usleep(500000); /* 2 Hz */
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
            else if (strncmp(cmd, "poll", 4) == 0) { nextUds = now; }
        }

        if (readCds(cds)) {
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
            pollUds(uds);
            nextUds = now + (uds.connected ? 5000LL : 15000LL);
        }

        writeState(r1, r10, cds, uds, liveL100);
    }

    saveHistory(r1, r10);
    return 0;
}

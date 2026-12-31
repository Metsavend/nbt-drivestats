/* SPDX-License-Identifier: GPL-3.0-only
 * ds_service.hpp - Official BMW F-series UDS Service & ZF 8HP Gearbox Health definitions.
 *
 * Verified directly from BMW EDIABAS SGBD (.prg) files:
 *   - ZF 8HP Clutch Adaptation (EGS 0x18, gsb231.prg):
 *       22 41 3A -> 5x int16 BE (Clutches A..E Fill Pressures in mbar)
 *       22 41 40 -> 5x int16 BE (Clutches A..E Rapid Fill Times in ms)
 *   - Electric Parking Brake Workshop Mode (EMF 0x2A, emf_10.prg):
 *       22 D8 0F -> mode (0 = Normal, 1 = Workshop Active)
 *       10 03 -> 2E D8 0F 01 -> 31 01 A8 03 02 (Enter Workshop & Retract Calipers)
 *       10 03 -> 2E D8 0F 00 (Exit Workshop Mode)
 *   - Battery Replacement Registration (DDE/DME 0x12, d72n47a0/d73n57a0/d70bx7a0/mevd172/dme_bx80):
 *       10 03 -> 31 01 F0 30 00 10 00
 *   - CBS Service Interval Reset (KOMBI 0x60, komb01.prg / komb25.prg):
 *       10 03 -> 2E 10 01 <id> 00 64 1F 80 00 0F FF 0F 3F FF 00
 *       IDs: 0x01 Oil, 0x02 Front Brakes, 0x06 Rear Brakes, 0x03 Brake Fluid, 0x11 Vehicle Check
 */
#pragma once
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>
#include "ds_clear.hpp"

namespace ds_service {

static const char kReqFile[]   = "/fs/ram3/nbt-ds-service.req";
static const char kStateJson[] = "/fs/ram3/nbt-ds-service.json";
static const char kStateTmp[]  = "/fs/ram3/nbt-ds-service.tmp";

static const unsigned char kEcuDde   = 0x12;
static const unsigned char kEcuEgs   = 0x18;
static const unsigned char kEcuIcm   = 0x1C;
static const unsigned char kEcuEhc   = 0x29;
static const unsigned char kEcuEmf   = 0x2A;
static const unsigned char kEcuFem   = 0x40;
static const unsigned char kEcuFzd   = 0x56;
static const unsigned char kEcuKombi = 0x60;
static const unsigned char kEcuFrm   = 0x72;
static const unsigned char kEcuIhka  = 0x78;

struct Snapshot {
    bool hasEgs;
    int  mbar[5];       // Clutches A..E fill pressure adaptation (mbar)
    int  ms[5];         // Clutches A..E rapid fill time adaptation (ms)
    int  emfMode;       // -1 = unknown/no EMF, 0 = Normal, 1 = Workshop Active
    bool hasEhc;
    int  ehcRlMm;       // Rear Left height (mm)
    int  ehcRrMm;       // Rear Right height (mm)
    int  ehcMode;       // EHC controller mode (1..9)
    int  dpfLock;       // -1 = unknown, 0 = OK/Free, >0 = Blocked bitmask
    int  battCapAh;     // Coded battery capacity (Ah), 0 if unknown
    int  battSohPct;    // Battery SOH (%), 0 if unknown
    int  lastOk;        // -1 = none, 0 = error, 1 = success
    long long lastId;
    char lastAction[32];
    char lastMsg[160];
};

inline void initSnapshot(Snapshot& s) {
    memset(&s, 0, sizeof(s));
    s.emfMode = -1;
    s.dpfLock = -1;
    s.lastOk = -1;
}

inline bool publishReq(long long id, const char* action) {
    if (id <= 0 || !action || !action[0]) return false;
    char line[96];
    snprintf(line, sizeof(line), "%lld %s\n", id, action);
    return ds_clear::publish(kReqFile, line);
}

inline bool takeReq(long long& id, char* action, size_t cap) {
    id = 0;
    if (action && cap) action[0] = '\0';
    FILE* f = fopen(kReqFile, "r");
    if (!f) return false;
    char act[48] = "";
    const bool ok = fscanf(f, "%lld %47s", &id, act) == 2 && id > 0 && act[0];
    fclose(f);
    unlink(kReqFile);
    if (ok && action && cap) snprintf(action, cap, "%s", act);
    return ok;
}

inline void jsonEscape(const char* src, char* dst, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; src && src[i] && o + 2 < cap; ++i) {
        const char ch = src[i];
        if (ch == '"' || ch == '\\') { dst[o++] = '\\'; dst[o++] = ch; }
        else if (ch >= 0x20) dst[o++] = ch;
    }
    dst[o] = '\0';
}

inline void writeSnapshot(const Snapshot& s) {
    FILE* f = fopen(kStateTmp, "w");
    if (!f) return;
    char actEsc[64], msgEsc[240];
    jsonEscape(s.lastAction, actEsc, sizeof(actEsc));
    jsonEscape(s.lastMsg, msgEsc, sizeof(msgEsc));
    fprintf(f,
            "{\"has_egs\":%d,"
            "\"mbar\":[%d,%d,%d,%d,%d],"
            "\"ms\":[%d,%d,%d,%d,%d],"
            "\"emf_mode\":%d,"
            "\"has_ehc\":%d,\"ehc_rl\":%d,\"ehc_rr\":%d,\"ehc_mode\":%d,"
            "\"dpf_lock\":%d,\"batt_ah\":%d,\"batt_soh\":%d,"
            "\"last_id\":%lld,"
            "\"last_ok\":%d,"
            "\"last_action\":\"%s\","
            "\"last_msg\":\"%s\"}\n",
            s.hasEgs ? 1 : 0,
            s.mbar[0], s.mbar[1], s.mbar[2], s.mbar[3], s.mbar[4],
            s.ms[0], s.ms[1], s.ms[2], s.ms[3], s.ms[4],
            s.emfMode,
            s.hasEhc ? 1 : 0, s.ehcRlMm, s.ehcRrMm, s.ehcMode,
            s.dpfLock, s.battCapAh, s.battSohPct,
            s.lastId, s.lastOk, actEsc, msgEsc);
    fclose(f);
    chmod(kStateTmp, 0644);
    rename(kStateTmp, kStateJson);
}

inline bool readSnapshot(Snapshot& s) {
    initSnapshot(s);
    FILE* f = fopen(kStateJson, "r");
    if (!f) return false;
    char buf[768];
    const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    int he = 0;
    const char* p = strstr(buf, "\"has_egs\":");
    if (p) { sscanf(p + 10, "%d", &he); s.hasEgs = (he != 0); }
    p = strstr(buf, "\"mbar\":[");
    if (p) sscanf(p + 8, "%d,%d,%d,%d,%d", &s.mbar[0], &s.mbar[1], &s.mbar[2], &s.mbar[3], &s.mbar[4]);
    p = strstr(buf, "\"ms\":[");
    if (p) sscanf(p + 6, "%d,%d,%d,%d,%d", &s.ms[0], &s.ms[1], &s.ms[2], &s.ms[3], &s.ms[4]);
    p = strstr(buf, "\"emf_mode\":");
    if (p) sscanf(p + 11, "%d", &s.emfMode);
    p = strstr(buf, "\"has_ehc\":");
    if (p) { int hh = 0; sscanf(p + 10, "%d", &hh); s.hasEhc = (hh != 0); }
    p = strstr(buf, "\"ehc_rl\":");
    if (p) sscanf(p + 9, "%d", &s.ehcRlMm);
    p = strstr(buf, "\"ehc_rr\":");
    if (p) sscanf(p + 9, "%d", &s.ehcRrMm);
    p = strstr(buf, "\"ehc_mode\":");
    if (p) sscanf(p + 11, "%d", &s.ehcMode);
    p = strstr(buf, "\"dpf_lock\":");
    if (p) sscanf(p + 11, "%d", &s.dpfLock);
    p = strstr(buf, "\"batt_ah\":");
    if (p) sscanf(p + 10, "%d", &s.battCapAh);
    p = strstr(buf, "\"batt_soh\":");
    if (p) sscanf(p + 11, "%d", &s.battSohPct);
    p = strstr(buf, "\"last_id\":");
    if (p) sscanf(p + 10, "%lld", &s.lastId);
    p = strstr(buf, "\"last_ok\":");
    if (p) sscanf(p + 10, "%d", &s.lastOk);
    p = strstr(buf, "\"last_action\":\"");
    if (p) {
        p += 15;
        size_t o = 0;
        while (*p && *p != '"' && o + 1 < sizeof(s.lastAction)) s.lastAction[o++] = *p++;
        s.lastAction[o] = '\0';
    }
    p = strstr(buf, "\"last_msg\":\"");
    if (p) {
        p += 12;
        size_t o = 0;
        while (*p && *p != '"' && o + 1 < sizeof(s.lastMsg)) {
            if (*p == '\\' && p[1]) ++p;
            s.lastMsg[o++] = *p++;
        }
        s.lastMsg[o] = '\0';
    }
    return true;
}

inline const char* nrcText(unsigned char nrc) {
    switch (nrc) {
    case 0x11: return "Service not supported by ECU (0x11)";
    case 0x12: return "Sub-function not supported (0x12)";
    case 0x13: return "Incorrect message length (0x13)";
    case 0x22: return "Conditions not met - ignition ON, engine OFF (0x22)";
    case 0x24: return "Request sequence error (0x24)";
    case 0x31: return "Unsupported on this car/ECU (0x31)";
    case 0x33: return "Security access denied (0x33)";
    case 0x78: return "ECU busy / response pending (0x78)";
    default:   return "ECU rejected request";
    }
}

inline const char* clutchGrade(int mbar, int ms) {
    const int am = mbar < 0 ? -mbar : mbar;
    const int at = ms < 0 ? -ms : ms;
    if (am > 400 || at > 45) return "WEAR";
    if (am > 250 || at > 30) return "WARN";
    return "OK";
}

} // namespace ds_service

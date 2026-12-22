/* SPDX-License-Identifier: GPL-3.0-only
 * ds_plugin.cpp - BMW NBT iDrive RHMI plugin (libNbtDriveStatsMain.so) for NBT-DriveStats.
 *
 * Appears under Vehicle information (Etch ID 219).
 *   - Subscribes to live BMW CDS driving/fuel/engine properties and writes /fs/ram3/nbt-ds-cds.txt
 *   - Displays 15-bar Volvo-style Fuel History (1 km / 10 km switchable)
 *   - Displays live N47 / N57 Engine & DPF + ZF 8HP Gearbox telemetry from nbt_drivestats_svc
 */
#include "nbt_image_abi.hpp"
#include "fuel_chart_png.hpp"
#include <fcntl.h>
#include <new>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

extern char** environ;

namespace bmw {
class IDispatcher;
class Bundle;
class IPluginApp;
class Parcel {
public:
    Parcel(bool);
    bool readBool(bool&) const;
    unsigned size() const;
    const unsigned char* getRawData() const;
private:
    uint32_t storage_[5];
};
template<class R, class A1, class A2, class A3, class A4> struct Delegate {
    void* object;
    R (*stub)(void*, A1);
};
typedef Delegate<bool, const Parcel&, void, void, void> ActionDelegate;
typedef Delegate<bool, const BasicString<unsigned short>&, void, void, void> CdsDelegate;
class TextID {
public:
    explicit TextID(unsigned id);
private:
    uint32_t storage_[4];
};
class PluginApp {
public:
    PluginApp(IDispatcher&, BasicString<char>, const Bundle&, const Bundle&);
    ~PluginApp();
    void post(Runnable*, unsigned);
    void triggerEvent(unsigned);
    void updateModel(unsigned, const TextID&);
    void updateModel(unsigned, int);
    void addHandler(unsigned, unsigned, const ActionDelegate&);
    void addHandler(unsigned, const ActionDelegate&);
    void updateModel(unsigned, bool);
    void updateModel(unsigned, const char*);
    void updateModel(unsigned, const Image&);
    bool start();
    void stop();
    void cdsAddPropertyChangedEventHandler(BasicString<char>&, unsigned, const CdsDelegate&);
    void cdsRemovePropertyChangedEventHandler(BasicString<char>&);
    void setProperty(unsigned, unsigned, const Parcel&);
private:
    uint32_t opaque_[1024];
};
}

namespace {

const char* const kCdsFile = "/fs/ram3/nbt-ds-cds.txt";
const char* const kCdsTmp  = "/fs/ram3/nbt-ds-cds.tmp";
const char* const kCmdFile = "/fs/ram3/nbt-ds-cmd";
const char* const kStateFile = "/fs/ram3/nbt-ds-state.txt";
const char* const kSlotLink = "/fs/ram3/nbt-ds-slot";

static long long nowMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static void cdsToAscii(const bmw::BasicString<unsigned short>& v, char* out, size_t sz) {
    const unsigned short* p = *reinterpret_cast<const unsigned short* const*>(&v);
    size_t i = 0;
    if (p) {
        while (i + 1 < sz && p[i]) {
            unsigned short c = p[i++];
            out[i - 1] = (c >= 32 && c < 127) ? (char)c : ' ';
        }
    }
    out[i] = '\0';
}

static bool jsonNumber(const char* json, const char* key, double& out) {
    const char* p = strstr(json, key);
    if (!p) return false;
    p += strlen(key);
    while (*p == ' ' || *p == ':' || *p == '"') ++p;
    char* end = NULL;
    double v = strtod(p, &end);
    if (end == p) return false;
    out = v;
    return true;
}

struct CdsState {
    double speed;
    int haveCons;
    unsigned cons;
    double avg1;
    double range;
    double tank;
    double coolant;
    double oil;
    double ext;
};

static CdsState g_cds;
static bmw::PluginApp* g_app = NULL;
static bool g_interval10 = false;
static bool g_langEt = false;
static bool g_cdsSubscribed = false;
static bool g_provenMarked = false;
static long long g_startMs = 0;

static const char* const kLangFile = "/var/opt/hmi/data/rw/NbtDriveStatsRT/lang.txt";

static void loadLang() {
    FILE* f = fopen(kLangFile, "r");
    if (!f) return;
    char b[16] = "";
    if (fgets(b, sizeof(b), f)) g_langEt = (b[0] == 'e' && b[1] == 't');
    fclose(f);
}

static void saveLang() {
    FILE* f = fopen(kLangFile, "w");
    if (!f) return;
    fputs(g_langEt ? "et\n" : "en\n", f);
    fclose(f);
}

static void writeCdsFile() {
    FILE* f = fopen(kCdsTmp, "w");
    if (!f) return;
    fprintf(f, "speed=%.2f\n", g_cds.speed);
    if (g_cds.haveCons) fprintf(f, "cons=%u\n", g_cds.cons);
    fprintf(f, "avg1=%.2f\nrange=%.1f\ntank=%.1f\ncoolant=%.1f\noil=%.1f\next=%.1f\n",
            g_cds.avg1, g_cds.range, g_cds.tank, g_cds.coolant, g_cds.oil, g_cds.ext);
    fclose(f);
    chmod(kCdsTmp, 0644);
    rename(kCdsTmp, kCdsFile);
}

static void sendCmd(const char* cmd) {
    int fd = open(kCmdFile, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        (void)write(fd, cmd, strlen(cmd));
        close(fd);
    }
}

static bool onSpeed(void*, const bmw::BasicString<unsigned short>& v) {
    char b[128]; cdsToAscii(v, b, sizeof(b));
    double x = 0;
    if (jsonNumber(b, "\"speedActual\"", x)) { g_cds.speed = x; writeCdsFile(); }
    return true;
}

static bool onCons(void*, const bmw::BasicString<unsigned short>& v) {
    char b[128]; cdsToAscii(v, b, sizeof(b));
    double x = 0;
    if (jsonNumber(b, "\"consumption\"", x)) { g_cds.cons = (unsigned)x; g_cds.haveCons = 1; writeCdsFile(); }
    return true;
}

static bool onAvgCons(void*, const bmw::BasicString<unsigned short>& v) {
    char b[160]; cdsToAscii(v, b, sizeof(b));
    double x = 0;
    if (jsonNumber(b, "\"averageConsumption1\"", x)) { g_cds.avg1 = x; writeCdsFile(); }
    return true;
}

static bool onFuel(void*, const bmw::BasicString<unsigned short>& v) {
    char b[160]; cdsToAscii(v, b, sizeof(b));
    double x = 0;
    if (jsonNumber(b, "\"range\"", x)) g_cds.range = x;
    if (jsonNumber(b, "\"tanklevel\"", x)) g_cds.tank = x;
    writeCdsFile();
    return true;
}

static bool onEngTemp(void*, const bmw::BasicString<unsigned short>& v) {
    char b[160]; cdsToAscii(v, b, sizeof(b));
    double x = 0;
    if (jsonNumber(b, "\"engine\"", x)) g_cds.coolant = x;
    if (jsonNumber(b, "\"oil\"", x)) g_cds.oil = x;
    writeCdsFile();
    return true;
}

static bool onExtTemp(void*, const bmw::BasicString<unsigned short>& v) {
    char b[128]; cdsToAscii(v, b, sizeof(b));
    double x = 0;
    if (jsonNumber(b, "\"temperatureExterior\"", x)) { g_cds.ext = x; writeCdsFile(); }
    return true;
}

static void parseBarsCsv(const char* s, double out[15]) {
    for (int i = 0; i < 15; ++i) out[i] = -1.0;
    const char* p = s;
    for (int i = 0; i < 15 && p && *p; ++i) {
        char* end = NULL;
        out[i] = strtod(p, &end);
        if (end == p) break;
        p = (*end == ',') ? (end + 1) : end;
    }
}

static uint8_t g_pngBuf[480000];
static char g_lastChartKey[256] = "";
static char g_lastEngKey[256] = "";
static char g_lastPerfKey[256] = "";
static char g_lastSportKey[256] = "";
static char g_lastInjKey[256] = "";
static char g_lastBattKey[256] = "";
static char g_lastDtcKey[256] = "";
static char g_lastXrayKey[256] = "";
static ds_chart::EngineDashData g_curEd;
static ds_chart::PerfDashData g_curPd;
static ds_chart::SportDashData g_curSd;
static ds_chart::InjectorDashData g_curId;
static ds_chart::BatteryDashData g_curBd;
static ds_chart::DtcDashData g_curDd;
static double g_curBars[15] = {-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1};
static char g_rawBars[160] = "", g_rawEng[256] = "", g_rawPerf[256] = "", g_rawSport[256] = "";
static char g_rawInj[256] = "", g_rawBatt[256] = "", g_rawDtc[256] = "";
static unsigned g_activePage = 0;
static int g_rrSlot = 0;

static void parseCsvDoubles(const char* s, double* vals, int count) {
    for (int i = 0; i < count; ++i) vals[i] = 0.0;
    const char* p = s;
    for (int i = 0; i < count && p && *p; ++i) {
        char* end = NULL;
        vals[i] = strtod(p, &end);
        if (end == p) break;
        p = (*end == ',') ? (end + 1) : end;
    }
}

static void parseEngRaw(const char* s, ds_chart::EngineDashData& d) {
    memset(&d, 0, sizeof(d));
    double vals[13];
    parseCsvDoubles(s, vals, 13);
    d.coolantC = vals[0];
    d.oilC = vals[1];
    d.extC = vals[2];
    d.egsOilC = vals[3];
    d.udsOk = vals[4] > 0.5;
    d.regenActive = vals[5] > 0.5 ? 1 : 0;
    d.sootG = vals[6];
    d.ashG = vals[7];
    d.dpfTempC = vals[8];
    d.lastRegenKm = vals[9];
    d.boostBar = vals[10];
    d.railBar = vals[11];
    d.battV = vals[12];
}

static void parsePerfRaw(const char* s, ds_chart::PerfDashData& d) {
    memset(&d, 0, sizeof(d));
    double vals[9];
    parseCsvDoubles(s, vals, 9);
    d.speedKmh = vals[0];
    d.state = (int)(vals[1] + 0.5);
    d.curSec = vals[2];
    d.last0_60 = vals[3];
    d.last0_100 = vals[4];
    d.last80_120 = vals[5];
    d.best0_60 = vals[6];
    d.best0_100 = vals[7];
    d.best80_120 = vals[8];
}

static void parseSportRaw(const char* s, ds_chart::SportDashData& d) {
    memset(&d, 0, sizeof(d));
    double vals[7];
    parseCsvDoubles(s, vals, 7);
    d.boostBar = vals[0];
    d.oilC = vals[1];
    d.coolantC = vals[2];
    d.speedKmh = vals[3];
    d.gLong = vals[4];
    d.maxG = vals[5];
    d.liveL100 = vals[6];
}

static void parseInjRaw(const char* s, ds_chart::InjectorDashData& d) {
    memset(&d, 0, sizeof(d));
    double vals[8];
    parseCsvDoubles(s, vals, 8);
    d.cylCount = (int)(vals[0] + 0.5);
    d.udsOk = vals[1] > 0.5;
    for (int i = 0; i < 6; ++i) d.corr[i] = vals[2 + i];
}

static void parseBattRaw(const char* s, ds_chart::BatteryDashData& d) {
    memset(&d, 0, sizeof(d));
    double vals[5];
    parseCsvDoubles(s, vals, 5);
    d.udsOk = vals[0] > 0.5;
    d.voltageV = vals[1];
    d.currentA = vals[2];
    d.socPct = vals[3];
    d.tempC = vals[4];
}

static void parseDtcRaw(const char* s, ds_chart::DtcDashData& d) {
    memset(&d, 0, sizeof(d));
    const char* p = s;
    char* end = NULL;
    d.scanned = strtol(p, &end, 10) != 0;
    if (*end == ',') p = end + 1; else return;
    d.count = (int)strtol(p, &end, 10);
    if (d.count < 0) d.count = 0;
    if (d.count > 6) d.count = 6;
    for (int i = 0; i < d.count && *end == ','; ++i) {
        p = end + 1;
        const char* c1 = strchr(p, ':');
        if (!c1) break;
        size_t elen = (size_t)(c1 - p);
        if (elen >= sizeof(d.items[i].ecu)) elen = sizeof(d.items[i].ecu) - 1;
        memcpy(d.items[i].ecu, p, elen);
        d.items[i].ecu[elen] = '\0';
        d.items[i].code = (uint32_t)strtoul(c1 + 1, &end, 16);
        if (*end == ':') d.items[i].status = (uint8_t)strtoul(end + 1, &end, 16);
    }
}

static int g_bootRetries = 0;
static void launchBootScript();

static bool sendPageImage(int slot, bool force) {
    if (!g_app) return false;
    switch (slot) {
    case 0: { // Fuel (20 -> 210)
        char key[256];
        snprintf(key, sizeof(key), "%d:%s", g_interval10 ? 10 : 1, g_rawBars);
        if (!force && strcmp(key, g_lastChartKey) == 0) return false;
        snprintf(g_lastChartKey, sizeof(g_lastChartKey), "%s", key);
        unsigned pngLen = ds_chart::renderFuelChartPng(g_curBars, g_interval10, g_pngBuf);
        bmw::Image img(g_pngBuf, pngLen);
        g_app->updateModel(210u, img);
        return true;
    }
    case 1: { // Engine (30 -> 310)
        char key[256];
        snprintf(key, sizeof(key), "%d:%s", g_langEt ? 1 : 0, g_rawEng);
        if (!force && strcmp(key, g_lastEngKey) == 0) return false;
        snprintf(g_lastEngKey, sizeof(g_lastEngKey), "%s", key);
        unsigned pngLen = ds_chart::renderEngineDpfPng(g_curEd, g_pngBuf, g_langEt);
        bmw::Image img(g_pngBuf, pngLen);
        g_app->updateModel(310u, img);
        return true;
    }
    case 2: { // Perf (40 -> 410)
        char key[256];
        snprintf(key, sizeof(key), "%d:%s", g_langEt ? 1 : 0, g_rawPerf);
        if (!force && strcmp(key, g_lastPerfKey) == 0) return false;
        snprintf(g_lastPerfKey, sizeof(g_lastPerfKey), "%s", key);
        unsigned pngLen = ds_chart::renderPerfTimerPng(g_curPd, g_pngBuf, g_langEt);
        bmw::Image img(g_pngBuf, pngLen);
        g_app->updateModel(410u, img);
        return true;
    }
    case 3: { // Sport (50 -> 510)
        char key[256];
        snprintf(key, sizeof(key), "%d:%s", g_langEt ? 1 : 0, g_rawSport);
        if (!force && strcmp(key, g_lastSportKey) == 0) return false;
        snprintf(g_lastSportKey, sizeof(g_lastSportKey), "%s", key);
        unsigned pngLen = ds_chart::renderSportTurboPng(g_curSd, g_pngBuf, g_langEt);
        bmw::Image img(g_pngBuf, pngLen);
        g_app->updateModel(510u, img);
        return true;
    }
    case 4: { // Injectors (60 -> 610)
        char key[256];
        snprintf(key, sizeof(key), "%d:%s", g_langEt ? 1 : 0, g_rawInj);
        if (!force && strcmp(key, g_lastInjKey) == 0) return false;
        snprintf(g_lastInjKey, sizeof(g_lastInjKey), "%s", key);
        unsigned pngLen = ds_chart::renderInjectorsPng(g_curId, g_pngBuf, g_langEt);
        bmw::Image img(g_pngBuf, pngLen);
        g_app->updateModel(610u, img);
        return true;
    }
    case 5: { // Battery (70 -> 710)
        char key[256];
        snprintf(key, sizeof(key), "%d:%s", g_langEt ? 1 : 0, g_rawBatt);
        if (!force && strcmp(key, g_lastBattKey) == 0) return false;
        snprintf(g_lastBattKey, sizeof(g_lastBattKey), "%s", key);
        unsigned pngLen = ds_chart::renderBatteryIbsPng(g_curBd, g_pngBuf, g_langEt);
        bmw::Image img(g_pngBuf, pngLen);
        g_app->updateModel(710u, img);
        return true;
    }
    case 6: { // DTC (80 -> 810)
        char key[256];
        snprintf(key, sizeof(key), "%d:%s", g_langEt ? 1 : 0, g_rawDtc);
        if (!force && strcmp(key, g_lastDtcKey) == 0) return false;
        snprintf(g_lastDtcKey, sizeof(g_lastDtcKey), "%s", key);
        unsigned pngLen = ds_chart::renderDtcPng(g_curDd, g_pngBuf, g_langEt);
        bmw::Image img(g_pngBuf, pngLen);
        g_app->updateModel(810u, img);
        return true;
    }
    case 7: { // Car X-Ray (90 -> 910)
        char xkey[256];
        snprintf(xkey, sizeof(xkey), "%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%d,%.1f,%.0f,%.1f,%.0f,%.2f,%.2f,%d",
                 g_curEd.coolantC, g_curEd.oilC, g_curEd.egsOilC, g_curEd.extC, g_curEd.sootG, g_curEd.dpfTempC,
                 g_curEd.regenActive, g_curEd.boostBar, g_curBd.socPct, g_curBd.voltageV > 5.0 ? g_curBd.voltageV : g_curEd.battV,
                 g_cds.range, g_curSd.gLong, g_curSd.maxG, g_langEt ? 1 : 0);
        if (!force && strcmp(xkey, g_lastXrayKey) == 0) return false;
        snprintf(g_lastXrayKey, sizeof(g_lastXrayKey), "%s", xkey);
        ds_chart::CarXrayData xd;
        xd.coolantC = g_curEd.coolantC;
        xd.oilC = g_curEd.oilC;
        xd.egsOilC = g_curEd.egsOilC;
        xd.extC = g_curEd.extC;
        xd.sootG = g_curEd.sootG;
        xd.dpfTempC = g_curEd.dpfTempC;
        xd.regenActive = g_curEd.regenActive;
        xd.boostBar = g_curEd.boostBar;
        xd.socPct = g_curBd.socPct;
        xd.battV = g_curBd.voltageV > 5.0 ? g_curBd.voltageV : g_curEd.battV;
        xd.rangeKm = g_cds.range;
        xd.gLong = g_curSd.gLong;
        xd.maxG = g_curSd.maxG;
        xd.udsOk = g_curEd.udsOk;
        xd.battOk = g_curBd.udsOk;
        unsigned pngLen = ds_chart::renderCarXrayPng(xd, g_pngBuf, g_langEt);
        bmw::Image img(g_pngBuf, pngLen);
        g_app->updateModel(910u, img);
        return true;
    }
    default:
        return false;
    }
}

static int pageToSlot(unsigned page) {
    if (page >= 20u && page <= 90u && (page % 10u) == 0u) return (int)(page / 10u) - 2;
    return -1;
}

static void refreshModels(bool forceChart = false) {
    if (!g_app) return;
    g_app->updateModel(109u, g_langEt);
    g_app->updateModel(201u, g_interval10);

    FILE* f = fopen(kStateFile, "r");
    if (!f) {
        g_app->updateModel(103, "Drive Stats service starting...");
        if (++g_bootRetries == 4 || g_bootRetries == 12) launchBootScript();
    } else {
        char line[256];
        const char* hdrKey = g_interval10 ? "fuel_hdr_10=" : "fuel_hdr_1=";
        const char* valKey = g_interval10 ? "v10=" : "v1=";
        size_t hdrLen = strlen(hdrKey);
        size_t valLen = strlen(valKey);

        while (fgets(line, sizeof(line), f)) {
            size_t n = strlen(line);
            while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
            if (strncmp(line, "hub_summary=", 12) == 0) g_app->updateModel(103, line + 12);
            else if (strncmp(line, hdrKey, hdrLen) == 0) g_app->updateModel(202, line + hdrLen);
            else if (strncmp(line, valKey, valLen) == 0) {
                snprintf(g_rawBars, sizeof(g_rawBars), "%s", line + valLen);
                parseBarsCsv(g_rawBars, g_curBars);
            }
            else if (strncmp(line, "eng_raw=", 8) == 0) {
                snprintf(g_rawEng, sizeof(g_rawEng), "%s", line + 8);
                parseEngRaw(g_rawEng, g_curEd);
            }
            else if (strncmp(line, "perf_raw=", 9) == 0) {
                snprintf(g_rawPerf, sizeof(g_rawPerf), "%s", line + 9);
                parsePerfRaw(g_rawPerf, g_curPd);
            }
            else if (strncmp(line, "sport_raw=", 10) == 0) {
                snprintf(g_rawSport, sizeof(g_rawSport), "%s", line + 10);
                parseSportRaw(g_rawSport, g_curSd);
            }
            else if (strncmp(line, "inj_raw=", 8) == 0) {
                snprintf(g_rawInj, sizeof(g_rawInj), "%s", line + 8);
                parseInjRaw(g_rawInj, g_curId);
            }
            else if (strncmp(line, "batt_raw=", 9) == 0) {
                snprintf(g_rawBatt, sizeof(g_rawBatt), "%s", line + 9);
                parseBattRaw(g_rawBatt, g_curBd);
            }
            else if (strncmp(line, "dtc_raw=", 8) == 0) {
                snprintf(g_rawDtc, sizeof(g_rawDtc), "%s", line + 8);
                parseDtcRaw(g_rawDtc, g_curDd);
            }
        }
        fclose(f);
    }

    /* Always prioritize the currently focused page first so it NEVER starves or stays black! */
    int activeSlot = pageToSlot(g_activePage);
    if (activeSlot >= 0) {
        if (sendPageImage(activeSlot, forceChart)) return;
    }
    /* Otherwise rotate round-robin through all 8 pages so every page stays pre-warmed. */
    for (int i = 0; i < 8; ++i) {
        int s = (g_rrSlot + i) % 8;
        if (sendPageImage(s, false)) {
            g_rrSlot = (s + 1) % 8;
            return;
        }
    }
}

template<unsigned PAGE>
static bool onPageFocus(void*, const bmw::Parcel& p) {
    bool focused = false;
    p.readBool(focused);
    if (focused) {
        g_activePage = PAGE;
        refreshModels(true);
    } else if (g_activePage == PAGE) {
        g_activePage = 0;
    }
    return true;
}

static void applyLanguageTexts() {
    if (!g_app) return;
    unsigned off = g_langEt ? 1000u : 0u;
    static const unsigned kTextModels[] = {
        100u, 101u, 102u, 104u, 105u, 106u, 107u, 108u, 1090u,
        200u, 203u, 204u, 300u, 307u, 400u, 401u, 500u, 600u, 700u, 800u, 801u, 900u
    };
    for (size_t i = 0; i < sizeof(kTextModels) / sizeof(kTextModels[0]); ++i) {
        unsigned id = kTextModels[i];
        bmw::TextID tid(id + off);
        g_app->updateModel(id, tid);
    }
}

static bool onToggleLang(void*, const bmw::Parcel&) {
    g_langEt = !g_langEt;
    saveLang();
    applyLanguageTexts();
    g_lastEngKey[0] = g_lastPerfKey[0] = g_lastSportKey[0] = '\0';
    g_lastInjKey[0] = g_lastBattKey[0] = g_lastDtcKey[0] = g_lastXrayKey[0] = '\0';
    refreshModels();
    return true;
}

static bool onToggleInterval(void*, const bmw::Parcel&) {
    g_interval10 = !g_interval10;
    refreshModels(true);
    return true;
}

static bool onResetHistory(void*, const bmw::Parcel&) {
    sendCmd(g_interval10 ? "reset10" : "reset1");
    return true;
}

static bool onRefreshUds(void*, const bmw::Parcel&) {
    sendCmd("poll");
    return true;
}

static bool onResetPerf(void*, const bmw::Parcel&) {
    sendCmd("reset_perf");
    return true;
}

static bool onScanDtc(void*, const bmw::Parcel&) {
    sendCmd("scan_dtc");
    return true;
}

static void launchBootScript() {
    char script[128];
    snprintf(script, sizeof(script), "%s/ds-boot.sh", kSlotLink);
    if (access(script, F_OK) != 0) return;
    int nul = open("/dev/null", O_RDWR);
    if (nul < 0) return;
    int fdmap[3] = { nul, nul, nul };
    struct inheritance inh;
    memset(&inh, 0, sizeof(inh));
    inh.flags = SPAWN_SETGROUP | SPAWN_SETSIGDEF | SPAWN_SETSIGMASK | SPAWN_NOZOMBIE;
    inh.pgroup = SPAWN_NEWPGROUP;
    sigfillset(&inh.sigdefault);
    sigemptyset(&inh.sigmask);
    char* argv[] = { (char*)"/bin/sh", script, NULL };
    (void)spawn("/bin/sh", 3, fdmap, &inh, argv, environ);
    close(nul);
}

static void subscribeCds() {
    if (!g_app || g_cdsSubscribed) return;
    g_cdsSubscribed = true;
    struct Sub { const char* name; bool (*fn)(void*, const bmw::BasicString<unsigned short>&); };
    static const Sub kSubs[] = {
        {"driving.speedActual", onSpeed},
        {"engine.consumption", onCons},
        {"driving.averageConsumption", onAvgCons},
        {"sensors.fuel", onFuel},
        {"engine.temperature", onEngTemp},
        {"sensors.temperatureExterior", onExtTemp},
    };
    for (size_t i = 0; i < sizeof(kSubs) / sizeof(kSubs[0]); ++i) {
        bmw::BasicString<char> prop(kSubs[i].name);
        bmw::CdsDelegate d;
        d.object = &g_cds;
        d.stub = kSubs[i].fn;
        g_app->cdsAddPropertyChangedEventHandler(prop, 500u, d);
    }
}

class Ticker : public bmw::Runnable {
public:
    virtual void run() {
        if (!g_app) return;
        long long elapsed = nowMs() - g_startMs;
        if (!g_cdsSubscribed && elapsed >= 3000LL) subscribeCds();
        if (!g_provenMarked && elapsed >= 120000LL) {
            g_provenMarked = true;
            char p[128];
            snprintf(p, sizeof(p), "%s/unproven", kSlotLink);
            unlink(p);
            snprintf(p, sizeof(p), "%s/proven", kSlotLink);
            int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd >= 0) close(fd);
        }
        refreshModels();
        g_app->post(this, 1000u);
    }
};

static Ticker* g_ticker = NULL;

struct PluginAppInfo {
    unsigned short major, minor;
    const char *name, *vendor;
    void *(*create)(void *, const char *, const void *, const void *);
    void (*destroy)(void *);
};

static void* createApp(void* disp, const char* name, const void* b1, const void* b2) {
    memset(&g_cds, 0, sizeof(g_cds));
    g_startMs = nowMs();
    g_cdsSubscribed = false;
    g_provenMarked = false;

    bmw::BasicString<char> appName(name ? name : "NbtDriveStats");
    g_app = new (std::nothrow) bmw::PluginApp(
        *reinterpret_cast<bmw::IDispatcher*>(disp),
        appName,
        *reinterpret_cast<const bmw::Bundle*>(b1),
        *reinterpret_cast<const bmw::Bundle*>(b2));
    if (!g_app) return NULL;

    /* BMW Delegate checks object != NULL before invoking stub! */
    loadLang();
    bmw::ActionDelegate dLang   = {&g_cds, onToggleLang};
    bmw::ActionDelegate dToggle = {&g_cds, onToggleInterval};
    bmw::ActionDelegate dReset  = {&g_cds, onResetHistory};
    bmw::ActionDelegate dUds    = {&g_cds, onRefreshUds};
    bmw::ActionDelegate dPerf   = {&g_cds, onResetPerf};
    bmw::ActionDelegate dDtc    = {&g_cds, onScanDtc};
    g_app->addHandler(19u, dLang);
    g_app->addHandler(21u, dToggle);
    g_app->addHandler(22u, dReset);
    g_app->addHandler(31u, dUds);
    g_app->addHandler(41u, dPerf);
    g_app->addHandler(81u, dDtc);
    bmw::ActionDelegate dF20 = {&g_cds, onPageFocus<20u>};
    bmw::ActionDelegate dF30 = {&g_cds, onPageFocus<30u>};
    bmw::ActionDelegate dF40 = {&g_cds, onPageFocus<40u>};
    bmw::ActionDelegate dF50 = {&g_cds, onPageFocus<50u>};
    bmw::ActionDelegate dF60 = {&g_cds, onPageFocus<60u>};
    bmw::ActionDelegate dF70 = {&g_cds, onPageFocus<70u>};
    bmw::ActionDelegate dF80 = {&g_cds, onPageFocus<80u>};
    bmw::ActionDelegate dF90 = {&g_cds, onPageFocus<90u>};
    g_app->addHandler(20u, 1u, dF20);
    g_app->addHandler(30u, 1u, dF30);
    g_app->addHandler(40u, 1u, dF40);
    g_app->addHandler(50u, 1u, dF50);
    g_app->addHandler(60u, 1u, dF60);
    g_app->addHandler(70u, 1u, dF70);
    g_app->addHandler(80u, 1u, dF80);
    g_app->addHandler(90u, 1u, dF90);

    g_app->start();
    if (g_langEt) applyLanguageTexts();
    launchBootScript();

    g_ticker = new (std::nothrow) Ticker();
    if (g_ticker) g_app->post(g_ticker, 1000u);
    return g_app;
}

static void destroyApp(void* app) {
    if (app && app == g_app) {
        g_app->stop();
        delete g_app;
        g_app = NULL;
    }
    delete g_ticker;
    g_ticker = NULL;
}

} // namespace

extern "C" {
PluginAppInfo pluginAppInfo = {
    1, 0, "NbtDriveStats", "DriveStats", createApp, destroyApp
};
}

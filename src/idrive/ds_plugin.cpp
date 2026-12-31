/* SPDX-License-Identifier: GPL-3.0-only
 * ds_plugin.cpp - BMW NBT iDrive RHMI plugin (libNbtDriveStatsMain.so) for NBT-DriveStats.
 *
 * Appears under Vehicle information (Etch ID 219).
 *   - Subscribes to live BMW CDS driving/fuel/engine properties and writes /fs/ram3/nbt-ds-cds.txt
 *   - Displays 15-bar Volvo-style Fuel History (1 km / 10 km switchable)
 *   - Displays profile-specific engine and gearbox telemetry from nbt_drivestats_svc
 */
#include "nbt_image_abi.hpp"
#include "fuel_chart_png.hpp"
#include "ds_fault_text.hpp"
#include "../common/ds_clear.hpp"
#include "../common/ds_dpf_clock.hpp"
#include "../common/ds_regen.hpp"
#include "../common/ds_service.hpp"
#include "../common/ds_valid.hpp"
#include "ds_speedlock.hpp"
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
    void updateModel(unsigned, const class DataTableBase&);
    bool start();
    void stop();
    void cdsAddPropertyChangedEventHandler(BasicString<char>&, unsigned, const CdsDelegate&);
    void cdsRemovePropertyChangedEventHandler(BasicString<char>&);
    void setProperty(unsigned, unsigned, const Parcel&);
private:
    uint32_t opaque_[1024];
};
class Variant {
public:
    struct Box { virtual ~Box() {} virtual int type() const = 0; virtual Box* clone() const = 0; };
    Box* obj;
};
template<class K, class V> class Map {
public:
    Map() : table_(0), hashSize_(17), count_(0), free_(0), blocks_(0), blockSize_(10) {}
    V& operator[](const K&);
private:
    void* table_; unsigned hashSize_, count_; void* free_; void* blocks_; unsigned blockSize_;
};
class DataTableBase {
public:
    DataTableBase(Map<unsigned, Variant>*, unsigned);
private:
    unsigned char s_[16];
};
}

namespace {

const char* const kCdsFile = "/fs/ram3/nbt-ds-cds.txt";
const char* const kCdsTmp  = "/fs/ram3/nbt-ds-cds.tmp";
const char* const kCmdFile = "/fs/ram3/nbt-ds-cmd";
const char* const kStateFile = "/fs/ram3/nbt-ds-state.txt";
const char* const kFaultsFile = "/fs/ram3/nbt-ds-faults.txt";
const char* const kSlotLink = "/fs/ram3/nbt-ds-slot";

struct TextCell : bmw::Variant::Box {
    bmw::BasicString<char> v;
    explicit TextCell(const char* s) : v(s) {}
    int type() const { return 0x22; }
    Box* clone() const { return new TextCell(*this); }
};

struct UiEcuFaults {
    unsigned addr;
    unsigned sgbd;   /* Full 24-bit F150 index published by the existing scanner. */
    char tag[10];
    char name[28];
    int count;
    unsigned int codes[32];
    unsigned char status[32];
};

struct UiFaultScan {
    int state;   /* 0=idle, 1=done, 2=scanning */
    int done, total, found, faulty, totalDtcs;
    int ecuCount;
    UiEcuFaults ecus[64];
};

static UiFaultScan g_faultScan;
static ds_catalog::Catalog g_dtcDb = {};
static ds_fault::Rows g_faultText = {};
static int g_faultPage = 0;
static bool g_dbTried = false;
static int g_selectedEcu = 0;
static unsigned g_shownEcuListHash = 0;
static unsigned g_shownFaultListHash = 0;
static char g_shownEcuHdr[128] = "";
static char g_shownFaultHdr[128] = "";

static unsigned fnvStr(unsigned h, const char* s) {
    for (; *s; ++s) h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}

static bool loadFaultScan() {
    FILE* f = fopen(kFaultsFile, "r");
    if (!f) return false;
    UiFaultScan ns;
    memset(&ns, 0, sizeof(ns));
    char line[256];
    int cur = -1;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "SCAN ", 5) == 0) {
            sscanf(line + 5, "%d %d %d %d %d %d",
                   &ns.state, &ns.done, &ns.total, &ns.found, &ns.faulty, &ns.totalDtcs);
        } else if (strncmp(line, "ECU ", 4) == 0 && ns.ecuCount < 64) {
            unsigned addr = 0;
            char tag[10] = "", name[28] = "";
            int cnt = 0;
            if (sscanf(line + 4, "%x %9s %27s %d", &addr, tag, name, &cnt) >= 4) {
                cur = ns.ecuCount++;
                ns.ecus[cur].addr = addr;
                snprintf(ns.ecus[cur].tag, sizeof(ns.ecus[cur].tag), "%s", tag);
                snprintf(ns.ecus[cur].name, sizeof(ns.ecus[cur].name), "%s", name);
                ns.ecus[cur].count = 0;
            }
        } else if (strncmp(line, "SGBD ", 5) == 0 && cur >= 0) {
            unsigned index=0;
            if (sscanf(line+5,"%x",&index)==1 && index<=0xffffffu) ns.ecus[cur].sgbd=index;
        } else if (strncmp(line, "DTC ", 4) == 0 && cur >= 0 && ns.ecus[cur].count < 32) {
            unsigned code = 0, st = 0;
            if (sscanf(line + 4, "%x %x", &code, &st) == 2) {
                int idx = ns.ecus[cur].count++;
                ns.ecus[cur].codes[idx] = code;
                ns.ecus[cur].status[idx] = (unsigned char)st;
            }
        }
    }
    fclose(f);
    g_faultScan = ns;
    return true;
}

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
    bool haveSpeed;
    long long speedStamp, tankStamp;
    unsigned valid;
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
static ds_regen_ui::Button g_regen;
static int g_regenState=ds_regen_ui::UNKNOWN_STATE;
static bool g_regenProfile=false;
static unsigned g_regenLocation=0, g_regenText=0;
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
    if (g_cds.haveSpeed) fprintf(f, "speed=%.2f\n", g_cds.speed);
    fprintf(f, "speed_stamp=%lld\ntank_stamp=%lld\n", g_cds.speedStamp, g_cds.tankStamp);
    fprintf(f,"cds_valid=%u\n", g_cds.valid);
    if (g_cds.haveCons) fprintf(f, "cons=%u\n", g_cds.cons);
    fprintf(f, "avg1=%.2f\nrange=%.1f\ntank=%.4f\ncoolant=%.1f\noil=%.1f\next=%.1f\n",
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
    g_cds.haveSpeed = jsonNumber(b, "\"speedActual\"", x) && x>=0.0 && x<500.0;
    g_cds.speed = g_cds.haveSpeed ? x : 0;
    g_cds.speedStamp = g_cds.haveSpeed ? nowMs() : 0;
    if (!g_cds.haveSpeed || g_cds.speed!=0.0) g_regen.cancel();
    writeCdsFile();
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
    const bool validTank = jsonNumber(b, "\"tanklevel\"", x) && x>=0.0 && x<=150.0;
    g_cds.tank = validTank ? x : 0;
    g_cds.tankStamp = validTank ? nowMs() : 0;
    writeCdsFile();
    return true;
}

static bool onEngTemp(void*, const bmw::BasicString<unsigned short>& v) {
    char b[160]; cdsToAscii(v, b, sizeof(b));
    double x = 0;
    if (jsonNumber(b, "\"engine\"", x)) { g_cds.coolant = x; g_cds.valid |= ds_valid::COOLANT; }
    if (jsonNumber(b, "\"oil\"", x)) { g_cds.oil = x; g_cds.valid |= ds_valid::OIL; }
    writeCdsFile();
    return true;
}

static bool onExtTemp(void*, const bmw::BasicString<unsigned short>& v) {
    char b[128]; cdsToAscii(v, b, sizeof(b));
    double x = 0;
    if (jsonNumber(b, "\"temperatureExterior\"", x)) { g_cds.ext = x; g_cds.valid |= ds_valid::EXT; writeCdsFile(); }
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

static uint8_t g_pngBuf[1200000];
static int g_lastRenderedSlot = -1;
static char g_lastRenderedKey[512] = "";
static ds_chart::EngineDashData g_curEd;
static ds_chart::PerfDashData g_curPd;
static ds_chart::SportDashData g_curSd;
static ds_chart::InjectorDashData g_curId;
static ds_chart::BatteryDashData g_curBd;
static ds_chart::DtcDashData g_curDd;
static ds_chart::WarmupTraceData g_wt;
static int g_traceTick = 0;
static long long g_boostStamp=0,g_plottedBoost=0;
static bool g_waitForSample=false;

static void pushHist(float* arr, int& count, float v) {
    if (count < 60) arr[count++] = v;
    else { memmove(arr, arr + 1, 59 * sizeof(float)); arr[59] = v; }
}

static void recordLiveTraces() {
    // Count samples, not redraws. A missing measurement still needs
    // one gap in the trace rather than a copy of the previous point.
    bool good=(g_curEd.valid & ds_valid::BOOST)!=0;
    g_waitForSample=g_boostStamp>0 && g_boostStamp==g_plottedBoost &&
                    good==((g_wt.valid & ds_valid::BOOST)!=0);
    if (g_waitForSample) return;
    g_plottedBoost=g_boostStamp;
    ++g_traceTick;
    float spd = (float)(g_cds.speed > 0.1 ? g_cds.speed : g_curPd.speedKmh);
    pushHist(g_curPd.speedTrace, g_curPd.traceCount, spd);
    const unsigned valid = g_curEd.valid;
    const double bst = g_curEd.boostBar;
    g_wt.valid = valid;
    g_wt.box = g_curEd.box;
    if ((valid & ds_valid::BOOST) && (!g_wt.havePeak || bst > g_wt.peakBoostBar)) {
        g_wt.peakBoostBar = bst;
        g_wt.havePeak = true;
    }
    g_wt.oilC = g_curEd.oilC; g_wt.coolantC = g_curEd.coolantC; g_wt.egsOilC = g_curEd.egsOilC;
    g_wt.boostBar = bst; g_wt.railBar = g_curEd.railBar; g_wt.udsOk = g_curEd.udsOk;
    int bc = g_wt.boostCount;
    pushHist(g_wt.boostHist, bc, (valid & ds_valid::BOOST) ? (float)bst : ds_chart::kTraceMissing);
    int rc = g_wt.boostCount;
    pushHist(g_wt.railHist, rc, (valid & ds_valid::RAIL) ? (float)g_curEd.railBar : ds_chart::kTraceMissing);
    g_wt.boostCount = bc;
    if (g_wt.thermCount == 0 || (g_traceTick % 5) == 0) {
        int tc = g_wt.thermCount;
        pushHist(g_wt.oilHist, tc, (valid & ds_valid::OIL) ? (float)g_curEd.oilC : ds_chart::kTraceMissing);
        int tc2 = g_wt.thermCount;
        pushHist(g_wt.coolHist, tc2, (valid & ds_valid::COOLANT) ? (float)g_curEd.coolantC : ds_chart::kTraceMissing);
        int tc3 = g_wt.thermCount;
        pushHist(g_wt.egsHist, tc3, (valid & ds_valid::EGS_OIL) ? (float)g_curEd.egsOilC : ds_chart::kTraceMissing);
        g_wt.thermCount = tc;
    }
}
static double g_curBars[15] = {-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1};
static char g_rawBars[160] = "", g_rawEng[256] = "", g_rawPerf[256] = "", g_rawSport[256] = "";
static char g_rawInj[384] = "", g_rawBatt[256] = "", g_rawDtc[256] = "";
static char g_rawProfile[96] = "", g_rawEgs[64] = "";
static unsigned g_activePage = 0;
static int g_rateIdx = 0; /* 0=1000ms, 1=500ms, 2=250ms, 3=2000ms */
static const int kRateMs[4] = {1000, 500, 250, 2000};
static const char* const kRateFile = "/var/opt/hmi/data/rw/NbtDriveStatsRT/rate.txt";
static int g_fsPage = 0; /* 0=X-Ray, 1=Sport, 2=Fuel, 3=Engine, 4=Perf, 5=Inj, 6=Batt */
static int g_pollMs = 1000;
static const unsigned kFsState = 95u;

// The worker publishes either an actual/ratio pair or a requested torque
// alone. Missing measurements use sentinels, missing support hides the tile.
struct XDriveReading {
    int supported,nm,pct;
    void invalidate() { nm=-99999; pct=-1; }
    void reset() { supported=0; invalidate(); }
    static long long timestamp(const char* raw) {
        long long ms=0;
        // Decimal milliseconds in CLOCK_MONOTONIC, the same clock as nowMs().
        for (int i=0;raw[i];++i) {
            if (i>=18 || raw[i]<'0' || raw[i]>'9') return 0;
            ms=ms*10+(raw[i]-'0');
        }
        return ms;
    }
    void parse(const char* line,bool requestOnly) {
        reset();
        if (!line || !*line || strspn(line,"+-0123456789,")!=strlen(line)) return;
        char* end=NULL;
        const long torque=strtol(line,&end,10);
        if (end==line || torque < -99999 || torque > 99999) return;
        if (requestOnly) {
            if (*end) return;
            supported=2;
            nm=(int)torque;
            return;
        }
        if (*end!=',') return;
        const char* percent=end+1;
        const long ratio=strtol(percent,&end,10);
        if (end==percent || *end || ratio < -1 || ratio > 9999999) return;
        supported=1;
        nm=(int)torque;
        pct=nm==-99999?-1:(int)ratio;
    }
};
static XDriveReading g_xdrive={0,-99999,-1};
static long long g_xrayEntered=0;

/* A short RAM-only lease lets the service notice tab switches without
 * competing with scan, rate or reset commands. Expire if HMI goes away. */
static long long g_dpfStamp=0;
static ds_dpf::View g_lastView=ds_dpf::NORMAL;
static ds_dpf::View updateDpfFocus(long long now) {
    const ds_dpf::View view=ds_dpf::focus(g_activePage,g_fsPage);
    // The toolbar can redraw synchronously before refreshModels runs.
    if (view!=ds_dpf::XRAY) { g_xrayEntered=0; g_xdrive.reset(); }
    else if (!g_xrayEntered || now<g_xrayEntered) { g_xrayEntered=now; g_xdrive.reset(); }
    if (view!=ds_dpf::NORMAL && (view!=g_lastView || !g_dpfStamp || now-g_dpfStamp>=1000)) {
        char stamp[48]; snprintf(stamp,sizeof(stamp),"%lld %d\n",now,(int)view);
        if (ds_clear::publish(ds_dpf::kPage,stamp)) { g_dpfStamp=now; g_lastView=view; }
    } else if (view==ds_dpf::NORMAL && g_dpfStamp) {
        unlink(ds_dpf::kPage);
        g_dpfStamp=0; g_lastView=ds_dpf::NORMAL;
    }
    return view;
}

static void loadRate() {
    FILE* f = fopen(kRateFile, "r");
    if (!f) return;
    int ms = 1000;
    if (fscanf(f, "%d", &ms) == 1) {
        for (int i = 0; i < 4; ++i) if (kRateMs[i] == ms) g_rateIdx = i;
    }
    fclose(f);
}

static void saveRate() {
    FILE* f = fopen(kRateFile, "w");
    if (!f) return;
    fprintf(f, "%d\n", kRateMs[g_rateIdx]);
    fclose(f);
}

static void applyRateText() {
    if (!g_app) return;
    unsigned off = g_langEt ? 1000u : 0u;
    bmw::TextID tid(1096u + (unsigned)g_rateIdx + off);
    g_app->updateModel(1096u, tid);
}

static void sendActiveRate(bool active) {
    int ms = active ? kRateMs[g_rateIdx] : (kRateMs[g_rateIdx] > 1000 ? kRateMs[g_rateIdx] : 1000);
    char c[24];
    snprintf(c, sizeof(c), "rate %d", ms);
    sendCmd(c);
}

/* Numeric fields must be complete. A missing final cell cannot turn into
   a plausible measured zero while its validity bit remains set. */
static bool parseCsvDoubles(const char* s, double* vals, int count) {
    for (int i = 0; i < count; ++i) vals[i] = 0.0;
    for (int i = 0; i < count; ++i) {
        char* end = NULL;
        if (!s || !*s) return false;
        const double value = strtod(s, &end);
        if (end == s || !(value >= -1e9 && value <= 1e9)) return false;
        if (*end != (i == count - 1 ? '\0' : ',')) return false;
        vals[i] = value;
        s = end + 1;
    }
    return true;
}

static void parseEngRaw(const char* s, ds_chart::EngineDashData& d) {
    memset(&d, 0, sizeof(d));
    double vals[18];
    if (!parseCsvDoubles(s, vals, 18) || vals[13] < 0 || vals[13] != (unsigned)vals[13]) return;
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
    d.valid = (unsigned)vals[13];
    d.loadPct = vals[14];
    d.diffHpa = vals[15];
    d.socPct = vals[16];
    d.sootLoadG = vals[17];
}

static void parseProfileRaw(const char* s, ds_chart::EngineDashData& d) {
    const bool rpmValid = (d.valid & ds_valid::RPM) != 0;
    d.valid &= ~ds_valid::RPM;
    d.engineName[0] = d.gearboxName[0] = '\0';
    d.family = d.box = 0;
    d.rpm = 0;
    if (!s || !*s) return;
    char* end = NULL;
    const long family = strtol(s, &end, 10);
    if (end == s || *end != ',' || family < 0 || family > 3) return;
    s = end + 1;
    const double rpm = strtod(s, &end);
    if (end == s || *end != ',') return;
    const char* engine = end + 1;
    const char* c1 = strchr(engine, ',');
    if (!c1 || c1 == engine || c1 - engine > 16) return;
    const char* gearbox = c1 + 1;
    const char* c2 = strchr(gearbox, ',');
    if (!c2 || c2 == gearbox || c2 - gearbox > 16) return;
    const long box = strtol(c2 + 1, &end, 10);
    if (end == c2 + 1 || *end || box < 0 || box > 255) return;
    d.family = (int)family;
    d.box = (int)box;
    if (rpmValid && rpm >= 0.0 && rpm <= 100000.0) {
        d.rpm = rpm;
        d.valid |= ds_valid::RPM;
    }
    if (c1 - engine != 1 || *engine != '-')
        snprintf(d.engineName, sizeof(d.engineName), "%.*s", (int)(c1 - engine), engine);
    if (c2 - gearbox != 1 || *gearbox != '-')
        snprintf(d.gearboxName, sizeof(d.gearboxName), "%.*s", (int)(c2 - gearbox), gearbox);
}

static void parseEgsRaw(const char* s, ds_chart::EngineDashData& d) {
    d.egsGear[0] = '\0';
    d.egsLockup[0] = '\0';
    const bool iatValid = (d.valid & ds_valid::IAT) != 0;
    d.valid &= ~ds_valid::IAT;
    d.iatC = 0;
    if (!s || !s[0]) return;
    const char* c1 = strchr(s, ',');
    if (!c1) return;
    size_t n1 = (size_t)(c1 - s);
    if (n1 >= sizeof(d.egsGear)) n1 = sizeof(d.egsGear) - 1;
    memcpy(d.egsGear, s, n1);
    d.egsGear[n1] = '\0';
    const char* p2 = c1 + 1;
    const char* c2 = strchr(p2, ',');
    if (c2) {
        size_t n2 = (size_t)(c2 - p2);
        if (n2 >= sizeof(d.egsLockup)) n2 = sizeof(d.egsLockup) - 1;
        memcpy(d.egsLockup, p2, n2);
        d.egsLockup[n2] = '\0';
        char* end = NULL;
        double iat = strtod(c2 + 1, &end);
        if (iatValid && end != c2 + 1 && !*end && iat >= -273.15 && iat <= 1000.0) {
            d.iatC = iat;
            d.valid |= ds_valid::IAT;
        }
    } else {
        snprintf(d.egsLockup, sizeof(d.egsLockup), "%s", p2);
    }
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
    double vals[15];
    if (!parseCsvDoubles(s, vals, 15)) return;
    if (vals[0] < 0 || vals[0] > 12 || vals[0] != (int)vals[0] ||
        vals[1] < 0 || vals[1] > 4095 || vals[1] != (int)vals[1] ||
        vals[2] < 0 || vals[2] > 5 || vals[2] != (int)vals[2]) return;
    d.cylCount = (int)vals[0];
    d.kind = (unsigned)vals[2];
    d.validCyl = d.kind ? ((unsigned)vals[1] & ((1u << d.cylCount) - 1)) : 0;
    d.udsOk = d.validCyl != 0;
    for (int i = 0; i < d.cylCount; ++i) {
        if (d.validCyl & (1u << i)) d.corr[i] = vals[3 + i];
    }
}

static void parseBattRaw(const char* s, ds_chart::BatteryDashData& d) {
    memset(&d, 0, sizeof(d));
    d.capacityAh = d.sohPct = d.previousSocPct = -1;
    if (!s || !*s) return;
    /* Older workers stop after the validity mask. Keep a missing or invalid
       optional field from discarding the live IBS measurements. */
    const char* tail = s;
    for (int i = 0; i < 6 && tail; ++i) {
        if (i) ++tail;
        tail = strchr(tail, ',');
    }
    char base[256];
    if (tail) {
        if ((size_t)(tail - s) >= sizeof(base)) return;
        memcpy(base, s, (size_t)(tail - s));
        base[tail - s] = '\0';
        s = base;
    }
    double vals[6];
    if (!parseCsvDoubles(s, vals, 6) || vals[5] < 0 || vals[5] != (unsigned)vals[5]) return;
    d.valid = (unsigned)vals[5] & (ds_valid::VOLTAGE | ds_valid::SOC | ds_valid::CURRENT | ds_valid::BATT_TEMP);
    d.udsOk = vals[0] > 0.5;
    d.voltageV = vals[1];
    d.currentA = vals[2];
    d.socPct = vals[3];
    d.tempC = vals[4];
    int* const fields[] = { &d.capacityAh, &d.sohPct, &d.previousSocPct };
    for (int i = 0; i < 3 && tail; ++i) {
        const char* cell = tail + 1;
        tail = strchr(cell, ',');
        char* end = NULL;
        const long value = strtol(cell, &end, 10);
        if (end == cell || (*end && *end != ',')) continue;
        if (i == 0 ? (value <= 0 || value > 999) : (value < 0 || value > 100)) continue;
        *fields[i] = (int)value;
        d.extraMask |= 1u << i;
    }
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

/* Parse related rows together. The producer's line order must not decide
   whether parseEngRaw() clears the gearbox or profile metadata. */
static void parseTelemetrySnapshot() {
    ds_chart::EngineDashData d;
    parseEngRaw(g_rawEng, d);
    parseEgsRaw(g_rawEgs, d);
    parseProfileRaw(g_rawProfile, d);
    if (d.family==1) d.regenState=g_regenState;
    if (!(d.valid & ds_valid::GEAR)) d.egsGear[0] = d.egsLockup[0] = '\0';
    if (d.family != g_curEd.family || d.box != g_curEd.box ||
        strcmp(d.engineName, g_curEd.engineName) || strcmp(d.gearboxName, g_curEd.gearboxName)) {
        g_regen.cancel();
        memset(&g_wt, 0, sizeof(g_wt));
        g_traceTick = 0;
        g_plottedBoost=0;
    }
    g_curEd = d;
    parseInjRaw(g_rawInj, g_curId);
    parseSportRaw(g_rawSport, g_curSd);
    g_curSd.valid = d.valid;
    g_curSd.oilC = d.oilC;
    g_curSd.coolantC = d.coolantC;
    g_curSd.boostBar = d.boostBar;
    parseBattRaw(g_rawBatt, g_curBd);
    if (!(g_curBd.valid & ds_valid::SOC) && (d.valid & ds_valid::SOC)) {
        g_curBd.valid |= ds_valid::SOC;
        g_curBd.socPct = d.socPct;
    }
    if (!(g_curBd.valid & ds_valid::VOLTAGE) && (d.valid & ds_valid::VOLTAGE)) {
        g_curBd.valid |= ds_valid::VOLTAGE;
        g_curBd.voltageV = d.battV;
    }
}

static void fillXray(ds_chart::CarXrayData& xd) {
    memset(&xd, 0, sizeof(xd));
    xd.xDrive = g_xdrive.supported;
    xd.driveNm = g_xdrive.nm;
    xd.drivePct = g_xdrive.pct;
    xd.valid = g_curEd.valid | g_curBd.valid;
    xd.family = g_curEd.family;
    xd.box = g_curEd.box;
    xd.rpm = g_curEd.rpm;
    xd.iatC = g_curEd.iatC;
    xd.coolantC = g_curEd.coolantC;
    xd.oilC = g_curEd.oilC;
    xd.egsOilC = g_curEd.egsOilC;
    xd.extC = g_curEd.extC;
    xd.sootG = g_curEd.sootG;
    xd.dpfTempC = g_curEd.dpfTempC;
    xd.regenActive = g_curEd.regenActive;
    xd.boostBar = g_curEd.boostBar;
    xd.socPct = g_curBd.socPct;
    xd.battV = g_curBd.voltageV;
    xd.rangeKm = g_cds.range;
    xd.gLong = g_curSd.gLong;
    xd.maxG = g_curSd.maxG;
    xd.udsOk = g_curEd.udsOk;
    xd.battOk = g_curBd.udsOk;
    snprintf(xd.egsGear, sizeof(xd.egsGear), "%s", g_curEd.egsGear);
    snprintf(xd.egsLockup, sizeof(xd.egsLockup), "%s", g_curEd.egsLockup);
}

static bool sendPageImage(int slot, bool force) {
    if (!g_app) return false;
    char key[sizeof(g_lastRenderedKey)] = "";
    unsigned pngLen = 0;
    switch (slot) {
    case 0: // Fuel
        snprintf(key, sizeof(key), "0:%d:%s", g_interval10 ? 10 : 1, g_rawBars);
        if (!force && g_lastRenderedSlot == slot && strcmp(key, g_lastRenderedKey) == 0) return false;
        pngLen = ds_chart::renderFuelChartPng(g_curBars, g_interval10, g_pngBuf);
        break;
    case 1: // Engine
        snprintf(key, sizeof(key), "1:%d:%d:%d:%u:%s:%s:%s", g_langEt ? 1 : 0, g_curEd.regenState, g_curEd.regenNotice, g_curEd.valid, g_rawEng, g_rawEgs, g_rawProfile);
        if (!force && g_lastRenderedSlot == slot && strcmp(key, g_lastRenderedKey) == 0) return false;
        pngLen = ds_chart::renderEngineDpfPng(g_curEd, g_pngBuf, g_langEt);
        break;
    case 2: // Perf
        snprintf(key, sizeof(key), "2:%d:%s", g_langEt ? 1 : 0, g_rawPerf);
        if (!force && g_lastRenderedSlot == slot && strcmp(key, g_lastRenderedKey) == 0) return false;
        pngLen = ds_chart::renderPerfTimerPng(g_curPd, g_pngBuf, g_langEt);
        break;
    case 3: // Sport
        snprintf(key, sizeof(key), "3:%d:%u:%.2f:%.1f:%.1f:%s", g_langEt ? 1 : 0, g_curSd.valid,
                 g_curSd.boostBar, g_curSd.oilC, g_curSd.coolantC, g_rawSport);
        if (!force && g_lastRenderedSlot == slot && strcmp(key, g_lastRenderedKey) == 0) return false;
        pngLen = ds_chart::renderSportTurboPng(g_curSd, g_pngBuf, g_langEt);
        break;
    case 4: // Injectors
        snprintf(key, sizeof(key), "4:%d:%s", g_langEt ? 1 : 0, g_rawInj);
        if (!force && g_lastRenderedSlot == slot && strcmp(key, g_lastRenderedKey) == 0) return false;
        pngLen = ds_chart::renderInjectorsPng(g_curId, g_pngBuf, g_langEt);
        break;
    case 5: // Battery
        snprintf(key, sizeof(key), "5:%d:%u:%.2f:%.0f:%s", g_langEt ? 1 : 0, g_curBd.valid,
                 g_curBd.voltageV, g_curBd.socPct, g_rawBatt);
        if (!force && g_lastRenderedSlot == slot && strcmp(key, g_lastRenderedKey) == 0) return false;
        pngLen = ds_chart::renderBatteryIbsPng(g_curBd, g_pngBuf, g_langEt);
        break;
    case 6: // DTC
        snprintf(key, sizeof(key), "6:%d:%s", g_langEt ? 1 : 0, g_rawDtc);
        if (!force && g_lastRenderedSlot == slot && strcmp(key, g_lastRenderedKey) == 0) return false;
        pngLen = ds_chart::renderDtcPng(g_curDd, g_pngBuf, g_langEt);
        break;
    case 7: { // Car X-Ray
        ds_chart::CarXrayData xd;
        fillXray(xd);
        snprintf(key, sizeof(key), "7:%d,%d,%d:%u:%d:%s:%s:%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%d,%.1f,%.0f,%.1f,%.0f,%.2f,%.2f",
                 xd.xDrive, xd.driveNm, xd.drivePct, xd.valid, g_langEt ? 1 : 0, g_rawProfile, g_rawEgs,
                 xd.coolantC, xd.oilC, xd.egsOilC, xd.extC, xd.sootG, xd.dpfTempC,
                 xd.regenActive, xd.boostBar, xd.socPct, xd.battV, xd.rangeKm, xd.gLong, xd.maxG);
        if (!force && g_lastRenderedSlot == slot && strcmp(key, g_lastRenderedKey) == 0) return false;
        pngLen = ds_chart::renderCarXrayPng(xd, g_pngBuf, g_langEt);
        break;
    }
    default:
        return false;
    }
    g_lastRenderedSlot = slot;
    snprintf(g_lastRenderedKey, sizeof(g_lastRenderedKey), "%s", key);
    bmw::Image img(g_pngBuf, pngLen);
    g_app->updateModel(210u, img);
    return true;
}

static double g_extraFuelTempC = 0.0, g_extraInjQtyMg = 0.0, g_extraOilPressBar = 0.0;
static unsigned g_extraMask = 0u;

static ds_service::Snapshot g_svcSnap;
static bool g_svcSnapLoaded = false;
static int g_svcArmRow = -1;
static long long g_svcArmAt = 0;
static long long g_svcPendingId = 0;
static char g_svcNotice[160] = "";
static char g_svcShownHdr[160] = "";
static unsigned g_svcShownHash = 0;

static int fsPageToSlot(int fsPage) {
    /* 0=X-Ray, 1=Turbo3D, 2=Fuel, 3=Engine3D, 4=Dpf3D, 5=Inj3D, 6=Batt3D, 7=ZF8HP3D, 8=0-100, 9=M-Grid, 10=Trace */
    static const int kMap[11] = {7, 3, 0, 1, 1, 4, 5, 7, 2, 8, 9};
    if (fsPage < 0 || fsPage >= 11) return 7;
    return kMap[fsPage];
}

static bool sendFullscreenImage(bool force) {
    if (!g_app) return false;
    if (g_fsPage == 7) {
        if (ds_service::readSnapshot(g_svcSnap)) g_svcSnapLoaded = true;
        if ((!g_svcSnapLoaded || !g_svcSnap.hasEgs) && !g_svcPendingId) {
            const long long id = nowMs();
            if (ds_service::publishReq(id, "refresh")) g_svcPendingId = id;
        }
    }
    int innerSlot = fsPageToSlot(g_fsPage);
    char key[256];
    unsigned hash = 2166136261u;
    const char* parts[]={g_rawEng,g_rawBars,g_rawPerf,g_rawBatt,g_rawInj,g_rawSport,
                        g_rawProfile,g_rawEgs};
    for (unsigned i=0;i<sizeof(parts)/sizeof(parts[0]);++i) hash=fnvStr(fnvStr(hash,parts[i]),"|");
    snprintf(key, sizeof(key), "FS:%d:%d:%d:%.0f:%.0f:%u:%d:%d:%d,%d,%d:%d:%lld",
             g_fsPage, g_langEt ? 1 : 0, g_pollMs, g_cds.speed, g_cds.range, hash, (int)g_interval10,
             innerSlot == 9 ? g_traceTick : innerSlot == 1 ? g_curEd.regenNotice*10 + g_curEd.regenState : 0,
             g_xdrive.supported,g_xdrive.nm,g_xdrive.pct,
             g_svcSnapLoaded && g_svcSnap.hasEgs ? 1 : 0, g_svcSnap.lastId);
    if (!force && g_lastRenderedSlot == 95 && strcmp(key, g_lastRenderedKey) == 0) return false;

    /* Cache just the RGB card. Encode only the final fullscreen image. */
    switch (innerSlot) {
    case 0: ds_chart::renderFuelChartPng(g_curBars, g_interval10, NULL); break;
    case 1: ds_chart::renderEngineDpfPng(g_curEd, NULL, g_langEt); break;
    case 2: ds_chart::renderPerfTimerPng(g_curPd, NULL, g_langEt); break;
    case 3: ds_chart::renderSportTurboPng(g_curSd, NULL, g_langEt); break;
    case 4: ds_chart::renderInjectorsPng(g_curId, NULL, g_langEt); break;
    case 5: ds_chart::renderBatteryIbsPng(g_curBd, NULL, g_langEt); break;
    case 8: {
        ds_chart::MGridData mg;
        memset(&mg, 0, sizeof(mg));
        mg.valid = g_curEd.valid | g_curBd.valid;
        mg.family = g_curEd.family; mg.box = g_curEd.box;
        mg.rpm = g_curEd.rpm; mg.iatC = g_curEd.iatC;
        mg.oilC = g_curEd.oilC; mg.boostBar = g_curEd.boostBar;
        mg.coolantC = g_curEd.coolantC; mg.egsOilC = g_curEd.egsOilC; mg.railBar = g_curEd.railBar;
        mg.liveL100 = g_curSd.liveL100; mg.sootG = g_curEd.sootG; mg.dpfTempC = g_curEd.dpfTempC;
        mg.battSocPct = g_curBd.socPct;
        mg.battV = g_curBd.voltageV;
        mg.regenActive = g_curEd.regenActive; mg.udsOk = g_curEd.udsOk; mg.battOk = g_curBd.udsOk;
        snprintf(mg.egsGear, sizeof(mg.egsGear), "%s", g_curEd.egsGear);
        ds_chart::renderMGridPng(mg, NULL, g_langEt);
        break;
    }
    case 9: ds_chart::renderWarmupTracePng(g_wt, NULL, g_langEt); break;
    default: {
        ds_chart::CarXrayData xd;
        fillXray(xd);
        ds_chart::renderCarXrayPng(xd, NULL, g_langEt);
        break;
    }
    }

    ds_chart::FullscreenMeta fm;
    memset(&fm, 0, sizeof(fm));
    fm.fsPage = g_fsPage;
    fm.family = g_curEd.family;
    fm.pollMs = g_pollMs;
    fm.speedKmh = g_cds.speed > 0.1 ? g_cds.speed : g_curSd.speedKmh;
    fm.boostBar = g_curEd.boostBar;
    fm.railBar = g_curEd.railBar;
    fm.oilC = g_curEd.oilC;
    fm.coolantC = g_curEd.coolantC;
    fm.egsOilC = g_curEd.egsOilC;
    fm.sootG = g_curEd.sootG;
    fm.ashG = g_curEd.ashG;
    fm.dpfTempC = g_curEd.dpfTempC;
    fm.dpfDiffHpa = g_curEd.diffHpa;
    fm.lastRegenKm = g_curEd.lastRegenKm;
    fm.peakBoostBar = g_wt.peakBoostBar > g_curEd.boostBar ? g_wt.peakBoostBar : g_curEd.boostBar;
    fm.fuelTempC = g_extraFuelTempC;
    fm.injQtyMg = g_extraInjQtyMg;
    fm.oilPressBar = g_extraOilPressBar;
    fm.extraMask = g_extraMask;
    fm.regenActive = g_curEd.regenActive;
    fm.socPct = g_curBd.socPct;
    fm.battV = g_curBd.voltageV;
    fm.battCurrentA = g_curBd.currentA;
    fm.battTempC = g_curBd.tempC;
    fm.liveL100 = g_curSd.liveL100;
    fm.avgL100 = g_cds.avg1;
    fm.rangeKm = g_cds.range;
    fm.maxG = g_curSd.maxG;
    fm.rpm = g_curEd.rpm;
    fm.iatC = g_curEd.iatC;
    fm.extC = g_cds.ext;
    fm.cylCount = g_curId.cylCount;
    for (int i = 0; i < 8; ++i) fm.inj[i] = g_curId.corr[i];
    for (int i = 0; i < 15; ++i) fm.fuelBars[i] = g_curBars[i];
    fm.interval10 = g_interval10 ? 1 : 0;
    fm.hasEgs = (g_svcSnapLoaded && g_svcSnap.hasEgs) ? 1 : 0;
    for (int i = 0; i < 5; ++i) { fm.mbar[i] = g_svcSnap.mbar[i]; fm.ms[i] = g_svcSnap.ms[i]; }
    fm.valid = g_curEd.valid | g_curBd.valid;
    fm.udsOk = g_curEd.udsOk;
    fm.battOk = g_curBd.udsOk;
    snprintf(fm.egsGear, sizeof(fm.egsGear), "%s", g_curEd.egsGear);

    unsigned pngLen = ds_chart::renderFullscreenCockpitPng(fm, g_pngBuf, g_langEt);
    g_lastRenderedSlot = 95;
    snprintf(g_lastRenderedKey, sizeof(g_lastRenderedKey), "%s", key);
    bmw::Image img(g_pngBuf, pngLen);
    g_app->updateModel(210u, img);
    return true;
}

static int pageToSlot(unsigned page) {
    if (page == 80u || page == 85u || page == 88u) return -1; /* native scrollable lists, not PNG */
    if (page >= 20u && page <= 90u && (page % 10u) == 0u) return (int)(page / 10u) - 2;
    return -1;
}

static long long g_armedAt=0, g_clearId=0;
static unsigned g_armedScan=0;
static char g_clearNotice[128]="";
static unsigned g_clearLabel=0;

static void refreshClear(char* hdr,size_t cap,bool force) {
    const long long now=nowMs();
    if (g_armedAt && (now-g_armedAt>8000 || g_faultScan.state!=1 ||
                      !g_cds.haveSpeed || !(g_cds.speed>=0 && g_cds.speed<=0.5))) g_armedAt=0;
    if (g_clearId) {
        bool done=false;
        if (ds_clear::result(g_clearId,g_clearNotice,sizeof(g_clearNotice),done) && done) g_clearId=0;
        else if (now-g_clearId>180000) {
            snprintf(g_clearNotice,sizeof(g_clearNotice),"No final result - scan again");
            g_clearId=0;
        }
    }
    const unsigned label=(g_langEt?1000u:0u)+(g_clearId?806u:g_armedAt?805u:804u);
    if (label!=g_clearLabel || force) {
        bmw::TextID t(label);
        g_app->updateModel(804u,t);
        g_clearLabel=label;
    }
    if (g_armedAt)
        snprintf(hdr,cap,g_langEt?"Kustutan %d mooduli vead? Park, mootor valjas":"Clear %d ECUs? Park, engine off. Confirm within 8s",g_faultScan.faulty);
    else if (g_clearNotice[0] && g_faultScan.state!=2)
        snprintf(hdr,cap,"%s",g_clearNotice);
}

static void refreshFaultLists(bool force) {
    if (!g_app) return;
    loadFaultScan();
    if (g_activePage == 80u) {
        char hdr[128];
        if (g_faultScan.state == 2) {
            snprintf(hdr, sizeof(hdr), g_langEt ? "Skannin mooduleid: %d / %d (%d leitud)..."
                                                : "Scanning modules: %d / %d (%d found)...",
                     g_faultScan.done, g_faultScan.total, g_faultScan.found);
        } else if (g_faultScan.state == 1) {
            snprintf(hdr, sizeof(hdr), g_langEt ? "Leitud %d moodulit | %d veaga (%d koodi kokku)"
                                                : "Found %d ECUs | %d with faults (%d total)",
                     g_faultScan.found, g_faultScan.faulty, g_faultScan.totalDtcs);
        } else {
            snprintf(hdr, sizeof(hdr), "%s", g_langEt ? "Vajuta 'Skanni koik moodulid' (57 ECU-d)"
                                                      : "Press 'Scan All Modules' (57 BMW ECUs)");
        }
        refreshClear(hdr,sizeof(hdr),force);
        if (force || strcmp(hdr, g_shownEcuHdr) != 0) {
            g_app->updateModel(802u, hdr);
            snprintf(g_shownEcuHdr, sizeof(g_shownEcuHdr), "%s", hdr);
        }
        char rows[66][96];
        int nRows = 0;
        if (g_faultScan.ecuCount == 0) {
            snprintf(rows[0], sizeof(rows[0]), "%s",
                     g_faultScan.state == 2
                         ? (g_langEt ? "Skannimine kaib..." : "Scanning in progress...")
                         : (g_langEt ? "Tulemusi pole veel - vajuta Skanni" : "No results yet - press Scan above"));
            nRows = 1;
        } else {
            for (int i = 0; i < g_faultScan.ecuCount && nRows < 65; ++i) {
                const UiEcuFaults& e = g_faultScan.ecus[i];
                if (e.count > 0) {
                    snprintf(rows[nRows++], sizeof(rows[0]),
                             g_langEt ? "[!] %s (%02X) %s - %d"
                                      : "[!] %s (%02X) %s - %d",
                             e.tag, e.addr, e.name, e.count);
                } else {
                    snprintf(rows[nRows++], sizeof(rows[0]), "[OK] %s (%02X) %s",
                             e.tag, e.addr, e.name);
                }
            }
        }
        unsigned h = 2166136261u ^ (g_langEt ? 1u : 0u);
        for (int i = 0; i < nRows; ++i) h = fnvStr(h, rows[i]);
        if (force || h != g_shownEcuListHash) {
            bmw::Map<unsigned, bmw::Variant>* m = new bmw::Map<unsigned, bmw::Variant>[1];
            for (unsigned r = 0; r < (unsigned)nRows; ++r) m[0][r].obj = new TextCell(rows[r]);
            bmw::DataTableBase t(m, 1u);
            g_app->updateModel(803u, t);
            g_shownEcuListHash = h;
        }
    } else if (g_activePage == 85u) {
        char hdr[128];
        g_faultText.reset();
        char (*rows)[64] = g_faultText.row;
        int nRows = 0;
        if (g_selectedEcu >= 0 && g_selectedEcu < g_faultScan.ecuCount) {
            const UiEcuFaults& e = g_faultScan.ecus[g_selectedEcu];
            snprintf(hdr, sizeof(hdr), g_langEt ? "%s (%02X) %s - %d veakoodi"
                                                : "%s (%02X) %s - %d fault%s",
                     e.tag, e.addr, e.name, e.count, e.count == 1 ? "" : "s");
            if (e.count == 0) {
                snprintf(rows[0], sizeof(rows[0]), "%s",
                         g_langEt ? "[OK] Veakoode ei leitud" : "[OK] No fault codes stored");
                nRows = 1;
            } else {
                if (!g_dbTried) {
                    g_dbTried=true;
                    g_dtcDb.mapFile("/fs/ram3/nbt-ds-slot/bmw-dtc.bin");
                }
                g_faultText.render(g_dtcDb,e.addr,e.sgbd,e.codes,e.status,e.count,g_faultPage,g_langEt);
                nRows=g_faultText.n;
                g_faultPage=g_faultText.page;
                if (g_faultText.last) {
                    const size_t hlen=strlen(hdr);
                    snprintf(hdr+hlen,sizeof(hdr)-hlen,"  %d/%d",g_faultPage+1,g_faultText.last+1);
                }
            }
        } else {
            snprintf(hdr, sizeof(hdr), "%s", g_langEt ? "Moodulit pole valitud" : "No module selected");
            snprintf(rows[0], sizeof(rows[0]), "%s", g_langEt ? "Mine tagasi ja skanni" : "Go back and scan");
            nRows = 1;
        }
        if (force || strcmp(hdr, g_shownFaultHdr) != 0) {
            g_app->updateModel(852u, hdr);
            snprintf(g_shownFaultHdr, sizeof(g_shownFaultHdr), "%s", hdr);
        }
        unsigned h = 2166136261u ^ (g_langEt ? 1u : 0u) ^ ((unsigned)g_selectedEcu << 8);
        for (int i = 0; i < nRows; ++i) h = fnvStr(h, rows[i]);
        if (force || h != g_shownFaultListHash) {
            bmw::Map<unsigned, bmw::Variant>* m = new bmw::Map<unsigned, bmw::Variant>[1];
            for (unsigned r = 0; r < (unsigned)nRows; ++r) m[0][r].obj = new TextCell(rows[r]);
            bmw::DataTableBase t(m, 1u);
            g_app->updateModel(854u, t);
            g_shownFaultListHash = h;
        }
    }
}

static const char* svcRowAction(int row) {
    switch (row) {
    case 0:  return "refresh";
    case 6:  return "emf_on";
    case 7:  return "emf_off";
    case 8:  return "batt_reg";
    case 9:  return "cbs_oil";
    case 10: return "cbs_fbrake";
    case 11: return "cbs_rbrake";
    case 12: return "cbs_fluid";
    case 13: return "cbs_check";
    case 14: return "frm_tms_l";
    case 15: return "frm_tms_r";
    case 16: return "frm_tms_reset";
    case 17: return "win_init_all";
    case 18: return "win_init_front";
    case 19: return "win_init_rear";
    case 20: return "fuel_bleed_on";
    case 21: return "fuel_bleed_off";
    case 22: return "ehc_lowtol_on";
    case 23: return "ehc_lowtol_off";
    case 24: return "shd_init";
    case 25: return "ihka_flaps";
    case 26: return "lws_cal";
    default: return NULL;
    }
}

static void refreshServicePage(bool force) {
    if (!g_app || g_activePage != 88u) return;
    const long long now = nowMs();
    if (g_svcArmRow >= 0 && (now - g_svcArmAt > 8000 ||
                             !g_cds.haveSpeed || !(g_cds.speed >= 0 && g_cds.speed <= 0.5))) {
        g_svcArmRow = -1;
        g_svcArmAt = 0;
    }
    if (ds_service::readSnapshot(g_svcSnap)) {
        g_svcSnapLoaded = true;
        if (g_svcPendingId && g_svcSnap.lastId >= g_svcPendingId) {
            g_svcPendingId = 0;
            g_svcNotice[0] = '\0';
        }
    }
    if (g_svcPendingId && now - g_svcPendingId > 25000) {
        g_svcPendingId = 0;
        snprintf(g_svcNotice, sizeof(g_svcNotice), "%s",
                 g_langEt ? "Aegus - proovi uuesti (suude sees)" : "Timed out - try again (ignition ON)");
    }

    char hdr[160];
    if (g_svcArmRow >= 6) {
        snprintf(hdr, sizeof(hdr), "%s",
                 g_langEt ? "Kinnita 8s jooksul (Park, mootor valjas) - vajuta uuesti!"
                          : "Confirm within 8s (Park, Engine OFF) - press again!");
    } else if (g_svcPendingId) {
        snprintf(hdr, sizeof(hdr), "%s",
                 g_langEt ? "Kaivitan BMW UDS hoolduskasku..." : "Running BMW UDS service command...");
    } else if (g_svcNotice[0]) {
        snprintf(hdr, sizeof(hdr), "%s", g_svcNotice);
    } else if (g_svcSnapLoaded && g_svcSnap.lastMsg[0]) {
        const char* emfStr = g_svcSnap.emfMode == 1 ? " | EMF: WORKSHOP"
                           : g_svcSnap.emfMode == 0 ? " | EMF: Normal" : "";
        snprintf(hdr, sizeof(hdr), "%s%s", g_svcSnap.lastMsg, emfStr);
    } else {
        snprintf(hdr, sizeof(hdr), "%s",
                 g_langEt ? "ZF 8HP & ISTA Hooldus (Park / 0 km/h)"
                          : "ZF 8HP & ISTA Service (Park / 0 km/h)");
    }
    if (force || strcmp(hdr, g_svcShownHdr) != 0) {
        g_app->updateModel(882u, hdr);
        snprintf(g_svcShownHdr, sizeof(g_svcShownHdr), "%s", hdr);
    }

    char rows[27][96];
    snprintf(rows[0], sizeof(rows[0]), "%s",
             g_langEt ? "[>] Varskenda ZF 8HP & EMF olekut"
                      : "[>] Refresh ZF 8HP & EMF Status");
    static const char kClutchNames[5] = {'A', 'B', 'C', 'D', 'E'};
    for (int i = 0; i < 5; ++i) {
        if (g_svcSnapLoaded && g_svcSnap.hasEgs) {
            snprintf(rows[1 + i], sizeof(rows[0]),
                     g_langEt ? "ZF 8HP Sidur %c: %+d mbar | %+d ms [%s]"
                              : "ZF 8HP Clutch %c: %+d mbar | %+d ms [%s]",
                     kClutchNames[i], g_svcSnap.mbar[i], g_svcSnap.ms[i],
                     ds_service::clutchGrade(g_svcSnap.mbar[i], g_svcSnap.ms[i]));
        } else if (i == 0) {
            snprintf(rows[1], sizeof(rows[0]), "%s",
                     g_langEt ? "ZF 8HP Sidur A..E: vajuta Varskenda"
                              : "ZF 8HP Clutches A..E: press Refresh");
        } else {
            snprintf(rows[1 + i], sizeof(rows[0]),
                     g_langEt ? "ZF 8HP Sidur %c: --" : "ZF 8HP Clutch %c: --",
                     kClutchNames[i]);
        }
    }
    const char* emfTag = (g_svcSnapLoaded && g_svcSnap.emfMode == 1) ? " [ON]" : "";
    snprintf(rows[6], sizeof(rows[0]), "%s%s%s",
             g_svcArmRow == 6 ? "[CONFIRM] " : "[!] ",
             g_langEt ? "EMF Hooldus SISSE (klotsid lahti)" : "EMF Workshop ON (Retract Pads)",
             emfTag);
    snprintf(rows[7], sizeof(rows[0]), "%s%s",
             g_svcArmRow == 7 ? "[CONFIRM] " : "[!] ",
             g_langEt ? "EMF Hooldus VALJA (tavaline)" : "EMF Workshop OFF (Normal)");
    snprintf(rows[8], sizeof(rows[0]), "%s%s",
             g_svcArmRow == 8 ? "[CONFIRM] " : "[!] ",
             g_langEt ? "Registreeri uus aku (DDE/DME)" : "Register New Battery (DDE/DME)");
    snprintf(rows[9], sizeof(rows[0]), "%s%s",
             g_svcArmRow == 9 ? "[CONFIRM] " : "[!] ",
             g_langEt ? "CBS Nullimine: Mootorioli" : "CBS Reset: Engine Oil");
    snprintf(rows[10], sizeof(rows[0]), "%s%s",
             g_svcArmRow == 10 ? "[CONFIRM] " : "[!] ",
             g_langEt ? "CBS Nullimine: Esipidurid" : "CBS Reset: Front Brakes");
    snprintf(rows[11], sizeof(rows[0]), "%s%s",
             g_svcArmRow == 11 ? "[CONFIRM] " : "[!] ",
             g_langEt ? "CBS Nullimine: Tagapidurid" : "CBS Reset: Rear Brakes");
    snprintf(rows[12], sizeof(rows[0]), "%s%s",
             g_svcArmRow == 12 ? "[CONFIRM] " : "[!] ",
             g_langEt ? "CBS Nullimine: Pidurivedelik" : "CBS Reset: Brake Fluid");
    snprintf(rows[13], sizeof(rows[0]), "%s%s",
             g_svcArmRow == 13 ? "[CONFIRM] " : "[!] ",
             g_langEt ? "CBS Nullimine: Soiduki kontroll" : "CBS Reset: Vehicle Check");
    snprintf(rows[14], sizeof(rows[0]), "%s%s",
             g_svcArmRow == 14 ? "[CONFIRM] " : "[!] ",
             g_langEt ? "FRM3 Esitule TMS Inits. (Vasak)" : "FRM3 Headlight TMS Init (Left)");
    snprintf(rows[15], sizeof(rows[0]), "%s%s",
             g_svcArmRow == 15 ? "[CONFIRM] " : "[!] ",
             g_langEt ? "FRM3 Esitule TMS Inits. (Parem)" : "FRM3 Headlight TMS Init (Right)");
    snprintf(rows[16], sizeof(rows[0]), "%s%s",
             g_svcArmRow == 16 ? "[CONFIRM] " : "[!] ",
             g_langEt ? "FRM3 Esitule TMS Reset (V+P)" : "FRM3 Headlight TMS Reset (L+R)");
    snprintf(rows[17], sizeof(rows[0]), "%s%s",
             g_svcArmRow == 17 ? "[CONFIRM] " : "[!] ",
             g_langEt ? "Akende initsialiseerimine (Koik 4)" : "Window Initialization (All 4)");
    snprintf(rows[18], sizeof(rows[0]), "%s%s",
             g_svcArmRow == 18 ? "[CONFIRM] " : "[!] ",
             g_langEt ? "Akende initsialiseerimine (Esi)" : "Window Initialization (Front)");
    snprintf(rows[19], sizeof(rows[0]), "%s%s",
             g_svcArmRow == 19 ? "[CONFIRM] " : "[!] ",
             g_langEt ? "Akende initsialiseerimine (Taga)" : "Window Initialization (Rear)");
    snprintf(rows[20], sizeof(rows[0]), "%s%s",
             g_svcArmRow == 20 ? "[CONFIRM] " : "[!] ",
             g_langEt ? "Kutususepumba (EKP) ohutus SISSE" : "Diesel Fuel Pump Bleed ON (EKP)");
    snprintf(rows[21], sizeof(rows[0]), "%s%s",
             g_svcArmRow == 21 ? "[CONFIRM] " : "[!] ",
             g_langEt ? "Kutususepumba (EKP) ohutus VALJA" : "Diesel Fuel Pump Bleed OFF (EKP)");
    snprintf(rows[22], sizeof(rows[0]), "%s%s",
             g_svcArmRow == 22 ? "[CONFIRM] " : "[!] ",
             g_langEt ? "EHC Ohkvedrustus Low-Tol SISSE" : "EHC Air Suspension Low-Tol ON");
    snprintf(rows[23], sizeof(rows[0]), "%s%s",
             g_svcArmRow == 23 ? "[CONFIRM] " : "[!] ",
             g_langEt ? "EHC Ohkvedrustus Low-Tol VALJA" : "EHC Air Suspension Low-Tol OFF");
    snprintf(rows[24], sizeof(rows[0]), "%s%s",
             g_svcArmRow == 24 ? "[CONFIRM] " : "[!] ",
             g_langEt ? "Katuseluugi initsialiseerimine (FZD)" : "Sunroof / Panorama Init (FZD)");
    snprintf(rows[25], sizeof(rows[0]), "%s%s",
             g_svcArmRow == 25 ? "[CONFIRM] " : "[!] ",
             g_langEt ? "Kliimaklappide adresseerimine (IHKA)" : "Climate Flaps Addressing (IHKA)");
    snprintf(rows[26], sizeof(rows[0]), "%s%s",
             g_svcArmRow == 26 ? "[CONFIRM] " : "[!] ",
             g_langEt ? "Roolinurga anduri kalibr. (ICM 0 deg)" : "Steering Angle Calibration (ICM 0 deg)");

    unsigned h = 2166136261u ^ (g_langEt ? 1u : 0u);
    for (int i = 0; i < 27; ++i) h = fnvStr(h, rows[i]);
    if (force || h != g_svcShownHash) {
        bmw::Map<unsigned, bmw::Variant>* m = new bmw::Map<unsigned, bmw::Variant>[1];
        for (unsigned r = 0; r < 27u; ++r) m[0][r].obj = new TextCell(rows[r]);
        bmw::DataTableBase t(m, 1u);
        g_app->updateModel(884u, t);
        g_svcShownHash = h;
    }
}

static void applyPowertrainTexts(bool force) {
    static int last = -1;
    const unsigned off = g_langEt ? 1000u : 0u;
    const bool diesel = g_curEd.family == 1;
    const unsigned kind = g_curId.kind;
    const int key = (int)off + (diesel ? 10 : 0) + (int)kind;
    if (!g_app || (!force && last == key)) return;
    bmw::TextID engine(off + (diesel ? 301u : 300u));
    bmw::TextID cylinders(off + (!kind ? 600u : (kind == 1 || kind == 4 ? 601u : 602u)));
    g_app->updateModel(102u, engine);
    g_app->updateModel(300u, engine);
    g_app->updateModel(106u, cylinders);
    g_app->updateModel(600u, cylinders);
    last = key;
}

static unsigned regenLocation() {
    if (g_curEd.family!=1 || !ds_dpf::visible(g_activePage,g_fsPage)) return 0;
    return g_activePage==kFsState?980u:317u;
}

static int regenBlock() {
    if (!g_regenProfile) return ds_regen_ui::UNSUPPORTED;
    if (!g_curEd.udsOk || !g_curEd.engineName[0] || !g_cds.haveSpeed || !g_cds.speedStamp)
        return ds_regen_ui::STALE;
    if (g_cds.speed!=0.0) return ds_regen_ui::NOT_PARKED;
    if (g_curEd.regenState==ds_regen_ui::ACTIVE_STATE ||
        ((g_curEd.valid & ds_valid::REGEN) && g_curEd.regenActive))
        return ds_regen_ui::ACTIVE;
    if (g_curEd.regenState==ds_regen_ui::BLOCKED_STATE) return ds_regen_ui::BLOCKED;
    if (g_curEd.regenState==ds_regen_ui::REQUESTED_STATE) return ds_regen_ui::WAITING;
    return 0;
}

static int regenOutcome(int status) {
    switch (status) {
    case ds_regen::NONE: case ds_regen::QUEUED: return 0;
    case ds_regen::ACCEPTED: return ds_regen_ui::ACCEPTED;
    case ds_regen::REJECTED: return ds_regen_ui::REJECTED;
    case ds_regen::BLOCKED: return ds_regen_ui::BLOCKED;
    case ds_regen::ACTIVE: return ds_regen_ui::ACTIVE;
    case ds_regen::UNSUPPORTED: return ds_regen_ui::UNSUPPORTED;
    case ds_regen::NOT_PARKED: return ds_regen_ui::NOT_PARKED;
    case ds_regen::STALE: return ds_regen_ui::STALE;
    case ds_regen::FAULT: return ds_regen_ui::FAULT;
    case ds_regen::UNAVAILABLE: return ds_regen_ui::UNAVAILABLE;
    case ds_regen::LOW_FUEL: return ds_regen_ui::LOW_FUEL;
    case ds_regen::WAITING: return ds_regen_ui::WAITING;
    default: return ds_regen_ui::UNKNOWN;
    }
}

static void refreshRegen(bool force) {
    const unsigned location=regenLocation();
    const long long now=nowMs();
    if (g_regen.sentAt) {
        int done=regenOutcome(ds_regen::readResult(g_regen.sentAt));
        if (done) g_regen.finish(now,done);
    }
    g_regen.tick(now,location!=0,regenBlock());
    g_curEd.regenNotice=location?g_regen.notice():0;
    if (location!=g_regenLocation) {
        // Property 3 is RHMI visibility. Keep five icons in the toolbar.
        // The fuel interval remains accessible through Options on this tab.
        static bmw::Parcel yes(true), no(false);
        if (g_regenLocation) g_app->setProperty(g_regenLocation,3u,no);
        if (location==980u) g_app->setProperty(979u,3u,no);
        if (location) g_app->setProperty(location,3u,yes);
        if (g_regenLocation==980u) g_app->setProperty(979u,3u,yes);
        g_regenLocation=location;
    }
    if (!location) return;
    unsigned text=(g_langEt?1000u:0u)+(g_regen.sentAt?ds_regen_ui::PENDING:
                  g_regen.armedAt?ds_regen_ui::CONFIRM:
                  g_regenProfile?ds_regen_ui::REQUEST:ds_regen_ui::UNSUPPORTED);
    if (force || text!=g_regenText) {
        bmw::TextID t(text);
        g_app->updateModel(330u,t);
        g_regenText=text;
    }
}

static void refreshModels(bool forceChart = false) {
    if (!g_app) return;
    g_app->updateModel(109u, g_langEt);
    g_app->updateModel(201u, g_interval10);

    g_rawEng[0] = g_rawEgs[0] = g_rawProfile[0] = '\0';
    g_rawInj[0] = g_rawSport[0] = g_rawBatt[0] = '\0';
    g_xdrive.reset();
    const bool xray=ds_dpf::focus(g_activePage,g_fsPage)==ds_dpf::XRAY;
    long long xdriveStamp=0;
    unsigned xdriveValues=0, xdriveStamps=0;
    g_boostStamp=0;
    g_regenProfile=false;
    g_regenState=ds_regen_ui::UNKNOWN_STATE;
    FILE* f = fopen(kStateFile, "r");
    if (!f) {
        g_app->updateModel(103, "Drive Stats service starting...");
        if (++g_bootRetries == 4 || g_bootRetries == 12) launchBootScript();
    } else {
        char line[512];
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
            }
            else if (strncmp(line, "eng_extra=", 10) == 0) {
                double ft = 0, iq = 0, op = 0; unsigned em = 0;
                if (sscanf(line + 10, "%lf,%lf,%lf,%u", &ft, &iq, &op, &em) == 4) {
                    g_extraFuelTempC = ft; g_extraInjQtyMg = iq; g_extraOilPressBar = op; g_extraMask = em;
                }
            }
            else if (strncmp(line, "egs_raw=", 8) == 0) {
                snprintf(g_rawEgs, sizeof(g_rawEgs), "%s", line + 8);
            }
            else if (strncmp(line, "profile_raw=", 12) == 0) {
                snprintf(g_rawProfile, sizeof(g_rawProfile), "%s", line + 12);
            }
            else if (xray && strncmp(line, "xdrive=", 7)==0) {
                ++xdriveValues;
                g_xdrive.parse(line+7,false);
            }
            else if (xray && strncmp(line, "xdrive_req=", 11)==0) {
                ++xdriveValues;
                g_xdrive.parse(line+11,true);
            }
            else if (xray && strncmp(line, "xdrive_sample_ms=", 17)==0) {
                ++xdriveStamps;
                xdriveStamp=XDriveReading::timestamp(line+17);
            }
            else if (strncmp(line, "perf_raw=", 9) == 0) {
                snprintf(g_rawPerf, sizeof(g_rawPerf), "%s", line + 9);
                parsePerfRaw(g_rawPerf, g_curPd);
            }
            else if (strncmp(line, "sport_raw=", 10) == 0) {
                snprintf(g_rawSport, sizeof(g_rawSport), "%s", line + 10);
            }
            else if (strncmp(line, "inj_raw=", 8) == 0) {
                snprintf(g_rawInj, sizeof(g_rawInj), "%s", line + 8);
            }
            else if (strncmp(line, "batt_raw=", 9) == 0) {
                snprintf(g_rawBatt, sizeof(g_rawBatt), "%s", line + 9);
            }
            else if (strncmp(line, "dtc_raw=", 8) == 0) {
                snprintf(g_rawDtc, sizeof(g_rawDtc), "%s", line + 8);
                parseDtcRaw(g_rawDtc, g_curDd);
            }
            else if (strcmp(line, "regen_profile=1")==0) g_regenProfile=true;
            else if (strncmp(line, "regen_state=", 12)==0 && line[12]>='0' && line[12]<='5' && !line[13])
                g_regenState=line[12]-'0';
            else if (strncmp(line, "boost_sample_ms=", 16) == 0) {
                sscanf(line+16,"%lld",&g_boostStamp);
            }
            else if (strncmp(line, "poll_ms=", 8) == 0) {
                int pm = atoi(line + 8);
                if (pm >= ds_dpf::BOOST_MS && pm <= 2000) g_pollMs = pm;
            }
        }
        fclose(f);
    }

    if (xdriveValues!=1) g_xdrive.reset();
    else if (g_xdrive.supported) {
        const long long now=nowMs();
        if (xdriveStamps!=1 || !g_xrayEntered || xdriveStamp<g_xrayEntered ||
            xdriveStamp>now || now-xdriveStamp>2000)
            g_xdrive.invalidate();
    }
    parseTelemetrySnapshot();
    applyPowertrainTexts(false);
    refreshRegen(forceChart);
    recordLiveTraces();

    /* Render ONLY the currently active page into the single shared raImageModel (210). */
    if (g_activePage == kFsState) {
        sendFullscreenImage(forceChart);
    } else {
        int activeSlot = pageToSlot(g_activePage);
        if (activeSlot >= 0) {
            sendPageImage(activeSlot, forceChart);
        }
    }
    if (g_activePage == 80u || g_activePage == 85u) {
        refreshFaultLists(forceChart);
    } else if (g_activePage == 88u) {
        refreshServicePage(forceChart);
    }
}

template<unsigned PAGE>
static bool onPageFocus(void*, const bmw::Parcel& p) {
    bool focused = false;
    p.readBool(focused);
    if ((focused && g_activePage!=PAGE) || (!focused && g_activePage==PAGE)) g_regen.cancel();
    if ((PAGE==80u && !focused) || (PAGE!=80u && focused)) g_armedAt=0;
    if ((PAGE==88u && !focused) || (PAGE!=88u && focused)) { g_svcArmRow = -1; g_svcArmAt = 0; }
    if (focused) {
        g_activePage = PAGE;
        updateDpfFocus(nowMs());
        sendActiveRate(true);
        if (PAGE == 88u && !g_svcPendingId) {
            const long long id = nowMs();
            if (ds_service::publishReq(id, "refresh")) g_svcPendingId = id;
        }
        refreshModels(true);
    } else if (g_activePage == PAGE) {
        g_activePage = 0;
        updateDpfFocus(nowMs());
        sendActiveRate(false);
    }
    return true;
}

template<int FSPAGE>
static bool onOpenFsTab(void*, const bmw::Parcel&) {
    g_regen.cancel();
    g_fsPage = FSPAGE;
    updateDpfFocus(nowMs());
    g_lastRenderedSlot = -1;
    g_lastRenderedKey[0] = '\0';
    return true;
}

static bool onFsNext(void*, const bmw::Parcel&) {
    g_regen.cancel();
    g_fsPage = (g_fsPage + 1) % 11;
    updateDpfFocus(nowMs());
    refreshRegen(false);
    sendFullscreenImage(true);
    return true;
}

static bool onFsPrev(void*, const bmw::Parcel&) {
    g_regen.cancel();
    g_fsPage = (g_fsPage + 10) % 11;
    updateDpfFocus(nowMs());
    refreshRegen(false);
    sendFullscreenImage(true);
    return true;
}

static bool onToggleTurbo(void*, const bmw::Parcel&) {
    g_regen.cancel();
    g_rateIdx = (g_rateIdx + 1) % 4;
    saveRate();
    applyRateText();
    sendActiveRate(g_activePage != 0u);
    refreshModels(true);
    return true;
}

static void applyLanguageTexts() {
    if (!g_app) return;
    unsigned off = g_langEt ? 1000u : 0u;
    static const unsigned kTextModels[] = {
        100u, 101u, 104u, 105u, 107u, 108u, 1090u, 1095u,
        200u, 203u, 204u, 307u, 400u, 401u, 500u, 700u, 800u, 801u, 804u, 850u, 880u, 900u,
        950u, 963u, 966u
    };
    for (size_t i = 0; i < sizeof(kTextModels) / sizeof(kTextModels[0]); ++i) {
        unsigned id = kTextModels[i];
        bmw::TextID tid(id + off);
        g_app->updateModel(id, tid);
    }
    applyPowertrainTexts(true);
    applyRateText();
}

static bool onToggleLang(void*, const bmw::Parcel&) {
    g_langEt = !g_langEt;
    saveLang();
    applyLanguageTexts();
    g_lastRenderedSlot = -1;
    g_lastRenderedKey[0] = '\0';
    refreshModels(true);
    return true;
}

static bool onToggleInterval(void*, const bmw::Parcel&) {
    g_regen.cancel();
    g_interval10 = !g_interval10;
    refreshModels(true);
    return true;
}

static bool onResetHistory(void*, const bmw::Parcel&) {
    g_regen.cancel();
    sendCmd(g_interval10 ? "reset10" : "reset1");
    return true;
}

static bool onRefreshUds(void*, const bmw::Parcel&) {
    g_regen.cancel();
    sendCmd("poll");
    return true;
}

static bool onRegen(void*, const bmw::Parcel&) {
    if (!g_app || !regenLocation() || regenLocation()!=g_regenLocation) return true;
    const long long now=nowMs();
    if (g_regen.press(now,true,regenBlock()) && !ds_regen::publish(now))
        g_regen.finish(now,ds_regen_ui::UNAVAILABLE);
    refreshModels(true);
    return true;
}

static bool onResetPerf(void*, const bmw::Parcel&) {
    g_regen.cancel();
    sendCmd("reset_perf");
    return true;
}

static bool onScanDtc(void*, const bmw::Parcel&) {
    if (g_clearId) return true;
    g_armedAt=0;
    g_clearNotice[0]=0;
    sendCmd("scan_dtc");
    refreshFaultLists(true);
    return true;
}

static bool onClearDtc(void*,const bmw::Parcel&) {
    if (g_activePage!=80u || g_clearId) return true;
    long long now=nowMs();
    unsigned h=ds_clear::snapshot();
    g_clearNotice[0]=0;
    if (!h || !loadFaultScan() || g_faultScan.state!=1 || !g_faultScan.faulty) {
        g_armedAt=0;
        snprintf(g_clearNotice,sizeof(g_clearNotice),"%s",g_langEt?"Skanni uuesti - vigu pole":"Complete a scan with faults first");
    } else if (!g_cds.haveSpeed || !(g_cds.speed>=0 && g_cds.speed<=0.5)) {
        g_armedAt=0;
        snprintf(g_clearNotice,sizeof(g_clearNotice),"%s",g_langEt?"Auto peab seisma":"Vehicle must be stopped with speed available");
    } else if (!g_armedAt || now-g_armedAt>8000 || g_armedScan!=h) {
        g_armedAt=now; g_armedScan=h;
    } else if (now-g_armedAt>=500) {
        g_armedAt=0;
        if (ds_clear::send(now,h)) {
            g_clearId=now;
            snprintf(g_clearNotice,sizeof(g_clearNotice),"Waiting for DriveStats...");
        } else snprintf(g_clearNotice,sizeof(g_clearNotice),"Could not queue request");
    }
    refreshFaultLists(false);
    return true;
}

static bool onSelectEcu(void*, const bmw::Parcel& p) {
    g_armedAt=0;
    g_faultPage=0;
    const unsigned n = p.size();
    const unsigned char* d = p.getRawData();
    if (d && n >= 4) {
        const unsigned char* v = d + n - 4;
        int row = (int)((unsigned)v[0] << 24 | (unsigned)v[1] << 16 | (unsigned)v[2] << 8 | (unsigned)v[3]);
        if (row >= 0 && row < g_faultScan.ecuCount) g_selectedEcu = row;
    }
    g_shownFaultListHash = 0;
    g_shownFaultHdr[0] = '\0';
    return true;
}

static bool onFaultRowClick(void*, const bmw::Parcel& p) {
    const unsigned n=p.size();
    const unsigned char* raw=p.getRawData();
    if (g_activePage!=85u || !raw || n<4 || !g_faultText.last) return true;
    const unsigned char* v=raw+n-4;
    if (v[0] || v[1] || v[2] || v[3]>=g_faultText.n) return true;
    if (v[3]==g_faultText.prevRow) --g_faultPage;
    else if (v[3]==g_faultText.nextRow) ++g_faultPage;
    else return true;
    refreshFaultLists(true);
    return true;
}

static bool onServiceRowClick(void*, const bmw::Parcel& p) {
    if (g_activePage != 88u || g_svcPendingId) return true;
    const unsigned n = p.size();
    const unsigned char* raw = p.getRawData();
    if (!raw || n < 4) return true;
    const unsigned char* v = raw + n - 4;
    const int row = (int)((unsigned)v[0] << 24 | (unsigned)v[1] << 16 | (unsigned)v[2] << 8 | (unsigned)v[3]);
    const char* act = svcRowAction(row);
    if (!act) return true;
    const long long now = nowMs();
    g_svcNotice[0] = '\0';
    if (row == 0) {
        g_svcArmRow = -1;
        g_svcArmAt = 0;
        if (ds_service::publishReq(now, act)) g_svcPendingId = now;
        else snprintf(g_svcNotice, sizeof(g_svcNotice), "Could not queue request");
        refreshServicePage(true);
        return true;
    }
    if (!g_cds.haveSpeed || !(g_cds.speed >= 0 && g_cds.speed <= 0.5)) {
        g_svcArmRow = -1;
        g_svcArmAt = 0;
        snprintf(g_svcNotice, sizeof(g_svcNotice), "%s",
                 g_langEt ? "Auto peab seisma (0 km/h)!" : "Vehicle must be stopped (0 km/h)!");
        refreshServicePage(true);
        return true;
    }
    if (g_svcArmRow != row || now - g_svcArmAt > 8000) {
        g_svcArmRow = row;
        g_svcArmAt = now;
        refreshServicePage(true);
        return true;
    }
    if (now - g_svcArmAt < 500) return true;
    g_svcArmRow = -1;
    g_svcArmAt = 0;
    if (ds_service::publishReq(now, act)) g_svcPendingId = now;
    else snprintf(g_svcNotice, sizeof(g_svcNotice), "Could not queue request");
    refreshServicePage(true);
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
        const long long before=nowMs();
        const ds_dpf::View view=updateDpfFocus(before);
        refreshModels();
        unsigned nextMs = (g_activePage != 0u) ? (unsigned)kRateMs[g_rateIdx] : 1000u;
        if (view!=ds_dpf::NORMAL) {
            // X-Ray uses the same 250 ms redraw cadence as the DPF view.
            const bool boost=view!=ds_dpf::XRAY && ds_dpf::fast(view);
            const int period=boost?ds_dpf::BOOST_MS:ds_dpf::STEP_MS;
            long long remaining=period-(nowMs()-before);
            if (boost && g_waitForSample && before-g_boostStamp<500) remaining=40;
            nextMs=remaining>30 ? (unsigned)remaining : 30u;
        }
        g_app->post(this, nextMs);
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
    memset(&g_regen,0,sizeof(g_regen));
    g_regenProfile=false;
    g_regenLocation=g_regenText=0;
    g_startMs = nowMs();
    g_cdsSubscribed = false;
    g_provenMarked = false;

    ds_speedlock::install();
    bmw::BasicString<char> appName(name ? name : "NbtDriveStats");
    g_app = new (std::nothrow) bmw::PluginApp(
        *reinterpret_cast<bmw::IDispatcher*>(disp),
        appName,
        *reinterpret_cast<const bmw::Bundle*>(b1),
        *reinterpret_cast<const bmw::Bundle*>(b2));
    if (!g_app) return NULL;

    /* BMW Delegate checks object != NULL before invoking stub! */
    loadLang();
    loadRate();
    bmw::ActionDelegate dLang   = {&g_cds, onToggleLang};
    bmw::ActionDelegate dToggle = {&g_cds, onToggleInterval};
    bmw::ActionDelegate dReset  = {&g_cds, onResetHistory};
    bmw::ActionDelegate dUds    = {&g_cds, onRefreshUds};
    bmw::ActionDelegate dRegen  = {&g_cds, onRegen};
    bmw::ActionDelegate dPerf   = {&g_cds, onResetPerf};
    bmw::ActionDelegate dDtc    = {&g_cds, onScanDtc};
    bmw::ActionDelegate dClear  = {&g_cds, onClearDtc};
    bmw::ActionDelegate dSelEcu = {&g_cds, onSelectEcu};
    bmw::ActionDelegate dFltRow = {&g_cds, onFaultRowClick};
    bmw::ActionDelegate dSvcRow = {&g_cds, onServiceRowClick};
    bmw::ActionDelegate dFsNext = {&g_cds, onFsNext};
    bmw::ActionDelegate dFsPrev = {&g_cds, onFsPrev};
    bmw::ActionDelegate dTurbo  = {&g_cds, onToggleTurbo};
    bmw::ActionDelegate dOpenXray = {&g_cds, onOpenFsTab<0>};
    bmw::ActionDelegate dOpenFuel = {&g_cds, onOpenFsTab<2>};
    bmw::ActionDelegate dOpenEng  = {&g_cds, onOpenFsTab<3>};
    bmw::ActionDelegate dOpenPerf = {&g_cds, onOpenFsTab<4>};
    bmw::ActionDelegate dOpenSprt = {&g_cds, onOpenFsTab<1>};
    bmw::ActionDelegate dOpenInj  = {&g_cds, onOpenFsTab<5>};
    bmw::ActionDelegate dOpenBatt = {&g_cds, onOpenFsTab<6>};
    g_app->addHandler(19u, dLang);
    g_app->addHandler(21u, dToggle);
    g_app->addHandler(22u, dReset);
    g_app->addHandler(31u, dUds);
    g_app->addHandler(32u, dRegen);
    g_app->addHandler(41u, dPerf);
    g_app->addHandler(81u, dDtc);
    g_app->addHandler(87u, dClear);
    g_app->addHandler(83u, dSelEcu);
    g_app->addHandler(86u, dFltRow);
    g_app->addHandler(885u, dSvcRow);
    g_app->addHandler(122u, dTurbo);
    g_app->addHandler(962u, dFsNext);
    g_app->addHandler(965u, dFsPrev);
    g_app->addHandler(1100u, dOpenXray);
    g_app->addHandler(1102u, dOpenFuel);
    g_app->addHandler(1104u, dOpenEng);
    g_app->addHandler(1106u, dOpenPerf);
    g_app->addHandler(1108u, dOpenSprt);
    g_app->addHandler(1110u, dOpenInj);
    g_app->addHandler(1112u, dOpenBatt);
    bmw::ActionDelegate dF20 = {&g_cds, onPageFocus<20u>};
    bmw::ActionDelegate dF30 = {&g_cds, onPageFocus<30u>};
    bmw::ActionDelegate dF40 = {&g_cds, onPageFocus<40u>};
    bmw::ActionDelegate dF50 = {&g_cds, onPageFocus<50u>};
    bmw::ActionDelegate dF60 = {&g_cds, onPageFocus<60u>};
    bmw::ActionDelegate dF70 = {&g_cds, onPageFocus<70u>};
    bmw::ActionDelegate dF80 = {&g_cds, onPageFocus<80u>};
    bmw::ActionDelegate dF85 = {&g_cds, onPageFocus<85u>};
    bmw::ActionDelegate dF88 = {&g_cds, onPageFocus<88u>};
    bmw::ActionDelegate dF90 = {&g_cds, onPageFocus<90u>};
    bmw::ActionDelegate dF95 = {&g_cds, onPageFocus<95u>};
    g_app->addHandler(20u, 1u, dF20);
    g_app->addHandler(30u, 1u, dF30);
    g_app->addHandler(40u, 1u, dF40);
    g_app->addHandler(50u, 1u, dF50);
    g_app->addHandler(60u, 1u, dF60);
    g_app->addHandler(70u, 1u, dF70);
    g_app->addHandler(80u, 1u, dF80);
    g_app->addHandler(85u, 1u, dF85);
    g_app->addHandler(88u, 1u, dF88);
    g_app->addHandler(90u, 1u, dF90);
    g_app->addHandler(95u, 1u, dF95);

    g_app->start();
    if (g_langEt) applyLanguageTexts();
    else { applyRateText(); applyPowertrainTexts(true); }
    launchBootScript();

    g_ticker = new (std::nothrow) Ticker();
    if (g_ticker) g_app->post(g_ticker, 1000u);
    return g_app;
}

static void destroyApp(void* app) {
    g_xdrive.reset();
    g_xrayEntered=0;
    if (g_dpfStamp) { unlink(ds_dpf::kPage); g_dpfStamp=0; }
    ds_speedlock::uninstall();
    if (app && app == g_app) {
        g_app->stop();
        g_dtcDb.release();
        g_dbTried=false;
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

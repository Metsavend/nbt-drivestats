/* SPDX-License-Identifier: GPL-3.0-only
 * ds_plugin.cpp - BMW NBT iDrive RHMI plugin (libNbtDriveStatsMain.so) for NBT-DriveStats.
 *
 * Appears under Vehicle information (Etch ID 219).
 *   - Subscribes to live BMW CDS driving/fuel/engine properties and writes /fs/ram3/nbt-ds-cds.txt
 *   - Displays 15-bar Volvo-style Fuel History (1 km / 10 km switchable)
 *   - Displays live N47 / N57 Engine & DPF + ZF 8HP Gearbox telemetry from nbt_drivestats_svc
 */
#include "nbt_image_abi.hpp"
#include <fcntl.h>
#include <new>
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
static bool g_cdsSubscribed = false;
static bool g_provenMarked = false;
static long long g_startMs = 0;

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

static void refreshModels() {
    if (!g_app) return;
    g_app->updateModel(201, g_interval10 ? "Interval: 10 km (click for 1 km)" : "Interval: 1 km (click for 10 km)");

    FILE* f = fopen(kStateFile, "r");
    if (!f) {
        g_app->updateModel(103, "DriveStats service starting...");
        return;
    }
    char line[256];
    const char* barPrefix = g_interval10 ? "b10_" : "b1_";
    const char* hdrKey = g_interval10 ? "fuel_hdr_10=" : "fuel_hdr_1=";
    size_t hdrLen = strlen(hdrKey);
    size_t bpLen = strlen(barPrefix);

    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        if (strncmp(line, "hub_summary=", 12) == 0) g_app->updateModel(103, line + 12);
        else if (strncmp(line, hdrKey, hdrLen) == 0) g_app->updateModel(202, line + hdrLen);
        else if (strncmp(line, barPrefix, bpLen) == 0 && line[bpLen + 2] == '=') {
            int idx = (line[bpLen] - '0') * 10 + (line[bpLen + 1] - '0');
            if (idx >= 0 && idx < 15) g_app->updateModel(210u + (unsigned)idx, line + bpLen + 3);
        }
        else if (strncmp(line, "eng_temps=", 10) == 0) g_app->updateModel(301, line + 10);
        else if (strncmp(line, "dpf_status=", 11) == 0) g_app->updateModel(302, line + 11);
        else if (strncmp(line, "dpf_mass=", 9) == 0) g_app->updateModel(303, line + 9);
        else if (strncmp(line, "dpf_temp=", 9) == 0) g_app->updateModel(304, line + 9);
        else if (strncmp(line, "eng_press=", 10) == 0) g_app->updateModel(305, line + 10);
        else if (strncmp(line, "egs_oil=", 8) == 0) g_app->updateModel(306, line + 8);
    }
    fclose(f);
}

static bool onToggleInterval(void*, const bmw::Parcel&) {
    g_interval10 = !g_interval10;
    refreshModels();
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

static void launchBootScript() {
    char script[128];
    snprintf(script, sizeof(script), "%s/ds-boot.sh", kSlotLink);
    if (access(script, F_OK) != 0) return;
    char* argv[] = { (char*)"/bin/sh", script, NULL };
    pid_t pid = 0;
    (void)posix_spawn(&pid, "/bin/sh", NULL, NULL, argv, environ);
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
        d.object = NULL;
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

    bmw::ActionDelegate dToggle = {NULL, onToggleInterval};
    bmw::ActionDelegate dReset  = {NULL, onResetHistory};
    bmw::ActionDelegate dUds    = {NULL, onRefreshUds};
    g_app->addHandler(21u, dToggle);
    g_app->addHandler(22u, dReset);
    g_app->addHandler(31u, dUds);

    g_app->start();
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

extern "C" const PluginAppInfo pluginAppInfo = {
    1, 0, "NbtDriveStats", "DriveStats", createApp, destroyApp
};

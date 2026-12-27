/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "../../src/idrive/ds_regen_ui.hpp"
/* test_local_qnx.py injects the production parser and button handlers here.
   The clock, CDS, BMW model and row parcel are the only UI dependencies. */
namespace clear_ui_test {
namespace bmw {
struct Parcel {
    unsigned char data[8];
    unsigned size() const { return sizeof(data); }
    const unsigned char* getRawData() const { return data; }
};
struct TextID {
    unsigned id;
    explicit TextID(unsigned number) : id(number) {}
};
}
struct TestApp {
    unsigned model, label;
    void updateModel(unsigned key, const bmw::TextID& value) {
        model = key;
        label = value.id;
    }
};
static TestApp app, *g_app = &app;
static struct { bool haveSpeed; double speed; } g_cds;
static bool g_langEt = false;
static const char* const kFaultsFile = ds_clear::kScan;
static unsigned g_activePage = 80, g_shownFaultListHash;
static int g_faultPage, g_selectedEcu;
static char g_shownFaultHdr[128], header[128];
static long long clockMs = 12345678900LL;
static long long nowMs() { return clockMs; }
static void refreshFaultLists(bool force);

// CLEAR_UI_PRODUCTION_HANDLERS

static void refreshFaultLists(bool force) {
    loadFaultScan();
    header[0] = 0;
    refreshClear(header, sizeof(header), force);
}
static bool idle() {
    return !g_clearId && access(ds_clear::kReq, F_OK) != 0 && errno == ENOENT;
}
// Exercise the real two-press guard in memory. The UI test never calls
// the mailbox publisher or any vehicle transport.
static bool regenButtons() {
    using namespace ds_regen_ui;
    Button b={};
    const long long t=clockMs;
    if (b.press(t,false,0) || b.notice()) return false;
    if (b.press(t,true,0) || b.notice()!=CONFIRM) return false;
    if (b.press(t+999,true,0) || b.sentAt) return false;
    b.tick(t+1100,false,0);
    if (b.notice() || b.press(t+1200,true,0)) return false;
    if (b.press(t+2200,true,NOT_PARKED) || b.notice()!=NOT_PARKED) return false;
    b.tick(t+13000,true,0);
    if (b.press(t+13000,true,UNSUPPORTED) || b.notice()!=UNSUPPORTED) return false;
    if (b.press(t+24000,true,0) || b.press(t+32001,true,0) || b.notice()!=CANCELLED)
        return false;
    if (b.press(t+43000,true,0) || !b.press(t+44000,true,0) ||
        b.sentAt!=t+44000 || b.notice()!=PENDING) return false;
    if (b.press(t+47000,true,0) || b.press(t+47001,false,0)) return false;
    b.tick(t+74001,true,0);
    if (b.notice()!=UNKNOWN || b.press(t+75000,true,0)) return false;
    b.finish(t+75001,ACCEPTED);
    if (b.notice()!=ACCEPTED || b.press(t+76000,true,0)) return false;
    puts("DS_REGEN_UI_OK");
    return true;
}
static int exercise() {
    const bmw::Parcel row = {{0xff,0xff,0xff,0xff,0,0,0,1}};
#define UI_CHECK(test) do { if (!(test)) { printf("DS_CLEAR_UI_FAIL line=%d %s\n", __LINE__, #test); return 0; } } while (0)
    UI_CHECK(ds_clear::publish(kFaultsFile, clear_test::scan));
    UI_CHECK(onClearDtc(0, row) && idle() && !g_armedAt);
    UI_CHECK(app.model == 804 && app.label == 804 && strstr(header, "speed"));
    g_cds.haveSpeed = true;
    g_cds.speed = 3.0;
    UI_CHECK(onClearDtc(0, row) && idle() && !g_armedAt && strstr(header, "stopped"));
    g_cds.speed = 0;
    UI_CHECK(onClearDtc(0, row) && idle() && g_armedAt == clockMs);
    UI_CHECK(app.label == 805 && strstr(header, "2 ECUs"));
    clockMs += 8001;
    refreshFaultLists(false);
    UI_CHECK(idle() && !g_armedAt && app.label == 804);
    UI_CHECK(onClearDtc(0, row) && idle() && g_armedAt == clockMs);
    clockMs += 8001;  // expired without a timer refresh must also re-arm
    UI_CHECK(onClearDtc(0, row) && idle() && g_armedAt == clockMs);
    g_faultPage = 3;
    UI_CHECK(onSelectEcu(0, row) && idle() && !g_armedAt);
    UI_CHECK(g_selectedEcu == 1 && g_faultPage == 0);
    clockMs += 600;
    UI_CHECK(onClearDtc(0, row) && idle() && g_armedAt == clockMs);
    g_cds.speed = 2.0;
    clockMs += 600;
    UI_CHECK(onClearDtc(0, row) && idle() && !g_armedAt);
    g_cds.speed = 0;
    UI_CHECK(onClearDtc(0, row) && idle() && app.label == 805);
    clockMs += 499;
    UI_CHECK(onClearDtc(0, row) && idle() && g_armedAt);
    ++clockMs;
    UI_CHECK(onClearDtc(0, row) && !g_armedAt && g_clearId == clockMs && app.label == 806);
    ds_clear::Request request;
    UI_CHECK(ds_clear::take(request) && request.id == clockMs && ds_clear::matches(request, clockMs));
    ds_clear::reply(request.id, "BUSY", "Mock in progress");
    refreshFaultLists(false);
    UI_CHECK(g_clearId == request.id && app.label == 806 && !strcmp(header, "Mock in progress"));
    clockMs += 600;
    UI_CHECK(onClearDtc(0, row) && !g_armedAt && !ds_clear::take(request));
    ds_clear::reply(request.id, "OK", "Mock complete");
    refreshFaultLists(false);
    UI_CHECK(idle() && app.label == 804 && !strcmp(header, "Mock complete"));
#undef UI_CHECK
    return 1;
}
static int run() {
    // The smoke harness runs the mailbox cleanup immediately before this test.
    if (!idle() || access(ds_clear::kScan, F_OK) == 0 || access(ds_clear::kReply, F_OK) == 0)
        return 0;
    int ok = exercise() && regenButtons();
    const char* paths[] = {ds_clear::kReq, ds_clear::kScan, ds_clear::kReply};
    for (unsigned i = 0; i < sizeof(paths)/sizeof(paths[0]); ++i)
        if (unlink(paths[i]) && errno != ENOENT) ok = 0;
    if (ok) puts("DS_CLEAR_UI_OK");
    return ok;
}
}

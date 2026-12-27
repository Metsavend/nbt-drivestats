/* SPDX-License-Identifier: GPL-3.0-only
 * Offline snapshot checks. The production plugin supplies the parser,
 * globals and freshness check. Only the monotonic clock is simulated. */
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace xdrive_ui_test {
static const long long clockMs=12345678900LL;
static long long nowMs() { return clockMs; }

// INSERT_XDRIVE_PARSER

static void checkAge(long long xdriveStamp, unsigned xdriveValues=1, unsigned xdriveStamps=1) {
    // INSERT_XDRIVE_FRESHNESS
}
static bool shows(int mode,int nm=-99999,int pct=-1) {
    return g_xdrive.supported==mode && g_xdrive.nm==nm && g_xdrive.pct==pct;
}
// Exercise the exact state-file producer and plugin prefix/length checks.
static bool roundTrip(const xdrive::Monitor& g_drive) {
    const char* path="/fs/ram3/xdrive-test.tmp";
    FILE* f=fopen(path,"w+");
    if (!f) return false;
    // INSERT_XDRIVE_OUTPUT
    rewind(f);
    g_xdrive.reset();
    const bool xray=true;
    unsigned xdriveValues=0, xdriveStamps=0;
    long long xdriveStamp=0;
    char line[128];
    while (fgets(line,sizeof(line),f)) {
        line[strcspn(line,"\r\n")]=0;
        if (!*line) continue;
        // INSERT_XDRIVE_LINES
    }
    fclose(f);
    unlink(path);
    checkAge(xdriveStamp,xdriveValues,xdriveStamps);
    return xdriveStamps==1 && xdriveValues==1;
}

#define XUI_CHECK(x) do { if (!(x)) { printf("DS_XDRIVE_UI_FAIL line=%d %s\n",__LINE__,#x); return false; } } while (0)
static bool run() {
    g_xrayEntered=clockMs-3000;
    xdrive::Monitor input;
    input.family=xdrive::LMV_01;
    input.sample.actual(1280,1600); input.sample.at=clockMs-30;
    XUI_CHECK(roundTrip(input) && shows(1,320,80));
    input.sample.at=clockMs-2300;
    XUI_CHECK(roundTrip(input) && shows(1));
    input.family=xdrive::LMV_U06; input.sample.nm=400; input.sample.at=clockMs-30;
    XUI_CHECK(roundTrip(input) && shows(2,400));
    g_xdrive.parse("320,80",false);
    checkAge(XDriveReading::timestamp("12345676900"));
    XUI_CHECK(shows(1,320,80)); // 64-bit time, exactly two seconds old
    checkAge(clockMs-2001);
    XUI_CHECK(shows(1));
    g_xdrive.parse("0,-1",false);
    XUI_CHECK(shows(1,0)); // zero torque, percentage undefined
    g_xdrive.parse("-120,130",false);
    XUI_CHECK(shows(1,-120,130));
    g_xdrive.parse("-99999,50",false);
    XUI_CHECK(shows(1));
    g_xdrive.parse("240",true);
    checkAge(clockMs);
    XUI_CHECK(shows(2,240)); // requested only, no retained percentage
    checkAge(clockMs+1);
    XUI_CHECK(shows(2));
    g_xrayEntered=clockMs-100;
    g_xdrive.parse("12,10",false);
    checkAge(g_xrayEntered-1);
    XUI_CHECK(shows(1)); // previous visit
    for (unsigned count=0;count<=2;count+=2) {
        g_xdrive.parse("12,10",false);
        checkAge(clockMs,1,count);
        XUI_CHECK(shows(1)); // absent or duplicate timestamps
        g_xdrive.parse("12,10",false);
        checkAge(clockMs,count,1);
        XUI_CHECK(shows(0)); // absent or conflicting value lines
    }
    g_xrayEntered=0;
    g_xdrive.parse("42",true);
    checkAge(clockMs);
    XUI_CHECK(shows(2));
    const char* bad[]={"","1","1,","-1,-2",",1","1,2,3","320,80x"," 4,3",
                       "100000,0","1,10000000","999999999999999999999,100"};
    for (unsigned i=0;i<sizeof(bad)/sizeof(bad[0]);++i) {
        g_xdrive.parse("320,80",false);
        g_xdrive.parse(bad[i],false);
        XUI_CHECK(shows(0));
    }
    g_xdrive.parse("240,10",true);
    XUI_CHECK(shows(0));
    XUI_CHECK(!XDriveReading::timestamp("123x") && !XDriveReading::timestamp("1234567890123456789"));
    puts("DS_XDRIVE_UI_OK");
    return true;
}
#undef XUI_CHECK
}

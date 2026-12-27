/* SPDX-License-Identifier: GPL-3.0-only
 * Exercise the production page scheduler and its actual selection of DDE
 * readings. The test binary uses a virtual clock and no MOST/ENET requests. */
#pragma once
#include "../../src/common/ds_dpf_clock.hpp"
namespace dpf_timing_test {
static long long t, previousPressure, previousTemp;
static int pressure, tempCount, boost, stale, pairs;
static long long nowMs() { return t; }
struct UdsData {
    power::Cache readings;
    unsigned valid;
    double egsOilC;
};
static void readValue(int,UdsData&,unsigned,int) {}
static void readGroup(int,UdsData&,unsigned a,unsigned b) {
    ++pairs;
    if (a==power::DIFF) {
        if (previousPressure && t-previousPressure!=500) ++stale;
        previousPressure=t; ++pressure;
        if (b==power::TEMP) {
            if (previousTemp && t-previousTemp!=2000) ++stale;
            previousTemp=t; ++tempCount;
        }
    }
    if (a==power::INTAKE && b==power::RAIL) ++boost;
}
// INSERT_DPF_POLL
static bool run() {
    using namespace ds_dpf;
    if (!visible(30,0) || !visible(95,3) || visible(95,2) || visible(80,3) ||
        visible(0,3) || live(0,0) || live(1000,999) || !live(1000,3000) || live(1000,4500)) return false;
    Clock c={}; UdsData u={}; c.start(1000);
    for (unsigned i=0;i<240;++i) {
        t=c.due;
        pollDpfView(-1,u,c);
        c.advance(t+20+(i*83u)%154u);
    }
    printf("DPF_60S hPa=%d temp=%d boost=%d timing_errors=%d\n",pressure,tempCount,boost,stale);
    if (pressure!=120 || tempCount!=30 || boost!=60 || stale || c.due!=61000) return false;
    c.start(1000); c.advance(1350);
    if (c.due!=1500 || c.job()!=PRESSURE_AUX) return false;
    c.advance(6000);
    if (c.due<=6000 || c.job()!=PRESSURE_AUX) return false;
    puts("DS_DPF_TIME_OK"); return true;
}
}

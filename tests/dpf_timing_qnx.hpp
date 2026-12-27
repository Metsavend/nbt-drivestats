/* SPDX-License-Identifier: GPL-3.0-only
 * Exercise the production page scheduler and its actual selection of DDE
 * readings. The test binary uses a virtual clock and no MOST/ENET requests. */
#pragma once
#include "../../src/common/ds_dpf_clock.hpp"
namespace dpf_timing_test {
static long long t, previousPressure, previousTemp;
static int pressure, tempCount, stale, unexpected, gearbox, gear;
static long long nowMs() { return t; }
struct UdsData {
    power::Cache readings;
    ds_dpf::Timing timing;
    unsigned valid;
    double egsOilC;
};
static void readValue(int,UdsData&,unsigned key,int) {
    if (key==power::GBOX) ++gearbox;
    else ++unexpected;
}
static void readGroup(int,UdsData& u,unsigned a,unsigned b) {
    if (a!=power::DIFF || b==power::BAT || b==power::SOC || b==power::AMPS ||
        b==power::BAT_TEMP || b==power::RAIL || b==power::INTAKE || b==power::BARO)
        ++unexpected;
    if (a==power::DIFF) {
        u.readings.seen[a]=t;
        if (previousPressure && t-previousPressure!=500) ++stale;
        previousPressure=t; ++pressure;
        if (b==power::TEMP) {
            if (previousTemp && t-previousTemp!=2000) ++stale;
            previousTemp=t; ++tempCount;
        }
    }
}
// INSERT_DPF_POLL
static bool slowRun(int latency) {
    using namespace ds_dpf;
    Clock c={}; UdsData u={}; c.start(1000);
    previousPressure=previousTemp=0;
    pressure=tempCount=stale=gearbox=gear=unexpected=0;
    while (c.due<61000) {
        t=c.due;
        Job job=c.job();
        if (pollDpfView(-1,u,c)) ++gear;
        c.advance(t+(job==IDLE?0:latency));
        if (c.due<=t) return false;
    }
    printf("DPF_SLOW ms=%d pressure=%d temp=%d gear=%d box=%d excluded_requests=%d\n",
           latency,pressure,tempCount,gear,gearbox,unexpected);
    if (!gear || !gearbox || unexpected || !pressure || !tempCount) return false;
    if (latency<=240 && (pressure!=120 || tempCount!=30 || stale)) return false;
    return true;
}
static bool run() {
    using namespace ds_dpf;
    if (!visible(30,0) || !visible(95,3) || visible(95,2) || visible(80,3) ||
        visible(0,3) || live(0,0) || live(1000,999) || !live(1000,3000) || live(1000,4500)) return false;
    if (focus(50,0)!=GAUGES || focus(95,1)!=GAUGES || focus(95,7)!=GRID || focus(95,8)!=TRACE ||
        focus(30,8)!=DPF || focus(95,3)!=DPF || focus(70,7)!=NORMAL || focus(0,1)!=NORMAL) return false;
    Clock c={}; UdsData u={}; c.start(1000);
    for (unsigned i=0;i<240;++i) {
        t=c.due;
        pollDpfView(-1,u,c);
        c.advance(t+20+(i*83u)%154u);
    }
    printf("DPF_60S hPa=%d temp=%d excluded_requests=%d timing_errors=%d\n",pressure,tempCount,unexpected,stale);
    if (pressure!=120 || tempCount!=30 || unexpected || stale || c.due!=61000 ||
        u.timing.valid!=120 || u.timing.missed || u.timing.meanPeriod()!=500) return false;
    Timing m={};
    m.sample(1000,1117,0); m.sample(1500,1117,1117); m.sample(2000,2211,1117);
    if (m.valid!=2 || m.missed!=1 || m.meanPeriod()!=1000 || m.mean()!=164 || m.maximum!=211) return false;
    m.reset();
    if (m.valid || m.missed || m.meanPeriod() || m.maximum || m.mean()) return false;
    c.start(1000); c.advance(1350);
    if (c.due!=1360 || c.job()!=IDLE) return false;
    c.advance(6000);
    if (c.due<=6000 || c.job()!=PRESSURE_AUX) return false;
    if (!slowRun(221) || !slowRun(240) || !slowRun(300) || !slowRun(450)) return false;
    puts("DS_DPF_TIME_OK"); return true;
}
}

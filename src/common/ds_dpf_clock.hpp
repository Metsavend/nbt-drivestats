/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
namespace ds_dpf {
static const char kPage[]="/fs/ram3/nbt-ds-dpf.view";
enum { STEP_MS=250, PRESSURE_MS=500, EXHAUST_MS=2000, BOOST_MS=200, LEASE_MS=3500 };
enum View { NORMAL, DPF, GAUGES, GRID, TRACE, XRAY };
inline View focus(unsigned page,int tab) {
    /* Fullscreen 11-tab layout: 0=X-Ray, 1=Turbo3D, 2=Fuel, 3=Engine3D, 4=Dpf3D, 5=Inj3D, 6=Batt3D, 7=ZF8HP3D, 8=0-100, 9=M-Grid, 10=Trace */
    if (page==90u || (page==95u && tab==0)) return XRAY;
    if (page==30u || (page==95u && tab==4)) return DPF;
    if (page==50u || (page==95u && tab==1)) return GAUGES;
    if (page==95u && tab==9) return GRID;
    if (page==95u && tab==10) return TRACE;
    return NORMAL;
}
inline bool fast(View v) { return v==GAUGES || v==GRID || v==TRACE; }
inline bool visible(unsigned page,int tab) {
    return focus(page,tab)==DPF;
}
inline bool live(long long stamp,long long now) {
    return stamp>0 && now>=stamp && now-stamp<LEASE_MS;
}

/* One diagnostic group at a time. Every pressure slot has a companion
 * slot. Keep it even if the previous measurement finishes late, otherwise
 * three consecutive request/reply exchanges can starve the companion. */
enum Job { PRESSURE_TEMP, PRESSURE_AUX, AUX, IDLE };
struct Clock {
    long long due,pressureDue;
    unsigned tick;
    unsigned companion;
    unsigned other;
    void start(long long now) { due=pressureDue=now; tick=companion=other=0; }
    bool statusSlot() const { return tick%8==1; }
    Job job() const {
        if (tick%8==0) return PRESSURE_TEMP;
        if (tick%2==0) return PRESSURE_AUX;
        return tick%4==3 ? AUX : IDLE;
    }
    void advance(long long finish) {
        const long long earliest=finish+10;
        ++tick;
        if (tick&1) {
            due=pressureDue+STEP_MS;
            if (due<earliest) due=earliest;
        } else {
            // A short second read can absorb a late first one. When both
            // overrun, restart the cadence without replaying missed polls.
            pressureDue+=PRESSURE_MS;
            if (pressureDue<earliest) pressureDue=earliest;
            due=pressureDue;
        }
    }
};

// Use elapsed time from the start of a request, never sleep another
// 200 ms after the reply. A slow reply cannot queue a burst of reads.
struct BoostClock {
    long long due,started,lastReply,auxDue;
    unsigned tick,slow,aux,repeat;
    bool ready,noRepeat;
    void invalidate() { ready=false; repeat=0; lastReply=0; }
    void start(long long now) {
        due=auxDue=now; started=0; tick=slow=aux=0; noRepeat=false; invalidate();
    }
    void advance(long long finish) {
        ++tick;
        due+=BOOST_MS;
        if (due<finish+10) due=finish+10;
    }
    bool canRepeat(long long now) const {
        return ready && !noRepeat && repeat<7 && lastReply>0 && now>=lastReply && now-lastReply<350;
    }
};
}

/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
namespace ds_dpf {
static const char kPage[]="/fs/ram3/nbt-ds-dpf.view";
enum { STEP_MS=250, PRESSURE_MS=500, EXHAUST_MS=2000, BOOST_MS=200, LEASE_MS=3500 };
enum View { NORMAL, DPF, GAUGES, GRID, TRACE };
inline View focus(unsigned page,int tab) {
    if (page==30u || (page==95u && tab==3)) return DPF;
    if (page==50u || (page==95u && tab==1)) return GAUGES;
    if (page==95u && tab==7) return GRID;
    if (page==95u && tab==8) return TRACE;
    return NORMAL;
}
inline bool fast(View v) { return v==GAUGES || v==GRID || v==TRACE; }
inline bool visible(unsigned page,int tab) {
    return focus(page,tab)==DPF;
}
inline bool live(long long stamp,long long now) {
    return stamp>0 && now>=stamp && now-stamp<LEASE_MS;
}

// Volatile counters for this page visit only. The duration ends when
// the measurement is accepted. Period measures successful request starts.
struct Timing {
    long long previous,elapsed,period,sum,periodSum,maximum;
    unsigned valid,missed;
    void reset() {
        previous=elapsed=period=sum=periodSum=maximum=0;
        valid=missed=0;
    }
    void sample(long long start,long long end,long long prior) {
        if (end<=prior || end<start) { ++missed; return; }
        elapsed=end-start;
        sum+=elapsed;
        if (elapsed>maximum) maximum=elapsed;
        if (valid) { period=start-previous; periodSum+=period; }
        previous=start;
        ++valid;
    }
    long long mean() const { return valid ? sum/valid : 0; }
    long long meanPeriod() const { return valid>1 ? periodSum/(valid-1) : 0; }
};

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

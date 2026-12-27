/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
namespace ds_dpf {
static const char kPage[]="/fs/ram3/nbt-ds-dpf.view";
enum { STEP_MS=250, PRESSURE_MS=500, EXHAUST_MS=2000, LEASE_MS=3500 };
inline bool visible(unsigned page,int tab) {
    return page==30u || (page==95u && tab==3);
}
inline bool live(long long stamp,long long now) {
    return stamp>0 && now>=stamp && now-stamp<LEASE_MS;
}

/* The foreground schedule has only one transaction in flight. Late
 * secondary jobs are skipped, never replayed on top of a pressure read. */
enum Job { PRESSURE_TEMP, PRESSURE_AUX, INTAKE_RAIL, AUX };
struct Clock {
    long long due;
    unsigned tick;
    unsigned companion;
    unsigned other;
    void start(long long now) { due=now; tick=companion=other=0; }
    Job job() const {
        if (tick%8==0) return PRESSURE_TEMP;
        if (tick%2==0) return PRESSURE_AUX;
        if (tick%4==1) return INTAKE_RAIL;
        return AUX;
    }
    void advance(long long finish) {
        due+=STEP_MS; ++tick;
        // Don't burst to catch up if an ECU timed out or a scan intervened.
        if (finish+30>due) {
            if (tick&1) { due+=STEP_MS; ++tick; }
            if (finish+30>due) due=finish+STEP_MS;
        }
    }
};
}

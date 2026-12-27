/* SPDX-License-Identifier: GPL-3.0-only
 * Mock the wire and clock, not the selection code. Compiled in QNX only
 * in the offline test image. No device, transport or ECU calls. */
#pragma once
namespace profile_request_test {
enum { HSFZ_ECU_DDE=18,HSFZ_ECU_EGS=24 };
static int g_stop;
static long long fakeMs=1000;
static long long nowMs() {return fakeMs;}
static int access(const char*,int) {return -1;}
static int usleep(unsigned) {return 0;}
struct Scenario {
    unsigned motor,other,box,ids,secondIds,boxIds,engineReads,gearReads,secondReads;
    unsigned list,err,prev[2],len[2],count,highest;
    unsigned pressureReads,badResponse,setup,latency;
};
static Scenario sim;
static int udsReadDid(int,unsigned addr,unsigned did,unsigned char* b,unsigned cap,int) {
    fakeMs+=sim.latency;
    if (did==0xf150) {
        unsigned id=0;
        if (addr==18) { ++sim.ids; id=sim.motor; }
        else if (addr==19) { ++sim.secondIds; id=sim.other; }
        else if (addr==24) { ++sim.boxIds; id=sim.box; }
        else ++sim.err;
        if (!id || cap<3) return -1;
        b[0]=id>>16; b[1]=id>>8; b[2]=id;
        return 3;
    }
    if (addr==24) {
        ++sim.gearReads;
        if (did==0xda12) { b[0]=0; b[1]=128; return 2; }
        if (did==0x403d) { b[0]=120; return 1; }
        if (did==0x4092) { b[0]=140; b[1]=0; return 2; }
        if (did==0x4004) { b[0]='3'; return 1; }
        if (did==0x4003) { memcpy(b,"LOCK",4); return 4; }
        ++sim.err;
        return -1;
    }
    if (addr==18) ++sim.engineReads;
    else if (addr==19) ++sim.secondReads;
    else ++sim.err;
    if (did==0x4023) {
        memset(b,0,28); b[0]=106; b[17]=80; b[18]=81; return 28;
    }
    if (sim.motor==0x0f1f90) ++sim.err;
    if (did==0x4502 || did==0x5956) { b[0]=sim.count; return 1; }
    if (did>=0x4a30 && did<=0x4a35 && did>sim.highest) sim.highest=did;
    if (did==0x44f8 && sim.motor==0x0f1d20) ++sim.err;
    return -1;
}
static int udsReadDidList(int,unsigned addr,unsigned did,unsigned len,unsigned char* b,unsigned,int) {
    ++sim.list;
    if (addr==18 && sim.motor==0x0f1f90 && did==0x4cf0 && len==2) {
        b[0]=0x80; b[1]=0; return 2;
    }
    if (addr!=18 || sim.motor!=0x0f1f90 || did!=0x5956 || len!=1) ++sim.err;
    b[0]=4; return 1;
}
static int hsfz_uds_request(int,unsigned addr,unsigned char* q,int n,unsigned char* b,unsigned,int) {
    ++sim.list;
    fakeMs+=sim.latency;
    if (sim.motor!=0x0f1f90 || addr!=18 || n<3) { ++sim.err; return -1; }
    if (q[0]==0x2c && q[2]==0xf3 && q[3]==3) {
        if (q[1]==1 && n==12) {
            ++sim.setup;
            for (int j=0;j<2;++j) {
                unsigned k=j*4+4;
                sim.prev[j]=q[k]*256+q[k+1]; sim.len[j]=q[k+3];
                if (q[k+2]!=1 || (q[k+3]!=2 && q[k+3]!=4)) ++sim.err;
            }
        } else if (q[1]!=3 || n!=4) ++sim.err;
        memcpy(b,q,4); b[0]=0x6c; return 4;
    }
    if (q[0]==0x22 && q[1]==0xf3 && q[2]==3 && n==3) {
        if (sim.prev[0]==0x4841) ++sim.pressureReads;
        if (sim.badResponse) { --sim.badResponse; return -1; }
        int pos=3; memcpy(b,q,3); b[0]=0x62;
        for (int j=0;j<2;++j) {
            unsigned did=sim.prev[j];
            if (did==0x5595 || did==0x5596) ++sim.err;
            unsigned raw=did==0x4748?10000:did==0x4841?10000:did==0x44f8?22000:
                         did==0x44b9?860:did==0x44ef?8000:did==0x467e?2:did==0x428d?32000:
                         (did==0x4517 || did==0x461b)?19000:32768;
            for (unsigned z=sim.len[j];z>0;--z) b[pos++]=(unsigned char)(raw>>(8*(z-1)));
        }
        return pos;
    }
    ++sim.err; return -1;
}
static struct MockMost {
    int txrx(unsigned a,unsigned char* q,int n,unsigned char* b,unsigned cap,int ms) {
        return hsfz_uds_request(-1,a,q,n,b,cap,ms);
    }
} g_mostUds;
// INSERT_PROFILE_WORKER
#define CHECK_PROFILE(x) do { if (!(x)) {printf("DS_REQ_FAIL line=%d %s\n",__LINE__,#x);return false;} } while(0)
static void sweep(UdsData& u,int s) {
    for (int i=0;i<8;++i) {
        identifyPowertrain(s,u,1000+i*100);
        pollPowertrain(s,u);
        pollGearText(s,u,false);
    }
    u.readings.exportValues(u,1100);
}
static bool boostTest(ds_dpf::View view,unsigned latency) {
    using namespace power;
    UdsData u={}; memset(&sim,0,sizeof(sim));
    sim.motor=0x0f1f90; sim.box=0x0f14b8; fakeMs=1000;
    identifyPowertrain(-1,u,fakeMs);
    u.view=view; u.burst.start(fakeMs); sim.latency=latency;
    long long previous=0,maxGap=0;
    while (u.burst.due<61000) {
        if (fakeMs<u.burst.due) fakeMs=u.burst.due;
        pollBoostView(-1,u);
        if (previous && u.burst.started-previous>maxGap) maxGap=u.burst.started-previous;
        previous=u.burst.started;
        CHECK_PROFILE(u.readings.seen[INTAKE]==fakeMs);
        u.burst.advance(fakeMs);
        u.readings.exportValues(u,fakeMs);
        CHECK_PROFILE((u.valid&ds_valid::BOOST) && u.boostBar>.525 && u.boostBar<.527);
        if (u.burst.tick>1) CHECK_PROFILE(u.valid&ds_valid::RAIL);
        if (view==ds_dpf::GRID && u.burst.tick>55)
            CHECK_PROFILE((u.valid & ds_valid::SOC) && (u.valid & ds_valid::VOLTAGE) &&
                          (u.valid & ds_valid::DPF_TEMP) && (u.valid & ds_valid::SOOT));
        boostAux(-1,u);
    }
    printf("BOOST_60S view=%d per_exchange=%u requests=%u setups=%u max_gap_ms=%lld\n",
           (int)view,latency,sim.pressureReads,sim.setup,maxGap);
    CHECK_PROFILE(sim.pressureReads==u.burst.tick && !sim.err && sim.setup<sim.pressureReads);
    CHECK_PROFILE(u.timing.valid==sim.pressureReads && !u.timing.missed && u.timing.maximum==latency*3);
    CHECK_PROFILE(u.timing.meanPeriod()>=200 && u.timing.meanPeriod()<=maxGap);
    if (latency<=60) CHECK_PROFILE(sim.pressureReads==300 && maxGap==200);
    if (latency==80) CHECK_PROFILE(sim.pressureReads>260 && maxGap<=250);
    // Force loss of a short-lived measurement list. Retry only on the next
    // scheduled cycle and revert to full setup if the unit cannot reuse it.
    sim.latency=0; u.view=ds_dpf::TRACE; u.burst.start(fakeMs);
    pollBoostView(-1,u); u.burst.advance(fakeMs);
    unsigned base=sim.setup; long long last=u.readings.seen[INTAKE];
    fakeMs=u.burst.due; sim.badResponse=1; pollBoostView(-1,u); u.burst.advance(fakeMs);
    CHECK_PROFILE(sim.setup==base && !u.burst.ready && u.burst.noRepeat && u.readings.seen[INTAKE]==last);
    fakeMs=u.burst.due; pollBoostView(-1,u);
    CHECK_PROFILE(sim.setup==base+1 && u.readings.seen[INTAKE]==fakeMs && !u.burst.canRepeat(fakeMs));
    u.burst.start(fakeMs);
    CHECK_PROFILE(!u.burst.canRepeat(fakeMs));
    return true;
}
static bool run() {
    using namespace power;
    for (int s=-1;s<=0;++s) {
        UdsData u={}; memset(&sim,0,sizeof(sim));
        sim.motor=0x0f1f90; sim.box=0x0f14b8;
        sweep(u,s);
        CHECK_PROFILE(!sim.err && sim.ids==1 && sim.boxIds==1 && !sim.secondIds);
        CHECK_PROFILE(u.cylCount==4 && u.injMask==15 && sim.list && u.egsOilC==80);
        for (int j=1;j<=120;++j) identifyPowertrain(s,u,1000+j*30000LL);
        CHECK_PROFILE(sim.ids==1 && sim.boxIds==1 && !sim.secondIds);
        CHECK_PROFILE(u.battSocPct==80 && u.diffHpa>7 && u.diffHpa<8);
        CHECK_PROFILE(u.railBar>457 && u.railBar<458 && !strcmp(u.egsGear,"3G"));
        int ah,health,last;
        u.readings.history(1100,ah,health,last);
        CHECK_PROFILE(ah==106 && health==-1 && last==81);
        u.readings.history(35000,ah,health,last);
        CHECK_PROFILE(ah==-1 && health==-1 && last==-1);

        memset(&sim,0,sizeof(sim)); memset(&u,0,sizeof(u));
        sim.motor=0x0f0001; sim.box=0x0f1c80;
        sweep(u,s);
        CHECK_PROFILE(!sim.err && !sim.engineReads && !sim.list && !sim.secondIds);
        CHECK_PROFILE(u.valid==ds_valid::EGS_OIL && u.egsOilC==80 && !u.injMask);

        memset(&sim,0,sizeof(sim)); memset(&u,0,sizeof(u));
        sim.motor=0x0f1d20; sim.count=3;
        sweep(u,s);
        CHECK_PROFILE(!sim.err && sim.ids==1 && sim.boxIds==1 && !sim.gearReads && !sim.list);
        CHECK_PROFILE(u.cylCount==3 && !u.readings.field(CYL4) && !u.readings.field(DIFF));
        CHECK_PROFILE(sim.highest==0x4a32 && u.battSocPct==80);
        sim.box=0x0f23a0;
        identifyPowertrain(s,u,32000);
        readValue(s,u,GBOX); u.readings.exportValues(u,1500);
        CHECK_PROFILE(!sim.err && sim.boxIds==2 && u.egsOilC==80);

        memset(&sim,0,sizeof(sim)); memset(&u,0,sizeof(u));
        sim.motor=0x0f1380; sim.other=0x0f1380;
        sweep(u,s);
        CHECK_PROFILE(!sim.err && u.cylCount==12 && sim.secondReads==6 && sim.secondIds==1);
        memset(&sim,0,sizeof(sim)); memset(&u,0,sizeof(u));
        sim.motor=0x0f1380; sim.other=0x0f1a20;
        sweep(u,s);
        CHECK_PROFILE(!sim.err && u.cylCount==6 && !sim.secondReads && sim.secondIds==1);
    }
    if (!boostTest(ds_dpf::GAUGES,60) || !boostTest(ds_dpf::GRID,60) ||
        !boostTest(ds_dpf::TRACE,60) || !boostTest(ds_dpf::GRID,80)) return false;
    puts("DS_BOOST_OK");
    puts("DS_PROFILE_REQUESTS_OK"); return true;
}
#undef CHECK_PROFILE
}

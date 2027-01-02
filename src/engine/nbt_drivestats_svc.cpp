/* SPDX-License-Identifier: GPL-3.0-only
 * nbt_drivestats_svc.cpp - Background service for NBT-DriveStats (QNX 6.5.0 x86).
 *
 * Responsibilities:
 *   1. Reads live BMW CDS telemetry from /fs/ram3/nbt-ds-cds.txt (written by ds_plugin.cpp).
 *   2. Maintains two independent 15-bar Volvo-style fuel consumption ring buffers:
 *        - 1 km interval (15 bars = last 15 km)
 *        - 10 km interval (15 bars = last 150 km)
 *      Persists both to /var/opt/hmi/data/rw/NbtDriveStatsRT/fuel_history.dat.
 *   3. Selects engine and gearbox measurements from the controllers' F150 IDs.
 *   4. Atomically writes /fs/ram3/nbt-ds-state.txt for ds_plugin.cpp to render on iDrive.
 */
#define NBT_DS_HAS_SERVICE_REQUESTS 1
#include "../common/hsfz_ecu.h"
#include "../common/most_uds.hpp"
#include "../common/ds_clear.hpp"
#include "../common/ds_valid.hpp"
#include "powertrain.hpp"
#include "xdrive.hpp"
#include "dpf_request.hpp"
#include "../common/ds_service.hpp"
#include "../common/ds_dpf_clock.hpp"
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static const char* kCdsFile = "/fs/ram3/nbt-ds-cds.txt";
static const char* kCmdFile = "/fs/ram3/nbt-ds-cmd";
static const char* kStateFile = "/fs/ram3/nbt-ds-state.txt";
static const char* kStateTmp = "/fs/ram3/nbt-ds-state.tmp";
static const char* kHistFile = "/var/opt/hmi/data/rw/NbtDriveStatsRT/fuel_history.dat";
static const char* kPerfFile = "/var/opt/hmi/data/rw/NbtDriveStatsRT/perf_best.dat";

static const int kMaxBars = 15;
static volatile sig_atomic_t g_stop = 0;
static MostUds g_mostUds;
static int g_fastPollMs = 1000;
static bool g_liveBoost=false;

static int udsReadDid(int s, uint8_t ecu, uint16_t did, unsigned char* out, size_t outMax, int ms) {
    if (s < 0) { usleep(g_liveBoost ? 5000 : g_fastPollMs <= 500 ? 15000 : 60000); return g_mostUds.readDid(ecu, did, out, outMax, ms); }
    return hsfz_read_did(s, ecu, did, out, outMax, ms);
}

static int udsReadDtcs(int s, uint8_t ecu, uint8_t mask, unsigned int* codes, unsigned char* st, int maxN, int ms) {
    if (s < 0) { usleep(60000); return g_mostUds.readDtcs(ecu, mask, codes, st, maxN, ms); }
    return hsfz_read_dtcs(s, ecu, mask, codes, st, maxN, ms);
}

static int udsClearDtcs(int s, uint8_t ecu, int ms) {
    if (s < 0) { usleep(80000); return g_mostUds.clearDtcs(ecu, ms); }
    return hsfz_clear_dtcs(s, ecu, ms);
}

static int udsReadDidList(int s, uint8_t ecu, uint16_t did, uint8_t len, unsigned char* out, size_t outMax, int ms) {
    if (s < 0) { usleep(60000); return g_mostUds.readDidList(ecu, did, len, out, outMax, ms); }
    return hsfz_read_did_list(s, ecu, did, len, out, outMax, ms);
}

static void onSig(int) { g_stop = 1; }

static long long nowMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

struct FuelRing {
    double stepKm;           /* 1.0 or 10.0 */
    double bars[kMaxBars];   /* L/100km, index 0 = most recent completed bar; < 0 = empty */
    int count;
    double curDistKm;        /* distance accumulated in current active bucket */
    double curFuelMl;        /* fuel (mL) accumulated in current active bucket */
};

static void ringInit(FuelRing& r, double stepKm) {
    r.stepKm = stepKm;
    r.count = 0;
    r.curDistKm = 0.0;
    r.curFuelMl = 0.0;
    for (int i = 0; i < kMaxBars; ++i) r.bars[i] = -1.0;
}

static void ringPush(FuelRing& r, double l100) {
    if (l100 < 0.0) l100 = 0.0;
    if (l100 > 30.0) l100 = 30.0;
    for (int i = kMaxBars - 1; i > 0; --i) r.bars[i] = r.bars[i - 1];
    r.bars[0] = l100;
    if (r.count < kMaxBars) ++r.count;
}

static bool ringAdd(FuelRing& r, double distKm, double fuelMl) {
    if (distKm <= 0.0) return false;
    r.curDistKm += distKm;
    r.curFuelMl += fuelMl;
    bool pushed = false;
    while (r.curDistKm >= r.stepKm) {
        double frac = r.stepKm / r.curDistKm;
        double usedMl = r.curFuelMl * frac;
        /* mL per stepKm -> L/100km = (usedMl / 1000.0) * (100.0 / stepKm) = usedMl / (10.0 * stepKm) */
        double l100 = usedMl / (10.0 * r.stepKm);
        ringPush(r, l100);
        r.curDistKm -= r.stepKm;
        r.curFuelMl -= usedMl;
        if (r.curFuelMl < 0.0) r.curFuelMl = 0.0;
        pushed = true;
    }
    return pushed;
}

static double ringAvg(const FuelRing& r) {
    if (r.count <= 0) return -1.0;
    double sum = 0.0;
    for (int i = 0; i < r.count; ++i) sum += r.bars[i];
    return sum / (double)r.count;
}

static void saveHistory(const FuelRing& r1, const FuelRing& r10) {
    char tmp[160];
    snprintf(tmp, sizeof(tmp), "%s.tmp", kHistFile);
    FILE* f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "V1\n");
    fprintf(f, "R1 %d %.4f %.4f", r1.count, r1.curDistKm, r1.curFuelMl);
    for (int i = 0; i < kMaxBars; ++i) fprintf(f, " %.2f", r1.bars[i]);
    fprintf(f, "\nR10 %d %.4f %.4f", r10.count, r10.curDistKm, r10.curFuelMl);
    for (int i = 0; i < kMaxBars; ++i) fprintf(f, " %.2f", r10.bars[i]);
    fprintf(f, "\n");
    fclose(f);
    rename(tmp, kHistFile);
}

static void loadHistory(FuelRing& r1, FuelRing& r10) {
    FILE* f = fopen(kHistFile, "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        FuelRing* dst = NULL;
        const char* p = NULL;
        if (strncmp(line, "R1 ", 3) == 0) { dst = &r1; p = line + 3; }
        else if (strncmp(line, "R10 ", 4) == 0) { dst = &r10; p = line + 4; }
        if (!dst || !p) continue;
        char* end = NULL;
        int cnt = (int)strtol(p, &end, 10);
        if (cnt < 0) cnt = 0;
        if (cnt > kMaxBars) cnt = kMaxBars;
        dst->count = cnt;
        dst->curDistKm = strtod(end, &end);
        dst->curFuelMl = strtod(end, &end);
        for (int i = 0; i < kMaxBars; ++i) {
            dst->bars[i] = strtod(end, &end);
        }
    }
    fclose(f);
}

struct CdsData {
    bool haveSpeed;
    long long speedStamp,tankStamp;
    unsigned valid;
    double speedKmh;
    int haveCons;
    unsigned consRaw;
    double avg1;
    double rangeKm;
    double tankL;
    double coolantC;
    double oilC;
    double extC;
};

static bool readCds(CdsData& out) {
    out.haveSpeed=false;
    FILE* f = fopen(kCdsFile, "r");
    if (!f) return false;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "speed=", 6) == 0) {
            char* end=0;
            out.speedKmh=strtod(line+6,&end);
            out.haveSpeed=end!=line+6 && (*end=='\n' || *end==0) && out.speedKmh>=0 && out.speedKmh<500;
        }
        else if (strncmp(line,"speed_stamp=",12)==0) sscanf(line+12,"%lld",&out.speedStamp);
        else if (strncmp(line,"tank_stamp=",11)==0) sscanf(line+11,"%lld",&out.tankStamp);
        else if (strncmp(line,"cds_valid=",10)==0) out.valid=(unsigned)strtoul(line+10,NULL,10);
        else if (strncmp(line, "cons=", 5) == 0) { out.consRaw = (unsigned)strtoul(line + 5, NULL, 10); out.haveCons = 1; }
        else if (strncmp(line, "avg1=", 5) == 0) out.avg1 = atof(line + 5);
        else if (strncmp(line, "range=", 6) == 0) out.rangeKm = atof(line + 6);
        else if (strncmp(line, "tank=", 5) == 0) out.tankL = atof(line + 5);
        else if (strncmp(line, "coolant=", 8) == 0) out.coolantC = atof(line + 8);
        else if (strncmp(line, "oil=", 4) == 0) out.oilC = atof(line + 4);
        else if (strncmp(line, "ext=", 4) == 0) out.extC = atof(line + 4);
    }
    fclose(f);
    return true;
}

struct UdsData {
    unsigned sgbd,valid,injMask;
    double diffHpa,sootLoadG;
    power::Cache readings;
    ds_dpf::BoostClock burst;
    ds_dpf::View view;
    unsigned phase;
    unsigned gearId,secondId;
    bool secondPossible;
    long long retryEngine,retryGear,retrySecond;
    double rpm,engineCoolant,engineOil;
    bool connected;
    char zgwIp[32];
    double sootG;
    double ashG;
    double dpfTempC;
    double lastRegenKm;
    int regenActive;
    double boostBar;
    double railBar;
    double battV;
    double battCurrentA;
    double battSocPct;
    double battTempC;
    double fuelTempC;
    double injQtyMg;
    double oilPressBar;
    unsigned extraSensorMask;
    double egsOilC;
    char egsGear[16];
    char egsLockup[16];
    double iatC;
    double ambC;
    int cylCount;
    double injCorr[12];
    bool dtcScanned;
    int dtcCount;
    char dtcEcu[6][8];
    unsigned int dtcCode[6];
    unsigned char dtcStatus[6];
};

/* Missing replies are retried at a bounded interval. A well-formed unknown
 * identity never falls through to another variant's measurement list. */
static unsigned readIdentity(int s,unsigned address) {
    unsigned char b[64];
    int n=udsReadDid(s,address,0xF150,b,sizeof(b),500);
    return power::parseF150(b,n);
}
static void identifyPowertrain(int s,UdsData& u,long long now) {
    using namespace power;
    Cache& c=u.readings;
    if (!u.sgbd && now>=u.retryEngine) {
        u.sgbd=readIdentity(s,HSFZ_ECU_DDE);
        c.engine=identify(HSFZ_ECU_DDE,u.sgbd);
        u.secondPossible=c.engine && identify(0x13,u.sgbd);
        u.retryEngine=now+5000;
    }
    if (!u.gearId && now>=u.retryGear) {
        u.gearId=readIdentity(s,HSFZ_ECU_EGS);
        c.gearbox=identify(HSFZ_ECU_EGS,u.gearId);
        u.retryGear=now+30000;
    }
    if (u.secondPossible && !u.secondId && now>=u.retrySecond) {
        u.secondId=readIdentity(s,0x13);
        u.retrySecond=now+30000;
        if (u.secondId==u.sgbd) {
            c.second=identify(0x13,u.secondId);
            for (unsigned i=CYL1;i<COUNT;++i) c.seen[i]=0;
        }
    }
}

static void readValue(int s,UdsData& u,unsigned key,int timeout=500) {
    using namespace power;
    Cache& c=u.readings;
    const Field* f=c.field(key);
    if (g_stop || !f || !f->width) return;
    unsigned char b[256];
    const unsigned addr=c.source(key)->address;
    const int n=c.indirect(key)?
        udsReadDidList(s,addr,f->did,f->bytes(),b,sizeof(b),timeout):
        udsReadDid(s,addr,f->did,b,sizeof(b),timeout);
    const long long now=nowMs();
    if (f->did==0xAC46) {
        // All three IBS measurements share a single response and validity flag.
        const unsigned keys[]={BAT,AMPS,BAT_TEMP};
        for (int i=0;i<3;++i)
            if (!c.accept(keys[i],b,n,now)) c.seen[keys[i]]=0;
    } else c.accept(key,b,n,now);
}

/* Retain the proven DDE7 temporary measurement list only on matching
 * profiles. Packed fields, secondary ECUs and all direct reads stay separate. */
static bool readGroup(int s,UdsData& u,unsigned first,unsigned second,bool repeat=false) {
    if (g_stop) return false;
    power::Cache& c=u.readings;
    if (!c.indirect(first) || !c.indirect(second) ||
        c.source(first)!=c.engine || c.source(second)!=c.engine) {
        readValue(s,u,first);
        if (!c.field(first) || !c.field(second) || c.source(first)!=c.source(second) ||
            c.field(first)->did!=c.field(second)->did) readValue(s,u,second);
        return false;
    }
    const power::Field& a=*c.field(first);
    const power::Field& b=*c.field(second);
    unsigned char clear[]={0x2c,3,0xf3,3};
    unsigned char fill[]={0x2c,1,0xf3,3,(unsigned char)(a.did>>8),(unsigned char)a.did,1,a.bytes(),
                          (unsigned char)(b.did>>8),(unsigned char)b.did,1,b.bytes()};
    unsigned char read[]={0x22,0xf3,3}, out[64];
    int n;
    for (int step=repeat?2:0;step<3;++step) {
        unsigned char* data=step==0?clear:step==1?fill:read;
        int len=step==0?sizeof(clear):step==1?sizeof(fill):sizeof(read);
        n=s<0?g_mostUds.txrx(HSFZ_ECU_DDE,data,len,out,sizeof(out),500)
             :hsfz_uds_request(s,HSFZ_ECU_DDE,data,len,out,sizeof(out),500);
        if (n<0) return false;
        if (step==0 && !((n==4 && out[0]==0x6c && out[1]==3 && out[2]==0xf3 && out[3]==3) ||
                         (n==3 && out[0]==0x7f && out[1]==0x2c && out[2]==0x31))) return false;
        if (step==1 && !(n==4 && out[0]==0x6c && out[1]==1 && out[2]==0xf3 && out[3]==3)) {
            if (n==3 && out[0]==0x7f && out[1]==0x2c && (out[2]==0x31 || out[2]==0x13)) {
                readValue(s,u,first); readValue(s,u,second);
            }
            return false;
        }
    }
    if (n!=3+a.bytes()+b.bytes() || out[0]!=0x62 || out[1]!=0xf3 || out[2]!=3) return false;
    const long long now=nowMs();
    if (repeat) {
        // Never publish the first half of a malformed repeated pair.
        power::Cache next=c;
        if (!next.accept(first,out+3,a.bytes(),now) ||
            !next.accept(second,out+3+a.bytes(),b.bytes(),now)) return false;
        c=next;
        return true;
    }
    const bool ok1=u.readings.accept(first,out+3,a.bytes(),now);
    const bool ok2=u.readings.accept(second,out+3+a.bytes(),b.bytes(),now);
    return ok1 && ok2;
}

static void pollPowertrain(int s,UdsData& u) {
    using namespace power;
    Cache& c=u.readings;
    if (!u.phase) {
        readValue(s,u,BARO);
        if (!c.cylinders()) readValue(s,u,CYLINDERS);
        readValue(s,u,SOC,550);
    }
    if (g_stop || access(ds_clear::kReq,F_OK)==0) return;
    readGroup(s,u,INTAKE,RAIL);
    if (c.engine && c.engine->family==1) {
        // Retain the 8-phase R3 sweep and its pause outside the DPF view.
        usleep(250000);
        switch (u.phase) {
        case 0: readGroup(s,u,LOAD_G,ASH); break;
        case 1: readGroup(s,u,TEMP,DIST); break;
        case 2: readGroup(s,u,SOOT,DIFF); break;
        case 3: readGroup(s,u,BAT,MODE); break;
        case 4: readGroup(s,u,CYL1,CYL2); break;
        case 5: readGroup(s,u,CYL3,CYL4); break;
        case 6: readGroup(s,u,AMPS,BAT_TEMP); break;
        case 7: readGroup(s,u,CYL5,CYL6); break;
        }
        if (u.phase==6) {
            readValue(s,u,SOC,550);
            // Fallback for DDE7 N47/N57 where 0x4023 is unavailable: read Soc_rel (0x42A2, 0.001526 %/bit)
            if (c.engine->indirect && !c.fresh(SOC,nowMs())) {
                unsigned char sb[16];
                if (udsReadDidList(s,HSFZ_ECU_DDE,0x42A2,2,sb,sizeof(sb),400)>=2) {
                    unsigned raw=((unsigned)sb[0]<<8)|sb[1];
                    double soc=(double)raw*0.001526;
                    if (soc>=0.0 && soc<=100.5) {
                        if (soc>100.0) soc=100.0;
                        c.val[SOC]=soc; c.seen[SOC]=nowMs();
                    }
                }
            }
        }
        if ((u.phase & 1) == 0) readGroup(s,u,RPM,AIR_TEMP);
        if (u.phase==2 || u.phase==7) readGroup(s,u,COOLANT,OIL);
        if (c.engine->indirect) {
            unsigned char eb[16];
            if (u.phase==1) {
                if (udsReadDidList(s,HSFZ_ECU_DDE,0x4459,2,eb,sizeof(eb),350)>=2) {
                    unsigned raw=((unsigned)eb[0]<<8)|eb[1];
                    double v=(double)raw*0.01-50.0;
                    if (v>-45.0 && v<150.0) { u.fuelTempC=v; u.extraSensorMask|=1u; }
                }
            } else if (u.phase==3) {
                if (udsReadDidList(s,HSFZ_ECU_DDE,0x45D4,2,eb,sizeof(eb),350)>=2) {
                    unsigned raw=((unsigned)eb[0]<<8)|eb[1];
                    double v=(double)raw*0.003052-100.0;
                    if (v>=-5.0 && v<150.0) { u.injQtyMg=v; u.extraSensorMask|=2u; }
                }
            }
            /* Note: 0x4B5E is not a linear oil pressure sensor on DDE7 N47/N57 (read bogus 9.51 bar on F11 535xd);
             * keep oilPressBar unset so ENGINE 3D cleanly displays verified DPF Soot / Diff Pressure instead. */
        }
    } else if (c.engine) {
        readValue(s,u,RPM);
        switch (u.phase%4) {
        case 0: readGroup(s,u,BAT,AIR_TEMP); break;
        case 1: readGroup(s,u,COOLANT,OIL); break;
        case 2: readGroup(s,u,AMPS,BAT_TEMP); break;
        case 3: readValue(s,u,BAT); break;
        }
        unsigned pairs=(c.cylinders()+1)/2;
        if (pairs) {
            unsigned k=CYL1+2*(u.phase%pairs);
            readGroup(s,u,k,k+1);
        }
    }
    if (u.phase==0 || u.phase==4) readValue(s,u,GBOX,400);
    if (u.phase==2) readValue(s,u,HISTORY,550);
    u.phase=(u.phase+1)%8;
}

static void pollGearText(int s,UdsData& u,bool pageView) {
    using namespace power;
    for (unsigned key=GEAR;key<=(pageView?GEAR:LOCK);++key) {
        const Field* f=u.readings.field(key);
        if (g_stop || !f || f->width) continue;
        unsigned char b[64];
        int n=udsReadDid(s,HSFZ_ECU_EGS,f->did,b,sizeof(b)-1,350);
        if (n<1) continue;
        b[n]=0;
        int j=0;
        while (j<n && b[j]>=32 && b[j]<127 && b[j]!=',') ++j;
        if (!j || (j<n && b[j])) continue;
        const char* text=(const char*)b;
        if (key==GEAR) {
            if (text[0]>='1' && text[0]<='9') snprintf(u.egsGear,sizeof(u.egsGear),"%cG",text[0]);
            else if (strchr("RrNnPp",text[0])) snprintf(u.egsGear,sizeof(u.egsGear),"%c",text[0]&~32);
            else snprintf(u.egsGear,sizeof(u.egsGear),"%.6s",text);
        } else {
            const char* label=text;
            if (strstr(text,"geschlossen") || strstr(text,"zu") || strstr(text,"LOCK")) label="LOCK";
            else if (strstr(text,"schlupf") || strstr(text,"geregelt") || strstr(text,"SLIP")) label="SLIP";
            else if (strstr(text,"geoeffnet") || strstr(text,"offen") || strstr(text,"OPEN")) label="OPEN";
            snprintf(u.egsLockup,sizeof(u.egsLockup),"%.6s",label);
        }
        u.readings.seen[key]=nowMs();
    }
}

// Each foreground pressure sample also refreshes one secondary value.
// Keep the two existing direct gearbox requests separate from the DDE list.
static void pollBoostView(int s,UdsData& u) {
    using namespace power;
    ds_dpf::BoostClock& clock=u.burst;
    Cache& c=u.readings;
    clock.started=nowMs();
    // Always include the absolute intake pressure. Update the ambient
    // reference on entry if needed, and regularly during longer sessions.
    const bool grid=u.view==ds_dpf::GRID;
    unsigned companion=RAIL;
    bool staleBaro=!c.fresh(BARO,clock.started) || clock.started-c.seen[BARO]>=25000;
    if (staleBaro && clock.tick%5==0) companion=BARO;
    else if (grid && clock.tick%5==2) {
        static const unsigned diesel[]={RPM,BAT,TEMP,SOOT,RPM,MODE,COOLANT,OIL};
        static const unsigned petrol[]={RPM,AIR_TEMP,BAT,RPM,COOLANT,OIL};
        companion=c.engine->family==1?diesel[clock.slow++%8]:petrol[clock.slow++%6];
    } else if (!grid && clock.tick%8==3) {
        companion=RPM;
    } else if (!grid && clock.tick%25==7) {
        static const unsigned slowItems[]={COOLANT,OIL,AIR_TEMP};
        companion=slowItems[clock.slow++%3];
    }
    if (!c.field(companion)) companion=RAIL;
    // Reuse only a just-confirmed intake/rail pair on the same live MOST
    // stream. No list is carried across transport, focus or layout changes.
    // Re-prime periodically. A failed repeat falls back to fresh definitions.
    bool pair=s<0 && companion==RAIL && c.indirect(INTAKE) && c.indirect(RAIL);
    bool repeat=pair && clock.canRepeat(clock.started);
    bool ok=readGroup(s,u,INTAKE,companion,repeat);
    if (repeat && !ok) clock.noRepeat=true;
    if (pair && ok) {
        clock.ready=true;
        clock.lastReply=c.seen[INTAKE];
        clock.repeat=repeat?clock.repeat+1:0;
    } else clock.invalidate();
}

static void boostAux(int s,UdsData& u) {
    using namespace power;
    ds_dpf::BoostClock& clock=u.burst;
    const long long now=nowMs();
    if (now<clock.auxDue || g_stop) return;
    if (clock.due-now<100 && now-clock.auxDue<1200) return;
    // Only direct reads here. Never redefine the active measurement list.
    unsigned k=clock.aux++%8;
    if (!(k&1)) pollGearText(s,u,true);
    else if ((k==1 || k==5) && u.view==ds_dpf::GRID) readValue(s,u,SOC,400);
    else readValue(s,u,GBOX,350);
    clock.auxDue=now+750;
}

static ds_dpf::View pageRequest(long long now) {
    FILE* f=fopen(ds_dpf::kPage,"r");
    if (!f) return ds_dpf::NORMAL;
    long long stamp=0;
    int mode=0;
    int parsed=fscanf(f,"%lld %d",&stamp,&mode);
    fclose(f);
    if (parsed<1 || !ds_dpf::live(stamp,now)) return ds_dpf::NORMAL;
    if (parsed==1) return ds_dpf::DPF;
    return mode>=ds_dpf::DPF && mode<=ds_dpf::XRAY?(ds_dpf::View)mode:ds_dpf::NORMAL;
}

static bool pollDpfView(int s,UdsData& u,ds_dpf::Clock& clock) {
    using namespace power;
    static const unsigned companions[]={SOOT,LOAD_G,ASH,DIST,COOLANT,OIL};
    switch (clock.job()) {
    case ds_dpf::PRESSURE_TEMP:
        readGroup(s,u,DIFF,TEMP);
        break;
    case ds_dpf::PRESSURE_AUX:
        readGroup(s,u,DIFF,companions[clock.companion++%(sizeof(companions)/sizeof(companions[0]))]);
        break;
    case ds_dpf::AUX:
        if ((clock.other++%3)!=0) return true;
        readValue(s,u,GBOX,400);
        break;
    case ds_dpf::IDLE:
        break;
    }
    return false;
}

static dpf_service::Status g_filter;
static long long g_lastSubmission=0;
struct FilterLink {
    int socket;
    long long time() const { return nowMs(); }
    unsigned identity() const { return readIdentity(socket,HSFZ_ECU_DDE); }
    int guard(long long id) const {
        const long long now=nowMs();
        if (g_stop || !ds_regen::fresh(id,now) || pageRequest(now)!=ds_dpf::DPF ||
            access(ds_clear::kReq,F_OK)==0 || access(kCmdFile,F_OK)==0) return ds_regen::STALE;
        CdsData live={};
        if (!readCds(live) || !live.haveSpeed || live.speedStamp<=0 || live.speedStamp>now)
            return ds_regen::STALE;
        if (live.speedKmh!=0) return ds_regen::NOT_PARKED;
        // CDS may only emit changes. A second, live DDE speed and fuel
        // measurement is required even if the last CDS event is old.
        if (live.tankStamp>0 && live.tankStamp<=now && now-live.tankStamp<10000 &&
            live.tankL>=0 && live.tankL<10) return ds_regen::LOW_FUEL;
        return ds_regen::NONE;
    }
    int call(unsigned char* q,int len,unsigned char* out,int cap) {
        if (g_stop || len<=0) return -1;
        const int timeout=q[0]==0x2e?1600:550;
        return socket<0 ? g_mostUds.txrx(HSFZ_ECU_DDE,q,len,out,cap,timeout) :
               hsfz_uds_request(socket,HSFZ_ECU_DDE,q,len,out,cap,timeout);
    }
    bool waitForUpdate(long long id) const {
        const long long until=nowMs()+3000;
        while (nowMs()<until) {
            if (guard(id)!=ds_regen::NONE) return false;
            usleep(100000);
        }
        return guard(id)==ds_regen::NONE;
    }
};

static void handleFilterRequest(UdsData& u) {
    long long id=0;
    if (!ds_regen::take(id)) return;
    u.burst.invalidate();
    FilterLink io={-1};
    int result=io.guard(id);
    if (!result && (!dpf_service::kind(u.sgbd) || u.view!=ds_dpf::DPF)) result=ds_regen::UNSUPPORTED;
    if (!result && g_lastSubmission && nowMs()-g_lastSubmission<60000) result=ds_regen::UNAVAILABLE;
    if (!result && !g_mostUds.ready()) {
        // Use the same previously identified gateway. No fallback or
        // automatic retry once the service action has started.
        char err[64];
        if (u.zgwIp[0]) io.socket=hsfz_connect(u.zgwIp,HSFZ_PORT,700,err,sizeof(err));
        if (io.socket<0) result=ds_regen::UNAVAILABLE;
    }
    if (!result && !ds_regen::reply(id,ds_regen::QUEUED)) result=ds_regen::UNAVAILABLE;
    if (!result) {
        bool sent=false;
        result=dpf_service::execute(io,u.sgbd,id,g_filter,sent);
        if (sent) {
            g_lastSubmission=nowMs();
            // Acknowledgement does not establish that the ECU is regenerating.
            g_filter.at=0;
            dpf_service::measure(io,dpf_service::kind(u.sgbd),g_filter);
        }
    }
    if (io.socket>=0) close(io.socket);
    ds_regen::reply(id,result);
}

static ds_service::Snapshot g_svcState;
static bool g_svcInit = false;

static int svcTxRx(int sock, unsigned char ecu, const unsigned char* req, int reqLen,
                   unsigned char* resp, int respCap, int timeoutMs) {
    if (g_stop || reqLen <= 0) return -1;
    if (sock < 0) return g_mostUds.txrx(ecu, req, reqLen, resp, respCap, timeoutMs);
    return hsfz_uds_request(sock, ecu, req, reqLen, resp, respCap, timeoutMs);
}

static void svcReadStatus(int sock, ds_service::Snapshot& st) {
    unsigned char resp[64];
    // 1. ZF 8HP Clutch Adaptation Pressures (22 41 3A -> 5x int16 BE mbar) & Rapid Fill Times (22 41 40 -> 5x int16 BE ms)
    unsigned char qKpf[3] = {0x22, 0x41, 0x3A};
    unsigned char qKsf[3] = {0x22, 0x41, 0x40};
    int r1 = svcTxRx(sock, ds_service::kEcuEgs, qKpf, 3, resp, sizeof(resp), 600);
    bool gotKpf = (r1 >= 13 && resp[0] == 0x62 && resp[1] == 0x41 && resp[2] == 0x3A);
    if (gotKpf) {
        for (int i = 0; i < 5; ++i) {
            short v = (short)(((unsigned)resp[3 + i * 2] << 8) | (unsigned)resp[4 + i * 2]);
            st.mbar[i] = (int)v;
        }
    }
    int r2 = svcTxRx(sock, ds_service::kEcuEgs, qKsf, 3, resp, sizeof(resp), 600);
    bool gotKsf = (r2 >= 13 && resp[0] == 0x62 && resp[1] == 0x41 && resp[2] == 0x40);
    if (gotKsf) {
        for (int i = 0; i < 5; ++i) {
            short v = (short)(((unsigned)resp[3 + i * 2] << 8) | (unsigned)resp[4 + i * 2]);
            st.ms[i] = (int)v;
        }
    }
    if (gotKpf || gotKsf) st.hasEgs = true;

    // 2. EMF Parking Brake Workshop Mode Status (22 D8 0F -> 62 D8 0F <0|1>)
    unsigned char qEmf[3] = {0x22, 0xD8, 0x0F};
    int r3 = svcTxRx(sock, ds_service::kEcuEmf, qEmf, 3, resp, sizeof(resp), 500);
    if (r3 >= 4 && resp[0] == 0x62 && resp[1] == 0xD8 && resp[2] == 0x0F) {
        st.emfMode = (resp[3] != 0) ? 1 : 0;
    } else if (r3 < 0) {
        st.emfMode = -1;
    }

    // 3. EHC (0x29, F11/F07/F15 Rear Air Suspension): heights RL/RR (mm) + controller mode
    unsigned char qEhc[3] = {0x22, 0xDB, 0x6D};
    int r4 = svcTxRx(sock, ds_service::kEcuEhc, qEhc, 3, resp, sizeof(resp), 450);
    if (r4 >= 6 && resp[0] == 0x62 && resp[1] == 0xDB && resp[2] == 0x6D) {
        st.hasEhc = true;
        if (r4 >= 9) {
            st.ehcRlMm = (int)(short)(((unsigned)resp[3] << 8) | resp[4]);
            st.ehcRrMm = (int)(short)(((unsigned)resp[7] << 8) | resp[8]);
        } else {
            st.ehcRlMm = (int)(signed char)resp[3];
            st.ehcRrMm = (int)(signed char)resp[5];
        }
        unsigned char qEhcMode[3] = {0x22, 0xDB, 0x6B};
        int r5 = svcTxRx(sock, ds_service::kEcuEhc, qEhcMode, 3, resp, sizeof(resp), 400);
        if (r5 >= 4 && resp[0] == 0x62 && resp[1] == 0xDB && resp[2] == 0x6B) st.ehcMode = resp[3];
    }

    // 4. DPF Regeneration Blocker Status (DDE 0x12, DID 0x44C2 via temporary list on DDE7)
    unsigned char dpfBuf[16];
    if (udsReadDidList(sock, ds_service::kEcuDde, 0x44C2, 1, dpfBuf, sizeof(dpfBuf), 400) >= 1) {
        st.dpfLock = dpfBuf[0];
    }
}

static bool svcExecAction(int sock, const char* act, ds_service::Snapshot& st) {
    unsigned char resp[64];
    unsigned char ext[2] = {0x10, 0x03};

    if (strcmp(act, "refresh") == 0) {
        svcReadStatus(sock, st);
        snprintf(st.lastMsg, sizeof(st.lastMsg),
                 st.hasEgs ? "ZF 8HP & EMF status updated" : "EMF status updated (no ZF 8HP EGS response)");
        return st.hasEgs || st.emfMode >= 0;
    }

    if (strcmp(act, "emf_on") == 0) {
        (void)svcTxRx(sock, ds_service::kEcuEmf, ext, 2, resp, sizeof(resp), 600);
        unsigned char modeOn[4] = {0x2E, 0xD8, 0x0F, 0x01};
        int r1 = svcTxRx(sock, ds_service::kEcuEmf, modeOn, 4, resp, sizeof(resp), 1200);
        if (r1 < 1) { snprintf(st.lastMsg, sizeof(st.lastMsg), "No response from EMF (0x2A) - manual handbrake?"); return false; }
        if (resp[0] == 0x7F && r1 >= 3) { snprintf(st.lastMsg, sizeof(st.lastMsg), "EMF Workshop ON: %s", ds_service::nrcText(resp[2])); return false; }
        if (resp[0] != 0x6E) { snprintf(st.lastMsg, sizeof(st.lastMsg), "EMF Workshop ON unexpected 0x%02X", resp[0]); return false; }
        // Move calipers to Montage (assembly / pad-change) position: 31 01 A8 03 02
        unsigned char moveCmd[5] = {0x31, 0x01, 0xA8, 0x03, 0x02};
        int r2 = svcTxRx(sock, ds_service::kEcuEmf, moveCmd, 5, resp, sizeof(resp), 2500);
        svcReadStatus(sock, st);
        if (r2 >= 1 && resp[0] == 0x71) {
            snprintf(st.lastMsg, sizeof(st.lastMsg), "EMF Workshop ON - calipers moving to pad-change position!");
            return true;
        }
        if (r2 >= 3 && resp[0] == 0x7F) {
            snprintf(st.lastMsg, sizeof(st.lastMsg), "EMF mode set, retract: %s", ds_service::nrcText(resp[2]));
            return false;
        }
        snprintf(st.lastMsg, sizeof(st.lastMsg), "EMF Workshop Mode enabled (retract status pending)");
        return true;
    }

    if (strcmp(act, "emf_off") == 0) {
        (void)svcTxRx(sock, ds_service::kEcuEmf, ext, 2, resp, sizeof(resp), 600);
        unsigned char modeOff[4] = {0x2E, 0xD8, 0x0F, 0x00};
        int r1 = svcTxRx(sock, ds_service::kEcuEmf, modeOff, 4, resp, sizeof(resp), 1200);
        svcReadStatus(sock, st);
        if (r1 >= 1 && resp[0] == 0x6E) {
            snprintf(st.lastMsg, sizeof(st.lastMsg), "EMF Workshop OFF - pull parking brake switch once to calibrate");
            return true;
        }
        if (r1 >= 3 && resp[0] == 0x7F) { snprintf(st.lastMsg, sizeof(st.lastMsg), "EMF Workshop OFF: %s", ds_service::nrcText(resp[2])); return false; }
        snprintf(st.lastMsg, sizeof(st.lastMsg), "No response from EMF (0x2A)");
        return false;
    }

    if (strcmp(act, "batt_reg") == 0) {
        (void)svcTxRx(sock, ds_service::kEcuDde, ext, 2, resp, sizeof(resp), 600);
        unsigned char battCmd[7] = {0x31, 0x01, 0xF0, 0x30, 0x00, 0x10, 0x00};
        int r = svcTxRx(sock, ds_service::kEcuDde, battCmd, 7, resp, sizeof(resp), 2000);
        if (r >= 1 && resp[0] == 0x71) {
            snprintf(st.lastMsg, sizeof(st.lastMsg), "Battery replacement registered in DDE/DME (0x12)!");
            return true;
        }
        if (r >= 3 && resp[0] == 0x7F) { snprintf(st.lastMsg, sizeof(st.lastMsg), "Battery reg: %s", ds_service::nrcText(resp[2])); return false; }
        snprintf(st.lastMsg, sizeof(st.lastMsg), "No response from DDE/DME (0x12)");
        return false;
    }

    // CBS Reset on KOMBI (0x60): 2E 10 01 <id> 00 64 1F 80 00 0F FF 0F 3F FF 00
    unsigned char cbsId = 0;
    const char* cbsName = NULL;
    if (strcmp(act, "cbs_oil") == 0)                                     { cbsId = 0x01; cbsName = "Engine Oil"; }
    else if (strcmp(act, "cbs_front") == 0 || strcmp(act, "cbs_fbrake") == 0) { cbsId = 0x02; cbsName = "Front Brakes"; }
    else if (strcmp(act, "cbs_rear") == 0  || strcmp(act, "cbs_rbrake") == 0) { cbsId = 0x06; cbsName = "Rear Brakes"; }
    else if (strcmp(act, "cbs_fluid") == 0)                              { cbsId = 0x03; cbsName = "Brake Fluid"; }
    else if (strcmp(act, "cbs_check") == 0)                              { cbsId = 0x11; cbsName = "Vehicle Check"; }
    if (cbsId) {
        (void)svcTxRx(sock, ds_service::kEcuKombi, ext, 2, resp, sizeof(resp), 600);
        unsigned char cbsCmd[15] = {0x2E, 0x10, 0x01, cbsId, 0x00, 0x64, 0x1F, 0x80, 0x00, 0x0F, 0xFF, 0x0F, 0x3F, 0xFF, 0x00};
        int r = svcTxRx(sock, ds_service::kEcuKombi, cbsCmd, 15, resp, sizeof(resp), 2000);
        if (r >= 1 && resp[0] == 0x6E) {
            snprintf(st.lastMsg, sizeof(st.lastMsg), "CBS %s reset to 100%% (KOMBI 0x60)!", cbsName);
            return true;
        }
        if (r >= 3 && resp[0] == 0x7F) { snprintf(st.lastMsg, sizeof(st.lastMsg), "CBS %s: %s", cbsName, ds_service::nrcText(resp[2])); return false; }
        snprintf(st.lastMsg, sizeof(st.lastMsg), "No response from KOMBI (0x60)");
        return false;
    }

    // FRM3 (0x72) Headlight TMS Module Initialization (pre-LCI F10/F11/F01/F07/F25, frm3.prg):
    //   LED teach-in (2F FD B0) + LWR vertical ref run (2F FD 83 03) + AHL swivel ref run (2F FD 84 03 00)
    if (strcmp(act, "frm_tms_l") == 0 || strcmp(act, "frm_tms_r") == 0) {
        const unsigned char side = (act[8] == 'r') ? 0x02 : 0x01;
        const char* sName = (side == 0x02) ? "Right" : "Left";
        (void)svcTxRx(sock, ds_service::kEcuFrm, ext, 2, resp, sizeof(resp), 600);
        unsigned char ledInit[10] = {0x31, 0x01, 0x10, 0x09, side, 0x00, 0x03, 0x2F, 0xFD, 0xB0};
        int r1 = svcTxRx(sock, ds_service::kEcuFrm, ledInit, 10, resp, sizeof(resp), 2000);
        if (r1 >= 3 && resp[0] == 0x7F) {
            snprintf(st.lastMsg, sizeof(st.lastMsg), "FRM3 TMS %s init: %s", sName, ds_service::nrcText(resp[2]));
            return false;
        }
        if (r1 < 3 || resp[0] != 0x71) {
            snprintf(st.lastMsg, sizeof(st.lastMsg), "FRM3 (0x72) did not respond (pre-LCI FRM3 only)");
            return false;
        }
        unsigned char lwrRef[11] = {0x31, 0x01, 0x10, 0x09, side, 0x00, 0x04, 0x2F, 0xFD, 0x83, 0x03};
        (void)svcTxRx(sock, ds_service::kEcuFrm, lwrRef, 11, resp, sizeof(resp), 2000);
        unsigned char ahlRef[12] = {0x31, 0x01, 0x10, 0x09, side, 0x00, 0x05, 0x2F, 0xFD, 0x84, 0x03, 0x00};
        (void)svcTxRx(sock, ds_service::kEcuFrm, ahlRef, 12, resp, sizeof(resp), 2000);
        snprintf(st.lastMsg, sizeof(st.lastMsg), "FRM3 TMS %s initialized (LED teach-in + LWR/AHL ref run)!", sName);
        return true;
    }

    if (strcmp(act, "frm_tms_reset") == 0) {
        (void)svcTxRx(sock, ds_service::kEcuFrm, ext, 2, resp, sizeof(resp), 600);
        unsigned char rstL[9] = {0x31, 0x01, 0x10, 0x09, 0x01, 0x00, 0x02, 0x11, 0x03};
        unsigned char rstR[9] = {0x31, 0x01, 0x10, 0x09, 0x02, 0x00, 0x02, 0x11, 0x03};
        int r1 = svcTxRx(sock, ds_service::kEcuFrm, rstL, 9, resp, sizeof(resp), 1200);
        int r2 = svcTxRx(sock, ds_service::kEcuFrm, rstR, 9, resp, sizeof(resp), 1200);
        if ((r1 >= 3 && resp[0] == 0x71) || (r2 >= 3 && resp[0] == 0x71)) {
            snprintf(st.lastMsg, sizeof(st.lastMsg), "FRM3 Headlight TMS Reset (L+R) sent!");
            return true;
        }
        snprintf(st.lastMsg, sizeof(st.lastMsg), "FRM3 TMS Reset: FRM3 (0x72) did not respond");
        return false;
    }

    // Power Window Initialization (FH_EINLERNEN):
    //   FRM3 (0x72, F10/F11/F01/F25): 31 01 A1 79 <el>
    //   FEM  (0x40, F30/F31/F20/F32): 31 01 A1 7B <el> 02 (with pinch protection)
    //   <el>: 0x40 = All 4, 0x21 = Front L+R, 0x22 = Rear L+R
    if (strcmp(act, "win_init_all") == 0 || strcmp(act, "win_init_front") == 0 || strcmp(act, "win_init_rear") == 0) {
        const unsigned char el = strcmp(act, "win_init_front") == 0 ? 0x21
                               : strcmp(act, "win_init_rear") == 0  ? 0x22 : 0x40;
        const char* wName = (el == 0x21) ? "Front" : (el == 0x22) ? "Rear" : "All 4";
        (void)svcTxRx(sock, ds_service::kEcuFrm, ext, 2, resp, sizeof(resp), 500);
        unsigned char frmCmd[5] = {0x31, 0x01, 0xA1, 0x79, el};
        int r1 = svcTxRx(sock, ds_service::kEcuFrm, frmCmd, 5, resp, sizeof(resp), 2000);
        if (r1 >= 3 && resp[0] == 0x71) {
            snprintf(st.lastMsg, sizeof(st.lastMsg), "FRM3 Window Init started (%s windows)!", wName);
            return true;
        }
        if (r1 >= 3 && resp[0] == 0x7F) {
            snprintf(st.lastMsg, sizeof(st.lastMsg), "FRM3 Window Init: %s", ds_service::nrcText(resp[2]));
            return false;
        }
        (void)svcTxRx(sock, ds_service::kEcuFem, ext, 2, resp, sizeof(resp), 500);
        unsigned char femCmd[6] = {0x31, 0x01, 0xA1, 0x7B, el, 0x02};
        int r2 = svcTxRx(sock, ds_service::kEcuFem, femCmd, 6, resp, sizeof(resp), 2000);
        if (r2 >= 3 && resp[0] == 0x71) {
            snprintf(st.lastMsg, sizeof(st.lastMsg), "FEM Window Init started (%s windows)!", wName);
            return true;
        }
        if (r2 >= 3 && resp[0] == 0x7F) {
            snprintf(st.lastMsg, sizeof(st.lastMsg), "FEM Window Init: %s", ds_service::nrcText(resp[2]));
            return false;
        }
        snprintf(st.lastMsg, sizeof(st.lastMsg), "Window Init: neither FRM3 (0x72) nor FEM (0x40) responded");
        return false;
    }

    // Diesel Fuel System Bleed (EKP Fuel Pump Actuation, DDE 0x12, d72n47a0.prg: 0x60FF EKPFPC 80% / 0x60D8 KPC)
    if (strcmp(act, "fuel_bleed_on") == 0) {
        (void)svcTxRx(sock, ds_service::kEcuDde, ext, 2, resp, sizeof(resp), 600);
        unsigned char fpcOn[6] = {0x2F, 0x60, 0xFF, 0x03, 0x1F, 0x40}; // 80.00% duty
        int r1 = svcTxRx(sock, ds_service::kEcuDde, fpcOn, 6, resp, sizeof(resp), 1500);
        if (r1 >= 3 && resp[0] == 0x6F) {
            snprintf(st.lastMsg, sizeof(st.lastMsg), "Fuel Pump (EKP) Bleed STARTED (80%%)! Tap Stop when done.");
            return true;
        }
        unsigned char kpcOn[6] = {0x2F, 0x60, 0xD8, 0x03, 0x2E, 0xE0}; // 120.00 L/h CAN EKP
        int r2 = svcTxRx(sock, ds_service::kEcuDde, kpcOn, 6, resp, sizeof(resp), 1500);
        if (r2 >= 3 && resp[0] == 0x6F) {
            snprintf(st.lastMsg, sizeof(st.lastMsg), "Fuel Pump (KPC) Bleed STARTED! Tap Stop when done.");
            return true;
        }
        if (r1 >= 3 && resp[0] == 0x7F) { snprintf(st.lastMsg, sizeof(st.lastMsg), "Fuel Bleed: %s", ds_service::nrcText(resp[2])); return false; }
        snprintf(st.lastMsg, sizeof(st.lastMsg), "Fuel Bleed: DDE (0x12) rejected or did not respond");
        return false;
    }

    if (strcmp(act, "fuel_bleed_off") == 0) {
        (void)svcTxRx(sock, ds_service::kEcuDde, ext, 2, resp, sizeof(resp), 600);
        unsigned char fpcOff[4] = {0x2F, 0x60, 0xFF, 0x00};
        unsigned char kpcOff[4] = {0x2F, 0x60, 0xD8, 0x00};
        int r1 = svcTxRx(sock, ds_service::kEcuDde, fpcOff, 4, resp, sizeof(resp), 1200);
        int r2 = svcTxRx(sock, ds_service::kEcuDde, kpcOff, 4, resp, sizeof(resp), 1200);
        if ((r1 >= 3 && resp[0] == 0x6F) || (r2 >= 3 && resp[0] == 0x6F)) {
            snprintf(st.lastMsg, sizeof(st.lastMsg), "Fuel Pump (EKP) Bleed STOPPED (normal ECU control).");
            return true;
        }
        snprintf(st.lastMsg, sizeof(st.lastMsg), "Fuel Bleed Stop sent to DDE (0x12).");
        return true;
    }

    // EHC (0x29, F11/F07/F15 Air Suspension) Low-Tolerance / Service Level Mode (ehc_01.prg: 0xAB79)
    if (strcmp(act, "ehc_lowtol_on") == 0 || strcmp(act, "ehc_lowtol_off") == 0) {
        const unsigned char on = (act[11] == 'n') ? 0x01 : 0x00;
        (void)svcTxRx(sock, ds_service::kEcuEhc, ext, 2, resp, sizeof(resp), 600);
        unsigned char cmd[5] = {0x31, 0x01, 0xAB, 0x79, on};
        int r = svcTxRx(sock, ds_service::kEcuEhc, cmd, 5, resp, sizeof(resp), 1500);
        svcReadStatus(sock, st);
        if (r >= 3 && resp[0] == 0x71) {
            snprintf(st.lastMsg, sizeof(st.lastMsg), "EHC Air Suspension Low-Tol Mode %s (RL:%dmm RR:%dmm)!",
                     on ? "ON" : "OFF", st.ehcRlMm, st.ehcRrMm);
            return true;
        }
        if (r >= 3 && resp[0] == 0x7F) { snprintf(st.lastMsg, sizeof(st.lastMsg), "EHC Mode: %s", ds_service::nrcText(resp[2])); return false; }
        snprintf(st.lastMsg, sizeof(st.lastMsg), "EHC (0x29) did not respond (rear air suspension only)");
        return false;
    }

    // Sunroof / Panorama Roof Init (FZD 0x56, fzd_20.prg: 31 01 A1 7C <0xB0 SHD+ESH | 0xA1 SHD> 02)
    if (strcmp(act, "shd_init") == 0) {
        (void)svcTxRx(sock, ds_service::kEcuFzd, ext, 2, resp, sizeof(resp), 600);
        unsigned char cmdBoth[6] = {0x31, 0x01, 0xA1, 0x7C, 0xB0, 0x02};
        int r1 = svcTxRx(sock, ds_service::kEcuFzd, cmdBoth, 6, resp, sizeof(resp), 2000);
        if (r1 >= 3 && resp[0] == 0x71) {
            snprintf(st.lastMsg, sizeof(st.lastMsg), "Sunroof + Shade Init started (FZD 0x56)!");
            return true;
        }
        unsigned char cmdShd[6] = {0x31, 0x01, 0xA1, 0x7C, 0xA1, 0x02};
        int r2 = svcTxRx(sock, ds_service::kEcuFzd, cmdShd, 6, resp, sizeof(resp), 2000);
        if (r2 >= 3 && resp[0] == 0x71) {
            snprintf(st.lastMsg, sizeof(st.lastMsg), "Sunroof Init started (FZD 0x56)!");
            return true;
        }
        if (r2 >= 3 && resp[0] == 0x7F) { snprintf(st.lastMsg, sizeof(st.lastMsg), "Sunroof Init: %s", ds_service::nrcText(resp[2])); return false; }
        snprintf(st.lastMsg, sizeof(st.lastMsg), "FZD (0x56) did not respond (no sunroof?)");
        return false;
    }

    // Climate Flaps Auto-Addressing (IHKA 0x78, ihka01.prg: 2F D9 81 03)
    if (strcmp(act, "ihka_flaps") == 0) {
        (void)svcTxRx(sock, ds_service::kEcuIhka, ext, 2, resp, sizeof(resp), 600);
        unsigned char cmd[4] = {0x2F, 0xD9, 0x81, 0x03};
        int r = svcTxRx(sock, ds_service::kEcuIhka, cmd, 4, resp, sizeof(resp), 2500);
        if (r >= 3 && resp[0] == 0x6F) {
            snprintf(st.lastMsg, sizeof(st.lastMsg), "IHKA Climate Flaps Auto-Addressing started (0x78)!");
            return true;
        }
        if (r >= 3 && resp[0] == 0x7F) { snprintf(st.lastMsg, sizeof(st.lastMsg), "IHKA Flaps: %s", ds_service::nrcText(resp[2])); return false; }
        snprintf(st.lastMsg, sizeof(st.lastMsg), "IHKA (0x78) did not respond");
        return false;
    }

    // Steering Angle Sensor Calibration (ICM 0x1C, icm_25.prg: 31 01 A0 8D 00 00 = 0.00 deg)
    if (strcmp(act, "lws_cal") == 0) {
        (void)svcTxRx(sock, ds_service::kEcuIcm, ext, 2, resp, sizeof(resp), 600);
        unsigned char cmd[6] = {0x31, 0x01, 0xA0, 0x8D, 0x00, 0x00};
        int r = svcTxRx(sock, ds_service::kEcuIcm, cmd, 6, resp, sizeof(resp), 2000);
        if (r >= 3 && resp[0] == 0x71) {
            snprintf(st.lastMsg, sizeof(st.lastMsg), "Steering Angle Sensor calibrated to 0.0 deg (ICM 0x1C)!");
            return true;
        }
        if (r >= 3 && resp[0] == 0x7F) { snprintf(st.lastMsg, sizeof(st.lastMsg), "LWS Cal: %s", ds_service::nrcText(resp[2])); return false; }
        snprintf(st.lastMsg, sizeof(st.lastMsg), "ICM (0x1C) did not respond");
        return false;
    }

    snprintf(st.lastMsg, sizeof(st.lastMsg), "Unknown service action: %s", act);
    return false;
}

static void handleServiceRequest(UdsData& u, const char* directAction = NULL) {
    if (!g_svcInit) { ds_service::initSnapshot(g_svcState); g_svcInit = true; }
    long long id = nowMs();
    char act[48] = "";
    if (directAction && directAction[0]) {
        snprintf(act, sizeof(act), "%s", directAction);
    } else if (!ds_service::takeReq(id, act, sizeof(act))) {
        return;
    }
    int cap = 0, soh = 0, prevSoc = 0;
    u.readings.history(nowMs(), cap, soh, prevSoc);
    if (cap > 0) g_svcState.battCapAh = cap;
    if (soh > 0) g_svcState.battSohPct = soh;
    u.burst.invalidate();
    g_svcState.lastId = id;
    snprintf(g_svcState.lastAction, sizeof(g_svcState.lastAction), "%s", act);

    // Hard safety interlock: every non-read service command requires vehicle stopped (0 km/h)
    if (strcmp(act, "refresh") != 0) {
        CdsData latest = {};
        readCds(latest);
        if (latest.haveSpeed && latest.speedKmh > 0.5) {
            g_svcState.lastOk = 0;
            snprintf(g_svcState.lastMsg, sizeof(g_svcState.lastMsg), "Refused: vehicle moving (%.0f km/h) - stop car first!", latest.speedKmh);
            ds_service::writeSnapshot(g_svcState);
            return;
        }
    }

    int sock = -1;
    if (!g_mostUds.ready()) {
        char err[64];
        if (u.zgwIp[0]) sock = hsfz_connect(u.zgwIp, HSFZ_PORT, 700, err, sizeof(err));
        if (sock < 0) {
            char disc[32] = "";
            if (hsfz_discover_zgw(disc, sizeof(disc), 500)) {
                sock = hsfz_connect(disc, HSFZ_PORT, 700, err, sizeof(err));
                if (sock >= 0) snprintf(u.zgwIp, sizeof(u.zgwIp), "%s", disc);
            }
        }
        if (sock < 0) {
            g_svcState.lastOk = 0;
            snprintf(g_svcState.lastMsg, sizeof(g_svcState.lastMsg), "UDS bus unavailable (no MOST / ZGW)");
            ds_service::writeSnapshot(g_svcState);
            return;
        }
    }

    const bool ok = svcExecAction(sock, act, g_svcState);
    if (sock >= 0) close(sock);
    g_svcState.lastOk = ok ? 1 : 0;
    ds_service::writeSnapshot(g_svcState);
}

static xdrive::Monitor g_drive;
struct XDriveLink {
    int socket;
    long long time() const { return nowMs(); }
    unsigned identity() const { return readIdentity(socket,xdrive::ADDRESS); }
    int read(unsigned did,unsigned char* out,unsigned cap) const {
        if (g_stop) return -1;
        if (socket>=0) return hsfz_read_did(socket,xdrive::ADDRESS,did,out,cap,220);
        usleep(15000);
        return g_mostUds.readDid(xdrive::ADDRESS,did,out,cap,220);
    }
};

static bool xrayActive(const UdsData& u) {
    return u.view==ds_dpf::XRAY && g_drive.supported();
}

// Publish transfer torque before servicing the other visible instruments.
// Refresh these in small groups so a full injector sweep cannot block X-Ray.
static void xrayAux(int s,UdsData& u) {
    using namespace power;
    const bool diesel=u.readings.engine && u.readings.engine->family==1;
    switch (u.phase) {
    case 0: readGroup(s,u,INTAKE,BARO); break;
    case 1: if (diesel) readGroup(s,u,SOOT,TEMP);
            else readGroup(s,u,RPM,AIR_TEMP);
            break;
    case 2: readGroup(s,u,COOLANT,OIL); break;
    case 3: readValue(s,u,BAT,300); readValue(s,u,SOC,350); break;
    case 4: readValue(s,u,INTAKE,300); pollGearText(s,u,true); break;
    case 5: readValue(s,u,GBOX,300); readValue(s,u,RPM,300); break;
    case 6: if (diesel) readGroup(s,u,MODE,AIR_TEMP);
            else readValue(s,u,AIR_TEMP,300);
            break;
    case 7: if (!u.readings.fresh(HISTORY,nowMs())) readValue(s,u,HISTORY,350);
            else pollGearText(s,u,true);
            break;
    }
    u.phase=(u.phase+1)%8;
}

static void pollUds(UdsData& u,ds_dpf::Clock* view,bool extra=false) {
    const bool statusSlot=view && view->statusSlot();
    if (view && view->job()==ds_dpf::IDLE && !statusSlot) return;
    char err[64];
    bool useMost = g_mostUds.ready();
    int s = -1;
    if (!useMost) {
        int cap = 0, soh = 0, prevSoc = 0;
    u.readings.history(nowMs(), cap, soh, prevSoc);
    if (cap > 0) g_svcState.battCapAh = cap;
    if (soh > 0) g_svcState.battSohPct = soh;
    u.burst.invalidate();
        if (u.zgwIp[0]) s = hsfz_connect(u.zgwIp, HSFZ_PORT, 800, err, sizeof(err));
        if (s < 0) {
            char disc[32] = "";
            if (hsfz_discover_zgw(disc, sizeof(disc), 600)) {
                s = hsfz_connect(disc, HSFZ_PORT, 800, err, sizeof(err));
                if (s >= 0) snprintf(u.zgwIp, sizeof(u.zgwIp), "%s", disc);
            }
        }
        if (s < 0) {
            u.zgwIp[0] = '\0';
            u.connected = false;
            if (u.view==ds_dpf::XRAY && !extra) g_drive.leave();
            // A failed gateway connection is not a new sample. Expire
            // each measurement at its existing deadline independently.
            u.readings.exportValues(u,nowMs());
            return;
        }
    }

    if (!extra && !view && !g_liveBoost && (!u.sgbd || !u.gearId || (u.secondPossible && !u.secondId)))
        identifyPowertrain(s,u,nowMs());
    XDriveLink driveLink={s};
    if (g_liveBoost) {
        if (extra) boostAux(s,u);
        else pollBoostView(s,u);
    } else if (statusSlot) {
        FilterLink io={s};
        if (dpf_service::measure(io,dpf_service::kind(u.sgbd),g_filter)) {
            u.readings.val[power::MODE]=g_filter.mode;
            u.readings.seen[power::MODE]=g_filter.at;
        }
    } else if (view) {
        if (pollDpfView(s,u,*view)) pollGearText(s,u,true);
    } else if (u.view==ds_dpf::XRAY && (extra || g_drive.poll(driveLink))) {
        if (extra) xrayAux(s,u);
    } else {
        pollPowertrain(s,u);
        pollGearText(s,u,false);
    }
    if (s>=0) close(s);
    u.readings.exportValues(u,nowMs());
    u.connected=u.valid!=0 || u.injMask!=0;
}

static const char* const kFaultsFile = "/fs/ram3/nbt-ds-faults.txt";
static const char* const kFaultsTmp  = "/fs/ram3/nbt-ds-faults.tmp";
static const char* const kClearFile  = "/fs/ram3/nbt-ds-clear.txt";

struct EcuFaultRec {
    unsigned char addr;
    char tag[10];
    char name[28];
    bool responded;
    unsigned int sgbd;
    int count;
    unsigned int codes[32];
    unsigned char status[32];
};

static void writeFaultsFile(int state, int done, int total, const EcuFaultRec* recs, int nRecs) {
    FILE* f = fopen(kFaultsTmp, "w");
    if (!f) return;
    int found = 0, faulty = 0, totalDtcs = 0;
    for (int i = 0; i < nRecs; ++i) {
        if (!recs[i].responded) continue;
        ++found;
        if (recs[i].count > 0) { ++faulty; totalDtcs += recs[i].count; }
    }
    fprintf(f, "SCAN %d %d %d %d %d %d\n", state, done, total, found, faulty, totalDtcs);
    /* Write faulty modules first, then OK modules */
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < nRecs; ++i) {
            if (!recs[i].responded) continue;
            if ((pass == 0) != (recs[i].count > 0)) continue;
            fprintf(f, "ECU %02X %s %s %d\n", (unsigned)recs[i].addr, recs[i].tag, recs[i].name, recs[i].count);
            if (recs[i].sgbd) {
                fprintf(f, "SGBD %06X\n", recs[i].sgbd & 0xFFFFFFu);
            }
            for (int j = 0; j < recs[i].count; ++j) {
                fprintf(f, "DTC %06X %02X\n", recs[i].codes[j] & 0xFFFFFFu, (unsigned)recs[i].status[j]);
            }
        }
    }
    fclose(f);
    rename(kFaultsTmp, kFaultsFile);
}

static unsigned int parseSgbdF150(const unsigned char* b, int n) {
    if (!b || n < 3) return 0;
    if (b[0] == 0x0F) return ((unsigned int)b[0] << 16) | ((unsigned int)b[1] << 8) | (unsigned int)b[2];
    if (n >= 4 && b[0] == 0x00 && b[1] == 0x0F)
        return ((unsigned int)b[1] << 16) | ((unsigned int)b[2] << 8) | (unsigned int)b[3];
    return ((unsigned int)b[0] << 16) | ((unsigned int)b[1] << 8) | (unsigned int)b[2];
}

static int scanDtcs(UdsData& u,const bool* targeted=NULL,int* missed=NULL) {
    char err[64];
    bool useMost = g_mostUds.ready();
    int s = -1;
    if (!useMost) {
        if (u.zgwIp[0]) s = hsfz_connect(u.zgwIp, HSFZ_PORT, 800, err, sizeof(err));
        if (s < 0) {
            char disc[32] = "";
            if (hsfz_discover_zgw(disc, sizeof(disc), 600))
                s = hsfz_connect(disc, HSFZ_PORT, 800, err, sizeof(err));
        }
        if (s < 0) s = hsfz_connect("169.254.199.99", HSFZ_PORT, 600, err, sizeof(err));
    }

    struct Target { unsigned char ecu; const char* tag; const char* name; };
    static const Target kTargets[] = {
        /* Core powertrain & chassis (all BMW F-Series & MINI F56) */
        {0x12, "DDE",   "Engine"},
        {0x13, "DME2",  "EngineBank2"},
        {0x18, "EGS",   "Gearbox"},
        {0x19, "VTG",   "xDrive"},
        {0x29, "DSC",   "Stability"},
        {0x2A, "EMF",   "ParkingBrake"},
        {0x30, "EPS",   "Steering"},
        {0x1C, "ICM",   "Chassis"},
        {0x17, "EKP",   "FuelPump"},
        {0x0B, "SCR",   "AdBlue"},
        {0x0F, "GHAS",  "ActiveDiff"},
        {0x0E, "SVT",   "Servotronic"},
        {0x16, "AL",    "ActiveSteer"},
        {0x2B, "HSR",   "RearSteer"},
        {0x38, "EHC",   "AirSusp"},
        {0x39, "VDM",   "DynChassis"},
        {0x76, "EDC",   "Dampers"},
        {0x5E, "GWS",   "GearSelector"},
        {0x20, "RDC",   "TyrePressure"},
        /* Body, safety, access & climate */
        {0x01, "ACSM",  "Airbag"},
        {0x00, "JBBF",  "JunctionBox"},
        {0x10, "ZGW",   "Gateway"},
        {0x40, "CAS",   "CAS_FEM_BDC"},
        {0x72, "FRM",   "FRM_REM"},
        {0x02, "SZL",   "SteerColumn"},
        {0x78, "IHKA",  "Climate"},
        {0x79, "FKA",   "RearClimate"},
        {0x0D, "HKFM",  "Tailgate"},
        {0x6B, "HKL",   "TailgateAlt"},
        {0x56, "FZD",   "Roof"},
        {0x24, "CVM",   "Convertible"},
        {0x50, "SINE",  "AlarmSiren"},
        {0x71, "AHM",   "TowHitch"},
        {0x6D, "SMFA",  "DriverSeat"},
        {0x6E, "SMBF",  "PassSeat"},
        /* Lighting */
        {0x41, "STML",  "HeadlightL"},
        {0x42, "STMR",  "HeadlightR"},
        {0x43, "FLEL",  "LEDModuleL"},
        {0x44, "FLER",  "LEDModuleR"},
        {0x5F, "FLA",   "HighBeam"},
        /* Displays, audio & telematics */
        {0x60, "KOMBI", "Cluster"},
        {0x3D, "HUD",   "HeadUpDisplay"},
        {0x63, "HU",    "HeadUnit"},
        {0x67, "ZBE",   "iDriveKnob"},
        {0x35, "TBX",   "Touchbox"},
        {0x37, "AMP",   "Amplifier"},
        {0x3F, "ASD",   "ActiveSound"},
        {0x61, "TCB",   "Telematics"},
        {0x36, "CBX",   "ComboxMedia"},
        {0x26, "RSE",   "RearEnt"},
        /* Driver assistance & parking */
        {0x64, "PDC",   "ParkingSensors"},
        {0x2C, "PMA",   "ParkAssist"},
        {0x06, "TRSVC", "Cameras"},
        {0x5D, "KAFAS", "DriverCam"},
        {0x08, "SWW",   "BlindSpot"},
        {0x21, "ACC",   "RadarCruise"},
        {0x57, "NVE",   "NightVision"}
    };
    const int kN = (int)(sizeof(kTargets) / sizeof(kTargets[0]));
    static EcuFaultRec recs[64];
    memset(recs, 0, sizeof(recs));
    for (int i = 0; i < kN; ++i) {
        recs[i].addr = kTargets[i].ecu;
        snprintf(recs[i].tag, sizeof(recs[i].tag), "%s", kTargets[i].tag);
        snprintf(recs[i].name, sizeof(recs[i].name), "%s", kTargets[i].name);
    }

    writeFaultsFile(2, 0, kN, recs, kN); /* state=2: scanning */
    u.dtcCount = 0;

    for (int t = 0; t < kN; ++t) {
        int n = -1;
        unsigned char sgbdBuf[16];
        if (kTargets[t].ecu == HSFZ_ECU_HU) {
            int hs = hsfz_connect("127.0.0.1", HSFZ_PORT, 350, err, sizeof(err));
            if (hs >= 0) {
                n = hsfz_read_dtcs(hs, HSFZ_ECU_HU, 0x0C, recs[t].codes, recs[t].status, 32, 600);
                if (n >= 0) {
                    int sn = hsfz_read_did(hs, HSFZ_ECU_HU, 0xF150, sgbdBuf, sizeof(sgbdBuf), 250);
                    if (sn >= 3) recs[t].sgbd = parseSgbdF150(sgbdBuf, sn);
                }
                close(hs);
            }
        } else if (useMost || s >= 0) {
            int ms = (kTargets[t].ecu == HSFZ_ECU_DDE || kTargets[t].ecu == HSFZ_ECU_EGS) ? 650 : 200;
            n = udsReadDtcs(s, kTargets[t].ecu, 0x0C, recs[t].codes, recs[t].status, 32, ms);
            if (n < 0 && (kTargets[t].ecu == HSFZ_ECU_DDE || kTargets[t].ecu == HSFZ_ECU_EGS)) {
                n = udsReadDtcs(s, kTargets[t].ecu, 0x0F, recs[t].codes, recs[t].status, 32, 650);
            }
            if (n >= 0) {
                int sn = udsReadDid(s, kTargets[t].ecu, 0xF150, sgbdBuf, sizeof(sgbdBuf), 220);
                if (sn >= 3) recs[t].sgbd = parseSgbdF150(sgbdBuf, sn);
            }
        }
        if (n >= 0) {
            recs[t].responded = true;
            recs[t].count = n > 32 ? 32 : n;
            for (int i = 0; i < recs[t].count && u.dtcCount < 6; ++i) {
                snprintf(u.dtcEcu[u.dtcCount], sizeof(u.dtcEcu[0]), "%s", recs[t].tag);
                u.dtcCode[u.dtcCount] = recs[t].codes[i];
                u.dtcStatus[u.dtcCount] = recs[t].status[i];
                ++u.dtcCount;
            }
        }
        if ((t & 3) == 3) writeFaultsFile(2, t + 1, kN, recs, kN);
        usleep(25000);
    }
    writeFaultsFile(1, kN, kN, recs, kN); /* state=1: done */
    u.dtcScanned = true;
    if (s >= 0) close(s);
    int total=0;
    for (int i=0;i<kN;++i) {
        if (recs[i].responded) total+=recs[i].count;
        else if (targeted && missed && targeted[recs[i].addr]) ++*missed;
    }
    return total;
}

static long long g_activeClearId=0;
static void writeClearStatus(const char* status, const char* msg) {
    ds_clear::reply(g_activeClearId,status,msg);
    FILE* f = fopen(kClearFile, "w");
    if (!f) return;
    fprintf(f, "%s %s\n", status, msg);
    fclose(f);
    chmod(kClearFile, 0644);
}

static void clearDtcsCmd(UdsData& u, const CdsData& cds, const char* arg) {
    /* Hard safety interlock: NEVER clear fault memory while moving! */
    if (!cds.haveSpeed || !(cds.speedKmh>=0 && cds.speedKmh<=0.5)) {
        writeClearStatus("ERR", "Stopped speed not confirmed. Park with engine off.");
        return;
    }
    char err[64];
    bool useMost = g_mostUds.ready();
    int s = -1;
    if (!useMost) {
        if (u.zgwIp[0]) s = hsfz_connect(u.zgwIp, HSFZ_PORT, 800, err, sizeof(err));
        if (s < 0) {
            if (hsfz_discover_zgw(u.zgwIp, sizeof(u.zgwIp), 800))
                s = hsfz_connect(u.zgwIp, HSFZ_PORT, 800, err, sizeof(err));
        }
    }
    int okCount = 0, tryCount = 0;
    bool targeted[256]={false};
    bool interrupted=false;
    char failDetail[96] = "";
    size_t fpos = 0;
    if (arg && strncmp(arg, "all", 3) == 0) {
        /* Clear every ECU that had faults in the last scan (read from kFaultsFile) */
        FILE* ff = fopen(kFaultsFile, "r");
        unsigned char addrs[64];
        int nAddrs = 0;
        if (ff) {
            char line[128];
            while (fgets(line, sizeof(line), ff) && nAddrs < 64) {
                unsigned int addr = 0;
                int cnt = 0;
                char tag[16], nm[48];
                if (strncmp(line, "ECU ", 4) == 0) {
                    /* Last token on ECU line is fault count */
                    char* lastSp = strrchr(line, ' ');
                    if (lastSp && sscanf(line, "ECU %x %15s", &addr, tag) == 2 && sscanf(lastSp + 1, "%d", &cnt) == 1 && cnt > 0) {
                        (void)nm;
                        addrs[nAddrs++] = (unsigned char)addr;
                    }
                }
            }
            fclose(ff);
        }
        for (int i = 0; i < nAddrs; ++i) {
            CdsData latest={};
            if (g_stop || !readCds(latest) || !latest.haveSpeed || !(latest.speedKmh>=0 && latest.speedKmh<=0.5)) {
                interrupted=true;
                break;
            }
            targeted[addrs[i]]=true;
            ++tryCount;
            int rc = -1;
            if (addrs[i] == HSFZ_ECU_HU) {
                int hs = hsfz_connect("127.0.0.1", HSFZ_PORT, 400, err, sizeof(err));
                if (hs >= 0) { rc = hsfz_clear_dtcs(hs, HSFZ_ECU_HU, 1500); close(hs); }
            } else if (useMost || s >= 0) {
                rc = udsClearDtcs(s, addrs[i], 1500);
            }
            if (rc == 0) ++okCount;
            else if (fpos + 16 < sizeof(failDetail)) {
                if (rc < -1) fpos += (size_t)snprintf(failDetail + fpos, sizeof(failDetail) - fpos, " %02X:NRC%02X", (unsigned)addrs[i], (unsigned)(-rc));
                else fpos += (size_t)snprintf(failDetail + fpos, sizeof(failDetail) - fpos, " %02X:TO", (unsigned)addrs[i]);
            }
            usleep(80000);
        }
    } else if (arg && arg[0]) {
        unsigned int addr = 0;
        if (sscanf(arg, "%x", &addr) == 1 && addr <= 0xFFu) {
            tryCount = 1;
            int rc = -1;
            if ((unsigned char)addr == HSFZ_ECU_HU) {
                int hs = hsfz_connect("127.0.0.1", HSFZ_PORT, 400, err, sizeof(err));
                if (hs >= 0) { rc = hsfz_clear_dtcs(hs, HSFZ_ECU_HU, 1500); close(hs); }
            } else if (useMost || s >= 0) {
                rc = udsClearDtcs(s, (unsigned char)addr, 1500);
            }
            if (rc == 0) okCount = 1;
            else if (rc < -1) snprintf(failDetail, sizeof(failDetail), " %02X:NRC%02X", (unsigned)addr, (unsigned)(-rc));
            else snprintf(failDetail, sizeof(failDetail), " %02X:TO", (unsigned)addr);
        }
    }
    if (s >= 0) close(s);
    char msg[160];
    if (okCount > 0 && !g_stop && !interrupted) {
        int missed=0;
        snprintf(msg,sizeof(msg),"%d/%d ECUs accepted. Rescanning...",okCount,tryCount);
        ds_clear::reply(g_activeClearId,"BUSY",msg);
        usleep(400000);
        int left=scanDtcs(u,targeted,&missed);
        snprintf(msg,sizeof(msg),"%d/%d accepted | %d DTCs found | %d unverified%s",okCount,tryCount,left,missed,failDetail);
        writeClearStatus(okCount==tryCount && !missed && !left?"OK":"PARTIAL",msg);
    } else {
        snprintf(msg,sizeof(msg),"%d/%d accepted | %s%s",okCount,tryCount,
                 interrupted?"Stopped: check speed":tryCount?"No confirmation":"Scan for faults first",failDetail);
        writeClearStatus("ERR",msg);
    }
}

static void handleClearRequest(UdsData& uds) {
    ds_clear::Request r={};
    if (!ds_clear::take(r)) return;
    g_activeClearId=r.id;
    CdsData latest={};
    if (!ds_clear::matches(r,nowMs())) writeClearStatus("ERR","Request expired or scan changed. Scan again.");
    else if (!readCds(latest) || !latest.haveSpeed) writeClearStatus("ERR","No vehicle speed. Request cancelled.");
    else {
        ds_clear::reply(r.id,"BUSY","Clearing scanned ECUs...");
        clearDtcsCmd(uds,latest,"all");
    }
    g_activeClearId=0;
}

struct PerfState {
    int state;        /* 0=wait0, 1=armed, 2=running, 3=done */
    long long t0;
    long long t80;
    bool got60;
    bool running80;
    double curSec;
    double last0_60, last0_100, last80_120;
    double best0_60, best0_100, best80_120;
    double prevSpeed;
    double gLong;
    double maxG;
};

static void loadPerfBest(PerfState& p) {
    FILE* f = fopen(kPerfFile, "r");
    if (!f) return;
    if (fscanf(f, "%lf %lf %lf", &p.best0_60, &p.best0_100, &p.best80_120) != 3) {
        p.best0_60 = p.best0_100 = p.best80_120 = 0.0;
    }
    fclose(f);
}

static void savePerfBest(const PerfState& p) {
    char tmp[160];
    snprintf(tmp, sizeof(tmp), "%s.tmp", kPerfFile);
    FILE* f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "%.3f %.3f %.3f\n", p.best0_60, p.best0_100, p.best80_120);
    fclose(f);
    rename(tmp, kPerfFile);
}

static void updatePerf(PerfState& p, double speedKmh, double dtSec, long long now) {
    /* Longitudinal G = (dv_m_s / dt) / 9.80665 */
    double dvMs = (speedKmh - p.prevSpeed) / 3.6;
    p.prevSpeed = speedKmh;
    double g = (dtSec > 0.05) ? (dvMs / dtSec / 9.80665) : 0.0;
    p.gLong = p.gLong * 0.5 + g * 0.5;
    double ag = fabs(p.gLong);
    if (ag > p.maxG && ag < 2.5) p.maxG = ag;

    /* 0-60 / 0-100 state machine */
    if (speedKmh < 0.8) {
        p.state = 1; /* ARMED */
        p.curSec = 0.0;
        p.got60 = false;
    } else if (p.state == 1 && speedKmh >= 1.5) {
        p.state = 2; /* RUNNING */
        p.t0 = now;
        p.curSec = 0.0;
        p.got60 = false;
    } else if (p.state == 2) {
        p.curSec = (double)(now - p.t0) / 1000.0;
        if (!p.got60 && speedKmh >= 60.0) {
            p.got60 = true;
            p.last0_60 = p.curSec;
            if (p.best0_60 <= 0.0 || p.curSec < p.best0_60) { p.best0_60 = p.curSec; savePerfBest(p); }
        }
        if (speedKmh >= 100.0) {
            p.last0_100 = p.curSec;
            if (p.best0_100 <= 0.0 || p.curSec < p.best0_100) { p.best0_100 = p.curSec; savePerfBest(p); }
            p.state = 3; /* DONE */
        } else if (p.curSec > 35.0) {
            p.state = 0;
        }
    }

    /* Independent 80-120 rolling sprint */
    if (speedKmh < 78.0) {
        p.running80 = false;
    } else if (!p.running80 && speedKmh >= 80.0 && speedKmh < 86.0) {
        p.running80 = true;
        p.t80 = now;
    } else if (p.running80 && speedKmh >= 120.0) {
        double dt = (double)(now - p.t80) / 1000.0;
        p.running80 = false;
        if (dt > 1.0 && dt < 30.0) {
            p.last80_120 = dt;
            if (p.best80_120 <= 0.0 || dt < p.best80_120) { p.best80_120 = dt; savePerfBest(p); }
        }
    }
}

static void writeState(const FuelRing& r1, const FuelRing& r10, const CdsData& cds,
                       const UdsData& uds, const PerfState& perf, double liveL100,bool dpfView) {
    FILE* f = fopen(kStateTmp, "w");
    if (!f) return;

    double avg1 = ringAvg(r1);
    double avg10 = ringAvg(r10);
    const power::Profile* engine=uds.readings.engine;
    const power::Profile* box=uds.readings.gearbox;
    const char* engName=engine?engine->name:"-";
    const char* boxName=box?box->name:"-";
    const double coolant=(cds.valid&ds_valid::COOLANT)?cds.coolantC:uds.engineCoolant;
    const double oil=(cds.valid&ds_valid::OIL)?cds.oilC:uds.engineOil;
    fprintf(f,"hub_summary=Live %.1f L/100 | Engine %s | EGS %s\n",
            liveL100>=0.0?liveL100:cds.avg1,engName,boxName);
    fprintf(f, "fuel_hdr_1=Avg: %.1f L | Live: %.1f L | Tank: %.0f L\n",
            avg1 >= 0.0 ? avg1 : cds.avg1,
            liveL100 >= 0.0 ? liveL100 : 0.0,
            cds.tankL);
    fprintf(f, "fuel_hdr_10=Avg: %.1f L | Live: %.1f L | Range: %.0f km\n",
            avg10 >= 0.0 ? avg10 : cds.avg1,
            liveL100 >= 0.0 ? liveL100 : 0.0,
            cds.rangeKm);

    fprintf(f, "v1=");
    for (int i = 0; i < kMaxBars; ++i) fprintf(f, "%s%.2f", i ? "," : "", r1.bars[i]);
    fprintf(f, "\nv10=");
    for (int i = 0; i < kMaxBars; ++i) fprintf(f, "%s%.2f", i ? "," : "", r10.bars[i]);
    fprintf(f, "\n");

    const unsigned valid=uds.valid|cds.valid;
    fprintf(f, "eng_raw=%.1f,%.1f,%.1f,%.1f,%d,%d,%.1f,%.1f,%.0f,%.0f,%.2f,%.0f,%.1f,%u,-1,%.1f,%.0f,%.1f\n",
            coolant, oil, cds.extC, uds.egsOilC,
            uds.connected ? 1 : 0, uds.regenActive,
            uds.sootG, uds.ashG, uds.dpfTempC, uds.lastRegenKm,
            uds.boostBar, uds.railBar, uds.battV,valid,uds.diffHpa,uds.battSocPct,uds.sootLoadG);
    fprintf(f, "eng_extra=%.1f,%.2f,%.2f,%u\n",
            uds.fuelTempC, uds.injQtyMg, uds.oilPressBar, uds.extraSensorMask);
    fprintf(f, "engine_profile=%06X\n",uds.sgbd);
    fprintf(f,"gearbox_profile=%06X\nsecond_profile=%06X\n",uds.gearId,uds.secondId);
    fprintf(f,"profile_raw=%u,%.0f,%s,%s,%u\n",engine?engine->family:0u,uds.rpm,
            engName,boxName,box?box->box:0u);
    fprintf(f, "egs_raw=%s,%s,%.1f\n",
            (valid&ds_valid::GEAR) && uds.egsGear[0] ? uds.egsGear : "-",
            uds.readings.fresh(power::LOCK,nowMs()) && uds.egsLockup[0] ? uds.egsLockup : "-",
            uds.iatC);
    fprintf(f, "perf_raw=%.1f,%d,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f\n",
            cds.speedKmh, perf.state, perf.curSec,
            perf.last0_60, perf.last0_100, perf.last80_120,
            perf.best0_60, perf.best0_100, perf.best80_120);
    fprintf(f, "sport_raw=%.2f,%.1f,%.1f,%.1f,%.2f,%.2f,%.1f\n",
            uds.boostBar, oil, coolant, cds.speedKmh,
            perf.gLong, perf.maxG, liveL100 >= 0.0 ? liveL100 : cds.avg1);
    fprintf(f,"inj_raw=%d,%u,%u",uds.cylCount,uds.injMask,engine?engine->kind:0u);
    for (int i=0;i<12;++i) fprintf(f,",%.3f",uds.injCorr[i]);
    fputc('\n',f);
    int capacity,health,previous;
    uds.readings.history(nowMs(),capacity,health,previous);
    fprintf(f, "batt_raw=%d,%.2f,%.1f,%.0f,%.0f,%u,%d,%d,%d\n",
            (valid&(ds_valid::VOLTAGE|ds_valid::SOC|ds_valid::CURRENT|ds_valid::BATT_TEMP))?1:0,
            uds.battV, uds.battCurrentA, uds.battSocPct, uds.battTempC,valid,capacity,health,previous);
    fprintf(f, "dtc_raw=%d,%d", uds.dtcScanned ? 1 : 0, uds.dtcCount);
    for (int i = 0; i < uds.dtcCount && i < 6; ++i) {
        fprintf(f, ",%s:%06X:%02X", uds.dtcEcu[i], uds.dtcCode[i] & 0xFFFFFFu, (unsigned)uds.dtcStatus[i]);
    }
    fprintf(f, "\npoll_ms=%d\n", dpfView ? (int)ds_dpf::PRESSURE_MS :
            (g_liveBoost ? (int)ds_dpf::BOOST_MS : xrayActive(uds) ? (int)xdrive::PERIOD : g_fastPollMs));
    if (xrayActive(uds)) {
        const xdrive::Reading& r=g_drive.sample;
        const bool ok=r.fresh(nowMs());
        if (g_drive.family==xdrive::LMV_U06) fprintf(f,"xdrive_req=%d\n",ok?r.nm:xdrive::EMPTY);
        else fprintf(f,"xdrive=%d,%d\n",ok?r.nm:xdrive::EMPTY,ok?r.pct:-1);
        fprintf(f,"xdrive_sample_ms=%lld\n",r.at);
    }
    if (g_liveBoost) fprintf(f,"boost_sample_ms=%lld\n",uds.readings.seen[power::INTAKE]);
    if (dpfView) fprintf(f,"regen_profile=%u\nregen_state=%d\n",
                        dpf_service::kind(uds.sgbd)?1u:0u,(int)g_filter.state(nowMs()));
    fclose(f);
    chmod(kStateTmp, 0644);
    rename(kStateTmp, kStateFile);
}

int main() {
    signal(SIGINT, onSig);
    signal(SIGTERM, onSig);
    signal(SIGPIPE, SIG_IGN);

    // Never execute an action left over from an earlier process.
    unlink(ds_regen::kReq);
    unlink(ds_regen::kReply);
    unlink(ds_service::kReqFile);
    ds_service::initSnapshot(g_svcState);
    g_svcInit = true;
    ds_service::writeSnapshot(g_svcState);
    /* Start OBD-free internal MOST 06/F0/050 diagnostic tunnel client */
    g_mostUds.start();

    FuelRing r1, r10;
    ringInit(r1, 1.0);
    ringInit(r10, 10.0);
    loadHistory(r1, r10);

    CdsData cds;
    memset(&cds, 0, sizeof(cds));
    UdsData uds;
    memset(&uds, 0, sizeof(uds));
    PerfState perf;
    memset(&perf, 0, sizeof(perf));
    loadPerfBest(perf);

    long long lastTick = nowMs();
    long long nextUds = lastTick + 3000LL;
    ds_dpf::Clock dpfClock={};
    bool dpfView=false;
    bool havePrevCons = false;
    unsigned prevCons = 0;
    double liveL100 = -1.0;
    double liveWinDist = 0.0, liveWinFuel = 0.0, liveWinSec = 0.0;

    while (!g_stop) {
        int sleepUs = (g_fastPollMs <= 250) ? 200000 : ((g_fastPollMs <= 500) ? 250000 : 500000);
        if (dpfView || g_liveBoost || xrayActive(uds)) {
            long long waitMs=(g_liveBoost?uds.burst.due:dpfView?dpfClock.due:nextUds)-nowMs();
            if (waitMs>0) usleep((unsigned)(waitMs>ds_dpf::STEP_MS ? ds_dpf::STEP_MS : waitMs)*1000u);
        } else usleep(sleepUs);
        long long now = nowMs();
        double dtSec = (double)(now - lastTick) / 1000.0;
        if (dtSec < 0.0 || dtSec > 10.0) dtSec = 0.5;
        lastTick = now;

        /* Check commands from iDrive plugin */
        if (access(ds_regen::kReq,F_OK)==0) handleFilterRequest(uds);
        if (access(ds_service::kReqFile,F_OK)==0) handleServiceRequest(uds);
        if (access(ds_clear::kReq,F_OK)==0) uds.burst.invalidate();
        handleClearRequest(uds);
        if (access(kCmdFile, F_OK) == 0) {
            uds.burst.invalidate();
            char cmd[32] = "";
            FILE* cf = fopen(kCmdFile, "r");
            if (cf) {
                if (fgets(cmd, sizeof(cmd), cf) == NULL) cmd[0] = '\0';
                fclose(cf);
            }
            unlink(kCmdFile);
            if (strncmp(cmd, "reset10", 7) == 0) { ringInit(r10, 10.0); saveHistory(r1, r10); }
            else if (strncmp(cmd, "reset1", 6) == 0) { ringInit(r1, 1.0); saveHistory(r1, r10); }
            else if (strncmp(cmd, "reset_perf", 10) == 0) {
                perf.last0_60 = perf.last0_100 = perf.last80_120 = 0.0;
                perf.best0_60 = perf.best0_100 = perf.best80_120 = 0.0;
                perf.maxG = 0.0;
                savePerfBest(perf);
            }
            else if (strncmp(cmd, "scan_dtc", 8) == 0) { scanDtcs(uds); }
            else if (strncmp(cmd, "clear_dtc", 9) == 0) {
                const char* arg = cmd + 9;
                while (*arg == ' ') ++arg;
                CdsData latest={};
                readCds(latest);
                clearDtcsCmd(uds, latest, arg);
            }
            else if (strncmp(cmd, "svc ", 4) == 0) {
                char act[40] = "";
                if (sscanf(cmd + 4, "%39s", act) == 1) handleServiceRequest(uds, act);
            }
            else if (strncmp(cmd, "poll", 4) == 0) {
                // Retry a missing controller on manual refresh without scanning DIDs.
                uds.retryGear=uds.retryEngine=uds.retrySecond=0;
                if (!g_drive.id) g_drive.retry=0;
                uds.phase=0;
                nextUds = now;
            }
            else if (strncmp(cmd, "rate", 4) == 0) {
                int req = atoi(cmd + 4);
                if (req < 250) req = 250;
                if (req > 2000) req = 2000;
                g_fastPollMs = req;
                nextUds = now;
            }
        }

        if (readCds(cds)) {
            updatePerf(perf, cds.speedKmh, dtSec, now);
            double distKm = (cds.speedKmh * dtSec) / 3600.0;
            double fuelMl = 0.0;
            if (cds.haveCons) {
                if (havePrevCons) {
                    unsigned delta = (cds.consRaw - prevCons) & 0xFFFFu;
                    /* BMW NBT engine.consumption counter: ~1 uL per count (0.001 mL) */
                    fuelMl = (double)delta * 0.001;
                }
                prevCons = cds.consRaw;
                havePrevCons = true;
            }
            if (cds.speedKmh < 3.0) {
                liveWinDist = 0.0; liveWinFuel = 0.0; liveWinSec = 0.0;
                liveL100 = 0.0;
            } else {
                liveWinDist += distKm;
                liveWinFuel += fuelMl;
                liveWinSec += dtSec;
                if (liveWinSec >= 1.2 && liveWinDist > 0.002) {
                    double inst = liveWinFuel / (10.0 * liveWinDist);
                    if (inst > 30.0) inst = 30.0;
                    liveL100 = (liveL100 > 0.0) ? (0.55 * liveL100 + 0.45 * inst) : inst;
                    liveWinDist = 0.0; liveWinFuel = 0.0; liveWinSec = 0.0;
                }
            }
            bool p1 = ringAdd(r1, distKm, fuelMl);
            bool p10 = ringAdd(r10, distKm, fuelMl);
            if (p1 || p10) saveHistory(r1, r10);
        }

        const long long current=nowMs();
        ds_dpf::View requested=pageRequest(current);
        if ((requested==ds_dpf::DPF && !uds.readings.field(power::DIFF)) ||
            (ds_dpf::fast(requested) && (!uds.readings.field(power::INTAKE) || !uds.readings.field(power::BARO))))
            requested=ds_dpf::NORMAL;
        if (requested!=uds.view) {
            g_drive.leave();
            uds.view=requested;
            dpfView=requested==ds_dpf::DPF;
            g_liveBoost=ds_dpf::fast(requested);
            uds.burst.start(current);
            if (dpfView) { dpfClock.start(current); g_filter.at=0; }
            else if (!g_liveBoost) { nextUds=current; uds.phase=0; }
        }
        bool extra=false,extraXray=false;
        if (g_liveBoost) {
            if (current>=uds.burst.due) {
                pollUds(uds,NULL);
                uds.burst.advance(nowMs());
                extra=true;
            }
        } else if (dpfView) {
            if (current>=dpfClock.due) {
                pollUds(uds,&dpfClock);
                dpfClock.advance(nowMs());
            }
            const long long t=nowMs();
            uds.readings.exportValues(uds,t);
            if (t-uds.readings.seen[power::DIFF]>2000) uds.valid&=~ds_valid::DIFF;
            if (t-uds.readings.seen[power::TEMP]>6000) uds.valid&=~ds_valid::DPF_TEMP;
            uds.connected=uds.valid!=0;
        } else if (current >= nextUds) {
            pollUds(uds,NULL);
            if (xrayActive(uds)) {
                nextUds=current+xdrive::PERIOD;
                extraXray=g_drive.sample.at>0;
            } else nextUds = now + (uds.connected ? (long long)g_fastPollMs : 2500LL);
        }

        writeState(r1, r10, cds, uds, perf, liveL100,dpfView);
        // Publish the pressure first. Slow ancillary reads run between samples.
        if (extra && !g_stop && nowMs()>=uds.burst.auxDue) pollUds(uds,NULL,true);
        if (extraXray && !g_stop && pageRequest(nowMs())==ds_dpf::XRAY) {
            pollUds(uds,NULL,true);
            const long long soon=nowMs()+15;
            if (nextUds<soon) nextUds=soon;
        }
    }

    saveHistory(r1, r10);
    return 0;
}

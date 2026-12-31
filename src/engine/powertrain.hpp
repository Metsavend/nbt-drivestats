/* SPDX-License-Identifier: GPL-3.0-only
 * Local DriveStats profiles. Identify the sender before decoding any live fields.
 * This module has no network or ECU access. */
#pragma once
#include "../common/ds_valid.hpp"
#include <stddef.h>
#include <string.h>
namespace power {
enum Key { INTAKE, RAIL, BARO, LOAD_G, ASH, TEMP, DIST, BAT, SOOT, DIFF,
           MODE, AMPS, BAT_TEMP, AIR_TEMP, RPM, COOLANT, OIL, SOC, CYLINDERS,
           GBOX, GEAR, LOCK, HISTORY, CYL1, CYL2, CYL3, CYL4, CYL5, CYL6, CYL7, CYL8,
           CYL9, CYL10, CYL11, CYL12, COUNT };
struct Field {
    unsigned short did;
    signed char width; // negative for signed, zero for text
    unsigned char offset,size;
    double factor,add;
    unsigned char bytes() const { return (unsigned char)(width<0?-width:width); }
};
struct Profile {
    const char* name;
    unsigned address,family,indirect,kind,cap,box;
    Field fields[COUNT];
};
struct Route { unsigned address,id,index; };
#include "powertrain_data.inc"

inline unsigned parseF150(const unsigned char* b,int n) {
    if (!b) return 0;
    if (n==4 && !b[0]) { ++b; --n; }
    if (n!=3 || b[0]!=0x0f) return 0;
    return (unsigned(b[0])<<16) | (unsigned(b[1])<<8) | b[2];
}
inline const Profile* identify(unsigned address,unsigned id) {
    for (unsigned i=0;i<sizeof(routes)/sizeof(routes[0]);++i)
        if (routes[i].address==address && routes[i].id==id) return profiles+routes[i].index;
    return NULL;
}
inline bool plausible(unsigned k,double x,unsigned kind) {
    switch(k) {
    case INTAKE:return x>=10 && x<=6000;
    case RAIL:return x>=0 && x<=3500;
    case BARO:return x>=400 && x<=1200;
    case LOAD_G:case ASH:case SOOT:return x>=0 && x<=500;
    case TEMP:return x>=-60 && x<=1250;
    case DIST:return x>=0 && x<=1500000;
    case BAT:return x>=6 && x<=22;
    case DIFF:return x>=-1000 && x<=2000;
    case MODE:return x>=0 && x<4294967295.;
    case AMPS:return x>=-1500 && x<=3000;
    case BAT_TEMP:return x>=-60 && x<=150;
    case COOLANT:case OIL:case GBOX:return x>=-60 && x<=220;
    case AIR_TEMP:return x>=-100 && x<=300;
    case RPM:return x>=0 && x<=12500;
    case SOC:case HISTORY:return x>=0 && x<=100;
    case CYLINDERS:return x==3 || x==4 || x==6 || x==8 || x==12;
    default:
        if (k<CYL1 || k>=COUNT || !kind) return false;
        if (kind==1 || kind==4) return x>=-25 && x<=25;
        return x>=-100000 && x<=100000;
    }
}

struct Cache {
    const Profile *engine,*gearbox,*second;
    double val[COUNT];
    long long seen[COUNT];
    unsigned capacity,health,previous;
    long long historyTime;
    bool splitSix() const { return engine && !strcmp(engine->name,"MSD87_R0"); }
    unsigned cylinders() const {
        if (!engine || !engine->kind) return 0;
        if (splitSix()) return second?12:6;
        return engine->fields[CYLINDERS].did?(unsigned)val[CYLINDERS]:engine->cap;
    }
    const Profile* source(unsigned k) const {
        if (k>=COUNT) return NULL;
        if (k>=GBOX && k<=LOCK) return gearbox;
        if (k>=CYL1) {
            unsigned n=cylinders();
            if (k-CYL1>=n) return NULL;
            if (second && n>=8 && k-CYL1>=n/2) return second;
        }
        return engine;
    }
    const Field* field(unsigned k) const {
        const Profile* p=source(k);
        if (!p) return NULL;
        if (k>=CYL7 && p==second && splitSix()) k-=6;
        const Field* f=&p->fields[k];
        return f->did?f:NULL;
    }
    bool indirect(unsigned k) const {
        const Field* f=field(k);
        // AEP_INFO_2 is a full, direct packet even on a list-based DDE.
        return f && source(k)->indirect && f->width && f->size==f->bytes() && !f->offset;
    }
    bool accept(unsigned k,const unsigned char* b,int n,long long now) {
        const Field* f=field(k);
        if (!b || !f || !f->width || n<f->offset+f->bytes()) return false;
        if (f->did==0x4023) { if (n<18) return false; }
        else if (f->size && n!=f->size) return false;
        if (f->did==0xAC46 && b[5]!=1) return false;
        if (f->did==0xAC39 && (b[1]==0 || b[1]>100)) return false;
        unsigned v=0;
        for (int j=0;j<f->bytes();++j) v=(v<<8)|b[f->offset+j];
        const long long range=1LL<<(8*f->bytes());
        if (f->width>0 && v==range-1) return false;
        long long signedValue=v;
        if (f->width<0 && signedValue>=range/2) signedValue-=range;
        double x=signedValue*f->factor+f->add;
        // BMW DDE7 IIBAT (0x4286) reports charging current as negative; flip so + = CHARGING, - = DISCHARGING.
        if (k==AMPS && f->did==0x4286) x=-x;
        if (!plausible(k,x,source(k)->kind)) return false;
        if (k==CYLINDERS) {
            if (x>engine->cap) return false;
            if (x!=val[k]) for (unsigned i=CYL1;i<COUNT;++i) seen[i]=0;
        }
        if ((k==SOC || k==HISTORY) && f->did==0x4023) {
            historyTime=0;
            if (n>=19) {
                capacity=b[0]; health=b[1]; previous=b[18];
                historyTime=now;
            }
        }
        val[k]=x; seen[k]=now;
        return true;
    }
    bool fresh(unsigned i,long long now) const {
        long long ttl=(i==RAIL || i==INTAKE || i==RPM || i==GEAR || i==LOCK)?5000:
                      (i==BARO?45000:(i==SOC || i==HISTORY)?30000:25000);
        return seen[i]>0 && seen[i]<=now && now-seen[i]<=ttl;
    }
    void history(long long now,int& ah,int& soh,int& yesterday) const {
        ah=soh=yesterday=-1;
        const unsigned k=field(HISTORY)?HISTORY:SOC;
        if (!historyTime || historyTime!=seen[k] || !fresh(k,now)) return;
        if (capacity>0 && capacity<255) ah=(int)capacity;
        // A zero SOH is also reported by cars without a usable health estimate.
        if (health>0 && health<=100) soh=(int)health;
        if (previous<=100) yesterday=(int)previous;
    }
    template<class T> void exportValues(T& u,long long now) const {
        static const unsigned bits[]={0,ds_valid::RAIL,0,ds_valid::SOOT_LOAD,ds_valid::ASH,
            ds_valid::DPF_TEMP,ds_valid::LAST_REGEN,ds_valid::VOLTAGE,ds_valid::SOOT,
            ds_valid::DIFF,ds_valid::REGEN,ds_valid::CURRENT,ds_valid::BATT_TEMP,
            ds_valid::IAT,ds_valid::RPM,ds_valid::COOLANT,ds_valid::OIL,ds_valid::SOC,
            0,ds_valid::EGS_OIL,ds_valid::GEAR,0};
        unsigned mask=0;
        for (unsigned i=0;i<sizeof(bits)/sizeof(bits[0]);++i)
            if (fresh(i,now)) mask|=bits[i];
        if (fresh(INTAKE,now) && fresh(BARO,now)) mask|=ds_valid::BOOST;
        u.boostBar=(mask&ds_valid::BOOST)?(val[INTAKE]-val[BARO])*.001:0;
        u.railBar=(mask&ds_valid::RAIL)?val[RAIL]:0;
        u.sootLoadG=val[LOAD_G]; u.sootG=val[SOOT]; u.ashG=val[ASH];
        u.dpfTempC=val[TEMP]; u.lastRegenKm=val[DIST]; u.diffHpa=val[DIFF];
        u.regenActive=((unsigned)val[MODE]&2u)?1:0;
        u.battV=val[BAT]; u.battCurrentA=val[AMPS]; u.battTempC=val[BAT_TEMP];
        u.battSocPct=val[SOC]; u.iatC=val[AIR_TEMP]; u.rpm=val[RPM];
        if (!(mask&ds_valid::SOC) && fresh(HISTORY,now)) {
            u.battSocPct=val[HISTORY]; mask|=ds_valid::SOC;
        }
        u.engineCoolant=val[COOLANT]; u.engineOil=val[OIL]; u.egsOilC=val[GBOX];
        u.injMask=0; u.cylCount=(int)cylinders();
        for (int i=0;i<12;++i) {
            const bool valid=i<u.cylCount && fresh(CYL1+i,now);
            u.injCorr[i]=valid?val[CYL1+i]:0;
            if (valid) u.injMask|=1u<<i;
        }
        u.valid=mask;
    }
};
}

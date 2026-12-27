/* Synthetic payloads from docs/profiles. No ECU operations or transport. */
#pragma once
#include "../src/engine/powertrain.hpp"
#include <stdio.h>
#include <string.h>

namespace d70_test {
struct Sample {
    double sootLoadG,sootG,ashG,dpfTempC,lastRegenKm,boostBar,railBar,battV,battCurrentA;
    double battSocPct,battTempC,iatC,diffHpa,injCorr[12];
    double rpm,engineOil,engineCoolant,egsOilC;
    int regenActive,cylCount;
    unsigned valid,injMask;
};
#define CHECK_DDE(test) do { if (!(test)) { printf("DS_D70_FAIL line=%d %s\n",__LINE__,#test);return false; } } while (0)

static bool identification() {
    using namespace power;
    const unsigned np=sizeof(profiles)/sizeof(profiles[0]);
    const unsigned nr=sizeof(routes)/sizeof(routes[0]);
    CHECK_DDE(np>=50 && nr>=91);
    bool covered[sizeof(profiles)/sizeof(profiles[0])]={false};
    for (unsigned i=0;i<nr;++i) {
        const unsigned a=routes[i].address, id=routes[i].id, index=routes[i].index;
        CHECK_DDE(index<np && profiles[index].address==a);
        CHECK_DDE(identify(a,id)==&profiles[index]);
        covered[index]=true;
        const unsigned char bytes[]={0,(unsigned char)(id>>16),(unsigned char)(id>>8),(unsigned char)id};
        CHECK_DDE(parseF150(bytes+1,3)==id && parseF150(bytes,4)==id);
        for (unsigned j=0;j<i;++j)
            CHECK_DDE(routes[j].address!=a || routes[j].id!=id);
    }
    for (unsigned i=0;i<np;++i) CHECK_DDE(covered[i]);
    const unsigned char wrong[]={1,0x0f,0x1f,0x90};
    CHECK_DDE(!parseF150(wrong,4) && !parseF150(wrong+1,2));
    CHECK_DDE(!identify(0x12,0x1F90) && !identify(0x12,0x0F1F91));
    CHECK_DDE(!identify(0x18,0x0F1F90) && !identify(0x12,0x0F14B8));
    CHECK_DDE(!identify(0x13,0x0F1F90) && !identify(0x12,0x0F1850));
    CHECK_DDE(identify(0x12,0x0F1F90)==identify(0x12,0x0F1FA0));
    CHECK_DDE(identify(0x12,0x0F17B0)==identify(0x12,0x0F1EF0));
    Cache unknown={}; Sample empty={};
    CHECK_DDE(!unknown.field(BAT) && !unknown.field(COUNT) && !unknown.accept(BAT,wrong,2,1000));
    unknown.exportValues(empty,1100);
    CHECK_DDE(!empty.valid && !empty.injMask && !empty.cylCount);
    return true;
}

/* Preserve the R3 D70 samples and test packet sizes independently of the
   generated field widths. The sample values are big-endian wire values. */
static bool d70Regression() {
    using namespace power;
    Cache c={}; Sample u={};
    c.engine=identify(0x12,0x0F1F90);
    CHECK_DDE(c.engine && !strcmp(c.engine->name,"D70BX7A0") && c.engine->indirect);
    CHECK_DDE(c.indirect(DIFF) && !c.indirect(SOC) && !c.field(CYL1));
    const unsigned char four=4;
    CHECK_DDE(c.accept(CYLINDERS,&four,1,1000) && c.cylinders()==4);
    CHECK_DDE(!c.field(CYL5));
    struct Raw { unsigned key, value, length; };
    const Raw raw[]={
        {INTAKE,10000,2},{RAIL,10000,2},{BARO,32768,2},{LOAD_G,832,2},
        {ASH,500,2},{TEMP,8000,2},{DIST,123456,4},{BAT,32000,2},
        {SOOT,860,2},{DIFF,22000,2},{MODE,2,4},{AMPS,2500,2},
        {BAT_TEMP,8120,2},{AIR_TEMP,12000,2},{CYL1,32500,2},{CYL2,32768,2},
        {CYL3,33000,2},{CYL4,32900,2},{RPM,2000,2},{COOLANT,19000,2},{OIL,20500,2}
    };
    for (unsigned i=0;i<sizeof(raw)/sizeof(raw[0]);++i) {
        const unsigned n=raw[i].length, k=raw[i].key;
        unsigned char b[5]={0};
        for (unsigned j=0;j<n;++j) b[j]=(unsigned char)(raw[i].value>>(8*(n-1-j)));
        CHECK_DDE(!c.accept(k,b,n-1,1000) && !c.accept(k,b,n+1,1000));
        CHECK_DDE(c.accept(k,b,n,1000));
    }
    unsigned char b[18]={0};
    b[17]=80;
    CHECK_DDE(!c.accept(SOC,b,17,1000) && c.accept(SOC,b,18,1000));
    b[17]=255;
    CHECK_DDE(!c.accept(SOC,b,18,1001));
    c.exportValues(u,1100);
    CHECK_DDE(u.cylCount==4 && u.rpm==1000 && u.engineCoolant>89.99 && u.engineCoolant<90.01);
    CHECK_DDE(u.engineOil>104.99 && u.engineOil<105.01);
    CHECK_DDE(u.injMask==15 && u.injCorr[0]<-.80 && u.injCorr[1]>-.03 && u.injCorr[1]<.03 && u.injCorr[2]>.70);
    CHECK_DDE(u.boostBar>.525 && u.boostBar<.527 && u.railBar>457 && u.railBar<458);
    CHECK_DDE(u.sootG>8.59 && u.sootG<8.61 && u.sootLoadG>12.69 && u.sootLoadG<12.71);
    CHECK_DDE(u.ashG>7.62 && u.ashG<7.64 && u.regenActive && u.dpfTempC>200 && u.dpfTempC<201);
    CHECK_DDE(u.lastRegenKm>123.45 && u.lastRegenKm<123.46 && u.diffHpa>7 && u.diffHpa<8);
    CHECK_DDE(u.battV==14 && u.battSocPct==80 && u.battCurrentA==0 && (u.valid&ds_valid::CURRENT));
    c.exportValues(u,7000);
    CHECK_DDE(!(u.valid&ds_valid::BOOST) && !(u.valid&ds_valid::RAIL) && (u.valid&ds_valid::SOOT));
    c.exportValues(u,40000);
    CHECK_DDE(!u.valid && !u.injMask);
    b[0]=b[1]=0; CHECK_DDE(c.accept(ASH,b,2,41000)); c.exportValues(u,41000);
    CHECK_DDE(u.ashG==0 && u.valid==ds_valid::ASH);
    return true;
}

static bool dieselVariants() {
    using namespace power;
    Cache old={}; Sample u={};
    old.engine=identify(0x12,0x0F1920);
    CHECK_DDE(old.engine && !strcmp(old.engine->name,"D72N47A0") && old.engine->indirect);
    const unsigned char pressure[]={0x3e,0x80}, ambient[]={0x80,0};
    CHECK_DDE(old.accept(INTAKE,pressure,2,1000));
    old.exportValues(u,1100);
    CHECK_DDE(!(u.valid&ds_valid::BOOST));
    CHECK_DDE(old.accept(BARO,ambient,2,1000));
    old.exportValues(u,1100);
    CHECK_DDE((u.valid&ds_valid::BOOST) && u.boostBar>.464 && u.boostBar<.466);
    Cache direct={};
    direct.engine=identify(0x12,0x0F267C);
    CHECK_DDE(direct.engine && !strcmp(direct.engine->name,"D83BX7C0") && !direct.engine->indirect);
    const unsigned char six=6, soc=207, correction[]={0x80,0x63};
    CHECK_DDE(direct.accept(CYLINDERS,&six,1,1000));
    CHECK_DDE(direct.accept(CYL6,correction,2,1000));
    CHECK_DDE(direct.accept(SOC,&soc,1,1000));
    Sample d={};
    direct.exportValues(d,1100);
    CHECK_DDE(d.cylCount==6 && d.injMask==32 && d.injCorr[5]>.999 && d.injCorr[5]<1.001);
    CHECK_DDE((d.valid&ds_valid::SOC) && d.battSocPct==80);
    const unsigned char four=4, eight=8;
    CHECK_DDE(!direct.accept(CYLINDERS,&eight,1,1200) && direct.cylinders()==6);
    CHECK_DDE(direct.accept(CYLINDERS,&four,1,1200) && direct.accept(CYLINDERS,&six,1,1300));
    direct.exportValues(d,1400);
    CHECK_DDE(!d.injMask);
    return true;
}

static bool batteryPackets() {
    using namespace power;
    const unsigned ids[]={0x0F2C80,0x0F28E0};
    for (unsigned i=0;i<sizeof(ids)/sizeof(ids[0]);++i) {
        Cache c={}; Sample u={};
        c.engine=identify(0x12,ids[i]);
        CHECK_DDE(c.field(BAT) && c.field(BAT)->did==0xAC46);
        CHECK_DDE(c.field(SOC) && c.field(SOC)->did==0xAC39);
        unsigned char ibs[]={0x36,0xb0,0xff,0x88,0xfb,0};  // 14 V, -6 A, -5 C
        unsigned char soc[26]={81,0};
        CHECK_DDE(!c.accept(BAT,ibs,6,1000) && !c.accept(AMPS,ibs,6,1000));
        CHECK_DDE(!c.accept(BAT_TEMP,ibs,6,1000) && !c.accept(SOC,soc,26,1000));
        soc[1]=101;
        CHECK_DDE(!c.accept(SOC,soc,26,1000));
        ibs[5]=1; soc[1]=100;
        CHECK_DDE(!c.accept(BAT,ibs,5,1000) && !c.accept(SOC,soc,25,1000));
        CHECK_DDE(c.accept(BAT,ibs,6,1000) && c.accept(AMPS,ibs,6,1000));
        CHECK_DDE(c.accept(BAT_TEMP,ibs,6,1000) && c.accept(SOC,soc,26,1000));
        c.exportValues(u,1100);
        CHECK_DDE(u.valid==(ds_valid::VOLTAGE|ds_valid::CURRENT|ds_valid::BATT_TEMP|ds_valid::SOC));
        CHECK_DDE(u.battV>13.99 && u.battV<14.01 && u.battTempC==-5 && u.battSocPct==81);
        CHECK_DDE(u.battCurrentA>-6.01 && u.battCurrentA<-5.99);
    }
    return true;
}

static bool petrol() {
    using namespace power;
    Cache c={}; Sample u={};
    c.engine=identify(0x12,0x0F13F0);
    CHECK_DDE(c.engine && !strcmp(c.engine->name,"MEVD172") && !c.engine->indirect);
    const unsigned char rpm[]={0x1f,0x40}, rail[]={0x4e,0x20}, amps[]={0x25,0x1c};
    const unsigned char batt[]={0x36,0xb0}, temp=96, roughness[]={0xff,0x9c};
    CHECK_DDE(c.accept(RPM,rpm,2,1000) && c.accept(RAIL,rail,2,1000));
    CHECK_DDE(c.accept(BAT,batt,2,1000) && c.accept(AMPS,amps,2,1000));
    CHECK_DDE(c.accept(BAT_TEMP,&temp,1,1000) && c.accept(CYL1,roughness,2,1000));
    CHECK_DDE(!c.accept(DIFF,rpm,2,1000) && !c.accept(SOOT,rpm,2,1000));
    c.exportValues(u,1100);
    CHECK_DDE(u.rpm==2000 && u.railBar>99.99 && u.railBar<100.01 && u.battTempC==24);
    CHECK_DDE(u.battV>13.99 && u.battV<14.01 && u.battCurrentA>-10.01 && u.battCurrentA<-9.99);
    CHECK_DDE(u.injMask==1 && u.injCorr[0]<-.631 && u.injCorr[0]>-.633);
    CHECK_DDE(!(u.valid&(ds_valid::DIFF|ds_valid::SOOT|ds_valid::REGEN)));
    Cache classic={}; Sample m={};
    classic.engine=identify(0x12,0x0F13E0);
    const unsigned char negative=0xf6;
    CHECK_DDE(classic.engine && classic.accept(BAT_TEMP,&negative,1,1000));
    CHECK_DDE(!classic.accept(AMPS,amps,2,1000));
    classic.exportValues(m,1100);
    CHECK_DDE(m.battTempC==-10 && (m.valid&ds_valid::BATT_TEMP) && !(m.valid&ds_valid::CURRENT));
    return true;
}

static bool secondary() {
    using namespace power;
    Cache c={}; Sample u={};
    c.engine=identify(0x12,0x0F1380);
    c.second=identify(0x13,0x0F1380);
    CHECK_DDE(c.engine && c.second && !strcmp(c.engine->name,"MSD87_R0") && !strcmp(c.second->name,"MSD87_L0"));
    CHECK_DDE(c.cylinders()==12 && c.source(CYL6)==c.engine && c.source(CYL7)==c.second);
    CHECK_DDE(c.field(CYL7) && c.field(CYL7)->did==0x4A30 && c.field(CYL7)->width==-4);
    const unsigned char negative[]={0xff,0xff,0xff,0xf8}, positive[]={0,0,0,4};
    CHECK_DDE(c.accept(CYL7,negative,4,1000) && c.accept(CYL12,positive,4,1000));
    c.exportValues(u,1100);
    CHECK_DDE(u.cylCount==12 && u.injMask==((1u<<6)|(1u<<11)));
    CHECK_DDE(u.injCorr[6]>-1.91 && u.injCorr[6]<-1.90 && u.injCorr[11]>.95 && u.injCorr[11]<.96);
    return true;
}

static bool transmissions() {
    using namespace power;
    struct Packet { unsigned id, did, size, offset, raw; int expected; };
    const Packet cases[]={
        {0x0F14B8,0xDA12,2,0,128,80},  // ZF 8HP
        {0x0F1C80,0x403D,1,0,123,83},  // Aisin
        {0x0F23A0,0x4092,2,0,137,77},  // byte 0 of two
        {0x0F1870,0xDE30,130,24,79,79} // DCT clutch oil
    };
    for (unsigned i=0;i<sizeof(cases)/sizeof(cases[0]);++i) {
        Cache c={}; Sample u={};
        c.engine=identify(0x12,0x0F1F90);
        const Packet& p=cases[i];
        c.gearbox=identify(0x18,p.id);
        CHECK_DDE(c.gearbox && c.source(GBOX)==c.gearbox);
        const Field* f=c.field(GBOX);
        CHECK_DDE(f && f->did==p.did && f->offset==p.offset && f->size==p.size);
        CHECK_DDE(f->bytes() && f->offset+f->bytes()<=p.size);
        unsigned char b[131]={0};
        b[p.offset+f->bytes()-1]=(unsigned char)p.raw;
        CHECK_DDE(!c.accept(GBOX,b,p.size-1,1000) && !c.accept(GBOX,b,p.size+1,1000));
        CHECK_DDE(c.accept(GBOX,b,p.size,1000));
        c.exportValues(u,1100);
        CHECK_DDE((u.valid&ds_valid::EGS_OIL) && u.egsOilC==p.expected);
    }
    return true;
}

static bool extraData() {
    using namespace power;
    Cache c={}; Sample u={};
    c.engine=identify(18,0x0F1D20);
    CHECK_DDE(c.field(HISTORY) && c.field(HISTORY)->did==0x4023);
    unsigned char b[28]={106,93}; b[17]=80; b[18]=81;
    CHECK_DDE(!c.accept(HISTORY,b,27,1000));
    CHECK_DDE(c.accept(HISTORY,b,28,1000));
    c.exportValues(u,1100);
    CHECK_DDE(u.battSocPct==80 && (u.valid&ds_valid::SOC));
    int capacity,health,last;
    c.history(1100,capacity,health,last);
    CHECK_DDE(capacity==106 && health==93 && last==81);
    const unsigned char direct=140;
    CHECK_DDE(c.accept(SOC,&direct,1,1200));
    c.exportValues(u,1300);
    CHECK_DDE(u.battSocPct==70);
    c.engine=identify(18,0x0F1A20);
    c.second=identify(19,0x0F1A20);
    CHECK_DDE(c.cylinders()==8 && c.field(CYL2)->did==0x4A46 && c.field(CYL8)->did==0x4A35);
    CHECK_DDE(c.source(CYL4)==c.engine && c.source(CYL5)==c.second);
    Cache t={}; t.gearbox=identify(24,0x0F2380);
    const unsigned char tc[]={1,64};
    CHECK_DDE(t.gearbox && t.gearbox->box==3 && t.accept(GBOX,tc,2,1000));
    t.exportValues(u,1100);
    CHECK_DDE(u.egsOilC==80);
    return true;
}

static bool run() {
    if (!identification() || !d70Regression() || !dieselVariants() || !petrol()
        || !batteryPackets() || !secondary() || !transmissions() || !extraData()) return false;
    puts("DS_D70_OK");
    return true;
}
#undef CHECK_DDE
}

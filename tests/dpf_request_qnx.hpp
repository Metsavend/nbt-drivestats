/* SPDX-License-Identifier: GPL-3.0-only
 * Synthetic fixtures only. The test binary has no physical diagnostic link. */
#pragma once
#include "../src/engine/dpf_request.hpp"
namespace dpf_test {
using namespace ds_regen;
using namespace dpf_service;
#define REGEN_TEST(x) do { if (!(x)) { printf("DS_REGEN_FAIL line=%d %s\n",__LINE__,#x); return false; } } while(0)
struct Simulator {
    unsigned id,request,lock,mode,interrupt,speed,fuel,soot;
    int bad,fail,writes,reads,delay,err,layout;
    unsigned groupId;
    long long t;
    unsigned char prev[100];
    void init(unsigned engine) {
        memset(this,0,sizeof(*this)); id=engine; t=1000;
        fuel=kind(id)==BLOCK_94 ? 3500 : 18500; soot=1530;
    }
    long long time() const { return t; }
    int guard(long long when) const {
        return !fresh(when,t) ? STALE : bad==10 ? NOT_PARKED : NONE;
    }
    unsigned identity() const { return bad==11 ? 0x0f1d20 : id; }
    bool waitForUpdate(long long) {
        ++delay; t+=3000;
        return bad!=13;
    }
    static void put(unsigned char* b,unsigned w) { b[0]=w>>8;b[1]=w; }
    int call(unsigned char* q,int n,unsigned char* b,int cap) {
        ++reads; t+=41;
        const Kind k=kind(id); const bool d9=k==BLOCK_94;
        memset(b,0,cap);
        if (q[0]==0x2c) {
            if (n<4 || q[2]!=0xf3 || q[3]!=3) ++err;
            if (q[1]==1) {
                groupId=word(q+4);
                if (groupId==(d9?0x43ffu:0x44bbu)) {
                    if (n!=20 || word(q+8)!=(d9?0x4261u:0x467eu) ||
                        word(q+12)!=(d9?0x4402u:0x44c2u) || word(q+16)!=(d9?0x4401u:0x44c0u)) ++err;
                } else if (groupId!=(d9?0x4462u:0x4c14u) || n!=16 ||
                    word(q+8)!=(d9?0x4320u:0x4458u) || word(q+12)!=(d9?0x43e7u:0x44b9u)) ++err;
            } else if (q[1]!=3 || n!=4) ++err;
            memcpy(b,q,4);b[0]=0x6c;
            return bad==1 ? -1 : 4;
        }
        if (q[0]==0x22 && n==3 && word(q+1)==0xf303) {
            memcpy(b,q,3); b[0]=0x62;
            if (groupId==(d9?0x43ffu:0x44bbu)) {
                b[3]=request; put(b+6,mode); b[8]=lock; put(b+9,interrupt);
                return bad==2?10:11;
            }
            put(b+3,speed); put(b+5,fuel); put(b+7,soot);
            return bad==3?8:9;
        }
        if (q[0]==0x19) {
            if (n!=3 || q[1]!=2 || q[2]!=1) ++err;
            b[0]=0x59; b[1]=2; b[2]=0xff;
            return bad==4?7:bad==5?4:3;
        }
        if (q[0]==0x22 && n==3 && word(q+1)==0x5fb4) {
            if (bad==16) t+=1100;
            if (k==SELECTED_FIELD || cap<100) {++err; return -1;}
            int len=d9?100:99;
            for (int j=0;j<len;++j) b[j]=(unsigned char)(j*31+29);
            b[0]=0x62; b[1]=0x5f; b[2]=0xb4;
            put(b+42,1450); put(b+44,bad==14?3540:1570); put(b+46,writes?20000:145);
            memset(b+66,0,4);if (bad==6) b[68]=1;
            memcpy(prev,b,len);
            return bad==7?len-1:len;
        }
        if (q[0]!=0x2e) {++err;return -1;}
        ++writes;
        if (n!=(k==BLOCK_83?99:100) || q[1]!=0x5f || q[2]!=0xb4) ++err;
        if (k==SELECTED_FIELD) {
            for (int i=3;i<n;++i) {
                unsigned expected=i==3?4:i==4?6:i==5?5:i==48?78:i==49?32:0;
                if (q[i]!=expected) ++err;
            }
        } else {
            const int pos=writes==1?46:44;
            if (word(q+pos)!=(writes==1?20000u:3300u)) ++err;
            for (int j=3;j<n;++j) if (j!=pos && j!=pos+1 && q[j]!=prev[j]) ++err;
        }
        if (bad==8 || (bad==12 && writes==2)) return -1;
        if (bad==9) { b[0]=0x7f;b[1]=0x2e;b[2]=0x21;return 3; }
        b[0]=0x6e;b[1]=0x5f;b[2]=bad==15?0xb5:0xb4;return 3;
    }
};
static bool run() {
    Simulator io={}; Status live={};
    bool sent=false; unsigned supported=0;
    long long id=0;
    unlink(kReq);unlink(kReply);
    REGEN_TEST(!publish(0) && publish(108) && !publish(109) && take(id) && id==108 && !take(id));
    REGEN_TEST(reply(108,ACCEPTED) && readResult(109)==NONE && readResult(108)==ACCEPTED);
    unlink(kReply);
    for (unsigned i=0;i<sizeof(power::routes)/sizeof(power::routes[0]);++i) {
        const power::Route& r=power::routes[i];
        if (r.address!=0x12) continue;
        io.init(r.id); memset(&live,0,sizeof(live));
        int result=execute(io,r.id,1000,live,sent);
        if (power::profiles[r.index].family!=1) {
            REGEN_TEST(result==UNSUPPORTED && !sent && !io.writes && !io.reads);continue;
        }
        ++supported;
        bool d9=kind(r.id)==BLOCK_94;
        REGEN_TEST(result==ACCEPTED && sent && !io.err && io.writes==(d9?2:1) && io.delay==(d9?1:0));
        for (int b=1;b<=16;++b) {
            if ((b==6 || b==7 || b==16) && kind(r.id)==SELECTED_FIELD) continue;
            if (b>=12 && b<=14 && !d9) continue;
            io.init(r.id);io.bad=b;
            int expect=b==4?FAULT:b==8||b==12||b==13||b==15?UNKNOWN:b==9?REJECTED:
                       b==10?NOT_PARKED:b==14?BLOCKED:b==11||b==6||b==7?UNSUPPORTED:STALE;
            REGEN_TEST(execute(io,r.id,1000,live,sent)==expect && !io.err);
            REGEN_TEST(io.writes==(b==12?2:(b==8 || b==9 || b==13 || b==15)?1:0));
            REGEN_TEST(sent==(io.writes>0));
        }
        io.init(r.id);io.speed=1;
        REGEN_TEST(execute(io,r.id,1000,live,sent)==NOT_PARKED && !sent);
        io.init(r.id);io.fuel=100;
        REGEN_TEST(execute(io,r.id,1000,live,sent)==LOW_FUEL && !sent);
        io.init(r.id);io.mode=2;
        REGEN_TEST(execute(io,r.id,1000,live,sent)==ACTIVE && !sent);
        io.init(r.id);io.request=4;
        REGEN_TEST(execute(io,r.id,1000,live,sent)==WAITING && !sent);
        io.init(r.id);io.lock=3;
        REGEN_TEST(execute(io,r.id,1000,live,sent)==BLOCKED && !sent);
        io.init(r.id);io.t=10000;
        REGEN_TEST(execute(io,r.id,1000,live,sent)==STALE && !sent);
        for(unsigned j=0;j<=8;++j) {
            io.init(r.id);io.request=j;
            REGEN_TEST(measure(io,kind(r.id),live));
            REGEN_TEST(live.state(io.t)==(j>6?STATE_UNKNOWN:j>=(d9?1:4)?STATE_REQUESTED:STATE_INACTIVE));
            if (j>6) REGEN_TEST(live.inhibit(io.t)==STALE);
        }
        io.init(r.id);io.mode=2;
        REGEN_TEST(measure(io,kind(r.id),live) && live.state(io.t)==STATE_ACTIVE);
        io.mode=0;io.interrupt=4;
        REGEN_TEST(measure(io,kind(r.id),live) && live.state(io.t)==STATE_INTERRUPTED);
        io.lock=1;
        REGEN_TEST(measure(io,kind(r.id),live) && live.state(io.t)==STATE_BLOCKED);
        REGEN_TEST(live.state(io.t+5001)==STATE_UNKNOWN);
        io.lock=0;io.interrupt=0;
        REGEN_TEST(measure(io,kind(r.id),live) && live.state(io.t)==STATE_INACTIVE && !io.writes);
    }
    REGEN_TEST(supported==22);
    printf("DS_REGEN_OK diesel_ids=%u\n",supported);
    return true;
}
#undef REGEN_TEST
}

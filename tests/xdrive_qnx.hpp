/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "../src/engine/xdrive.hpp"
#include "../src/common/ds_dpf_clock.hpp"
#include <stdio.h>
#include <string.h>

namespace xdrive_test {
struct Mock {
    unsigned id,ids,calls,latency;
    long long ms;
    unsigned did[4];
    int length[4];
    unsigned char data[4][8];
    void init(unsigned type) {
        memset(this,0,sizeof(*this)); id=type; latency=30; ms=10000;
    }
    unsigned identity() { ++ids; return id; }
    long long time() const { return ms; }
    int read(unsigned d,unsigned char* out,unsigned cap) {
        ++calls; ms+=latency;
        for (int i=0;i<4;i++) if (did[i]==d && length[i]>0 && (unsigned)length[i]<=cap) {
            memcpy(out,data[i],length[i]); return length[i];
        }
        return -1;
    }
    void pair(int row,unsigned d,unsigned value) {
        did[row]=d; length[row]=2;
        data[row][0]=value>>8; data[row][1]=value;
    }
    void one(int row,unsigned d,unsigned value) {
        did[row]=d; length[row]=1; data[row][0]=value;
    }
};
#define XCHECK(x) do { if (!(x)) { printf("DS_XDRIVE_FAIL line=%d %s\n",__LINE__,#x); return false; } } while(0)
static bool run() {
    using namespace xdrive;
    XCHECK(ds_dpf::focus(90,8)==ds_dpf::XRAY && ds_dpf::focus(95,0)==ds_dpf::XRAY);
    XCHECK(!ds_dpf::fast(ds_dpf::XRAY) && !ds_dpf::visible(95,0));
    Mock io;
    Monitor m;
    io.init(0);
    XCHECK(!m.poll(io) && !m.poll(io) && io.ids==1 && !io.calls);
    io.ms+=60001; io.id=0x0F9990;
    XCHECK(!m.poll(io) && !m.poll(io) && io.ids==2 && !io.calls);
    io.init(0x0F1480); m=Monitor();
    io.pair(0,0x4003,2820); io.length[0]=3; io.data[0][2]=1;
    io.pair(1,0x4002,2900); io.length[1]=4; io.data[1][2]=0x20; io.data[1][3]=1;
    XCHECK(m.poll(io) && m.family==LMV_01 && io.calls==2 && io.ids==1);
    XCHECK(m.sample.nm==320 && m.sample.pct==80 && m.sample.fresh(io.ms));
    XCHECK(m.sample.at==io.ms-2*io.latency && m.sample.fresh(m.sample.at+2000));
    XCHECK(!m.sample.fresh(m.sample.at+2001) && !m.sample.fresh(m.sample.at-1));
    m.leave(); XCHECK(!m.sample.fresh(io.ms) && m.sample.nm==EMPTY);
    io.data[0][2]=10; io.data[1][2]=127;
    XCHECK(m.poll(io) && m.sample.nm==320 && m.sample.pct<0 && io.ids==1);
    io.data[1][2]=0x20; io.data[1][3]=0;
    XCHECK(m.poll(io) && m.sample.nm==320 && m.sample.pct<0);
    io.data[1][3]=1; io.length[1]=3;
    XCHECK(m.poll(io) && m.sample.nm==320 && m.sample.pct<0);
    io.length[1]=4; io.data[0][2]=15;
    XCHECK(m.poll(io) && m.sample.nm==EMPTY && m.sample.pct<0);
    io.data[0][2]=2; io.latency=180;
    XCHECK(m.poll(io) && m.sample.nm==EMPTY && m.sample.pct<0);
    io.latency=30; io.length[0]=2;
    XCHECK(m.poll(io) && m.sample.nm==EMPTY);
    unsigned old=io.calls;
    XCHECK(m.poll(io) && io.calls==old);
    io.ms+=2501; io.length[0]=3;
    XCHECK(m.poll(io) && m.sample.pct==80 && io.ids==1);
    Reading v;
    v.actual(0,0); XCHECK(v.nm==0 && v.pct<0);
    v.actual(0,400); XCHECK(v.nm==0 && v.pct==0);
    v=Reading(); v.actual(1200,1000); XCHECK(v.nm==300 && v.pct==120);
    v=Reading(); v.actual(500,-500); XCHECK(v.pct<0);
    v=Reading(); v.actual(4000,1); XCHECK(v.pct<0);
    for (int i=0;i<2;++i) {
        io.init(i?0x0F29E0:0x0F2180); m=Monitor();
        io.pair(0,0xDB32,1280); io.length[0]=8; io.data[0][3]=9;
        io.data[0][4]=6; io.data[0][5]=64; io.data[0][7]=32;
        XCHECK(m.poll(io) && m.family==(i?LMV_G70:LMV_G11) && io.calls==1);
        XCHECK(m.sample.nm==320 && m.sample.pct==80);
        io.data[0][0]=0xFE; io.data[0][1]=0x0C;
        XCHECK(m.poll(io) && m.sample.nm==-125 && m.sample.pct<0);
        io.data[0][0]=0; io.data[0][1]=5; io.data[0][4]=0; io.data[0][5]=8;
        XCHECK(m.poll(io) && m.sample.nm==1 && m.sample.pct==63);
        io.data[0][6]=1; XCHECK(m.poll(io) && m.sample.nm==1 && m.sample.pct<0);
        io.data[0][2]=255; XCHECK(m.poll(io) && m.sample.nm==EMPTY);
        io.length[0]=7; io.data[0][2]=0; XCHECK(m.poll(io) && m.sample.nm==EMPTY);
    }
    io.init(0x0F2190); m=Monitor();
    io.pair(0,0x401D,320); io.one(1,0x401F,2);
    io.pair(2,0xDB31,400); io.one(3,0x4020,32);
    XCHECK(m.poll(io) && m.family==LMV_F45 && io.calls==4);
    XCHECK(m.sample.nm==320 && m.sample.pct==80);
    io.pair(2,0xDB31,0); XCHECK(m.poll(io) && m.sample.nm==320 && m.sample.pct<0);
    io.one(1,0x401F,8); XCHECK(m.poll(io) && m.sample.nm==EMPTY);
    io.one(1,0x401F,10); io.pair(0,0x401D,65535); XCHECK(m.poll(io) && m.sample.nm==EMPTY);
    io.init(0x0F29D0); m=Monitor();
    io.pair(0,0x4022,400); io.one(1,0x4020,32);
    XCHECK(m.poll(io) && m.family==LMV_U06 && io.calls==2);
    XCHECK(m.sample.nm==400 && m.sample.pct<0);
    io.data[1][0]=255; XCHECK(m.poll(io) && m.sample.nm==EMPTY && m.sample.pct<0);
    puts("DS_XDRIVE_OK profiles=5 paired=4 target_only=1");
    return true;
}
#undef XCHECK
}

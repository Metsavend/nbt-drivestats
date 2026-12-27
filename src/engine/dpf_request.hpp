/* SPDX-License-Identifier: GPL-3.0-only
 * On-road service request, separate from the automatic measurement loop.
 * One known engine profile and one live transport per confirmed action.
 * There is no stationary service burn, lock reset or replacement routine.
 */
#pragma once
#include "../common/ds_regen.hpp"
#include "powertrain.hpp"

namespace dpf_service {
using namespace ds_regen;
enum Kind { NO_PROFILE, SELECTED_FIELD, BLOCK_83, BLOCK_94 };

inline Kind kind(unsigned id) {
    const power::Profile* p=power::identify(0x12,id);
    if (!p || p->family!=1 || !p->fields[power::DIFF].did) return NO_PROFILE;
    const char* n=p->name;
    if (!strcmp(n,"D70BX7A0") || !strcmp(n,"D75BX7A0") || !strcmp(n,"D72N47A0") ||
        !strcmp(n,"D73N57A0") || !strcmp(n,"D73N57E0")) return SELECTED_FIELD;
    if (!strcmp(n,"D83BX7C0")) return BLOCK_83;
    if (!strcmp(n,"D94BX7A0")) return BLOCK_94;
    return NO_PROFILE;
}
inline unsigned word(const unsigned char* p) { return (unsigned(p[0])<<8)|p[1]; }
struct Status {
    unsigned mode,request,lock,interrupt;
    long long at;
    bool stoppedEarly,unrecognized;
    State state(long long now) const {
        if (at<=0 || now<at || now-at>5000) return STATE_UNKNOWN;
        if (mode&2u) return STATE_ACTIVE;
        if (lock) return STATE_BLOCKED;
        if (stoppedEarly) return STATE_INTERRUPTED;
        if (unrecognized) return STATE_UNKNOWN;
        return request ? STATE_REQUESTED : STATE_INACTIVE;
    }
    bool decode(Kind k,const unsigned char* raw,int n,long long now) {
        if (!k || !raw || n!=8 || now<=0 || raw[0]==255 || raw[5]==255 ||
            word(raw+6)==65535 || (word(raw+1)==65535 && word(raw+3)==65535)) return false;
        const unsigned m=(word(raw+1)<<16)|word(raw+3), intr=word(raw+6);
        // The interruption word is a set of reasons. Only call a cycle
        // interrupted if we observed it running and saw a new indication.
        const bool recent=at>0 && now>=at && now-at<=5000;
        stoppedEarly=recent && !(m&2u) && intr &&
                     (stoppedEarly || ((mode&2u) && (intr&~interrupt)));
        mode=m; interrupt=intr; lock=raw[5]; unrecognized=raw[0]>6;
        request=raw[0]>=(k==BLOCK_94 ? 1 : 4) && raw[0]<=6;
        at=now; return true;
    }
    int inhibit(long long now) const {
        State v=state(now);
        if (v==STATE_UNKNOWN) return STALE;
        if (v==STATE_ACTIVE) return ACTIVE;
        if (v==STATE_BLOCKED) return BLOCKED;
        if (request) return WAITING;
        if (v==STATE_INTERRUPTED) return BLOCKED;
        return NONE;
    }
};

struct Signal { unsigned short id; unsigned char size; };
// Read a complete dynamic list. Never consume a previous tester's list
// after a rejected definition or a partial or out-of-order response.
template<class IO>
bool group(IO& io,const Signal* fields,unsigned count,unsigned char* data,unsigned len) {
    if (!count || count>6 || !fields || !data || len>24) return false;
    unsigned char clear[]={0x2c,3,0xf3,3}, set[28]={0x2c,1,0xf3,3};
    unsigned char get[]={0x22,0xf3,3}, rsp[40];
    unsigned width=0;
    for (unsigned i=0;i<count;++i) {
        unsigned j=4+4*i;
        set[j]=fields[i].id>>8; set[j+1]=fields[i].id&255;
        set[j+2]=1; set[j+3]=fields[i].size; width+=set[j+3];
    }
    if (width!=len) return false;
    int n=io.call(clear,sizeof(clear),rsp,sizeof(rsp));
    if (!(n==4 && !memcmp(rsp,"\x6c\x03\xf3\x03",4)) &&
        !(n==3 && !memcmp(rsp,"\x7f\x2c\x31",3))) return false;
    n=io.call(set,4+4*count,rsp,sizeof(rsp));
    if (n!=4 || memcmp(rsp,"\x6c\x01\xf3\x03",4)) return false;
    n=io.call(get,sizeof(get),rsp,sizeof(rsp));
    if (n!=(int)(len+3) || memcmp(rsp,"\x62\xf3\x03",3)) return false;
    memcpy(data,rsp+3,len); return true;
}
template<class IO>
bool measure(IO& io,Kind k,Status& status) {
    static const Signal regular[]={{0x44bb,1},{0x467e,4},{0x44c2,1},{0x44c0,2}};
    static const Signal d94[]={{0x43ff,1},{0x4261,4},{0x4402,1},{0x4401,2}};
    unsigned char b[8];
    return k && group(io,k==BLOCK_94?d94:regular,4,b,sizeof(b)) && status.decode(k,b,sizeof(b),io.time());
}

template<class IO>
int preflight(IO& io,unsigned id,Kind k,Status& status) {
    if (!k || io.identity()!=id) return UNSUPPORTED;
    if (!measure(io,k,status)) return STALE;
    int block=status.inhibit(io.time());
    if (block) return block;
    // Refuse a missing or incomplete fault report, or any currently
    // failing engine diagnostic. Never clear a fault to make a request.
    unsigned char q[]={0x19,0x02,0x01},r[256];
    int n=io.call(q,sizeof(q),r,sizeof(r));
    if (n<3 || r[0]!=0x59 || r[1]!=2 || !(r[2]&1) || (n-3)%4) return STALE;
    if (n>3) return FAULT;
    return NONE;
}

template<class IO>
int ready(IO& io,Kind k,long long received) {
    static const Signal regular[]={{0x4c14,2},{0x4458,2},{0x44b9,2}};
    static const Signal d94[]={{0x4462,2},{0x4320,2},{0x43e7,2}};
    unsigned char b[6];
    if (!group(io,k==BLOCK_94?d94:regular,3,b,sizeof(b))) return STALE;
    if (word(b)!=0) return NOT_PARKED;
    unsigned fuel=word(b+2),soot=word(b+4);
    if (fuel==65535 || (k==BLOCK_94 && fuel>12500) || soot==65535) return STALE;
    if (fuel<(k==BLOCK_94 ? 1000u : 5245u)) return LOW_FUEL;
    // Never lower a D94 soot estimate with the workshop procedure.
    if (k==BLOCK_94 && soot>3300) return BLOCKED;
    return io.guard(received);
}

// The five DDE7 programs use a sparse, single-field message. D83 and
// D94 require their own exact block lengths and a freshly read image.
// A changed or unknown layout fails closed, without sending a write.
template<class IO>
int prepare(IO& io,Kind k,bool second,unsigned char* msg,int& length) {
    if (!k || (second && k!=BLOCK_94)) return UNSUPPORTED;
    length=k==BLOCK_83?99:100;
    memset(msg,0,100);
    if (k==SELECTED_FIELD) {
        msg[3]=4; msg[4]=6; msg[5]=5;
        msg[48]=0x4e; msg[49]=0x20;
    } else {
        unsigned char read[]={0x22,0x5f,0xb4}, b[160];
        int n=io.call(read,sizeof(read),b,sizeof(b));
        if (n<3 || memcmp(b,"\x62\x5f\xb4",3)) return STALE;
        if (n!=length) return UNSUPPORTED;
        // The documented encoder zeroes these reserved bytes. Do not
        // discard unexpected nonzero data from a different layout.
        if (word(b+66) || word(b+68)) return UNSUPPORTED;
        if (k==BLOCK_94 && (word(b+44)>3300 || word(b+42)>3300)) return BLOCKED;
        if (word(b+46)==65535) return STALE;
        if (!second && word(b+46)>=20000) return WAITING;
        if (second && word(b+46)!=20000) return UNKNOWN;
        memcpy(msg,b,n);
        if (second) { msg[44]=0x0c; msg[45]=0xe4; }
        else { msg[46]=0x4e; msg[47]=0x20; }
    }
    msg[0]=0x2e; msg[1]=0x5f; msg[2]=0xb4;
    return NONE;
}

template<class IO>
int execute(IO& io,unsigned id,long long received,Status& status,bool& sent) {
    sent=false;
    const Kind k=kind(id);
    if (!k) return UNSUPPORTED;
    for (unsigned step=0;step<(k==BLOCK_94?2u:1u);++step) {
        int result=io.guard(received);
        if (!result) result=preflight(io,id,k,status);
        // D94 can become pending after the first command. Do not
        // continue writing once the unit reports a pending request.
        if (step && result==WAITING) return ACCEPTED;
        const long long safetyStart=io.time();
        if (!result) result=ready(io,k,received);
        unsigned char msg[100],ack[16];
        int length=0;
        if (!result) result=prepare(io,k,step!=0,msg,length);
        if (!result) result=io.guard(received);
        const long long now=io.time();
        if (!result && (now<safetyStart || now-safetyStart>1000 ||
                        now<status.at || now-status.at>2000)) result=STALE;
        if (result) return step?UNKNOWN:result;
        sent=true;
        const int n=io.call(msg,length,ack,sizeof(ack));
        if (n==3 && ack[0]==0x7f && ack[1]==0x2e) return step?UNKNOWN:REJECTED;
        if (n!=3 || memcmp(ack,"\x6e\x5f\xb4",3)) return UNKNOWN;
        if (k==BLOCK_94 && step==0 && !io.waitForUpdate(received)) return UNKNOWN;
    }
    return ACCEPTED;
}
}

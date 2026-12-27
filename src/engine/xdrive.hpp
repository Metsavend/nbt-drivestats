/* SPDX-License-Identifier: GPL-3.0-only
 * xDrive torque monitor. The only transport operations are identity and
 * measurement reads. Each sample starts empty and belongs to one poll.
 */
#pragma once
namespace xdrive {
enum { ADDRESS=0x19, PERIOD=500, MAX_SPAN=350, MAX_AGE=2000, EMPTY=-99999 };
enum Family { NONE, LMV_01, LMV_F45, LMV_G11, LMV_G70, LMV_U06 };

inline Family identify(unsigned id) {
    switch (id) {
    case 0x0F1480: return LMV_01;
    case 0x0F2190: return LMV_F45;
    case 0x0F2180: return LMV_G11;
    case 0x0F29E0: return LMV_G70;
    case 0x0F29D0: return LMV_U06;
    default: return NONE;
    }
}

inline int word(const unsigned char* b) { return b[0]*256+b[1]; }
inline int signedWord(const unsigned char* b) {
    int w=word(b);
    return w>=32768?w-65536:w;
}

// Restrictive compatibility filter for the two torque qualifiers. The
// named states were verified for LMV_01. On the other controllers the
// fields are numeric only. Leave unfamiliar states blank.
inline bool available(int q) { return q==1 || q==2 || q==9 || q==10; }
inline bool applying(int q) { return q==0x20; }
inline bool plausible(int quarters) { return quarters>=-24000 && quarters<=24000; }
inline int roundNm(int quarters) {
    return quarters<0?-((-quarters+2)/4):(quarters+2)/4;
}
struct Reading {
    int nm,pct;
    long long at;
    Reading(): nm(EMPTY),pct(-1),at(0) {}
    bool fresh(long long t) const { return at>0 && t>=at && t-at<=MAX_AGE; }
    void actual(int q,int targetQ) {
        nm=EMPTY; pct=-1;
        if (!plausible(q)) return;
        nm=roundNm(q);
        if (q<0 || targetQ<=0 || !plausible(targetQ)) return;
        // Use the unrounded quarter-Nm samples for the ratio. Values
        // above 100% can be real during a drop in requested torque.
        int v=(100*q+targetQ/2)/targetQ;
        if (v<=999) pct=v;
    }
};

template<class IO>
inline Reading measure(IO& io,Family family) {
    unsigned char a[32],b[32],qa[32],qb[32];
    Reading r;
    const long long start=io.time();
    switch (family) {
    case LMV_01:
        if (io.read(0x4003,a,sizeof(a))==3 && available(a[2])) {
            int target=0;
            if (io.read(0x4002,b,sizeof(b))==4 && applying(b[2]) && b[3]==1)
                target=(word(b)-2500)*4;
            r.actual((word(a)-2500)*4,target);
        }
        break;
    case LMV_G11:
    case LMV_G70:
        if (io.read(0xDB32,a,sizeof(a))==8 && available(word(a+2)))
            r.actual(signedWord(a),applying(word(a+6))?signedWord(a+4):0);
        break;
    case LMV_F45:
        // 401D is estimated by this controller. The F056 signal map
        // defines 02 and 0A for a usable actual value. Never write DB31.
        if (io.read(0x401D,a,sizeof(a))==2 && io.read(0x401F,qa,sizeof(qa))==1 &&
            (qa[0]==2 || qa[0]==10)) {
            int target=0;
            if (io.read(0xDB31,b,sizeof(b))==2 && io.read(0x4020,qb,sizeof(qb))==1 &&
                applying(qb[0])) target=word(b)*4;
            r.actual(word(a)*4,target);
        }
        break;
    case LMV_U06:
        // This family has a request, but no confirmed actual-torque DID.
        if (io.read(0x4022,b,sizeof(b))==2 && io.read(0x4020,qb,sizeof(qb))==1 &&
            applying(qb[0]) && plausible(word(b)*4)) r.nm=word(b);
        break;
    default: return r;
    }
    const long long done=io.time();
    if (done<start || done-start>MAX_SPAN) r=Reading();
    r.at=start;
    return r;
}

struct Monitor {
    unsigned id,failures;
    long long retry;
    Family family;
    Reading sample;
    Monitor():id(0),failures(0),retry(0),family(NONE) {}
    void leave() { sample=Reading(); }
    bool supported() const { return family!=NONE; }
    template<class IO> bool poll(IO& io) {
        if (io.time()<retry) return supported();
        if (!id) {
            id=io.identity();
            if (!id) { retry=io.time()+60000; return false; }
            family=identify(id);
        }
        if (!supported()) return false;
        sample=measure(io,family);
        if (sample.nm!=EMPTY) { failures=0; retry=0; }
        else if (++failures>=3) { retry=io.time()+2500; failures=0; }
        return true;
    }
};
} // namespace xdrive

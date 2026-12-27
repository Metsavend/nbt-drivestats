/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdio.h>
#include <string.h>
#include <unistd.h>

namespace ds_clear {
/* A page focus or poll-rate event must never replace a diagnostic action.
   This mailbox is in volatile RAM. No retries on a lost response. */
static const char kReq[]="/fs/ram3/nbt-ds-clear.req";
static const char kReply[]="/fs/ram3/nbt-ds-clear.reply";
static const char kScan[]="/fs/ram3/nbt-ds-faults.txt";
static const long long kExpiry=12000;
struct Request { long long id; unsigned digest; };

inline bool publish(const char* path, const char* text) {
    char tmp[100];
    snprintf(tmp,sizeof(tmp),"%s.tmp",path);
    FILE* f=fopen(tmp,"w");
    if (!f) return false;
    bool ok=fputs(text,f)>=0;
    if (fclose(f)==0 && ok && rename(tmp,path)==0) return true;
    unlink(tmp); return false;
}
inline unsigned snapshot() {
    FILE* f=fopen(kScan,"r");
    if (!f) return 0;
    int state=0,done=0,total=0,n=0,bad=0,codes=0;
    char line[256];
    if (!fgets(line,sizeof(line),f) ||
        sscanf(line,"SCAN %d %d %d %d %d %d",&state,&done,&total,&n,&bad,&codes)!=6 ||
        state!=1 || done!=total || total<1 || n<1 || n>64 || bad<1 || bad>n || codes<bad) {
        fclose(f); return 0;
    }
    unsigned h=2166136261u;
    int count=0, faulty=0, records=0, expected=0;
    bool seen[256]={false};
    do {
        if (!strncmp(line,"ECU ",4)) {
            unsigned addr=0;
            if (expected || sscanf(line,"ECU %x %*s %*s %d",&addr,&expected)!=2 ||
                addr>255 || seen[addr] || expected<0 || expected>32) { h=0; break; }
            seen[addr]=true;
            ++count; if (expected) ++faulty;
        } else if (!strncmp(line,"DTC ",4)) {
            if (--expected<0) { h=0; break; }
            ++records;
        }
        for (const char* p=line;*p;++p) h=(h^(unsigned char)*p)*16777619u;
    } while (fgets(line,sizeof(line),f));
    if (ferror(f) || expected || count!=n || faulty!=bad || records!=codes) h=0;
    fclose(f); return h;
}
inline bool send(long long id,unsigned digest) {
    if (!digest || id<=0 || access(kReq,F_OK)==0) return false;
    char line[80]; snprintf(line,sizeof(line),"%lld %u\n",id,digest);
    return publish(kReq,line);
}
inline bool take(Request& r) {
    if (access(kReq,F_OK)!=0) return false;
    FILE* f=fopen(kReq,"r");
    if (!f) return false;
    const bool ok=fscanf(f,"%lld %u",&r.id,&r.digest)==2 && r.id>0;
    fclose(f);
    return unlink(kReq)==0 && ok;
}
inline bool matches(const Request& r,long long now) {
    return r.id>0 && now>=r.id && now-r.id<=kExpiry && r.digest && r.digest==snapshot();
}
inline void reply(long long id,const char* status,const char* message) {
    char line[224]; snprintf(line,sizeof(line),"%lld %s %s\n",id,status,message);
    if (id>0) publish(kReply,line);
}
inline bool result(long long id,char* msg,size_t cap,bool& done) {
    FILE* f=fopen(kReply,"r");
    if (!f) return false;
    char line[224],state[12]; long long rid=0; int offset=0;
    const bool ok=fgets(line,sizeof(line),f) && sscanf(line,"%lld %11s %n",&rid,state,&offset)==2 &&
                  rid==id && offset>0 && line[offset];
    fclose(f);
    if (!ok) return false;
    line[strcspn(line,"\r\n")]=0;
    snprintf(msg,cap,"%s",line+offset);
    done=strcmp(state,"BUSY")!=0;
    return true;
}
}

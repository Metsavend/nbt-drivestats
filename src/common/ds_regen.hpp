/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "ds_clear.hpp"

namespace ds_regen {
enum Result { NONE,ACCEPTED,REJECTED,BLOCKED,ACTIVE,UNSUPPORTED,NOT_PARKED,
              STALE,UNKNOWN,QUEUED,FAULT,UNAVAILABLE,LOW_FUEL,WAITING };
enum State { STATE_UNKNOWN,STATE_INACTIVE,STATE_REQUESTED,STATE_ACTIVE,
             STATE_BLOCKED,STATE_INTERRUPTED };
static const char kReq[]="/fs/ram3/nbt-ds-regen.req";
static const char kReply[]="/fs/ram3/nbt-ds-regen.reply";
static const long long kExpiry=8000;

// One confirmed button action per request. A lost acknowledgement must
// never queue another command. The worker consumes before any transport I/O.
inline bool publish(long long id) {
    if (id<=0 || access(kReq,F_OK)==0) return false;
    char line[64]; snprintf(line,sizeof(line),"request-road %lld\n",id);
    return ds_clear::publish(kReq,line);
}
inline bool take(long long& id) {
    id=0;
    FILE* f=fopen(kReq,"r");
    if (!f) return false;
    char extra=0;
    bool ok=fscanf(f,"request-road %lld %c",&id,&extra)==1 && id>0;
    fclose(f);
    return unlink(kReq)==0 && ok;
}
inline bool fresh(long long id,long long now) {
    return id>0 && now>=id && now-id<=kExpiry;
}
inline bool reply(long long id,int result) {
    char line[72]; snprintf(line,sizeof(line),"%lld %d\n",id,result);
    return id>0 && ds_clear::publish(kReply,line);
}
inline int readResult(long long id) {
    FILE* f=fopen(kReply,"r");
    if (!f) return NONE;
    long long uid=0; int value=NONE;
    char extra=0;
    bool ok=fscanf(f,"%lld %d %c",&uid,&value,&extra)==2 && uid==id && uid>0;
    fclose(f);
    return ok && value>=ACCEPTED && value<=WAITING ? value : NONE;
}
}

/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef NBT_DS_FAULT_TEXT_HPP
#define NBT_DS_FAULT_TEXT_HPP
#include <stdio.h>
#include <string.h>
#include "ds_catalog.hpp"
#include "bmw_dtc_db.hpp"
namespace ds_fault {
using namespace ds_catalog;

static const char* text(const Catalog& db, unsigned addr, unsigned f150, unsigned code,
                        bool et, const char*& label) {
    Match kind;
    const char* d = db.lookup(addr,f150,code,kind);
    if (d) {
        label = kind==EXACT ? (et ? "Tapne" : "Exact") : "ECU only";
        return d;
    }
    label = "";
    if (kind==AMBIGUOUS)
        return et ? "Mitu tahendust. Vajalik ECU variant." : "Multiple meanings. ECU variant needed.";
    if (kind==OTHER_VARIANT)
        return et ? "Selle ECU variandi kood puudub." : "Code not listed for this ECU variant.";
    // Preserve DriveStats' own language and prefix fallback. Neither identifies an exact controller match.
    for (unsigned i=0;i<sizeof(ds_dtc::kDb)/sizeof(ds_dtc::kDb[0]);++i) {
        const ds_dtc::Entry& row=ds_dtc::kDb[i];
        if (row.code==code) {
            label="Code only";
            return et ? row.et : row.en;
        }
    }
    label=kind==BAD_DB ? "No DB" : "Generic";
    return ds_dtc::lookup(code,et);
}

// Native iDrive lists are kept below the original 96 rows. Never split a fault
// between pages or truncate a long definition. A row is at most 37 ASCII bytes.
struct Rows {
    char row[96][64];
    int n, prevRow, nextRow, page, last;
    void reset() { n=page=last=0; prevRow=nextRow=-1; }
    static int wrap(const char* p, char (*out)[64]) {
        int nlines=0;
        while (*p) {
            while (*p==' ') ++p;
            if (!*p) break;
            int take=(int)strlen(p);
            if (take>34) {
                take=34;
                while (take>18 && p[take]!=' ') --take;
                if (p[take]!=' ') take=34;
            }
            if (out) snprintf(out[nlines],64,"   %.*s",take,p);
            p+=take;
            ++nlines;
        }
        return nlines;
    }
    void render(const Catalog& db, unsigned addr, unsigned f150, const unsigned* codes,
                const unsigned char* status, int count, int wanted, bool et) {
        reset();
        if (count<=0) {
            snprintf(row[n++],64,"%s",et ? "[OK] Veakoode ei leitud" : "[OK] No fault codes stored");
            return;
        }
        if (count>32) count=32;
        const char* desc[32];
        const char* labels[32];
        int pages[33]={0};
        int used=0;
        for (int i=0;i<count;++i) {
            desc[i]=text(db,addr,f150,codes[i],et,labels[i]);
            int lines=1+wrap(desc[i],0);
            if (used+lines>92) { pages[++last]=i; used=0; }
            used+=lines;
        }
        pages[last+1]=count;
        page=wanted<0 ? 0 : (wanted>last ? last : wanted);
        if (page>0) {
            prevRow=n;
            snprintf(row[n++],64,"%s",et ? "< Eelmine leht" : "< Previous faults");
        }
        for (int i=pages[page];i<pages[page+1];++i) {
            const char* state=(status[i]&0x05u) ? "ACT" : "STR";
            snprintf(row[n++],64,"%d) [%s] %06X  %s",i+1,state,codes[i]&0xffffffu,labels[i]);
            n+=wrap(desc[i],row+n);
        }
        if (page<last) {
            nextRow=n;
            snprintf(row[n++],64,"%s",et ? "Jargmine leht >" : "More faults >");
        }
    }
};
}
#endif

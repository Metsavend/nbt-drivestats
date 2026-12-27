/* SPDX-License-Identifier: GPL-3.0-only
 * Local DriveStats fault dictionary. No SQL runtime, heap allocations or per-code file reads.
 * File: 24 byte header, sorted (addr:F150,start,count) table, DTC/offset
 * records, nul-terminated ASCII string pool. All words are little endian.
 */
#ifndef NBT_DS_CATALOG_HPP
#define NBT_DS_CATALOG_HPP
#include <stdint.h>
#ifndef DS_CATALOG_MEMORY_ONLY
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <unistd.h>
#endif
namespace ds_catalog {
enum Match { NONE, EXACT, ADDRESS, AMBIGUOUS, OTHER_VARIANT, BAD_DB };
struct Catalog {
    const unsigned char* data;
    unsigned size;
    unsigned groups, records, text;
    static unsigned word(const unsigned char* p) {
        return p[0] | ((unsigned)p[1]<<8) | ((unsigned)p[2]<<16) | ((unsigned)p[3]<<24);
    }
    bool init(const unsigned char* d, unsigned n) {
        data = 0;
        if (!d || n<25u || n>16000000u || word(d)!=0x54445344u || word(d+4)!=0x00313043u || word(d+8)!=n)
            return false;
        groups=word(d+12); records=word(d+16);
        if (!groups || groups>(n-24u)/12u || records>(n-24u-groups*12u)/8u) return false;
        text=24u+12u*groups+8u*records;
        if (text>=n || word(d+20)!=n-text || d[text] || d[n-1]) return false;
        size=n; data=d;
        return true;
    }
#ifndef DS_CATALOG_MEMORY_ONLY
    bool mapFile(const char* path) {
        if (data) return true;
        int fd=open(path, O_RDONLY);
        if (fd<0) return false;
        struct stat st;
        if (fstat(fd,&st)!=0 || st.st_size<25 || st.st_size>16000000) { close(fd); return false; }
        const unsigned n=(unsigned)st.st_size;
        void* p=mmap(0,n,PROT_READ,MAP_PRIVATE,fd,0);
        close(fd);
        if (p==MAP_FAILED) return false;
        if (init((const unsigned char*)p,n)) return true;
        munmap(p,n); return false;
    }
    void release() {
        if (data) munmap((void*)data,size);
        data=0; size=0;
    }
#endif
    static const unsigned char* search(const unsigned char* first, unsigned count, unsigned step, unsigned key) {
        unsigned lo=0, hi=count;
        while (lo<hi) {
            unsigned mid=lo+(hi-lo)/2u;
            const unsigned char* p=first+step*mid;
            unsigned v=word(p);
            if (v==key) return p;
            if (v<key) lo=mid+1; else hi=mid;
        }
        return 0;
    }
    const char* lookup(unsigned addr,unsigned f150,unsigned code,Match& match) const {
        match=NONE;
        if (!data) { match=BAD_DB; return 0; }
        if (addr>255 || f150>0xffffffu || code>0xffffffu) return 0;
        const unsigned char* dir=data+24;
        const unsigned char* route=f150 ? search(dir,groups,12,(addr<<24)|f150) : 0;
        const unsigned char* g=route ? route : search(dir,groups,12,addr<<24);
        if (!g) return 0;
        unsigned start=word(g+4), count=word(g+8);
        if (start>records || count>records-start) { match=BAD_DB; return 0; }
        const unsigned char* r=search(dir+12*groups+8*start,count,8,code);
        if (!r) {
            // A known ECU must not inherit another variant's diagnosis.
            if (route) match=OTHER_VARIANT;
            return 0;
        }
        unsigned off=word(r+4);
        if (!off) { match=AMBIGUOUS; return 0; }
        if (off>=size-text) { match=BAD_DB; return 0; }
        const char* s=(const char*)(data+text+off);
        for (unsigned i=0;i<=620 && i<size-text-off;++i) {
            if (!s[i] && i) { match=route ? EXACT : ADDRESS; return s; }
            if ((unsigned char)s[i]<32 || (unsigned char)s[i]>126) break;
        }
        match=BAD_DB; return 0;
    }
};
}
#endif

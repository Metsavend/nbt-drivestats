/* SPDX-License-Identifier: GPL-3.0-only
 * ds_speedlock.hpp - Automatic region speed-lock exemption (AU/HK/TW) for NBT-DriveStats.
 *
 * Hooks CSpecialAppsHelper::getPreventSpeedLock() on the live HmiMain3D heap object right before
 * bmw::PluginApp is constructed so iDrive lets NbtDriveStats stay interactive while driving on
 * region speed-locked NBT units (Australia, Hong Kong, Taiwan).
 *
 * Multi-plugin safe:
 *   - If NbtAndroidAuto loaded first and already swapped CSpecialAppsHelper's vtable, we detect
 *     the object via its RTTI type_info pointer and chain cleanly onto NbtAndroidAuto's hook.
 *   - If NbtDriveStats loads first, our hook allows both "NbtDriveStats" and "NbtAndroidAuto"
 *     so neither app is ever locked regardless of plugin load order.
 */
#ifndef DS_SPEEDLOCK_HPP
#define DS_SPEEDLOCK_HPP

#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/procfs.h>
#include <unistd.h>

namespace ds_speedlock {

struct MemMap {
    unsigned long long start, end;
    int x, w;
};

static sigjmp_buf g_jmp;
static void segvGuard(int) { siglongjmp(g_jmp, 1); }

static unsigned long g_vtNew[2 + 32];
static unsigned long g_obj = 0;
static unsigned long g_vtPrev = 0;
static unsigned long g_orig = 0;

static int readMaps(MemMap* out, int omax) {
    static procfs_mapinfo info[2048];
    int as = open("/proc/self/as", O_RDONLY);
    if (as < 0) return 0;
    int total = 0;
    if (devctl(as, DCMD_PROC_MAPINFO, NULL, 0, &total) != EOK || total <= 0) {
        close(as);
        return 0;
    }
    if (total > 2048) total = 2048;
    int got = 0;
    if (devctl(as, DCMD_PROC_MAPINFO, info, total * sizeof(info[0]), &got) != EOK) {
        close(as);
        return 0;
    }
    close(as);
    if (got > total) got = total;
    int n = 0;
    for (int i = 0; i < got && n < omax; ++i) {
        if (info[i].vaddr >= 0xc0000000ULL) continue;
        if (!(info[i].flags & PROT_READ)) continue;
        out[n].start = info[i].vaddr;
        out[n].end   = info[i].vaddr + info[i].size;
        out[n].x     = (info[i].flags & PROT_EXEC) ? 1 : 0;
        out[n].w     = (info[i].flags & PROT_WRITE) ? 1 : 0;
        ++n;
    }
    return n;
}

static int inMaps(const MemMap* m, int n, unsigned long a, int needExec) {
    for (int i = 0; i < n; ++i)
        if (a >= m[i].start && a < m[i].end && (!needExec || m[i].x)) return 1;
    return 0;
}

static int inRodata(const MemMap* m, int n, unsigned long a) {
    for (int i = 0; i < n; ++i)
        if (a >= m[i].start && a < m[i].end) return !m[i].w;
    return 0;
}

static const unsigned char* findBytes(const unsigned char* s, const unsigned char* e,
                                      const unsigned char* pat, size_t L) {
    if (!L || s + L > e) return 0;
    const unsigned char first = pat[0];
    const unsigned char* p = s;
    while (p + L <= e) {
        const unsigned char* hit = (const unsigned char*)memchr(p, first, (size_t)(e - L - p + 1));
        if (!hit) return 0;
        if (L == 1 || memcmp(hit + 1, pat + 1, L - 1) == 0) return hit;
        p = hit + 1;
    }
    return 0;
}

static unsigned long findStr(const MemMap* m, int n, const char* s) {
    static const unsigned long long kTail = 8ULL * 1024 * 1024;
    const size_t L = strlen(s) + 1;
    const unsigned char* pat = (const unsigned char*)s;
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < n; ++i) {
            if (m[i].w) continue;
            const int mainImg = (m[i].start < 0x10000000ULL);
            if ((pass == 0) != mainImg) continue;
            const unsigned long long tail = (m[i].end - m[i].start > kTail) ? (m[i].end - kTail) : m[i].start;
            for (int half = 0; half < 2; ++half) {
                const unsigned long long rs = (half == 0) ? tail : m[i].start;
                const unsigned long long re = (half == 0) ? m[i].end : tail;
                if (rs >= re) continue;
                const unsigned char* hit = findBytes((const unsigned char*)(unsigned long)rs,
                                                     (const unsigned char*)(unsigned long)re, pat, L);
                if (hit) return (unsigned long)hit;
            }
        }
    }
    return 0;
}

static unsigned long vtableForTi(const MemMap* m, int n, unsigned long ti, int preferIdx) {
    const unsigned int want = (unsigned int)ti;
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < n; ++i) {
            if (m[i].w) continue;
            if ((pass == 0) != (i == preferIdx)) continue;
            const unsigned int* p = (const unsigned int*)(unsigned long)((m[i].start + 3ULL) & ~3ULL);
            const unsigned int* e = (const unsigned int*)(unsigned long)(m[i].end & ~3ULL);
            for (const unsigned int* q = p + 1; q + 1 < e; ++q) {
                if (*q != want || *(q - 1) != 0) continue;
                const unsigned long fn0 = *(q + 1);
                if (inMaps(m, n, fn0, 1)) return (unsigned long)(q + 1);
            }
        }
    }
    return 0;
}

static unsigned long vtableByRtti(const MemMap* m, int n, unsigned long nameAddr, unsigned long* tiOut) {
    static const unsigned long long kTail = 8ULL * 1024 * 1024;
    const unsigned int want = (unsigned int)nameAddr;
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < n; ++i) {
            if (m[i].w) continue;
            const int mainImg = (m[i].start < 0x10000000ULL);
            if ((pass == 0) != mainImg) continue;
            const unsigned long long tail = (m[i].end - m[i].start > kTail) ? (m[i].end - kTail) : m[i].start;
            for (int half = 0; half < 2; ++half) {
                const unsigned long long rs = (half == 0) ? tail : m[i].start;
                const unsigned long long re = (half == 0) ? m[i].end : tail;
                if (rs >= re) continue;
                const unsigned int* p = (const unsigned int*)(unsigned long)((rs + 3ULL) & ~3ULL);
                const unsigned int* e = (const unsigned int*)(unsigned long)(re & ~3ULL);
                for (; p < e; ++p) {
                    if (*p != want) continue;
                    const unsigned long ti = (unsigned long)p - 4;
                    const unsigned long vt = vtableForTi(m, n, ti, i);
                    if (vt) {
                        if (tiOut) *tiOut = ti;
                        return vt;
                    }
                }
            }
        }
    }
    return 0;
}

static int copyVtable(const MemMap* m, int n, unsigned long srcVt, unsigned long* dst, int maxSlots) {
    if (!inMaps(m, n, srcVt - 8, 0) || !inMaps(m, n, srcVt, 0)) return 0;
    dst[0] = *(unsigned int*)(srcVt - 8);
    dst[1] = *(unsigned int*)(srcVt - 4);
    int cnt = 0;
    for (; cnt < maxSlots; ++cnt) {
        if (!inMaps(m, n, srcVt + (unsigned long)cnt * 4, 0)) break;
        const unsigned long fn = *(unsigned int*)(srcVt + (unsigned long)cnt * 4);
        if (!fn || !inMaps(m, n, fn, 1)) break;
        dst[2 + cnt] = fn;
    }
    return cnt;
}

static bool matchAppName(unsigned long s, const char* name, size_t len) {
    if (!s || *(unsigned int*)(s + 20) != len) return false;
    const unsigned short* t = (const unsigned short*)(unsigned long)*(unsigned int*)(s + 4);
    if (!t) return false;
    for (size_t i = 0; i < len; ++i)
        if (t[i] != (unsigned short)(unsigned char)name[i]) return false;
    return true;
}

static bool lockHook(unsigned long self, unsigned long app) {
    static const char kDs[] = "NbtDriveStats";
    static const char kAa[] = "NbtAndroidAuto";
    const unsigned long s = app ? ((unsigned long (*)(unsigned long))(unsigned long)(*(unsigned int*)(*(unsigned int*)app + 12)))(app) : 0;
    if (matchAppName(s, kDs, sizeof(kDs) - 1) || matchAppName(s, kAa, sizeof(kAa) - 1))
        return true;
    return ((bool (*)(unsigned long, unsigned long))g_orig)(self, app);
}

static void logMsg(const char* msg) {
    int fd = open("/fs/ram3/nbt-ds-speedlock.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        size_t len = strlen(msg);
        if (len > 0 && write(fd, msg, len) < 0) {}
        close(fd);
    }
}

static bool hookTry() {
    if (g_obj) return true;
    MemMap* maps = (MemMap*)malloc(1024 * sizeof(*maps));
    if (!maps) return true;
    volatile bool done = false;
    struct sigaction sa, old;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = segvGuard;
    sigaction(SIGSEGV, &sa, &old);
    if (sigsetjmp(g_jmp, 1) == 0) {
        const int n = readMaps(maps, 1024);
        unsigned long ti = 0;
        const unsigned long name = findStr(maps, n, "18CSpecialAppsHelper");
        const unsigned long vt = name ? vtableByRtti(maps, n, name, &ti) : 0;
        unsigned long tmpVt[2 + 32];
        const int origCnt = vt ? copyVtable(maps, n, vt, tmpVt, 32) : 0;
        int slot = -1;
        for (int i = 0; i < origCnt && slot < 0; ++i) {
            for (int k = 0; k < 24 && slot < 0; ++k) {
                const unsigned char* c = (const unsigned char*)tmpVt[2 + i] + k;
                const unsigned long str = *(unsigned int*)(c + 1);
                if (*c == 0x68 && inRodata(maps, n, str) && !strcmp((const char*)str, "getPreventSpeedLock"))
                    slot = i;
            }
        }
        unsigned long curVt = 0;
        for (int m = 0; m < n && slot >= 0 && !g_obj; ++m) {
            if (!maps[m].w || maps[m].start < vt) continue;
            for (unsigned long p = (unsigned long)maps[m].start; p + 8 <= maps[m].end; p += 4) {
                const unsigned long w = *(volatile unsigned int*)p;
                if (w == vt) {
                    if (inMaps(maps, n, *(volatile unsigned int*)(p + 4), 0)) {
                        g_obj = p;
                        curVt = w;
                        break;
                    }
                } else if (ti && w >= 0x10000UL && (w & 3UL) == 0 &&
                           inMaps(maps, n, w - 8, 0) && inMaps(maps, n, w + (unsigned long)slot * 4, 0) &&
                           *(unsigned int*)(w - 8) == 0 && *(unsigned int*)(w - 4) == (unsigned int)ti &&
                           inMaps(maps, n, *(volatile unsigned int*)(p + 4), 0)) {
                    /* Already hooked by another plugin (e.g. NbtAndroidAuto) - chain cleanly */
                    g_obj = p;
                    curVt = w;
                    break;
                }
            }
        }
        if (g_obj && curVt) {
            const int cnt = copyVtable(maps, n, curVt, g_vtNew, 32);
            if (cnt > slot) {
                g_vtPrev = curVt;
                g_orig = g_vtNew[2 + slot];
                g_vtNew[2 + slot] = (unsigned long)&lockHook;
                *(volatile unsigned int*)g_obj = (unsigned int)(unsigned long)&g_vtNew[2];
            } else {
                g_obj = 0;
            }
        }
        char msg[160];
        snprintf(msg, sizeof(msg), "speedlock: vt=0x%lx slot=%d obj=0x%lx prev=0x%lx (%s)\n",
                 vt, slot, g_obj, g_vtPrev,
                 g_obj ? (g_vtPrev == vt ? "hooked" : "chained") : "skipped");
        logMsg(msg);
        done = true;
    } else {
        logMsg("speedlock: memory fault during scan, retrying\n");
    }
    sigaction(SIGSEGV, &old, 0);
    free(maps);
    return done;
}

static void install() {
    for (int i = 0; i < 3 && !hookTry(); ++i) {}
}

static void uninstall() {
    if (!g_obj || !g_vtPrev) return;
    struct sigaction sa, old;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = segvGuard;
    sigaction(SIGSEGV, &sa, &old);
    if (sigsetjmp(g_jmp, 1) == 0) {
        if (*(volatile unsigned int*)g_obj == (unsigned int)(unsigned long)&g_vtNew[2])
            *(volatile unsigned int*)g_obj = (unsigned int)g_vtPrev;
    }
    sigaction(SIGSEGV, &old, 0);
    g_obj = 0;
    g_vtPrev = 0;
    g_orig = 0;
}

} // namespace ds_speedlock

#endif // DS_SPEEDLOCK_HPP

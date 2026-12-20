/* SPDX-License-Identifier: GPL-3.0-only
 * ds_loader.c - A/B slot safe loader (libNbtDriveStats.so) for BMW NBT iDrive.
 *
 * Built with no external library dependencies (libc only).
 * Supports:
 *   - USB kill-switch: /fs/usb0/disable_drivestats.txt or /fs/usb1/disable_drivestats.txt
 *   - Package disable flag: /var/opt/hmi/data/rw/NbtDriveStatsRT/disabled
 *   - A/B slots (slot-a / slot-b) with 2-minute "proven" guard
 */
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/pathmgr.h>
#include <unistd.h>

#define RT     "/var/opt/hmi/data/rw/NbtDriveStatsRT/"
#define LINK   "/fs/ram3/nbt-ds-slot"
#define INFO   "/fs/ram3/nbt-ds-slot-info"
#define MAIN   "libNbtDriveStatsMain.so"
#define MARK   "unproven"
#define PROVEN "proven"
#define STICK  "disable_drivestats.txt"

struct PluginAppInfo {
    unsigned short major, minor;
    const char *name, *vendor;
    void *(*create)(void *, const char *, const void *, const void *);
    void (*destroy)(void *);
};

static const struct PluginAppInfo *g_real;

static int slen(const char *s) { int n = 0; while (s[n]) ++n; return n; }
static char *sput(char *d, const char *s) { while (*s) *d++ = *s++; *d = 0; return d; }

static void slotPath(char *out, char slot, const char *name) {
    char *p = sput(out, RT "slot-");
    *p++ = slot; *p++ = '/';
    sput(p, name);
}
static int exists(const char *p) { return access(p, F_OK) == 0; }
static void touch(const char *p) { int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644); if (fd >= 0) close(fd); }

static int readSmall(const char *p, char *buf, int sz) {
    int fd = open(p, O_RDONLY), n;
    if (fd < 0) return -1;
    n = read(fd, buf, sz - 1);
    close(fd);
    if (n < 0) return -1;
    buf[n] = 0;
    return n;
}

static void writeFile(const char *p, const char *data) {
    char tmp[128];
    int fd, n = slen(data), ok;
    sput(sput(tmp, p), ".tmp");
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    ok = write(fd, data, n) == n;
    close(fd);
    if (ok) rename(tmp, p); else unlink(tmp);
}

static char other(char s) { return s == 'a' ? 'b' : 'a'; }

static char selected(void) {
    char buf[16];
    int i, n = readSmall(RT "slot", buf, sizeof(buf));
    for (i = 0; i < n; ++i) {
        if (buf[i] == 'b' || buf[i] == 'B') return 'b';
        if (buf[i] == 'a' || buf[i] == 'A') return 'a';
    }
    return 'a';
}

static int valid(char slot) {
    char p[128];
    slotPath(p, slot, MAIN);
    if (!exists(p)) return 0;
    slotPath(p, slot, MARK);
    return !exists(p);
}

static void writeInfo(char running, char sel) {
    char text[48], *p = sput(text, "running=");
    if (running) { *p++ = running; *p = 0; } else p = sput(p, sel ? "none" : "disabled");
    p = sput(p, "\nselected=");
    if (sel) { *p++ = sel; *p = 0; } else p = sput(p, "none");
    sput(p, "\n");
    writeFile(INFO, text);
}

static void *createApp(void *disp, const char *name, const void *b1, const void *b2) {
    char sel, slot, p[128];
    void *h;
    if (exists("/fs/usb0/" STICK) || exists("/fs/usb1/" STICK) || exists(RT "disabled")) {
        writeInfo(0, 0);
        return 0;
    }
    sel = selected();
    slot = valid(sel) ? sel : (valid(other(sel)) ? other(sel) : 0);
    if (!slot) {
        writeInfo(0, sel);
        return 0;
    }
    slotPath(p, slot, PROVEN);
    if (!exists(p)) {
        slotPath(p, slot, MARK);
        touch(p);
    }
    slotPath(p, slot, "");
    pathmgr_symlink(p, LINK);
    writeInfo(slot, sel);

    slotPath(p, slot, MAIN);
    h = dlopen(p, RTLD_NOW | RTLD_LOCAL);
    if (!h) return 0;
    g_real = (const struct PluginAppInfo *)dlsym(h, "pluginAppInfo");
    if (!g_real || !g_real->create) return 0;
    return g_real->create(disp, name, b1, b2);
}

static void destroyApp(void *app) {
    if (g_real && g_real->destroy) g_real->destroy(app);
}

const struct PluginAppInfo pluginAppInfo = {
    1, 0, "NbtDriveStats", "DriveStats", createApp, destroyApp
};

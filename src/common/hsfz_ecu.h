/* SPDX-License-Identifier: GPL-3.0-only
 * hsfz_ecu.h - Read-only BMW HSFZ (UDS over TCP port 6801) client with ZGW auto-discovery.
 *
 * Targets any BMW F-series ECU via ZGW/FEM/BDC gateway:
 *   0x12 = DDE (Diesel Engine: N47 / N57 / B47)
 *   0x18 = EGS (Automatic Transmission: ZF 8HP)
 *   0x63 = HU_NBT (Head Unit)
 */
#ifndef NBT_DS_HSFZ_ECU_H
#define NBT_DS_HSFZ_ECU_H

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#define HSFZ_PORT        6801
#define HSFZ_DISC_PORT   6811
#define HSFZ_TESTER      0xF4
#define HSFZ_ECU_DDE     0x12
#define HSFZ_ECU_EGS     0x18
#define HSFZ_ECU_HU      0x63

#define HSFZ_ERR_SEND    -1
#define HSFZ_ERR_TIMEOUT -2
#define HSFZ_ERR_CLOSED  -3
#define HSFZ_ERR_FRAME   -4
#define HSFZ_ERR_BUSY    -5
#define HSFZ_ERR_SERVER  -6

static int hsfz_wait_fd(int fd, int for_write, int ms)
{
    fd_set set;
    struct timeval tv;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    return select(fd + 1, for_write ? NULL : &set, for_write ? &set : NULL, NULL, &tv);
}

static int hsfz_connect(const char* host, int port, int ms, char* err, size_t errsz);

/* Discover BMW ZGW/FEM gateway IP via UDP port 6811 broadcast across all active IPv4 interfaces.
 * Binds each probe socket to the interface's own IPv4 address (required on QNX vlan0 aliases like 192.168.16.100).
 * Returns 1 if discovered and writes dotted IPv4 string into out_ip, else 0. */
static int hsfz_discover_zgw(char* out_ip, size_t out_sz, int timeout_ms)
{
    static const unsigned char disc_pkt[6] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x11};
    struct ifaddrs* ifa = NULL;
    struct ifaddrs* p = NULL;
    unsigned int self_ips[8];
    int n_self = 0;
    int socks[8];
    int n_socks = 0;
    int maxfd = -1;
    int i, found = 0;

    if (getifaddrs(&ifa) == 0) {
        for (p = ifa; p != NULL; p = p->ifa_next) {
            if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET) continue;
            if (!(p->ifa_flags & IFF_UP) || (p->ifa_flags & IFF_LOOPBACK)) continue;
            if (n_self < 8) {
                self_ips[n_self++] = ((struct sockaddr_in*)p->ifa_addr)->sin_addr.s_addr;
            }
            if (n_socks < 8 && (p->ifa_flags & IFF_BROADCAST) && p->ifa_broadaddr && p->ifa_broadaddr->sa_family == AF_INET) {
                int s = socket(AF_INET, SOCK_DGRAM, 0);
                int yes = 1;
                struct sockaddr_in loc, bcast;
                if (s < 0) continue;
                setsockopt(s, SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes));
                memset(&loc, 0, sizeof(loc));
                loc.sin_family = AF_INET;
                loc.sin_addr = ((struct sockaddr_in*)p->ifa_addr)->sin_addr;
                loc.sin_port = 0;
                if (bind(s, (struct sockaddr*)&loc, sizeof(loc)) == 0) {
                    memset(&bcast, 0, sizeof(bcast));
                    bcast.sin_family = AF_INET;
                    bcast.sin_port = htons(HSFZ_DISC_PORT);
                    bcast.sin_addr = ((struct sockaddr_in*)p->ifa_broadaddr)->sin_addr;
                    (void)sendto(s, disc_pkt, sizeof(disc_pkt), 0, (struct sockaddr*)&bcast, sizeof(bcast));
                    socks[n_socks++] = s;
                    if (s > maxfd) maxfd = s;
                } else {
                    close(s);
                }
            }
        }
        freeifaddrs(ifa);
    }

    if (n_socks > 0) {
        fd_set set;
        struct timeval tv;
        FD_ZERO(&set);
        for (i = 0; i < n_socks; ++i) FD_SET(socks[i], &set);
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;
        if (select(maxfd + 1, &set, NULL, NULL, &tv) > 0) {
            for (i = 0; i < n_socks && !found; ++i) {
                struct sockaddr_in from;
                socklen_t fromlen = sizeof(from);
                unsigned char buf[256];
                int r, j, is_self = 0;
                if (!FD_ISSET(socks[i], &set)) continue;
                r = (int)recvfrom(socks[i], buf, sizeof(buf), 0, (struct sockaddr*)&from, &fromlen);
                if (r < 6) continue;
                for (j = 0; j < n_self; ++j) {
                    if (from.sin_addr.s_addr == self_ips[j]) { is_self = 1; break; }
                }
                if (is_self || from.sin_addr.s_addr == htonl(INADDR_LOOPBACK)) continue;
                {
                    const char* ip = inet_ntoa(from.sin_addr);
                    if (ip && ip[0]) {
                        snprintf(out_ip, out_sz, "%s", ip);
                        found = 1;
                    }
                }
            }
        }
    }
    for (i = 0; i < n_socks; ++i) close(socks[i]);
    if (found) return 1;

    /* Fallback when NBT's pf firewall blocks outbound UDP 6811 broadcast:
     * probe neighboring IPs (+1..+6, -1..-2) on non-169.254/non-160.48 subnets (e.g. ENET Wi-Fi 192.168.16.x) on TCP 6801. */
    for (i = 0; i < n_self && !found; ++i) {
        unsigned int h = ntohl(self_ips[i]);
        unsigned char a = (unsigned char)((h >> 24) & 0xFF);
        unsigned char b = (unsigned char)((h >> 16) & 0xFF);
        unsigned char c = (unsigned char)((h >> 8) & 0xFF);
        unsigned char d = (unsigned char)(h & 0xFF);
        static const int offs[] = {1, 2, 3, -1, 4, -2, 5, 6};
        int k;
        if (a == 127 || (a == 172 && b == 16)) continue;
        if (a == 160 && b == 48) continue;
        for (k = 0; k < 8 && !found; ++k) {
            int nd = (int)d + offs[k];
            char cand[32];
            int ts;
            if (nd < 1 || nd > 254) continue;
            snprintf(cand, sizeof(cand), "%u.%u.%u.%d", (unsigned)a, (unsigned)b, (unsigned)c, nd);
            ts = hsfz_connect(cand, HSFZ_PORT, 150, NULL, 0);
            if (ts >= 0) {
                close(ts);
                snprintf(out_ip, out_sz, "%s", cand);
                found = 1;
            }
        }
    }
    return found;
}

static int hsfz_connect(const char* host, int port, int ms, char* err, size_t errsz)
{
    struct sockaddr_in to;
    int s, flags, soerr = 0;
    socklen_t len = sizeof(soerr);

    memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_port = htons((unsigned short)port);
    to.sin_addr.s_addr = inet_addr(host);

    s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) {
        if (err && errsz) snprintf(err, errsz, "socket: %s", strerror(errno));
        return -1;
    }
    flags = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, flags | O_NONBLOCK);
    if (connect(s, (struct sockaddr*)&to, sizeof(to)) < 0 && errno != EINPROGRESS) {
        if (err && errsz) snprintf(err, errsz, "%s", strerror(errno));
        close(s);
        return -1;
    }
    if (hsfz_wait_fd(s, 1, ms) <= 0) {
        if (err && errsz) snprintf(err, errsz, "timeout %dms", ms);
        close(s);
        return -1;
    }
    getsockopt(s, SOL_SOCKET, SO_ERROR, &soerr, &len);
    if (soerr) {
        if (err && errsz) snprintf(err, errsz, "%s", strerror(soerr));
        close(s);
        return -1;
    }
    fcntl(s, F_SETFL, flags);
    return s;
}

static int hsfz_read_exact(int s, unsigned char* b, unsigned n, int ms)
{
    unsigned got = 0;
    while (got < n) {
        int r;
        if (hsfz_wait_fd(s, 0, ms) <= 0) return HSFZ_ERR_TIMEOUT;
        r = (int)read(s, b + got, n - got);
        if (r <= 0) return HSFZ_ERR_CLOSED;
        got += (unsigned)r;
    }
    return 0;
}

static int hsfz_write_all(int s, const unsigned char* b, unsigned n)
{
    unsigned done = 0;
    while (done < n) {
        int w = (int)write(s, b + done, n - done);
        if (w <= 0) return -1;
        done += (unsigned)w;
    }
    return 0;
}

/* Send one UDS request to target_ecu (e.g. 0x12 DDE, 0x18 EGS, 0x63 HU).
 * Returns positive UDS reply length in resp, or negative HSFZ_ERR_*. */
static int hsfz_uds_request(int s, unsigned char target_ecu,
                            const unsigned char* req, unsigned req_len,
                            unsigned char* resp, unsigned resp_cap,
                            int timeout_ms)
{
    unsigned char hdr[8];
    unsigned payload_len = req_len + 2;
    int busy_retries = 0;

    if (req_len == 0 || req_len > 250) return HSFZ_ERR_FRAME;

    for (;;) {
        hdr[0] = (unsigned char)((payload_len >> 24) & 0xFF);
        hdr[1] = (unsigned char)((payload_len >> 16) & 0xFF);
        hdr[2] = (unsigned char)((payload_len >> 8) & 0xFF);
        hdr[3] = (unsigned char)(payload_len & 0xFF);
        hdr[4] = 0x00;
        hdr[5] = 0x01; /* HSFZ_DATA */
        hdr[6] = HSFZ_TESTER;
        hdr[7] = target_ecu;

        if (hsfz_write_all(s, hdr, 8) < 0 || hsfz_write_all(s, req, req_len) < 0)
            return HSFZ_ERR_SEND;

        for (;;) {
            unsigned char rh[6];
            unsigned rlen, ctrl;
            unsigned char addr[2];
            unsigned uds_len;
            int rc = hsfz_read_exact(s, rh, 6, timeout_ms);
            if (rc < 0) return rc;

            rlen = ((unsigned)rh[0] << 24) | ((unsigned)rh[1] << 16) |
                   ((unsigned)rh[2] << 8) | (unsigned)rh[3];
            ctrl = ((unsigned)rh[4] << 8) | (unsigned)rh[5];

            if (ctrl == 0x0012) {
                /* Alive check -> reply 0x0013 with our tester address */
                unsigned char skip[16];
                unsigned char alive[7] = {0, 0, 0, 1, 0x00, 0x13, HSFZ_TESTER};
                if (rlen > 0 && rlen <= sizeof(skip))
                    (void)hsfz_read_exact(s, skip, rlen, timeout_ms);
                (void)hsfz_write_all(s, alive, 7);
                continue;
            }
            if (ctrl == 0x0002) {
                /* ACK echo of our request: drain and wait for real reply */
                unsigned char drain[260];
                unsigned left = rlen;
                while (left > 0) {
                    unsigned chunk = left > sizeof(drain) ? sizeof(drain) : left;
                    if (hsfz_read_exact(s, drain, chunk, timeout_ms) < 0) return HSFZ_ERR_CLOSED;
                    left -= chunk;
                }
                continue;
            }
            if (ctrl >= 0x0040 && ctrl <= 0x004F) {
                /* HSFZ server error (e.g. ECU not reachable / incorrect target) */
                unsigned char drain[64];
                unsigned left = rlen;
                while (left > 0) {
                    unsigned chunk = left > sizeof(drain) ? sizeof(drain) : left;
                    (void)hsfz_read_exact(s, drain, chunk, 200);
                    left -= chunk;
                }
                return HSFZ_ERR_SERVER;
            }
            if (ctrl != 0x0001 || rlen < 3) {
                unsigned char drain[256];
                unsigned left = rlen;
                while (left > 0) {
                    unsigned chunk = left > sizeof(drain) ? sizeof(drain) : left;
                    if (hsfz_read_exact(s, drain, chunk, timeout_ms) < 0) return HSFZ_ERR_CLOSED;
                    left -= chunk;
                }
                continue;
            }
            if (hsfz_read_exact(s, addr, 2, timeout_ms) < 0) return HSFZ_ERR_CLOSED;
            uds_len = rlen - 2;
            if (uds_len > resp_cap) {
                unsigned char drain[256];
                unsigned left = uds_len;
                while (left > 0) {
                    unsigned chunk = left > sizeof(drain) ? sizeof(drain) : left;
                    (void)hsfz_read_exact(s, drain, chunk, timeout_ms);
                    left -= chunk;
                }
                return HSFZ_ERR_FRAME;
            }
            if (hsfz_read_exact(s, resp, uds_len, timeout_ms) < 0) return HSFZ_ERR_CLOSED;
            if (addr[0] != target_ecu) continue;

            /* 7F <svc> 78 = responsePending */
            if (uds_len >= 3 && resp[0] == 0x7F && resp[2] == 0x78) continue;
            /* 7F <svc> 21 = busyRepeatRequest */
            if (uds_len >= 3 && resp[0] == 0x7F && resp[2] == 0x21) {
#ifdef NBT_DS_HAS_SERVICE_REQUESTS
                /* The service worker never repeats a write after a busy reply. */
                if (req[0] == 0x2E) return (int)uds_len;
#endif
                if (++busy_retries > 3) return HSFZ_ERR_BUSY;
                usleep(100000);
                break;
            }
            return (int)uds_len;
        }
    }
}

/* Convenience helper: UDS 0x22 ReadDataByIdentifier. Returns payload bytes AFTER 62 hi lo, or < 0. */
static int hsfz_read_did(int s, unsigned char ecu, unsigned short did,
                         unsigned char* out, unsigned out_cap, int timeout_ms)
{
    unsigned char req[3];
    unsigned char resp[256];
    int n;
    req[0] = 0x22;
    req[1] = (unsigned char)((did >> 8) & 0xFF);
    req[2] = (unsigned char)(did & 0xFF);
    n = hsfz_uds_request(s, ecu, req, 3, resp, sizeof(resp), timeout_ms);
    if (n < 0) return n;
    if (n >= 3 && resp[0] == 0x62 && resp[1] == req[1] && resp[2] == req[2]) {
        unsigned plen = (unsigned)(n - 3);
        if (plen > out_cap) plen = out_cap;
        if (plen > 0) memcpy(out, resp + 3, plen);
        return (int)plen;
    }
    return -100; /* negative response 7F 22 xx */
}

/* Read-only standard OBD-II Mode 0x01 PID over HSFZ (works on all BMW DDE7/DDE8/DME).
 * Returns payload bytes AFTER 0x41 <pid>, or < 0. */
static int hsfz_read_obd_pid(int s, unsigned char ecu, unsigned char pid,
                             unsigned char* out, unsigned out_cap, int timeout_ms)
{
    unsigned char req[2];
    unsigned char resp[64];
    int n;
    req[0] = 0x01;
    req[1] = pid;
    n = hsfz_uds_request(s, ecu, req, 2, resp, sizeof(resp), timeout_ms);
    if (n < 0) return n;
    if (n >= 2 && resp[0] == 0x41 && resp[1] == pid) {
        unsigned plen = (unsigned)(n - 2);
        if (plen > out_cap) plen = out_cap;
        if (plen > 0) memcpy(out, resp + 2, plen);
        return (int)plen;
    }
    return -100;
}

/* Read-only UDS 0x19 02 (reportDTCByStatusMask).
 * Writes up to max_dtcs entries into out_codes[i] (24-bit BMW hex DTC) and out_status[i].
 * Returns number of DTCs read (>= 0), or negative on error. */
static int hsfz_read_dtcs(int s, unsigned char ecu, unsigned char status_mask,
                          unsigned int* out_codes, unsigned char* out_status,
                          int max_dtcs, int timeout_ms)
{
    unsigned char req[3];
    unsigned char resp[256];
    int n, count = 0, off;
    req[0] = 0x19;
    req[1] = 0x02;
    req[2] = status_mask;
    n = hsfz_uds_request(s, ecu, req, 3, resp, sizeof(resp), timeout_ms);
    if (n < 0) return n;
    if (n >= 3 && resp[0] == 0x59 && resp[1] == 0x02) {
        /* resp[2] = statusAvailabilityMask; then 4-byte records: [DTC_hi, DTC_mid, DTC_lo, status] */
        for (off = 3; off + 4 <= n && count < max_dtcs; off += 4) {
            out_codes[count] = ((unsigned int)resp[off] << 16)
                             | ((unsigned int)resp[off + 1] << 8)
                             | (unsigned int)resp[off + 2];
            out_status[count] = resp[off + 3];
            ++count;
        }
        return count;
    }
    return -100;
}

static int hsfz_clear_dtcs(int s, unsigned char ecu, int timeout_ms)
{
    unsigned char ext[2] = { 0x10, 0x03 };
    unsigned char req[4] = { 0x14, 0xFF, 0xFF, 0xFF };
    unsigned char resp[32];
    int n;
    (void)hsfz_uds_request(s, ecu, ext, 2, resp, sizeof(resp), 250);
    n = hsfz_uds_request(s, ecu, req, 4, resp, sizeof(resp), timeout_ms);
    if (n >= 1 && resp[0] == 0x54) return 0;
    if (n >= 3 && resp[0] == 0x7F && resp[1] == 0x14) return -(int)resp[2];
    return -1;
}

static int hsfz_start_routine(int s, unsigned char ecu, unsigned short rid, int timeout_ms)
{
    unsigned char ext[2] = { 0x10, 0x03 };
    unsigned char req[4] = { 0x31, 0x01, (unsigned char)(rid >> 8), (unsigned char)(rid & 0xFF) };
    unsigned char resp[32];
    int n;
    (void)hsfz_uds_request(s, ecu, ext, 2, resp, sizeof(resp), 250);
    n = hsfz_uds_request(s, ecu, req, 4, resp, sizeof(resp), timeout_ms);
    if (n >= 4 && resp[0] == 0x71 && resp[1] == 0x01 && resp[2] == req[2] && resp[3] == req[3]) return 0;
    if (n >= 3 && resp[0] == 0x7F && resp[1] == 0x31) return -(int)resp[2];
    return -1;
}

/* BMW DDE7 temporary diagnostic list (2C 03 F3 03 -> 2C 01 F3 03 <DID> 01 <len> -> 22 F3 03).
 * Ref: myNBT-iD4-Apps platform/diagnostic-list (GPL-3.0). */
static int hsfz_read_did_list(int s, unsigned char ecu, unsigned short did, unsigned char len,
                              unsigned char* out, size_t out_max, int timeout_ms)
{
    unsigned char clr[4]  = { 0x2C, 0x03, 0xF3, 0x03 };
    unsigned char fill[8] = { 0x2C, 0x01, 0xF3, 0x03,
                              (unsigned char)(did >> 8), (unsigned char)(did & 0xFF), 0x01, len };
    unsigned char rd[3]   = { 0x22, 0xF3, 0x03 };
    unsigned char resp[64];
    int n;
    (void)hsfz_uds_request(s, ecu, clr, 4, resp, sizeof(resp), 250);
    n = hsfz_uds_request(s, ecu, fill, 8, resp, sizeof(resp), timeout_ms);
    if (n < 4 || resp[0] != 0x6C || resp[1] != 0x01 || resp[2] != 0xF3 || resp[3] != 0x03) return -1;
    n = hsfz_uds_request(s, ecu, rd, 3, resp, sizeof(resp), timeout_ms);
    if (n != 3 + (int)len || resp[0] != 0x62 || resp[1] != 0xF3 || resp[2] != 0x03) return -2;
    if ((size_t)len > out_max) len = (unsigned char)out_max;
    if (len > 0 && out) memcpy(out, resp + 3, len);
    return (int)len;
}

#endif

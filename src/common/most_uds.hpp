/* SPDX-License-Identifier: GPL-3.0-only
 * most_uds.hpp - OBD-free BMW NBT UDS client over internal MOST diagnostic tunnel (06/F0/050).
 *
 * Wraps UDS requests (including telemetry, DTC and confirmed service requests)
 * in HU_NBT's diagnostic gateway routine (63 F0 31 01 0F 0B <ecu> <len_hi> <len_lo> <uds...>)
 * so DDE (0x12), EGS (0x18), etc. can be queried without an OBD/ENET adapter.
 */
#ifndef NBT_DS_MOST_UDS_HPP
#define NBT_DS_MOST_UDS_HPP

#include "most/client.hpp"
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <vector>

class MostUds {
public:
    MostUds()
        : target_(0), selfDev_(0), linkUp_(false), started_(false),
          waiting_(false), gotReply_(false), pending_(false), replyLen_(0),
          expectEcu_(0) {
        pthread_mutex_init(&mu_, NULL);
        pthread_cond_init(&cv_, NULL);
    }

    bool start() {
        if (started_) return true;
        started_ = true;
        most_.setInfoTap(&onInfo, this);
        most_.addDevCtrl((kFBlock << 8) | kInst);
        most_.addLinkListener(&onLink, this);
        most_.addRoute(kFBlock, kInst, kFkt, nbt::most::kAny, &onRx, this);
        pthread_t th;
        if (pthread_create(&th, NULL, &startThread, this) == 0) {
            pthread_detach(th);
            return true;
        }
        return false;
    }

    bool ready() {
        pthread_mutex_lock(&mu_);
        bool ok = linkUp_ && target_ != 0 && selfDev_ != 0 && most_.state() == nbt::most::kUp;
        pthread_mutex_unlock(&mu_);
        return ok;
    }

    /* Send one UDS request to target ECU and wait for unwrapped UDS response bytes.
     * Returns response length (>= 0), or negative on timeout/error. */
    int txrx(uint8_t ecu, const uint8_t* req, size_t reqLen, uint8_t* out, size_t outMax, int timeoutMs) {
        if (!req || reqLen == 0) return -1;
        // The two verified DPF service layouts are larger than routine reads.
        if (reqLen>64 && (ecu!=0x12 || (reqLen!=99 && reqLen!=100) ||
                          req[0]!=0x2e || req[1]!=0x5f || req[2]!=0xb4)) return -1;
        unsigned target = 0;
        pthread_mutex_lock(&mu_);
        if (!linkUp_ || !target_ || !selfDev_ || most_.state() != nbt::most::kUp) {
            pthread_mutex_unlock(&mu_);
            return -2;
        }
        target = target_;
        waiting_ = true;
        gotReply_ = false;
        pending_ = false;
        replyLen_ = 0;
        expectEcu_ = ecu;
        pthread_mutex_unlock(&mu_);

        nbt::most::Msg m;
        m.txType = 0;
        m.varTag = 1;
        m.varVal = 0;
        m.hdrTag = 0xFFFFu;
        m.src = 0;
        m.dst = target;
        m.fblock = kFBlock;
        m.inst = kInst;
        m.fkt = kFkt;
        m.opType = 0x0;
        m.data.reserve(9 + reqLen);
        m.data.push_back(0x63);
        m.data.push_back(0xF0);
        m.data.push_back(0x31);
        m.data.push_back(0x01);
        m.data.push_back(0x0F);
        m.data.push_back(0x0B);
        m.data.push_back(ecu);
        m.data.push_back((uint8_t)((reqLen >> 8) & 0xFF));
        m.data.push_back((uint8_t)(reqLen & 0xFF));
        for (size_t i = 0; i < reqLen; ++i) m.data.push_back(req[i]);

        if (!most_.send(m)) {
            pthread_mutex_lock(&mu_);
            waiting_ = false;
            pthread_mutex_unlock(&mu_);
            return -3;
        }

        int rc = -4;
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        long long addNs = (long long)timeoutMs * 1000000LL;
        ts.tv_sec += (time_t)(addNs / 1000000000LL);
        ts.tv_nsec += (long)(addNs % 1000000000LL);
        if (ts.tv_nsec >= 1000000000L) { ts.tv_sec += 1; ts.tv_nsec -= 1000000000L; }

        pthread_mutex_lock(&mu_);
        while (!gotReply_) {
            int wr = pthread_cond_timedwait(&cv_, &mu_, &ts);
            if (gotReply_) break;
            if (pending_) {
                pending_ = false;
                clock_gettime(CLOCK_REALTIME, &ts);
                ts.tv_sec += 2;
                continue;
            }
            if (wr != 0) break;
        }
        if (gotReply_) {
            size_t n = replyLen_ < outMax ? replyLen_ : outMax;
            if (n > 0 && out) memcpy(out, replyBuf_, n);
            rc = (int)n;
        }
        waiting_ = false;
        pthread_mutex_unlock(&mu_);
        return rc;
    }

    int readObdPid(uint8_t ecu, uint8_t pid, uint8_t* out, size_t outMax, int timeoutMs) {
        uint8_t req[2] = { 0x01, pid };
        uint8_t rsp[128];
        int n = txrx(ecu, req, 2, rsp, sizeof(rsp), timeoutMs);
        if (n < 2) return -1;
        if (rsp[0] != 0x41 || rsp[1] != pid) return -2;
        size_t pay = (size_t)(n - 2);
        if (pay > outMax) pay = outMax;
        if (pay > 0 && out) memcpy(out, rsp + 2, pay);
        return (int)pay;
    }

    int readDid(uint8_t ecu, uint16_t did, uint8_t* out, size_t outMax, int timeoutMs) {
        uint8_t req[3] = { 0x22, (uint8_t)(did >> 8), (uint8_t)(did & 0xFF) };
        uint8_t rsp[256]; // DKG_10 returns 130 payload bytes plus the DID header
        int n = txrx(ecu, req, 3, rsp, sizeof(rsp), timeoutMs);
        if (n < 3) return -1;
        if (rsp[0] != 0x62 || rsp[1] != req[1] || rsp[2] != req[2]) return -2;
        size_t pay = (size_t)(n - 3);
        if (pay > outMax) pay = outMax;
        if (pay > 0 && out) memcpy(out, rsp + 3, pay);
        return (int)pay;
    }

    int readDtcs(uint8_t ecu, uint8_t statusMask, unsigned int* codes, uint8_t* status, int maxCount, int timeoutMs) {
        uint8_t req[3] = { 0x19, 0x02, statusMask };
        uint8_t rsp[256];
        int n = txrx(ecu, req, 3, rsp, sizeof(rsp), timeoutMs);
        if (n < 3 || rsp[0] != 0x59 || rsp[1] != 0x02) return -1;
        int found = 0;
        for (int i = 3; i + 4 <= n && found < maxCount; i += 4) {
            codes[found] = ((unsigned int)rsp[i] << 16) | ((unsigned int)rsp[i + 1] << 8) | (unsigned int)rsp[i + 2];
            if (status) status[found] = rsp[i + 3];
            ++found;
        }
        return found;
    }

    int clearDtcs(uint8_t ecu, int timeoutMs) {
        /* Switch to Extended Diagnostic Session (10 03) first — required by many BMW F-series ECUs before 14 FF FF FF */
        uint8_t extReq[2] = { 0x10, 0x03 };
        uint8_t rsp[32];
        (void)txrx(ecu, extReq, 2, rsp, sizeof(rsp), 250);
        uint8_t req[4] = { 0x14, 0xFF, 0xFF, 0xFF };
        int n = txrx(ecu, req, 4, rsp, sizeof(rsp), timeoutMs);
        if (n >= 1 && rsp[0] == 0x54) return 0;
        if (n >= 3 && rsp[0] == 0x7F && rsp[1] == 0x14) return -(int)rsp[2];
        return -1;
    }

    int startRoutine(uint8_t ecu, uint16_t rid, int timeoutMs = 1500) {
        uint8_t ext[2] = { 0x10, 0x03 };
        uint8_t req[4] = { 0x31, 0x01, (uint8_t)(rid >> 8), (uint8_t)(rid & 0xFF) };
        uint8_t rsp[32];
        (void)txrx(ecu, ext, 2, rsp, sizeof(rsp), 250);
        int n = txrx(ecu, req, 4, rsp, sizeof(rsp), timeoutMs);
        if (n >= 4 && rsp[0] == 0x71 && rsp[1] == 0x01 && rsp[2] == req[2] && rsp[3] == req[3]) return 0;
        if (n >= 3 && rsp[0] == 0x7F && rsp[1] == 0x31) return -(int)rsp[2];
        return -1;
    }

    int readDidList(uint8_t ecu, uint16_t did, uint8_t len, uint8_t* out, size_t outMax, int timeoutMs = 600) {
        uint8_t clr[4]  = { 0x2C, 0x03, 0xF3, 0x03 };
        uint8_t fill[8] = { 0x2C, 0x01, 0xF3, 0x03, (uint8_t)(did >> 8), (uint8_t)(did & 0xFF), 0x01, len };
        uint8_t rd[3]   = { 0x22, 0xF3, 0x03 };
        uint8_t rsp[64];
        (void)txrx(ecu, clr, 4, rsp, sizeof(rsp), 250);
        int n = txrx(ecu, fill, 8, rsp, sizeof(rsp), timeoutMs);
        if (n < 4 || rsp[0] != 0x6C || rsp[1] != 0x01 || rsp[2] != 0xF3 || rsp[3] != 0x03) return -1;
        n = txrx(ecu, rd, 3, rsp, sizeof(rsp), timeoutMs);
        if (n != 3 + (int)len || rsp[0] != 0x62 || rsp[1] != 0xF3 || rsp[2] != 0x03) return -2;
        if ((size_t)len > outMax) len = (uint8_t)outMax;
        if (len > 0 && out) memcpy(out, rsp + 3, len);
        return (int)len;
    }

private:
    enum { kFBlock = 0x06, kInst = 0xF0, kFkt = 0x050 };

    static void* startThread(void* arg) {
        MostUds* self = static_cast<MostUds*>(arg);
        if (!self->most_.start("NBTPROJ_DIAG")) {
            printf("[MostUds] MOST start failed\n");
            fflush(stdout);
        } else {
            printf("[MostUds] MOST client started\n");
            fflush(stdout);
        }
        return NULL;
    }

    static void onInfo(uint32_t id, const uint8_t* p, uint32_t size, void* arg) {
        if (id != nbt::most::kAttrRegistry || !p || size < 4 || ((size - 4) % 4) != 0) return;
        const uint32_t count = nbt::most::rdLe32(p);
        if (count != (size - 4) / 4) return;
        const uint16_t wantKey = (uint16_t)((kFBlock << 8) | kInst);
        unsigned found = 0;
        for (uint32_t i = 4; i < size; i += 4) {
            if (nbt::most::rdLe16(p + i + 2) != wantKey) continue;
            unsigned cand = nbt::most::rdLe16(p + i);
            if (cand && cand != 0xFFFFu) { found = cand; break; }
        }
        if (found) {
            MostUds* self = static_cast<MostUds*>(arg);
            pthread_mutex_lock(&self->mu_);
            if (self->target_ != found) {
                self->target_ = found;
                printf("[MostUds] tunnel target=0x%04X\n", found);
                fflush(stdout);
            }
            pthread_mutex_unlock(&self->mu_);
        }
    }

    static void onLink(nbt::most::LinkState st, void* arg) {
        MostUds* self = static_cast<MostUds*>(arg);
        pthread_mutex_lock(&self->mu_);
        self->linkUp_ = (st == nbt::most::kUp);
        if (self->linkUp_) {
            self->selfDev_ = self->most_.deviceId();
            printf("[MostUds] link UP self=0x%04X\n", self->selfDev_);
            fflush(stdout);
        }
        pthread_mutex_unlock(&self->mu_);
    }

    static void onRx(const nbt::most::View& m, void* arg) {
        MostUds* self = static_cast<MostUds*>(arg);
        if (m.op != 0xC || m.fblock != kFBlock || m.inst != kInst || m.fkt != kFkt || !m.data || m.len < 5) return;
        const uint8_t* p = m.data;
        if (p[0] != 0xF0 || p[1] != 0x63) return;

        pthread_mutex_lock(&self->mu_);
        if (!self->waiting_) {
            pthread_mutex_unlock(&self->mu_);
            return;
        }
        /* HU_NBT routine pending (7F 31 78) */
        if (m.len == 5 && p[2] == 0x7F && p[3] == 0x31 && p[4] == 0x78) {
            self->pending_ = true;
            pthread_cond_signal(&self->cv_);
            pthread_mutex_unlock(&self->mu_);
            return;
        }
        if (m.len >= 10 && p[2] == 0x71 && p[3] == 0x01 && p[4] == 0x0F && p[5] == 0x0B && p[6] == self->expectEcu_) {
            size_t cnt = ((size_t)p[7] << 8) | p[8];
            if (9 + cnt <= m.len) {
                const uint8_t* uds = p + 9;
                /* Target ECU response pending (7F <sid> 78) */
                if (cnt == 3 && uds[0] == 0x7F && uds[2] == 0x78) {
                    self->pending_ = true;
                    pthread_cond_signal(&self->cv_);
                    pthread_mutex_unlock(&self->mu_);
                    return;
                }
                size_t copyN = cnt < sizeof(self->replyBuf_) ? cnt : sizeof(self->replyBuf_);
                memcpy(self->replyBuf_, uds, copyN);
                self->replyLen_ = copyN;
                self->gotReply_ = true;
                pthread_cond_signal(&self->cv_);
            }
        }
        pthread_mutex_unlock(&self->mu_);
    }

    nbt::most::Client most_;
    pthread_mutex_t mu_;
    pthread_cond_t cv_;
    unsigned target_;
    unsigned selfDev_;
    bool linkUp_;
    bool started_;
    bool waiting_;
    bool gotReply_;
    bool pending_;
    uint8_t replyBuf_[256];
    size_t replyLen_;
    uint8_t expectEcu_;
};

#endif

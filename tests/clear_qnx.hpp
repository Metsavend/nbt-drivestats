/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <errno.h>
#include "../src/common/ds_clear.hpp"

/* Isolated smoke VM only. No transport or ECU code is called here. All
   fixtures are removed before the real worker is allowed to start. */
namespace clear_test {
static const char command[] = "/fs/ram3/nbt-ds-cmd";
static const char scan[] =
    "SCAN 1 57 57 2 2 3\n"
    "ECU 12 DDE Engine 2\nSGBD 0F1F90\nDTC 290B00 09\nDTC 244C00 08\n"
    "ECU 63 HU HeadUnit 1\nSGBD 0F1A30\nDTC B7F80F 08\n";

static int exercise() {
    using namespace ds_clear;
    const long long id = 9876543210LL;
    char msg[100];
    bool done = true;
    Request req = {0, 0}, duplicate = {0, 0};
#define DS_CHECK(expr) do { if (!(expr)) { printf("DS_CLEAR_FAIL line=%d %s\n", __LINE__, #expr); return 0; } } while (0)
    DS_CHECK(!snapshot() && !send(id, 0) && !take(req));
    DS_CHECK(publish(kScan, "SCAN 0 1 2 1 1 1\nECU 12 DDE Engine 1\nDTC 290B00 09\n"));
    DS_CHECK(!snapshot());
    DS_CHECK(publish(kScan, "SCAN 1 2 2 1 1 2\nECU 12 DDE Engine 2\nDTC 290B00 09\n"));
    DS_CHECK(!snapshot());
    DS_CHECK(publish(kScan, scan));
    const unsigned digest = snapshot();
    DS_CHECK(digest && !send(0, digest) && send(id, digest));
    DS_CHECK(!send(id + 1, digest));
    DS_CHECK(publish(command, "rate 250\n") && publish(command, "rate 1000\n"));
    DS_CHECK(take(req) && req.id == id && req.digest == digest);
    DS_CHECK(!take(duplicate) && access(kReq, F_OK) != 0);
    FILE* f = fopen(command, "r");
    DS_CHECK(f);
    const bool rate = fgets(msg, sizeof(msg), f) && !strcmp(msg, "rate 1000\n");
    DS_CHECK(fclose(f) == 0 && rate);
    DS_CHECK(matches(req, id) && matches(req, id + kExpiry));
    DS_CHECK(!matches(req, id - 1) && !matches(req, id + kExpiry + 1));
    char changed[sizeof(scan)];
    memcpy(changed, scan, sizeof(scan));
    changed[sizeof(scan) - 3] = '9';  // same scan counts, different DTC status
    DS_CHECK(publish(kScan, changed) && snapshot() && !matches(req, id + 1));
    DS_CHECK(!result(id, msg, sizeof(msg), done));
    reply(id, "BUSY", "Mock in progress");
    DS_CHECK(!result(id + 1, msg, sizeof(msg), done));
    DS_CHECK(result(id, msg, sizeof(msg), done) && !done && !strcmp(msg, "Mock in progress"));
    reply(id, "OK", "Mock finished");
    DS_CHECK(result(id, msg, sizeof(msg), done) && done && !strcmp(msg, "Mock finished"));
    reply(id + 1, "FAIL", "Changed scan");
    DS_CHECK(!result(id, msg, sizeof(msg), done));
    DS_CHECK(result(id + 1, msg, sizeof(msg), done) && done && !strcmp(msg, "Changed scan"));
    DS_CHECK(!take(duplicate));
#undef DS_CHECK
    return 1;
}

static int run() {
    const char* files[] = {ds_clear::kReq, ds_clear::kReply, ds_clear::kScan, command};
    for (unsigned i = 0; i < sizeof(files)/sizeof(files[0]); ++i) {
        if (access(files[i], F_OK) == 0 || errno != ENOENT) {
            printf("DS_CLEAR_UNEXPECTED_FILE %s\n", files[i]);
            return 0;
        }
    }
    int ok = exercise();
    for (unsigned i = 0; i < sizeof(files)/sizeof(files[0]); ++i) {
        if (unlink(files[i]) != 0 && errno != ENOENT) {
            printf("DS_CLEAR_CLEANUP_FAIL %s\n", files[i]);
            ok = 0;
        }
    }
    if (ok) puts("DS_CLEAR_OK");
    return ok;
}
}

/* SPDX-License-Identifier: GPL-3.0-only
 * nbt_dpf_probe.c - 100% read-only BMW N47 / N57 / B47 DDE (0x12) + ZF 8HP EGS (0x18) UDS probe.
 *
 * Run on the car over SSH to verify ZGW discovery and exact DDE DIDs in 3 seconds:
 *   ./nbt_dpf_probe [zgw_ip]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../common/hsfz_ecu.h"

struct DidDef {
    unsigned char ecu;
    unsigned short did;
    const char* name;
};

/* Common BMW F-series DDE7 (N47 / N57 EDC17C41 / EDC17C50 / EDC17CP45) & ZF 8HP EGS DIDs */
static const struct DidDef kDids[] = {
    {HSFZ_ECU_DDE, 0xF190, "DDE VIN"},
    {HSFZ_ECU_DDE, 0xF18C, "DDE Serial"},
    {HSFZ_ECU_DDE, 0x5802, "DDE Coolant temp (0.1C - 273.15 or C)"},
    {HSFZ_ECU_DDE, 0x5807, "DDE Oil temp"},
    {HSFZ_ECU_DDE, 0x580D, "DDE Battery voltage"},
    {HSFZ_ECU_DDE, 0x5803, "DDE Boost pressure"},
    {HSFZ_ECU_DDE, 0x5805, "DDE Rail pressure"},
    {HSFZ_ECU_DDE, 0x4530, "DDE DPF Soot mass"},
    {HSFZ_ECU_DDE, 0x4531, "DDE DPF Ash mass"},
    {HSFZ_ECU_DDE, 0x4532, "DDE DPF Exhaust temp before DPF"},
    {HSFZ_ECU_DDE, 0x4533, "DDE DPF Diff pressure"},
    {HSFZ_ECU_DDE, 0x4534, "DDE DPF Distance since last regen"},
    {HSFZ_ECU_DDE, 0x4535, "DDE DPF Regen status"},
    {HSFZ_ECU_DDE, 0x5821, "DDE DPF Soot (alt)"},
    {HSFZ_ECU_DDE, 0x5822, "DDE DPF Ash (alt)"},
    {HSFZ_ECU_DDE, 0x5824, "DDE DPF Temp before (alt)"},
    {HSFZ_ECU_DDE, 0x5825, "DDE DPF Regen status (alt)"},
    {HSFZ_ECU_DDE, 0x5826, "DDE DPF Dist since regen (alt)"},
    {HSFZ_ECU_EGS, 0xF190, "EGS VIN"},
    {HSFZ_ECU_EGS, 0x5903, "EGS Gearbox oil temp"},
    {HSFZ_ECU_EGS, 0x5904, "EGS Gearbox oil temp (alt)"},
};

static int try_host(const char* host)
{
    char err[96];
    int s = hsfz_connect(host, HSFZ_PORT, 1500, err, sizeof(err));
    if (s < 0) {
        printf("  connect %s:%d failed: %s\n", host, HSFZ_PORT, err);
        return -1;
    }
    printf("  CONNECTED to HSFZ gateway %s:%d!\n", host, HSFZ_PORT);
    return s;
}

int main(int argc, char** argv)
{
    char zgw[64] = "";
    int s = -1;
    unsigned i;

    printf("=== NBT-DriveStats N47/N57 Read-Only UDS Probe ===\n");
    if (argc > 1) {
        s = try_host(argv[1]);
    } else {
        if (hsfz_discover_zgw(zgw, sizeof(zgw), 1200)) {
            printf("Discovered ZGW via UDP 6811: %s\n", zgw);
            s = try_host(zgw);
        } else {
            printf("UDP 6811 ZGW discovery got no reply; trying common IPs...\n");
        }
        if (s < 0) s = try_host("169.254.199.99");
        if (s < 0) s = try_host("127.0.0.1");
    }

    if (s < 0) {
        printf("ERROR: No HSFZ gateway reachable.\n");
        return 1;
    }

    for (i = 0; i < sizeof(kDids) / sizeof(kDids[0]); ++i) {
        unsigned char buf[64];
        int n = hsfz_read_did(s, kDids[i].ecu, kDids[i].did, buf, sizeof(buf), 1200);
        if (n > 0) {
            int j;
            printf("[OK] ECU 0x%02X DID 0x%04X %-36s (%2d B):",
                   kDids[i].ecu, kDids[i].did, kDids[i].name, n);
            for (j = 0; j < n && j < 20; ++j) printf(" %02X", buf[j]);
            if (n == 2) {
                unsigned u16 = ((unsigned)buf[0] << 8) | buf[1];
                printf("  (u16=%u)", u16);
            } else if (n == 1) {
                printf("  (u8=%u)", (unsigned)buf[0]);
            }
            printf("\n");
        } else {
            printf("[--] ECU 0x%02X DID 0x%04X %-36s (rc=%d)\n",
                   kDids[i].ecu, kDids[i].did, kDids[i].name, n);
        }
        fflush(stdout);
    }

    close(s);
    printf("=== Probe complete ===\n");
    return 0;
}

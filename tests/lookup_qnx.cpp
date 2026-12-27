/* SPDX-License-Identifier: GPL-3.0-only */
#include "../src/idrive/ds_catalog.hpp"
#include "../src/idrive/ds_fault_text.hpp"
#include <stdio.h>
#include <string.h>
// SCAN_TEST_INCLUDE
int main(int argc, char** argv) {
    ds_catalog::Catalog dict={};
    ds_catalog::Match how;
    if (!dict.mapFile(argc>1 ? argv[1] : "/boot/etc/bmw-dtc.bin")) { perror("DS_MAP_FAIL"); return 1; }
    const char* s=dict.lookup(0x12,0x0F1F90,0x290B00,how);
    if (!s || how!=ds_catalog::EXACT || !strstr(s,"Measured air mass too low")) return 2;
    printf("DDE 290B00 %s\n",s);
    s=dict.lookup(0x63,0x0F1A30,0xB7F80F,how);
    if (!s || how!=ds_catalog::EXACT || !strstr(s,"GPS aerial")) return 3;
    printf("HU  B7F80F %s\n",s);
    s=dict.lookup(0x12,0x0F1F90,0x267600,how);
    if (!s || !strstr(s,"Alternatives:") || !strstr(s," / ")) return 4;
    s=dict.lookup(0x12,0,0x267600,how);
    if (s || how!=ds_catalog::AMBIGUOUS) return 5;
    s=dict.lookup(0x63,0x0F1A30,0x026300,how);
    if (!s || !strstr(s,"Transport mode")) return 6;
    if (dict.lookup(0x63,0x0F1A30,0x290B00,how) || how!=ds_catalog::OTHER_VARIANT) return 7;
    if (dict.lookup(0xff,0xff,0xfffffe,how) || how!=ds_catalog::NONE) return 8;
    unsigned codes[32]={0x290B00,0x244C00,0x245700};
    unsigned char flags[32]={9,8,9};
    static ds_fault::Rows page;
#ifdef WITH_SCAN_SAMPLE
    if (!loadFaultScan() || g_faultScan.ecuCount!=2) return 16;
    const UiEcuFaults& hu=g_faultScan.ecus[1];
    page.render(dict,hu.addr,hu.sgbd,hu.codes,hu.status,hu.count,0,false);
    if (hu.addr!=0x63 || hu.sgbd!=0x0F1A30 || !strstr(page.row[0],"[STR] B7F80F  Exact")) return 17;
    const UiEcuFaults& engine=g_faultScan.ecus[0];
    page.render(dict,engine.addr,engine.sgbd,engine.codes,engine.status,engine.count,0,false);
    if (engine.addr!=0x12 || engine.sgbd!=0x0F1F90 || engine.count!=3) return 18;
    puts("DS_SCAN_PARSER_OK");
#else
    page.render(dict,0x12,0x0F1F90,codes,flags,3,0,false);
#endif
    if (page.n<6 || !strstr(page.row[0],"[ACT] 290B00  Exact")) return 9;
    puts("DS_VIEW_BEGIN");
    for (int j=0;j<page.n;++j) puts(page.row[j]);
    puts("DS_VIEW_END");
    for (int i=0;i<32;++i) codes[i]=0x267600;
    int displayed=0;
    for(int k=0;k<32;++k) {
        page.render(dict,0x12,0x0F1F90,codes,flags,32,k,false);
        if (page.n>94 || !page.last || (k && page.prevRow!=0)) return 10;
        for(int j=0;j<page.n;++j) {
            if (strlen(page.row[j])>37) return 11;
            if (strstr(page.row[j],"267600  Exact")) ++displayed;
        }
        if (k==page.last) break;
        if (page.nextRow!=page.n-1) return 12;
    }
    if (displayed!=32) return 13;
    printf("DS_VIEW_PAGED %d faults on %d pages\n",displayed,page.last+1);
    page.render(dict,0x12,0,codes,flags,1,0,false);
    if (!strstr(page.row[1],"Multiple meanings")) return 14;
    dict.release();
    page.render(dict,0x12,0,codes,flags,1,0,false);
    if (page.n<2) return 15;
    puts("DS_VIEW_OK");
    puts("DS_LOOKUP_OK");
    return 0;
}

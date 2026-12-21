/* SPDX-License-Identifier: GPL-3.0-only
 * fuel_chart_png.hpp - Zero-dependency BMW NBT iDrive PNG dashboard renderers:
 *   1. renderFuelChartPng (560x220): Volvo-style 15-bar colored vertical fuel chart
 *   2. renderEngineDpfPng (560x260): BMW-style visual Engine & DPF telemetry card with
 *      DPF soot gauge, regen badge, and 4 color-coded temperature/pressure tiles.
 */
#ifndef NBT_DS_FUEL_CHART_PNG_HPP
#define NBT_DS_FUEL_CHART_PNG_HPP

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "bmw_dtc_db.hpp"
#include "smooth_font.hpp"
#include "xray_bg_f11.hpp"

namespace ds_chart {

static const int kMaxW = 560;
static const int kMaxH = 260;

/* Compact 3x5 uppercase + digit bitmap font */
static uint8_t glyphRow(char c, int row) {
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    static const uint8_t kDig[10][5] = {
        {7,5,5,5,7},{2,6,2,2,7},{7,1,7,4,7},{7,1,7,1,7},{5,5,7,1,1},
        {7,4,7,1,7},{7,4,7,5,7},{7,1,2,2,2},{7,5,7,5,7},{7,5,7,1,7}
    };
    if (c >= '0' && c <= '9') return kDig[c - '0'][row];
    static const uint8_t kAlpha[26][5] = {
        {2,5,7,5,5}, /* A */ {6,5,6,5,6}, /* B */ {7,4,4,4,7}, /* C */ {6,5,5,5,6}, /* D */
        {7,4,6,4,7}, /* E */ {7,4,6,4,4}, /* F */ {7,4,5,5,7}, /* G */ {5,5,7,5,5}, /* H */
        {7,2,2,2,7}, /* I */ {1,1,1,5,7}, /* J */ {5,5,6,5,5}, /* K */ {4,4,4,4,7}, /* L */
        {5,7,7,5,5}, /* M */ {5,7,7,7,5}, /* N */ {7,5,5,5,7}, /* O */ {7,5,7,4,4}, /* P */
        {7,5,5,7,1}, /* Q */ {6,5,6,5,5}, /* R */ {7,4,7,1,7}, /* S */ {7,2,2,2,2}, /* T */
        {5,5,5,5,7}, /* U */ {5,5,5,5,2}, /* V */ {5,5,7,7,5}, /* W */ {5,5,2,5,5}, /* X */
        {5,5,2,2,2}, /* Y */ {7,1,2,4,7}  /* Z */
    };
    if (c >= 'A' && c <= 'Z') return kAlpha[c - 'A'][row];
    switch (c) {
        case '-': return (row == 2) ? 7 : 0;
        case '.': return (row == 4) ? 2 : 0;
        case ':': return (row == 1 || row == 3) ? 2 : 0;
        case '/': return (row == 0) ? 1 : (row == 1 ? 1 : (row == 2 ? 2 : (row == 3 ? 4 : 4)));
        case '%': return (row == 0) ? 5 : (row == 1 ? 1 : (row == 2 ? 2 : (row == 3 ? 4 : 5)));
        case '!': return (row == 3) ? 0 : 2;
        default: return 0;
    }
}

static void putPx(uint8_t* rgb, int W, int H, int x, int y, uint8_t r, uint8_t g, uint8_t b) {
    if (x < 0 || x >= W || y < 0 || y >= H) return;
    int off = (y * W + x) * 3;
    rgb[off] = r; rgb[off + 1] = g; rgb[off + 2] = b;
}

static void fillRect(uint8_t* rgb, int W, int H, int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b) {
    for (int j = y; j < y + h; ++j)
        for (int i = x; i < x + w; ++i)
            putPx(rgb, W, H, i, j, r, g, b);
}

static void drawBox(uint8_t* rgb, int W, int H, int x, int y, int w, int h,
                    uint8_t fr, uint8_t fg, uint8_t fb, uint8_t br, uint8_t bg, uint8_t bb) {
    fillRect(rgb, W, H, x, y, w, h, fr, fg, fb);
    fillRect(rgb, W, H, x, y, w, 1, br, bg, bb);
    fillRect(rgb, W, H, x, y + h - 1, w, 1, br, bg, bb);
    fillRect(rgb, W, H, x, y, 1, h, br, bg, bb);
    fillRect(rgb, W, H, x + w - 1, y, 1, h, br, bg, bb);
}

static void drawText(uint8_t* rgb, int W, int H, int x, int y, const char* s, int scale,
                     uint8_t r, uint8_t g, uint8_t b) {
    int cx = x;
    while (*s) {
        char ch = *s++;
        if (ch != ' ') {
            for (int row = 0; row < 5; ++row) {
                uint8_t bits = glyphRow(ch, row);
                for (int col = 0; col < 3; ++col) {
                    if (bits & (4 >> col))
                        fillRect(rgb, W, H, cx + col * scale, y + row * scale, scale, scale, r, g, b);
                }
            }
        }
        cx += 4 * scale;
    }
}

/* Draw text rotated 90 degrees counter-clockwise (reads bottom-to-top) starting at (x, bottomY). */
static void drawTextVert(uint8_t* rgb, int W, int H, int x, int bottomY, const char* s, int scale,
                         uint8_t r, uint8_t g, uint8_t b) {
    int cy = bottomY;
    while (*s) {
        char ch = *s++;
        if (ch != ' ') {
            for (int row = 0; row < 5; ++row) {
                uint8_t bits = glyphRow(ch, row);
                for (int col = 0; col < 3; ++col) {
                    if (bits & (4 >> col)) {
                        /* Rotate 90 deg CCW: col goes upward (-y), row goes right (+x) */
                        fillRect(rgb, W, H, x + row * scale, cy - col * scale, scale, scale, r, g, b);
                    }
                }
            }
        }
        cy -= 4 * scale;
    }
}

static uint32_t crc32Update(uint32_t crc, const uint8_t* p, size_t n) {
    static uint32_t tab[256];
    static int init = 0;
    if (!init) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            tab[i] = c;
        }
        init = 1;
    }
    for (size_t i = 0; i < n; ++i) crc = tab[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    return crc;
}

static void putBE32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v & 0xFF);
}

static size_t writeChunk(uint8_t* out, const char type[4], const uint8_t* data, uint32_t len) {
    putBE32(out, len);
    memcpy(out + 4, type, 4);
    if (len > 0) memcpy(out + 8, data, len);
    uint32_t crc = crc32Update(0xFFFFFFFFu, out + 4, 4 + len) ^ 0xFFFFFFFFu;
    putBE32(out + 8 + len, crc);
    return 12 + len;
}

static unsigned encodeRgbPng(const uint8_t* rgb, int W, int H, uint8_t* outPng) {
    static const uint8_t kSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    size_t pos = 0;
    memcpy(outPng + pos, kSig, 8); pos += 8;

    uint8_t ihdr[13];
    putBE32(ihdr + 0, (uint32_t)W);
    putBE32(ihdr + 4, (uint32_t)H);
    ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    pos += writeChunk(outPng + pos, "IHDR", ihdr, 13);

    static uint8_t zbuf[kMaxH * (1 + kMaxW * 3) + 2048];
    size_t zpos = 0;
    zbuf[zpos++] = 0x78;
    zbuf[zpos++] = 0x01;

    uint32_t s1 = 1, s2 = 0;
    const size_t rowBytes = (size_t)(1 + W * 3);
    for (int y = 0; y < H; ++y) {
        uint8_t isLast = (y == H - 1) ? 1 : 0;
        uint16_t blen = (uint16_t)rowBytes;
        uint16_t nlen = (uint16_t)(~blen);
        zbuf[zpos++] = isLast;
        zbuf[zpos++] = (uint8_t)(blen & 0xFF);
        zbuf[zpos++] = (uint8_t)(blen >> 8);
        zbuf[zpos++] = (uint8_t)(nlen & 0xFF);
        zbuf[zpos++] = (uint8_t)(nlen >> 8);

        zbuf[zpos++] = 0;
        s2 = (s2 + s1) % 65521u;

        const uint8_t* row = rgb + y * W * 3;
        memcpy(zbuf + zpos, row, (size_t)(W * 3));
        zpos += (size_t)(W * 3);
        for (int i = 0; i < W * 3; ++i) {
            s1 += row[i];
            if (s1 >= 65521u) s1 -= 65521u;
            s2 += s1;
            if (s2 >= 65521u) s2 -= 65521u;
        }
    }
    putBE32(zbuf + zpos, (s2 << 16) | s1);
    zpos += 4;

    pos += writeChunk(outPng + pos, "IDAT", zbuf, (uint32_t)zpos);
    pos += writeChunk(outPng + pos, "IEND", NULL, 0);
    return (unsigned)pos;
}

/* 1. Volvo-style 15-bar vertical Fuel History PNG (560x220) */
static unsigned renderFuelChartPng(const double bars[15], bool is10km, uint8_t* outPng) {
    static uint8_t rgb[kMaxW * kMaxH * 3];
    const int W = 560, H = 220;
    drawBox(rgb, W, H, 0, 0, W, H, 14, 16, 20, 62, 70, 82);

    const int plotX = 48, plotY = 18, plotW = W - plotX - 18, plotH = 162;
    const int baseY = plotY + plotH;
    const double maxL = 15.0;

    for (int lv = 0; lv <= 15; lv += 5) {
        int gy = baseY - (int)((double)lv / maxL * plotH + 0.5);
        fillRect(rgb, W, H, plotX, gy, plotW, 1, lv == 0 ? 120 : 42, lv == 0 ? 126 : 48, lv == 0 ? 138 : 58);
        char lbl[8];
        snprintf(lbl, sizeof(lbl), "%2d", lv);
        drawText(rgb, W, H, 10, gy - 5, lbl, 2, 185, 195, 210);
    }

    double sum = 0.0;
    int cnt = 0;
    for (int i = 0; i < 15; ++i) if (bars[i] >= 0.0) { sum += bars[i]; ++cnt; }
    double avg = cnt > 0 ? (sum / (double)cnt) : -1.0;

    const int slotW = plotW / 15;
    const int barW = slotW - 8;
    for (int col = 0; col < 15; ++col) {
        int idx = 14 - col;
        double v = bars[idx];
        int bx = plotX + col * slotW + 4;
        fillRect(rgb, W, H, bx, plotY + 2, barW, plotH - 2, 22, 25, 32);

        if (v >= 0.0) {
            double clamped = v > maxL ? maxL : v;
            int bh = (int)(clamped / maxL * plotH + 0.5);
            if (bh < 3 && v > 0.05) bh = 3;
            int by = baseY - bh;

            uint8_t r, g, b;
            if (v < 6.5)       { r = 46;  g = 204; b = 113; }
            else if (v < 8.5)  { r = 245; g = 145; b = 35;  }
            else               { r = 235; g = 72;  b = 58;  }

            fillRect(rgb, W, H, bx, by, barW, bh, r, g, b);
            fillRect(rgb, W, H, bx, by, barW, 3,
                     (uint8_t)(r + (255 - r) / 3),
                     (uint8_t)(g + (255 - g) / 3),
                     (uint8_t)(b + (255 - b) / 3));

            /* Vertical 90-deg exact value label ("6.2") centered above (or inside tall) bar */
            char vl[8];
            snprintf(vl, sizeof(vl), "%.1f", v);
            int textH = (int)strlen(vl) * 8;
            int tx = bx + (barW - 10) / 2;
            if (by - plotY >= textH + 6) {
                drawTextVert(rgb, W, H, tx, by - 5, vl, 2, 235, 240, 248);
            } else {
                drawTextVert(rgb, W, H, tx, by + textH + 4, vl, 2, 16, 18, 22);
            }
        }

        if (col == 0 || col == 7 || col == 14) {
            int dist = (idx + 1) * (is10km ? 10 : 1);
            char xl[12];
            snprintf(xl, sizeof(xl), "-%d", dist);
            drawText(rgb, W, H, bx - 2, baseY + 10, xl, 2, 195, 205, 220);
        }
    }

    if (avg > 0.0 && avg <= maxL) {
        int ay = baseY - (int)(avg / maxL * plotH + 0.5);
        for (int x = plotX; x < plotX + plotW; x += 10)
            fillRect(rgb, W, H, x, ay, 6, 2, 95, 225, 255);
    }

    return encodeRgbPng(rgb, W, H, outPng);
}

struct EngineDashData {
    double coolantC;
    double oilC;
    double extC;
    double egsOilC;
    bool udsOk;
    int regenActive;
    double sootG;
    double ashG;
    double dpfTempC;
    double lastRegenKm;
    double boostBar;
    double railBar;
    double battV;
};

/* 2. Visual BMW-style Engine & DPF Telemetry Card PNG (560x260) */
static unsigned renderEngineDpfPng(const EngineDashData& d, uint8_t* outPng, bool et = false) {
    static uint8_t rgb[kMaxW * kMaxH * 3];
    const int W = 560, H = 260;
    drawBox(rgb, W, H, 0, 0, W, H, 12, 14, 18, 62, 70, 82);

    /* Top Card: DPF Health & Regeneration */
    drawBox(rgb, W, H, 12, 12, 536, 98, 22, 26, 34, 72, 82, 98);
    /* DPF icon (exhaust filter dots) */
    drawBox(rgb, W, H, 24, 24, 28, 18, 35, 42, 54, 235, 130, 40);
    for (int gy = 28; gy <= 38; gy += 5)
        for (int gx = 29; gx <= 47; gx += 6)
            fillRect(rgb, W, H, gx, gy, 2, 2, 245, 165, 65);

    drawText(rgb, W, H, 62, 26, "DPF FILTER", 2, 235, 240, 248);

    /* Status badge (top right) */
    if (!d.udsOk) {
        drawBox(rgb, W, H, 376, 22, 158, 24, 50, 54, 64, 110, 118, 132);
        drawText(rgb, W, H, 392, 29, et ? "UDS OOTEL" : "UDS WAITING", 2, 200, 208, 220);
    } else if (d.regenActive) {
        drawBox(rgb, W, H, 354, 22, 180, 24, 185, 38, 28, 255, 100, 80);
        drawText(rgb, W, H, 366, 29, et ? "REGEN AKTIIV!" : "REGEN ACTIVE!", 2, 255, 255, 255);
    } else {
        drawBox(rgb, W, H, 404, 22, 130, 24, 28, 115, 62, 72, 215, 125);
        drawText(rgb, W, H, 418, 29, et ? "DPF OOTEL" : "DPF IDLE", 2, 235, 255, 240);
    }

    /* DPF Soot progress bar */
    double pct = d.udsOk ? (d.sootG / 45.0 * 100.0) : 0.0;
    if (pct < 0.0) pct = 0.0;
    if (pct > 100.0) pct = 100.0;
    drawBox(rgb, W, H, 24, 54, 510, 16, 14, 16, 22, 65, 74, 88);
    int fw = (int)(pct / 100.0 * 506.0 + 0.5);
    if (fw > 0) {
        uint8_t r = pct < 55.0 ? 46 : (pct < 80.0 ? 245 : 235);
        uint8_t g = pct < 55.0 ? 204 : (pct < 80.0 ? 150 : 65);
        uint8_t b = pct < 55.0 ? 113 : (pct < 80.0 ? 35 : 55);
        fillRect(rgb, W, H, 26, 56, fw, 12, r, g, b);
    }

    char buf[64];
    if (d.udsOk) {
        snprintf(buf, sizeof(buf), "%s %.1FG %.0F%%", et ? "TAHM" : "SOOT", d.sootG, pct);
        drawText(rgb, W, H, 24, 82, buf, 2, 235, 242, 250);
        snprintf(buf, sizeof(buf), "%s %.1FG", et ? "TUHK" : "ASH", d.ashG);
        drawText(rgb, W, H, 198, 82, buf, 2, 185, 195, 210);
        snprintf(buf, sizeof(buf), "TEMP %.0FC", d.dpfTempC);
        drawText(rgb, W, H, 314, 82, buf, 2, 245, 175, 75);
        snprintf(buf, sizeof(buf), "%.0FKM", d.lastRegenKm);
        drawText(rgb, W, H, 452, 82, buf, 2, 130, 210, 255);
    } else {
        drawText(rgb, W, H, 24, 82, et ? "OOTAN ZGW / DDE 0X12" : "WAITING FOR ZGW / DDE 0X12", 2, 165, 175, 190);
    }

    /* Bottom 2x2 Telemetry Tiles */
    /* Tile 1: Coolant */
    drawBox(rgb, W, H, 12, 122, 172, 60, 22, 26, 34, 65, 74, 88);
    fillRect(rgb, W, H, 22, 134, 6, 34, d.coolantC < 60 ? 60 : (d.coolantC > 100 ? 235 : 46),
             d.coolantC < 60 ? 160 : (d.coolantC > 100 ? 65 : 204),
             d.coolantC < 60 ? 255 : (d.coolantC > 100 ? 55 : 113));
    drawText(rgb, W, H, 38, 132, et ? "JAHUTUS" : "COOLANT", 2, 165, 175, 190);
    snprintf(buf, sizeof(buf), "%.0F C", d.coolantC);
    drawText(rgb, W, H, 38, 154, buf, 3, 245, 248, 252);

    /* Tile 2: Engine Oil */
    drawBox(rgb, W, H, 194, 122, 172, 60, 22, 26, 34, 65, 74, 88);
    fillRect(rgb, W, H, 204, 134, 6, 34, d.oilC < 70 ? 60 : (d.oilC > 118 ? 235 : 245),
             d.oilC < 70 ? 160 : (d.oilC > 118 ? 65 : 165),
             d.oilC < 70 ? 255 : (d.oilC > 118 ? 55 : 45));
    drawText(rgb, W, H, 220, 132, et ? "MOOTORI OLI" : "ENGINE OIL", 2, 165, 175, 190);
    snprintf(buf, sizeof(buf), "%.0F C", d.oilC);
    drawText(rgb, W, H, 220, 154, buf, 3, 245, 248, 252);

    /* Tile 3: ZF 8HP Gearbox Oil */
    drawBox(rgb, W, H, 376, 122, 172, 60, 22, 26, 34, 65, 74, 88);
    fillRect(rgb, W, H, 386, 134, 6, 34, 90, 210, 255);
    drawText(rgb, W, H, 402, 132, et ? "ZF 8HP OLI" : "ZF 8HP OIL", 2, 165, 175, 190);
    if (d.udsOk) snprintf(buf, sizeof(buf), "%.0F C", d.egsOilC);
    else snprintf(buf, sizeof(buf), "-- C");
    drawText(rgb, W, H, 402, 154, buf, 3, 245, 248, 252);

    /* Bottom Strip: Boost / Rail / Battery / Exterior */
    drawBox(rgb, W, H, 12, 192, 536, 56, 22, 26, 34, 65, 74, 88);
    drawText(rgb, W, H, 26, 202, et ? "TURBO" : "BOOST", 2, 155, 165, 180);
    drawText(rgb, W, H, 168, 202, "RAIL", 2, 155, 165, 180);
    drawText(rgb, W, H, 310, 202, et ? "AKU" : "BATTERY", 2, 155, 165, 180);
    drawText(rgb, W, H, 444, 202, et ? "VALIS" : "EXT", 2, 155, 165, 180);

    if (d.udsOk) snprintf(buf, sizeof(buf), "%.2F BAR", d.boostBar); else snprintf(buf, sizeof(buf), "--");
    drawText(rgb, W, H, 26, 224, buf, 2, 100, 225, 255);

    if (d.udsOk) snprintf(buf, sizeof(buf), "%.0F BAR", d.railBar); else snprintf(buf, sizeof(buf), "--");
    drawText(rgb, W, H, 168, 224, buf, 2, 245, 175, 65);

    if (d.udsOk) snprintf(buf, sizeof(buf), "%.1F V", d.battV); else snprintf(buf, sizeof(buf), "--");
    drawText(rgb, W, H, 310, 224, buf, 2, 95, 225, 135);

    snprintf(buf, sizeof(buf), "%.1F C", d.extC);
    drawText(rgb, W, H, 444, 224, buf, 2, 225, 232, 240);

    return encodeRgbPng(rgb, W, H, outPng);
}

struct PerfDashData {
    double speedKmh;
    int state;       /* 0 = READY (wait 0 km/h), 1 = ARMED (at 0 km/h), 2 = RUNNING, 3 = FINISHED */
    double curSec;
    double last0_60;
    double last0_100;
    double last80_120;
    double best0_60;
    double best0_100;
    double best80_120;
};

/* 3. Performance Acceleration Timer PNG (560x260): live digital speed + 0-60 / 0-100 / 80-120 table */
static unsigned renderPerfTimerPng(const PerfDashData& p, uint8_t* outPng, bool et = false) {
    static uint8_t rgb[kMaxW * kMaxH * 3];
    const int W = 560, H = 260;
    drawBox(rgb, W, H, 0, 0, W, H, 12, 14, 18, 62, 70, 82);

    /* Left large digital speed & live timer card */
    drawBox(rgb, W, H, 12, 12, 230, 236, 20, 24, 32, 72, 82, 98);
    drawText(rgb, W, H, 26, 24, et ? "KIIRUS KM/H" : "SPEED KM/H", 2, 160, 172, 188);

    char buf[48];
    snprintf(buf, sizeof(buf), "%3.0F", p.speedKmh);
    drawText(rgb, W, H, 30, 56, buf, 7, 250, 252, 255);

    /* Status badge */
    const char* stTxt = et ? "PEATU ALUST." : "STOP TO ARM";
    uint8_t sr = 60, sg = 68, sb = 82;
    if (p.state == 1)      { stTxt = et ? "VALMIS-LAKS!" : "ARMED - GO!"; sr = 35;  sg = 145; sb = 75;  }
    else if (p.state == 2) { stTxt = et ? "MOODAB..."    : "TIMING...";   sr = 225; sg = 115; sb = 25;  }
    else if (p.state == 3) { stTxt = et ? "VALMIS!"      : "RUN DONE!";   sr = 35;  sg = 125; sb = 185; }
    drawBox(rgb, W, H, 26, 134, 202, 28, sr, sg, sb, 210, 220, 235);
    drawText(rgb, W, H, 40, 143, stTxt, 2, 255, 255, 255);

    /* Live stopwatch */
    drawText(rgb, W, H, 26, 178, et ? "AEG" : "ELAPSED", 2, 155, 165, 180);
    snprintf(buf, sizeof(buf), "%5.2F S", p.curSec);
    drawText(rgb, W, H, 26, 202, buf, 4, 245, 175, 55);

    /* Right table: Last vs Best times */
    drawBox(rgb, W, H, 254, 12, 294, 236, 20, 24, 32, 72, 82, 98);
    drawText(rgb, W, H, 268, 24, "SPRINT", 2, 160, 172, 188);
    drawText(rgb, W, H, 366, 24, et ? "VIIM." : "LAST", 2, 160, 172, 188);
    drawText(rgb, W, H, 458, 24, et ? "PARIM" : "BEST", 2, 95, 225, 135);
    fillRect(rgb, W, H, 264, 44, 274, 1, 60, 68, 82);

    struct Row { const char* label; double last; double best; };
    Row rows[3] = {
        {"0-60",   p.last0_60,   p.best0_60},
        {"0-100",  p.last0_100,  p.best0_100},
        {"80-120", p.last80_120, p.best80_120},
    };
    for (int i = 0; i < 3; ++i) {
        int ry = 64 + i * 62;
        drawBox(rgb, W, H, 264, ry - 8, 274, 48, 26, 31, 42, 52, 60, 74);
        drawText(rgb, W, H, 274, ry + 8, rows[i].label, 2, 235, 242, 250);
        if (rows[i].last > 0.0) snprintf(buf, sizeof(buf), "%.2FS", rows[i].last);
        else snprintf(buf, sizeof(buf), "--.-");
        drawText(rgb, W, H, 372, ry + 8, buf, 2, 245, 185, 70);
        if (rows[i].best > 0.0) snprintf(buf, sizeof(buf), "%.2FS", rows[i].best);
        else snprintf(buf, sizeof(buf), "--.-");
        drawText(rgb, W, H, 464, ry + 8, buf, 2, 95, 235, 145);
    }

    return encodeRgbPng(rgb, W, H, outPng);
}

struct SportDashData {
    double boostBar;
    double oilC;
    double coolantC;
    double speedKmh;
    double gLong;     /* longitudinal G (+accel, -brake) */
    double maxG;      /* peak G this drive */
    double liveL100;
};

static void drawCircleRing(uint8_t* rgb, int W, int H, int cx, int cy, int rad, uint8_t r, uint8_t g, uint8_t b) {
    for (int y = -rad; y <= rad; ++y) {
        for (int x = -rad; x <= rad; ++x) {
            int d2 = x * x + y * y;
            if (d2 >= (rad - 1) * (rad - 1) && d2 <= rad * rad)
                putPx(rgb, W, H, cx + x, cy + y, r, g, b);
        }
    }
}

/* 4. Sport & Turbo M-Style PNG (560x260): Large Boost Bar + Oil/Coolant + G-Force Ball */
static unsigned renderSportTurboPng(const SportDashData& s, uint8_t* outPng, bool et = false) {
    static uint8_t rgb[kMaxW * kMaxH * 3];
    const int W = 560, H = 260;
    drawBox(rgb, W, H, 0, 0, W, H, 12, 14, 18, 62, 70, 82);

    /* BMW M tri-color accent stripe at top */
    fillRect(rgb, W, H, 2, 2, 185, 4, 42, 158, 228);
    fillRect(rgb, W, H, 187, 2, 185, 4, 24, 56, 150);
    fillRect(rgb, W, H, 372, 2, 186, 4, 224, 42, 42);

    /* Left: Large Boost Gauge Card */
    drawBox(rgb, W, H, 12, 16, 316, 132, 20, 24, 32, 72, 82, 98);
    drawText(rgb, W, H, 26, 28, et ? "TURBO ROHK" : "TURBO BOOST", 2, 165, 178, 195);
    char buf[48];
    snprintf(buf, sizeof(buf), "%.2F BAR", s.boostBar);
    drawText(rgb, W, H, 26, 56, buf, 4, 100, 225, 255);

    /* Segmented 20-block boost bar (0.0 .. 2.5 bar) */
    double bPct = s.boostBar / 2.5;
    if (bPct < 0.0) bPct = 0.0;
    if (bPct > 1.0) bPct = 1.0;
    int lit = (int)(bPct * 20.0 + 0.5);
    for (int i = 0; i < 20; ++i) {
        int bx = 26 + i * 14;
        uint8_t r = 34, g = 40, b = 52;
        if (i < lit) {
            if (i < 11)      { r = 46;  g = 204; b = 113; }
            else if (i < 16) { r = 245; g = 155; b = 35;  }
            else             { r = 235; g = 60;  b = 50;  }
        }
        fillRect(rgb, W, H, bx, 104, 11, 28, r, g, b);
    }

    /* Bottom-Left: Oil / Coolant / Live Fuel strip */
    drawBox(rgb, W, H, 12, 158, 316, 90, 20, 24, 32, 72, 82, 98);
    drawText(rgb, W, H, 26, 170, et ? "OLI" : "OIL", 2, 155, 165, 180);
    drawText(rgb, W, H, 124, 170, et ? "JAHUTUS" : "COOLANT", 2, 155, 165, 180);
    drawText(rgb, W, H, 242, 170, et ? "KUTUS" : "FUEL", 2, 155, 165, 180);
    snprintf(buf, sizeof(buf), "%.0FC", s.oilC);
    drawText(rgb, W, H, 26, 198, buf, 3, 245, 175, 55);
    snprintf(buf, sizeof(buf), "%.0FC", s.coolantC);
    drawText(rgb, W, H, 128, 198, buf, 3, 95, 225, 135);
    snprintf(buf, sizeof(buf), "%.1F", s.liveL100);
    drawText(rgb, W, H, 242, 198, buf, 3, 235, 242, 250);

    /* Right: Longitudinal G-Meter Target */
    drawBox(rgb, W, H, 340, 16, 208, 232, 20, 24, 32, 72, 82, 98);
    drawText(rgb, W, H, 378, 28, et ? "G-MEETER" : "G-METER", 2, 165, 178, 195);

    const int cx = 444, cy = 128;
    drawCircleRing(rgb, W, H, cx, cy, 64, 72, 82, 98);
    drawCircleRing(rgb, W, H, cx, cy, 34, 48, 56, 70);
    fillRect(rgb, W, H, cx - 64, cy, 129, 1, 52, 60, 74);
    fillRect(rgb, W, H, cx, cy - 64, 1, 129, 52, 60, 74);

    /* G-force ball (clamped to +-1.0 G) */
    double gClamped = s.gLong;
    if (gClamped > 1.0) gClamped = 1.0;
    if (gClamped < -1.0) gClamped = -1.0;
    int by = cy - (int)(gClamped * 56.0);
    fillRect(rgb, W, H, cx - 7, by - 7, 15, 15, 255, 110, 35);
    fillRect(rgb, W, H, cx - 4, by - 4, 9, 9, 255, 210, 140);

    snprintf(buf, sizeof(buf), "%+.2FG  MAX %.2FG", s.gLong, s.maxG);
    drawText(rgb, W, H, 354, 216, buf, 2, 235, 242, 250);

    return encodeRgbPng(rgb, W, H, outPng);
}

struct InjectorDashData {
    int cylCount;     /* 4 (N47/B47) or 6 (N57) */
    bool udsOk;
    double corr[6];   /* mg/hub, typically -3.0 .. +3.0 */
};

/* 5. N47 (4-cyl) / N57 (6-cyl) Injector Smooth-Running Corrections PNG (560x260) */
static unsigned renderInjectorsPng(const InjectorDashData& d, uint8_t* outPng, bool et = false) {
    static uint8_t rgb[kMaxW * kMaxH * 3];
    const int W = 560, H = 260;
    drawBox(rgb, W, H, 0, 0, W, H, 12, 14, 18, 62, 70, 82);

    int nCyl = (d.cylCount == 6) ? 6 : 4;
    char buf[48];
    snprintf(buf, sizeof(buf), et ? "PIHUSTID (%d-SIL) MG/HUB" : "INJECTORS (%d-CYL) MG/HUB", nCyl);
    drawText(rgb, W, H, 16, 16, buf, 2, 235, 240, 248);

    double maxAbs = 0.0;
    for (int i = 0; i < nCyl; ++i) {
        double a = d.corr[i] < 0 ? -d.corr[i] : d.corr[i];
        if (a > maxAbs) maxAbs = a;
    }
    if (!d.udsOk) {
        drawBox(rgb, W, H, 404, 10, 142, 22, 50, 54, 64, 110, 118, 132);
        drawText(rgb, W, H, 418, 16, et ? "UDS OOTEL" : "UDS WAITING", 2, 200, 208, 220);
    } else if (maxAbs < 1.5) {
        drawBox(rgb, W, H, 424, 10, 122, 22, 28, 115, 62, 72, 215, 125);
        drawText(rgb, W, H, 444, 16, et ? "KOIK OK" : "ALL OK", 2, 235, 255, 240);
    } else {
        drawBox(rgb, W, H, 402, 10, 144, 22, 185, 95, 22, 255, 175, 70);
        drawText(rgb, W, H, 414, 16, et ? "KONTROLLI!" : "CHECK INJ!", 2, 255, 255, 255);
    }

    /* Bipolar chart area: +3.0 at top, 0.0 in middle, -3.0 at bottom */
    const int plotX = 56, plotY = 46, plotW = 486, plotH = 172;
    const int midY = plotY + plotH / 2;
    drawBox(rgb, W, H, plotX, plotY, plotW, plotH, 18, 21, 28, 55, 62, 76);

    /* Horizontal reference lines: +3, +1.5, 0, -1.5, -3 */
    fillRect(rgb, W, H, plotX, midY, plotW, 2, 140, 150, 168);
    fillRect(rgb, W, H, plotX, plotY + plotH / 4, plotW, 1, 45, 52, 64);
    fillRect(rgb, W, H, plotX, plotY + (3 * plotH) / 4, plotW, 1, 45, 52, 64);
    drawText(rgb, W, H, 8, plotY + 2, "+3.0", 2, 165, 175, 190);
    drawText(rgb, W, H, 16, midY - 5, "0.0", 2, 205, 215, 230);
    drawText(rgb, W, H, 8, plotY + plotH - 12, "-3.0", 2, 165, 175, 190);

    const int slotW = plotW / nCyl;
    const int barW = (nCyl == 4) ? 58 : 42;
    for (int i = 0; i < nCyl; ++i) {
        int bx = plotX + i * slotW + (slotW - barW) / 2;
        double v = d.udsOk ? d.corr[i] : 0.0;
        double c = v;
        if (c > 3.0) c = 3.0;
        if (c < -3.0) c = -3.0;
        double av = c < 0 ? -c : c;

        uint8_t r = 46, g = 204, b = 113;
        if (av >= 2.0)      { r = 235; g = 72;  b = 58; }
        else if (av >= 1.0) { r = 245; g = 155; b = 35; }

        int bh = (int)((av / 3.0) * (plotH / 2 - 6) + 0.5);
        if (bh < 3 && av > 0.02) bh = 3;
        if (c >= 0.0) {
            fillRect(rgb, W, H, bx, midY - bh, barW, bh, r, g, b);
        } else {
            fillRect(rgb, W, H, bx, midY + 2, barW, bh, r, g, b);
        }

        snprintf(buf, sizeof(buf), "C%d", i + 1);
        drawText(rgb, W, H, bx + barW / 2 - 8, plotY + plotH + 8, buf, 2, 195, 205, 220);
        if (d.udsOk) {
            snprintf(buf, sizeof(buf), "%+.2F", v);
            int ty = (c >= 0.0) ? (midY - bh - 16) : (midY + bh + 6);
            if (ty < plotY + 4) ty = plotY + 4;
            if (ty > plotY + plotH - 14) ty = plotY + plotH - 14;
            drawText(rgb, W, H, bx + 2, ty, buf, 2, 235, 242, 250);
        }
    }

    return encodeRgbPng(rgb, W, H, outPng);
}

struct BatteryDashData {
    bool udsOk;
    double voltageV;
    double currentA;   /* + charging, - discharging */
    double socPct;     /* 0..100% */
    double tempC;
};

/* 6. Battery & IBS Alternator Monitor PNG (560x260) */
static unsigned renderBatteryIbsPng(const BatteryDashData& b, uint8_t* outPng, bool et = false) {
    static uint8_t rgb[kMaxW * kMaxH * 3];
    const int W = 560, H = 260;
    drawBox(rgb, W, H, 0, 0, W, H, 12, 14, 18, 62, 70, 82);

    /* Top Battery Graphic + SoC % */
    drawBox(rgb, W, H, 12, 12, 536, 114, 20, 24, 32, 72, 82, 98);
    drawText(rgb, W, H, 26, 24, et ? "AKU / IBS" : "BATTERY / IBS", 2, 235, 240, 248);

    /* Charging / Idle / Low badge */
    if (!b.udsOk) {
        drawBox(rgb, W, H, 386, 20, 148, 24, 50, 54, 64, 110, 118, 132);
        drawText(rgb, W, H, 400, 27, et ? "UDS OOTEL" : "UDS WAITING", 2, 200, 208, 220);
    } else if (b.voltageV >= 13.4) {
        drawBox(rgb, W, H, 400, 20, 134, 24, 28, 115, 62, 72, 215, 125);
        drawText(rgb, W, H, 414, 27, et ? "LAEB" : "CHARGING", 2, 235, 255, 240);
    } else if (b.voltageV < 11.9) {
        drawBox(rgb, W, H, 400, 20, 134, 24, 185, 38, 28, 255, 100, 80);
        drawText(rgb, W, H, 412, 27, et ? "AKU TUHI!" : "LOW BATT!", 2, 255, 255, 255);
    } else {
        drawBox(rgb, W, H, 396, 20, 138, 24, 42, 78, 128, 95, 165, 235);
        drawText(rgb, W, H, 408, 27, et ? "TUHJENEB" : "DISCHARGE", 2, 235, 245, 255);
    }

    /* Large battery bar icon */
    double soc = b.udsOk ? b.socPct : 0.0;
    if (soc < 0.0) soc = 0.0;
    if (soc > 100.0) soc = 100.0;
    drawBox(rgb, W, H, 26, 56, 370, 52, 14, 16, 22, 130, 140, 155);
    fillRect(rgb, W, H, 396, 70, 10, 24, 130, 140, 155); /* battery terminal nub */
    int fw = (int)(soc / 100.0 * 362.0 + 0.5);
    if (fw > 0) {
        uint8_t r = soc >= 60.0 ? 46 : (soc >= 35.0 ? 245 : 235);
        uint8_t g = soc >= 60.0 ? 204 : (soc >= 35.0 ? 155 : 65);
        uint8_t bl = soc >= 60.0 ? 113 : (soc >= 35.0 ? 35 : 55);
        fillRect(rgb, W, H, 30, 60, fw, 44, r, g, bl);
    }

    char buf[48];
    if (b.udsOk) snprintf(buf, sizeof(buf), "%.0F%%", soc);
    else snprintf(buf, sizeof(buf), "--%%");
    drawText(rgb, W, H, 424, 68, buf, 5, 245, 248, 252);

    /* Bottom 3 Telemetry Tiles: Voltage / Current / Battery Temp */
    drawBox(rgb, W, H, 12, 138, 172, 110, 20, 24, 32, 72, 82, 98);
    drawText(rgb, W, H, 26, 152, et ? "PINGE" : "VOLTAGE", 2, 160, 172, 188);
    if (b.udsOk) snprintf(buf, sizeof(buf), "%.2FV", b.voltageV); else snprintf(buf, sizeof(buf), "--.-V");
    drawText(rgb, W, H, 24, 186, buf, 3, 95, 225, 145);

    drawBox(rgb, W, H, 194, 138, 172, 110, 20, 24, 32, 72, 82, 98);
    drawText(rgb, W, H, 208, 152, et ? "VOOL" : "CURRENT", 2, 160, 172, 188);
    if (b.udsOk) snprintf(buf, sizeof(buf), "%+.1FA", b.currentA); else snprintf(buf, sizeof(buf), "--.-A");
    drawText(rgb, W, H, 204, 186, buf, 3, 100, 225, 255);

    drawBox(rgb, W, H, 376, 138, 172, 110, 20, 24, 32, 72, 82, 98);
    drawText(rgb, W, H, 390, 152, et ? "AKU TEMP" : "BATT TEMP", 2, 160, 172, 188);
    if (b.udsOk) snprintf(buf, sizeof(buf), "%.0F C", b.tempC); else snprintf(buf, sizeof(buf), "-- C");
    drawText(rgb, W, H, 392, 186, buf, 3, 245, 175, 55);

    return encodeRgbPng(rgb, W, H, outPng);
}

struct DtcItem {
    char ecu[8];      /* "DDE" or "EGS" */
    uint32_t code;    /* 24-bit BMW hex DTC */
    uint8_t status;   /* UDS status mask */
};

struct DtcDashData {
    bool scanned;
    int count;
    DtcItem items[6];
};

/* 7. Read-Only UDS 0x19 02 DTC Fault Reader Card PNG (560x260) with Offline EN/ET Descriptions */
static unsigned renderDtcPng(const DtcDashData& d, uint8_t* outPng, bool et = false) {
    static uint8_t rgb[kMaxW * kMaxH * 3];
    const int W = 560, H = 260;
    drawBox(rgb, W, H, 0, 0, W, H, 12, 14, 18, 62, 70, 82);

    drawText(rgb, W, H, 16, 14, et ? "VEAKOODID (DDE + EGS)" : "FAULT CODES (DDE + EGS)", 2, 235, 240, 248);

    char buf[64];
    if (!d.scanned) {
        drawBox(rgb, W, H, 16, 48, 528, 196, 20, 24, 32, 72, 82, 98);
        drawText(rgb, W, H, 76, 122, et ? "VAJUTA SKANNI VEAKOODE" : "PRESS SCAN FAULT CODES", 2, 175, 185, 200);
        drawText(rgb, W, H, 118, 152, "100% READ-ONLY UDS 0X19", 2, 120, 135, 155);
    } else if (d.count == 0) {
        drawBox(rgb, W, H, 16, 48, 528, 196, 22, 68, 42, 72, 215, 125);
        drawText(rgb, W, H, 118, 114, et ? "0 VEAKOODI!" : "0 FAULTS FOUND!", 3, 235, 255, 242);
        drawText(rgb, W, H, 112, 158, et ? "DDE 0X12 + EGS 0X18 PUHAS" : "DDE 0X12 + EGS 0X18 CLEAN", 2, 185, 240, 205);
    } else {
        if (et) snprintf(buf, sizeof(buf), "%d VIGA", d.count);
        else snprintf(buf, sizeof(buf), "%d FAULT%s", d.count, d.count == 1 ? "" : "S");
        drawBox(rgb, W, H, 420, 8, 126, 24, 185, 38, 28, 255, 100, 80);
        drawText(rgb, W, H, 434, 15, buf, 2, 255, 255, 255);

        /* Up to 4 rich 2-line fault cards (48px each) showing ECU + hex code + translated description */
        int shown = d.count > 4 ? 4 : d.count;
        for (int i = 0; i < shown; ++i) {
            int ry = 42 + i * 52;
            bool active = (d.items[i].status & 0x01) != 0;
            drawBox(rgb, W, H, 16, ry, 528, 46, 24, 28, 38, active ? 220 : 80, active ? 75 : 90, active ? 60 : 108);
            drawText(rgb, W, H, 26, ry + 7, d.items[i].ecu, 2, 100, 225, 255);
            snprintf(buf, sizeof(buf), "%06X", (unsigned)(d.items[i].code & 0xFFFFFFu));
            drawText(rgb, W, H, 96, ry + 7, buf, 2, 245, 248, 252);
            const char* stLbl = active ? (et ? "AKTIIVNE" : "ACTIVE") : (et ? "SALVEST." : "STORED");
            drawText(rgb, W, H, 412, ry + 7, stLbl, 2,
                     active ? 255 : 245, active ? 105 : 185, active ? 90 : 75);
            const char* desc = ds_dtc::lookup(d.items[i].code, et);
            drawText(rgb, W, H, 26, ry + 26, desc, 2, 215, 225, 240);
        }
    }

    return encodeRgbPng(rgb, W, H, outPng);
}

static void drawLineSeg(uint8_t* rgb, int W, int H, int x0, int y0, int x1, int y1,
                        uint8_t r, uint8_t g, uint8_t b) {
    int dx = x1 - x0; if (dx < 0) dx = -dx;
    int sx = x0 < x1 ? 1 : -1;
    int dy = y1 - y0; if (dy > 0) dy = -dy;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        putPx(rgb, W, H, x0, y0, r, g, b);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void drawPolyWire(uint8_t* rgb, int W, int H, const int* pts, int n, bool closed,
                         uint8_t r, uint8_t g, uint8_t b) {
    for (int i = 0; i + 1 < n; ++i)
        drawLineSeg(rgb, W, H, pts[i * 2], pts[i * 2 + 1], pts[(i + 1) * 2], pts[(i + 1) * 2 + 1], r, g, b);
    if (closed && n >= 2)
        drawLineSeg(rgb, W, H, pts[(n - 1) * 2], pts[(n - 1) * 2 + 1], pts[0], pts[1], r, g, b);
}

struct CarXrayData {
    double coolantC;
    double oilC;
    double egsOilC;
    double extC;
    double sootG;
    double dpfTempC;
    int regenActive;
    double boostBar;
    double socPct;
    double battV;
    double rangeKm;
    double gLong;
    double maxG;
    bool udsOk;
    bool battOk;
};

static void blendRect(uint8_t* rgb, int W, int H, int x, int y, int w, int h,
                      uint8_t r, uint8_t g, uint8_t b, uint8_t alpha) {
    for (int j = y; j < y + h; ++j)
        for (int i = x; i < x + w; ++i)
            ds_font::blendPx(rgb, W, H, i, j, r, g, b, alpha);
}

static void drawSmoothGlassBox(uint8_t* rgb, int W, int H, int x, int y, int w, int h,
                               uint8_t fr, uint8_t fg, uint8_t fb, uint8_t fa,
                               uint8_t br, uint8_t bg, uint8_t bb, uint8_t ba) {
    blendRect(rgb, W, H, x + 1, y + 1, w - 2, h - 2, fr, fg, fb, fa);
    blendRect(rgb, W, H, x + 1, y, w - 2, 1, br, bg, bb, ba);
    blendRect(rgb, W, H, x + 1, y + h - 1, w - 2, 1, br, bg, bb, ba);
    blendRect(rgb, W, H, x, y + 1, 1, h - 2, br, bg, bb, ba);
    blendRect(rgb, W, H, x + w - 1, y + 1, 1, h - 2, br, bg, bb, ba);
}

/* 8. BMW F11 Top-Down Photorealistic X-Ray Live Overview PNG (560x260) */
static unsigned renderCarXrayPng(const CarXrayData& x, uint8_t* outPng, bool et = false) {
    static uint8_t rgb[kMaxW * kMaxH * 3];
    const int W = 560, H = 260;

    /* 1. Blit photorealistic BMW F11 Touring top-down X-Ray background */
    ds_bg::blitF11XrayBg(rgb, W * H);

    /* Subtle top header bar */
    char buf[48];
    ds_font::drawSmoothText(rgb, W, H, 14, 18, et ? "BMW F11 RONTGEN" : "BMW F11 X-RAY", 12, 175, 195, 220);
    snprintf(buf, sizeof(buf), "%s %.0f C", et ? "VALI" : "EXT", x.extC);
    ds_font::drawSmoothText(rgb, W, H, 210, 18, buf, 12, 130, 195, 245);
    if (x.rangeKm > 0.5) {
        snprintf(buf, sizeof(buf), "%.0f km", x.rangeKm);
        ds_font::drawSmoothText(rgb, W, H, 330, 18, buf, 12, 245, 180, 65);
    }

    /* Helper: subtle dark halo behind numbers for 100% contrast over wireframe lines */
    /* 1. Front Engine Bay: Coolant (top) & Oil (bottom) */
    uint8_t cr = (x.coolantC > 100.0) ? 255 : (x.coolantC >= 65.0 ? 245 : 105);
    uint8_t cg = (x.coolantC > 100.0) ? 85  : (x.coolantC >= 65.0 ? 250 : 205);
    uint8_t cb = (x.coolantC > 100.0) ? 75  : (x.coolantC >= 65.0 ? 255 : 255);
    blendRect(rgb, W, H, 76, 76, 64, 42, 0, 0, 0, 145);
    ds_font::drawSmoothCentered(rgb, W, H, 108, 79, et ? "VESI" : "COOL", 12, 165, 185, 205);
    snprintf(buf, sizeof(buf), "%.0fC", x.coolantC);
    ds_font::drawSmoothCentered(rgb, W, H, 108, 93, buf, 18, cr, cg, cb);

    uint8_t or_ = (x.oilC > 115.0) ? 255 : (x.oilC >= 70.0 ? 245 : 250);
    uint8_t og  = (x.oilC > 115.0) ? 85  : (x.oilC >= 70.0 ? 250 : 195);
    uint8_t ob  = (x.oilC > 115.0) ? 75  : (x.oilC >= 70.0 ? 255 : 85);
    blendRect(rgb, W, H, 76, 134, 64, 42, 0, 0, 0, 145);
    ds_font::drawSmoothCentered(rgb, W, H, 108, 137, et ? "OLI" : "OIL", 12, 165, 185, 205);
    snprintf(buf, sizeof(buf), "%.0fC", x.oilC);
    ds_font::drawSmoothCentered(rgb, W, H, 108, 151, buf, 18, or_, og, ob);

    /* 2. Mid-Front / Gearbox: ATF & Boost */
    blendRect(rgb, W, H, 152, 76, 68, 42, 0, 0, 0, 145);
    ds_font::drawSmoothCentered(rgb, W, H, 186, 79, et ? "KAST" : "ATF", 12, 165, 185, 205);
    if (x.egsOilC > -20.0) snprintf(buf, sizeof(buf), "%.0fC", x.egsOilC);
    else snprintf(buf, sizeof(buf), "--C");
    ds_font::drawSmoothCentered(rgb, W, H, 186, 93, buf, 18, 125, 215, 255);

    blendRect(rgb, W, H, 152, 134, 68, 42, 0, 0, 0, 145);
    ds_font::drawSmoothCentered(rgb, W, H, 186, 137, et ? "ROHK" : "BOOST", 12, 165, 185, 205);
    if (x.udsOk) snprintf(buf, sizeof(buf), "%.1fB", x.boostBar);
    else snprintf(buf, sizeof(buf), "--B");
    ds_font::drawSmoothCentered(rgb, W, H, 186, 151, buf, 18, 250, 185, 65);

    /* 3. Center Underbody: Glowing translucent DPF Soot Pill */
    bool dpfHot = x.regenActive || (x.udsOk && x.sootG >= 40.0);
    bool dpfWarn = !dpfHot && (x.udsOk && x.sootG >= 25.0);
    uint8_t pfr = dpfHot ? 145 : (dpfWarn ? 135 : 22);
    uint8_t pfg = dpfHot ? 20  : (dpfWarn ? 82  : 95);
    uint8_t pfb = dpfHot ? 20  : (dpfWarn ? 15  : 55);
    uint8_t pbr = dpfHot ? 255 : (dpfWarn ? 250 : 80);
    uint8_t pbg = dpfHot ? 80  : (dpfWarn ? 185 : 230);
    uint8_t pbb = dpfHot ? 70  : (dpfWarn ? 55  : 135);
    /* Soft outer glow */
    blendRect(rgb, W, H, 228, 142, 92, 50, pfr, pfg, pfb, 55);
    drawSmoothGlassBox(rgb, W, H, 232, 146, 84, 42, pfr, pfg, pfb, 185, pbr, pbg, pbb, 230);
    ds_font::drawSmoothCentered(rgb, W, H, 274, 149, x.regenActive ? "DPF REGEN!" : "DPF", 12, 235, 240, 248);
    if (x.udsOk) snprintf(buf, sizeof(buf), "%.0f g", x.sootG);
    else snprintf(buf, sizeof(buf), "-- g");
    ds_font::drawSmoothCentered(rgb, W, H, 274, 163, buf, 18, 255, 255, 255);

    /* 4. Rear Trunk: Battery SoC % + Voltage */
    uint8_t br = (!x.battOk || x.socPct >= 75.0) ? 95  : (x.socPct >= 55.0 ? 250 : 255);
    uint8_t bg = (!x.battOk || x.socPct >= 75.0) ? 235 : (x.socPct >= 55.0 ? 190 : 85);
    uint8_t bb = (!x.battOk || x.socPct >= 75.0) ? 140 : (x.socPct >= 55.0 ? 60  : 75);
    blendRect(rgb, W, H, 326, 94, 72, 62, 0, 0, 0, 150);
    ds_font::drawSmoothCentered(rgb, W, H, 362, 97, et ? "AKU" : "BATT", 12, 165, 185, 205);
    if (x.battOk) snprintf(buf, sizeof(buf), "%.0f%%", x.socPct);
    else snprintf(buf, sizeof(buf), "--%%");
    ds_font::drawSmoothCentered(rgb, W, H, 362, 112, buf, 18, br, bg, bb);
    if (x.battV > 5.0) snprintf(buf, sizeof(buf), "%.1fV", x.battV);
    else snprintf(buf, sizeof(buf), "--V");
    ds_font::drawSmoothCentered(rgb, W, H, 362, 136, buf, 12, 205, 220, 235);

    /* 5. Exhaust Temp below rear right */
    ds_font::drawSmoothText(rgb, W, H, 272, 232, et ? "SUMMUTI" : "EXHAUST", 12, 155, 170, 190);
    if (x.udsOk) snprintf(buf, sizeof(buf), "%.0f C", x.dpfTempC);
    else snprintf(buf, sizeof(buf), "-- C");
    ds_font::drawSmoothText(rgb, W, H, 338, 226, buf, 18, 255, 165, 75);

    /* 6. Right Panel: Sleek G-Force Radar (cx=490, cy=130) */
    const int gx = 490, gy = 130;
    drawCircleRing(rgb, W, H, gx, gy, 50, 55, 68, 86);
    drawCircleRing(rgb, W, H, gx, gy, 25, 38, 48, 62);
    blendRect(rgb, W, H, gx - 50, gy, 100, 1, 80, 96, 120, 140);
    blendRect(rgb, W, H, gx, gy - 50, 1, 100, 80, 96, 120, 140);
    ds_font::drawSmoothCentered(rgb, W, H, gx, gy - 68, "ACCEL", 12, 150, 168, 190);
    ds_font::drawSmoothCentered(rgb, W, H, gx, gy + 54, "BRAKE", 12, 150, 168, 190);
    ds_font::drawSmoothText(rgb, W, H, gx - 61, gy - 6, "L", 12, 150, 168, 190);
    ds_font::drawSmoothText(rgb, W, H, gx + 55, gy - 6, "R", 12, 150, 168, 190);

    double gClamp = x.gLong;
    if (gClamp > 1.0) gClamp = 1.0;
    if (gClamp < -1.0) gClamp = -1.0;
    int dotY = gy - (int)(gClamp * 46.0);
    /* Glowing amber G-dot */
    for (int dy = -9; dy <= 9; ++dy) {
        for (int dx = -9; dx <= 9; ++dx) {
            int d2 = dx * dx + dy * dy;
            if (d2 <= 81) {
                uint8_t a = (d2 <= 16) ? 255 : (uint8_t)(220 - (d2 - 16) * 3);
                if (d2 <= 16) ds_font::blendPx(rgb, W, H, gx + dx, dotY + dy, 255, 240, 210, 255);
                else ds_font::blendPx(rgb, W, H, gx + dx, dotY + dy, 255, 115, 20, a);
            }
        }
    }
    snprintf(buf, sizeof(buf), "MAX %.2fG", x.maxG);
    ds_font::drawSmoothCentered(rgb, W, H, gx, 238, buf, 12, 190, 205, 225);

    return encodeRgbPng(rgb, W, H, outPng);
}

} // namespace ds_chart

#endif

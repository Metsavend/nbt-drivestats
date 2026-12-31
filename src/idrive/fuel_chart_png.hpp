/* SPDX-License-Identifier: GPL-3.0-only
 * fuel_chart_png.hpp - Zero-dependency BMW NBT iDrive PNG dashboard renderers:
 *   1. renderFuelChartPng (560x220): Volvo-style 15-bar colored vertical fuel chart
 *   2. renderEngineDpfPng (560x260): BMW-style visual Engine & DPF telemetry card with
 *      DPF pressure, temperature and regeneration, or an engine and gearbox summary.
 */
#ifndef NBT_DS_FUEL_CHART_PNG_HPP
#define NBT_DS_FUEL_CHART_PNG_HPP

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../common/ds_valid.hpp"
#include "ds_regen_ui.hpp"
#include "bmw_dtc_db.hpp"
#include "smooth_font.hpp"
#include "xray_bg_f11.hpp"
#include "ds_sprites_3d.hpp"

namespace ds_chart {

static const int kMaxW = 960;
static const int kMaxH = 385;
static uint8_t g_lastCardRgb[560 * 260 * 3];
static int g_lastCardW = 560;
static int g_lastCardH = 260;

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
    if (W <= 560 && H <= 260) {
        memcpy(g_lastCardRgb, rgb, (size_t)(W * H * 3));
        g_lastCardW = W;
        g_lastCardH = H;
    }
    if (!outPng) return 0; /* Fullscreen uses the RGB card directly. */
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

static void drawDarkBg(uint8_t* rgb, int W, int H) {
    for (int y = 0; y < H; ++y) {
        uint8_t r = (uint8_t)(8 + (y * 6) / H);
        uint8_t g = (uint8_t)(10 + (y * 8) / H);
        uint8_t b = (uint8_t)(15 + (y * 10) / H);
        for (int x = 0; x < W; ++x) {
            int off = (y * W + x) * 3;
            rgb[off] = r; rgb[off + 1] = g; rgb[off + 2] = b;
        }
    }
    fillRect(rgb, W, H, 0, 0, W, 1, 48, 58, 74);
    fillRect(rgb, W, H, 0, H - 1, W, 1, 48, 58, 74);
    fillRect(rgb, W, H, 0, 0, 1, H, 48, 58, 74);
    fillRect(rgb, W, H, W - 1, 0, 1, H, 48, 58, 74);
}

static void drawCard(uint8_t* rgb, int W, int H, int x, int y, int w, int h,
                     uint8_t br = 56, uint8_t bg = 68, uint8_t bb = 86) {
    drawBox(rgb, W, H, x, y, w, h, 18, 22, 30, br, bg, bb);
    fillRect(rgb, W, H, x + 1, y + 1, w - 2, 1, 30, 38, 52);
}

/* Filled circle with smooth anti-aliased edge */
static void drawFilledCircleAA(uint8_t* rgb, int W, int H, int cx, int cy, int rad, uint8_t r, uint8_t g, uint8_t b) {
    for (int dy = -rad - 1; dy <= rad + 1; ++dy) {
        for (int dx = -rad - 1; dx <= rad + 1; ++dx) {
            double dist = sqrt((double)(dx * dx + dy * dy));
            if (dist <= rad - 0.5) putPx(rgb, W, H, cx + dx, cy + dy, r, g, b);
            else if (dist < rad + 0.5) {
                uint8_t a = (uint8_t)((rad + 0.5 - dist) * 255.0);
                ds_font::blendPx(rgb, W, H, cx + dx, cy + dy, r, g, b, a);
            }
        }
    }
}

/* Thick anti-aliased circle ring */
static void drawRingAA(uint8_t* rgb, int W, int H, int cx, int cy, int rad, int thick, uint8_t r, uint8_t g, uint8_t b) {
    double inner = rad - thick * 0.5, outer = rad + thick * 0.5;
    for (int dy = -rad - thick; dy <= rad + thick; ++dy) {
        for (int dx = -rad - thick; dx <= rad + thick; ++dx) {
            double d = sqrt((double)(dx * dx + dy * dy));
            if (d >= inner && d <= outer) putPx(rgb, W, H, cx + dx, cy + dy, r, g, b);
            else if (d >= inner - 1.0 && d < inner)
                ds_font::blendPx(rgb, W, H, cx + dx, cy + dy, r, g, b, (uint8_t)((d - (inner - 1.0)) * 255.0));
            else if (d > outer && d <= outer + 1.0)
                ds_font::blendPx(rgb, W, H, cx + dx, cy + dy, r, g, b, (uint8_t)((outer + 1.0 - d) * 255.0));
        }
    }
}

/* BMW M-Performance diagonal 3-stripe accent in top-right corner of a card */
static void drawMStripeCorner(uint8_t* rgb, int W, int H, int cardX, int cardY, int cardW,
                              uint8_t r, uint8_t g, uint8_t b) {
    const int baseX = cardX + cardW - 36;
    for (int s = 0; s < 3; ++s) {
        int sx = baseX + s * 9;
        uint8_t sr = (uint8_t)(r * (0.45 + 0.27 * s));
        uint8_t sg = (uint8_t)(g * (0.45 + 0.27 * s));
        uint8_t sb = (uint8_t)(b * (0.45 + 0.27 * s));
        for (int dy = 0; dy < 18; ++dy) {
            int px = sx + (18 - dy) / 2;
            for (int w = 0; w < 4; ++w) {
                int xx = px + w;
                if (xx > cardX + 1 && xx < cardX + cardW - 1)
                    putPx(rgb, W, H, xx, cardY + 2 + dy, sr, sg, sb);
            }
        }
    }
}

/* Segmented BMW ID6/ID7 LED Arc Gauge (240 deg sweep from 150 deg to 390 deg, 30 radial ticks).
 * colorMode: 0=Thermal (blue->green->amber->red), 1=Boost/RPM (cyan->white->amber->red), 2=DPF (green->amber->red) */
static void drawSegmentedArcGauge(uint8_t* rgb, int W, int H, int cx, int cy, int rOut, int rIn,
                                  double pct, int colorMode, const char* bigVal, const char* unitStr,
                                  const char* titleStr, const char* subStr) {
    if (pct < 0.0) pct = 0.0;
    if (pct > 1.0) pct = 1.0;
    const int nSeg = 32;
    const double startDeg = 140.0;
    const double sweepDeg = 260.0;
    const int litSeg = (int)(pct * nSeg + 0.5);

    for (int dy = -rOut - 2; dy <= rOut + 2; ++dy) {
        for (int dx = -rOut - 2; dx <= rOut + 2; ++dx) {
            double dist = sqrt((double)(dx * dx + dy * dy));
            if (dist < rIn || dist > rOut) continue;
            double ang = atan2((double)dy, (double)dx) * 180.0 / 3.14159265358979323846;
            if (ang < 0.0) ang += 360.0;
            double rel = ang - startDeg;
            if (rel < 0.0) rel += 360.0;
            if (rel > sweepDeg) continue;

            double f = rel / sweepDeg;
            double segPos = f * nSeg;
            int idx = (int)segPos;
            double frac = segPos - idx;
            if (frac < 0.14 || frac > 0.86) continue; // crisp dark radial gap between LED segments

            uint8_t r = 34, g = 42, b = 56;
            if (idx < litSeg) {
                if (colorMode == 0) { // Thermal: blue -> green -> amber -> red
                    if (f < 0.30)      { r = 56;  g = 188; b = 248; }
                    else if (f < 0.72) { r = 46;  g = 224; b = 132; }
                    else if (f < 0.86) { r = 250; g = 165; b = 38;  }
                    else               { r = 242; g = 58;  b = 52;  }
                } else if (colorMode == 1) { // Boost / RPM: cyan -> pure white -> amber -> red
                    if (f < 0.35)      { r = 64;  g = 196; b = 255; }
                    else if (f < 0.72) { r = 232; g = 242; b = 255; }
                    else if (f < 0.86) { r = 250; g = 158; b = 38;  }
                    else               { r = 242; g = 52;  b = 52;  }
                } else { // DPF: green -> yellow-amber -> red
                    if (f < 0.55)      { r = 46;  g = 220; b = 138; }
                    else if (f < 0.82) { r = 250; g = 178; b = 42;  }
                    else               { r = 242; g = 58;  b = 52;  }
                }
            } else {
                // Dim background zone tint on unlit segments so redline/green zone is visible
                if (f >= 0.86) { r = 74; g = 26; b = 30; }
                else if (colorMode == 0 && f >= 0.30 && f < 0.72) { r = 24; g = 52; b = 42; }
            }
            putPx(rgb, W, H, cx + dx, cy + dy, r, g, b);
        }
    }

    if (bigVal && bigVal[0])
        ds_font::drawSmoothCentered(rgb, W, H, cx, cy - 14, bigVal, 22, 248, 250, 255);
    if (unitStr && unitStr[0])
        ds_font::drawSmoothCentered(rgb, W, H, cx, cy + 12, unitStr, 12, 150, 168, 192);
    if (titleStr && titleStr[0])
        ds_font::drawSmoothCentered(rgb, W, H, cx, cy + rOut - 8, titleStr, 12, 225, 234, 246);
    if (subStr && subStr[0])
        ds_font::drawSmoothCentered(rgb, W, H, cx, cy + rOut + 8, subStr, 11, 74, 224, 172);
}

/* Horizontal segmented LED bar (DPF Soot / Ash style) */
static void drawSegmentedLedBarH(uint8_t* rgb, int W, int H, int x, int y, int w, int h, int nSeg,
                                 double pct, uint8_t r, uint8_t g, uint8_t b) {
    if (pct < 0.0) pct = 0.0;
    if (pct > 1.0) pct = 1.0;
    int lit = (int)(pct * nSeg + 0.5);
    int step = w / nSeg;
    int bw = step - 2; if (bw < 2) bw = 2;
    for (int i = 0; i < nSeg; ++i) {
        if (i < lit) fillRect(rgb, W, H, x + i * step, y, bw, h, r, g, b);
        else         fillRect(rgb, W, H, x + i * step, y, bw, h, 30, 38, 52);
    }
}

/* Centered Injector Balance Slider (-3.0 .. +3.0 mg/stroke, shaded green tolerance band +-1.5) */
static void drawCenteredBalanceSlider(uint8_t* rgb, int W, int H, int x, int y, int w,
                                      double val, bool active) {
    const int midX = x + w / 2;
    const int tolW = (int)(w * 0.50); // +-1.5 out of +-3.0 = 50% width
    fillRect(rgb, W, H, midX - tolW / 2, y - 7, tolW, 15, 18, 42, 38);
    fillRect(rgb, W, H, x, y, w, 2, 56, 68, 86);
    fillRect(rgb, W, H, midX, y - 6, 1, 13, 86, 116, 126);
    if (!active) return;
    double c = val;
    if (c > 3.0) c = 3.0;
    if (c < -3.0) c = -3.0;
    int px = midX + (int)(c / 3.0 * (w / 2 - 4));
    double av = c < 0 ? -c : c;
    uint8_t r = 56, g = 224, b = 200;
    if (av >= 2.0)      { r = 242; g = 68;  b = 62; }
    else if (av >= 1.5) { r = 250; g = 165; b = 38; }
    int x0 = (px < midX) ? px : midX;
    int bw = (px < midX) ? (midX - px) : (px - midX);
    if (bw > 0) fillRect(rgb, W, H, x0, y - 1, bw, 4, r, g, b);
    drawFilledCircleAA(rgb, W, H, px, y + 1, 5, r, g, b);
    drawFilledCircleAA(rgb, W, H, px, y + 1, 2, 245, 252, 255);
}

static void drawGradBarV(uint8_t* rgb, int W, int H, int x, int y, int w, int h,
                         uint8_t r, uint8_t g, uint8_t b) {
    if (h <= 0) return;
    for (int j = 0; j < h; ++j) {
        double f = 1.0 - 0.38 * ((double)j / (double)(h > 1 ? h : 1));
        uint8_t cr = (uint8_t)(r * f);
        uint8_t cg = (uint8_t)(g * f);
        uint8_t cb = (uint8_t)(b * f);
        for (int i = 0; i < w; ++i) putPx(rgb, W, H, x + i, y + j, cr, cg, cb);
    }
    fillRect(rgb, W, H, x, y, w, 2,
             (uint8_t)(r + (255 - r) / 2),
             (uint8_t)(g + (255 - g) / 2),
             (uint8_t)(b + (255 - b) / 2));
}

static void drawGradBarH(uint8_t* rgb, int W, int H, int x, int y, int w, int h,
                         uint8_t r, uint8_t g, uint8_t b) {
    if (w <= 0) return;
    for (int j = 0; j < h; ++j) {
        double f = 1.0 - 0.28 * ((double)j / (double)(h > 1 ? h : 1));
        uint8_t cr = (uint8_t)(r * f);
        uint8_t cg = (uint8_t)(g * f);
        uint8_t cb = (uint8_t)(b * f);
        for (int i = 0; i < w; ++i) putPx(rgb, W, H, x + i, y + j, cr, cg, cb);
    }
}

/* 1. HD BMW ID6/ID7 15-bar Fuel Consumption History PNG (560x260, 1 km & 10 km) */
static unsigned renderFuelChartPng(const double bars[15], bool is10km, uint8_t* outPng) {
    static uint8_t rgb[kMaxW * kMaxH * 3];
    const int W = 560, H = 260;
    drawDarkBg(rgb, W, H);
    fillRect(rgb, W, H, 2, 2, 185, 3, 42, 158, 228);
    fillRect(rgb, W, H, 187, 2, 185, 3, 24, 56, 150);
    fillRect(rgb, W, H, 372, 2, 186, 3, 224, 42, 42);

    double sum = 0.0, vmin = 999.0, vmax = 0.0;
    int cnt = 0;
    for (int i = 0; i < 15; ++i) {
        if (bars[i] >= 0.0) {
            sum += bars[i];
            if (bars[i] < vmin) vmin = bars[i];
            if (bars[i] > vmax) vmax = bars[i];
            ++cnt;
        }
    }
    double avg = cnt > 0 ? (sum / (double)cnt) : -1.0;

    char buf[48];

    /* Top Header Row: Title + 1km/10km Pill (left) + AVG / MIN / MAX stat cards (right) */
    drawCard(rgb, W, H, 10, 10, 198, 44, 52, 64, 82);
    drawMStripeCorner(rgb, W, H, 10, 10, 198, 224, 34, 46);
    ds_font::drawSmoothText(rgb, W, H, 20, 16, "FUEL HISTORY", 10, 150, 166, 188);
    drawBox(rgb, W, H, 20, 31, 68, 17, is10km ? 24 : 22, is10km ? 76 : 92, is10km ? 128 : 68,
            is10km ? 64 : 62, is10km ? 196 : 224, is10km ? 255 : 142);
    ds_font::drawSmoothCentered(rgb, W, H, 54, 34, is10km ? "10 KM" : "1 KM", 10, 245, 250, 255);
    ds_font::drawSmoothText(rgb, W, H, 96, 34, "L/100km", 11, 185, 200, 220);

    // AVG tile
    drawCard(rgb, W, H, 216, 10, 106, 44, 46, 58, 76);
    ds_font::drawSmoothText(rgb, W, H, 224, 15, "AVG", 10, 145, 162, 184);
    if (avg >= 0.0) snprintf(buf, sizeof(buf), "%.1f L", avg); else snprintf(buf, sizeof(buf), "--.-");
    ds_font::drawSmoothText(rgb, W, H, 224, 29, buf, 16, 86, 214, 255);

    // MIN tile
    drawCard(rgb, W, H, 330, 10, 106, 44, 46, 58, 76);
    ds_font::drawSmoothText(rgb, W, H, 338, 15, "MIN", 10, 145, 162, 184);
    if (cnt > 0) snprintf(buf, sizeof(buf), "%.1f L", vmin); else snprintf(buf, sizeof(buf), "--.-");
    ds_font::drawSmoothText(rgb, W, H, 338, 29, buf, 16, 56, 224, 138);

    // MAX tile
    drawCard(rgb, W, H, 444, 10, 106, 44, 46, 58, 76);
    ds_font::drawSmoothText(rgb, W, H, 452, 15, "MAX", 10, 145, 162, 184);
    if (cnt > 0) snprintf(buf, sizeof(buf), "%.1f L", vmax); else snprintf(buf, sizeof(buf), "--.-");
    ds_font::drawSmoothText(rgb, W, H, 452, 29, buf, 16, 250, 168, 48);

    /* Main Chart Card */
    drawCard(rgb, W, H, 10, 62, 540, 188, 46, 58, 76);
    const int plotX = 46, plotY = 74, plotW = 492, plotH = 148;
    const int baseY = plotY + plotH;
    const double maxL = 15.0;

    drawBox(rgb, W, H, plotX, plotY, plotW, plotH, 12, 16, 22, 38, 48, 64);

    for (int lv = 0; lv <= 15; lv += 5) {
        int gy = baseY - (int)((double)lv / maxL * plotH + 0.5);
        fillRect(rgb, W, H, plotX + 1, gy, plotW - 2, 1, lv == 0 ? 86 : 30, lv == 0 ? 98 : 38, lv == 0 ? 118 : 52);
        char lbl[8];
        snprintf(lbl, sizeof(lbl), "%2d", lv);
        ds_font::drawSmoothText(rgb, W, H, 18, gy - 6, lbl, 11, 150, 166, 188);
    }

    const int slotW = plotW / 15;
    const int barW = slotW - 8;
    for (int col = 0; col < 15; ++col) {
        int idx = 14 - col;
        double v = bars[idx];
        int bx = plotX + 4 + col * slotW + 2;
        fillRect(rgb, W, H, bx, plotY + 2, barW, plotH - 3, 20, 25, 34);

        if (v >= 0.0) {
            double clamped = v > maxL ? maxL : v;
            int bh = (int)(clamped / maxL * (plotH - 4) + 0.5);
            if (bh < 4 && v > 0.05) bh = 4;
            int by = baseY - bh;

            uint8_t r, g, b;
            if (v < 6.5)       { r = 46;  g = 220; b = 132; }
            else if (v < 8.5)  { r = 250; g = 162; b = 42;  }
            else               { r = 240; g = 68;  b = 58;  }

            drawGradBarV(rgb, W, H, bx, by, barW, bh, r, g, b);

            char vl[8];
            snprintf(vl, sizeof(vl), "%.1f", v);
            int textH = (int)strlen(vl) * 8;
            int tx = bx + (barW - 10) / 2;
            if (by - plotY >= textH + 6) {
                drawTextVert(rgb, W, H, tx, by - 5, vl, 2, 232, 240, 250);
            } else {
                drawTextVert(rgb, W, H, tx, by + textH + 4, vl, 2, 12, 14, 18);
            }
        }

        if (col == 0 || col == 7 || col == 14) {
            int dist = (idx + 1) * (is10km ? 10 : 1);
            char xl[12];
            if (col == 14) snprintf(xl, sizeof(xl), "Now");
            else snprintf(xl, sizeof(xl), "-%dkm", dist);
            ds_font::drawSmoothCentered(rgb, W, H, bx + barW / 2, baseY + 6, xl, 11, 165, 180, 200);
        }
    }

    if (avg > 0.0 && avg <= maxL) {
        int ay = baseY - (int)(avg / maxL * (plotH - 4) + 0.5);
        for (int x = plotX + 2; x < plotX + plotW - 2; x += 10)
            fillRect(rgb, W, H, x, ay, 6, 2, 86, 214, 255);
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
    int regenState;
    int regenNotice;
    double sootG;
    double ashG;
    double dpfTempC;
    double lastRegenKm;
    double boostBar;
    double railBar;
    double battV;
    char egsGear[12];
    char egsLockup[12];
    double iatC;
    unsigned valid;
    double loadPct;
    double diffHpa;
    double socPct;
    double sootLoadG;
    char engineName[20], gearboxName[20];
    int family;       /* 0 unknown, 1 diesel, 2 petrol, 3 electric */
    int box;          /* 3 reports electronics temperature, not fluid temperature */
    double rpm;
};

static void drawPowertrainPanel(uint8_t* rgb, int W, int H, const EngineDashData& d, bool et) {
    char buf[64];
    drawCard(rgb, W, H, 10, 10, 168, 240, 46, 58, 76);
    const char* family = d.family == 2 ? (et ? "BENSIIN" : "PETROL") :
                         d.family == 3 ? (et ? "ELEKTER" : "ELECTRIC") :
                                         (et ? "TUVASTAMATA" : "UNIDENTIFIED");
    drawBox(rgb, W, H, 22, 23, 144, 26, 22, 36, 54, 53, 89, 128);
    ds_font::drawSmoothCentered(rgb, W, H, 94, 29, family, 12, 144, 211, 255);
    fillRect(rgb, W, H, 23, 142, 142, 1, 46, 58, 76);
    for (int i = 0; i < 2; ++i) {
        const int y = i ? 166 : 72;
        const char* label = i ? (et ? "KAIGUKAST" : "GEARBOX") : (et ? "MOOTOR" : "ENGINE");
        ds_font::drawSmoothCentered(rgb, W, H, 94, y, label, 12, 155, 172, 192);
        const char* name = i ? d.gearboxName : d.engineName;
        snprintf(buf, sizeof(buf), "%.19s", name[0] ? name : "--");
        int len = (int)strlen(buf);
        while (len > 0 && ds_font::measureText(buf, 12) > 154) buf[--len] = 0;
        int size = ds_font::measureText(buf, 18) <= 154 ? 18 : 12;
        ds_font::drawSmoothCentered(rgb, W, H, 94, y + 26, buf, size, 225, 235, 248);
    }

    drawCard(rgb, W, H, 186, 10, 214, 144, 46, 58, 76);
    fillRect(rgb, W, H, 196, 81, 194, 1, 38, 48, 64);
    ds_font::drawSmoothCentered(rgb, W, H, 293, 21, et ? "POORDED" : "ENGINE SPEED", 12, 150, 166, 188);
    if (d.valid & ds_valid::RPM) snprintf(buf, sizeof(buf), "%.0f rpm", d.rpm);
    else strcpy(buf, "-- rpm");
    ds_font::drawSmoothCentered(rgb, W, H, 293, 41, buf, 24, 105, 225, 255);
    ds_font::drawSmoothCentered(rgb, W, H, 293, 92, et ? "SISSELASKEOHK" : "INTAKE AIR TEMP", 12, 150, 166, 188);
    if (d.valid & ds_valid::IAT) snprintf(buf, sizeof(buf), "%.0f C", d.iatC);
    else strcpy(buf, "-- C");
    ds_font::drawSmoothCentered(rgb, W, H, 293, 112, buf, 24, 245, 180, 65);
}

static void blitBilinear(uint8_t* dst, int dstW, int dstH, int dx, int dy, int dw, int dh,
                         const uint8_t* src, int srcW, int srcH);

/* The embedded font is ASCII only. Add the marks for the Estonian labels
   using the same baseline as its 12 px capital letters. */
static void drawDpfLabel(uint8_t* rgb, int W, int H, int cx, int y, const char* text,
                         const char* beforeMark = NULL, bool umlaut = false) {
    ds_font::drawSmoothCentered(rgb, W, H, cx, y, text, 12, 164, 185, 210);
    if (!beforeMark) return;
    const int x = cx - ds_font::measureText(text, 12) / 2 + ds_font::measureText(beforeMark, 12);
    if (umlaut) {
        fillRect(rgb, W, H, x + 1, y + 1, 2, 2, 164, 185, 210);
        fillRect(rgb, W, H, x + 5, y + 1, 2, 2, 164, 185, 210);
    } else {
        fillRect(rgb, W, H, x + 1, y + 2, 1, 1, 164, 185, 210);
        fillRect(rgb, W, H, x + 2, y + 1, 3, 1, 164, 185, 210);
        fillRect(rgb, W, H, x + 4, y + 2, 3, 1, 164, 185, 210);
        fillRect(rgb, W, H, x + 7, y + 1, 1, 1, 164, 185, 210);
    }
}

/* Enlarge just the digits of the two fast readings. Even -1000.0 hPa
   must fit its column. */
static void drawDpfReading(uint8_t* rgb, int W, int H, int cx, const char* value, bool temp) {
    static uint8_t digits[128 * 32 * 3];
    int width = ds_font::measureText(value, 24) + 2;
    if (width > 128) width = 128;
    fillRect(digits, width, 32, 0, 0, width, 32, 18, 22, 30);
    ds_font::drawSmoothText(digits, width, 32, 1, 0, value, 24,
                            temp ? 255 : 105, temp ? 181 : 225, temp ? 70 : 255);
    const int scaled = width * 3 / 2;
    const int left = cx - (scaled + (temp ? 28 : 40)) / 2;
    blitBilinear(rgb, W, H, left, 39, scaled, 48, digits, width, 32);
    if (temp) drawRingAA(rgb, W, H, left + scaled + 9, 69, 3, 1, 206, 221, 240);
    ds_font::drawSmoothText(rgb, W, H, left + scaled + (temp ? 15 : 8), 60,
                            temp ? "C" : "hPa", 18, 206, 221, 240);
}

static void drawDpfPanel(uint8_t* rgb, int W, int H, const EngineDashData& d, bool et) {
    const unsigned v = d.valid;
    const int state=d.regenState;
    char buf[48];

    drawCard(rgb, W, H, 10, 10, 540, 96, 46, 58, 76);
    fillRect(rgb, W, H, 210, 24, 1, 68, 46, 58, 76);
    fillRect(rgb, W, H, 350, 24, 1, 68, 46, 58, 76);
    drawDpfLabel(rgb, W, H, 110, 24, et ? "DPF ROHUVAHE" : "DPF PRESSURE DROP", et ? "DPF R" : NULL);
    drawDpfLabel(rgb, W, H, 450, 24, et ? "DPF TEMPERATUUR" : "DPF TEMPERATURE");
    if (v & ds_valid::DIFF) snprintf(buf, sizeof(buf), "%.1f", d.diffHpa);
    else strcpy(buf, "--");
    drawDpfReading(rgb, W, H, 110, buf, false);
    if (v & ds_valid::DPF_TEMP) snprintf(buf, sizeof(buf), "%.0f", d.dpfTempC);
    else strcpy(buf, "--");
    drawDpfReading(rgb, W, H, 450, buf, true);

    drawDpfLabel(rgb, W, H, 280, 24, et ? "REGENEREERIMINE" : "REGENERATION");
    const char* status=ds_regen_ui::status(state,et);
    int r=185,g=202,b=223;
    switch (state) {
    case ds_regen_ui::REQUESTED_STATE: r=106; g=213; b=255; break;
    case ds_regen_ui::ACTIVE_STATE: r=92; g=237; b=178; break;
    case ds_regen_ui::BLOCKED_STATE: r=255; g=129; b=115; break;
    case ds_regen_ui::INTERRUPTED_STATE: r=255; g=193; b=94; break;
    }
    const int size=ds_font::measureText(status,18)<=118?18:12;
    drawBox(rgb,W,H,216,49,128,33,r/7,g/7,b/7,r/2,g/2,b/2);
    ds_font::drawSmoothCentered(rgb,W,H,280,size==18?54:58,status,size,r,g,b);

    /* Each field has its own validity bit. Never infer a load percentage
       or a regeneration countdown from mass, pressure or temperature. */
    const bool percent = (v & ds_valid::LOAD) && d.loadPct >= 0.0 && d.loadPct <= 100.0;
    const unsigned fields[] = { ds_valid::SOOT, ds_valid::ASH, ds_valid::SOOT_LOAD, ds_valid::LAST_REGEN,
                                ds_valid::OIL, ds_valid::COOLANT, ds_valid::EGS_OIL, ds_valid::EXT };
    const double values[] = { d.sootG, d.ashG, d.sootLoadG, d.lastRegenKm,
                              d.oilC, d.coolantC, d.egsOilC, d.extC };
    const char* labels[] = { et ? "TAHM" : "SOOT", et ? "TUHK" : "ASH",
                             et ? "DPF KOORMUS" : "DPF LOAD", et ? "VIIMASEST REGEN." : "SINCE REGEN",
                             et ? "MOOTORI OLI" : "ENGINE OIL", et ? "JAHUTUS" : "COOLANT",
                             d.box == 3 ? "TCU" : "EGS", et ? "VALIS" : "OUTSIDE" };
    for (int i = 0; i < 8; ++i) {
        if (i==4 && d.regenNotice) {
            // Replace only the secondary temperature row, leaving pressure,
            // regeneration status, exhaust temperature and loads visible.
            const char* heading=ds_regen_ui::heading(d.regenNotice,et);
            const char* detail=ds_regen_ui::detail(d.regenNotice,et);
            const bool amber=d.regenNotice==ds_regen_ui::CONFIRM;
            if (amber && !strcmp(d.engineName,"D94BX7A0")) {
                heading=et?"Arvutuslik tahmamass seatakse 33 g peale"
                          :"This request sets modeled soot to 33 g";
                detail=et?"Taotleda regeneratsiooni? Kinnita 8 s jooksul. Loobu nupuga BACK."
                         :"Request on-road regeneration? Press again within 8 s. Back cancels.";
            }
            drawCard(rgb,W,H,10,186,540,64,amber?235:60,amber?163:144,amber?46:209);
            ds_font::drawSmoothCentered(rgb,W,H,280,193,heading,
                    ds_font::measureText(heading,18)<=518?18:12,amber?255:116,amber?198:223,amber?98:255);
            ds_font::drawSmoothCentered(rgb,W,H,280,222,detail,12,225,235,248);
            break;
        }
        const int col = i % 4;
        const int cx = 77 + col * 135;
        const int y = i < 4 ? 114 : 186;
        if (!col) drawCard(rgb, W, H, 10, y, 540, 64, 46, 58, 76);
        else fillRect(rgb, W, H, 10 + col * 135, y + 10, 1, 44, 46, 58, 76);
        drawDpfLabel(rgb, W, H, cx, y + 8, labels[i],
                     et && i == 4 ? "MOOTORI " : et && i == 7 ? "V" : NULL, i == 7);
        if (i == 2 && percent) snprintf(buf, sizeof(buf), "%.0f%%", d.loadPct);
        else if (!(v & fields[i])) strcpy(buf, "--");
        else if (i < 3) snprintf(buf, sizeof(buf), "%.1f g", values[i]);
        else if (i == 3) snprintf(buf, sizeof(buf), "%.0f km", values[i]);
        else snprintf(buf, sizeof(buf), "%.0f", values[i]);
        if (i < 4) {
            ds_font::drawSmoothCentered(rgb, W, H, cx, y + 29, buf, 18,
                                        i == 3 ? 110 : 235, 233, 255);
        } else {
            const int w = ds_font::measureText(buf, 18);
            int x = cx - (w + 22) / 2;
            ds_font::drawSmoothText(rgb, W, H, x, y + 29, buf, 18, 229, 239, 251);
            drawRingAA(rgb, W, H, x + w + 6, y + 37, 3, 1, 166, 190, 215);
            ds_font::drawSmoothText(rgb, W, H, x + w + 11, y + 29, "C", 18, 166, 190, 215);
        }
    }
}

/* The diesel view occupies the full card. Other profiles retain the powertrain layout. */
static unsigned renderEngineDpfPng(const EngineDashData& d, uint8_t* outPng, bool et = false) {
    static uint8_t rgb[kMaxW * kMaxH * 3];
    const int W = 560, H = 260;
    drawDarkBg(rgb, W, H);
    if (d.family == 1) {
        drawDpfPanel(rgb, W, H, d, et);
        return encodeRgbPng(rgb, W, H, outPng);
    }
    drawPowertrainPanel(rgb, W, H, d, et);
    char buf[64], valBuf[32];
    const unsigned v = d.valid;

    /* Bottom-Center: Engine Thermal Chain (OIL - COOL - EGS - EXT) */
    drawCard(rgb, W, H, 186, 162, 214, 88, 46, 58, 76);
    ds_font::drawSmoothText(rgb, W, H, 196, 169, et ? "TEMPERATUURID (C)" : "TEMPERATURES (C)", 10, 140, 156, 178);
    fillRect(rgb, W, H, 214, 214, 158, 3, 46, 186, 124);
    const int nx[4] = { 214, 266, 318, 372 };
    const double nv[4] = { d.oilC, d.coolantC, d.egsOilC, d.extC };
    const char* nl[4] = { et ? "OLI" : "OIL", et ? "VESI" : "COOL", d.box == 3 ? "TCU" : "EGS", et ? "VALIS" : "EXT" };
    const unsigned tempFields[4] = { ds_valid::OIL, ds_valid::COOLANT, ds_valid::EGS_OIL, ds_valid::EXT };
    for (int i = 0; i < 4; ++i) {
        const bool ok = (v & tempFields[i]) != 0;
        if (ok) snprintf(buf, sizeof(buf), "%.0f", nv[i]); else snprintf(buf, sizeof(buf), "--");
        ds_font::drawSmoothCentered(rgb, W, H, nx[i], 188, buf, 14, 242, 248, 255);
        uint8_t nr = (i == 0 && nv[i] > 115) ? 242 : (i < 2 && nv[i] < 60 ? 56 : 52);
        uint8_t ng = (i == 0 && nv[i] > 115) ? 62  : (i < 2 && nv[i] < 60 ? 188 : 224);
        uint8_t nb = (i == 0 && nv[i] > 115) ? 52  : (i < 2 && nv[i] < 60 ? 248 : 138);
        if (!ok) { nr = 98; ng = 113; nb = 132; }
        drawFilledCircleAA(rgb, W, H, nx[i], 215, 5, nr, ng, nb);
        drawFilledCircleAA(rgb, W, H, nx[i], 215, 2, 16, 20, 28);
        ds_font::drawSmoothCentered(rgb, W, H, nx[i], 228, nl[i], 10, 150, 166, 188);
    }

    /* RIGHT: 3 stacked M-Performance Pressure/Power Tiles */
    const int rx = 408, rw = 142, rh = 74;
    // Tile 1: BOOST
    drawCard(rgb, W, H, rx, 10, rw, rh, 52, 64, 82);
    drawMStripeCorner(rgb, W, H, rx, 10, rw, 224, 34, 46);
    ds_font::drawSmoothText(rgb, W, H, rx + 10, 18, et ? "TURBO" : "BOOST", 10, 145, 162, 184);
    if ((v & ds_valid::BOOST)) snprintf(buf, sizeof(buf), "%.2f bar", d.boostBar); else snprintf(buf, sizeof(buf), "-- bar");
    ds_font::drawSmoothText(rgb, W, H, rx + 10, 36, buf, 18, 105, 225, 255);
    fillRect(rgb, W, H, rx + 10, 68, rw - 20, 4, 32, 38, 50);
    int bw1 = (v & ds_valid::BOOST) ? (int)(d.boostBar / 2.5 * (rw - 20)) : 0;
    if (bw1 > rw - 20) bw1 = rw - 20; if (bw1 > 0) fillRect(rgb, W, H, rx + 10, 68, bw1, 4, 56, 198, 255);

    // Tile 2: RAIL PRESSURE
    drawCard(rgb, W, H, rx, 93, rw, rh, 52, 64, 82);
    drawMStripeCorner(rgb, W, H, rx, 93, rw, 224, 34, 46);
    ds_font::drawSmoothText(rgb, W, H, rx + 10, 101, et ? "KUTUSELATT" : "RAIL PRESS", 10, 145, 162, 184);
    if ((v & ds_valid::RAIL)) snprintf(buf, sizeof(buf), "%.0f bar", d.railBar); else snprintf(buf, sizeof(buf), "-- bar");
    ds_font::drawSmoothText(rgb, W, H, rx + 10, 119, buf, 18, 250, 178, 65);
    fillRect(rgb, W, H, rx + 10, 151, rw - 20, 4, 32, 38, 50);
    int bw2 = (v & ds_valid::RAIL) ? (int)(d.railBar / 1800.0 * (rw - 20)) : 0;
    if (bw2 > rw - 20) bw2 = rw - 20; if (bw2 > 0) fillRect(rgb, W, H, rx + 10, 151, bw2, 4, 248, 162, 42);

    // Tile 3: BATTERY + GEAR
    drawCard(rgb, W, H, rx, 176, rw, rh, 52, 64, 82);
    drawMStripeCorner(rgb, W, H, rx, 176, rw, 224, 34, 46);
    const char* gear = (v & ds_valid::GEAR) && d.egsGear[0] && d.egsGear[0] != '-' ? d.egsGear : "--";
    snprintf(buf, sizeof(buf), et ? "AKU / KAST %.6s" : "BATT / GEAR %.6s", gear);
    if (ds_font::measureText(buf, 10) > 92) snprintf(buf, sizeof(buf), et ? "AKU / %.6s" : "BATT / %.6s", gear);
    ds_font::drawSmoothText(rgb, W, H, rx + 10, 184, buf, 10, 145, 162, 184);
    const bool socKnown = (v & ds_valid::SOC) && d.socPct >= 0.0 && d.socPct <= 100.0;
    if (socKnown) snprintf(valBuf, sizeof(valBuf), "%.0f%%", d.socPct);
    else strcpy(valBuf, "--%");
    if (v & ds_valid::VOLTAGE) snprintf(buf, sizeof(buf), "%s %.1fV", valBuf, d.battV);
    else snprintf(buf, sizeof(buf), "%s --V", valBuf);
    ds_font::drawSmoothText(rgb, W, H, rx + 10, 202, buf, ds_font::measureText(buf, 18) <= 122 ? 18 : 12, 86, 232, 142);
    fillRect(rgb, W, H, rx + 10, 234, rw - 20, 4, 32, 38, 50);
    int bw3 = socKnown ? (int)(d.socPct / 100.0 * (rw - 20)) : 0;
    if (bw3 > 0) fillRect(rgb, W, H, rx + 10, 234, bw3, 4, 62, 224, 134);

    return encodeRgbPng(rgb, W, H, outPng);
}

/* Crisp 2px line segment for live telemetry trace graphs */
static void drawTraceSeg(uint8_t* rgb, int W, int H, int x0, int y0, int x1, int y1,
                         uint8_t r, uint8_t g, uint8_t b, int yBase = -1) {
    int dx = x1 - x0, dy = y1 - y0;
    int steps = (dx < 0 ? -dx : dx);
    int ady = (dy < 0 ? -dy : dy);
    if (ady > steps) steps = ady;
    if (steps < 1) steps = 1;
    for (int s = 0; s <= steps; ++s) {
        int px = x0 + (dx * s) / steps;
        int py = y0 + (dy * s) / steps;
        if (yBase > py) {
            for (int fy = py + 2; fy < yBase; ++fy)
                ds_font::blendPx(rgb, W, H, px, fy, r, g, b, 26);
        }
        putPx(rgb, W, H, px, py, r, g, b);
        putPx(rgb, W, H, px, py + 1, r, g, b);
        ds_font::blendPx(rgb, W, H, px, py - 1, r, g, b, 120);
    }
}

/* Plot a live ring-buffer trace inside box (x, y, w, h) */
static const float kTraceMissing = -1.e9f;

static void drawTraceCurve(uint8_t* rgb, int W, int H, int x, int y, int w, int h,
                           const float* vals, int count, float vmin, float vmax,
                           uint8_t r, uint8_t g, uint8_t b, bool fillUnder) {
    if (!vals || count < 2 || vmax <= vmin) return;
    int prevX = -1, prevY = -1;
    for (int i = 0; i < count; ++i) {
        if (vals[i] == kTraceMissing) { prevX = -1; continue; }
        float f = (vals[i] - vmin) / (vmax - vmin);
        if (f < 0.0f) f = 0.0f;
        if (f > 1.0f) f = 1.0f;
        int px = x + 2 + (i * (w - 4)) / (count > 1 ? count - 1 : 1);
        int py = y + h - 3 - (int)(f * (h - 6) + 0.5f);
        if (prevX >= 0) drawTraceSeg(rgb, W, H, prevX, prevY, px, py, r, g, b, fillUnder ? (y + h - 2) : -1);
        prevX = px; prevY = py;
    }
    if (prevX >= 0) {
        drawFilledCircleAA(rgb, W, H, prevX, prevY, 3, r, g, b);
        putPx(rgb, W, H, prevX, prevY, 255, 255, 255);
    }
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
    int traceCount;
    float speedTrace[60];
};

/* 3. HD M-LapTimer Sprint Timer + Live Speed Trace Curve PNG (560x260) */
static unsigned renderPerfTimerPng(const PerfDashData& p, uint8_t* outPng, bool et = false) {
    static uint8_t rgb[kMaxW * kMaxH * 3];
    const int W = 560, H = 260;
    drawDarkBg(rgb, W, H);
    fillRect(rgb, W, H, 2, 2, 185, 3, 42, 158, 228);
    fillRect(rgb, W, H, 187, 2, 185, 3, 24, 56, 150);
    fillRect(rgb, W, H, 372, 2, 186, 3, 224, 42, 42);

    char buf[48];

    /* LEFT: Live Timer + Speed + Status */
    drawCard(rgb, W, H, 10, 12, 224, 134, 52, 64, 82);
    drawMStripeCorner(rgb, W, H, 10, 12, 224, 224, 34, 46);
    ds_font::drawSmoothText(rgb, W, H, 20, 20, et ? "0-100 SPRINT" : "SPRINT TIMER", 11, 150, 166, 188);
    snprintf(buf, sizeof(buf), "%.2f", p.curSec);
    ds_font::drawSmoothText(rgb, W, H, 20, 42, buf, 28, 248, 250, 255);
    ds_font::drawSmoothText(rgb, W, H, 126, 56, "sec", 13, 155, 172, 194);
    snprintf(buf, sizeof(buf), "%.0f km/h", p.speedKmh);
    ds_font::drawSmoothText(rgb, W, H, 20, 82, buf, 16, 86, 212, 255);

    const char* stTxt = et ? "PEATU (0 KM/H)" : "STOP TO ARM";
    uint8_t sr = 38, sg = 46, sb = 60;
    if (p.state == 1)      { stTxt = et ? "VALMIS - LAKS!" : "ARMED - GO!"; sr = 24;  sg = 118; sb = 62;  }
    else if (p.state == 2) { stTxt = et ? "MOODAB..."      : "TIMING...";   sr = 195; sg = 92;  sb = 20;  }
    else if (p.state == 3) { stTxt = et ? "SOIT VALMIS!"   : "RUN DONE!";   sr = 26;  sg = 104; sb = 168; }
    drawBox(rgb, W, H, 20, 110, 204, 24, sr, sg, sb, 140, 165, 195);
    ds_font::drawSmoothCentered(rgb, W, H, 122, 115, stTxt, 11, 255, 255, 255);

    /* BOTTOM-LEFT: Last vs Best compact table */
    drawCard(rgb, W, H, 10, 154, 224, 96, 46, 58, 76);
    ds_font::drawSmoothText(rgb, W, H, 18, 160, "SPLIT", 10, 140, 156, 178);
    ds_font::drawSmoothText(rgb, W, H, 92, 160, et ? "VIIMANE" : "LAST", 10, 140, 156, 178);
    ds_font::drawSmoothText(rgb, W, H, 164, 160, et ? "PARIM" : "BEST", 10, 82, 224, 138);
    fillRect(rgb, W, H, 16, 174, 210, 1, 42, 52, 68);
    struct Row { const char* label; double last; double best; };
    Row rows[3] = {
        {"0-60",   p.last0_60,   p.best0_60},
        {"0-100",  p.last0_100,  p.best0_100},
        {"80-120", p.last80_120, p.best80_120},
    };
    for (int i = 0; i < 3; ++i) {
        int ry = 180 + i * 22;
        ds_font::drawSmoothText(rgb, W, H, 18, ry, rows[i].label, 12, 225, 234, 246);
        if (rows[i].last > 0.0) snprintf(buf, sizeof(buf), "%.2fs", rows[i].last); else snprintf(buf, sizeof(buf), "--.-");
        ds_font::drawSmoothText(rgb, W, H, 92, ry, buf, 12, 248, 182, 62);
        if (rows[i].best > 0.0) snprintf(buf, sizeof(buf), "%.2fs", rows[i].best); else snprintf(buf, sizeof(buf), "--.-");
        ds_font::drawSmoothText(rgb, W, H, 164, ry, buf, 12, 86, 232, 142);
    }

    /* RIGHT: Live Speed Trace Curve (0..140 km/h) */
    drawCard(rgb, W, H, 242, 12, 308, 238, 46, 58, 76);
    ds_font::drawSmoothText(rgb, W, H, 254, 20, et ? "KIIRUSKOVER (KM/H)" : "SPEED TRACE (KM/H)", 11, 150, 166, 188);
    const int gx = 276, gy = 42, gw = 262, gh = 186;
    drawBox(rgb, W, H, gx, gy, gw, gh, 12, 16, 22, 42, 52, 68);
    // Horizontal grid: 100 km/h (target dashed green) and 50 km/h
    int y100 = gy + gh - 3 - (int)((100.0f / 140.0f) * (gh - 6));
    int y50  = gy + gh - 3 - (int)((50.0f  / 140.0f) * (gh - 6));
    for (int dx = 2; dx < gw - 2; dx += 8) fillRect(rgb, W, H, gx + dx, y100, 4, 1, 52, 198, 118);
    fillRect(rgb, W, H, gx + 1, y50, gw - 2, 1, 32, 40, 54);
    ds_font::drawSmoothText(rgb, W, H, 246, gy + 2, "140", 10, 130, 146, 168);
    ds_font::drawSmoothText(rgb, W, H, 246, y100 - 5, "100", 10, 74, 220, 136);
    ds_font::drawSmoothText(rgb, W, H, 252, y50 - 5, "50", 10, 130, 146, 168);
    ds_font::drawSmoothText(rgb, W, H, 258, gy + gh - 12, "0", 10, 130, 146, 168);

    if (p.traceCount >= 2) {
        drawTraceCurve(rgb, W, H, gx, gy, gw, gh, p.speedTrace, p.traceCount, 0.0f, 140.0f, 56, 198, 255, true);
    } else {
        ds_font::drawSmoothCentered(rgb, W, H, gx + gw / 2, gy + gh / 2 - 6,
                                    et ? "Ootan kiiruse andmeid..." : "Waiting for speed trace...", 12, 120, 136, 158);
    }
    ds_font::drawSmoothText(rgb, W, H, gx, gy + gh + 6, et ? "Aeg (viimased 60s)" : "Time (last 60s)", 10, 130, 146, 168);
    ds_font::drawSmoothText(rgb, W, H, gx + gw - 34, gy + gh + 6, et ? "Nuud" : "Now", 10, 130, 146, 168);

    return encodeRgbPng(rgb, W, H, outPng);
}

/* 3b. Warm-Up Thermal History + Live Boost & Rail Trace PNG (560x260) */
struct WarmupTraceData {
    double oilC, coolantC, egsOilC;
    double boostBar, peakBoostBar, railBar;
    bool udsOk;
    unsigned valid;
    int box;
    bool havePeak;
    int thermCount;
    float oilHist[60];
    float coolHist[60];
    float egsHist[60];
    int boostCount;
    float boostHist[60];
    float railHist[60];
};

static unsigned renderWarmupTracePng(const WarmupTraceData& w, uint8_t* outPng, bool et = false) {
    static uint8_t rgb[kMaxW * kMaxH * 3];
    const int W = 560, H = 260;
    drawDarkBg(rgb, W, H);

    char buf[48];

    /* TOP HALF: Warm-Up Bars (left) + 5-min Thermal History Graph (right) */
    drawCard(rgb, W, H, 10, 10, 208, 116, 46, 58, 76);
    ds_font::drawSmoothText(rgb, W, H, 20, 16, et ? "SOOJENEMINE" : "WARM-UP VIEW", 11, 150, 166, 188);
    struct TBar { const char* name; double val; uint8_t r, g, b; bool ok; };
    TBar tb[3] = {
        { et ? "Oli" : "Oil",     w.oilC,     250, 168, 46, (w.valid & ds_valid::OIL) != 0 },
        { et ? "Vesi" : "Coolant", w.coolantC, 56, 198, 255, (w.valid & ds_valid::COOLANT) != 0 },
        { w.box == 3 ? "TCU" : "EGS", w.egsOilC, 52, 224, 138, (w.valid & ds_valid::EGS_OIL) != 0 }
    };
    for (int i = 0; i < 3; ++i) {
        int ry = 36 + i * 28;
        ds_font::drawSmoothText(rgb, W, H, 20, ry, tb[i].name, 11, 185, 200, 220);
        if (tb[i].ok) snprintf(buf, sizeof(buf), "%.0f C", tb[i].val); else snprintf(buf, sizeof(buf), "-- C");
        ds_font::drawSmoothText(rgb, W, H, 166, ry, buf, 12, tb[i].r, tb[i].g, tb[i].b);
        fillRect(rgb, W, H, 20, ry + 15, 186, 5, 28, 34, 46);
        double pct = tb[i].ok ? (tb[i].val - 20.0) / 100.0 : 0.0;
        if (pct < 0.0) pct = 0.0; if (pct > 1.0) pct = 1.0;
        int fw = (int)(pct * 186.0 + 0.5);
        if (fw > 0) fillRect(rgb, W, H, 20, ry + 15, fw, 5, tb[i].r, tb[i].g, tb[i].b);
        // 90C target marker tick
        int m90 = 20 + (int)(0.70 * 186.0);
        fillRect(rgb, W, H, m90, ry + 13, 1, 9, 140, 160, 185);
    }

    drawCard(rgb, W, H, 226, 10, 324, 116, 46, 58, 76);
    ds_font::drawSmoothText(rgb, W, H, 236, 16, et ? "TEMP AJALUGU (20-120 C)" : "THERMAL HISTORY (20-120 C)", 10, 150, 166, 188);
    const int tx = 258, ty = 32, tw = 282, th = 82;
    drawBox(rgb, W, H, tx, ty, tw, th, 12, 16, 22, 40, 50, 66);
    int y90 = ty + th - 3 - (int)(0.70f * (th - 6));
    for (int dx = 2; dx < tw - 2; dx += 8) fillRect(rgb, W, H, tx + dx, y90, 4, 1, 60, 82, 74);
    ds_font::drawSmoothText(rgb, W, H, 232, ty + 1, "120", 9, 130, 146, 168);
    ds_font::drawSmoothText(rgb, W, H, 238, y90 - 4, "90", 9, 86, 200, 138);
    ds_font::drawSmoothText(rgb, W, H, 238, ty + th - 10, "20", 9, 130, 146, 168);
    if (w.thermCount >= 2) {
        if (w.valid & ds_valid::EGS_OIL) drawTraceCurve(rgb, W, H, tx, ty, tw, th, w.egsHist,  w.thermCount, 20.0f, 120.0f, 52, 224, 138, false);
        if (w.valid & ds_valid::COOLANT) drawTraceCurve(rgb, W, H, tx, ty, tw, th, w.coolHist, w.thermCount, 20.0f, 120.0f, 56, 198, 255, false);
        if (w.valid & ds_valid::OIL) drawTraceCurve(rgb, W, H, tx, ty, tw, th, w.oilHist,  w.thermCount, 20.0f, 120.0f, 250, 168, 46, false);
    }

    /* BOTTOM HALF: Live Boost & Rail Readout (left) + Oscilloscope Trace (right) */
    drawCard(rgb, W, H, 10, 134, 208, 116, 52, 64, 82);
    drawMStripeCorner(rgb, W, H, 10, 134, 208, 224, 34, 46);
    ds_font::drawSmoothText(rgb, W, H, 20, 142, et ? "TURBO & KUTUSELATT" : "BOOST & RAIL TRACE", 10, 150, 166, 188);
    if (w.valid & ds_valid::BOOST) snprintf(buf, sizeof(buf), "%.2f bar", w.boostBar); else snprintf(buf, sizeof(buf), "-- bar");
    ds_font::drawSmoothText(rgb, W, H, 20, 160, buf, 22, 56, 208, 255);
    if (w.havePeak) snprintf(buf, sizeof(buf), "PEAK %.2f bar", w.peakBoostBar);
    else strcpy(buf, "PEAK -- bar");
    ds_font::drawSmoothText(rgb, W, H, 20, 190, buf, 11, 145, 166, 190);
    fillRect(rgb, W, H, 20, 208, 186, 1, 42, 52, 68);
    ds_font::drawSmoothText(rgb, W, H, 20, 216, et ? "Latt:" : "Rail:", 12, 165, 180, 200);
    if (w.valid & ds_valid::RAIL) snprintf(buf, sizeof(buf), "%.0f bar", w.railBar); else snprintf(buf, sizeof(buf), "-- bar");
    ds_font::drawSmoothText(rgb, W, H, 74, 216, buf, 14, 250, 178, 65);

    drawCard(rgb, W, H, 226, 134, 324, 116, 46, 58, 76);
    ds_font::drawSmoothText(rgb, W, H, 236, 140, et ? "LIVE BOOST (0-2.5) + RAIL" : "LIVE BOOST (0-2.5) + RAIL", 10, 150, 166, 188);
    const int bx = 258, by = 156, bw = 282, bh = 82;
    drawBox(rgb, W, H, bx, by, bw, bh, 12, 16, 22, 40, 50, 66);
    fillRect(rgb, W, H, bx + 1, by + bh / 2, bw - 2, 1, 32, 40, 54);
    ds_font::drawSmoothText(rgb, W, H, 234, by + 1, "2.5", 9, 56, 198, 255);
    ds_font::drawSmoothText(rgb, W, H, 234, by + bh / 2 - 4, "1.2", 9, 130, 146, 168);
    ds_font::drawSmoothText(rgb, W, H, 242, by + bh - 10, "0", 9, 130, 146, 168);
    if (w.boostCount >= 2) {
        if (w.valid & ds_valid::RAIL) drawTraceCurve(rgb, W, H, bx, by, bw, bh, w.railHist,  w.boostCount, 0.0f, 1800.0f, 250, 168, 46, false);
        if (w.valid & ds_valid::BOOST) drawTraceCurve(rgb, W, H, bx, by, bw, bh, w.boostHist, w.boostCount, 0.0f, 2.5f,    56, 208, 255, true);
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
    unsigned valid;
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

/* 4. HD BMW ID6/ID7 Segmented LED Arc Gauges + M-Sport G-Meter PNG (560x260) */
static unsigned renderSportTurboPng(const SportDashData& s, uint8_t* outPng, bool et = false) {
    static uint8_t rgb[kMaxW * kMaxH * 3];
    const int W = 560, H = 260;
    drawDarkBg(rgb, W, H);

    /* BMW M tri-color accent stripe at top */
    fillRect(rgb, W, H, 2, 2, 185, 3, 42, 158, 228);
    fillRect(rgb, W, H, 187, 2, 185, 3, 24, 56, 150);
    fillRect(rgb, W, H, 372, 2, 186, 3, 224, 42, 42);

    char b1[32], b2[32], b3[32], sub[32];

    /* 3 Segmented LED Arc Gauges: Oil | Boost | Coolant */
    const bool oil = (s.valid & ds_valid::OIL) != 0;
    const bool coolant = (s.valid & ds_valid::COOLANT) != 0;
    const bool boost = (s.valid & ds_valid::BOOST) != 0;
    if (oil) snprintf(b1, sizeof(b1), "%.0f", s.oilC); else strcpy(b1, "--");
    const char* oilSub = !oil ? "" : s.oilC < 70 ? (et ? "kulm" : "cold") : (s.oilC > 115 ? (et ? "kuum" : "hot") : (et ? "soe" : "warm"));
    drawSegmentedArcGauge(rgb, W, H, 76, 126, 58, 44, oil ? (s.oilC - 30.0) / 100.0 : 0.0, 0,
                          b1, "C", et ? "Mootori oli" : "Engine oil", oilSub);

    if (boost) snprintf(b2, sizeof(b2), "%.2f", s.boostBar); else strcpy(b2, "--");
    snprintf(sub, sizeof(sub), "%.0f km/h", s.speedKmh);
    drawSegmentedArcGauge(rgb, W, H, 212, 126, 66, 50, boost ? s.boostBar / 2.5 : 0.0, 1,
                          b2, "bar", et ? "Turbo laaderohk" : "Turbo boost", sub);

    if (coolant) snprintf(b3, sizeof(b3), "%.0f", s.coolantC); else strcpy(b3, "--");
    const char* coolSub = !coolant ? "" : s.coolantC < 65 ? (et ? "kulm" : "cold") : (s.coolantC > 105 ? (et ? "kuum" : "hot") : (et ? "soe" : "warm"));
    drawSegmentedArcGauge(rgb, W, H, 348, 126, 58, 44, coolant ? (s.coolantC - 30.0) / 90.0 : 0.0, 0,
                          b3, "C", et ? "Jahutus" : "Coolant", coolSub);

    /* Right Column: M-Performance G-Meter + Live Consumption */
    drawCard(rgb, W, H, 422, 14, 128, 150, 52, 64, 82);
    drawMStripeCorner(rgb, W, H, 422, 14, 128, 224, 34, 46);
    ds_font::drawSmoothText(rgb, W, H, 432, 22, "G-FORCE", 10, 145, 162, 184);

    const int cx = 486, cy = 84;
    drawRingAA(rgb, W, H, cx, cy, 38, 1, 68, 82, 102);
    drawRingAA(rgb, W, H, cx, cy, 19, 1, 44, 54, 68);
    fillRect(rgb, W, H, cx - 38, cy, 77, 1, 46, 56, 72);
    fillRect(rgb, W, H, cx, cy - 38, 1, 77, 46, 56, 72);

    double gClamped = s.gLong;
    if (gClamped > 1.0) gClamped = 1.0;
    if (gClamped < -1.0) gClamped = -1.0;
    int by = cy - (int)(gClamped * 32.0);
    drawFilledCircleAA(rgb, W, H, cx, by, 7, 255, 118, 28);
    drawFilledCircleAA(rgb, W, H, cx, by, 3, 255, 245, 220);

    snprintf(sub, sizeof(sub), "%+.2fG", s.gLong);
    ds_font::drawSmoothCentered(rgb, W, H, cx, 130, sub, 12, 240, 246, 255);
    snprintf(sub, sizeof(sub), "MAX %.2fG", s.maxG);
    ds_font::drawSmoothCentered(rgb, W, H, cx, 146, sub, 10, 155, 172, 192);

    drawCard(rgb, W, H, 422, 172, 128, 76, 52, 64, 82);
    drawMStripeCorner(rgb, W, H, 422, 172, 128, 224, 34, 46);
    ds_font::drawSmoothText(rgb, W, H, 432, 180, et ? "KUTUS" : "FUEL", 10, 145, 162, 184);
    snprintf(sub, sizeof(sub), "%.1f", s.liveL100);
    ds_font::drawSmoothText(rgb, W, H, 432, 198, sub, 22, 245, 250, 255);
    ds_font::drawSmoothText(rgb, W, H, 498, 206, "L/100", 11, 150, 168, 190);
    fillRect(rgb, W, H, 432, 234, 108, 4, 32, 38, 50);
    int lw = (int)(s.liveL100 / 20.0 * 108.0);
    if (lw > 108) lw = 108; if (lw > 0) fillRect(rgb, W, H, 432, 234, lw, 4, 235, 58, 52);

    return encodeRgbPng(rgb, W, H, outPng);
}

struct InjectorDashData {
    unsigned validCyl;   /* bit 0 = cylinder 1 */
    int cylCount;        /* 0 = unknown, maximum 12 */
    bool udsOk;
    unsigned kind;       /* 0 unmapped, 1 mg/stroke, 2 1/s^2, 3 rad/s^2, 4 raw, 5 us */
    double corr[12];
};

static unsigned renderInjectorsPng(const InjectorDashData& d, uint8_t* outPng, bool et = false) {
    static uint8_t rgb[kMaxW * kMaxH * 3];
    const int W = 560, H = 260;
    drawDarkBg(rgb, W, H);
    const int nCyl = d.cylCount > 0 && d.cylCount <= 12 ? d.cylCount : 0;
    const bool mapped = d.kind >= 1 && d.kind <= 5;
    const bool fuel = d.kind == 1;
    const bool raw = d.kind == 4;
    char buf[64];

    if (!mapped || !nCyl) {
        drawCard(rgb, W, H, 16, 44, W - 32, 172, 52, 66, 84);
        ds_font::drawSmoothCentered(rgb, W, H, W / 2, 92,
            et ? "SILINDRID" : "CYLINDERS", 18, 220, 232, 245);
        const char* text = !mapped ?
            (et ? "Selle juhtploki andmed puuduvad" : "No cylinder readings mapped for this ECU") :
            (et ? "Ootan silindrite arvu" : "Waiting for cylinder count");
        ds_font::drawSmoothCentered(rgb, W, H, W / 2, 136, text, 12, 160, 185, 210);
        return encodeRgbPng(rgb, W, H, outPng);
    }

    const char* unit = fuel ? (et ? "mg/takt" : "mg/stroke") :
                       d.kind == 2 ? "1/s^2" : d.kind == 3 ? "rad/s^2" :
                       d.kind == 5 ? "us" : (et ? "uhik teadmata" : "unit unknown");
    const char* title = fuel ? (et ? "Pihustite korrektsioon" : "Injector corrections") :
                        raw ? (et ? "Pihustite andmed" : "Injector adjustment") :
                              (et ? "Mootori ebauhtlus" : "Rough running");
    double maxAbs = 0.0;
    int seen = 0;
    for (int i = 0; i < nCyl; ++i) {
        if (!(d.validCyl & (1u << i))) continue;
        ++seen;
        double a = d.corr[i] < 0 ? -d.corr[i] : d.corr[i];
        if (a > maxAbs) maxAbs = a;
    }
    const bool complete = seen == nCyl;
    drawFilledCircleAA(rgb, W, H, 22, 22, 4, complete ? 52 : 140, complete ? 224 : 152, complete ? 178 : 170);
    ds_font::drawSmoothText(rgb, W, H, 32, 16, title, 13, 210, 230, 245);
    snprintf(buf, sizeof(buf), et ? "%d/%d SILINDRIT" : "%d/%d CYLINDERS", seen, nCyl);
    ds_font::drawSmoothCentered(rgb, W, H, 476, 16, buf, 12, 145, 162, 184);

    /* Cylinder numbers are in physical order, independent of firing order. */
    drawCard(rgb, W, H, 14, 44, 222, 142, 52, 66, 84);
    int cols = nCyl <= 4 ? nCyl : (nCyl <= 6 ? 3 : 4);
    int rows = (nCyl + cols - 1) / cols;
    int radius = rows == 3 ? 17 : (rows == 1 ? 22 : 20);
    for (int i = 0; i < nCyl; ++i) {
        int cx = 125 + (2 * (i % cols) + 1 - cols) * (cols == 4 ? 27 : 34);
        int cy = 115 + (2 * (i / cols) + 1 - rows) * (rows == 3 ? 22 : 31);
        bool ok = (d.validCyl & (1u << i)) != 0;
        double av = fuel && ok ? (d.corr[i] < 0 ? -d.corr[i] : d.corr[i]) : 0.0;
        uint8_t r = !ok ? 90 : (av >= 2.0 ? 242 : (av >= 1.5 ? 250 : 56));
        uint8_t g = !ok ? 104 : (av >= 2.0 ? 68 : (av >= 1.5 ? 165 : (fuel ? 224 : 198)));
        uint8_t b = !ok ? 122 : (av >= 2.0 ? 62 : (av >= 1.5 ? 38 : (fuel ? 196 : 255)));
        drawRingAA(rgb, W, H, cx, cy, radius, 2, r, g, b);
        snprintf(buf, sizeof(buf), "%d", i + 1);
        ds_font::drawSmoothCentered(rgb, W, H, cx, cy - 9, buf, 18, 242, 248, 255);
    }

    ds_font::drawSmoothText(rgb, W, H, 16, 198, unit, 12, 145, 162, 184);
    if (seen) snprintf(buf, sizeof(buf), "MAX |x|  %.2f", maxAbs);
    else strcpy(buf, et ? "Ootan andmeid" : "Waiting for readings");
    ds_font::drawSmoothText(rgb, W, H, 16, 218, buf, 12, 195, 212, 232);

    /* The diesel correction scale cannot be applied to angular acceleration
       or time. These use a neutral comparison bar normalized to this sample. */
    drawCard(rgb, W, H, 248, 44, 300, 202, 46, 58, 76);
    const int step = nCyl <= 4 ? 44 : 186 / nCyl;
    const int top = 144 - step * (nCyl - 1) / 2;
    for (int i = 0; i < nCyl; ++i) {
        int ry = top + i * step;
        snprintf(buf, sizeof(buf), "C%d", i + 1);
        ds_font::drawSmoothText(rgb, W, H, 258, ry - 6, buf, 12, 165, 182, 204);
        const bool ok = (d.validCyl & (1u << i)) != 0;
        if (fuel) {
            drawCenteredBalanceSlider(rgb, W, H, 290, ry, 168, ok ? d.corr[i] : 0.0, ok);
        } else {
            const int mid = 374;
            fillRect(rgb, W, H, 290, ry, 168, 2, 56, 68, 86);
            fillRect(rgb, W, H, mid, ry - 5, 1, 12, 100, 140, 180);
            if (ok) {
                const int dx = maxAbs > 0 ? (int)(d.corr[i] / maxAbs * 80) : 0;
                fillRect(rgb, W, H, mid + (dx < 0 ? dx : 0), ry - 1, dx < 0 ? -dx : dx, 4, 56, 198, 255);
                drawFilledCircleAA(rgb, W, H, mid + dx, ry + 1, 4, 156, 226, 255);
            }
        }
        if (ok) {
            snprintf(buf, sizeof(buf), "%+.2f", d.corr[i] == 0.0 ? 0.0 : d.corr[i]);
            if (ds_font::measureText(buf, 12) > 74) snprintf(buf, sizeof(buf), "%+.3g", d.corr[i]);
        } else strcpy(buf, "--");
        ds_font::drawSmoothText(rgb, W, H, 538 - ds_font::measureText(buf, 12), ry - 6, buf, 12, 235, 242, 252);
    }
    return encodeRgbPng(rgb, W, H, outPng);
}

/* 5b. BMW M-Performance 3x3 Telemetry Grid PNG (560x260, "NBT Motor" red-stripe style) */
struct MGridData {
    double oilC, boostBar, coolantC;
    double egsOilC, railBar, liveL100;
    double sootG, dpfTempC, battSocPct, battV;
    int regenActive;
    bool udsOk, battOk;
    char egsGear[12];
    unsigned valid;
    int family;
    int box;
    double rpm, iatC;
};

static unsigned renderMGridPng(const MGridData& m, uint8_t* outPng, bool et = false) {
    static uint8_t rgb[kMaxW * kMaxH * 3];
    const int W = 560, H = 260;
    drawDarkBg(rgb, W, H);

    struct Tile { const char* lbl; char val[24]; double pct; uint8_t r, g, b; };
    Tile t[9];
    memset(t, 0, sizeof(t));
    const unsigned v = m.valid;
    const bool regen = (v & ds_valid::REGEN) && m.regenActive;
    const bool haveSoc = (v & ds_valid::SOC) && m.battSocPct >= 0.0 && m.battSocPct <= 100.0;
    t[0].lbl = et ? "MOOTORI OLI" : "ENGINE OIL";
    if (v & ds_valid::OIL) snprintf(t[0].val, 24, "%.0f C", m.oilC); else snprintf(t[0].val, 24, "-- C");
    t[0].pct = (v & ds_valid::OIL) ? (m.oilC - 30.0) / 100.0 : 0.0;
    t[0].r = 235; t[0].g = 52; t[0].b = 46;

    t[1].lbl = et ? "TURBO ROHK" : "BOOST";
    if ((v & ds_valid::BOOST)) snprintf(t[1].val, 24, "%.2f bar", m.boostBar); else snprintf(t[1].val, 24, "-- bar");
    t[1].pct = (v & ds_valid::BOOST) ? m.boostBar / 2.5 : 0.0; t[1].r = 56; t[1].g = 198; t[1].b = 255;

    t[2].lbl = et ? "JAHUTUS" : "COOLANT";
    if (v & ds_valid::COOLANT) snprintf(t[2].val, 24, "%.0f C", m.coolantC); else snprintf(t[2].val, 24, "-- C");
    t[2].pct = (v & ds_valid::COOLANT) ? (m.coolantC - 30.0) / 90.0 : 0.0;
    t[2].r = 235; t[2].g = 52; t[2].b = 46;

    t[3].lbl = m.box == 3 ? "TCU TEMP" : (et ? "EGS OLI" : "EGS OIL");
    const char* gear = (v & ds_valid::GEAR) && m.egsGear[0] && m.egsGear[0] != '-' ? m.egsGear : "";
    if (v & ds_valid::EGS_OIL) snprintf(t[3].val, 24, "%.0f C %.6s", m.egsOilC, gear);
    else snprintf(t[3].val, 24, "-- C %.6s", gear);
    t[3].pct = (v & ds_valid::EGS_OIL) ? (m.egsOilC - 20.0) / 100.0 : 0.0;
    t[3].r = 250; t[3].g = 158; t[3].b = 38;

    t[4].lbl = et ? "KUTUSELATT" : "RAIL PRESSURE";
    if ((v & ds_valid::RAIL)) snprintf(t[4].val, 24, "%.0f bar", m.railBar); else snprintf(t[4].val, 24, "-- bar");
    t[4].pct = (v & ds_valid::RAIL) ? m.railBar / 1800.0 : 0.0; t[4].r = 235; t[4].g = 52; t[4].b = 46;

    t[5].lbl = et ? "HETKEKULU" : "CONSUMPTION";
    snprintf(t[5].val, 24, "%.1f L/100", m.liveL100);
    t[5].pct = m.liveL100 / 20.0; t[5].r = 235; t[5].g = 52; t[5].b = 46;

    if (m.family == 1) {
        t[6].lbl = regen ? (et ? "DPF TAHM / REGEN" : "DPF SOOT / REGEN") : (et ? "DPF TAHM" : "DPF SOOT");
        if (v & ds_valid::SOOT) snprintf(t[6].val, 24, "%.1f g", m.sootG); else snprintf(t[6].val, 24, "-- g");
        t[7].lbl = et ? "DPF TEMP" : "DPF TEMP";
        if ((v & ds_valid::DPF_TEMP)) snprintf(t[7].val, 24, "%.0f C", m.dpfTempC); else snprintf(t[7].val, 24, "-- C");
        t[7].pct = (v & ds_valid::DPF_TEMP) ? (m.dpfTempC - 100.0) / 600.0 : 0.0; t[7].r = 250; t[7].g = 148; t[7].b = 38;
    } else {
        t[6].lbl = et ? "POORDED" : "ENGINE SPEED";
        if (v & ds_valid::RPM) snprintf(t[6].val, 24, "%.0f rpm", m.rpm); else strcpy(t[6].val, "-- rpm");
        t[7].lbl = et ? "SISSELASKEOHK" : "INTAKE AIR TEMP";
        if (v & ds_valid::IAT) snprintf(t[7].val, 24, "%.0f C", m.iatC); else strcpy(t[7].val, "-- C");
    }

    t[8].lbl = et ? "AKU" : "BATTERY";
    if (haveSoc && (v & ds_valid::VOLTAGE)) snprintf(t[8].val, 24, "%.0f%% %.1fV", m.battSocPct, m.battV);
    else if (haveSoc) snprintf(t[8].val, 24, "%.0f%% --V", m.battSocPct);
    else if (v & ds_valid::VOLTAGE) snprintf(t[8].val, 24, "--%% %.1fV", m.battV);
    else snprintf(t[8].val, 24, "--%% --V");
    t[8].pct = haveSoc ? m.battSocPct / 100.0 : 0.0;
    t[8].r = 52; t[8].g = 224; t[8].b = 138;

    const int cw = 174, ch = 74, gx = 9, gy = 9, ox = 10, oy = 10;
    for (int i = 0; i < 9; ++i) {
        int col = i % 3, row = i / 3;
        int x = ox + col * (cw + gx), y = oy + row * (ch + gy);
        drawCard(rgb, W, H, x, y, cw, ch, 54, 62, 76);
        drawMStripeCorner(rgb, W, H, x, y, cw, 224, 34, 46);
        ds_font::drawSmoothText(rgb, W, H, x + 10, y + 8, t[i].lbl, 10, 152, 164, 182);
        ds_font::drawSmoothText(rgb, W, H, x + 10, y + 28, t[i].val, 18, 248, 250, 255);
        if (i == 6 || (i == 7 && m.family != 1)) continue;
        fillRect(rgb, W, H, x + 10, y + ch - 11, cw - 20, 4, 30, 36, 48);
        double p = t[i].pct; if (p < 0.0) p = 0.0; if (p > 1.0) p = 1.0;
        int fw = (int)(p * (cw - 20) + 0.5);
        if (fw > 0) fillRect(rgb, W, H, x + 10, y + ch - 11, fw, 4, t[i].r, t[i].g, t[i].b);
    }

    return encodeRgbPng(rgb, W, H, outPng);
}

struct BatteryDashData {
    bool udsOk;
    double voltageV;
    double currentA;   /* + charging, - discharging */
    double socPct;     /* 0..100% */
    double tempC;
    unsigned valid;
    int capacityAh, sohPct, previousSocPct;
    unsigned extraMask;  /* only fields explicitly supplied by the worker */
};

/* 6. HD Battery & IBS Alternator Monitor PNG (560x260) */
static unsigned renderBatteryIbsPng(const BatteryDashData& b, uint8_t* outPng, bool et = false) {
    static uint8_t rgb[kMaxW * kMaxH * 3];
    const int W = 560, H = 260;
    drawDarkBg(rgb, W, H);

    drawCard(rgb, W, H, 12, 12, 536, 116);
    ds_font::drawSmoothText(rgb, W, H, 26, 20, et ? "AKU & IBS LAADIMINE" : "BATTERY & IBS MONITOR", 18, 238, 244, 252);

    const bool haveSoc = (b.valid & ds_valid::SOC) && b.socPct >= 0.0 && b.socPct <= 100.0;
    const bool haveVoltage = (b.valid & ds_valid::VOLTAGE) != 0;
    const bool haveCurrent = (b.valid & ds_valid::CURRENT) != 0;
    const bool haveTemp = (b.valid & ds_valid::BATT_TEMP) != 0;
    const int extraValues[] = { b.capacityAh, b.sohPct, b.previousSocPct };
    int extraCount = 0;
    for (int i = 0; i < 3; ++i)
        if ((b.extraMask & (1u << i)) && extraValues[i] >= 0) ++extraCount;
    /* Voltage alone cannot establish the direction of battery current. */
    if (!haveCurrent) {
        drawBox(rgb, W, H, 396, 18, 140, 24, 42, 48, 60, 100, 112, 130);
        const char* label = (haveVoltage || haveSoc || haveTemp || extraCount)
            ? (et ? "OSALISED ANDMED" : "PARTIAL DATA") : (et ? "ANDMED PUUDUVAD" : "NO DATA");
        ds_font::drawSmoothCentered(rgb, W, H, 466, 23, label, 12, 200, 210, 225);
    } else if (b.currentA > 0.0) {
        drawBox(rgb, W, H, 406, 18, 130, 24, 24, 98, 54, 72, 220, 130);
        ds_font::drawSmoothCentered(rgb, W, H, 471, 23, et ? "LAEB" : "CHARGING", 12, 230, 255, 240);
    } else {
        drawBox(rgb, W, H, 402, 18, 134, 24, 38, 74, 124, 95, 168, 238);
        const char* label = b.currentA < 0.0 ? (et ? "TUHJENEB" : "DISCHARGING") : "0 A";
        ds_font::drawSmoothCentered(rgb, W, H, 469, 23, label, 12, 235, 245, 255);
    }

    const double soc = haveSoc ? b.socPct : 0.0;
    drawBox(rgb, W, H, 26, 56, 366, 54, 12, 15, 20, 115, 128, 148);
    fillRect(rgb, W, H, 392, 70, 10, 26, 115, 128, 148);
    int fw = (int)(soc / 100.0 * 358.0 + 0.5);
    if (fw > 0) {
        uint8_t r = soc >= 60.0 ? 46 : (soc >= 35.0 ? 248 : 238);
        uint8_t g = soc >= 60.0 ? 212 : (soc >= 35.0 ? 158 : 68);
        uint8_t bl = soc >= 60.0 ? 122 : (soc >= 35.0 ? 38  : 58);
        drawGradBarH(rgb, W, H, 30, 60, fw, 46, r, g, bl);
    }

    char buf[48];
    if (haveSoc) snprintf(buf, sizeof(buf), "%.0f%%", soc);
    else snprintf(buf, sizeof(buf), "--%%");
    ds_font::drawSmoothCentered(rgb, W, H, 474, 68, buf, 24, 248, 250, 255);

    /* Bottom 3 Telemetry Tiles */
    const int tileH = extraCount ? 74 : 110;
    const int labelY = extraCount ? 146 : 152;
    const int valueY = extraCount ? 169 : 184;
    drawCard(rgb, W, H, 12, 138, 172, tileH);
    ds_font::drawSmoothText(rgb, W, H, 26, labelY, et ? "PINGE" : "VOLTAGE", 12, 155, 172, 192);
    if (haveVoltage) snprintf(buf, sizeof(buf), "%.2f V", b.voltageV); else snprintf(buf, sizeof(buf), "-- V");
    ds_font::drawSmoothText(rgb, W, H, 26, valueY, buf, 24, 95, 232, 145);

    drawCard(rgb, W, H, 194, 138, 172, tileH);
    ds_font::drawSmoothText(rgb, W, H, 208, labelY, et ? "VOOL" : "CURRENT", 12, 155, 172, 192);
    if (haveCurrent) snprintf(buf, sizeof(buf), "%+.1f A", b.currentA); else snprintf(buf, sizeof(buf), "-- A");
    ds_font::drawSmoothText(rgb, W, H, 208, valueY, buf, 24, 105, 228, 255);

    drawCard(rgb, W, H, 376, 138, 172, tileH);
    ds_font::drawSmoothText(rgb, W, H, 390, labelY, et ? "AKU TEMP" : "BATT TEMP", 12, 155, 172, 192);
    if (haveTemp) snprintf(buf, sizeof(buf), "%.0f C", b.tempC); else snprintf(buf, sizeof(buf), "-- C");
    ds_font::drawSmoothText(rgb, W, H, 390, valueY, buf, 24, 248, 178, 58);

    if (extraCount) {
        const char* labels[] = { et ? "MAHTUVUS" : "CAPACITY", "SOH",
                                 et ? "EILNE SOC" : "YESTERDAY SOC" };
        drawCard(rgb, W, H, 12, 218, 536, 30);
        int col = 0;
        for (int i = 0; i < 3; ++i) {
            if (!(b.extraMask & (1u << i)) || extraValues[i] < 0) continue;
            if (col) fillRect(rgb, W, H, 12 + col * 536 / extraCount, 224, 1, 18, 55, 74, 95);
            snprintf(buf, sizeof(buf), "%s  %d%s", labels[i], extraValues[i], i ? "%" : " Ah");
            const int cx = 12 + (2 * col + 1) * 268 / extraCount;
            ds_font::drawSmoothCentered(rgb, W, H, cx, 226, buf, 12, 205, 225, 248);
            ++col;
        }
    }

    return encodeRgbPng(rgb, W, H, outPng);
}

struct DtcItem {
    char ecu[8];      /* engine or gearbox ECU */
    uint32_t code;    /* 24-bit BMW hex DTC */
    uint8_t status;   /* UDS status mask */
};

struct DtcDashData {
    bool scanned;
    int count;
    DtcItem items[6];
};

/* 7. HD Read-Only UDS 0x19 02 DTC Fault Reader Card PNG (560x260) */
static unsigned renderDtcPng(const DtcDashData& d, uint8_t* outPng, bool et = false) {
    static uint8_t rgb[kMaxW * kMaxH * 3];
    const int W = 560, H = 260;
    drawDarkBg(rgb, W, H);

    ds_font::drawSmoothText(rgb, W, H, 16, 12, et ? "VEAKOODID (MOOTOR + EGS)" : "FAULT CODES (ENGINE + EGS)", 18, 238, 244, 252);

    char buf[64];
    if (!d.scanned) {
        drawCard(rgb, W, H, 16, 46, 528, 198);
        ds_font::drawSmoothCentered(rgb, W, H, 280, 118, et ? "Vajuta 'Skanni veakoode'" : "Press 'Scan Fault Codes'", 18, 195, 208, 225);
        ds_font::drawSmoothCentered(rgb, W, H, 280, 150, "100% Read-Only UDS 0x19 02", 12, 125, 142, 165);
    } else if (d.count == 0) {
        drawBox(rgb, W, H, 16, 46, 528, 198, 20, 62, 38, 72, 220, 130);
        ds_font::drawSmoothCentered(rgb, W, H, 280, 110, et ? "0 VEAKOODI!" : "0 FAULTS FOUND!", 24, 235, 255, 242);
        ds_font::drawSmoothCentered(rgb, W, H, 280, 152, et ? "Vastanud juhtplokkides" : "From the modules that replied", 18, 175, 238, 198);
    } else {
        if (et) snprintf(buf, sizeof(buf), "%d VIGA", d.count);
        else snprintf(buf, sizeof(buf), "%d FAULT%s", d.count, d.count == 1 ? "" : "S");
        drawBox(rgb, W, H, 424, 10, 120, 24, 175, 32, 26, 255, 100, 82);
        ds_font::drawSmoothCentered(rgb, W, H, 484, 15, buf, 12, 255, 255, 255);

        int shown = d.count > 4 ? 4 : d.count;
        for (int i = 0; i < shown; ++i) {
            int ry = 44 + i * 52;
            bool active = (d.items[i].status & 0x01) != 0;
            drawBox(rgb, W, H, 16, ry, 528, 46, 20, 25, 34, active ? 225 : 70, active ? 75 : 82, active ? 62 : 102);
            ds_font::drawSmoothText(rgb, W, H, 26, ry + 5, d.items[i].ecu, 12, 105, 228, 255);
            snprintf(buf, sizeof(buf), "%06X", (unsigned)(d.items[i].code & 0xFFFFFFu));
            ds_font::drawSmoothText(rgb, W, H, 76, ry + 5, buf, 12, 245, 248, 252);
            const char* stLbl = active ? (et ? "AKTIIVNE" : "ACTIVE") : (et ? "SALVESTATUD" : "STORED");
            ds_font::drawSmoothText(rgb, W, H, 446, ry + 5, stLbl, 12,
                                    active ? 255 : 248, active ? 105 : 185, active ? 90 : 75);
            const char* desc = ds_dtc::lookup(d.items[i].code, et);
            ds_font::drawSmoothText(rgb, W, H, 26, ry + 24, desc, 12, 215, 226, 242);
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
    double ashG;
    double dpfTempC;
    double dpfDiffHpa;
    double lastRegenKm;
    double peakBoostBar;
    double fuelTempC;
    double injQtyMg;
    double oilPressBar;
    unsigned extraMask;
    int regenActive;
    double boostBar;
    double socPct;
    double battV;
    double rangeKm;
    double gLong;
    double maxG;
    bool udsOk;
    bool battOk;
    char egsGear[12];
    char egsLockup[12];
    unsigned valid;
    int family;
    int box;
    double rpm, iatC;
    int xDrive, driveNm, drivePct;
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
    const unsigned v = x.valid;
    ds_font::drawSmoothText(rgb, W, H, 14, 18, et ? "BMW RONTGEN" : "BMW X-RAY", 12, 175, 195, 220);
    if (v & ds_valid::EXT) snprintf(buf, sizeof(buf), "%s %.0f C", et ? "VALI" : "EXT", x.extC);
    else snprintf(buf, sizeof(buf), "%s -- C", et ? "VALI" : "EXT");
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
    if (v & ds_valid::COOLANT) snprintf(buf, sizeof(buf), "%.0fC", x.coolantC);
    else { strcpy(buf, "--C"); cr=165; cg=185; cb=205; }
    ds_font::drawSmoothCentered(rgb, W, H, 108, 93, buf, 18, cr, cg, cb);

    uint8_t or_ = (x.oilC > 115.0) ? 255 : (x.oilC >= 70.0 ? 245 : 250);
    uint8_t og  = (x.oilC > 115.0) ? 85  : (x.oilC >= 70.0 ? 250 : 195);
    uint8_t ob  = (x.oilC > 115.0) ? 75  : (x.oilC >= 70.0 ? 255 : 85);
    blendRect(rgb, W, H, 76, 134, 64, 42, 0, 0, 0, 145);
    ds_font::drawSmoothCentered(rgb, W, H, 108, 137, et ? "OLI" : "OIL", 12, 165, 185, 205);
    if (v & ds_valid::OIL) snprintf(buf, sizeof(buf), "%.0fC", x.oilC);
    else { strcpy(buf, "--C"); or_=165; og=185; ob=205; }
    ds_font::drawSmoothCentered(rgb, W, H, 108, 151, buf, 18, or_, og, ob);

    /* 2. Mid-Front / Gearbox: ATF or live EGS Gear/TCC & Boost */
    blendRect(rgb, W, H, 152, 76, 68, 42, 0, 0, 0, 145);
    const char* gearbox = (v & ds_valid::EGS_OIL) ? (x.box == 3 ? "TCU" : "EGS") : (et ? "KAST" : "GEAR");
    ds_font::drawSmoothCentered(rgb, W, H, 186, 79, gearbox, 12, 165, 185, 205);
    if (v & ds_valid::EGS_OIL) snprintf(buf, sizeof(buf), "%.0fC", x.egsOilC);
    else if ((v & ds_valid::GEAR) && x.egsGear[0] && x.egsGear[0] != '-') {
        if (strcmp(x.egsLockup, "LOCK") == 0) snprintf(buf, sizeof(buf), "%s L", x.egsGear);
        else snprintf(buf, sizeof(buf), "%s", x.egsGear);
    } else snprintf(buf, sizeof(buf), "--");
    ds_font::drawSmoothCentered(rgb, W, H, 186, 93, buf, 18, 125, 215, 255);

    blendRect(rgb, W, H, 152, 134, 68, 42, 0, 0, 0, 145);
    ds_font::drawSmoothCentered(rgb, W, H, 186, 137, et ? "ROHK" : "BOOST", 12, 165, 185, 205);
    if (v & ds_valid::BOOST) snprintf(buf, sizeof(buf), "%.1fB", x.boostBar);
    else snprintf(buf, sizeof(buf), "--B");
    ds_font::drawSmoothCentered(rgb, W, H, 186, 151, buf, 18, 250, 185, 65);

    /* Transfer case. The percentage is relative to requested torque.
       A zero request leaves the percentage undefined. */
    if (x.xDrive) {
        drawSmoothGlassBox(rgb, W, H, 226, 68, 96, 65, 12, 41, 58, 211, 93, 186, 218, 210);
        ds_font::drawSmoothCentered(rgb, W, H, 274, 72, "xDrive", 12, 164, 220, 244);
        if (x.driveNm == -99999) strcpy(buf, "-- Nm");
        else snprintf(buf, sizeof(buf), "%d Nm", x.driveNm);
        const int size=ds_font::measureText(buf,18)<=88?18:12;
        ds_font::drawSmoothCentered(rgb, W, H, 274, size==18?87:91, buf, size, 245, 250, 255);
        if (x.xDrive==2) {
            strcpy(buf,et?"SOOVITUD":"REQUESTED");
        } else {
            const char* ref=et?"SIHIST":"OF REQ";
            if (x.drivePct<0 || x.driveNm==-99999) snprintf(buf,sizeof(buf),"--%% %s",ref);
            else snprintf(buf,sizeof(buf),"%d%% %s",x.drivePct,ref);
            if (ds_font::measureText(buf,12)>90) snprintf(buf,sizeof(buf),"%d%%",x.drivePct);
        }
        ds_font::drawSmoothCentered(rgb, W, H, 274, 111, buf, 12, 111, 219, 255);
    }

    /* 3. Center Underbody: DPF soot or RPM */
    const bool diesel = x.family == 1;
    const bool regen = diesel && (v & ds_valid::REGEN) && x.regenActive;
    uint8_t pfr = regen ? 145 : 22, pfg = regen ? 75 : 65, pfb = regen ? 20 : 95;
    uint8_t pbr = regen ? 255 : 105, pbg = regen ? 185 : 195, pbb = regen ? 70 : 235;
    /* Soft outer glow */
    blendRect(rgb, W, H, 228, 142, 92, 50, pfr, pfg, pfb, 55);
    drawSmoothGlassBox(rgb, W, H, 232, 146, 84, 42, pfr, pfg, pfb, 185, pbr, pbg, pbb, 230);
    const char* center = !diesel ? "RPM" : (regen ? "REGEN" : (et ? "DPF TAHM" : "DPF SOOT"));
    ds_font::drawSmoothCentered(rgb, W, H, 274, 149, center, 12, 235, 240, 248);
    if (!diesel) {
        if (v & ds_valid::RPM) snprintf(buf, sizeof(buf), "%.0f", x.rpm);
        else strcpy(buf, "--");
    } else if (v & ds_valid::SOOT) snprintf(buf, sizeof(buf), "%.0f g", x.sootG);
    else strcpy(buf, "-- g");
    ds_font::drawSmoothCentered(rgb, W, H, 274, 163, buf, 18, 255, 255, 255);

    /* 4. Rear Trunk: Battery SoC % + Voltage */
    const bool socOk = (v & ds_valid::SOC) && x.socPct >= 0.0 && x.socPct <= 100.0;
    uint8_t br = !socOk ? 165 : (x.socPct >= 75.0) ? 95  : (x.socPct >= 55.0 ? 250 : 255);
    uint8_t bg = !socOk ? 185 : (x.socPct >= 75.0) ? 235 : (x.socPct >= 55.0 ? 190 : 85);
    uint8_t bb = !socOk ? 205 : (x.socPct >= 75.0) ? 140 : (x.socPct >= 55.0 ? 60  : 75);
    blendRect(rgb, W, H, 326, 94, 72, 62, 0, 0, 0, 150);
    ds_font::drawSmoothCentered(rgb, W, H, 362, 97, et ? "AKU" : "BATT", 12, 165, 185, 205);
    if (socOk) snprintf(buf, sizeof(buf), "%.0f%%", x.socPct);
    else snprintf(buf, sizeof(buf), "--%%");
    ds_font::drawSmoothCentered(rgb, W, H, 362, 112, buf, 18, br, bg, bb);
    if (v & ds_valid::VOLTAGE) snprintf(buf, sizeof(buf), "%.1fV", x.battV);
    else snprintf(buf, sizeof(buf), "--V");
    ds_font::drawSmoothCentered(rgb, W, H, 362, 136, buf, 12, 205, 220, 235);

    /* 5. Exhaust or intake temperature */
    ds_font::drawSmoothText(rgb, W, H, 272, 232, diesel ? (et ? "SUMMUTI" : "EXHAUST") : "IAT", 12, 155, 170, 190);
    if (v & (diesel ? ds_valid::DPF_TEMP : ds_valid::IAT)) snprintf(buf, sizeof(buf), "%.0f C", diesel ? x.dpfTempC : x.iatC);
    else strcpy(buf, "-- C");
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

struct FullscreenMeta {
    int fsPage;        /* 0=X-Ray, 1=Sport, 2=Fuel, 3=Engine3D, 4=Perf, 5=Inj3D, 6=Batt3D, 7=ZF8HP3D, 8=MGrid, 9=Trace */
    int pollMs;
    double speedKmh;
    double boostBar;
    double railBar;
    double oilC;
    double coolantC;
    double egsOilC;
    double sootG;
    double ashG;
    double dpfTempC;
    double dpfDiffHpa;
    double lastRegenKm;
    double peakBoostBar;
    double fuelTempC;
    double injQtyMg;
    double oilPressBar;
    unsigned extraMask;
    int regenActive;
    double socPct;
    double battV;
    double battCurrentA;
    double battTempC;
    double liveL100;
    double avgL100;
    double rangeKm;
    double maxG;
    double rpm;
    double iatC;
    double extC;
    int cylCount;
    double inj[8];
    double fuelBars[15];
    int interval10;
    int hasEgs;
    int mbar[5];
    int ms[5];
    unsigned valid;
    int udsOk;
    int battOk;
    char egsGear[8];
    int family;
};

static void blitSprite3d(uint8_t* rgb, int W, int H, int cx, int cy, const ds_sprites3d::Sprite& sp) {
    int x0 = cx - sp.w / 2;
    int y0 = cy - sp.h / 2;
    for (int y = 0; y < sp.h; ++y) {
        int ty = y0 + y;
        if (ty < 0 || ty >= H) continue;
        const uint8_t* srow = sp.idx + y * sp.w;
        uint8_t* drow = rgb + ty * W * 3;
        for (int x = 0; x < sp.w; ++x) {
            uint8_t idx = srow[x];
            if (!idx) continue;
            int tx = x0 + x;
            if (tx < 0 || tx >= W) continue;
            const uint8_t* p = sp.pal + idx * 3;
            drow[tx * 3 + 0] = p[0];
            drow[tx * 3 + 1] = p[1];
            drow[tx * 3 + 2] = p[2];
        }
    }
}

static void drawMetricTile3d(uint8_t* rgb, int W, int H, int x, int y, int w, int h,
                             const char* label, const char* val,
                             uint8_t vr, uint8_t vg, uint8_t vb) {
    drawBox(rgb, W, H, x, y, w, h, 12, 16, 23, 56, 70, 92);
    fillRect(rgb, W, H, x + 1, y + 6, 3, h - 12, vr, vg, vb);
    ds_font::drawSmoothText(rgb, W, H, x + 14, y + 12, label, 13, 150, 168, 192);
    ds_font::drawSmoothText(rgb, W, H, x + 14, y + 40, val, 28, vr, vg, vb);
}

static void blitBilinear(uint8_t* dst, int dstW, int dstH, int dx, int dy, int dw, int dh,
                         const uint8_t* src, int srcW, int srcH) {
    for (int y = 0; y < dh; ++y) {
        int ty = dy + y;
        if (ty < 0 || ty >= dstH) continue;
        float fy = ((float)y + 0.5f) * (float)srcH / (float)dh - 0.5f;
        int y0 = (int)fy; if (y0 < 0) y0 = 0;
        int y1 = y0 + 1; if (y1 >= srcH) y1 = srcH - 1;
        float wy = fy - (float)y0; if (wy < 0.0f) wy = 0.0f; if (wy > 1.0f) wy = 1.0f;
        for (int x = 0; x < dw; ++x) {
            int tx = dx + x;
            if (tx < 0 || tx >= dstW) continue;
            float fx = ((float)x + 0.5f) * (float)srcW / (float)dw - 0.5f;
            int x0 = (int)fx; if (x0 < 0) x0 = 0;
            int x1 = x0 + 1; if (x1 >= srcW) x1 = srcW - 1;
            float wx = fx - (float)x0; if (wx < 0.0f) wx = 0.0f; if (wx > 1.0f) wx = 1.0f;
            const uint8_t* p00 = src + (y0 * srcW + x0) * 3;
            const uint8_t* p10 = src + (y0 * srcW + x1) * 3;
            const uint8_t* p01 = src + (y1 * srcW + x0) * 3;
            const uint8_t* p11 = src + (y1 * srcW + x1) * 3;
            uint8_t* out = dst + (ty * dstW + tx) * 3;
            for (int c = 0; c < 3; ++c) {
                float top = p00[c] * (1.0f - wx) + p10[c] * wx;
                float bot = p01[c] * (1.0f - wx) + p11[c] * wx;
                int v = (int)(top * (1.0f - wy) + bot * wy + 0.5f);
                out[c] = (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
            }
        }
    }
}

/* Fast 8-bit indexed PNG encoder (6x6x6 web/RGB cube + 40 grey/accent entries = 256 colors).
 * Produces ~212 KB for 620x340 (well under BMW RHMI 512 KB image cap, 3x faster at 4 Hz!). */
static unsigned encodeIndexedPng(const uint8_t* rgb, int W, int H, uint8_t* outPng) {
    static const uint8_t kSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    size_t pos = 0;
    memcpy(outPng + pos, kSig, 8); pos += 8;

    uint8_t ihdr[13];
    putBE32(ihdr + 0, (uint32_t)W);
    putBE32(ihdr + 4, (uint32_t)H);
    ihdr[8] = 8; ihdr[9] = 3; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    pos += writeChunk(outPng + pos, "IHDR", ihdr, 13);

    /* Build 256-entry PLTE: 0..215 = 6x6x6 RGB cube, 216..255 = 40 smooth dark-to-light greys */
    uint8_t plte[256 * 3];
    int pi = 0;
    for (int r = 0; r < 6; ++r)
        for (int g = 0; g < 6; ++g)
            for (int b = 0; b < 6; ++b) {
                plte[pi * 3 + 0] = (uint8_t)(r * 51);
                plte[pi * 3 + 1] = (uint8_t)(g * 51);
                plte[pi * 3 + 2] = (uint8_t)(b * 51);
                ++pi;
            }
    for (int k = 0; k < 40; ++k) {
        uint8_t v = (uint8_t)((k * 255) / 39);
        plte[pi * 3 + 0] = v; plte[pi * 3 + 1] = v; plte[pi * 3 + 2] = v;
        ++pi;
    }
    pos += writeChunk(outPng + pos, "PLTE", plte, 256 * 3);

    static uint8_t zbuf[kMaxH * (1 + kMaxW) + 4096];
    size_t zpos = 0;
    zbuf[zpos++] = 0x78;
    zbuf[zpos++] = 0x01;
    uint32_t s1 = 1, s2 = 0;
    const size_t rowBytes = (size_t)(1 + W);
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
        for (int x = 0; x < W; ++x) {
            int r = row[x * 3 + 0], g = row[x * 3 + 1], b = row[x * 3 + 2];
            uint8_t idx;
            int drg = r - g; if (drg < 0) drg = -drg;
            int dgb = g - b; if (dgb < 0) dgb = -dgb;
            if (drg <= 10 && dgb <= 10) {
                int lum = (r + g + b) / 3;
                idx = (uint8_t)(216 + (lum * 39 + 127) / 255);
            } else {
                int rq = (r * 5 + 127) / 255;
                int gq = (g * 5 + 127) / 255;
                int bq = (b * 5 + 127) / 255;
                idx = (uint8_t)(rq * 36 + gq * 6 + bq);
            }
            zbuf[zpos++] = idx;
            s1 += idx; if (s1 >= 65521u) s1 -= 65521u;
            s2 += s1;  if (s2 >= 65521u) s2 -= 65521u;
        }
    }
    putBE32(zbuf + zpos, (s2 << 16) | s1);
    zpos += 4;
    pos += writeChunk(outPng + pos, "IDAT", zbuf, (uint32_t)zpos);
    pos += writeChunk(outPng + pos, "IEND", NULL, 0);
    return (unsigned)pos;
}

/* Full 960x385 BMW M-Sport Full-Width Cockpit for toolbarHmiState (~370 KB indexed PNG — no right sidebar!).
 * Assumes the active 560x260 (or 560x220) card was just rendered into g_lastCardRgb. */
static unsigned renderFullscreenCockpitPng(const FullscreenMeta& m, uint8_t* outPng, bool et) {
    const int W = 960, H = 385;
    static uint8_t rgb[W * H * 3];
    drawDarkBg(rgb, W, H);

    /* Top BMW M-Sport 3-color stripe (y=0..3) */
    fillRect(rgb, W, H, 0, 0, 320, 3, 28, 162, 232);
    fillRect(rgb, W, H, 320, 0, 320, 3, 24, 62, 168);
    fillRect(rgb, W, H, 640, 0, 320, 3, 224, 34, 46);

    /* Slim top tab bar (11 pages, y=6..30) */
    static const char* kTabsEn[11] = {"X-RAY", "TURBO", "FUEL", "ENGINE", "DPF", "INJ", "BATT", "ZF 8HP", "0-100", "M-GRID", "TRACE"};
    static const char* kTabsEt[11] = {"RONTG", "TURBO", "KUTUS", "MOOTOR", "DPF", "PIHUST", "AKU", "ZF 8HP", "0-100", "M-GRID", "GRAAFIK"};
    int tx = 6;
    for (int i = 0; i < 11; ++i) {
        const char* lbl = et ? kTabsEt[i] : kTabsEn[i];
        int tw = 56;
        bool act = (i == m.fsPage);
        if (act) {
            drawBox(rgb, W, H, tx, 6, tw, 24, 175, 62, 12, 255, 138, 44);
            ds_font::drawSmoothCentered(rgb, W, H, tx + tw / 2, 11, lbl, 10, 255, 255, 255);
        } else {
            drawBox(rgb, W, H, tx, 6, tw, 24, 20, 25, 34, 52, 64, 82);
            ds_font::drawSmoothCentered(rgb, W, H, tx + tw / 2, 11, lbl, 10, 155, 170, 190);
        }
        tx += tw + 3;
    }

    /* Top-right Live Speed + Gear + Poll Rate pill */
    char buf[96];
    snprintf(buf, sizeof(buf), "%.0f km/h %s", m.speedKmh, m.egsGear[0] ? m.egsGear : "--");
    drawBox(rgb, W, H, 658, 6, 170, 24, 18, 24, 34, 60, 82, 112);
    ds_font::drawSmoothCentered(rgb, W, H, 743, 11, buf, 14, 240, 246, 255);

    bool turboOn = (m.pollMs <= 500);
    const char* rate = m.pollMs == 200 ? "200 ms" : m.pollMs <= 250 ? "4Hz LIVE" :
                       m.pollMs <= 500 ? "2Hz LIVE" : m.pollMs >= 2000 ? "ECO 2s" : "1Hz LIVE";
    snprintf(buf, sizeof(buf), "%s", rate);
    drawBox(rgb, W, H, 834, 6, 118, 24, turboOn ? 18 : 20, turboOn ? 78 : 28, turboOn ? 46 : 38,
            turboOn ? 74 : 64, turboOn ? 225 : 80, turboOn ? 130 : 102);
    ds_font::drawSmoothCentered(rgb, W, H, 893, 11, buf, 12, turboOn ? 135 : 185, turboOn ? 255 : 200, turboOn ? 175 : 220);

    /* Full-Width Main Stage (944 x 342) */
    drawBox(rgb, W, H, 6, 35, 948, 346, 5, 7, 10, 54, 68, 88);

    if (m.fsPage == 1) {
        /* 3D STUDIO TWIN-SCROLL TURBO VIEW */
        fillRect(rgb, W, H, 8, 37, 944, 342, 4, 5, 8);
        blitSprite3d(rgb, W, H, 480, 168, ds_sprites3d::kTurbo);
        snprintf(buf, sizeof(buf), "%.2f bar", m.boostBar);
        ds_font::drawSmoothCentered(rgb, W, H, 480, 286, buf, 32, 255, 152, 58);
        ds_font::drawSmoothCentered(rgb, W, H, 480, 328, et ? "TURBO ROHK (LIVE)" : "BOOST PRESSURE (LIVE)", 13, 155, 172, 196);

        snprintf(buf, sizeof(buf), "%.2f bar", m.peakBoostBar);
        drawMetricTile3d(rgb, W, H, 22, 56, 258, 92, et ? "TIPPROHK (PEAK)" : "PEAK BOOST", buf, 255, 188, 72);
        snprintf(buf, sizeof(buf), "%.0f C", m.iatC);
        drawMetricTile3d(rgb, W, H, 22, 160, 258, 92, et ? "SISSELASKE TEMP" : "INTAKE AIR TEMP", buf, 72, 198, 255);
        snprintf(buf, sizeof(buf), "%.0f rpm", m.rpm);
        drawMetricTile3d(rgb, W, H, 22, 264, 258, 92, et ? "MOOTORI POORDED" : "ENGINE RPM", buf, 242, 246, 255);

        snprintf(buf, sizeof(buf), "%.0f bar", m.railBar);
        drawMetricTile3d(rgb, W, H, 680, 56, 258, 92, et ? "KUTUSELATI ROHK" : "RAIL PRESSURE", buf, 110, 232, 162);
        snprintf(buf, sizeof(buf), "%.0f C", m.oilC);
        drawMetricTile3d(rgb, W, H, 680, 160, 258, 92, et ? "MOOTORIOLI" : "ENGINE OIL", buf, 255, 168, 66);
        snprintf(buf, sizeof(buf), "%.1f L/100", m.liveL100);
        drawMetricTile3d(rgb, W, H, 680, 264, 258, 92, et ? "HETKEKULU" : "INSTANT FUEL", buf, 195, 212, 235);
    } else if (m.fsPage == 2) {
        /* NATIVE 944x342 3D METALLIC BEVELLED FUEL HISTORY VIEW */
        fillRect(rgb, W, H, 8, 37, 944, 342, 4, 5, 8);
        double sum = 0.0, mn = 99.0, mx = 0.0;
        int cnt = 0;
        for (int i = 0; i < 15; ++i) {
            double v = m.fuelBars[i];
            if (v > 0.05) {
                sum += v; ++cnt;
                if (v < mn) mn = v;
                if (v > mx) mx = v;
            }
        }
        double avg = cnt ? (sum / cnt) : 0.0;
        if (!cnt) mn = 0.0;
        double scaleMax = mx > 14.0 ? (mx + 2.0) : 15.0;
        if (scaleMax > 25.0) scaleMax = 25.0;

        /* Top 4 crisp metallic stat tiles */
        snprintf(buf, sizeof(buf), "%s", m.interval10 ? "10 KM" : "1 KM");
        drawMetricTile3d(rgb, W, H, 20, 48, 215, 72, et ? "INTERVALL" : "INTERVAL", buf, 72, 198, 255);
        snprintf(buf, sizeof(buf), cnt ? "%.1f L" : "-- L", avg);
        drawMetricTile3d(rgb, W, H, 248, 48, 215, 72, et ? "KESKMINE (AVG)" : "AVERAGE", buf, 110, 232, 162);
        snprintf(buf, sizeof(buf), cnt ? "%.1f L" : "-- L", mn);
        drawMetricTile3d(rgb, W, H, 476, 48, 215, 72, et ? "MIINIMUM (MIN)" : "MINIMUM", buf, 82, 214, 255);
        snprintf(buf, sizeof(buf), cnt ? "%.1f L" : "-- L", mx);
        drawMetricTile3d(rgb, W, H, 704, 48, 236, 72, et ? "MAKSIMUM (MAX)" : "MAXIMUM", buf, 255, 148, 58);

        /* Chart stage frame */
        const int cx0 = 20, cy0 = 132, cw = 920, ch = 236;
        drawBox(rgb, W, H, cx0, cy0, cw, ch, 9, 13, 20, 46, 60, 82);
        const int plotX = cx0 + 48, plotY = cy0 + 26, plotW = cw - 66, plotH = ch - 56;
        const int baseY = plotY + plotH;

        /* Subtle horizontal gridlines (0, 5, 10, 15...) */
        for (int g = 0; g <= 3; ++g) {
            double gv = (scaleMax * g) / 3.0;
            int gy = baseY - (int)((gv / scaleMax) * plotH + 0.5);
            for (int x = plotX; x < plotX + plotW; x += 2) putPx(rgb, W, H, x, gy, 30, 40, 56);
            snprintf(buf, sizeof(buf), "%.0f", gv);
            ds_font::drawSmoothText(rgb, W, H, cx0 + 12, gy - 7, buf, 13, 135, 152, 178);
        }

        /* 15 glossy 3D metallic bevelled bars */
        const int bw = 42, gap = 14;
        const int startX = plotX + (plotW - (15 * bw + 14 * gap)) / 2;
        for (int i = 0; i < 15; ++i) {
            int bx = startX + i * (bw + gap);
            /* Recessed dark metallic track behind bar */
            drawBox(rgb, W, H, bx, plotY, bw, plotH, 14, 18, 27, 28, 36, 50);
            double v = m.fuelBars[i];
            if (v > 0.05) {
                double vc = v > scaleMax ? scaleMax : v;
                int bh = (int)((vc / scaleMax) * (plotH - 6) + 0.5);
                if (bh < 6) bh = 6;
                int by = baseY - bh;
                /* Base metallic hue: green (<7), amber (7..9.5), red (>9.5) */
                int r0 = v > 9.5 ? 215 : v > 7.0 ? 228 : 34;
                int g0 = v > 9.5 ? 46  : v > 7.0 ? 156 : 196;
                int b0 = v > 9.5 ? 52  : v > 7.0 ? 28  : 118;
                /* 3D cylindrical horizontal lighting + vertical sheen */
                for (int dy = 0; dy < bh; ++dy) {
                    float vf = 1.0f - 0.32f * ((float)dy / (float)bh);
                    int py = by + dy;
                    for (int dx = 0; dx < bw; ++dx) {
                        float u = (float)dx / (float)(bw - 1);
                        /* Specular highlight near left-center (u ~ 0.25), deep metallic shadow on right */
                        float hl = 1.0f - 2.2f * (u - 0.26f) * (u - 0.26f);
                        if (hl < 0.45f) hl = 0.45f;
                        float spec = (u > 0.16f && u < 0.34f) ? 38.0f * (1.0f - (float)dy / (float)(bh + 20)) : 0.0f;
                        int rr = (int)(r0 * vf * hl + spec);
                        int gg = (int)(g0 * vf * hl + spec);
                        int bb = (int)(b0 * vf * hl + spec);
                        if (rr > 255) rr = 255; if (gg > 255) gg = 255; if (bb > 255) bb = 255;
                        putPx(rgb, W, H, bx + dx, py, (uint8_t)rr, (uint8_t)gg, (uint8_t)bb);
                    }
                }
                /* Bright metallic top bevel cap */
                fillRect(rgb, W, H, bx, by, bw, 3,
                         (uint8_t)(r0 + (255 - r0) * 6 / 10),
                         (uint8_t)(g0 + (255 - g0) * 6 / 10),
                         (uint8_t)(b0 + (255 - b0) * 6 / 10));
                /* Crisp numeric label above bar */
                snprintf(buf, sizeof(buf), "%.1f", v);
                int ly = by - 18;
                if (ly < cy0 + 4) ly = by + 6;
                ds_font::drawSmoothCentered(rgb, W, H, bx + bw / 2, ly, buf, 13, 240, 246, 255);
            }
        }
        /* Glowing dashed AVG reference line */
        if (cnt > 0 && avg > 0.1 && avg < scaleMax) {
            int ay = baseY - (int)((avg / scaleMax) * plotH + 0.5);
            for (int x = plotX; x < plotX + plotW; ++x) {
                if ((x / 8) % 2 == 0) {
                    putPx(rgb, W, H, x, ay, 82, 204, 255);
                    putPx(rgb, W, H, x, ay + 1, 42, 120, 175);
                }
            }
        }
        /* Bottom X-axis labels */
        snprintf(buf, sizeof(buf), m.interval10 ? "-150 km" : "-15 km");
        ds_font::drawSmoothText(rgb, W, H, startX, baseY + 8, buf, 13, 145, 165, 190);
        snprintf(buf, sizeof(buf), m.interval10 ? "-80 km" : "-8 km");
        ds_font::drawSmoothCentered(rgb, W, H, startX + (15 * bw + 14 * gap) / 2, baseY + 8, buf, 13, 145, 165, 190);
        ds_font::drawSmoothText(rgb, W, H, startX + 14 * (bw + gap), baseY + 8, et ? "NUUD" : "NOW", 13, 82, 204, 255);
    } else if (m.fsPage == 3) {
        /* 3D STUDIO ENGINE VIEW */
        fillRect(rgb, W, H, 8, 37, 944, 342, 4, 5, 8);
        blitSprite3d(rgb, W, H, 480, 172, ds_sprites3d::kEngine);
        if (m.oilC > -40.0) snprintf(buf, sizeof(buf), "%.0f C  %s", m.oilC, et ? "OLI" : "OIL");
        else snprintf(buf, sizeof(buf), "-- C  %s", et ? "OLI" : "OIL");
        ds_font::drawSmoothCentered(rgb, W, H, 480, 290, buf, 28, 245, 248, 255);
        if (m.family == 1 && m.regenActive) {
            drawBox(rgb, W, H, 370, 330, 220, 30, 165, 58, 12, 255, 145, 48);
            ds_font::drawSmoothCentered(rgb, W, H, 480, 338, et ? "DPF REGEN AKTIIVNE!" : "DPF REGEN ACTIVE!", 14, 255, 255, 255);
        }
        snprintf(buf, sizeof(buf), "%.0f C", m.coolantC);
        drawMetricTile3d(rgb, W, H, 22, 56, 258, 92, et ? "JAHUTUSVEDELIK" : "COOLANT TEMP", buf, 72, 198, 255);
        if (m.extraMask & 1u) {
            snprintf(buf, sizeof(buf), "%.0f C", m.fuelTempC);
            drawMetricTile3d(rgb, W, H, 22, 160, 258, 92, et ? "KUTUSE TEMP" : "FUEL TEMP", buf, 165, 215, 255);
        } else {
            snprintf(buf, sizeof(buf), "%.0f C", m.iatC);
            drawMetricTile3d(rgb, W, H, 22, 160, 258, 92, et ? "SISSELASKE TEMP" : "INTAKE AIR TEMP", buf, 165, 215, 255);
        }
        snprintf(buf, sizeof(buf), "%.0f rpm", m.rpm);
        drawMetricTile3d(rgb, W, H, 22, 264, 258, 92, et ? "MOOTORI POORDED" : "ENGINE RPM", buf, 242, 246, 255);

        snprintf(buf, sizeof(buf), "%.2f bar", m.boostBar);
        drawMetricTile3d(rgb, W, H, 680, 56, 258, 92, et ? "TURBO ROHK" : "BOOST PRESSURE", buf, 255, 152, 58);
        snprintf(buf, sizeof(buf), "%.0f bar", m.railBar);
        drawMetricTile3d(rgb, W, H, 680, 160, 258, 92, et ? "KUTUSELATI ROHK" : "RAIL PRESSURE", buf, 110, 232, 162);
        if (m.extraMask & 4u) {
            snprintf(buf, sizeof(buf), "%.2f bar", m.oilPressBar);
            drawMetricTile3d(rgb, W, H, 680, 264, 258, 92, et ? "OLIROHK (OIL P)" : "OIL PRESSURE", buf, 82, 232, 142);
        } else if (m.family == 1) {
            snprintf(buf, sizeof(buf), "%.1f g | %.0f hPa", m.sootG, m.dpfDiffHpa);
            drawMetricTile3d(rgb, W, H, 680, 264, 258, 92, et ? "DPF TAHM / ROHK" : "DPF SOOT / DIFF P", buf,
                             m.sootG > 30.0 ? 255 : 245, m.sootG > 30.0 ? 96 : 210, m.sootG > 30.0 ? 78 : 96);
        } else {
            snprintf(buf, sizeof(buf), "%.0f km", m.rangeKm);
            drawMetricTile3d(rgb, W, H, 680, 264, 258, 92, et ? "SOIDUULATUS" : "RANGE", buf, 195, 212, 235);
        }
    } else if (m.fsPage == 4) {
        /* 3D STUDIO DPF CANISTER VIEW */
        fillRect(rgb, W, H, 8, 37, 944, 342, 4, 5, 8);
        blitSprite3d(rgb, W, H, 480, 166, ds_sprites3d::kDpf);
        snprintf(buf, sizeof(buf), "%.1f g  %s", m.sootG, et ? "TAHM" : "SOOT");
        ds_font::drawSmoothCentered(rgb, W, H, 480, 272, buf, 30,
                                    m.sootG > 32.0 ? 255 : m.sootG > 22.0 ? 250 : 82,
                                    m.sootG > 32.0 ? 84  : m.sootG > 22.0 ? 190 : 232,
                                    m.sootG > 32.0 ? 72  : m.sootG > 22.0 ? 58  : 142);
        if (m.regenActive) {
            drawBox(rgb, W, H, 365, 318, 230, 32, 165, 58, 12, 255, 145, 48);
            ds_font::drawSmoothCentered(rgb, W, H, 480, 326, et ? "REGENERATSIOON KAIB!" : "REGENERATION ACTIVE!", 14, 255, 255, 255);
        } else {
            ds_font::drawSmoothCentered(rgb, W, H, 480, 322, et ? "DPF OLEK: VALMIS / OK" : "DPF STATUS: STANDBY / OK", 14, 155, 175, 200);
        }

        snprintf(buf, sizeof(buf), "%.0f C", m.dpfTempC);
        drawMetricTile3d(rgb, W, H, 22, 56, 258, 92, et ? "DPF HEITGAASI TEMP" : "DPF EXHAUST TEMP", buf, 255, 152, 58);
        snprintf(buf, sizeof(buf), "%.0f hPa", m.dpfDiffHpa);
        drawMetricTile3d(rgb, W, H, 22, 160, 258, 92, et ? "DPF DIFERENTSIAALROHK" : "DPF DIFF PRESSURE", buf,
                         m.dpfDiffHpa > 120.0 ? 255 : 72, m.dpfDiffHpa > 120.0 ? 96 : 198, m.dpfDiffHpa > 120.0 ? 72 : 255);
        snprintf(buf, sizeof(buf), "%.1f g", m.ashG);
        drawMetricTile3d(rgb, W, H, 22, 264, 258, 92, et ? "TUHAMASS (ASH)" : "ASH MASS", buf, 195, 212, 235);

        snprintf(buf, sizeof(buf), "%.0f km", m.lastRegenKm);
        drawMetricTile3d(rgb, W, H, 680, 56, 258, 92, et ? "VIIMANE REGEN" : "SINCE LAST REGEN", buf, 110, 210, 255);
        snprintf(buf, sizeof(buf), "%.0f C", m.oilC);
        drawMetricTile3d(rgb, W, H, 680, 160, 258, 92, et ? "MOOTORIOLI" : "ENGINE OIL", buf, 255, 178, 72);
        snprintf(buf, sizeof(buf), "%.0f C", m.coolantC);
        drawMetricTile3d(rgb, W, H, 680, 264, 258, 92, et ? "JAHUTUSVEDELIK" : "COOLANT TEMP", buf, 110, 232, 162);
    } else if (m.fsPage == 5) {
        /* 3D STUDIO DYNAMIC 4 / 6 / 8 COMMON-RAIL INJECTORS VIEW */
        fillRect(rgb, W, H, 8, 37, 944, 342, 4, 5, 8);
        int nc = m.cylCount >= 4 && m.cylCount <= 8 ? m.cylCount : 4;
        int bw = nc <= 4 ? 76 : (nc <= 6 ? 58 : 45);
        int gap = nc <= 4 ? 12 : (nc <= 6 ? 8 : 5);
        int totalW = nc * bw + (nc - 1) * gap;
        int bx0 = 480 - totalW / 2;
        /* Brushed stainless Common-Rail bar across the top of all N injectors */
        int rx0 = bx0 + 8, rw = totalW - 16;
        fillRect(rgb, W, H, rx0, 62, rw, 18, 98, 106, 118);
        fillRect(rgb, W, H, rx0, 65, rw, 5, 210, 218, 228);
        fillRect(rgb, W, H, rx0, 74, rw, 4, 62, 68, 78);
        fillRect(rgb, W, H, rx0 - 10, 64, 10, 14, 140, 148, 160);
        fillRect(rgb, W, H, rx0 + rw, 64, 10, 14, 140, 148, 160);
        for (int i = 0; i < nc; ++i) {
            int bx = bx0 + i * (bw + gap);
            int cx = bx + bw / 2;
            /* Metallic high-pressure feed pipe from rail to injector */
            fillRect(rgb, W, H, cx - 2, 80, 4, 24, 175, 184, 196);
            fillRect(rgb, W, H, cx - 5, 78, 10, 6, 130, 138, 150);
            /* Stamp razor-sharp 3D single piezo injector aligned directly over CYL i+1 */
            blitSprite3d(rgb, W, H, cx, 170, ds_sprites3d::kSingleInjector);

            double v = m.inj[i];
            double av = v < 0 ? -v : v;
            uint8_t br = av > 3.0 ? 225 : av > 1.5 ? 235 : 58;
            uint8_t bg = av > 3.0 ? 64  : av > 1.5 ? 175 : 215;
            uint8_t bb = av > 3.0 ? 64  : av > 1.5 ? 42  : 112;
            drawBox(rgb, W, H, bx, 252, bw, 68, 12, 18, 24, br, bg, bb);
            snprintf(buf, sizeof(buf), "%s %d", et ? "SIL" : "CYL", i + 1);
            ds_font::drawSmoothCentered(rgb, W, H, cx, 260, buf, 12, 185, 200, 220);
            snprintf(buf, sizeof(buf), "%+.2f", v);
            ds_font::drawSmoothCentered(rgb, W, H, cx, 284, buf, nc <= 4 ? 18 : 14, br, bg, bb);
        }
        ds_font::drawSmoothCentered(rgb, W, H, 480, 336, et ? "PIHUSTITE KORREKTSIOON (mg/hub)" : "INJECTOR CORRECTION (mg/hub)", 12, 130, 148, 172);

        if (m.extraMask & 2u) {
            snprintf(buf, sizeof(buf), "%.1f mg", m.injQtyMg);
            drawMetricTile3d(rgb, W, H, 22, 56, 220, 92, et ? "PRITSEKOGUS" : "INJECTED QTY", buf, 72, 198, 255);
        } else {
            snprintf(buf, sizeof(buf), "%.0f bar", m.railBar);
            drawMetricTile3d(rgb, W, H, 22, 56, 220, 92, et ? "KUTUSELATI ROHK" : "RAIL PRESSURE", buf, 72, 198, 255);
        }
        snprintf(buf, sizeof(buf), "%.1f L/100", m.liveL100);
        drawMetricTile3d(rgb, W, H, 22, 160, 220, 92, et ? "HETKEKULU" : "INSTANT FUEL", buf, 245, 248, 255);
        snprintf(buf, sizeof(buf), "%.0f bar", m.railBar);
        drawMetricTile3d(rgb, W, H, 22, 264, 220, 92, et ? "KUTUSELATI ROHK" : "RAIL PRESSURE", buf, 150, 210, 255);

        if (m.extraMask & 1u) {
            snprintf(buf, sizeof(buf), "%.0f C", m.fuelTempC);
            drawMetricTile3d(rgb, W, H, 718, 56, 220, 92, et ? "KUTUSE TEMP" : "FUEL TEMP", buf, 255, 168, 66);
        } else {
            snprintf(buf, sizeof(buf), "%.0f C", m.oilC);
            drawMetricTile3d(rgb, W, H, 718, 56, 220, 92, et ? "MOOTORIOLI" : "ENGINE OIL", buf, 255, 168, 66);
        }
        snprintf(buf, sizeof(buf), "%.1f L/100", m.avgL100);
        drawMetricTile3d(rgb, W, H, 718, 160, 220, 92, et ? "KESKMINE KULU" : "AVG FUEL", buf, 110, 232, 162);
        snprintf(buf, sizeof(buf), "%.0f rpm", m.rpm);
        drawMetricTile3d(rgb, W, H, 718, 264, 220, 92, et ? "POORDED" : "ENGINE RPM", buf, 242, 246, 255);
    } else if (m.fsPage == 6) {
        /* 3D STUDIO BATTERY / IBS VIEW */
        fillRect(rgb, W, H, 8, 37, 944, 342, 4, 5, 8);
        blitSprite3d(rgb, W, H, 480, 164, ds_sprites3d::kBattery);
        const bool haveSoc = (m.valid & ds_valid::SOC) != 0;
        if (haveSoc) snprintf(buf, sizeof(buf), "%.0f %%  SoC", m.socPct);
        else snprintf(buf, sizeof(buf), "-- %%  SoC");
        ds_font::drawSmoothCentered(rgb, W, H, 480, 276, buf, 30, 82, 204, 255);
        /* Dynamic SoC charge bar below */
        drawBox(rgb, W, H, 370, 322, 220, 20, 14, 20, 30, 56, 80, 110);
        int fillW = haveSoc ? (int)(m.socPct * 2.16) : 0;
        if (fillW < 0) fillW = 0; if (fillW > 216) fillW = 216;
        uint8_t sr = m.socPct < 45.0 ? 235 : m.socPct < 65.0 ? 245 : 42;
        uint8_t sg = m.socPct < 45.0 ? 72  : m.socPct < 65.0 ? 185 : 178;
        uint8_t sb = m.socPct < 45.0 ? 64  : m.socPct < 65.0 ? 52  : 255;
        if (fillW > 0) fillRect(rgb, W, H, 372, 324, fillW, 16, sr, sg, sb);

        snprintf(buf, sizeof(buf), "%.2f V", m.battV);
        drawMetricTile3d(rgb, W, H, 22, 56, 258, 92, et ? "AKUPINGE (IBS)" : "BATTERY VOLTAGE", buf, 72, 198, 255);
        snprintf(buf, sizeof(buf), "%.0f C", m.battTempC);
        drawMetricTile3d(rgb, W, H, 22, 160, 258, 92, et ? "AKU TEMPERATUUR" : "BATTERY TEMP", buf, 165, 215, 255);
        snprintf(buf, sizeof(buf), "%+.1f A", m.battCurrentA);
        drawMetricTile3d(rgb, W, H, 22, 264, 258, 92, et ? "IBS VOOL" : "IBS CURRENT", buf,
                         m.battCurrentA >= 0.0 ? 82 : 255, m.battCurrentA >= 0.0 ? 232 : 158, m.battCurrentA >= 0.0 ? 142 : 68);

        const char* chg = m.battCurrentA > 1.0 ? (et ? "LAEB" : "CHARGING")
                        : m.battCurrentA < -1.0 ? (et ? "TUHJENEB" : "DISCHARGE")
                        : (et ? "PUHKEOLEK" : "IDLE");
        drawMetricTile3d(rgb, W, H, 680, 56, 258, 92, et ? "LAADIMISOLEK" : "CHARGE STATE", chg,
                         m.battCurrentA > 1.0 ? 82 : 242, m.battCurrentA > 1.0 ? 232 : 246, m.battCurrentA > 1.0 ? 142 : 255);
        snprintf(buf, sizeof(buf), "%.1f C", m.extC);
        drawMetricTile3d(rgb, W, H, 680, 160, 258, 92, et ? "VALISTEMPERATUUR" : "OUTSIDE TEMP", buf, 195, 212, 235);
        snprintf(buf, sizeof(buf), "%.0f rpm", m.rpm);
        drawMetricTile3d(rgb, W, H, 680, 264, 258, 92, et ? "GENERAATOR / RPM" : "ENGINE RPM", buf, 242, 246, 255);
    } else if (m.fsPage == 7) {
        /* 3D STUDIO ZF 8HP GEARBOX VIEW (Clutches A..E Fill Pressures & Rapid Fill Times!) */
        fillRect(rgb, W, H, 8, 37, 944, 342, 4, 5, 8);
        blitSprite3d(rgb, W, H, 480, 174, ds_sprites3d::kGearbox);
        if (m.egsOilC > -40.0) snprintf(buf, sizeof(buf), "%.0f C  %s", m.egsOilC, et ? "KASTI OLI" : "ATF OIL");
        else snprintf(buf, sizeof(buf), "-- C  %s", et ? "KASTI OLI" : "ATF OIL");
        ds_font::drawSmoothCentered(rgb, W, H, 480, 286, buf, 26, 245, 248, 255);
        if (!m.hasEgs) {
            ds_font::drawSmoothCentered(rgb, W, H, 480, 330, et ? "Loen ZF 8HP sidureid (EGS 0x18)..." : "Reading ZF 8HP clutches (EGS 0x18)...", 13, 155, 175, 200);
        } else {
            snprintf(buf, sizeof(buf), "%s: %s", et ? "KAIK" : "GEAR", m.egsGear[0] ? m.egsGear : "--");
            ds_font::drawSmoothCentered(rgb, W, H, 480, 326, buf, 16, 82, 204, 255);
        }

        drawBox(rgb, W, H, 20, 56, 286, 298, 12, 16, 23, 56, 70, 92);
        ds_font::drawSmoothText(rgb, W, H, 34, 68, et ? "TAITEROHUD (mbar)" : "FILL PRESSURES (mbar)", 15, 195, 212, 235);
        fillRect(rgb, W, H, 32, 92, 262, 1, 44, 58, 78);

        drawBox(rgb, W, H, 654, 56, 286, 298, 12, 16, 23, 56, 70, 92);
        ds_font::drawSmoothText(rgb, W, H, 668, 68, et ? "KIIRTAITEAJAD (ms)" : "RAPID FILL TIMES (ms)", 15, 195, 212, 235);
        fillRect(rgb, W, H, 666, 92, 262, 1, 44, 58, 78);

        static const char kC[5] = {'A', 'B', 'C', 'D', 'E'};
        for (int i = 0; i < 5; ++i) {
            int ry = 108 + i * 48;
            int pv = m.mbar[i], tv = m.ms[i];
            int ap = pv < 0 ? -pv : pv, at = tv < 0 ? -tv : tv;
            uint8_t pr = ap > 400 ? 245 : ap > 250 ? 250 : 240;
            uint8_t pg = ap > 400 ? 78  : ap > 250 ? 190 : 246;
            uint8_t pb = ap > 400 ? 72  : ap > 250 ? 58  : 255;
            uint8_t tr = at > 45  ? 245 : at > 30  ? 250 : 240;
            uint8_t tg = at > 45  ? 78  : at > 30  ? 190 : 246;
            uint8_t tb = at > 45  ? 72  : at > 30  ? 58  : 255;
            snprintf(buf, sizeof(buf), "%s %c", et ? "Sidur" : "Clutch", kC[i]);
            ds_font::drawSmoothText(rgb, W, H, 36, ry + 4, buf, 18, 160, 178, 202);
            if (m.hasEgs) snprintf(buf, sizeof(buf), "%+d mbar", pv); else snprintf(buf, sizeof(buf), "-- mbar");
            ds_font::drawSmoothText(rgb, W, H, 148, ry + 2, buf, 22, pr, pg, pb);

            snprintf(buf, sizeof(buf), "%s %c", et ? "Sidur" : "Clutch", kC[i]);
            ds_font::drawSmoothText(rgb, W, H, 670, ry + 4, buf, 18, 160, 178, 202);
            if (m.hasEgs) snprintf(buf, sizeof(buf), "%+d ms", tv); else snprintf(buf, sizeof(buf), "-- ms");
            ds_font::drawSmoothText(rgb, W, H, 792, ry + 2, buf, 22, tr, tg, tb);
        }
    } else {
        blitBilinear(rgb, W, H, 8, 37, 944, 342, g_lastCardRgb, g_lastCardW, g_lastCardH);
    }

    return encodeIndexedPng(rgb, W, H, outPng);
}

} // namespace ds_chart

#endif

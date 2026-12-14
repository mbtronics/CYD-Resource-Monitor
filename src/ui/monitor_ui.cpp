#include "ui/monitor_ui.h"
#include "ui/canvas.h"
#include "assets/layout.h"
#include "fonts/font_big.h"
#include "fonts/font_temp.h"
#include "fonts/font_val.h"
#include "fonts/font_ui.h"
#include "fonts/font_md.h"
#include "fonts/font_sm.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

// ---- state ------------------------------------------------------------------------
enum {
    RG_CPU_NAME, RG_CPU_RING, RG_CPU_TEMP, RG_CPU_ROWS, RG_CPU_CORES,
    RG_RAM, RG_GPU, RG_NET_RATES, RG_NET_GRAPH,
    RG_DISK_NAME, RG_DISK_ROW0, RG_DISK_ROW1,
    RG_COUNT
};

static uint16_t  s_buf[14400];                 // fits the largest region / a 320x40 strip (28 KB)
static Canvas    cv(s_buf, sizeof(s_buf) / sizeof(s_buf[0]));
static const Theme *s_theme = &kThemes[0];
static const uint16_t *s_bg = nullptr;
static PushFn    s_push = nullptr;
static char      s_key[RG_COUNT][80];          // what each region last showed
static int       s_pushed = 0;
static bool      s_bannerOn = false;           // OFFLINE banner currently on screen
static bool      s_bannerDirty = false;        // a region under the banner repainted -> banner again

static inline uint16_t C(uint32_t rgb) { return rgb565(rgb); }

#define COL_OFF_VALUE 0x4A5A62                 // value text while there is no data ("--")

// Returns true if the region must be redrawn (its key changed).
static bool changed(int rg, const char *key) {
    if (strncmp(s_key[rg], key, sizeof(s_key[rg])) == 0) return false;
    strncpy(s_key[rg], key, sizeof(s_key[rg]) - 1);
    s_key[rg][sizeof(s_key[rg]) - 1] = 0;
    return true;
}

static bool beginRegion(const Rect &r) { return cv.begin(r.x, r.y, r.w, r.h, s_bg); }

static bool overlaps(const Rect &a, const Rect &b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

static void flush() {
    s_push(cv.x0, cv.y0, cv.w, cv.h, cv.px);
    s_pushed++;
    Rect r = { cv.x0, cv.y0, cv.w, cv.h };
    if (s_bannerOn && overlaps(r, L_BANNER)) s_bannerDirty = true;
}

static void fmtVal(char *out, size_t n, const Val &v, const char *fmt) {
    if (v.ok) snprintf(out, n, fmt, v.v);
    else snprintf(out, n, "--");
}

// Cut text (UTF-8 safe for our ASCII names) until it fits maxW.
static void fitText(char *s, const UiFont &f, int maxW, int tracking = 0) {
    int n = (int)strlen(s);
    while (n > 0 && cv.textWidth(f, s, tracking) > maxW) s[--n] = 0;
}

// ---- shapes ---------------------------------------------------------------------------
// Ring gauge, clockwise from 12 o'clock. segs == 0: continuous arc; segs > 0: that many
// separate blocks with gapDeg between them (lit blocks = round(frac * segs)).
static void ring(float cx, float cy, float rOut, float rIn, float frac,
                 uint16_t on, uint16_t off, int segs, float gapDeg) {
    const float rad = 3.14159265f / 180.0f;
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    int lit = (int)lroundf(frac * segs);
    float segDeg = segs ? 360.0f / segs : 360.0f;
    for (int y = (int)floorf(cy - rOut - 1); y <= (int)ceilf(cy + rOut + 1); y++)
        for (int x = (int)floorf(cx - rOut - 1); x <= (int)ceilf(cx + rOut + 1); x++) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            float d2 = dx * dx + dy * dy;
            if (d2 > (rOut + 1) * (rOut + 1) || d2 < (rIn - 1) * (rIn - 1)) continue;
            float d = sqrtf(d2);
            float radial = fminf(rOut - d, d - rIn) + 0.5f;
            if (radial <= 0) continue;
            if (radial > 1) radial = 1;
            float ang = atan2f(dx, -dy) / rad;       // 0 = up, clockwise
            if (ang < 0) ang += 360.0f;
            if (segs) {
                int s = (int)(ang / segDeg);
                if (s >= segs) s = segs - 1;
                float local = ang - s * segDeg;
                float edge = fminf(local - gapDeg / 2, segDeg - gapDeg / 2 - local) * rad * d + 0.5f;
                if (edge <= 0) continue;
                if (edge > 1) edge = 1;
                cv.blendPixel(x, y, s < lit ? on : off, (uint8_t)(radial * edge * 255));
            } else {
                cv.blendPixel(x, y, off, (uint8_t)(radial * 255));
                float end = frac * 360.0f;
                float cov = frac >= 1.0f ? 1.0f : fminf(end - ang, ang) * rad * d + 0.5f;
                if (frac > 0 && cov > 0) cv.blendPixel(x, y, on, (uint8_t)(fminf(cov, 1.0f) * radial * 255));
            }
        }
}

// 7 px tall arrow (stem + head), tip down or up.
static void arrow(float cx, int top, bool down, uint16_t c) {
    for (int r = 0; r < 7; r++) {
        int k = down ? r : 6 - r;                 // k: 0..2 stem, 3..6 head, tip at 6
        float half = k < 3 ? 0.8f : (6 - k) * 0.9f + 0.2f;
        cv.hspan(cx - half, cx + half, top + r, c);
    }
}

// ---- CPU ------------------------------------------------------------------------------
static bool hot(const Val &t) { return t.ok && t.v >= 85; }

static void drawCpuName(const MonitorView &v) {
    if (!changed(RG_CPU_NAME, v.cpuName) || !beginRegion(L_CPU_NAME)) return;
    char t[28];
    snprintf(t, sizeof t, "%s", v.cpuName[0] ? v.cpuName : "PROCESSOR");
    fitText(t, font_sm, L_CPU_NAME.w);
    cv.text(font_sm, L_CPU_NAME.x, 22, t, C(COL_DIM));
    flush();
}

static void drawCpuRing(const MonitorView &v) {
    int pct = v.cpuLoad.ok ? (int)lroundf(v.cpuLoad.v) : -1;
    char key[32];
    snprintf(key, sizeof key, "%d|%d", pct, hot(v.cpuTemp));
    if (!changed(RG_CPU_RING, key) || !beginRegion(L_CPU_RING)) return;

    const float cx = P_CPU_RING_CX, cy = P_CPU_RING_CY;
    ring(cx, cy, P_CPU_RING_R, P_CPU_RING_R - P_CPU_RING_W, pct < 0 ? 0 : pct / 100.0f,
         C(s_theme->accent), C(COL_TRACK), 0, 0);

    char num[8];
    if (pct >= 0) snprintf(num, sizeof num, "%d", pct); else strcpy(num, "--");
    uint16_t col = pct < 0 ? C(COL_OFF_VALUE) : hot(v.cpuTemp) ? C(COL_RED) : C(COL_WHITE);
    cv.text(font_big, (int)cx, (int)cy + 8, num, col, ALIGN_CENTER, 0, true);
    cv.text(font_sm, (int)cx, (int)cy + 19, "% LOAD", C(s_theme->accentBright), ALIGN_CENTER, 1);
    flush();
}

static void drawCpuTemp(const MonitorView &v) {
    char t[12];
    if (v.cpuTemp.ok) snprintf(t, sizeof t, "%d°C", (int)lroundf(v.cpuTemp.v)); else strcpy(t, "--");
    char key[16];
    snprintf(key, sizeof key, "%s|%d", t, hot(v.cpuTemp));
    if (!changed(RG_CPU_TEMP, key) || !beginRegion(L_CPU_TEMP)) return;
    uint16_t col = !v.cpuTemp.ok ? C(COL_OFF_VALUE) : hot(v.cpuTemp) ? C(COL_RED) : C(s_theme->lime);
    cv.text(font_temp, P_CPU_COL_X, 49, t, col, ALIGN_LEFT, 0, true);
    flush();
}

// value + dim unit, right-aligned at x
static void valueUnit(int x, int base, const char *val, const char *unit, bool ok) {
    int uw = cv.textWidth(font_sm, unit);
    cv.text(font_sm, x, base, unit, C(COL_DIM), ALIGN_RIGHT);
    cv.text(font_md, x - uw - 1, base, val, C(ok ? COL_VALUE : COL_OFF_VALUE), ALIGN_RIGHT, 0, true);
}

static void drawCpuRows(const MonitorView &v) {
    char clk[10], fan[10];
    fmtVal(clk, sizeof clk, v.cpuGHz, "%.2f");
    fmtVal(fan, sizeof fan, v.cpuFan, "%.0f");
    char key[32];
    snprintf(key, sizeof key, "%s|%s", clk, fan);
    if (!changed(RG_CPU_ROWS, key) || !beginRegion(L_CPU_ROWS)) return;
    const int b = P_CPU_ROW_Y0, dy = P_CPU_ROW_DY, r = P_CPU_COL_R;
    valueUnit(r, b,      clk, "GHz", v.cpuGHz.ok);
    valueUnit(r, b + dy, fan, "RPM", v.cpuFan.ok);
    flush();
}

static void drawCpuCores(const MonitorView &v) {
    const int n = v.coresOk && v.coreN ? v.coreN : 0;
    char key[80];
    int len = snprintf(key, sizeof key, "%d|", n);
    for (int i = 0; i < n && len < (int)sizeof key - 3; i++)
        len += snprintf(key + len, sizeof key - len, "%x", (int)lroundf(v.core[i] * 15 / 100));   // 0..15, one hex digit
    if (!changed(RG_CPU_CORES, key) || !beginRegion(L_CPU_CORES)) return;

    const int x0 = 17, span = 122, top = 104, hgt = 27;
    const int bars = n ? n : 16;                       // no data: empty tracks, so the strip keeps its shape
    for (int i = 0; i < bars; i++) {
        int xa = x0 + i * span / bars, xb = x0 + (i + 1) * span / bars - (bars > 8 ? 2 : 3);
        int w = xb - xa;
        if (w < 1) w = 1;
        cv.fillRect(xa, top, w, hgt, C(COL_SEG_OFF));
        if (!n) continue;
        float load = v.core[i];
        int fill = (int)lroundf(load * hgt / 100.0f);
        if (fill < 1) fill = 1;
        uint16_t col = load >= 90 ? C(COL_WARN) : C(s_theme->accent);
        cv.fillRect(xa, top + hgt - fill, w, fill, col);
        cv.fillRect(xa, top + hgt - fill, w, 1, shade565(col, 0.35f));   // bright cap, like the HTML glow
    }
    flush();
}

// ---- memory ---------------------------------------------------------------------------
static void drawRam(const MonitorView &v) {
    char used[24], pct[8];
    if (v.ramUsed.ok) {
        if (v.ramTotal.v >= 10) snprintf(used, sizeof used, "%.1f/%.0f GB", v.ramUsed.v, v.ramTotal.v);
        else snprintf(used, sizeof used, "%.1f/%.1f GB", v.ramUsed.v, v.ramTotal.v);
    } else strcpy(used, "--/-- GB");
    int segs = P_RAM_SEGS;
    int lit = v.ramPct.ok ? (int)lroundf(v.ramPct.v * segs / 100.0f) : 0;
    if (v.ramPct.ok) snprintf(pct, sizeof pct, "%d%%", (int)lroundf(v.ramPct.v)); else strcpy(pct, "--");
    char key[48];
    snprintf(key, sizeof key, "%s|%s|%d", used, pct, lit);
    if (!changed(RG_RAM, key) || !beginRegion(L_RAM_LIVE)) return;

    // one line: "MEMORY" (baked) ... used/total  pct, then the segment bar
    int pw = cv.text(font_md, 303, 21, pct, C(v.ramPct.ok ? s_theme->lime : COL_OFF_VALUE), ALIGN_RIGHT, 0, true);
    cv.text(font_md, 303 - pw - 6, 21, used, C(v.ramUsed.ok ? COL_WHITE : COL_OFF_VALUE), ALIGN_RIGHT, 0, true);
    for (int i = 0; i < segs; i++) {
        uint16_t col = i < lit ? C(s_theme->lime) : C(COL_SEG_OFF);
        cv.fillRect(159 + i * 4, 29, 2, 10, col);
        if (i < lit) cv.fillRect(159 + i * 4, 29, 2, 1, shade565(col, 0.3f));
    }
    flush();
}

// ---- GPU ------------------------------------------------------------------------------
// "GPU" (baked) / name ............ load %
// "VRAM" (baked) used/total GB ........ temp
// segmented load bar
static void drawGpu(const MonitorView &v) {
    char name[28], load[8], vram[24], temp[12];
    snprintf(name, sizeof name, "/ %s", v.gpuName[0] ? v.gpuName : "NO GPU DATA");
    int pct = v.gpuLoad.ok ? (int)lroundf(v.gpuLoad.v) : -1;
    if (pct >= 0) snprintf(load, sizeof load, "%d%%", pct); else strcpy(load, "--");
    if (v.vramUsed.ok) snprintf(vram, sizeof vram, "%.1f/%.0f GB", v.vramUsed.v, v.vramTotal.v);
    else strcpy(vram, "--/-- GB");
    if (v.gpuTemp.ok) snprintf(temp, sizeof temp, "%d°C", (int)lroundf(v.gpuTemp.v)); else strcpy(temp, "--");
    bool hotGpu = v.gpuTemp.ok && v.gpuTemp.v >= 85;
    const int segs = P_RAM_SEGS;
    int lit = pct > 0 ? (int)lroundf(pct * segs / 100.0f) : 0;
    if (pct > 0 && lit == 0) lit = 1;
    char key[80];
    snprintf(key, sizeof key, "%s|%s|%s|%s|%d|%d", name, load, vram, temp, lit, hotGpu);
    if (!changed(RG_GPU, key) || !beginRegion(L_GPU_LIVE)) return;

    int lw = cv.text(font_md, 303, 64, load, C(pct >= 0 ? s_theme->accent : COL_OFF_VALUE), ALIGN_RIGHT, 0, true);
    fitText(name, font_sm, 303 - lw - 6 - P_GPU_SUB_X);
    cv.text(font_sm, P_GPU_SUB_X, 64, name, C(COL_DIM), ALIGN_LEFT, 0);
    cv.text(font_md, P_GPU_SUB_X, 77, vram, C(v.vramUsed.ok ? COL_WHITE : COL_OFF_VALUE), ALIGN_LEFT, 0, true);
    uint16_t tc = !v.gpuTemp.ok ? C(COL_OFF_VALUE) : hotGpu ? C(COL_RED) : C(s_theme->lime);
    cv.text(font_md, 303, 77, temp, tc, ALIGN_RIGHT, 0, true);
    for (int i = 0; i < segs; i++) {
        uint16_t col = i < lit ? C(pct >= 90 ? COL_WARN : s_theme->accent) : C(COL_SEG_OFF);
        cv.fillRect(159 + i * 4, 81, 2, 6, col);
        if (i < lit) cv.fillRect(159 + i * 4, 81, 2, 1, shade565(col, 0.35f));
    }
    flush();
}

// ---- network --------------------------------------------------------------------------
// "84.2 Mbps", or "1.02 Gbps" once past 1000
static void rateText(const Val &v, char *num, size_t n, const char **unit) {
    *unit = "Mbps";
    if (!v.ok) { snprintf(num, n, "--"); return; }
    if (v.v >= 1000) { snprintf(num, n, "%.2f", v.v / 1000); *unit = "Gbps"; }
    else if (v.v >= 100) snprintf(num, n, "%.0f", v.v);
    else snprintf(num, n, "%.1f", v.v);
}

static void drawNetRates(const MonitorView &v) {
    char rx[12], tx[12];
    const char *ru, *tu;
    rateText(v.rxMbps, rx, sizeof rx, &ru);
    rateText(v.txMbps, tx, sizeof tx, &tu);
    char key[48];
    snprintf(key, sizeof key, "%s%s|%s%s", rx, ru, tx, tu);
    if (!changed(RG_NET_RATES, key) || !beginRegion(L_NET_RATES)) return;
    // on the title line, right after the baked "NET"
    const int base = 109, x0 = P_NET_SUB_X, x1 = x0 + 64;
    arrow(x0 + 3.5f, base - 7, true, C(s_theme->accent));
    int w = cv.text(font_md, x0 + 10, base, rx, C(v.rxMbps.ok ? s_theme->accent : COL_OFF_VALUE), ALIGN_LEFT, 0, true);
    cv.text(font_sm, x0 + 10 + w + 3, base, ru, C(COL_DIM));
    arrow(x1 + 3.5f, base - 7, false, C(s_theme->lime));
    w = cv.text(font_md, x1 + 10, base, tx, C(v.txMbps.ok ? s_theme->lime : COL_OFF_VALUE), ALIGN_LEFT, 0, true);
    cv.text(font_sm, x1 + 10 + w + 3, base, tu, C(COL_DIM));
    flush();
}

// Smallest "nice" full-scale value (Mbps) that holds the peak.
static float niceScale(float peak) {
    static const float steps[] = { 10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000 };
    for (float s : steps) if (peak <= s * 0.95f) return s;
    return 10000;
}

static void drawNetGraph(const MonitorView &v) {
    const History &rx = v.hist->rx, &tx = v.hist->tx;
    const int N = P_NET_GRAPH_N;
    int n = rx.count < N ? rx.count : N;
    float peak = fmaxf(rx.maxOf(N), tx.maxOf(N));
    float vmax = niceScale(peak);
    char key[40];
    snprintf(key, sizeof key, "%u|%d|%d", (unsigned)rx.pushes, (int)vmax, v.link == Link::Offline);
    if (!changed(RG_NET_GRAPH, key) || !beginRegion(L_NET_GRAPH)) return;

    const int gx = L_NET_GRAPH.x + 1, gw = L_NET_GRAPH.w - 3;      // drawable columns gx .. gx+gw
    const int top = L_NET_GRAPH.y + 1, bot = L_NET_GRAPH.y + L_NET_GRAPH.h - 2;
    const float gh = (float)(bot - top);
    cv.fillRect(gx, bot + 1, gw + 1, 1, C(COL_LINE));               // baseline
    for (int x = gx; x <= gx + gw; x += 4) cv.pixel(x, (top + bot) / 2, C(0x1B333C));   // dotted mid line
    char lab[12];
    if (vmax >= 1000) snprintf(lab, sizeof lab, "%.0fG", vmax / 1000); else snprintf(lab, sizeof lab, "%.0fM", vmax);
    cv.text(font_sm, gx + gw, top + 6, lab, C(0x3E525B), ALIGN_RIGHT);

    if (n >= 2) {
        float step = (float)gw / (N - 1);
        auto X = [&](int i) { return gx + gw - (n - 1 - i) * step; };
        auto Y = [&](const History &h, int i) {
            float f = h.at(h.count - n + i) / vmax;
            return bot - (f > 1 ? 1 : f) * gh;
        };
        // soft area under the RX line
        for (int i = 0; i + 1 < n; i++) {
            float xa = X(i), xb = X(i + 1), ya = Y(rx, i), yb = Y(rx, i + 1);
            for (int x = (int)ceilf(xa); x <= (int)xb; x++) {
                float f = xb > xa ? (x - xa) / (xb - xa) : 0;
                for (int y = (int)(ya + (yb - ya) * f) + 1; y <= bot; y++)
                    cv.blendPixel(x, y, C(s_theme->accent), 22);
            }
        }
        for (int i = 0; i + 1 < n; i++) cv.line(X(i), Y(tx, i), X(i + 1), Y(tx, i + 1), C(s_theme->lime), 230);
        for (int i = 0; i + 1 < n; i++) {
            cv.line(X(i), Y(rx, i), X(i + 1), Y(rx, i + 1), C(s_theme->accent));
            cv.line(X(i), Y(rx, i) - 0.5f, X(i + 1), Y(rx, i + 1) - 0.5f, C(s_theme->accent), 110);  // a touch thicker
        }
    }
    flush();
}

// ---- NVMe -----------------------------------------------------------------------------
static void drawDiskName(const MonitorView &v) {
    char t[40];
    if (v.diskN > 1) snprintf(t, sizeof t, "/ %d DRIVES", v.diskN);
    else snprintf(t, sizeof t, "/ %s", v.diskName[0] ? v.diskName : "STORAGE TELEMETRY");
    if (!changed(RG_DISK_NAME, t) || !beginRegion(L_DISK_NAME)) return;
    fitText(t, font_sm, L_DISK_NAME.w);
    cv.text(font_sm, L_DISK_NAME.x, 155, t, C(COL_DIM), ALIGN_LEFT, 0);
    flush();
}

// MB/s as a bare number for the "READ MB/s" / "WRITE MB/s" columns: "0", "420", "7012"
static void mbText(const Val &v, char *out, size_t n) {
    if (!v.ok) snprintf(out, n, "--");
    else if (v.v < 10 && v.v > 0) snprintf(out, n, "%.1f", v.v);
    else snprintf(out, n, "%.0f", v.v);
}

// One drive: name, segmented load bar + %, read, write, temperature.
static void drawDiskRow(const MonitorView &v, int i) {
    const Rect &R = i == 0 ? L_DISK_ROW0 : L_DISK_ROW1;
    const int rg = RG_DISK_ROW0 + i;
    const bool shown = i < v.diskN;
    const DiskView &d = v.disks[i];
    char name[24], pct[8], rd[10], wr[10], tp[10];
    snprintf(name, sizeof name, "%s", d.name[0] ? d.name : "");
    if (!name[0]) snprintf(name, sizeof name, "DRIVE %d", i + 1);
    int load = d.act.ok ? (int)lroundf(d.act.v) : -1;
    if (load >= 0) snprintf(pct, sizeof pct, "%d%%", load); else strcpy(pct, "--");
    mbText(d.r, rd, sizeof rd);
    mbText(d.w, wr, sizeof wr);
    if (d.temp.ok) snprintf(tp, sizeof tp, "%d\xc2\xb0", (int)lroundf(d.temp.v)); else strcpy(tp, "--");
    bool hotDisk = d.temp.ok && d.temp.v >= 70;
    const int segs = P_DISK_BAR_SEGS;
    int lit = load > 0 ? (int)lroundf(load * segs / 100.0f) : 0;
    if (load > 0 && lit == 0) lit = 1;                       // any activity shows at least one block
    char key[80];
    if (shown) snprintf(key, sizeof key, "%s|%s|%d|%s|%s|%s|%d", name, pct, lit, rd, wr, tp, hotDisk);
    else strcpy(key, "-");
    if (!changed(rg, key) || !beginRegion(R)) return;
    if (shown) {
        const int base = R.y + P_DISK_ROW_BASE;
        fitText(name, font_md, P_DISK_NAME_W);
        cv.text(font_md, P_DISK_NAME_X, base, name, C(d.name[0] ? COL_VALUE : COL_DIM), ALIGN_LEFT, 0);
        for (int s = 0; s < segs; s++) {
            uint16_t col = s < lit ? C(load >= 90 ? COL_WARN : s_theme->lime) : C(COL_SEG_OFF);
            cv.fillRect(P_DISK_BAR_X + s * 5, base - 9, 3, 10, col);
            if (s < lit) cv.fillRect(P_DISK_BAR_X + s * 5, base - 9, 3, 1, shade565(col, 0.3f));
        }
        cv.text(font_md, P_DISK_PCT_R, base, pct, C(load >= 0 ? COL_VALUE : COL_OFF_VALUE), ALIGN_RIGHT, 0, true);
        cv.text(font_val, P_DISK_READ_R, base, rd, C(d.r.ok ? COL_VALUE : COL_OFF_VALUE), ALIGN_RIGHT, 0, true);
        cv.text(font_val, P_DISK_WRITE_R, base, wr, C(d.w.ok ? COL_VALUE : COL_OFF_VALUE), ALIGN_RIGHT, 0, true);
        uint16_t tc = !d.temp.ok ? C(COL_OFF_VALUE) : hotDisk ? C(COL_RED) : C(s_theme->lime);
        cv.text(font_val, P_DISK_TEMP_R, base, tp, tc, ALIGN_RIGHT, 0, true);
    }
    flush();
}

static void invalidateAll() {
    memset(s_key, 0, sizeof s_key);
    for (auto &k : s_key) k[0] = 1;
}

// ---- offline banner -------------------------------------------------------------------
// Composed from the background (not the widgets under it), pushed after them. When the
// link comes back the background is restored and every region redraws.
static void drawBanner(bool show) {
    if (!show) {
        if (s_bannerOn) {
            s_bannerOn = false;
            beginRegion(L_BANNER);
            flush();
            invalidateAll();
        }
        return;
    }
    bool first = !s_bannerOn;
    s_bannerOn = true;
    if (!first && !s_bannerDirty) return;
    s_bannerDirty = false;
    beginRegion(L_BANNER);
    const Rect &r = L_BANNER;
    cv.blendRect(r.x, r.y, r.w, r.h, 0x0000, 225);
    uint16_t red = C(COL_RED);
    cv.frame(r.x, r.y, r.w, r.h, shade565(red, -0.35f));
    cv.fillRect(r.x, r.y, 3, r.h, red);
    int mid = r.x + r.w / 2 + 2;
    cv.text(font_ui, mid, r.y + 21, "OFFLINE", red, ALIGN_CENTER, 3);
    cv.text(font_md, mid, r.y + 36, "WAITING FOR AGENT", C(COL_WHITE), ALIGN_CENTER, 0);
    cv.text(font_sm, mid, r.y + 49, "python monitor_agent.py", C(s_theme->accentBright), ALIGN_CENTER, 0);
    cv.text(font_sm, mid, r.y + 59, "hold the screen for SETUP", C(COL_DIM), ALIGN_CENTER, 0);
    flush();
    s_bannerDirty = false;     // flush() of the banner itself is not "a region under it"
}

// ---- public ---------------------------------------------------------------------------
namespace monitor_ui {

void begin(PushFn push, const Theme &theme) {
    s_push = push;
    setTheme(theme);
}

void setTheme(const Theme &theme) {
    s_theme = &theme;
    s_bg = theme.background;
    redrawAll();
}

const Theme &theme() { return *s_theme; }

void redrawAll() {
    const int rows = (int)(sizeof(s_buf) / sizeof(s_buf[0])) / 320;
    for (int y = 0; y < 240; y += rows) {
        int h = y + rows > 240 ? 240 - y : rows;
        cv.begin(0, y, 320, h, s_bg);
        s_push(0, y, 320, h, cv.px);
    }
    s_bannerOn = false;
    invalidate();
}

void invalidate() { invalidateAll(); }

void render(const MonitorView &v, const char *demoLabel) {
    s_pushed = 0;
    bool offline = v.link == Link::Offline;
    if (!offline && s_bannerOn) drawBanner(false);      // link is back: restore art, repaint all

    drawCpuName(v);
    drawCpuRing(v);
    drawCpuTemp(v);
    drawCpuRows(v);
    drawCpuCores(v);
    drawRam(v);
    drawGpu(v);
    drawNetRates(v);
    drawNetGraph(v);
    drawDiskName(v);
    drawDiskRow(v, 0);
    drawDiskRow(v, 1);
    (void)demoLabel;                                    // no footer: demo mode shows in the settings page only
    if (offline) drawBanner(true);
}

int lastPushedRegions() { return s_pushed; }
Canvas &canvas() { return cv; }
PushFn pushFn() { return s_push; }

Zone hit(int x, int y) {
    auto in = [&](const Rect &r) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; };
    // no footer / SETUP button: settings open with a long press anywhere (main.cpp)
    if (in(L_CPU)) return Z_CPU;
    if (in(L_RAM)) return Z_RAM;
    if (in(L_GPU)) return Z_GPU;
    if (in(L_NET)) return Z_NET;
    if (in(L_DISK)) return Z_DISK;
    return Z_NONE;
}

}  // namespace monitor_ui

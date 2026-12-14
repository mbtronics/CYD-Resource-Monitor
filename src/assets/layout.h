// Screen geometry shared by the art (tools/gen_chrome.py) and the renderer - do not edit.
#pragma once

struct Rect { int x, y, w, h; };

static const Rect L_CPU = { 9, 8, 137, 128 };
static const Rect L_RAM = { 151, 8, 160, 38 };
static const Rect L_GPU = { 151, 51, 160, 40 };
static const Rect L_NET = { 151, 96, 160, 40 };
static const Rect L_DISK = { 9, 143, 302, 89 };
static const Rect L_CPU_NAME = { 39, 12, 103, 13 };
static const Rect L_CPU_RING = { 16, 32, 66, 66 };
static const Rect L_CPU_TEMP = { 82, 30, 60, 22 };
static const Rect L_CPU_ROWS = { 82, 56, 60, 46 };
static const Rect L_CPU_CORES = { 15, 103, 126, 29 };
static const Rect L_RAM_LIVE = { 155, 11, 152, 31 };
static const Rect L_GPU_LIVE = { 155, 54, 152, 34 };
static const Rect L_NET_RATES = { 181, 99, 126, 12 };
static const Rect L_NET_GRAPH = { 158, 113, 146, 19 };
static const Rect L_DISK_NAME = { 65, 146, 241, 12 };
static const Rect L_DISK_ROW0 = { 13, 175, 289, 25 };
static const Rect L_DISK_ROW1 = { 13, 203, 289, 25 };
static const Rect L_BANNER = { 50, 70, 220, 64 };

#define P_CPU_RING_CX 49
#define P_CPU_RING_CY 65
#define P_CPU_RING_R 31
#define P_CPU_RING_W 6
#define P_CPU_ROW_Y0 72
#define P_CPU_ROW_DY 16
#define P_CPU_COL_X 83
#define P_CPU_COL_R 142
#define P_NET_GRAPH_N 48
#define P_RAM_SEGS 36
#define P_DISK_NAME_X 17
#define P_DISK_NAME_W 76
#define P_DISK_BAR_X 98
#define P_DISK_BAR_SEGS 10
#define P_DISK_PCT_R 176
#define P_DISK_READ_R 222
#define P_DISK_WRITE_R 268
#define P_DISK_TEMP_R 302
#define P_DISK_ROW_BASE 17
#define P_NET_SUB_X 181
#define P_GPU_SUB_X 181

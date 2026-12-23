#include "du_icons.h"
/*
 * disk_utility_view.c
 * Disk Utility for darwinOS 26 Recovery — Pixel-Perfect SwiftUI Component Kit
 *
 * Fully faithful to macOS Tahoe 26 Recovery:
 * - Real darwinOS volumes & device tree
 * - SF Symbols directly from sfsymbols-svg-master
 * - Deep, smooth Apple squircle curvature (Window 26pt, Sheets 26pt, Cards 18pt, Buttons 9pt)
 * - Collapsible hierarchy tree in sidebar (chevrons hide/reveal descendants)
 * - Exact vertical text metric centering (no elevated baselines)
 * - Interactive First Aid, Partition pie chart, Erase modal, Volume add/remove, and Info
 */

#include "disk_utility_view.h"
#include "su_render.h"
#include <stdio.h>
#include <math.h>
#include <sys/mount.h>
#include <sys/ioctl.h>
#define __APPLE_API_UNSTABLE
#include <hfs/hfs_mount.h>
#undef __APPLE_API_UNSTABLE
#include <sys/disk.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <fts.h>
#include <stdlib.h>
#include <string.h>

/* --- Palette: Authentic macOS Dark Mode --- */
#define C_WINDOW       su_rgba(28, 28, 30, 255)
#define C_CARD         su_rgba(36, 36, 38, 255)
#define C_ACCENT       su_rgba(10, 132, 255, 255)
#define C_ACCENT_BG    su_rgba(10, 132, 255, 220)
#define C_TEXT         su_rgba(255, 255, 255, 245)
#define C_TEXT2        su_rgba(235, 235, 245, 150)
#define C_LABEL        su_rgba(235, 235, 245, 110)
#define C_BORDER       su_rgba(255, 255, 255, 28)
#define C_HAIR         su_rgba(255, 255, 255, 18)
#define C_BOX          su_rgba(44, 44, 46, 255)
#define C_GRID         su_rgba(38, 38, 40, 255)
#define C_VALUE        su_rgba(255, 255, 255, 230)
#define C_HEADER       su_rgba(235, 235, 245, 120)
#define C_GLASS        su_rgba(255, 255, 255, 20)
#define C_GLASS_EDGE   su_rgba(255, 255, 255, 32)
#define C_POPOVER      su_rgba(42, 42, 44, 250)

/* Format & Scheme Tables */
static const char *kFmtNames[DU_FMT_COUNT] = {
    "APFS",
    "APFS (Encrypted)",
    "APFS (Case-sensitive)",
    "APFS (Case-sensitive, Encrypted)",
    "Mac OS Extended (Journaled)",
    "Mac OS Extended (Case-sensitive, Journaled)",
    "ExFAT",
    "MS-DOS (FAT)"
};

static const char *kSchemeNames[DU_SCHEME_COUNT] = {
    "GUID Partition Map (GPT)",
    "Master Boot Record (MBR)",
    "Apple Partition Map (APM)"
};

const char *du_format_name(int i) {
    if (i < 0 || i >= DU_FMT_COUNT) return kFmtNames[0];
    return kFmtNames[i];
}

const char *du_scheme_name(int i) {
    if (i < 0 || i >= DU_SCHEME_COUNT) return kSchemeNames[0];
    return kSchemeNames[i];
}

/* --- Layout Geometry --- */
typedef struct {
    float w, h;
    /* Sidebar */
    float card_x, card_y, card_w, card_h, card_r;
    float row_x, row_w, row_h;
    int   row_vol_idx[DU_MAX_VOL];
    float row_y[DU_MAX_VOL];
    int   visible_rows;
    /* Titlebar & Toolbar */
    float tl_x, tl_cy, tl_pitch, tl_r;
    float band_h;
    float view_x, view_y, view_w, view_h;
    float title_tx;
    float bar_cx, bar_cy;
    float lab_top;
    /* Content Area */
    float cx0, cx1;
    float icon_x, icon_y, icon_w, icon_h;
    float title_x, title_top, sub_top;
    float chip_x, chip_y, chip_w, chip_h;
    float bar_x, bar_y, bar_w, bar_h;
    float leg_y, leg_v_y;
    float grid_x, grid_y, grid_w;
} DULayout;

static void compute_layout(DULayout *L, float w, float h, const DUState *s)
{
    memset(L, 0, sizeof(*L));
    L->w = w; L->h = h;

    L->card_x = 9.0f;
    L->card_y = 9.0f;
    L->card_w = 262.0f;
    L->card_h = h - 18.0f;
    L->card_r = 18.0f;  /* Amplified modern macOS Tahoe card squircle */

    L->band_h = 56.0f;
    L->tl_x = 20.0f; L->tl_cy = 22.0f; L->tl_pitch = 20.0f; L->tl_r = 6.0f;
    L->bar_cx = w - 28.0f; L->bar_cy = 28.0f;
    L->lab_top = 48.0f;

    L->cx0 = s->sidebar ? (L->card_x + L->card_w + 24.0f) : 28.0f;
    L->cx1 = w - 28.0f;

    L->view_x = s->sidebar ? L->cx0 : 96.0f;
    L->view_w = 46.0f; L->view_y = L->bar_cy - 16.0f; L->view_h = 32.0f;
    L->title_tx = L->view_x + L->view_w + 14.0f;

    L->row_x = L->card_x + 8.0f;
    L->row_w = L->card_w - 16.0f;
    L->row_h = 28.0f;

    /* Build visible rows based on view mode and expansion state */
    L->visible_rows = 0;
    float cur_y = 66.0f;
    int skip_depth = 999;

    for (int i = 0; i < s->count && L->visible_rows < DU_MAX_VOL; i++) {
        const DUVolume *v = &s->vol[i];
        
        if (s->view_mode == DU_VIEW_VOLUMES_ONLY) {
            if (v->type != DU_NODE_VOLUME && v->type != DU_NODE_EXTERNAL && v->type != DU_NODE_IMAGE) {
                continue;
            }
        }
        
        if (v->indent > skip_depth) {
            continue;
        }
        skip_depth = 999;

        L->row_vol_idx[L->visible_rows] = i;
        L->row_y[L->visible_rows] = cur_y;
        L->visible_rows++;
        cur_y += L->row_h + 3.0f;

        if (v->has_children && !v->expanded) {
            skip_depth = v->indent;
        }
    }

    /* Content Area */
    L->icon_x = L->cx0;
    L->icon_y = 78.0f;
    L->icon_w = 64.0f;
    L->icon_h = 64.0f;

    L->title_x = L->cx0 + 78.0f;
    L->title_top = 80.0f;
    L->sub_top = 112.0f;

    L->chip_w = 144.0f;
    L->chip_h = 54.0f;
    L->chip_x = L->cx1 - L->chip_w;
    L->chip_y = 78.0f;

    L->bar_x = L->cx0;
    L->bar_y = 156.0f;
    L->bar_w = L->cx1 - L->cx0;
    L->bar_h = 16.0f;

    L->leg_y = 186.0f;
    L->leg_v_y = 206.0f;

    L->grid_x = L->cx0;
    L->grid_y = 236.0f;
    L->grid_w = L->cx1 - L->cx0;
}

/* --- Window Chrome --- */
static void window_chrome(SUCanvas *c, float w, float h)
{
    /* Window frame: generous continuous curvature (26.0pt) */
    su_fill_rrect(c, 0.0f, 0.0f, w, h, 26.0f, C_WINDOW);
    su_stroke_rrect(c, 0.5f, 0.5f, w - 1.0f, h - 1.0f, 26.0f, 1.0f, su_rgba(255, 255, 255, 36));
}

static void glass_capsule(SUCanvas *c, float x, float y, float w, float h)
{
    float r = h * 0.5f;
    su_fill_rrect(c, x, y, w, h, r, C_GLASS);
    su_stroke_rrect(c, x, y, w, h, r, 1.0f, C_GLASS_EDGE);
}

static void traffic_lights(SUCanvas *c, float x, float cy, float pitch, float r)
{
    su_fill_circle(c, x, cy, r, su_rgba(255, 95, 87, 255));
    su_fill_circle(c, x + pitch, cy, r, su_rgba(254, 188, 46, 255));
    su_fill_circle(c, x + pitch * 2.0f, cy, r, su_rgba(40, 201, 64, 255));

    float d = r * 2.0f;
    su_stroke_rrect(c, x - r, cy - r, d, d, r, 1.0f, su_rgba(0, 0, 0, 40));
    su_stroke_rrect(c, x + pitch - r, cy - r, d, d, r, 1.0f, su_rgba(0, 0, 0, 40));
    su_stroke_rrect(c, x + pitch * 2.0f - r, cy - r, d, d, r, 1.0f, su_rgba(0, 0, 0, 40));
}

/* --- Toolbar --- */
typedef struct {
    const char *label;
    const char *symbol;
    float icon_h;
    float cap_w;
    float gap;
} ToolDef;

static const ToolDef TOOLS[] = {
    {"First Aid", "stethoscope",              17.0f, 44.0f, 16.0f},
    {"Partition", "chart.pie.fill",           16.0f, 44.0f, 16.0f},
    {"Erase",     "externaldrive.badge.xmark",15.0f, 44.0f, 16.0f},
    {"Restore",   "arrow.counterclockwise",    16.0f, 44.0f, 16.0f},
    {"Unmount",   "eject.fill",               16.0f, 44.0f, 16.0f},
    {"Info",      "info.circle",              16.5f, 36.0f,  0.0f},
};
#define TOOL_COUNT (int)(sizeof(TOOLS) / sizeof(TOOLS[0]))

static void draw_toolbar(SUCanvas *c, const DULayout *L, const DUState *s)
{

    /* View Button Capsule */
    glass_capsule(c, L->view_x, L->view_y, L->view_w, L->view_h);
    su_symbol_h(c, "sidebar.leading", L->view_x + 15.0f, L->bar_cy, 13.0f, C_TEXT);
    su_symbol_h(c, "chevron.up.chevron.down", L->view_x + 33.0f, L->bar_cy, 8.0f, C_TEXT2);
    su_text_center_mid(c, SU_SEM11, L->view_x + L->view_w * 0.5f, L->lab_top, "View", C_LABEL);

    /* Window Title */
    su_text_mid(c, SU_SEM15, L->title_tx, L->bar_cy - 1.0f, "Disk Utility", C_TEXT);

    /* Right Tools */
    float cx[TOOL_COUNT];
    float cur = L->bar_cx;
    for (int i = TOOL_COUNT - 1; i >= 0; i--) {
        cx[i] = cur - TOOLS[i].cap_w * 0.5f;
        cur = cx[i] - TOOLS[i].cap_w * 0.5f - TOOLS[i].gap;
    }

    /* Volume +/- Capsule */
    float pill_w = 72.0f;
    float pill_x = (cx[0] - TOOLS[0].cap_w * 0.5f) - 18.0f - pill_w;
    glass_capsule(c, pill_x, L->bar_cy - 16.0f, pill_w, 32.0f);
    su_symbol_h(c, "plus", pill_x + 19.0f, L->bar_cy, 12.0f, C_TEXT);
    su_symbol_h(c, "minus", pill_x + 53.0f, L->bar_cy, 12.0f, s->count > 1 ? C_TEXT : C_LABEL);
    su_fill_rect(c, pill_x + 36.0f, L->bar_cy - 8.0f, 1.0f, 16.0f, C_HAIR);
    su_text_center_mid(c, SU_SEM11, pill_x + pill_w * 0.5f, L->lab_top, "Volume", C_LABEL);

    /* Action Tools */
    for (int i = 0; i < TOOL_COUNT; i++) {
        const char *lbl = TOOLS[i].label;
        if (i == 4 && s->selected >= 0 && s->selected < s->count) {
            lbl = s->vol[s->selected].mounted ? "Unmount" : "Mount";
        }
        glass_capsule(c, cx[i] - 18.0f, L->bar_cy - 16.0f, 36.0f, 32.0f);
        su_symbol_h(c, TOOLS[i].symbol, cx[i], L->bar_cy, TOOLS[i].icon_h, C_TEXT);
        su_text_center_mid(c, SU_SEM11, cx[i], L->lab_top, lbl, C_LABEL);
    }
}

/* --- Sidebar --- */
static void draw_alpha_mask(SUCanvas *c, int ix, int iy, int w, int h, const uint8_t *mask, uint32_t argb)
{
    uint32_t sa = (argb >> 24) & 0xFF;
    uint32_t sr = (argb >> 16) & 0xFF;
    uint32_t sg = (argb >> 8) & 0xFF;
    uint32_t sb = argb & 0xFF;

    for (int r = 0; r < h; r++) {
        int py = iy + r;
        if (py < c->cy0 || py >= c->cy1) continue;
        for (int col = 0; col < w; col++) {
            int px = ix + col;
            if (px < c->cx0 || px >= c->cx1) continue;
            uint8_t m = mask[r * w + col];
            if (!m) continue;
            uint32_t fa = (sa * (uint32_t)m) / 255;
            if (!fa) continue;

            uint32_t *dst = &c->px[py * c->stride + px];
            uint32_t d = *dst;
            uint32_t da = (d >> 24) & 0xFF;
            uint32_t dr = (d >> 16) & 0xFF;
            uint32_t dg = (d >> 8) & 0xFF;
            uint32_t db = d & 0xFF;

            uint32_t inv = 255 - fa;
            uint32_t out_r = (sr * fa + dr * inv) / 255;
            uint32_t out_g = (sg * fa + dg * inv) / 255;
            uint32_t out_b = (sb * fa + db * inv) / 255;
            uint32_t out_a = fa + (da * inv) / 255;

            *dst = (out_a << 24) | (out_r << 16) | (out_g << 8) | out_b;
        }
    }
}

static void draw_sidebar(SUCanvas *c, const DULayout *L, const DUState *s)
{
    float r = L->card_r;
    su_fill_rrect(c, L->card_x, L->card_y, L->card_w, L->card_h, r, C_CARD);
    su_stroke_rrect(c, L->card_x, L->card_y, L->card_w, L->card_h, r, 1.0f, su_rgba(255, 255, 255, 20));

    su_text_mid(c, SU_SEM11, L->card_x + 14.0f, 44.0f, "Storage Devices", C_HEADER);

    for (int i = 0; i < L->visible_rows; i++) {
        int v_idx = L->row_vol_idx[i];
        const DUVolume *v = &s->vol[v_idx];
        float ry = L->row_y[i];
        int sel = (v_idx == s->selected);

        if (sel) {
            su_fill_rrect(c, L->row_x, ry, L->row_w, L->row_h, 8.0f, C_ACCENT_BG);
        }

        /* Disclosure Chevron (Authentic SF Symbols) */
        float ind_x = L->row_x + 6.0f + (float)v->indent * 14.0f;
        if (v->has_children) {
            const char *chev = v->expanded ? "chevron.down" : "chevron.right";
            su_symbol_h(c, chev, ind_x + 3.0f, ry + L->row_h * 0.5f, 7.5f, sel ? C_TEXT : C_TEXT2);
        }

        /* Node SF Symbol - Fixed uniform 16x16 icon box */
        float icon_cx = ind_x + 16.0f;
        float icon_cy = ry + L->row_h * 0.5f;

        const uint8_t *mask = g_du_icon_volume;
        int mw = DU_ICON_VOLUME_W, mh = DU_ICON_VOLUME_H;

        if (v->type == DU_NODE_DISK) {
            mask = g_du_icon_disk; mw = DU_ICON_DISK_W; mh = DU_ICON_DISK_H;
        } else if (v->type == DU_NODE_CONTAINER || v->type == DU_NODE_VOLGROUP) {
            mask = g_du_icon_container; mw = DU_ICON_CONTAINER_W; mh = DU_ICON_CONTAINER_H;
        } else if (v->type == DU_NODE_VOLUME) {
            mask = g_du_icon_volume; mw = DU_ICON_VOLUME_W; mh = DU_ICON_VOLUME_H;
        } else if (v->type == DU_NODE_EXTERNAL) {
            mask = g_du_icon_external; mw = DU_ICON_EXTERNAL_W; mh = DU_ICON_EXTERNAL_H;
        } else if (v->type == DU_NODE_IMAGE) {
            mask = g_du_icon_image; mw = DU_ICON_IMAGE_W; mh = DU_ICON_IMAGE_H;
        }

        uint32_t icon_col = sel ? su_rgba(255, 255, 255, 255) : (v->mounted ? C_TEXT : C_LABEL);
        int ix = (int)(icon_cx - (float)mw * 0.5f + 0.5f);
        int iy = (int)(icon_cy - (float)mh * 0.5f + 0.5f);
        draw_alpha_mask(c, ix, iy, mw, mh, mask, icon_col);

        /* Label - strictly fixed column starting after icon box */
        float txt_x = ind_x + 28.0f;
        float max_w = (L->row_x + L->row_w - (v->type == DU_NODE_EXTERNAL ? 28.0f : 10.0f)) - txt_x;
        uint32_t fg = sel ? su_rgba(255, 255, 255, 255) : (v->mounted ? C_TEXT : C_LABEL);
        su_text_clipped_mid(c, SU_MED13, txt_x, ry + L->row_h * 0.5f, max_w, v->name, fg);

        /* External Eject Icon */
        if (v->type == DU_NODE_EXTERNAL) {
            int ej_x = (int)(L->row_x + L->row_w - 20.0f);
            int ej_y = (int)(ry + L->row_h * 0.5f - (float)DU_ICON_EJECT_H * 0.5f + 0.5f);
            draw_alpha_mask(c, ej_x, ej_y, DU_ICON_EJECT_W, DU_ICON_EJECT_H, g_du_icon_eject,
                            sel ? su_rgba(255, 255, 255, 255) : C_TEXT2);
        }
    }
}

/* --- Content Pane --- */
static void capacity_chip(SUCanvas *c, float x, float y, float w, float h, const char *size_str, int shared)
{
    su_fill_rrect(c, x, y, w, h, 12.0f, C_BOX);
    su_stroke_rrect(c, x, y, w, h, 12.0f, 1.0f, C_BORDER);
    su_text_center_mid(c, SU_MED17, x + w * 0.5f, y + 18.0f, size_str, C_VALUE);
    char sub[40];
    if (shared > 1) snprintf(sub, sizeof sub, "SHARED BY %d VOLUMES", shared);
    else snprintf(sub, sizeof sub, "ONE VOLUME");
    su_text_center_mid(c, SU_SEM11, x + w * 0.5f, y + 38.0f, sub, C_LABEL);
}

static void capacity_bar(SUCanvas *c, float x, float y, float w, float h, float used_frac, float other_frac)
{
    if (used_frac < 0.0f) used_frac = 0.0f;
    if (used_frac > 1.0f) used_frac = 1.0f;
    if (other_frac < 0.0f) other_frac = 0.0f;
    if (used_frac + other_frac > 1.0f) other_frac = 1.0f - used_frac;

    su_fill_rrect(c, x, y, w, h, 8.0f, su_rgba(255, 255, 255, 12));
    su_stroke_rrect(c, x, y, w, h, 8.0f, 1.0f, su_rgba(255, 255, 255, 60));

    float inner_w = w - 2.0f;
    float used_w = inner_w * used_frac;
    float other_w = inner_w * other_frac;

    if (used_w >= 2.0f) {
        su_fill_rrect(c, x + 1.0f, y + 1.0f, used_w, h - 2.0f, 7.0f, su_rgba(10, 132, 255, 255));
    }
    if (other_w >= 2.0f) {
        su_fill_rrect(c, x + 1.0f + used_w, y + 1.0f, other_w, h - 2.0f, 7.0f, su_rgba(100, 100, 105, 255));
    }
}

static void legend_dot(SUCanvas *c, float x, float capTop, float valTop, const char *label, const char *value, uint32_t dot_color, int outline)
{
    float cy = capTop + 6.0f;
    if (outline) {
        su_fill_circle(c, x, cy, 4.5f, su_rgba(220, 220, 220, 255));
        su_fill_circle(c, x, cy, 3.0f, C_WINDOW);
    } else {
        su_fill_circle(c, x, cy, 4.5f, dot_color);
    }
    su_text_top(c, SU_SEM13, x + 12.0f, capTop, label, C_VALUE);
    su_text_top(c, SU_REG12, x + 12.0f, valTop, value, C_TEXT2);
}

typedef struct { const char *k, *v; } GridItem;

static void detail_grid(SUCanvas *c, float x, float y, float w, float h, const GridItem *left, const GridItem *right, int rows)
{
    float div = x + w * 0.5f;
    float pad = 14.0f;
    su_fill_rrect(c, x, y, w, h, 14.0f, C_GRID);
    su_stroke_rrect(c, x, y, w, h, 14.0f, 1.0f, C_BORDER);
    su_fill_rect(c, div, y + 8.0f, 1.0f, h - 16.0f, C_HAIR);

    float row_h = (h - 20.0f) / (float)rows;
    for (int i = 0; i < rows; i++) {
        float row_cy = y + 10.0f + ((float)i + 0.5f) * row_h;
        if (i > 0) {
            float sep_y = y + 10.0f + (float)i * row_h;
            su_fill_rect(c, x + 10.0f, sep_y, div - x - 20.0f, 1.0f, C_HAIR);
            su_fill_rect(c, div + 10.0f, sep_y, x + w - div - 20.0f, 1.0f, C_HAIR);
        }

        /* Left Column: label & safely clipped value (never overlaps label) */
        float lk_w = su_text_width(SU_SEM12, left[i].k);
        su_text_mid(c, SU_SEM12, x + pad, row_cy, left[i].k, C_LABEL);

        float lv_max_w = (div - pad - 12.0f) - (x + pad + lk_w);
        float lv_w = su_text_width(SU_SEM12, left[i].v);
        if (lv_w > lv_max_w) {
            su_text_clipped_mid(c, SU_SEM12, div - pad - lv_max_w, row_cy, lv_max_w, left[i].v, C_VALUE);
        } else {
            su_text_right_mid(c, SU_SEM12, div - pad, row_cy, left[i].v, C_VALUE);
        }

        /* Right Column: label & safely clipped value */
        float rk_w = su_text_width(SU_SEM12, right[i].k);
        su_text_mid(c, SU_SEM12, div + pad, row_cy, right[i].k, C_LABEL);

        float rv_max_w = (x + w - pad - 12.0f) - (div + pad + rk_w);
        float rv_w = su_text_width(SU_SEM12, right[i].v);
        if (rv_w > rv_max_w) {
            su_text_clipped_mid(c, SU_SEM12, x + w - pad - rv_max_w, row_cy, rv_max_w, right[i].v, C_VALUE);
        } else {
            su_text_right_mid(c, SU_SEM12, x + w - pad, row_cy, right[i].v, C_VALUE);
        }
    }
}

static void sheet_field(SUCanvas *c, float x, float y, float w, float h, const char *val, const char *sym, int focused, int caret)
{
    uint32_t edge = focused ? C_ACCENT : C_BORDER;
    su_fill_rrect(c, x, y, w, h, 8.0f, su_rgba(255, 255, 255, 14));
    su_stroke_rrect(c, x, y, w, h, 8.0f, focused ? 2.0f : 1.0f, edge);
    su_text_mid(c, SU_REG13, x + 10.0f, y + h * 0.5f, val, C_VALUE);
    if (focused && caret) {
        float tw = su_text_width(SU_REG13, val);
        su_fill_rect(c, x + 11.0f + tw, y + 5.0f, 1.5f, h - 10.0f, C_ACCENT);
    }
    if (sym) {
        su_symbol_h(c, sym, x + w - 14.0f, y + h * 0.5f, 9.0f, C_TEXT2);
    }
}

/* --- Sheet 1: Erase (Reference 2) --- */
static void render_erase_sheet(SUCanvas *c, const DULayout *L, const DUState *s)
{
    float w = 480.0f, h = 260.0f;
    float x = (L->w - w) * 0.5f, y = (L->h - h) * 0.5f;
    const DUVolume *v = &s->vol[s->selected];

    /* Amplified continuous corner rounding (26.0pt) */
    su_shadow_rrect(c, x, y, w, h, 26.0f, 28.0f, 8.0f, su_rgba(0, 0, 0, 220));
    su_fill_rrect(c, x, y, w, h, 26.0f, su_gray(48, 255));
    su_stroke_rrect(c, x, y, w, h, 26.0f, 1.0f, su_rgba(255, 255, 255, 40));

    su_symbol_rect(c, "apple_internal_disk", x + 24.0f, y + 24.0f, 48.0f, 52.0f, 0);

    char title[96];
    snprintf(title, sizeof title, "Erase \xe2\x80\x9c%s\xe2\x80\x9d?", v->name);
    su_text_top(c, SU_SEM15, x + 86.0f, y + 24.0f, title, C_TEXT);
    su_text_top(c, SU_REG12, x + 86.0f, y + 48.0f, "Erasing this volume will permanently erase all data stored on it.", C_TEXT2);
    su_text_top(c, SU_REG12, x + 86.0f, y + 64.0f, "You can\xe2\x80\x99t undo this action.", C_TEXT2);

    /* Form Rows */
    float fy = y + 104.0f;
    su_text_mid(c, SU_SEM13, x + 24.0f, fy + 14.0f, "Name:", C_LABEL);
    sheet_field(c, x + 86.0f, fy, w - 110.0f, 28.0f, s->edit_name[0] ? s->edit_name : "darwinOS", NULL, s->field == 0, s->caret);

    fy += 38.0f;
    su_text_mid(c, SU_SEM13, x + 24.0f, fy + 14.0f, "Format:", C_LABEL);
    sheet_field(c, x + 86.0f, fy, w - 110.0f, 28.0f, du_format_name(s->fmt), "chevron.up.chevron.down", s->field == 1, 0);

    /* Buttons: Amplified 9.0pt rounding and exact vertical centering */
    float by = y + h - 44.0f;
    float bw = 88.0f, bh = 28.0f;

    /* Cancel */
    su_fill_rrect(c, x + w - bw * 2.0f - 24.0f, by, bw, bh, 9.0f, su_rgba(255, 255, 255, 24));
    su_stroke_rrect(c, x + w - bw * 2.0f - 24.0f, by, bw, bh, 9.0f, 1.0f, C_GLASS_EDGE);
    su_text_center_mid(c, SU_REG13, x + w - bw * 1.5f - 24.0f, by + bh * 0.5f, "Cancel", C_TEXT);

    /* Erase */
    su_fill_rrect(c, x + w - bw - 14.0f, by, bw, bh, 9.0f, C_ACCENT);
    su_text_center_mid(c, SU_SEM13, x + w - bw * 0.5f - 14.0f, by + bh * 0.5f, "Erase", su_rgba(255, 255, 255, 255));
}

/* --- Sheet 2: First Aid (Reference 3) --- */
static void render_first_aid_sheet(SUCanvas *c, const DULayout *L, const DUState *s)
{
    float w = 440.0f, h = 220.0f;
    float x = (L->w - w) * 0.5f, y = (L->h - h) * 0.5f;
    const DUVolume *v = &s->vol[s->selected];

    /* Amplified continuous corner rounding (26.0pt) */
    su_shadow_rrect(c, x, y, w, h, 26.0f, 28.0f, 8.0f, su_rgba(0, 0, 0, 220));
    su_fill_rrect(c, x, y, w, h, 26.0f, su_gray(48, 255));
    su_stroke_rrect(c, x, y, w, h, 26.0f, 1.0f, su_rgba(255, 255, 255, 40));

    su_symbol_rect(c, "apple_internal_disk", x + 24.0f, y + 24.0f, 48.0f, 52.0f, 0);

    char title[96];
    snprintf(title, sizeof title, "Run First Aid on \xe2\x80\x9c%s\xe2\x80\x9d?", v->name);
    su_text_top(c, SU_SEM15, x + 86.0f, y + 24.0f, title, C_TEXT);
    su_text_top(c, SU_REG12, x + 86.0f, y + 50.0f, "First Aid will check the volume for errors.", C_TEXT2);
    su_text_top(c, SU_REG12, x + 86.0f, y + 68.0f, "It will then repair the volume if necessary.", C_TEXT2);

    float by = y + h - 44.0f;
    float bw = 88.0f, bh = 28.0f;

    /* Cancel */
    su_fill_rrect(c, x + w - bw * 2.0f - 24.0f, by, bw, bh, 9.0f, su_rgba(255, 255, 255, 24));
    su_stroke_rrect(c, x + w - bw * 2.0f - 24.0f, by, bw, bh, 9.0f, 1.0f, C_GLASS_EDGE);
    su_text_center_mid(c, SU_REG13, x + w - bw * 1.5f - 24.0f, by + bh * 0.5f, "Cancel", C_TEXT);

    /* Run */
    su_fill_rrect(c, x + w - bw - 14.0f, by, bw, bh, 9.0f, C_ACCENT);
    su_text_center_mid(c, SU_SEM13, x + w - bw * 0.5f - 14.0f, by + bh * 0.5f, "Run", su_rgba(255, 255, 255, 255));
}

/* --- Sheet 3: Partition with Pie Chart (Reference 6) --- */
static void render_partition_sheet(SUCanvas *c, const DULayout *L, const DUState *s)
{
    float w = 780.0f, h = 480.0f;
    float x = (L->w - w) * 0.5f, y = (L->h - h) * 0.5f;
    const DUVolume *v = &s->vol[s->selected];

    /* Amplified continuous corner rounding (26.0pt) */
    su_shadow_rrect(c, x, y, w, h, 26.0f, 32.0f, 10.0f, su_rgba(0, 0, 0, 240));
    su_fill_rrect(c, x, y, w, h, 26.0f, su_gray(46, 255));
    su_stroke_rrect(c, x, y, w, h, 26.0f, 1.0f, su_rgba(255, 255, 255, 45));

    su_symbol_rect(c, "apple_internal_disk", x + 24.0f, y + 20.0f, 44.0f, 48.0f, 0);

    char title[96];
    snprintf(title, sizeof title, "Partition device \xe2\x80\x9c%s\xe2\x80\x9d?", v->name);
    su_text_top(c, SU_SEM15, x + 80.0f, y + 20.0f, title, C_TEXT);
    su_text_top(c, SU_REG12, x + 80.0f, y + 42.0f, "Click add (+) to increase the number of partitions on the device. Click on each", C_TEXT2);
    su_text_top(c, SU_REG12, x + 80.0f, y + 58.0f, "partition to change name/format. Drag the resize control and click Apply.", C_TEXT2);

    su_fill_rect(c, x + 20.0f, y + 84.0f, w - 40.0f, 1.0f, C_HAIR);

    /* Pie Chart */
    float pc_cx = x + 190.0f, pc_cy = y + 240.0f, pc_r = 120.0f;
    float a = -1.57079632679f;
    float total = 0;
    for (int i = 0; i < s->slice_count; i++) total += s->slices[i].size_gb;
    if (total <= 0.0f) total = 1000.0f;

    for (int si = 0; si < s->slice_count; si++) {
        float frac = s->slices[si].size_gb / total;
        float sweep = frac * 6.28318530718f;
        uint32_t col = (si == s->selected_slice) ? su_rgba(10, 132, 255, 255) : s->slices[si].color;
        su_fill_pie_slice(c, pc_cx, pc_cy, 0.0f, pc_r, a, a + sweep, col);

        float mid = a + sweep * 0.5f;
        float lx = pc_cx + cosf(mid) * (pc_r * 0.58f);
        float ly = pc_cy + sinf(mid) * (pc_r * 0.58f);
        su_text_center_mid(c, SU_SEM11, lx, ly - 6.0f, s->slices[si].name, su_rgba(255, 255, 255, 255));
        char sz[32];
        snprintf(sz, sizeof sz, "%.0f GB", s->slices[si].size_gb);
        su_text_center_mid(c, SU_REG11, lx, ly + 8.0f, sz, su_rgba(255, 255, 255, 220));

        a += sweep;
    }
    su_stroke_rrect(c, pc_cx - pc_r, pc_cy - pc_r, pc_r * 2.0f, pc_r * 2.0f, pc_r, 1.5f, su_rgba(255, 255, 255, 80));

    /* Pie +/- Capsule */
    float pm_x = pc_cx - 36.0f, pm_y = pc_cy + pc_r + 18.0f;
    glass_capsule(c, pm_x, pm_y, 72.0f, 26.0f);
    su_symbol_h(c, "plus", pm_x + 18.0f, pm_y + 13.0f, 10.0f, C_TEXT);
    su_symbol_h(c, "minus", pm_x + 54.0f, pm_y + 13.0f, 10.0f, s->slice_count > 1 ? C_TEXT : C_LABEL);
    su_fill_rect(c, pm_x + 36.0f, pm_y + 4.0f, 1.0f, 18.0f, C_HAIR);

    /* Form Column */
    float ix = x + 380.0f;
    su_text_top(c, SU_SEM13, ix, y + 100.0f, "Device Information", C_TEXT);
    su_text_top(c, SU_SEM12, ix, y + 124.0f, "Device:", C_LABEL);
    su_text_top(c, SU_REG12, ix + 80.0f, y + 124.0f, v->name, C_VALUE);
    su_text_top(c, SU_SEM12, ix, y + 144.0f, "Scheme:", C_LABEL);
    su_text_top(c, SU_REG12, ix + 80.0f, y + 144.0f, "GUID Partition Map", C_VALUE);
    su_text_top(c, SU_SEM12, ix, y + 164.0f, "Size:", C_LABEL);
    char cap_str[32];
    snprintf(cap_str, sizeof cap_str, "%.0f GB", v->cap_gb);
    su_text_top(c, SU_REG12, ix + 80.0f, y + 164.0f, cap_str, C_VALUE);

    su_text_top(c, SU_SEM13, ix, y + 204.0f, "Partition Information", C_TEXT);
    su_text_mid(c, SU_SEM12, ix, y + 242.0f, "Name:", C_LABEL);
    sheet_field(c, ix + 80.0f, y + 228.0f, 240.0f, 28.0f, s->edit_name[0] ? s->edit_name : "darwinOS", NULL, s->field == 0, s->caret);

    su_text_mid(c, SU_SEM12, ix, y + 282.0f, "Format:", C_LABEL);
    sheet_field(c, ix + 80.0f, y + 268.0f, 240.0f, 28.0f, du_format_name(s->fmt), "chevron.up.chevron.down", s->field == 1, 0);

    su_text_mid(c, SU_SEM12, ix, y + 322.0f, "Size:", C_LABEL);
    sheet_field(c, ix + 80.0f, y + 308.0f, 150.0f, 28.0f, s->edit_size[0] ? s->edit_size : "24", NULL, s->field == 2, 0);
    glass_capsule(c, ix + 240.0f, y + 308.0f, 80.0f, 28.0f);
    su_text_center_mid(c, SU_REG12, ix + 276.0f, y + 322.0f, "GB", C_TEXT);
    su_symbol_h(c, "chevron.up.chevron.down", ix + 308.0f, y + 322.0f, 8.0f, C_TEXT2);

    su_text_top(c, SU_REG11, ix + 80.0f, y + 344.0f, "This partition will be created.", C_LABEL);

    /* Bottom Buttons */
    float by = y + h - 44.0f;
    float bw = 88.0f, bh = 28.0f;

    /* Help Circle */
    su_symbol_h(c, "questionmark.circle", x + 34.0f, by + bh * 0.5f, 18.0f, C_TEXT2);

    /* Revert */
    su_fill_rrect(c, x + 64.0f, by, bw, bh, 9.0f, su_rgba(255, 255, 255, 24));
    su_stroke_rrect(c, x + 64.0f, by, bw, bh, 9.0f, 1.0f, C_GLASS_EDGE);
    su_text_center_mid(c, SU_REG13, x + 64.0f + bw * 0.5f, by + bh * 0.5f, "Revert", C_TEXT);

    /* Cancel */
    su_fill_rrect(c, x + w - bw * 2.0f - 24.0f, by, bw, bh, 9.0f, su_rgba(255, 255, 255, 24));
    su_stroke_rrect(c, x + w - bw * 2.0f - 24.0f, by, bw, bh, 9.0f, 1.0f, C_GLASS_EDGE);
    su_text_center_mid(c, SU_REG13, x + w - bw * 1.5f - 24.0f, by + bh * 0.5f, "Cancel", C_TEXT);

    /* Apply */
    su_fill_rrect(c, x + w - bw - 14.0f, by, bw, bh, 9.0f, C_ACCENT);
    su_text_center_mid(c, SU_SEM13, x + w - bw * 0.5f - 14.0f, by + bh * 0.5f, "Apply", su_rgba(255, 255, 255, 255));
}

/* --- Sheet 4: Warning Alert (Reference 5) --- */
static void render_alert_sheet(SUCanvas *c, const DULayout *L, const DUState *s)
{
    float w = 380.0f, h = 230.0f;
    float x = (L->w - w) * 0.5f, y = (L->h - h) * 0.5f;

    /* Amplified continuous corner rounding (26.0pt) */
    su_shadow_rrect(c, x, y, w, h, 26.0f, 28.0f, 8.0f, su_rgba(0, 0, 0, 220));
    su_fill_rrect(c, x, y, w, h, 26.0f, su_gray(48, 255));
    su_stroke_rrect(c, x, y, w, h, 26.0f, 1.0f, su_rgba(255, 255, 255, 40));

    /* Triangle Warning Badge SF Symbol */
    float badge_cx = x + w * 0.5f, badge_cy = y + 44.0f;
    su_symbol_h(c, "exclamationmark.triangle.fill", badge_cx, badge_cy, 36.0f, su_rgba(255, 180, 0, 255));

    su_text_center_mid(c, SU_SEM13, x + w * 0.5f, y + 88.0f, s->alert_title[0] ? s->alert_title : "Could not mount volume.", C_TEXT);
    su_text_center_mid(c, SU_REG12, x + w * 0.5f, y + 114.0f, s->alert_msg[0] ? s->alert_msg : "(com.apple.DiskManagement error 53 249)", C_TEXT2);

    float by = y + h - 44.0f;
    float bw = 240.0f, bh = 28.0f;
    float bx = x + (w - bw) * 0.5f;
    su_fill_rrect(c, bx, by, bw, bh, 9.0f, C_ACCENT);
    su_text_center_mid(c, SU_SEM13, bx + bw * 0.5f, by + bh * 0.5f, "OK", su_rgba(255, 255, 255, 255));
}

/* --- View Popover Menu --- */
static void render_view_menu(SUCanvas *c, const DULayout *L, const DUState *s)
{
    float x = L->view_x;
    float y = L->view_y + L->view_h + 6.0f;
    float w = 180.0f;
    float ih = 26.0f;

    su_shadow_rrect(c, x, y, w, ih * 4.0f + 8.0f, 12.0f, 16.0f, 5.0f, su_rgba(0, 0, 0, 200));
    su_fill_rrect(c, x, y, w, ih * 4.0f + 8.0f, 12.0f, C_POPOVER);
    su_stroke_rrect(c, x, y, w, ih * 4.0f + 8.0f, 12.0f, 1.0f, su_rgba(255, 255, 255, 45));

    const char *items[] = {
        s->sidebar ? "Hide Sidebar" : "Show Sidebar",
        "Show Only Volumes",
        "Show All Devices",
        "Rescan Devices"
    };

    for (int i = 0; i < 4; i++) {
        float iy = y + 4.0f + i * ih;
        int check = 0;
        if (i == 1 && s->view_mode == DU_VIEW_VOLUMES_ONLY) check = 1;
        if (i == 2 && s->view_mode == DU_VIEW_ALL_DEVICES) check = 1;

        if (check) {
            su_text_mid(c, SU_SEM12, x + 12.0f, iy + ih * 0.5f, "\xe2\x9c\x93", C_TEXT);
        }
        su_text_mid(c, SU_REG13, x + 28.0f, iy + ih * 0.5f, items[i], C_TEXT);
    }
}

/* --- Main Renderer --- */
void du_render_state_buf(uint32_t *px, int w, int h, int stride, const DUState *s)
{
    SUCanvas canvas;
    SUCanvas *c = &canvas;
    su_canvas_bind(c, px, w, h, stride);

    DULayout L;
    compute_layout(&L, (float)w, (float)h, s);

    /* 1. Window squircle */
    window_chrome(c, L.w, L.h);

    /* 2. Sidebar */
    if (s->sidebar) {
        draw_sidebar(c, &L, s);
    }

    /* 3. Traffic Lights (ALWAYS ON TOP of window & sidebar card) */
    traffic_lights(c, L.tl_x, L.tl_cy, L.tl_pitch, L.tl_r);

    /* 4. Unified Toolbar */
    draw_toolbar(c, &L, s);

    /* 4. Content Area */
    if (s->selected >= 0 && s->selected < s->count) {
        const DUVolume *v = &s->vol[s->selected];

        /* Big Hardware Icon */
        su_symbol_rect(c, "apple_internal_disk", L.icon_x, L.icon_y, L.icon_w, L.icon_h, 0);

        /* Title & Subtitle - Clean authentic Tahoe typography */
        su_text_clipped_mid(c, SU_BOLD26, L.title_x, L.icon_y + 18.0f, (L.chip_x - 16.0f) - L.title_x, v->name, C_TEXT);

        char sub[128];
        snprintf(sub, sizeof sub, "%s", v->kind);
        su_text_clipped_mid(c, SU_MED13, L.title_x, L.icon_y + 46.0f, (L.chip_x - 16.0f) - L.title_x, sub, C_TEXT2);

        /* Capacity Chip */
        char cap_str[32];
        if (v->cap_gb >= 1000.0f) snprintf(cap_str, sizeof cap_str, "%.0f TB", v->cap_gb / 1000.0f);
        else if (v->cap_gb >= 1.0f) snprintf(cap_str, sizeof cap_str, "%.2f GB", v->cap_gb);
        else if (v->cap_gb > 0) snprintf(cap_str, sizeof cap_str, "%.0f MB", v->cap_gb * 1024.0f);
        else snprintf(cap_str, sizeof cap_str, "--");
        capacity_chip(c, L.chip_x, L.chip_y, L.chip_w, L.chip_h, cap_str, v->shared_vols);

        /* Usage is available only for mounted filesystems. */
        if (v->mounted) {
            float used_f = v->cap_gb > 0.0f ? (v->used_gb / v->cap_gb) : 0.0f;
            float other_f = v->cap_gb > 0.0f ? (v->other_gb / v->cap_gb) : 0.0f;
            capacity_bar(c, L.bar_x, L.bar_y, L.bar_w, L.bar_h, used_f, other_f);

            /* Legend - responsive 3-column distribution */
            char u_str[32], o_str[32], f_str[32];
            if (v->used_gb >= 1.0f) snprintf(u_str, sizeof u_str, "%.2f GB", v->used_gb);
            else snprintf(u_str, sizeof u_str, "%.1f MB", v->used_gb * 1024.0f);

            if (v->other_gb > 0.0f) snprintf(o_str, sizeof o_str, "%.1f MB", v->other_gb);
            else snprintf(o_str, sizeof o_str, "--");

            float free_gb = v->cap_gb - v->used_gb - v->other_gb;
            if (free_gb < 0.0f) free_gb = 0.0f;
            if (free_gb >= 1000.0f) snprintf(f_str, sizeof f_str, "%.2f TB", free_gb / 1000.0f);
            else snprintf(f_str, sizeof f_str, "%.2f GB", free_gb);

            float leg_step = L.bar_w / 3.0f;
            legend_dot(c, L.bar_x, L.leg_y, L.leg_v_y, "Used", u_str, su_rgba(10, 132, 255, 255), 0);
            legend_dot(c, L.bar_x + leg_step, L.leg_y, L.leg_v_y, "Other Volumes", o_str, su_rgba(100, 100, 105, 255), 0);
            legend_dot(c, L.bar_x + leg_step * 2.0f, L.leg_y, L.leg_v_y, "Free", f_str, 0, 1);
        }

        /* Detail Grid */
        char avail_str[64];
        if (v->mounted)
            snprintf(avail_str, sizeof avail_str, "%.1f MB", (v->cap_gb - v->used_gb) * 1024.0f);
        else
            snprintf(avail_str, sizeof avail_str, "--");

        GridItem left[4] = {
            {"Mount Point:", v->mount},
            {"Capacity:", cap_str},
            {"Available:", avail_str},
            {"Access:", v->mounted ? (v->read_only ? "Read Only" : "Read/Write") : "--"}
        };
        GridItem right[4] = {
            {"Type:", v->fs},
            {"Owners:", v->owners},
            {"Connection:", v->connection},
            {"Device:", v->device}
        };
        float gh = 136.0f;
        detail_grid(c, L.grid_x, L.grid_y, L.grid_w, gh, left, right, 4);

        if (s->status_str[0] && s->status_ttl > 0) {
            su_text_top(c, SU_MED12, L.cx0, L.grid_y + gh + 14.0f, s->status_str, C_TEXT2);
        }
    } else {
        su_text_top(c, SU_MED13, L.cx0, L.title_top, "No storage devices found", C_TEXT2);
    }

    /* 5. View Menu Popover */
    if (s->view_menu) {
        render_view_menu(c, &L, s);
    }

    /* 6. Modal Sheets */
    if (s->sheet != DU_SHEET_NONE) {
        su_fill_rrect(c, 0.0f, 0.0f, L.w, L.h, 26.0f, su_rgba(0, 0, 0, 115));
        if (s->sheet == DU_SHEET_ERASE) render_erase_sheet(c, &L, s);
        else if (s->sheet == DU_SHEET_FIRST_AID) render_first_aid_sheet(c, &L, s);
        else if (s->sheet == DU_SHEET_PARTITION) render_partition_sheet(c, &L, s);
        else if (s->sheet == DU_SHEET_ALERT) render_alert_sheet(c, &L, s);
    }
}

/* --- Hit Testing --- */
static int in_rect(float x, float y, float rx, float ry, float rw, float rh)
{
    return (x >= rx && x < rx + rw && y >= ry && y < ry + rh);
}

int du_hit_state(const DUState *s, int px, int py, int w, int h)
{
    DULayout L;
    compute_layout(&L, (float)w, (float)h, s);
    float fx = (float)px, fy = (float)py;

    /* Traffic Lights (Red Close, Yellow Minimize, Green Zoom) */
    float r2 = (L.tl_r + 4.0f) * (L.tl_r + 4.0f);
    float dy0 = fy - L.tl_cy;
    float dx0 = fx - L.tl_x;
    if (dx0 * dx0 + dy0 * dy0 <= r2) return DU_HIT_CLOSE;
    float dx1 = fx - (L.tl_x + L.tl_pitch);
    if (dx1 * dx1 + dy0 * dy0 <= r2) return DU_HIT_MINIMIZE;
    float dx2 = fx - (L.tl_x + L.tl_pitch * 2.0f);
    if (dx2 * dx2 + dy0 * dy0 <= r2) return DU_HIT_ZOOM;

    /* View Menu Popover open */
    if (s->view_menu) {
        float mx = L.view_x, my = L.view_y + L.view_h + 6.0f, mw = 180.0f, mh = 26.0f * 4.0f + 8.0f;
        if (in_rect(fx, fy, mx, my, mw, mh)) {
            float rel_y = fy - my - 4.0f;
            int idx = (int)(rel_y / 26.0f);
            if (idx == 0) return DU_HIT_VIEWMENU_SIDEBAR;
            if (idx == 1) return DU_HIT_VIEWMENU_VOLUMES;
            if (idx == 2) return DU_HIT_VIEWMENU_ALL;
            if (idx == 3) return DU_HIT_VIEWMENU_RESCAN;
        }
    }

    /* Modal Sheet Hit Testing */
    if (s->sheet != DU_SHEET_NONE) {
        if (s->sheet == DU_SHEET_ERASE) {
            float sw = 480.0f, sh = 260.0f;
            float sx = (L.w - sw) * 0.5f, sy = (L.h - sh) * 0.5f;
            float by = sy + sh - 44.0f, bw = 88.0f, bh = 28.0f;
            if (in_rect(fx, fy, sx + sw - bw * 2.0f - 24.0f, by, bw, bh)) return DU_HIT_SHEET_CANCEL;
            if (in_rect(fx, fy, sx + sw - bw - 14.0f, by, bw, bh)) return DU_HIT_SHEET_OK;
            if (in_rect(fx, fy, sx + 86.0f, sy + 104.0f, sw - 110.0f, 28.0f)) return DU_HIT_SHEET_FIELD_0;
            if (in_rect(fx, fy, sx + 86.0f, sy + 142.0f, sw - 110.0f, 28.0f)) return DU_HIT_SHEET_FIELD_1;
        } else if (s->sheet == DU_SHEET_FIRST_AID) {
            float sw = 440.0f, sh = 220.0f;
            float sx = (L.w - sw) * 0.5f, sy = (L.h - sh) * 0.5f;
            float by = sy + sh - 44.0f, bw = 88.0f, bh = 28.0f;
            if (in_rect(fx, fy, sx + sw - bw * 2.0f - 24.0f, by, bw, bh)) return DU_HIT_SHEET_CANCEL;
            if (in_rect(fx, fy, sx + sw - bw - 14.0f, by, bw, bh)) return DU_HIT_SHEET_OK;
        } else if (s->sheet == DU_SHEET_PARTITION) {
            float sw = 780.0f, sh = 480.0f;
            float sx = (L.w - sw) * 0.5f, sy = (L.h - sh) * 0.5f;
            float by = sy + sh - 44.0f, bw = 88.0f, bh = 28.0f;
            if (in_rect(fx, fy, sx + 64.0f, by, bw, bh)) return DU_HIT_SHEET_REVERT;
            if (in_rect(fx, fy, sx + sw - bw * 2.0f - 24.0f, by, bw, bh)) return DU_HIT_SHEET_CANCEL;
            if (in_rect(fx, fy, sx + sw - bw - 14.0f, by, bw, bh)) return DU_HIT_SHEET_OK;
            float ix = sx + 380.0f;
            if (in_rect(fx, fy, ix + 80.0f, sy + 228.0f, 240.0f, 28.0f)) return DU_HIT_SHEET_FIELD_0;
            if (in_rect(fx, fy, ix + 80.0f, sy + 268.0f, 240.0f, 28.0f)) return DU_HIT_SHEET_FIELD_1;
            if (in_rect(fx, fy, ix + 80.0f, sy + 308.0f, 150.0f, 28.0f)) return DU_HIT_SHEET_FIELD_2;
        } else if (s->sheet == DU_SHEET_ALERT) {
            float sw = 380.0f, sh = 230.0f;
            float sx = (L.w - sw) * 0.5f, sy = (L.h - sh) * 0.5f;
            float by = sy + sh - 44.0f, bw = 240.0f, bh = 28.0f;
            float bx = sx + (sw - bw) * 0.5f;
            if (in_rect(fx, fy, bx, by, bw, bh)) return DU_HIT_SHEET_OK;
        }
        return DU_HIT_NONE;
    }

    /* Sidebar Rows & Chevrons */
    if (s->sidebar && fx >= L.card_x && fx < L.card_x + L.card_w) {
        for (int i = 0; i < L.visible_rows; i++) {
            float ry = L.row_y[i];
            int v_idx = L.row_vol_idx[i];
            const DUVolume *v = &s->vol[v_idx];
            if (fy >= ry && fy < ry + L.row_h) {
                float ind_x = L.row_x + 8.0f + (float)v->indent * 14.0f;
                if (v->has_children && fx >= L.row_x && fx <= ind_x + 16.0f) {
                    return DU_HIT_CHEVRON_FIRST + v_idx;
                }
                return DU_HIT_ROW_FIRST + v_idx;
            }
        }
    }

    /* Toolbar Tools */
    float cx[TOOL_COUNT];
    float cur = L.bar_cx;
    for (int i = TOOL_COUNT - 1; i >= 0; i--) {
        cx[i] = cur - TOOLS[i].cap_w * 0.5f;
        cur = cx[i] - TOOLS[i].cap_w * 0.5f - TOOLS[i].gap;
    }
    for (int i = 0; i < TOOL_COUNT; i++) {
        if (in_rect(fx, fy, cx[i] - 18.0f, L.bar_cy - 16.0f, 36.0f, 32.0f)) {
            return DU_HIT_TOOL_FIRST + i;
        }
    }

    /* View Button */
    if (in_rect(fx, fy, L.view_x, L.view_y, L.view_w, L.view_h)) return DU_HIT_VIEW;

    /* Volume +/- */
    float pill_w = 72.0f;
    float pill_x = (cx[0] - TOOLS[0].cap_w * 0.5f) - 18.0f - pill_w;
    if (in_rect(fx, fy, pill_x, L.bar_cy - 16.0f, 36.0f, 32.0f)) return DU_HIT_PM_PLUS;
    if (in_rect(fx, fy, pill_x + 36.0f, L.bar_cy - 16.0f, 36.0f, 32.0f)) return DU_HIT_PM_MINUS;

    /* Titlebar Drag */
    if (fy < 56.0f) return DU_HIT_TITLEBAR;

    return DU_HIT_NONE;
}

static void du_toggle_mount(DUState *s)
{
    char device[sizeof s->vol[0].device];
    snprintf(device, sizeof device, "%s", s->vol[s->selected].device);
    du_refresh_storage(s);
    if (s->selected < 0 || strcmp(s->vol[s->selected].device, device) != 0)
        return;

    const DUVolume *v = &s->vol[s->selected];
    char target[64];
    snprintf(target, sizeof target, "/Volumes/%s", device);
    const char *error = NULL;
    int was_mounted = v->mounted;
    if (was_mounted && strcmp(v->mount, "/") == 0) {
        error = "The Recovery volume cannot be unmounted.";
    } else if (was_mounted) {
        if (unmount(v->mount, 0) < 0)
            error = strerror(errno);
        else if (strcmp(v->mount, target) == 0)
            rmdir(target);
    } else if (v->type != DU_NODE_VOLUME || !v->is_hfs) {
        error = "Select a partition with an HFS+ filesystem.";
    } else if (mkdir("/Volumes", 0755) < 0 && errno != EEXIST) {
        error = strerror(errno);
    } else if (mkdir(target, 0755) < 0) {
        error = strerror(errno);
    } else {
        char source[40];
        snprintf(source, sizeof source, "/dev/%s", device);
        struct hfs_mount_args args = { .fspec = source, .hfs_uid = (uid_t)-1,
            .hfs_gid = (gid_t)-1, .hfs_mask = (mode_t)-1, .hfs_encoding = (uint32_t)-1 };
        if (mount("hfs", target, MNT_RDONLY, &args) < 0) {
            error = strerror(errno);
            rmdir(target);
        }
    }

    if (error) {
        snprintf(s->status_str, sizeof s->status_str, "%s", error);
    } else {
        du_refresh_storage(s);
        snprintf(s->status_str, sizeof s->status_str, "%s %s.", device,
                 was_mounted ? "unmounted" : "mounted read-only");
    }
    s->status_ttl = DU_STATUS_TTL;
}

/* --- Click Event Handling --- */
int du_click_state(DUState *s, int x, int y, int w, int h)
{
    int hit = du_hit_state(s, x, y, w, h);
    if (hit == DU_HIT_NONE) {
        if (s->view_menu) s->view_menu = 0;
        return DU_ACT_NONE;
    }

    if (hit == DU_HIT_CLOSE || hit == DU_HIT_MINIMIZE) return DU_ACT_CLOSE;
    if (hit == DU_HIT_ZOOM) return DU_ACT_ZOOM;
    if (hit == DU_HIT_TITLEBAR) return DU_ACT_DRAG;

    /* Disclosure Chevron clicked: toggle expansion */
    if (hit >= DU_HIT_CHEVRON_FIRST && hit <= DU_HIT_CHEVRON_LAST) {
        int idx = hit - DU_HIT_CHEVRON_FIRST;
        if (idx >= 0 && idx < s->count) {
            s->vol[idx].expanded = !s->vol[idx].expanded;
        }
        return DU_ACT_NONE;
    }

    /* Sidebar Row clicked: select volume */
    if (hit >= DU_HIT_ROW_FIRST && hit <= DU_HIT_ROW_LAST) {
        int idx = hit - DU_HIT_ROW_FIRST;
        if (idx >= 0 && idx < s->count) {
            s->selected = idx;
        }
        return DU_ACT_NONE;
    }

    if (hit == DU_HIT_VIEW) {
        s->view_menu = !s->view_menu;
        return DU_ACT_NONE;
    }
    if (hit == DU_HIT_VIEWMENU_SIDEBAR) {
        s->sidebar = !s->sidebar;
        s->view_menu = 0;
        return DU_ACT_NONE;
    }
    if (hit == DU_HIT_VIEWMENU_ALL) {
        s->view_mode = DU_VIEW_ALL_DEVICES;
        s->view_menu = 0;
        return DU_ACT_NONE;
    }
    if (hit == DU_HIT_VIEWMENU_VOLUMES) {
        s->view_mode = DU_VIEW_VOLUMES_ONLY;
        s->view_menu = 0;
        return DU_ACT_NONE;
    }

    if (hit == DU_HIT_VIEWMENU_RESCAN) {
        du_refresh_storage(s);
        s->view_menu = 0;
        return DU_ACT_NONE;
    }

    if (hit == DU_HIT_TOOL_MOUNT && s->selected >= 0 && s->selected < s->count) {
        du_toggle_mount(s);
    } else if (hit >= DU_HIT_TOOL_FA && hit <= DU_HIT_TOOL_RESTORE) {
        snprintf(s->alert_title, sizeof s->alert_title, "%s", TOOLS[hit - DU_HIT_TOOL_FIRST].label);
        snprintf(s->alert_msg, sizeof s->alert_msg, "This operation is unavailable in Recovery.");
        s->sheet = DU_SHEET_ALERT;
    } else if (hit == DU_HIT_TOOL_INFO) {
        s->info = !s->info;
    } else if (hit == DU_HIT_SHEET_OK || hit == DU_HIT_SHEET_CANCEL) {
        s->sheet = DU_SHEET_NONE;
    }

    return DU_ACT_NONE;
}

int du_sheet_key(DUState *s, char ch)
{
    if (s->sheet == DU_SHEET_NONE) return 0;
    char *buf = (s->field == 0) ? s->edit_name : s->edit_size;
    size_t len = strlen(buf);
    if (ch == 8 || ch == 127) {
        if (len > 0) buf[len - 1] = 0;
        return 1;
    }
    if (ch >= 32 && ch <= 126 && len < 60) {
        buf[len] = ch;
        buf[len + 1] = 0;
        return 1;
    }
    return 0;
}

int du_key_state(DUState *s, int key)
{
    if (s->sheet == DU_SHEET_ALERT && (key == 27 || key == '\n')) {
        s->sheet = DU_SHEET_NONE;
        return 1;
    }
    return du_sheet_key(s, (char)key);
}

int du_tick(DUState *s)
{
    int expired = s->status_ttl > 0 && --s->status_ttl == 0;
    s->caret_ticks++;
    if (s->caret_ticks >= DU_CARET_TICKS) {
        s->caret = !s->caret;
        s->caret_ticks = 0;
    }
    return expired;
}

static int
read_disk_name(const char *name, unsigned long *disk, unsigned long *slice)
{
    char *end;
    if (strncmp(name, "disk", 4) != 0 || name[4] < '0' || name[4] > '9')
        return 0;
    *disk = strtoul(name + 4, &end, 10);
    *slice = 0;
    if (*end == 's' && end[1] >= '0' && end[1] <= '9')
        *slice = strtoul(end + 1, &end, 10);
    return *end == '\0';
}

static int
compare_devices(const void *left, const void *right)
{
    const DUVolume *a = left, *b = right;
    unsigned long ad, as, bd, bs;
    read_disk_name(a->device, &ad, &as);
    read_disk_name(b->device, &bd, &bs);
    if (ad != bd)
        return ad < bd ? -1 : 1;
    return as < bs ? -1 : as != bs;
}

static void
probe_disk(DUVolume *v)
{
    char path[40];
    snprintf(path, sizeof path, "/dev/r%s", v->device);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return;

    uint32_t block_size;
    uint64_t blocks;
    if (ioctl(fd, DKIOCGETBLOCKSIZE, &block_size) == 0) {
        if (ioctl(fd, DKIOCGETBLOCKCOUNT, &blocks) == 0)
            v->cap_gb = (double)blocks * block_size / (1024.0 * 1024.0 * 1024.0);
        uint8_t header[4096];
        if (v->type == DU_NODE_VOLUME && block_size >= 512 && block_size <= sizeof header &&
            pread(fd, header, block_size, 1024 / block_size * block_size) == block_size) {
            size_t offset = 1024 % block_size;
            if (header[offset] == 'H' && (header[offset + 1] == '+' || header[offset + 1] == 'X')) {
                v->is_hfs = 1;
                snprintf(v->fs, sizeof v->fs, "HFS+");
            }
        }
    }
    close(fd);
}

void du_refresh_storage(DUState *s)
{
    char selection[sizeof s->vol[0].device] = "";
    if (s->selected >= 0 && s->selected < s->count)
        snprintf(selection, sizeof selection, "%s", s->vol[s->selected].device);
    s->count = 0;
    s->selected = -1;

    char dev_path[] = "/dev";
    char *paths[] = {dev_path, NULL};
    FTS *dev = fts_open(paths, FTS_PHYSICAL | FTS_NOCHDIR, NULL);
    if (dev == NULL)
        return;

    FTSENT *entry = fts_read(dev) ? fts_children(dev, 0) : NULL;
    for (; s->count < DU_MAX_VOL && entry; entry = entry->fts_link) {
        unsigned long disk, slice;
        if (entry->fts_statp == NULL || !S_ISBLK(entry->fts_statp->st_mode) ||
            entry->fts_namelen >= sizeof s->vol[0].device ||
            !read_disk_name(entry->fts_name, &disk, &slice))
            continue;
        DUVolume *v = &s->vol[s->count++];
        memset(v, 0, sizeof *v);
        v->type = slice == 0 ? DU_NODE_DISK : DU_NODE_VOLUME;
        v->expanded = 1;
        snprintf(v->device, sizeof v->device, "%s", entry->fts_name);
        snprintf(v->name, sizeof v->name, "%s", entry->fts_name);
        snprintf(v->kind, sizeof v->kind, "%s", slice ? "Partition" : "Whole Disk");
        snprintf(v->fs, sizeof v->fs, "--");
        snprintf(v->owners, sizeof v->owners, "--");
        snprintf(v->connection, sizeof v->connection, "--");
        snprintf(v->mount, sizeof v->mount, "Not Mounted");
        probe_disk(v);
    }
    fts_close(dev);
    qsort(s->vol, s->count, sizeof s->vol[0], compare_devices);

    struct statfs *mounts;
    int nmounts = getmntinfo(&mounts, MNT_NOWAIT);
    int parent = -1, root = -1;
    unsigned long parent_disk = 0;
    for (int i = 0; i < s->count; i++) {
        DUVolume *v = &s->vol[i];
        unsigned long disk, slice;
        read_disk_name(v->device, &disk, &slice);
        if (slice == 0) {
            parent = i;
            parent_disk = disk;
        } else if (parent >= 0 && disk == parent_disk) {
            v->indent = 1;
            s->vol[parent].has_children = 1;
        }
        char path[40];
        struct stat device;
        snprintf(path, sizeof path, "/dev/%s", v->device);
        int has_device = stat(path, &device) == 0 && S_ISBLK(device.st_mode);
        for (int j = 0; j < nmounts; j++) {
            const struct statfs *m = &mounts[j];
            const char *from = m->f_mntfromname;
            if (strncmp(from, "/dev/", 5) == 0)
                from += 5;
            /* HFS sets the first fsid word to the block device number.
               The kernel's root mount may have no source path. */
            int same_hfs_device = has_device && strcmp(m->f_fstypename, "hfs") == 0 &&
                (dev_t)m->f_fsid.val[0] == device.st_rdev;
            if (strcmp(from, v->device) != 0 && !same_hfs_device)
                continue;
            v->mounted = 1;
            v->read_only = (m->f_flags & MNT_RDONLY) != 0;
            snprintf(v->fs, sizeof v->fs, "%s", m->f_fstypename);
            v->is_hfs = strcmp(m->f_fstypename, "hfs") == 0;
            snprintf(v->mount, sizeof v->mount, "%s", m->f_mntonname);
            double gib_per_block = m->f_bsize / (1024.0 * 1024.0 * 1024.0);
            v->cap_gb = m->f_blocks * gib_per_block;
            v->used_gb = (m->f_blocks - m->f_bfree) * gib_per_block;
            if (strcmp(m->f_mntonname, "/") == 0) {
                root = i;
                snprintf(v->name, sizeof v->name, "Recovery (%s)", v->device);
            }
            break;
        }
        if (strcmp(v->device, selection) == 0)
            s->selected = i;
    }
    if (s->selected < 0 && s->count > 0)
        s->selected = root < 0 ? 0 : root;
}

void du_state_init(DUState *s)
{
    memset(s, 0, sizeof *s);
    s->sidebar = 1;
    s->view_mode = DU_VIEW_ALL_DEVICES;
    du_refresh_storage(s);
}

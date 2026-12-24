// source/widgets/ui_menubar.c
// Menu bar widget for the Sinter UI library
// https://github.com/is-nobody/sinter-ui
// MIT license

#include "ui_widgets.h"
#include "ui_menu.h"
#include "ui_core.h"
#include "ui_render.h"
#include "ui_text.h"
#include "ui_table.h"
#include "ui_layer.h"
#include <stdlib.h>
#include <string.h>

// one top-level menu in the bar
typedef struct {
    char*       label;                        // heap-owned caption
    char*       key;                          // heap-owned script key
    UiMenuItem* items;                        // heap-owned row array
    int         item_count;                   // live rows
    int         item_cap;                     // allocated capacity
} UiMenuTop;

// sentinel for open_menu / hover_menu
#define MENU_NONE      (-1)                   // nothing open or hovered
#define MENU_OVERFLOW  (-2)                   // the "..." chip is open or hovered

// motion for menubar
#define POP_IN_SEC     0.24f                  // from 95% size, 10px up, transparent
#define POP_OUT_SEC    0.17f                  // to 97% size, 6px up, transparent
#define CHIP_FADE_SEC  0.20f                  // label highlight
#define CHIP_PRESS_SEC 0.15f                  // label press dip to 90%
#define CHIP_SLOTS     33                     // 32 menus plus the "..." chip
#define PANEL_SLOTS    8                      // dropdown plus submenu depth

// one painted panel, kept as pixels so it can still animate after closing
typedef struct {
    uint32_t* img;                            // heap-owned w*h copy
    int       cap;                            // allocated pixels
    int       x, y, w, h;                     // resting place
    float     ox;                             // horizontal scale origin
    uint64_t  key;                            // which panel this is
    double    t0;                             // animation start
    float     a, ty, s;                       // transform last drawn
    float     a0, ty0, s0;                    // transform when closing began
    bool      live, settled;
} UiMenuPanel;

// full state of the menu bar
struct UiMenuBar {
    UiMenuTop* menus;                         // top-level entries
    int        menu_count;                    // live entries
    int        menu_cap;                      // allocated capacity

    int open_menu;                            // open top menu, MENU_NONE, or MENU_OVERFLOW
    int hover_menu;                           // hovered top menu, MENU_NONE, or MENU_OVERFLOW
    UiMenuPath path;                          // open submenu chain

    int mx, my, mw, mh;                       // top bar rect in window space
    int menu_x[32];                           // per-top x offset from mx
    int menu_w[32];                           // per-top measured width

    // overflow: top menus that no longer fit collapse behind a "..." chip
    UiMenuItem* overflow_items;               // one row per top menu; submenu borrowed
    int         overflow_x;                   // x offset of the chip, from mx
    int         overflow_w;                   // chip width
    bool        overflow_visible;             // true when at least one top menu is collapsed
    int         first_visible;                // number of top menus rendered inline

    UiTween     chip_hot[CHIP_SLOTS];         // label highlight strength
    UiTween     chip_press[CHIP_SLOTS];       // label press dip
    int         held;                         // label under a held button, or MENU_NONE
    UiMenuPanel panel[PANEL_SLOTS];           // open panels by depth
    UiMenuPanel ghost[PANEL_SLOTS];           // panels on their way out
};

// replace the context's menu bar with a new one built from descr
void ui_menubar_set(UiContext* ctx, Value descr) {
    ui_menubar_free(ctx);                                       // drop any previous bar
    if (!IS_TABLE(descr)) return;                               // no descriptor: done
    Table* t = AS_TABLE(descr);

    UiMenuBar* mb = (UiMenuBar*)calloc(1, sizeof(UiMenuBar));
    if (!mb) return;                                            // oom: leave the context empty
    mb->open_menu  = -1;                                        // no dropdown expanded
    mb->hover_menu = -1;                                        // nothing hovered
    mb->held       = MENU_NONE;                                 // nothing pressed
    menu_path_reset(&mb->path, 0);

    int n = t->array_part ? t->array_count : 0;
    for (int i = 0; i < n; i++) {
        if (mb->menu_count >= 32) break;                        // hard cap on top-level menus
        Value menu_v = t->array_part[i];
        if (IS_NONE(menu_v)) break;
        if (!IS_TABLE(menu_v)) continue;
        Table* mt = AS_TABLE(menu_v);

        if (mb->menu_count >= mb->menu_cap) {                   // grow the top-level array
            mb->menu_cap = mb->menu_cap ? mb->menu_cap * 2 : 8;
            mb->menus = (UiMenuTop*)realloc(mb->menus,
                            sizeof(UiMenuTop) * mb->menu_cap);
        }
        UiMenuTop* top = &mb->menus[mb->menu_count++];
        memset(top, 0, sizeof(*top));
        top->label = ui_table_get_str_dup(ctx, mt, "label");
        top->key   = ui_table_get_str_dup(ctx, mt, "key");

        Value items_v;
        Value k_items = ui_intern(ctx, "items");
        if (uival_table_get(mt, k_items, &items_v)) {
            if (IS_TABLE(items_v)) {
                Table* it = AS_TABLE(items_v);
                int m = it->array_part ? it->array_count : 0;
                for (int j = 0; j < m; j++) {
                    Value child = it->array_part[j];
                    if (IS_NONE(child)) break;
                    if (top->item_count >= top->item_cap) {
                        top->item_cap = top->item_cap ? top->item_cap * 2 : 4;
                        top->items = (UiMenuItem*)realloc(top->items,
                                        sizeof(UiMenuItem) * top->item_cap);
                    }
                    if (menu_item_parse(ctx, child, &top->items[top->item_count]))
                        top->item_count++;
                }
            }
            uival_value_decref(items_v);
        }
        uival_value_decref(k_items);
    }

    // overflow alias: one row per top menu, whose submenu borrows that menu's items array
    if (mb->menu_count > 0) {
        mb->overflow_items = (UiMenuItem*)calloc((size_t)mb->menu_count, sizeof(UiMenuItem));
        if (mb->overflow_items) {
            for (int i = 0; i < mb->menu_count; i++) {
                UiMenuItem* row = &mb->overflow_items[i];
                row->kind             = MI_ITEM;
                row->label            = mb->menus[i].label
                                      ? strdup(mb->menus[i].label)
                                      : NULL;
                row->key              = NULL;                   // the parent's key carries through
                row->shortcut         = NULL;                   // top-level menus carry no hint
                row->submenu          = mb->menus[i].items;     // borrowed
                row->submenu_count    = mb->menus[i].item_count;
                row->submenu_cap      = mb->menus[i].item_count;
                row->borrowed_submenu = true;
            }
        }
    }
    mb->first_visible    = mb->menu_count;                      // layout will tighten this
    mb->overflow_visible = false;

    ctx->menubar        = mb;                                   // publish the new bar
    ctx->geometry_dirty = true;                                 // tree area shrank
    ctx->redraw_needed  = true;                                 // schedule a repaint
    ctx->full_repaint   = true;                                 // no prior pixels for the bar
}

// release every owned allocation of one top-level menu
static void menutop_free(UiMenuTop* m) {
    free(m->label);
    free(m->key);
    menu_items_free(m->items, m->item_count);
    memset(m, 0, sizeof(*m));
}

// release the menu bar and null the context pointer
void ui_menubar_free(UiContext* ctx) {
    UiMenuBar* mb = ctx->menubar;
    if (!mb) return;                                            // nothing to free
    for (int i = 0; i < mb->menu_count; i++) menutop_free(&mb->menus[i]);
    free(mb->menus);
    for (int i = 0; i < PANEL_SLOTS; i++) {
        free(mb->panel[i].img);
        free(mb->ghost[i].img);
    }

    menu_items_free(mb->overflow_items, mb->menu_count);        // borrowed submenus are safe

    free(mb);
    ctx->menubar = NULL;                                        // clear the context slot
}

// height reserved for the bar; zero, the bar lives in the titlebar now
int ui_menubar_height(UiContext* ctx) {
    (void)ctx;
    return 0;
}

// total horizontal space the bar would like, for reserving room in the titlebar
int ui_menubar_preferred_width(UiContext* ctx) {
    UiMenuBar* mb = ctx->menubar;
    if (!mb || mb->menu_count == 0) return 0;
    int total = 0;
    for (int i = 0; i < mb->menu_count; i++) {
        int lw = menu_label_width(ctx, mb->menus[i].label);
        total += lw + UI_MENU_BAR_ITEM_PAD * 2;
        if (i > 0) total += UI_MENU_BAR_GAP;
    }
    return total;
}

// true while a dropdown is expanded
bool ui_menubar_has_open(UiContext* ctx) {
    return ctx->menubar && ctx->menubar->open_menu >= 0;
}

// rect of the top-bar label for index i, or the "..." chip when i < 0
bool ui_menubar_item_rect(UiContext* ctx, int i,
                          int* out_x, int* out_y, int* out_w, int* out_h) {
    UiMenuBar* mb = ctx->menubar;
    if (!mb) return false;                               // no bar installed
    if (i == MENU_OVERFLOW) {                            // the overflow chip
        if (!mb->overflow_visible) return false;
        *out_x = mb->mx + mb->overflow_x; *out_y = 0;
        *out_w = mb->overflow_w;          *out_h = UI_TITLEBAR_H;
        return true;
    }
    if (i < 0 || i >= mb->first_visible) return false;   // collapsed behind the chip
    *out_x = mb->mx + mb->menu_x[i]; *out_y = 0;
    *out_w = mb->menu_w[i];          *out_h = UI_TITLEBAR_H;
    return true;
}

// resolve the per-top x offsets, widths, and overflow state
static void layout_menubar(UiContext* ctx, UiMenuBar* mb) {
    int start_x = UI_MENU_BAR_PAD;                              // lead-in from the window edge
    if (start_x < 0) start_x = 0;

    // right edge of the space the bar may occupy, given the title's extent
    int avail_right = ctx->win_w - UI_MENU_BAR_PAD;
    if (ctx->title_end_x > 0 && ctx->title_end_x < avail_right)
        avail_right = ctx->title_end_x;
    int avail = avail_right - start_x;
    if (avail < 0) avail = 0;

    mb->mx = start_x;
    mb->my = 0;                                                 // inside the titlebar
    mb->mw = ctx->win_w - start_x;
    mb->mh = UI_TITLEBAR_H;

    // full width of every top label plus the gaps between them
    int total = 0;
    for (int i = 0; i < mb->menu_count; i++) {
        int lw = menu_label_width(ctx, mb->menus[i].label);
        total += lw + UI_MENU_BAR_ITEM_PAD * 2;
        if (i > 0) total += UI_MENU_BAR_GAP;
    }

    // will the whole strip fit?
    bool overflow_needed = (mb->menu_count > 1) && (total > avail);
    int ovw = 0;                                                // width of the "..." chip + its lead-in
    if (overflow_needed) {
        ovw = UI_MENU_BAR_GAP
            + menu_label_width(ctx, "...")
            + UI_MENU_BAR_ITEM_PAD * 2;
    }

    int cx   = start_x;                                         // running x cursor
    int used = 0;                                               // running accumulated width
    int fit  = 0;                                               // number of inline labels
    bool did_overflow = false;

    for (int i = 0; i < mb->menu_count; i++) {
        int lw  = menu_label_width(ctx, mb->menus[i].label);
        int iw  = lw + UI_MENU_BAR_ITEM_PAD * 2;
        int add = iw + (i > 0 ? UI_MENU_BAR_GAP : 0);
        // reserve room for the chip if any menu would still follow this one
        int reserve = (i + 1 < mb->menu_count) ? ovw : 0;
        if (used + add + reserve > avail) {
            did_overflow = true;
            break;
        }
        mb->menu_x[i] = cx - start_x;
        mb->menu_w[i] = iw;
        cx   += add;
        used += add;
        fit++;
    }

    mb->first_visible    = fit;
    mb->overflow_visible = did_overflow && (fit < mb->menu_count);

    if (mb->overflow_visible) {                                 // place the "..." chip
        cx += UI_MENU_BAR_GAP;
        mb->overflow_x = cx - start_x;
        mb->overflow_w = menu_label_width(ctx, "...") + UI_MENU_BAR_ITEM_PAD * 2;
    } else {
        mb->overflow_x = 0;
        mb->overflow_w = 0;
    }

    // if the previously-interacted menu fell into the collapsed range, close it
    if (mb->open_menu != MENU_NONE) {
        bool open_gone = (mb->open_menu == MENU_OVERFLOW && !mb->overflow_visible) ||
                         (mb->open_menu >= 0 && mb->open_menu >= mb->first_visible);
        if (open_gone) {
            mb->open_menu = MENU_NONE;
            menu_path_reset(&mb->path, 0);
        }
    }
    if (mb->hover_menu == MENU_OVERFLOW && !mb->overflow_visible)
        mb->hover_menu = MENU_NONE;
    else if (mb->hover_menu >= 0 && mb->hover_menu >= mb->first_visible)
        mb->hover_menu = MENU_NONE;
}

// measure a top-level dropdown; returns its height and fills its rect
static int measure_dropdown(UiContext* ctx, UiMenuBar* mb, int mi,
                            int* out_x, int* out_y, int* out_w) {
    *out_x = mb->mx + mb->menu_x[mi];
    *out_y = mb->my + mb->mh;                                   // directly under the label
    UiMenuItem* items = mb->menus[mi].items;
    int count = mb->menus[mi].item_count;
    int max_w = 0;
    int h = UI_MENU_DROP_PAD * 2;                               // top and bottom padding
    for (int i = 0; i < count; i++) {
        if (items[i].kind == MI_SEPARATOR) { h += UI_MENU_SEP_H; continue; }
        int w = menu_item_row_width(ctx, &items[i]);
        if (w > max_w) max_w = w;
        h += UI_MENU_ITEM_H;
    }
    *out_w = max_w + UI_MENU_ITEM_PAD * 2;
    if (*out_w < UI_MENU_DROP_W_MIN) *out_w = UI_MENU_DROP_W_MIN;

    // clamp to the window: shift left when the right edge would overflow
    if (*out_x + *out_w > ctx->win_w - 4)
        *out_x = ctx->win_w - 4 - *out_w;
    if (*out_x < 4) *out_x = 4;
    if (*out_y + h > ctx->win_h - 4) {
        *out_y = ctx->win_h - 4 - h;
        if (*out_y < 4) *out_y = 4;
    }
    return h;
}

// measure the overflow panel anchored to the "..." chip
static int measure_overflow_panel(UiContext* ctx, UiMenuBar* mb,
                                  int* out_x, int* out_y, int* out_w) {
    UiMenuItem* items = mb->overflow_items + mb->first_visible;
    int count = mb->menu_count - mb->first_visible;
    *out_x = mb->mx + mb->overflow_x;
    *out_y = mb->my + mb->mh;
    int max_w = 0;
    int h = UI_MENU_DROP_PAD * 2;
    for (int i = 0; i < count; i++) {
        if (items[i].kind == MI_SEPARATOR) { h += UI_MENU_SEP_H; continue; }
        int w = menu_item_row_width(ctx, &items[i]);
        if (w > max_w) max_w = w;
        h += UI_MENU_ITEM_H;
    }
    *out_w = max_w + UI_MENU_ITEM_PAD * 2;
    if (*out_w < UI_MENU_DROP_W_MIN) *out_w = UI_MENU_DROP_W_MIN;
    if (*out_x + *out_w > ctx->win_w - 4)
        *out_x = ctx->win_w - 4 - *out_w;
    if (*out_x < 4) *out_x = 4;
    if (*out_y + h > ctx->win_h - 4) {                          // clamp to the bottom
        *out_y = ctx->win_h - 4 - h;
        if (*out_y < 4) *out_y = 4;
    }
    return h;
}

// ease every label toward what the pointer is asking for
void ui_menubar_tick(UiContext* ctx, double now) {
    UiMenuBar* mb = ctx->menubar;
    if (!mb) return;
    bool moved = false;
    for (int c = 0; c < CHIP_SLOTS; c++) {
        int i = (c == CHIP_SLOTS - 1) ? MENU_OVERFLOW : c;
        bool hover = mb->hover_menu == i;
        moved |= ui_tween_step(&mb->chip_hot[c], hover || mb->open_menu == i,
                               CHIP_FADE_SEC, now);
        moved |= ui_tween_step(&mb->chip_press[c], mb->held == i,
                               CHIP_PRESS_SEC, now);
    }
    if (moved || ui_menubar_animating(ctx)) {
        ctx->redraw_needed = true;
        ctx->full_repaint  = true;
    }
}

bool ui_menubar_animating(UiContext* ctx) {
    UiMenuBar* mb = ctx->menubar;
    if (!mb) return false;
    for (int c = 0; c < CHIP_SLOTS; c++)
        if (mb->chip_hot[c].v != mb->chip_hot[c].to ||
            mb->chip_press[c].v != mb->chip_press[c].to) return true;
    for (int i = 0; i < PANEL_SLOTS; i++)
        if (mb->ghost[i].live || (mb->panel[i].live && !mb->panel[i].settled))
            return true;
    return false;
}

// open panels also need whole-window frames, including the one that closes them
bool ui_menubar_busy(UiContext* ctx) {
    UiMenuBar* mb = ctx->menubar;
    if (!mb) return false;
    for (int i = 0; i < PANEL_SLOTS; i++)
        if (mb->panel[i].live) return true;
    return ui_menubar_animating(ctx);
}

// label highlight: fades in and out, dips while pressed
static void draw_chip(UiMenuBar* mb, int slot, int x, int w) {
    float hot = mb->chip_hot[slot].v;
    float s = 1.0f - 0.10f * mb->chip_press[slot].v;
    ui_layer_draw(NULL, UI_C_MENU_HOVER_BG, x + 1, 5, w - 2, UI_TITLEBAR_H - 10,
                  UI_MENU_ITEM_RADIUS, x + w * 0.5f, UI_TITLEBAR_H * 0.5f, s, 0.0f, hot);
}

// send a panel out: it keeps its pixels and moves to a ghost slot
static void panel_close(UiMenuBar* mb, int depth, double now) {
    UiMenuPanel* p = &mb->panel[depth];
    if (!p->live) return;
    UiMenuPanel* g = &mb->ghost[0];
    for (int i = 0; i < PANEL_SLOTS; i++) {          // free slot, else the oldest
        if (!mb->ghost[i].live) { g = &mb->ghost[i]; break; }
        if (mb->ghost[i].t0 < g->t0) g = &mb->ghost[i];
    }
    UiMenuPanel spare = *g;
    *g = *p;                                         // swap buffers, no copy
    *p = spare;
    p->live = false;
    g->t0 = now;
    g->a0 = g->a; g->ty0 = g->ty; g->s0 = g->s;
}

static void draw_ghosts(UiContext* ctx, UiMenuBar* mb, double now) {
    for (int i = 0; i < PANEL_SLOTS; i++) {
        UiMenuPanel* g = &mb->ghost[i];
        if (!g->live) continue;
        float t = (float)((now - g->t0) / POP_OUT_SEC);
        if (t >= 1.0f || g->x + g->w > ctx->win_w || g->y + g->h > ctx->win_h) {
            g->live = false;                         // done, or stale after resize
            continue;
        }
        float e = t * t;                             // ease-in
        ui_layer_draw(g->img, 0, g->x, g->y, g->w, g->h, UI_MENU_DROP_RADIUS,
                      g->ox, (float)g->y, g->s0 + (0.97f - g->s0) * e,
                      g->ty0 + (-6.0f - g->ty0) * e, g->a0 * (1.0f - e));
    }
}

// paint one open panel, popping it in if it is new
static void draw_panel(UiContext* ctx, UiMenuBar* mb, int depth, uint64_t key,
                       UiMenuItem* items, int count, int x, int y, int w, int h,
                       bool leftward, int hover, int next_open) {
    double now = sinter_ui_monotonic_seconds();
    UiMenuPanel* p = &mb->panel[depth];
    if (p->live && p->key != key) panel_close(mb, depth, now);
    if (w <= 0 || h <= 0) return;
    if (w * h > p->cap) {
        uint32_t* img = (uint32_t*)realloc(p->img, (size_t)w * (size_t)h * 4);
        if (!img) {                                  // oom: draw without motion
            menu_draw_dropdown_panel(ctx, items, count, x, y, w, h, hover, next_open);
            return;
        }
        p->img = img;
        p->cap = w * h;
    }
    if (!p->live) { p->live = true; p->settled = false; p->t0 = now; p->key = key; }
    p->x = x; p->y = y; p->w = w; p->h = h;
    p->ox = (float)(leftward ? x + w : x);

    ui_painter_target_begin(p->img, w, h);
    ui_painter_fill_rect(0, 0, w, h, UI_C_MENU_DROP_BG);
    menu_draw_dropdown_panel(ctx, items, count, 0, 0, w, h, hover, next_open);
    ui_painter_target_end();

    float t = (float)((now - p->t0) / POP_IN_SEC);
    float e = ui_ease_out(t);
    p->a = e; p->ty = -10.0f * (1.0f - e); p->s = 0.95f + 0.05f * e;
    if (t >= 1.0f) {                                 // at rest: paint natively
        p->settled = true;
        menu_draw_dropdown_panel(ctx, items, count, x, y, w, h, hover, next_open);
    } else {
        ui_layer_draw(p->img, 0, x, y, w, h, UI_MENU_DROP_RADIUS,
                      p->ox, (float)y, p->s, p->ty, p->a);
    }
}

// the open dropdown and its submenu chain
static void draw_menus(UiContext* ctx, UiMenuBar* mb) {
    UiMenuItem* items = NULL;
    int count = 0, x = 0, y = 0, w = 0, h = 0, depth = 0;

    if (mb->open_menu == MENU_OVERFLOW && mb->overflow_visible) {
        h = measure_overflow_panel(ctx, mb, &x, &y, &w);
        items = mb->overflow_items + mb->first_visible;
        count = mb->menu_count - mb->first_visible;
    } else if (mb->open_menu >= 0 && mb->open_menu < mb->menu_count) {
        h = measure_dropdown(ctx, mb, mb->open_menu, &x, &y, &w);
        items = mb->menus[mb->open_menu].items;
        count = mb->menus[mb->open_menu].item_count;
    }

    // close what is no longer open before painting, so ghosts stay underneath
    double now = sinter_ui_monotonic_seconds();
    uint64_t key = (uint64_t)(mb->open_menu + 3);
    uint64_t k = key;
    UiMenuItem* it = items;
    int n = count, keep = 0;
    while (it && keep < PANEL_SLOTS) {
        if (mb->panel[keep].live && mb->panel[keep].key != k) break;
        int next = (keep < mb->path.len) ? mb->path.idx[keep] : -1;
        keep++;
        if (next < 0 || next >= n || it[next].submenu_count <= 0) break;
        k = k * 131 + (uint64_t)(next + 1);
        n = it[next].submenu_count;
        it = it[next].submenu;
    }
    for (int i = keep; i < PANEL_SLOTS; i++) panel_close(mb, i, now);
    draw_ghosts(ctx, mb, now);

    bool leftward = false;
    while (items && depth < PANEL_SLOTS) {
        int hover = menu_find_hover_item(ctx, items, count, x, y, w, h,
                                         ctx->input.x, ctx->input.y);
        int next = (depth < mb->path.len) ? mb->path.idx[depth] : -1;
        draw_panel(ctx, mb, depth, key, items, count, x, y, w, h, leftward, hover, next);
        if (next < 0 || next >= count || items[next].submenu_count <= 0) break;
        int sx, sy, sw;
        int sh = menu_measure_submenu(ctx, items, next, x, y, w, &sx, &sy, &sw);
        leftward = sx < x;
        key = key * 131 + (uint64_t)(next + 1);
        count = items[next].submenu_count;
        items = items[next].submenu;
        x = sx; y = sy; w = sw; h = sh;
        depth++;
    }
}

// paint the menu bar inside the titlebar and any open dropdowns below it
void ui_menubar_render(UiContext* ctx) {
    UiMenuBar* mb = ctx->menubar;
    if (!mb) return;                                            // nothing to draw

    layout_menubar(ctx, mb);                                    // refresh per-label rects

    // the titlebar already painted the black strip; just overlay the labels
    for (int i = 0; i < mb->first_visible; i++) {               // only labels that fit
        int x = mb->mx + mb->menu_x[i];
        int w = mb->menu_w[i];
        draw_chip(mb, i, x, w);

        const char* lbl = mb->menus[i].label ? mb->menus[i].label : "";
        int lw = menu_label_width(ctx, lbl);
        float tx   = x + (w - lw) * 0.5f;
        float base = (UI_TITLEBAR_H + UI_FS_BODY * 0.7f) * 0.5f;
        ui_draw_text_at(ctx, tx, base, lbl, (int)strlen(lbl), UI_FS_BODY,
                        UI_C_MENUBAR_FG);
    }

    if (mb->overflow_visible) {                                 // the "..." chip
        int x = mb->mx + mb->overflow_x;
        int w = mb->overflow_w;
        draw_chip(mb, CHIP_SLOTS - 1, x, w);
        const char* lbl = "...";
        int lw = menu_label_width(ctx, lbl);
        float tx   = x + (w - lw) * 0.5f;
        float base = (UI_TITLEBAR_H + UI_FS_BODY * 0.7f) * 0.5f;
        ui_draw_text_at(ctx, tx, base, lbl, 3, UI_FS_BODY, UI_C_MENUBAR_FG);
    }

    draw_menus(ctx, mb);
}

// damages the rects of the top-bar labels whose highlight moved
static void mb_hover_overlay(UiContext* ctx, int old_hover, int new_hover) {
    int x, y, w, h;
    if (old_hover != MENU_NONE && ui_menubar_item_rect(ctx, old_hover, &x, &y, &w, &h))
        ui_overlay_damage_add(ctx, x, y, w, h);          // highlight left the old label
    if (new_hover != MENU_NONE && new_hover != old_hover &&
        ui_menubar_item_rect(ctx, new_hover, &x, &y, &w, &h))
        ui_overlay_damage_add(ctx, x, y, w, h);          // highlight entered the new label
}

// handle a pointer move; returns true when the bar or an open dropdown absorbed it
bool ui_menubar_handle_mousemove(UiContext* ctx, int x, int y) {
    UiMenuBar* mb = ctx->menubar;
    if (!mb) return false;

    layout_menubar(ctx, mb);                                    // refresh overflow state

    int  old_hover    = mb->hover_menu;
    int  old_open     = mb->open_menu;
    int  old_path[8]; memcpy(old_path, mb->path.idx, sizeof(old_path));
    int  old_path_len = mb->path.len;

    bool on_top_bar = (y >= mb->my && y < mb->my + mb->mh);
    bool on_content = false;                                    // over a label or the chip

    if (on_top_bar) {                                           // pointer on the top row
        int h = MENU_NONE;
        for (int i = 0; i < mb->first_visible; i++) {
            int mx = mb->mx + mb->menu_x[i];
            if (x >= mx && x < mx + mb->menu_w[i]) { h = i; break; }
        }
        if (h == MENU_NONE && mb->overflow_visible) {           // the "..." chip
            int ox = mb->mx + mb->overflow_x;
            if (x >= ox && x < ox + mb->overflow_w) h = MENU_OVERFLOW;
        }
        mb->hover_menu = h;
        on_content = (h != MENU_NONE);
        if (h != MENU_NONE && mb->open_menu != MENU_NONE && h != mb->open_menu) {
            mb->open_menu = h;                                  // switch to the hovered menu
            menu_path_reset(&mb->path, 0);
        }
    } else {
        mb->hover_menu = MENU_NONE;                             // off the top row
    }

    if (mb->open_menu == MENU_OVERFLOW && mb->overflow_visible) {
        int dx, dy, dw;
        int dh = measure_overflow_panel(ctx, mb, &dx, &dy, &dw);
        UiMenuItem* items = mb->overflow_items + mb->first_visible;
        int count = mb->menu_count - mb->first_visible;
        menu_update_path_recursive(ctx, &mb->path, 0, items, count, dx, dy, dw, dh, x, y);
    } else if (mb->open_menu >= 0 && mb->open_menu < mb->menu_count) {
        int mi = mb->open_menu;
        int dx, dy, dw;
        int dh = measure_dropdown(ctx, mb, mi, &dx, &dy, &dw);
        menu_update_path_recursive(ctx, &mb->path, 0, mb->menus[mi].items,
                                   mb->menus[mi].item_count, dx, dy, dw, dh, x, y);
    }

    bool changed = (old_hover != mb->hover_menu) ||
                   (old_open  != mb->open_menu)  ||
                   (old_path_len != mb->path.len);
    if (!changed) {
        for (int i = 0; i < 8; i++)
            if (old_path[i] != mb->path.idx[i]) { changed = true; break; }
    }
    if (changed) {
        ctx->redraw_needed = true;
        if (mb->open_menu != MENU_NONE || old_open != MENU_NONE)
            ctx->full_repaint = true;                      // dropdown involved: whole window
        else
            mb_hover_overlay(ctx, old_hover, mb->hover_menu);  // label highlight moved
    }

    // absorb the hover when the pointer is over the bar's content
    return on_content || mb->open_menu != MENU_NONE;
}

// handle a pointer press; returns true when the bar consumed the click
bool ui_menubar_handle_mousedown(UiContext* ctx, int x, int y) {
    UiMenuBar* mb = ctx->menubar;
    if (!mb) return false;

    layout_menubar(ctx, mb);                                    // refresh overflow state

    if (y >= mb->my && y < mb->my + mb->mh) {                   // click on the top row
        int h = MENU_NONE;
        for (int i = 0; i < mb->first_visible; i++) {
            int mx = mb->mx + mb->menu_x[i];
            if (x >= mx && x < mx + mb->menu_w[i]) { h = i; break; }
        }
        if (h == MENU_NONE && mb->overflow_visible) {           // the "..." chip
            int ox = mb->mx + mb->overflow_x;
            if (x >= ox && x < ox + mb->overflow_w) h = MENU_OVERFLOW;
        }
        if (h != MENU_NONE) {                                   // toggle the clicked target
            mb->held = h;
            mb->open_menu = (mb->open_menu == h) ? MENU_NONE : h;
            menu_path_reset(&mb->path, 0);
            ctx->redraw_needed = true;
            ctx->full_repaint  = true;                      // dropdown opened or closed
            return true;
        }
        return false;                                           // click on the bar, not a label
    }

    if (mb->open_menu == MENU_OVERFLOW && mb->overflow_visible) {
        int dx, dy, dw;
        int dh = measure_overflow_panel(ctx, mb, &dx, &dy, &dw);
        UiMenuItem* items = mb->overflow_items + mb->first_visible;
        int count = mb->menu_count - mb->first_visible;
        if (x >= dx && x < dx + dw && y >= dy && y < dy + dh) {
            int h = menu_find_hover_item(ctx, items, count, dx, dy, dw, dh, x, y);
            if (h >= 0) {
                if (items[h].submenu_count > 0) {               // open the submenu
                    mb->path.idx[0] = h;
                    if (mb->path.len < 1) mb->path.len = 1;
                    for (int i = 1; i < 8; i++) mb->path.idx[i] = -1;
                } else {                                        // leaf: emit and close
                    menu_fire_item_event(ctx, &items[h]);
                    mb->open_menu = MENU_NONE;
                    menu_path_reset(&mb->path, 0);
                }
            }
            ctx->redraw_needed = true;
            ctx->full_repaint  = true;
            return true;
        }
        int r_ov = menu_click_submenu_chain(ctx, &mb->path, 0, items, count, dx, dy, dw, x, y);
        if (r_ov >= 0) {
            if (r_ov == 1) { mb->open_menu = MENU_NONE; menu_path_reset(&mb->path, 0); }
            ctx->redraw_needed = true;
            ctx->full_repaint  = true;
            return true;
        }
    } else if (mb->open_menu >= 0 && mb->open_menu < mb->menu_count) {
        int mi = mb->open_menu;
        int dx, dy, dw;
        int dh = measure_dropdown(ctx, mb, mi, &dx, &dy, &dw);
        if (x >= dx && x < dx + dw && y >= dy && y < dy + dh) {
            int h = menu_find_hover_item(ctx, mb->menus[mi].items,
                                         mb->menus[mi].item_count,
                                         dx, dy, dw, dh, x, y);
            if (h >= 0) {
                if (mb->menus[mi].items[h].submenu_count > 0) { // open the submenu
                    mb->path.idx[0] = h;
                    if (mb->path.len < 1) mb->path.len = 1;
                    for (int i = 1; i < 8; i++) mb->path.idx[i] = -1;
                } else {                                        // leaf: emit and close
                    menu_fire_item_event(ctx, &mb->menus[mi].items[h]);
                    mb->open_menu = MENU_NONE;
                    menu_path_reset(&mb->path, 0);
                }
            }
            ctx->redraw_needed = true;
            ctx->full_repaint  = true;
            return true;
        }
        int r_dd = menu_click_submenu_chain(ctx, &mb->path, 0, mb->menus[mi].items,
                                            mb->menus[mi].item_count, dx, dy, dw, x, y);
        if (r_dd >= 0) {
            if (r_dd == 1) { mb->open_menu = MENU_NONE; menu_path_reset(&mb->path, 0); }
            ctx->redraw_needed = true;
            ctx->full_repaint  = true;
            return true;
        }
    }

    if (mb->open_menu != MENU_NONE) {                           // click outside: close
        mb->open_menu = MENU_NONE;
        menu_path_reset(&mb->path, 0);
        ctx->redraw_needed = true;
        ctx->full_repaint  = true;
    }
    return false;                                               // do not consume
}

// the button came up: let a dipped label spring back
void ui_menubar_handle_mouseup(UiContext* ctx) {
    if (!ctx->menubar || ctx->menubar->held == MENU_NONE) return;
    ctx->menubar->held = MENU_NONE;
    ctx->redraw_needed = true;
}

// handle escape while a dropdown is open
bool ui_menubar_handle_escape(UiContext* ctx) {
    UiMenuBar* mb = ctx->menubar;
    if (!mb || mb->open_menu < 0) return false;                 // nothing to close
    mb->open_menu = -1;
    menu_path_reset(&mb->path, 0);
    ctx->redraw_needed = true;
    ctx->full_repaint  = true;                      // the dropdown footprint restores
    return true;
}
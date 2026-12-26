// source/render/ui_blit.c
// Scroll and motion blits for the Sinter UI library
// https://github.com/is-nobody/sinter-ui
// MIT license

#include "ui_render.h"
#include "ui_text.h"
#include "ui_widgets.h"
#include "ui_interaction.h"                       // hit_test for hover resync
#include "ui_window.h"
#include "ui_hash.h"                            // state_hash for snapshot lookups
#include "sinter_ui_value.h"                      // monotonic clock for slot times
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdio.h>

// how many scroll containers a single frame can blit
#define UI_SCROLL_CAND_MAX 8

// widget snapshot margin used by the damage pipeline
#define BLIT_SNAP_MARGIN 2

// one scroll container whose quantized offset moved since the last paint
typedef struct {
    Widget* w;                        // the container itself
    int     dy;                       // quantized delta, positive = scrolled down
    int     x, y, cw, ch;             // content viewport the blit covers
    bool    has_sb;                   // scrollbar column sits inside the widget
    double  v;                        // trajectory value at the target time
} ScrollCand;

// integer quantization arrange() applies to a vscroll's offset
static int vscroll_q(double scroll) {
    int q = (int)floorf((float)scroll + 0.5f);        // matches floorf(x + 0.5)
    if (q < 0) q = 0;
    return q;
}

// integer quantization the text_area renderer applies
static int textarea_q(double scroll) {
    int q = (int)scroll;                              // matches (int)scroll
    if (q < 0) q = 0;
    return q;
}

// true while any hscroll still eases toward its target
static bool hscroll_pending(UiContext* ctx) {
    for (int i = 0; i < ctx->pool_used; i++) {
        Widget* w = &ctx->pool[i];
        if (w->kind != WK_HSCROLL) continue;
        WidgetState* s = ui_state_get(ctx, w->id);
        if (s->scroll_y != s->scroll_target) return true;   // still easing
        if (vscroll_q(w->scroll_y) != s->snap_q_scroll)     // moved, not painted
            return true;                                    // (layout quantizes the
    }                                                       //  hscroll offset exactly
    return false;                                           //  like the vscroll's)
}

// shifts the rows of one viewport region up or down by dy pixels
static void blit_viewport_rows(uint32_t* fb, int stride,
                               int x, int y, int cw, int ch, int dy) {
    if (dy == 0 || ch <= 0 || cw <= 0) return;        // nothing to move
    if (dy > 0) {                                     // content moves up
        if (dy >= ch) return;                         // nothing survives
        for (int r = 0; r < ch - dy; r++) {           // ascending: reads stay ahead
            uint32_t* dst = fb + (size_t)(y + r)     * (size_t)stride + x;
            uint32_t* src = fb + (size_t)(y + r + dy) * (size_t)stride + x;
            memmove(dst, src, (size_t)cw * 4);
        }
    } else {                                          // content moves down
        int k = -dy;
        if (k >= ch) return;                          // nothing survives
        for (int r = ch - 1; r >= k; r--) {           // descending: sources stay above
            uint32_t* dst = fb + (size_t)(y + r)     * (size_t)stride + x;
            uint32_t* src = fb + (size_t)(y + r - k) * (size_t)stride + x;
            memmove(dst, src, (size_t)cw * 4);
        }
    }
}

// true when the id had an entry in the previous frame's snapshot
static bool snap_prev_has(UiContext* ctx, uint64_t id) {
    SnapshotTable* prev = &ctx->snap_prev;
    for (int i = 0; i < prev->count; i++)
        if (prev->entries[i].id == id) return true;
    return false;
}

// true when any overlay or open dropdown could sit inside the given rect
static bool blit_blocked(UiContext* ctx, int x, int y, int rw, int rh) {
    // any overlay at all disqualifies the pass
    if (ctx->dialog.active) return true;
    if (ctx->context_menu.active) return true;
    if (ctx->tooltip_shown_id) return true;
    if (ui_menubar_has_open(ctx) || ui_menubar_busy(ctx)) return true;

    for (int i = 0; i < ctx->pool_used; i++) {        // open dropdown popups
        Widget* w = &ctx->pool[i];
        if (w->kind != WK_DROPDOWN || !w->drop_open || !w->visible) continue;
        int bx = (int)floorf(w->x + 0.5f);
        int by = (int)floorf(w->y + 0.5f);
        int bw = (int)floorf(w->w + 0.5f);
        int bh = (int)floorf(w->h + 0.5f);
        int dh = w->drop_option_count * UI_INPUT_H;
        if (bx < x + rw && bx + bw > x &&
            by + bh < y + rh && by + bh + dh > y)
            return true;                               // popup overlaps the viewport
    }
    return false;
}

// true when two rects overlap
static bool rects_overlap(int ax, int ay, int aw, int ah,
                          int bx, int by, int bw, int bh) {
    return !(ax + aw <= bx || bx + bw <= ax ||
             ay + ah <= by || by + bh <= ay);
}

// computes the copied region and the scrollbar flag for one scroll candidate
static void cand_region(Widget* w, WidgetState* s,
                        int ww, int hh,
                        int* cw, int* ch, bool* has_sb) {
    if (w->kind == WK_VSCROLL) {
        *has_sb = w->content_h > (float)hh;
        *cw = *has_sb ? ww - UI_SCROLL_W : ww;
        if (*cw < 1) *cw = 1;
        *ch = hh;
        return;
    }
    // text_area: inner_h mirrors the renderer's own viewport math
    ta_line_cache_ensure(s, w->input_value.ptr, w->input_value.len);
    int line_count = s->line_count < 1 ? 1 : s->line_count;
    int content_h  = line_count * UI_LINE_H;
    int pad_y      = w->bare ? 8 : 6;
    int inner_h    = hh - pad_y * 2;
    if (inner_h < UI_LINE_H) inner_h = UI_LINE_H;
    *has_sb = content_h > inner_h;
    int sb_w = *has_sb ? UI_SCROLL_W : 0;
    *cw = ww - 2 - sb_w;               // inner box minus the scrollbar column
    if (*cw < 1) *cw = 1;
    *ch = hh - 2;                      // rows strictly inside the border frame
    if (*ch < 1) *ch = 1;
}

// damages the newly exposed strip plus the scrollbars after a viewport blit
static void cand_damage(Widget* w, int dy, UiContext* ctx, bool has_sb) {
    int x  = (int)floorf(w->x + 0.5f);
    int y  = (int)floorf(w->y + 0.5f);
    int ww = (int)floorf(w->w + 0.5f);
    int hh = (int)floorf(w->h + 0.5f);

    if (w->kind == WK_VSCROLL) {
        // strip: the rows the shift just uncovered, plus the scrollbar column
        int cw = has_sb ? ww - UI_SCROLL_W : ww;         // content columns
        if (cw < 1) cw = 1;
        if (dy > 0)  ui_damage_add(ctx, x, y + hh - dy, cw, dy);
        if (dy < 0)  ui_damage_add(ctx, x, y, cw, -dy);
        if (has_sb)  ui_damage_add(ctx, x + cw, y, UI_SCROLL_W, hh);
    } else {
        // text_area: the copy covers the inner box rows
        if (dy > 0)  ui_damage_add(ctx, x, y + hh - 1 - dy, ww, dy + 1);
        if (dy < 0)  ui_damage_add(ctx, x, y, ww, -dy + 1);
        if (has_sb)  ui_damage_add(ctx, x + ww - UI_SCROLL_W - 2, y,
                                   UI_SCROLL_W + 2, hh);
    }
}

// spends the caret-blink flag as damage on the focused editor
static void caret_blink_damage(UiContext* ctx) {
    if (!ctx->caret_blinked) return;                  // nothing to pay for
    for (int i = 0; i < ctx->pool_used; i++) {
        Widget* w = &ctx->pool[i];
        if (!w->focused) continue;                     // only the focused editor blinks
        if (w->kind != WK_INPUT && w->kind != WK_NUMBER_INPUT &&
            w->kind != WK_TEXT_AREA)
            continue;
        int x = (int)floorf(w->x + 0.5f) - BLIT_SNAP_MARGIN;
        int y = (int)floorf(w->y + 0.5f) - BLIT_SNAP_MARGIN;
        int ww = (int)floorf(w->w + 0.5f) + 2 * BLIT_SNAP_MARGIN;
        int hh = (int)floorf(w->h + 0.5f) + 2 * BLIT_SNAP_MARGIN;
        ui_damage_add(ctx, x, y, ww, hh);
    }
}

// refreshes hovered tree rows that scrolled under a stationary cursor
static void hover_rows_damage(UiContext* ctx, Widget* sc) {
    for (int i = 0; i < ctx->pool_used; i++) {
        Widget* w = &ctx->pool[i];
        if (w->kind != WK_TREE || !w->visible) continue;

        // only trees inside the scrolled container shift under the pointer
        bool inside = false;
        for (Widget* p = w->parent; p; p = p->parent)
            if (p == sc) { inside = true; break; }
        if (!inside) continue;

        int old_row, new_row;
        if (!tree_hover_after_scroll(ctx, w, ctx->input.x, ctx->input.y,
                                     &old_row, &new_row))
            continue;                                 // row under the cursor unchanged

        int x  = (int)floorf(w->x + 0.5f);
        int y  = (int)floorf(w->y + 0.5f);
        int ww = (int)floorf(w->w + 0.5f);
        int inner_x = x + UI_TREE_PAD;
        int inner_w = ww - UI_TREE_PAD * 2;
        int inner_y = y + UI_TREE_PAD;
        if (inner_w <= 0) continue;

        if (old_row >= 0)                             // erase the old highlight
            ui_damage_add(ctx, inner_x, inner_y + old_row * UI_TREE_ROW_H,
                          inner_w, UI_TREE_ROW_H);
        if (new_row >= 0)                             // paint the new one
            ui_damage_add(ctx, inner_x, inner_y + new_row * UI_TREE_ROW_H,
                          inner_w, UI_TREE_ROW_H);
    }
}

// refreshes the hovered widget after scrolled content shifted under a stationary pointer
static void hover_widget_resync(UiContext* ctx) {
    if (!ctx->input.seen) return;                       // pointer never reported: nothing hovered
    Widget* hit = hit_test(ctx, ctx->input.x, ctx->input.y);
    uint64_t new_hover = hit ? hit->id : 0;
    if (new_hover == ctx->hovered_id) return;           // same widget under the pointer

    if (ctx->hovered_id) {                             // clear the outgoing widget
        WidgetState* old = ui_state_get(ctx, ctx->hovered_id);
        old->hovered = false;
        // drop the outgoing hover timer so a stale timestamp cannot pop the
        // tooltip with no delay when this widget is hovered again later
        old->tooltip_hover_start = 0;
        for (int i = 0; i < ctx->pool_used; i++)
            if (ctx->pool[i].id == ctx->hovered_id) {
                Widget* w = &ctx->pool[i];
                w->hovered = false;
                ui_damage_add(ctx, (int)floorf(w->x + 0.5f) - BLIT_SNAP_MARGIN,
                              (int)floorf(w->y + 0.5f) - BLIT_SNAP_MARGIN,
                              (int)floorf(w->w + 0.5f) + 2 * BLIT_SNAP_MARGIN,
                              (int)floorf(w->h + 0.5f) + 2 * BLIT_SNAP_MARGIN);
                break;
            }
    }
    if (new_hover) {                                   // mark the incoming widget
        WidgetState* s = ui_state_get(ctx, new_hover);
        s->hovered = true;
        // the tooltip delay restarts with the new hover target, exactly like
        // the mousemove hover change does
        s->tooltip_hover_start = sinter_ui_monotonic_seconds();
        for (int i = 0; i < ctx->pool_used; i++)
            if (ctx->pool[i].id == new_hover) {
                Widget* w = &ctx->pool[i];
                w->hovered = true;
                ui_damage_add(ctx, (int)floorf(w->x + 0.5f) - BLIT_SNAP_MARGIN,
                              (int)floorf(w->y + 0.5f) - BLIT_SNAP_MARGIN,
                              (int)floorf(w->w + 0.5f) + 2 * BLIT_SNAP_MARGIN,
                              (int)floorf(w->h + 0.5f) + 2 * BLIT_SNAP_MARGIN);
                break;
            }
    }
    ctx->hovered_id = new_hover;
}

// looks up the previous snapshot entry for an id through the index the last diff built
static WidgetSnapshot* snap_prev_find(UiContext* ctx, uint64_t id) {
    if (ctx->snap_prev_index_cap <= 0) return NULL;     // no index: cannot verify
    uint32_t mask = (uint32_t)(ctx->snap_prev_index_cap - 1);
    uint32_t slot = state_hash(id) & mask;
    for (;;) {
        int idx = ctx->snap_prev_index[slot];
        if (idx < 0) return NULL;                       // slot empty: id absent
        if (ctx->snap_prev.entries[idx].id == id)
            return &ctx->snap_prev.entries[idx];
        slot = (slot + 1) & mask;                       // probe the chain
    }
}

// true when the rect reaches into any candidate viewport
static bool touches_viewports(const ScrollCand* cands, int n_cand,
                              int x, int y, int rw, int rh) {
    for (int k = 0; k < n_cand; k++)
        if (rects_overlap(x, y, rw, rh, cands[k].x, cands[k].y, cands[k].cw, cands[k].ch))
            return true;
    return false;
}

// the blit is only bit-exact when every snapshot change reaching into a viewport is explained
static bool blit_changes_explained(UiContext* ctx, const ScrollCand* cands, int n_cand) {
    SnapshotTable* cur = &ctx->snap_cur;
    SnapshotTable* prev = &ctx->snap_prev;
    if (ctx->snap_prev_index_cap <= 0) return false;    // diff never built it

    for (int j = 0; j < cur->count; j++) {
        WidgetSnapshot* n = &cur->entries[j];
        WidgetSnapshot* o = snap_prev_find(ctx, n->id);

        bool is_cand = false;                           // the containers themselves
        for (int k = 0; k < n_cand; k++)
            if (cands[k].w->id == n->id) { is_cand = true; break; }
        if (is_cand) {
            if (!o) return false;                       // appeared: nothing to shift from
            if (o->x != n->x || o->y != n->y ||         // the container's box must
                o->w != n->w || o->h != n->h)            // not move; only its hash
                return false;                           // differs, by the scroll offset
            continue;
        }

        if (!o) {                                       // appeared this frame
            if (touches_viewports(cands, n_cand, n->x, n->y, n->w, n->h))
                return false;                           // new content inside: honest
            continue;
        }

        bool changed = (o->x != n->x || o->y != n->y ||
                        o->w != n->w || o->h != n->h || o->hash != n->hash);
        if (!changed) continue;                         // same pixels: fine anywhere
        if (!touches_viewports(cands, n_cand, o->x, o->y, o->w, o->h) &&
            !touches_viewports(cands, n_cand, n->x, n->y, n->w, n->h))
            continue;                                   // changed outside: damage covers it

        // inside a viewport: only an exact (0, -dy) translation with the same visual hash
        for (int k = 0; k < n_cand; k++) {
            if (!rects_overlap(o->x, o->y, o->w, o->h,
                               cands[k].x, cands[k].y, cands[k].cw, cands[k].ch) &&
                !rects_overlap(n->x, n->y, n->w, n->h,
                               cands[k].x, cands[k].y, cands[k].cw, cands[k].ch))
                continue;                               // not this viewport's business
            if (n->x != o->x || n->w != o->w || n->h != o->h ||
                o->y - n->y != cands[k].dy || o->hash != n->hash)
                return false;                           // unexplained change inside
        }
    }

    // widgets that went away: their old rect must not reach into a viewport
    if (ctx->snap_prev_seen_cap < prev->count) return false;  // stale seen array
    for (int i = 0; i < prev->count; i++) {
        if (ctx->snap_prev_seen[i]) continue;           // still on screen
        WidgetSnapshot* e = &prev->entries[i];
        if (touches_viewports(cands, n_cand, e->x, e->y, e->w, e->h))
            return false;                               // removal inside: honest path
    }
    return true;
}

// drops the damage rects a viewport blit subsumes
static void prune_damage_to_outside(UiContext* ctx, const ScrollCand* cands, int n_cand) {
    int out = 0;
    for (int i = 0; i < ctx->damage_count; i++) {
        DamageRect* r = &ctx->damage[i];
        if (touches_viewports(cands, n_cand, r->x, r->y, r->w, r->h)) continue;  // subsumed
        ctx->damage[out++] = *r;                        // keep the outside change
    }
    ctx->damage_count = out;
}

// drops the motion blits a viewport blit subsumes
static void prune_motion_to_outside(UiContext* ctx, const ScrollCand* cands, int n_cand) {
    int out = 0;
    for (int i = 0; i < ctx->motion_blit_count; i++) {
        DamageRect* o = &ctx->motion_blits[i].old_r;
        DamageRect* n = &ctx->motion_blits[i].new_r;
        if (touches_viewports(cands, n_cand, o->x, o->y, o->w, o->h) ||
            touches_viewports(cands, n_cand, n->x, n->y, n->w, n->h))
            continue;                                   // subsumed by the viewport copy
        ctx->motion_blits[out++] = ctx->motion_blits[i];
    }
    ctx->motion_blit_count = out;
}

// pre-pass: detect scroll containers whose quantized offset moved since the last paint
bool ui_scroll_blit_pass(UiContext* ctx, bool can_reuse) {
    if (!ctx->root) return false;                     // no tree: nothing to shift
    if (!can_reuse) return false;                     // tree rebuilt: honest path
    if (ctx->full_repaint) return false;              // whole window repaints
    if (ctx->dialog.active) return false;             // dialog: full repaint path
    if (hscroll_pending(ctx)) return false;            // horizontal move: real frames
    ctx->blit_present_count = 0;                       // nothing proven yet

    ScrollCand cands[UI_SCROLL_CAND_MAX];
    int n_cand = 0;
    int blocked = 0;

    for (int i = 0; i < ctx->pool_used; i++) {
        Widget* w = &ctx->pool[i];
        if (!w->visible) continue;
        if (w->kind != WK_VSCROLL && w->kind != WK_TEXT_AREA) continue;

        int x  = (int)floorf(w->x + 0.5f);
        int y  = (int)floorf(w->y + 0.5f);
        int ww = (int)floorf(w->w + 0.5f);
        int hh = (int)floorf(w->h + 0.5f);
        if (ww <= 0 || hh <= 0) continue;

        WidgetState* s = ui_state_get(ctx, w->id);
        int q = (w->kind == WK_VSCROLL) ? vscroll_q(w->scroll_y)
                                        : textarea_q(w->scroll_y);
        int dy = q - s->snap_q_scroll;                // offset moved on screen
        if (dy == 0) continue;                         // quantized position unchanged

        if (!snap_prev_has(ctx, w->id)) {              // appeared this frame
            blocked = 1;                               // cannot blit what was never painted
            continue;
        }

        // viewport rect: exactly the region where scrolling pixels live
        int cw, ch;
        bool has_sb;
        cand_region(w, s, ww, hh, &cw, &ch, &has_sb);

        if (blit_blocked(ctx, x, y, cw, ch)) {         // overlay inside the viewport
            blocked = 1;
            continue;
        }
        if (n_cand >= UI_SCROLL_CAND_MAX) {            // too many at once
            blocked = 1;
            continue;
        }

        cands[n_cand].w = w;
        cands[n_cand].dy = dy;
        cands[n_cand].x = x + (w->kind == WK_TEXT_AREA ? 1 : 0);   // copy origin:
        cands[n_cand].y = y + (w->kind == WK_TEXT_AREA ? 1 : 0);   // the editor's
        cands[n_cand].cw = cw;                                     // inner box, the
        cands[n_cand].ch = ch;                                     // container's box
        cands[n_cand].has_sb = has_sb;
        n_cand++;
    }

    if (n_cand == 0 || blocked) return false;         // stay on the honest path

    // overlapping viewports (nested scrollers) would double-shift their shared pixels
    for (int i = 0; i < n_cand && !blocked; i++)
        for (int j = i + 1; j < n_cand; j++)
            if (rects_overlap(cands[i].x, cands[i].y, cands[i].cw, cands[i].ch,
                              cands[j].x, cands[j].y, cands[j].cw, cands[j].ch))
                blocked = 1;
    if (blocked) return false;

    // every change reaching into a viewport must be the translation itself
    if (!blit_changes_explained(ctx, cands, n_cand)) return false;

    // shift the pixels first, then rewrite the damage
    uint32_t* fb = ctx->pixels;
    int stride = ui_window_stride(ctx->window);
    for (int i = 0; i < n_cand; i++) {
        ScrollCand* c = &cands[i];
        blit_viewport_rows(fb, stride, c->x, c->y, c->cw, c->ch, c->dy);
        ui_metrics_blit_pixels((long)c->cw * c->ch);           // pixels copied

        // invariant: the snapshot rect of this container on the next real frame
        ui_metrics_expect_rect(c->w->id,
                               (int)floorf(c->w->x + 0.5f) - BLIT_SNAP_MARGIN,
                               (int)floorf(c->w->y + 0.5f) - BLIT_SNAP_MARGIN,
                               (int)floorf(c->w->w + 0.5f) + 2 * BLIT_SNAP_MARGIN,
                               (int)floorf(c->w->h + 0.5f) + 2 * BLIT_SNAP_MARGIN);

        // the present must carry the whole widget box
        ctx->blit_present[ctx->blit_present_count++] =
            (DamageRect){(int)floorf(c->w->x + 0.5f) - BLIT_SNAP_MARGIN,
                         (int)floorf(c->w->y + 0.5f) - BLIT_SNAP_MARGIN,
                         (int)floorf(c->w->w + 0.5f) + 2 * BLIT_SNAP_MARGIN,
                         (int)floorf(c->w->h + 0.5f) + 2 * BLIT_SNAP_MARGIN};
    }

    // rewrite the damage: drop what the blit subsumes, add what it exposed
    prune_damage_to_outside(ctx, cands, n_cand);
    prune_motion_to_outside(ctx, cands, n_cand);
    for (int i = 0; i < n_cand; i++)
        cand_damage(cands[i].w, cands[i].dy, ctx, cands[i].has_sb);
    for (int i = 0; i < n_cand; i++)
        hover_rows_damage(ctx, cands[i].w);
    hover_widget_resync(ctx);                           // non-tree hover follows too
    caret_blink_damage(ctx);
    ctx->caret_blinked = false;                       // spent on this frame
    return true;
}

// records the quantized scroll each container was last painted at
void ui_scroll_quantize_publish(UiContext* ctx) {
    for (int i = 0; i < ctx->pool_used; i++) {
        Widget* w = &ctx->pool[i];
        if (w->kind != WK_VSCROLL && w->kind != WK_TEXT_AREA &&
            w->kind != WK_HSCROLL) continue;      // hscroll: same round
        WidgetState* s = ui_state_get(ctx, w->id);  // quantization as vscroll,
        s->snap_q_scroll = (w->kind == WK_TEXT_AREA) ? textarea_q(w->scroll_y)
                                                     : vscroll_q(w->scroll_y);
    }                                                     // guards the skip slot
}

// evaluates a scroll trajectory at an arbitrary time
static double scroll_value_at(const WidgetState* s, double t) {
    if (s->scroll_y == s->scroll_target) return s->scroll_target;
    double e = t - s->scroll_anchor_t;
    if (e <= 0.0) return s->scroll_y;                // anchored right now
    if (e > 1.0) return s->scroll_target;             // tail cutoff: settled
    return s->scroll_target +
           (s->scroll_anchor_v - s->scroll_target) * exp(-28.0 * e);
}

// publish the scroll trajectory at the slot this frame targets
void ui_scroll_publish_slot(UiContext* ctx) {
    if (!ctx->root) return;                            // no tree: nothing to publish

    // the slot this frame targets
    double slot = ctx->pace_last_slot > 0.0 ? ctx->pace_last_slot
                                            : sinter_ui_monotonic_seconds();
    bool moved = false;
    for (int i = 0; i < ctx->state.count; i++) {
        WidgetState* s = &ctx->state.entries[i];
        if (s->scroll_y == s->scroll_target) continue; // settled: already exact
        for (int j = 0; j < ctx->pool_used; j++) {
            if (ctx->pool[j].id != s->id) continue;     // ids are unique in the pool
            double v = scroll_value_at(s, slot);        // closed form at the slot
            if ((double)ctx->pool[j].scroll_y != v) {   // mirror lags the slot
                ctx->pool[j].scroll_y = (float)v;
                moved = true;
            }
            break;
        }
    }
    if (moved) ctx->geometry_dirty = true;              // children ride the scroll
}

// shifts a scrolled subtree's pool geometry by the integer delta
static void shift_subtree(Widget* w, int dy) {
    w->y -= (float)dy;                                // pool geometry follows content
    w->bbox_y0 -= dy;
    w->bbox_y1 -= dy;
    for (int i = 0; i < w->child_count; i++)
        shift_subtree(w->children[i], dy);
}

// synthesis eligibility, the whole contract in one auditable place
static bool synth_eligible(UiContext* ctx) {
    if (ctx->queue.count > 0) return false;             // input waits for no frame
    if (ctx->full_repaint) return false;                // whole window repaints
    if (ctx->dialog.active || ctx->context_menu.active) // overlays above the tree
        return false;
    if (ctx->tooltip_shown_id || ui_menubar_has_open(ctx) || ui_menubar_busy(ctx))
        return false;
    if (ctx->caret_blinked) return false;                // caret never rides a blit
    if (ctx->appearance_dirty) return false;             // hover: appearance, real path
    if (ctx->overlay_damage_count > 0) return false;     // overlays changed on screen
    if (!(ctx->descr_hash_valid && ctx->last_tree == ctx->hashed_tree))
        return false;                                    // tree changed
    for (int i = 0; i < ctx->state.count; i++)
        if (ctx->state.entries[i].tab_anim_init)        // tab pixels change too
            return false;
    return true;
}

// produce one synthesized frame for a pure-scroll slot
int ui_scroll_synth_frame(UiContext* ctx) {
    if (!ctx->root || !ctx->window) return 0;           // nothing to synthesize into
    if (!synth_eligible(ctx)) return 0;                 // the contract above failed
    if (hscroll_pending(ctx)) return 0;                 // horizontal move: real frames

    // the slot this frame targets; falls back to now when pacing never armed
    double slot = ctx->pace_last_slot > 0.0 ? ctx->pace_last_slot
                                            : sinter_ui_monotonic_seconds();

    ScrollCand cands[UI_SCROLL_CAND_MAX];
    int n_cand = 0, blocked = 0;

    for (int i = 0; i < ctx->pool_used; i++) {
        Widget* w = &ctx->pool[i];
        if (!w->visible) continue;
        if (w->kind != WK_VSCROLL && w->kind != WK_TEXT_AREA) continue;

        int x  = (int)floorf(w->x + 0.5f);
        int y  = (int)floorf(w->y + 0.5f);
        int ww = (int)floorf(w->w + 0.5f);
        int hh = (int)floorf(w->h + 0.5f);
        if (ww <= 0 || hh <= 0) continue;

        WidgetState* s = ui_state_get(ctx, w->id);
        double v = scroll_value_at(s, slot);          // position for this slot
        int q = (w->kind == WK_VSCROLL) ? vscroll_q(v) : textarea_q(v);
        int dy = q - s->snap_q_scroll;                // pixels to move
        if (dy == 0) continue;                        // container not moving

        if (!snap_prev_has(ctx, w->id)) { blocked = 1; continue; }
        int cw, ch;
        bool has_sb;
        cand_region(w, s, ww, hh, &cw, &ch, &has_sb);
        if (blit_blocked(ctx, x, y, cw, ch)) { blocked = 1; continue; }
        if (n_cand >= UI_SCROLL_CAND_MAX) { blocked = 1; continue; }

        cands[n_cand].w = w;
        cands[n_cand].dy = dy;
        cands[n_cand].x = x + (w->kind == WK_TEXT_AREA ? 1 : 0);   // copy origin:
        cands[n_cand].y = y + (w->kind == WK_TEXT_AREA ? 1 : 0);   // the editor's
        cands[n_cand].cw = cw;                                     // inner box, the
        cands[n_cand].ch = ch;                                     // container's box
        cands[n_cand].has_sb = has_sb;
        cands[n_cand].v = v;                            // slot-time raw value
        n_cand++;
    }

    if (blocked) return 0;                            // stay on the honest path
    if (n_cand == 0) {
        // nothing new to show at an integer position
        ui_metrics_frame_class(2);                              // a skipped slot
        ctx->redraw_needed = false;
        return 2;
    }

    // overlapping viewports would double-shift their shared pixels
    for (int i = 0; i < n_cand && !blocked; i++)
        for (int j = i + 1; j < n_cand; j++)
            if (rects_overlap(cands[i].x, cands[i].y, cands[i].cw, cands[i].ch,
                              cands[j].x, cands[j].y, cands[j].cw, cands[j].ch))
                blocked = 1;
    if (blocked) return 0;

    ui_metrics_begin_frame();                                   // frame stopwatch
    ui_metrics_frame_anchor(ctx->pace_work_t0);                 // gap since wait exit
    ctx->pace_work_t0 = 0.0;                           // consumed, never reused
    ui_metrics_forget_rect();                                   // a blit's expectation
                                                       // only holds frame-to-real-frame,
                                                       // and this frame is not real
    uint32_t* fb = ctx->pixels;
    int stride = ui_window_stride(ctx->window);

    for (int i = 0; i < n_cand; i++) {
        ScrollCand* c = &cands[i];
        blit_viewport_rows(fb, stride, c->x, c->y, c->cw, c->ch, c->dy);
        ui_metrics_blit_pixels((long)c->cw * c->ch);           // pixels copied
        ui_metrics_expect_rect(c->w->id,
                               (int)floorf(c->w->x + 0.5f) - BLIT_SNAP_MARGIN,
                               (int)floorf(c->w->y + 0.5f) - BLIT_SNAP_MARGIN,
                               (int)floorf(c->w->w + 0.5f) + 2 * BLIT_SNAP_MARGIN,
                               (int)floorf(c->w->h + 0.5f) + 2 * BLIT_SNAP_MARGIN);

        // pool state follows the blit
        if (c->w->kind == WK_VSCROLL)
            for (int i = 0; i < c->w->child_count; i++)
                shift_subtree(c->w->children[i], c->dy);
        c->w->scroll_y = c->v;                         // raw value, quantized by use
    }

    // the pool moved, so the hit grid must follow right now
    hit_grid_build(ctx, ctx->root);
    ctx->geom_gen++;

    ui_damage_begin(ctx);
    for (int i = 0; i < n_cand; i++)                  // strips + scrollbars
        cand_damage(cands[i].w, cands[i].dy, ctx, cands[i].has_sb);
    for (int i = 0; i < n_cand; i++)                  // hovered rows resync
        hover_rows_damage(ctx, cands[i].w);
    hover_widget_resync(ctx);                         // any hovered widget resync
    ui_damage_finalize(ctx);

    if (ctx->damage_count > 0) {
        long total = 0, area = (long)ctx->win_w * (long)ctx->win_h;
        for (int i = 0; i < ctx->damage_count; i++)
            total += (long)ctx->damage[i].w * (long)ctx->damage[i].h;

        ui_render_frame_damage(ctx, ctx->damage, ctx->damage_count);   // honest strip

        // the present must carry the whole widget box
        for (int i = 0; i < n_cand; i++) {
            ScrollCand* c = &cands[i];
            ui_damage_add(ctx, (int)floorf(c->w->x + 0.5f) - BLIT_SNAP_MARGIN,
                          (int)floorf(c->w->y + 0.5f) - BLIT_SNAP_MARGIN,
                          (int)floorf(c->w->w + 0.5f) + 2 * BLIT_SNAP_MARGIN,
                          (int)floorf(c->w->h + 0.5f) + 2 * BLIT_SNAP_MARGIN);
        }
        total = 0;                                      // recount with the viewports
        for (int i = 0; i < ctx->damage_count; i++)
            total += (long)ctx->damage[i].w * (long)ctx->damage[i].h;
        ui_metrics_damage(ctx->damage_count, total);             // damage bookkeeping

        if (total * 2 >= area)
            ui_window_present(ctx->window);           // merged to most of the window
        else
            ui_window_present_rects(ctx->window,
                                    (const int*)ctx->damage, ctx->damage_count);
    }

    // snapshots are intentionally left stale
    ui_scroll_quantize_publish(ctx);                  // pixels moved, so record them
    ctx->redraw_needed = false;                       // synthesized slot satisfied
    ui_metrics_frame_class(1);                                 // a synth frame
    ui_metrics_end_frame();                                    // frame stopwatch
    return 1;
}

// copies a pure translation's pixels from its old snapshot rect to the new one
void ui_blit_widget_move(UiContext* ctx, const DamageRect* old_r,
                         const DamageRect* new_r, uint64_t id) {
    (void)id;                                          // metrics-only in debug builds
    int dx = new_r->x - old_r->x;
    int dy = new_r->y - old_r->y;
    if (dx == 0 && dy == 0) return;                   // did not actually move

    // clip the shared block so both endpoints stay inside the surface
    int sw = old_r->w, sh = old_r->h;
    int sx = old_r->x, sy = old_r->y;
    if (sx < 0) { sw += sx; sx = 0; }
    if (sy < 0) { sh += sy; sy = 0; }
    if (sx + sw > ctx->win_w) sw = ctx->win_w - sx;
    if (sy + sh > ctx->win_h) sh = ctx->win_h - sy;
    if (sw <= 0 || sh <= 0) return;

    int dxs = new_r->x + (sx - old_r->x);              // same sub-block, new origin
    int dys = new_r->y + (sy - old_r->y);
    if (dxs < 0) { sw += dxs; sx -= dxs; dxs = 0; }
    if (dys < 0) { sh += dys; sy -= dys; dys = 0; }
    if (dxs + sw > ctx->win_w) sw = ctx->win_w - dxs;
    if (dys + sh > ctx->win_h) sh = ctx->win_h - dys;
    if (sw <= 0 || sh <= 0) return;

    int stride = ui_window_stride(ctx->window);
    uint32_t* fb = ctx->pixels;
    if (dy >= 0) {                                    // moving down: write bottom first
        for (int r = sh - 1; r >= 0; r--) {
            uint32_t* dst = fb + (size_t)(dys + r) * (size_t)stride + dxs;
            uint32_t* src = fb + (size_t)(sy  + r) * (size_t)stride + sx;
            memmove(dst, src, (size_t)sw * 4);
        }
    } else {                                          // moving up: write top first
        for (int r = 0; r < sh; r++) {
            uint32_t* dst = fb + (size_t)(dys + r) * (size_t)stride + dxs;
            uint32_t* src = fb + (size_t)(sy  + r) * (size_t)stride + sx;
            memmove(dst, src, (size_t)sw * 4);
        }
    }
    ui_metrics_blit_pixels((long)sw * sh);                     // pixels copied
    ui_metrics_expect_rect(id, new_r->x, new_r->y, new_r->w, new_r->h);
}
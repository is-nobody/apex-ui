// source/core/ui_state.c
// Per-widget persistent state and animation clock for the Sinter UI library
// https://github.com/is-nobody/sinter-ui
// MIT license

#include "ui_core.h"
#include "ui_hash.h"
#include "ui_widgets.h"
#include "ui_render.h"                        // tooltip geometry while ticking
#include <stdlib.h>
#include <string.h>
#include <math.h>

// allocates or grows the index and reinserts every existing entry
static void state_index_grow(UiContext* ctx) {
    int need = (ctx->state.count + 1) * 2;             // load factor <= 0.5
    int cap = 8;
    while (cap < need) cap <<= 1;                       // next power of two
    free(ctx->state.index);
    ctx->state.index = (int*)malloc(sizeof(int) * cap);
    ctx->state.index_cap = cap;
    for (int i = 0; i < cap; i++) ctx->state.index[i] = -1;
    uint32_t mask = (uint32_t)(cap - 1);
    for (int i = 0; i < ctx->state.count; i++) {        // reinsert live entries
        uint32_t slot = state_hash(ctx->state.entries[i].id) & mask;
        while (ctx->state.index[slot] >= 0) slot = (slot + 1) & mask;
        ctx->state.index[slot] = i;
    }
}

// o(1) average lookup: id -> state entry, creating on miss
WidgetState* ui_state_get(UiContext* ctx, uint64_t id) {
    if (ctx->state.index == NULL) state_index_grow(ctx);        // lazy init on first call

    uint32_t mask = (uint32_t)(ctx->state.index_cap - 1);       // power-of-two mask for slot folding
    uint32_t slot = state_hash(id) & mask;                      // starting slot from id hash
    for (;;) {                                                  // linear probe until an empty slot
        int idx = ctx->state.index[slot];                       // entry index stored in this slot
        if (idx < 0) break;                                     // empty slot: id is not present
        if (ctx->state.entries[idx].id == id)                   // id matches this entry
            return &ctx->state.entries[idx];                    // hit: hand back the live state
        slot = (slot + 1) & mask;                               // collide: advance to next slot
    }

    // miss: append a fresh entry, then insert it into the index
    if (ctx->state.count >= ctx->state.cap) {                   // entries array is full
        ctx->state.cap = ctx->state.cap ? ctx->state.cap * 2 : 64;  // double, or start at 64
        ctx->state.entries = (WidgetState*)realloc(ctx->state.entries,
                                sizeof(WidgetState) * ctx->state.cap);  // grow the array
    }
    if ((ctx->state.count + 1) * 2 > ctx->state.index_cap) {    // load factor would exceed 0.5
        state_index_grow(ctx);                                  // rehash: keeps probes short
        mask = (uint32_t)(ctx->state.index_cap - 1);            // recompute mask after growth
        slot = state_hash(id) & mask;                           // recompute starting slot
        while (ctx->state.index[slot] >= 0) slot = (slot + 1) & mask;  // find an empty slot
    }

    WidgetState* s = &ctx->state.entries[ctx->state.count];     // next free entry slot
    memset(s, 0, sizeof(*s));                                   // clear every field
    s->id = id;                                                 // bind to the widget id
    s->cursor = -1;                                             // no cursor override yet
    s->sel_anchor = -1;                                         // no active selection
    s->hover_row = -1;                                          // wk_tree: no row hovered
    s->seen = false;                                            // marked when the gc touches it
    ctx->state.index[slot] = ctx->state.count;                  // publish index -> entry mapping
    ctx->state.count++;                                         // advance the entry cursor
    return s;                                                   // return the fresh entry
}

// marks the state entry backing each live widget, recursively
static void state_gc_mark(UiContext* ctx, Widget* w) {
    if (!w) return;
    ui_state_get(ctx, w->id)->seen = true;                // touch creates or reuses the entry
    for (int i = 0; i < w->child_count; i++)
        state_gc_mark(ctx, w->children[i]);
}

// marks reachable state from the current tree root
void state_gc_mark_root(UiContext* ctx, Widget* root) {
    state_gc_mark(ctx, root);
}

// drops state entries no widget referenced this frame
void state_gc_sweep(UiContext* ctx) {
    int out = 0;
    for (int i = 0; i < ctx->state.count; i++) {
        WidgetState* s = &ctx->state.entries[i];
        if (s->seen) {
            s->seen = false;                              // clear for the next frame
            ctx->state.entries[out++] = *s;               // compact live entry forward
        } else {
            for (int j = 0; j < s->undo_count; j++) {
                free(s->undo_stack[j].removed);
                free(s->undo_stack[j].inserted);
            }
            for (int j = 0; j < s->redo_count; j++) {
                free(s->redo_stack[j].removed);
                free(s->redo_stack[j].inserted);
            }
            free(s->undo_stack);                          // release the undo history
            free(s->redo_stack);                          // release the redo history
            free(s->input_buf);                           // release the owned text buffer
            free(s->tab_anim_x);                          // release the tab animation
            free(s->tab_anim_w);
            free(s->line_starts);                         // release the line-start cache
        }
    }
    ctx->state.count = out;                               // truncate the tail

    // rebuild the index after compaction so lookups stay consistent
    if (ctx->state.index) {
        for (int i = 0; i < ctx->state.index_cap; i++)
            ctx->state.index[i] = -1;                     // clear all slots
        uint32_t mask = (uint32_t)(ctx->state.index_cap - 1);
        for (int i = 0; i < ctx->state.count; i++) {
            uint32_t slot = state_hash(ctx->state.entries[i].id) & mask;
            while (ctx->state.index[slot] >= 0) slot = (slot + 1) & mask;
            ctx->state.index[slot] = i;
        }
    }
}

// true while any state entry still has a scroll offset to ease toward its target
bool ui_animating(UiContext* ctx) {
    if (ctx->tooltip_shown_id &&
        ((ctx->tooltip_closing && ctx->tooltip_anim_t > 0.0) ||
         (!ctx->tooltip_closing && ctx->tooltip_anim_t < 1.0)))
        return true;                                       // tooltip fading in or out
    for (int i = 0; i < ctx->state.count; i++) {
        WidgetState* s = &ctx->state.entries[i];
        if (s->scroll_y != s->scroll_target) return true;  // still moving
        if (s->tab_anim_init) return true;                 // tab strip easing
        if (!ctx->tooltip_shown_id &&
            s->id == ctx->hovered_id && s->tooltip_hover_start > 0)
            return true;                                   // tooltip timer running
    }
    for (int i = 0; i < ctx->notif_count; i++) {
        UiNotification* n = ctx->notifs[i];
        if (n->closing && n->anim_t > 0.0) return true;    // sliding out
        if (!n->closing && n->anim_t < 1.0) return true;   // sliding in
    }
    if (ctx->dialog.active) {                              // dialog fade in or out
        if (ctx->dialog.closing && ctx->dialog.anim_t > 0.0) return true;
        if (!ctx->dialog.closing && ctx->dialog.anim_t < 1.0) return true;
    }
    return false;                                          // all settled
}

// true while the main window animates
bool ui_animating_main(UiContext* ctx) {
    // pending damage alone does not arm the pacing clock
    if (ctx->dialog.active) {                              // dialog fade repaints us
        if (ctx->dialog.closing && ctx->dialog.anim_t > 0.0) return true;
        if (!ctx->dialog.closing && ctx->dialog.anim_t < 1.0) return true;
    }
    if (ctx->tooltip_shown_id &&
        ((ctx->tooltip_closing && ctx->tooltip_anim_t > 0.0) ||
         (!ctx->tooltip_closing && ctx->tooltip_anim_t < 1.0)))
        return true;                                       // tooltip fade repaints us
    for (int i = 0; i < ctx->state.count; i++) {
        WidgetState* s = &ctx->state.entries[i];
        if (s->scroll_y != s->scroll_target) return true;  // still scrolling
        if (s->tab_anim_init) return true;                 // tab strip easing
        if (s->btn.v != s->btn.to) return true;            // button/checkbox scaling
    }
    if (ui_menubar_animating(ctx)) return true;            // menu pop-in / pop-out
    // Notification popups are separate native windows, but their animation
    // ticks are driven by sinter_ui_pump. Keep the display-clock pacing armed
    // while any notification is moving instead of falling back to idle polling.
    for (int i = 0; i < ctx->notif_count; i++) {
        UiNotification* n = ctx->notifs[i];
        if (n->closing && n->anim_t > 0.0) return true;     // sliding out
        if (!n->closing && n->anim_t < 1.0) return true;    // sliding in
    }
    return false;                                          // nothing main repaints
}

// true while a tooltip timer is pending for the hovered widget
bool ui_tooltip_timer_pending(UiContext* ctx) {
    if (ctx->tooltip_shown_id) return false;               // already shown
    for (int i = 0; i < ctx->state.count; i++) {
        WidgetState* s = &ctx->state.entries[i];
        if (s->id == ctx->hovered_id && s->tooltip_hover_start > 0)
            return true;                                   // waiting to fire
    }
    return false;
}

// advances time-based widget state
void ui_tick(UiContext* ctx, double dt) {
    if (dt <= 0.0) return;                               // no time passed
    if (dt > 0.25) dt = 0.25;                            // clamp after a long pause

    // tooltip: fire the pending timer, or drop a stale one
    {
        double now = sinter_ui_monotonic_seconds();
        if (ctx->tooltip_shown_id) {
            // a shown tooltip is only valid while its widget is alive and visible
            bool found = false;
            for (int i = 0; i < ctx->pool_used; i++)
                if (ctx->pool[i].id == ctx->tooltip_shown_id &&
                    ctx->pool[i].visible &&
                    ctx->pool[i].tooltip.len > 0) {
                    found = true;
                    break;
                }
            if (!found) ui_tooltip_hide(ctx);                     // damages its own old rect
        } else if (ctx->hovered_id &&
                   !ctx->context_menu.active &&
                   !ctx->dialog.active) {
            // pending timer for the hovered widget?
            WidgetState* s = NULL;
            for (int i = 0; i < ctx->state.count; i++)
                if (ctx->state.entries[i].id == ctx->hovered_id) {
                    s = &ctx->state.entries[i];
                    break;
                }
            if (s && s->tooltip_hover_start > 0) {
                Widget* hw = NULL;
                for (int i = 0; i < ctx->pool_used; i++)
                    if (ctx->pool[i].id == ctx->hovered_id) {
                        hw = &ctx->pool[i];
                        break;
                    }
                if (hw && hw->visible && hw->tooltip.len > 0) {
                    float delay = hw->tooltip_delay > 0
                                ? hw->tooltip_delay
                                : UI_TOOLTIP_DELAY_DEFAULT;
                    if (now - s->tooltip_hover_start >= delay) {
                        ctx->tooltip_shown_id = ctx->hovered_id;
                        ctx->tooltip_x = ctx->input.x;
                        ctx->tooltip_y = ctx->input.y;
                        // start the fade-in from invisible
                        ctx->tooltip_closing    = false;
                        ctx->tooltip_anim_from  = 0.0;
                        ctx->tooltip_anim_t     = 0.0;
                        ctx->tooltip_anim_start = now;
                        // the tooltip sits above the tree: damage exactly its rect
                        int tx, ty, tw, th;
                        if (ui_tooltip_rect(ctx, &tx, &ty, &tw, &th))
                            ui_overlay_damage_add(ctx, tx, ty, tw, th);
                        ctx->redraw_needed = true;
                    }
                }
            }
        }
        ui_tooltip_tick(ctx, now);                         // advance the show/hide fade
    }

    // ease every scroll offset toward its target with the closed-form trajectory
    {
        const double RATE = 28.0;                            // ~36 ms time constant
        double now = sinter_ui_monotonic_seconds();
        for (int i = 0; i < ctx->state.count; i++) {
            WidgetState* s = &ctx->state.entries[i];
            if (s->scroll_target != s->scroll_last_target) {
                s->scroll_last_target = s->scroll_target;    // input: re-anchor now
                s->scroll_anchor_t    = now;
                s->scroll_anchor_v    = s->scroll_y;
            }
            if (s->scroll_y == s->scroll_target) continue;   // already settled
            double t = now - s->scroll_anchor_t;
            if (t <= 0.0) continue;                           // anchored this tick
            if (t > 1.0) {
                s->scroll_y = s->scroll_target;              // tail cutoff: settled
                continue;
            }
            double v = s->scroll_target +
                       (s->scroll_anchor_v - s->scroll_target) * exp(-RATE * t);
            if (fabs(v - s->scroll_target) < 0.5)
                v = s->scroll_target;                        // snap the asymptotic tail
            s->scroll_y = v;
        }
    }

    // publish animated offsets onto the live widgets and flag one relayout
    bool moved = false;
    for (int i = 0; i < ctx->state.count; i++) {
        WidgetState* s = &ctx->state.entries[i];
        for (int j = 0; j < ctx->pool_used; j++) {
            if (ctx->pool[j].id == s->id && ctx->pool[j].scroll_y != s->scroll_y) {
                ctx->pool[j].scroll_y = s->scroll_y;     // mirror for this frame's layout
                moved = true;
                break;
            }
        }
    }
    if (moved) {
        ctx->geometry_dirty = true;                      // scroll containers moved
        ctx->redraw_needed  = true;                      // schedule a repaint
    }

    // button and checkbox scale: quick dip on press, softer rise on hover and release
    {
        double now = sinter_ui_monotonic_seconds();
        for (int i = 0; i < ctx->pool_used; i++) {
            Widget* w = &ctx->pool[i];
            if (w->kind != WK_BUTTON && w->kind != WK_CHECKBOX) continue;
            WidgetState* s = ui_state_get(ctx, w->id);
            float to = w->disabled ? 0.0f : w->pressed ? -1.0f : w->hovered ? 1.0f : 0.0f;
            float dur = to < 0.0f ? 0.10f : s->btn.to < 0.0f ? 0.28f : 0.20f;
            if (to == s->btn.to) dur = s->btn.dur;
            if (!ui_tween_step(&s->btn, to, dur, now)) continue;
            // the grown body reaches past the layout rect: damage that margin too
            int x  = (int)floorf(w->x + 0.5f), y  = (int)floorf(w->y + 0.5f);
            int ww = (int)floorf(w->w + 0.5f), hh = (int)floorf(w->h + 0.5f);
            int gx = UI_BTN_GROW_X, gy = UI_BTN_GROW_Y;
            if (w->kind == WK_CHECKBOX) {            // only the box moves
                y += (hh - UI_CB_SIZE) / 2;
                ww = hh = UI_CB_SIZE;
                gx = gy = UI_CB_GROW;
            }
            ui_overlay_damage_add(ctx, x - gx, y - gy, ww + 2 * gx, hh + 2 * gy);
            ctx->redraw_needed = true;
        }
        ui_menubar_tick(ctx, now);
    }

    // caret blink: only the focused widget has a phase
    if (ctx->focused_id) {
        WidgetState* s = ui_state_get(ctx, ctx->focused_id);
        double old_phase = s->blink_phase;               // remember for boundary detection
        s->blink_phase += dt;                            // advance the blink clock
        if (s->blink_phase >= 1.0) s->blink_phase -= 1.0;// wrap at one second
        if ((old_phase < 0.5) != (s->blink_phase < 0.5)) {// crossed the visibility edge
            ctx->redraw_needed = true;                   // schedule a repaint
            ctx->caret_blinked = true;                            // blit frames pay it
        }
    }

    // wk_tabs drag animation
    {
        bool tabs_moved = false;

        for (int i = 0; i < ctx->pool_used; i++) {
            Widget* w = &ctx->pool[i];
            if (w->kind != WK_TABS) continue;

            WidgetState* s = ui_state_get(ctx, w->id);
            int n = w->tab_count;
            if (n > 256) n = 256;
            if (n <= 0) { s->tab_anim_init = false; continue; }

            bool drag_active = (w->tab_drag_idx >= 0);

            // while a drag is active the tab under the cursor is drawn at the pointer position
            if (drag_active) tabs_moved = true;

            // start the animation on the first tick of a drag
            if (drag_active && !s->tab_anim_init) {
                free(s->tab_anim_x);
                free(s->tab_anim_w);
                s->tab_anim_x = (float*)calloc((size_t)n, sizeof(float));
                s->tab_anim_w = (float*)calloc((size_t)n, sizeof(float));
                s->tab_anim_n = n;
                s->tab_anim_init = true;

                int saved_idx = w->tab_drag_idx;
                int saved_tgt = w->tab_drag_target;
                w->tab_drag_idx    = -1;
                w->tab_drag_target = -1;

                float sx[256], sw[256];
                tabs_target_positions(ctx, w, sx, sw);
                for (int j = 0; j < n; j++) {
                    s->tab_anim_x[j] = sx[j];
                    s->tab_anim_w[j] = sw[j];
                }

                w->tab_drag_idx    = saved_idx;
                w->tab_drag_target = saved_tgt;

                tabs_moved = true;
            }

            if (!s->tab_anim_init) continue;

            // resize on tab count change (add / close) — just snap to layout
            if (s->tab_anim_n != n) {
                free(s->tab_anim_x);
                free(s->tab_anim_w);
                s->tab_anim_x = (float*)calloc((size_t)n, sizeof(float));
                s->tab_anim_w = (float*)calloc((size_t)n, sizeof(float));
                s->tab_anim_n = n;

                float sx[256], sw[256];
                tabs_target_positions(ctx, w, sx, sw);
                for (int j = 0; j < n; j++) {
                    s->tab_anim_x[j] = sx[j];
                    s->tab_anim_w[j] = sw[j];
                }
                tabs_moved = true;
            }

            // ease toward the current targets
            float tx[256], tw[256];
            tabs_target_positions(ctx, w, tx, tw);

            const float RATE = 32.0f;   // ~31 ms time constant
            float k = 1.0f - expf((float)-dt * RATE);

            bool settled = true;
            for (int j = 0; j < n; j++) {
                float dx = tx[j] - s->tab_anim_x[j];
                float dw = tw[j] - s->tab_anim_w[j];
                if (fabsf(dx) < 0.5f) s->tab_anim_x[j] = tx[j];
                else { s->tab_anim_x[j] += dx * k; settled = false; }
                if (fabsf(dw) < 0.5f) s->tab_anim_w[j] = tw[j];
                else { s->tab_anim_w[j] += dw * k; settled = false; }
            }

            if (!settled) tabs_moved = true;

            // mirror onto the live widget for the renderer
            w->tab_anim_x = s->tab_anim_x;
            w->tab_anim_w = s->tab_anim_w;
            w->tab_anim_n = s->tab_anim_n;

            // once the drag ends and the animation settles
            if (!drag_active && settled) {
                s->tab_anim_init = false;
                w->tab_anim_x = NULL;
                w->tab_anim_w = NULL;
                w->tab_anim_n = 0;
            }
        }

        if (tabs_moved) {
            ctx->redraw_needed = true;
            // the drag repaints the strip it happens in, not the window
            for (int i = 0; i < ctx->pool_used; i++) {
                Widget* tw = &ctx->pool[i];
                if (tw->kind != WK_TABS || !tw->visible) continue;
                int x  = (int)floorf(tw->x + 0.5f) - 2;
                int y  = (int)floorf(tw->y + 0.5f) - 2;
                int ww = (int)floorf(tw->w + 0.5f) + 4;
                if (tw->tab_drag_idx >= 0) {               // tab follows the pointer
                    x  = 0;                                // anywhere on this row
                    ww = ctx->win_w;
                }
                ui_overlay_damage_add(ctx, x, y, ww, UI_TABS_H + 4);
            }
        }
    }

    // text_area: keep the focused caret visible when the caret actually moves
    for (int i = 0; i < ctx->pool_used; i++) {
        Widget* w = &ctx->pool[i];
        if (w->kind != WK_TEXT_AREA || !w->focused) continue;
        WidgetState* s = ui_state_get(ctx, w->id);
        if (s->cursor != s->last_ensure_cursor) {
            s->last_ensure_cursor = s->cursor;
            text_area_ensure_visible(ctx, w);
        }
    }

    // notification fade and auto-close timers
    ui_notification_tick(ctx, dt);

    // dialog open/close animation + caret blink
    if (ctx->dialog.active) {
        UiDialog* d = &ctx->dialog;
        if (d->closing) {
            if (d->anim_t > 0.0) {
                d->anim_t -= dt / DLG_CLOSE_SEC;                 // fade out toward 0
                if (d->anim_t < 0.0) d->anim_t = 0.0;            // clamp: no negative phase
                ctx->redraw_needed = true;                       // schedule a repaint
                if (d->anim_t == 0.0) dialog_finish_close(ctx);  // fade done: emit + drop
            }
        } else if (d->anim_t < 1.0) {
            double now = sinter_ui_now_seconds();
            if (d->open_started_at == 0.0) {
                d->open_started_at = now;                        // anchor: don't advance yet
                ctx->redraw_needed = true;                       // make the next tick soon
            } else {
                double t = (now - d->open_started_at) / DLG_OPEN_SEC;
                if (t > 1.0) t = 1.0;                            // clamp: fully opaque
                if (t != d->anim_t) {
                    d->anim_t = t;
                    ctx->redraw_needed = true;                   // schedule a repaint
                }
            }
        }
        if (!d->closing && d->focused_field >= 0 && d->focused_field < d->field_count) {
            double old_phase = d->blink_phase;                   // remember for boundary detection
            d->blink_phase += dt;                                // advance the blink clock
            if (d->blink_phase >= 1.0) d->blink_phase -= 1.0;    // wrap at one second
            if ((old_phase < 0.5) != (d->blink_phase < 0.5)) {   // crossed the edge
                ctx->redraw_needed = true;                       // schedule a repaint
                ctx->caret_blinked = true;                                // blit frames pay it
            }
        }
    }
}
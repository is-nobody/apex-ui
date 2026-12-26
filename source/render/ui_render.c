// source/render/ui_render.c
// Widget renderer for the Sinter UI library
// https://github.com/is-nobody/sinter-ui
// MIT license

#include <stdlib.h>
#include "ui_render.h"
#include "ui_text.h"
#include "ui_widgets.h"
#include "ui_icon.h"
#include "ui_window.h"
#include <string.h>
#include <math.h>
#include <stdio.h>

// returns the font size used for a text-bearing widget kind
static float text_fs(WidgetKind k) { return k == WK_HEADING ? UI_FS_H1 : UI_FS_BODY; }

// returns the line height used for a text-bearing widget kind
static float text_lh(WidgetKind k) { return k == WK_HEADING ? UI_LINE_H + 8 : UI_LINE_H; }

// draws wrapped multi-line text using the line breakdown cached by wrap_measure during layout
static void draw_wrapped(UiContext* ctx, Widget* w, int x, int y, int width, uint32_t color) {
    (void)width;                                        // lines were wrapped for this width at layout
    if (!ctx->font) return;                             // no font: nothing to draw
    const char* s = w->text.ptr;
    if (!s || w->line_count == 0) return;               // no cached breakdown: nothing to draw

    float size = text_fs(w->kind);                      // font size for this widget kind
    float lh   = text_lh(w->kind);                      // line height for this widget kind
    float ly   = (float)y + lh - 4;                     // first baseline
    for (int i = 0; i < w->line_count; i++) {
        int a = w->line_starts[i];
        int b = w->line_ends[i];
        if (b > a)                                      // empty ranges (leading indents) draw nothing
            ui_draw_text_at(ctx, (float)x, ly, s + a, b - a, size, color);
        ly += lh;                                       // advance to the next baseline
    }
}

// paints a button body and label into the given rect
static void draw_button(UiContext* ctx, Widget* w, int x, int y, int ww, int hh, float scale) {
        uint32_t bg = UI_C_ACCENT;                // default button background
    if (w->disabled) bg = UI_C_DIS_BG;        // greyed when disabled
    else if (w->pressed) bg = UI_C_ACCENT_A;  // brighter while pressed
    else if (w->hovered) bg = UI_C_ACCENT_H;  // slightly brighter on hover
    ui_painter_fill_round(x, y, ww, hh, UI_RADIUS, bg);
    ui_painter_stroke_round(x, y, ww, hh, UI_RADIUS, UI_C_BORDER_S);
    uint32_t tc = w->disabled ? UI_C_DIS_FG : UI_C_ACCENT_T;
    float fs = UI_FS_BODY * scale;
    float tw = 0;
    int icon_sz = 0;
    if (w->icon_id >= 0) {                    // optional leading glyph
        icon_sz = (int)(w->icon_size > 0 ? w->icon_size
                                       : UI_ICON_DEFAULT_SIZE);
        if (icon_sz > hh - 6) icon_sz = hh - 6;
        if (icon_sz < 8)      icon_sz = 8;
        icon_sz = (int)lroundf(icon_sz * scale);
        if (w->text.len > 0 && ctx->font)
            tw = ui_text_measure_cached(ctx, w->text.ptr, w->text.len, fs);
    } else if (ctx->font) {
        tw = ui_text_measure_cached(ctx, w->text.ptr, w->text.len, fs);
    }
    float content_w = tw + (icon_sz ? icon_sz + 6 : 0);
    float cx = x + (ww - content_w) * 0.5f;   // center the whole content run
    if (icon_sz) {                            // glyph left of the label
        int iy = y + (hh - icon_sz) / 2;
        uint32_t ic = w->disabled ? UI_C_DIS_FG : UI_C_ACCENT_T;
        ui_icon_blit(w->icon_id, (int)cx, iy, icon_sz, ic);
        cx += icon_sz + 6;
    }
    float base = y + (hh + fs * 0.7f) * 0.5f;  // vertically center the cap height
    ui_draw_text_at(ctx, cx, base, w->text.ptr, w->text.len, fs, tc);
}

// scales the button about its centre: resampled while moving (smooth, subpixel),
// drawn natively once settled (crisp text)
static void draw_button_scaled(UiContext* ctx, Widget* w, int x, int y, int ww, int hh) {
    UiTween* t = &ui_state_get(ctx, w->id)->btn;
    float reach = ww > UI_BTN_REF_W ? UI_BTN_REF_W / ww : 1.0f;
    float s = 1.0f + t->v * reach * (t->v > 0 ? UI_BTN_HOVER_SCALE : UI_BTN_PRESS_SCALE);

    if (t->v != t->to && ww > 0 && hh > 0) {
        uint32_t* img = (uint32_t*)malloc((size_t)ww * (size_t)hh * 4);
        if (img) {
            ui_painter_target_begin(img, ww, hh);
            ui_painter_fill_rect(0, 0, ww, hh, UI_C_BG);
            draw_button(ctx, w, 0, 0, ww, hh, 1.0f);
            ui_painter_target_end();
            ui_layer_draw(img, 0, x, y, ww, hh, UI_RADIUS,
                          x + ww * 0.5f, y + hh * 0.5f, s, 0.0f, 1.0f);
            free(img);
            return;
        }
    }
    int gx = (int)lroundf(ww * (s - 1.0f) * 0.5f);
    int gy = (int)lroundf(hh * (s - 1.0f) * 0.5f);
    draw_button(ctx, w, x - gx, y - gy, ww + 2 * gx, hh + 2 * gy, s);
}

// paints the checkbox box, with its checkmark when checked, at (bx, by)
static void draw_checkbox_box(Widget* w, int bx, int by, uint32_t fill) {
    int sz = UI_CB_SIZE;
    ui_painter_fill_round(bx, by, sz, sz, UI_RADIUS_SM, fill);
    ui_painter_stroke_round(bx, by, sz, sz, UI_RADIUS_SM,
                            w->checked ? UI_C_BORDER_S : UI_C_BORDER);
    // blit a precomputed 12x8 coverage blob
    if (w->checked) blit_checkmark_shared(bx + 2, by + 4, UI_C_ACCENT_T);
}

// scales the box about its centre. Unlike the button it stays resampled while
// held at a scale: the checkmark is a fixed bitmap and would snap back otherwise
static void draw_checkbox_scaled(UiContext* ctx, Widget* w, int bx, int by) {
    UiTween* t = &ui_state_get(ctx, w->id)->btn;
    uint32_t fill = w->checked ? (w->hovered ? UI_C_ACCENT_H : UI_C_ACCENT)
                               : (w->hovered ? UI_C_PANEL_ALT : UI_C_INPUT_BG);
    if (t->v == 0.0f) {                                  // at rest: paint natively
        draw_checkbox_box(w, bx, by, fill);
        return;
    }

    float s = 1.0f + t->v * (t->v > 0 ? UI_CB_HOVER_SCALE : UI_CB_PRESS_SCALE);
    uint32_t img[UI_CB_SIZE * UI_CB_SIZE];
    ui_painter_target_begin(img, UI_CB_SIZE, UI_CB_SIZE);
    // corners take the box colour, so no fringe shows on any parent background
    ui_painter_fill_rect(0, 0, UI_CB_SIZE, UI_CB_SIZE, fill);
    draw_checkbox_box(w, 0, 0, fill);
    ui_painter_target_end();
    ui_layer_draw(img, 0, bx, by, UI_CB_SIZE, UI_CB_SIZE, UI_RADIUS_SM,
                  bx + UI_CB_SIZE * 0.5f, by + UI_CB_SIZE * 0.5f, s, 0.0f, 1.0f);
}

// recursively draws a widget and all of its visible children
static void draw_widget(UiContext* ctx, Widget* w, const DamageRect* d) {
    if (!w || !w->visible) return;      // nothing to draw

    // fast reject
    if (d) {
        // widened by the button growth so a scaled button is never culled
        if (w->bbox_x1 + UI_BTN_GROW_X <= d->x || w->bbox_x0 - UI_BTN_GROW_X >= d->x + d->w ||
            w->bbox_y1 + UI_BTN_GROW_Y <= d->y || w->bbox_y0 - UI_BTN_GROW_Y >= d->y + d->h)
            return;
    }

    int x  = (int)floorf(w->x + 0.5f);  // rounded pixel coordinates
    int y  = (int)floorf(w->y + 0.5f);
    int ww = (int)floorf(w->w + 0.5f);
    int hh = (int)floorf(w->h + 0.5f);

    bool draw_self = true;
    if (d) {
        int wx1 = x + ww;
        int wy1 = y + hh;
        int gx = w->kind == WK_BUTTON ? UI_BTN_GROW_X
               : w->kind == WK_CHECKBOX ? UI_CB_GROW : 0;
        int gy = w->kind == WK_BUTTON ? UI_BTN_GROW_Y
               : w->kind == WK_CHECKBOX ? UI_CB_GROW : 0;
        if (wx1 + gx <= d->x || x - gx >= d->x + d->w ||
            wy1 + gy <= d->y || y - gy >= d->y + d->h) {
            draw_self = false;
        }
    }

    // a scroll container always clips its children to its viewport
    bool clip_pushed = false;
    if ((w->kind == WK_VSCROLL || w->kind == WK_HSCROLL) && ww > 0 && hh > 0) {
        if (w->kind == WK_VSCROLL) {
            int has_sb = w->content_h > (float)hh;
            int content_w = has_sb ? ww - UI_SCROLL_W : ww;   // scrollbar steals width
            if (content_w < 1) content_w = 1;
            ui_painter_push_clip(x, y, content_w, hh);
        } else {
            int has_sb = w->content_h > (float)ww;
            int content_h = has_sb ? hh - UI_SCROLL_W : hh;  // scrollbar steals height
            if (content_h < 1) content_h = 1;
            ui_painter_push_clip(x, y, ww, content_h);
        }
        clip_pushed = true;
    }

    if (draw_self && ww > 0 && hh > 0) {
        if (w->focused && (w->kind == WK_INPUT || w->kind == WK_DROPDOWN)) {
            ui_painter_stroke_round(x-2, y-2, ww+4, hh+4, UI_RADIUS+2, UI_C_FOCUS);
        }

        switch (w->kind) {
            case WK_TEXT:
                draw_wrapped(ctx, w, x, y, ww, UI_C_FG);  // plain body text
                break;
            case WK_HEADING:
                draw_wrapped(ctx, w, x, y, ww, UI_C_FG);  // heading text uses a larger size
                break;
            case WK_BUTTON: {
                draw_button_scaled(ctx, w, x, y, ww, hh);
                break;
            }
            case WK_CHECKBOX: {
                int sz = UI_CB_SIZE;                        // box side length
                int bx = x, by = y + (hh - sz)/2;           // vertically centered box

                draw_checkbox_scaled(ctx, w, bx, by);

                float fs = UI_FS_BODY;
                // center the label on the widget instead of pinning it to the bottom
                float base = y + (hh + fs * 0.7f) * 0.5f;
                ui_draw_text_at(ctx, (float)(bx + sz + 8), base,
                             w->text.ptr, w->text.len, fs, UI_C_FG);  // label to the right of the box
                break;
            }
            case WK_INPUT: {
                ui_painter_fill_round(x, y, ww, hh, UI_RADIUS, UI_C_INPUT_BG);  // input background
                ui_painter_stroke_round(x, y, ww, hh, UI_RADIUS, UI_C_BORDER);  // outline
                float fs = UI_FS_BODY;
                float base = y + (hh + fs * 0.7f) * 0.5f;   // vertically centered text baseline

                WidgetState* s = ui_state_get(ctx, w->id);

                // the persistent cursor and anchor can point past the descriptor's text for one frame
                int lim = w->input_value.len;
                int cur_off = s->cursor < 0 ? lim : s->cursor;
                if (cur_off > lim) cur_off = lim;
                int anc_off = s->sel_anchor < 0 ? lim : s->sel_anchor;
                if (anc_off > lim) anc_off = lim;

                // selection highlight goes under the text so glyphs sit on top
                if (w->focused && anc_off != cur_off) {
                    int a = anc_off < cur_off ? anc_off : cur_off;
                    int b = anc_off < cur_off ? cur_off : anc_off;
                    float x0 = x + 8.0f;
                    float x1 = x + 8.0f;
                    if (ctx->font) {
                        x0 += ui_text_measure_cached(ctx, w->input_value.ptr, a, fs);
                        x1 += ui_text_measure_cached(ctx, w->input_value.ptr, b, fs);
                    }
                    ui_painter_fill_rect((int)x0, y + 5, (int)(x1 - x0), hh - 10, UI_C_SEL_BG);
                }

                ui_draw_text_at(ctx, (float)(x + 8), base, w->input_value.ptr,
                             w->input_value.len, fs, UI_C_FG);

                if (w->focused) {                           // draw the caret when focused
                    if (s->blink_phase < 0.5) {             // visible half of the blink cycle
                        float cx = x + 8;
                        if (ctx->font) cx += ui_text_measure_cached(ctx, w->input_value.ptr, cur_off, fs);
                        ui_painter_fill_rect((int)cx, y + 6, 1, hh - 12, UI_C_FG);
                    }
                }
                break;
            }
            case WK_NUMBER_INPUT: {
                int bw = 24;
                int fw = ww - bw * 2;
                if (fw < 10) fw = 10; // safety fallback

                int cx = x;

                // overall container
                ui_painter_fill_round(x, y, ww, hh, UI_RADIUS, UI_C_PANEL_ALT);

                // fill the middle input area
                ui_painter_fill_rect(x + bw, y + 1, fw, hh - 2, UI_C_INPUT_BG);

                // draw the inner vertical separators
                ui_painter_fill_rect(x + bw, y + 1, 1, hh - 2, UI_C_BORDER);
                ui_painter_fill_rect(x + ww - bw - 1, y + 1, 1, hh - 2, UI_C_BORDER);

                // draw the single outer outline
                ui_painter_stroke_round(x, y, ww, hh, UI_RADIUS, UI_C_BORDER);

                // [-] button graphic
                ui_painter_fill_rect(x + 7, y + hh / 2, 10, 1, UI_C_FG_DIM); // minus line

                // [+] button graphic
                int rx = x + ww - bw;
                ui_painter_fill_rect(rx + 7, y + hh / 2, 10, 1, UI_C_FG_DIM); // plus horizontal
                ui_painter_fill_rect(rx + 12, y + hh / 2 - 5, 1, 10, UI_C_FG_DIM); // plus vertical

                // input field text
                cx += bw;
                float fs = UI_FS_BODY;
                float base = y + (hh + fs * 0.7f) * 0.5f;

                WidgetState* s = ui_state_get(ctx, w->id);
                int lim = w->input_value.len;
                int cur_off = s->cursor < 0 ? lim : s->cursor;
                if (cur_off > lim) cur_off = lim;
                int anc_off = s->sel_anchor < 0 ? lim : s->sel_anchor;
                if (anc_off > lim) anc_off = lim;

                if (w->focused && anc_off != cur_off) {
                    int a = anc_off < cur_off ? anc_off : cur_off;
                    int b = anc_off < cur_off ? cur_off : anc_off;
                    float x0 = cx + 8.0f;
                    float x1 = cx + 8.0f;
                    if (ctx->font) {
                        x0 += ui_text_measure_cached(ctx, w->input_value.ptr, a, fs);
                        x1 += ui_text_measure_cached(ctx, w->input_value.ptr, b, fs);
                    }
                    ui_painter_fill_rect((int)x0, y + 5, (int)(x1 - x0), hh - 10, UI_C_SEL_BG);
                }

                ui_draw_text_at(ctx, (float)(cx + 8), base, w->input_value.ptr, w->input_value.len, fs, UI_C_FG);

                if (w->focused && s->blink_phase < 0.5) {
                    float tx = cx + 8;
                    if (ctx->font) tx += ui_text_measure_cached(ctx, w->input_value.ptr, cur_off, fs);
                    ui_painter_fill_rect((int)tx, y + 6, 1, hh - 12, UI_C_FG);
                }
                break;
            }
            case WK_TEXT_AREA: {
                float fs = UI_FS_BODY;
                int   lh = UI_LINE_H;
                int pad_x = 8;
                int pad_y = 6;
                if (w->bare) {
                    pad_x = 12;
                    pad_y = 8;
                }
                int inner_h = hh - pad_y * 2;
                if (inner_h < lh) inner_h = lh;

                WidgetState* s = ui_state_get(ctx, w->id);
                const char* buf = w->input_value.ptr;
                int len = w->input_value.len;
                ta_line_cache_ensure(s, buf, len);
                int line_count = s->line_count;
                if (line_count < 1) line_count = 1;

                int cur = s->cursor < 0 ? len : s->cursor;
                if (cur > len) cur = len;
                int cursor_line = ta_line_cache_find(s, cur);

                int gutter_w = ta_gutter_width(ctx, w, pad_x); // uses pad_x now
                int content_h = line_count * lh;
                bool has_sb   = content_h > inner_h;
                int  sb_w     = has_sb ? UI_SCROLL_W : 0;

                if (!w->bare) {
                    ui_painter_fill_round(x, y, ww, hh, UI_RADIUS, UI_C_INPUT_BG);
                    ui_painter_stroke_round(x, y, ww, hh, UI_RADIUS, UI_C_BORDER);
                    if (w->focused)
                        ui_painter_stroke_round(x-2, y-2, ww+4, hh+4, UI_RADIUS+2, UI_C_FOCUS);
                } else {
                    ui_painter_fill_rect(x, y, ww, hh, UI_C_BG);
                }

                if (w->gutter) {
                    ui_painter_fill_rect(x + 1, y + 1, gutter_w, hh - 2, UI_C_GUTTER_BG);
                }

                int anc = s->sel_anchor < 0 ? len : s->sel_anchor;
                if (anc > len) anc = len;
                double scroll = w->scroll_y;

                int sel_start = anc < cur ? anc : cur;
                int sel_end   = anc < cur ? cur : anc;
                bool has_sel  = (sel_start < sel_end);

                int scroll_i = (int)scroll;
                if (scroll_i < 0) scroll_i = 0;

                // the first line whose band still reaches into the viewport
                int first_visible = 0;
                {
                    int numer = scroll_i - pad_y - lh + 1;
                    if (numer > 0) first_visible = (numer + lh - 1) / lh;
                }
                if (first_visible < 0) first_visible = 0;
                if (first_visible > s->line_count) first_visible = s->line_count;

                int last_visible = first_visible + (inner_h / lh) + 2;
                if (last_visible > s->line_count) last_visible = s->line_count;

                // draw line numbers before pushing the text clip
                if (w->gutter) {
                    ui_painter_push_clip(x + 1, y + 1, ww - 2, hh - 2);
                    for (int li = first_visible; li < last_visible; li++) {
                        int ly = y + pad_y + li * lh - scroll_i;
                        char num_buf[32];
                        int nlen = snprintf(num_buf, sizeof(num_buf), "%d", li + 1);
                        float nw = ui_text_measure_cached(ctx, num_buf, nlen, UI_FS_SMALL);
                        float num_x = x + gutter_w - nw; // right-aligned within the gutter
                        float num_base = ly + (lh + UI_FS_SMALL * 0.7f) * 0.5f;
                        
                        uint32_t num_color = (w->focused && li == cursor_line) 
                                           ? UI_C_GUTTER_FG_ACT 
                                           : UI_C_GUTTER_FG;
                        ui_draw_text_at(ctx, num_x, num_base, num_buf, nlen, UI_FS_SMALL, num_color);
                    }
                    ui_painter_pop_clip();
                }

                ui_painter_push_clip(x + 1 + gutter_w, y + 1, ww - 2 - sb_w - gutter_w, hh - 2);

                int sel_first_line = 0, sel_last_line = -1;
                if (has_sel) {
                    sel_first_line = ta_line_cache_find(s, sel_start);
                    sel_last_line  = ta_line_cache_find(s, sel_end);
                }

                for (int li = first_visible; li < last_visible; li++) {
                    int line_start = s->line_starts[li];
                    int next_start = (li + 1 < s->line_count) ? s->line_starts[li + 1] : len;
                    int line_end   = next_start;
                    if (next_start > line_start && buf[next_start - 1] == '\n')
                        line_end = next_start - 1;

                    int ly = y + pad_y + li * lh - scroll_i;

                    if (has_sel && li >= sel_first_line && li <= sel_last_line) {
                        int s0 = sel_start > line_start ? sel_start : line_start;
                        int s1 = sel_end   < line_end   ? sel_end   : line_end;
                        if (s0 < s1) {
                            float x0 = x + pad_x + gutter_w + ui_text_measure_cached(ctx, buf + line_start, s0 - line_start, fs);
                            float x1 = x + pad_x + gutter_w + ui_text_measure_cached(ctx, buf + line_start, s1 - line_start, fs);
                            ui_painter_fill_rect((int)x0, ly, (int)(x1 - x0), lh, UI_C_SEL_BG);
                        }
                    }

                    if (line_end > line_start) {
                        float base = ly + (lh + fs * 0.7f) * 0.5f;
                        ui_draw_text_at(ctx, (float)(x + pad_x + gutter_w), base,
                                        buf + line_start, line_end - line_start,
                                        fs, UI_C_FG);
                    }
                }

                if (w->focused && s->blink_phase < 0.5) {
                    int cursor_line_start = s->line_starts[cursor_line];
                    float cx = x + pad_x + gutter_w +
                        ui_text_measure_cached(ctx, buf + cursor_line_start,
                                               cur - cursor_line_start, fs);
                    int cy = y + pad_y + cursor_line * lh - scroll_i;
                    if (cy + lh > y + 1 && cy < y + hh - 1)
                        ui_painter_fill_rect((int)cx, cy + 4, 1, lh - 6, UI_C_FG);
                }

                ui_painter_pop_clip();

                if (has_sb) {
                    int sb_x = x + ww - sb_w - 2;
                    ui_painter_fill_rect(sb_x, y + 2, sb_w, hh - 4, UI_C_SCROLL_T);
                    double maxs = content_h - inner_h;
                    double t = maxs > 0 ? scroll / maxs : 0;
                    if (t < 0) t = 0;
                    if (t > 1) t = 1;
                    int th = (int)((hh - 4) * (inner_h / (double)content_h));
                    if (th < 24) th = 24;
                    int ty = y + 2 + (int)(t * ((hh - 4) - th));
                    ui_painter_fill_round(sb_x + 2, ty + 2, sb_w - 4, th - 4,
                                          (sb_w - 4) / 2, UI_C_SCROLL_H);
                }
                break;
            }
            case WK_DROPDOWN: {
                ui_painter_fill_round(x, y, ww, hh, UI_RADIUS, UI_C_INPUT_BG);
                ui_painter_stroke_round(x, y, ww, hh, UI_RADIUS, UI_C_BORDER);
                float fs = UI_FS_BODY;
                float base = y + (hh + fs * 0.7f) * 0.5f;
                ui_draw_text_at(ctx, (float)(x + 8), base,
                             w->drop_value.ptr, w->drop_value.len, fs, UI_C_FG);
                int cx = x + ww - 14;
                int cy = y + hh / 2 - 2;
                for (int i = 0; i < 4; i++) {
                    ui_painter_fill_rect(cx + i,     cy + i, 1, 1, UI_C_FG_DIM);
                    ui_painter_fill_rect(cx + 6 - i, cy + i, 1, 1, UI_C_FG_DIM);
                }
                break;
            }
            case WK_TABLE: {
                int nc = w->table_col_count;
                if (nc <= 0) break;                         // empty table: nothing to draw
                if (nc > 64) nc = 64;                       // stack-array cap

                int nr = w->table_row_count;
                int row_h = UI_TABLE_ROW_H;
                int rows_drawn = (w->table_header ? 1 : 0) + nr;
                int total_h = rows_drawn * row_h;

                float cw[64];                               // resolved per-column widths
                table_resolve_widths(ctx, w, (float)ww, cw);

                ui_painter_fill_round(x, y, ww, total_h, UI_RADIUS_SM, UI_C_PANEL);   // body
                ui_painter_stroke_round(x, y, ww, total_h, UI_RADIUS_SM, UI_C_BORDER); // outline

                int cur = 0;                                // running row index

                if (w->table_header) {                      // header band
                    int hy = y;
                    ui_painter_fill_rect(x + 1, hy + 1, ww - 2, row_h, UI_C_PANEL_ALT);

                    float cx = (float)x;                    // running column x
                    for (int c = 0; c < nc; c++) {
                        TableColumn* col = &w->table_cols[c];
                        if (col->label.ptr && col->label.len > 0) {
                            float tw = ui_text_measure_cached(ctx, col->label.ptr,
                                                              col->label.len, UI_FS_BODY);
                            float tx = cx + UI_TABLE_CELL_PAD;                     // start-aligned
                            if (col->align == AL_END)         tx = cx + cw[c] - UI_TABLE_CELL_PAD - tw;
                            else if (col->align == AL_CENTER) tx = cx + (cw[c] - tw) * 0.5f;
                            float base = hy + (row_h + UI_FS_BODY * 0.7f) * 0.5f;  // vertically centered
                            ui_draw_text_at(ctx, tx, base, col->label.ptr, col->label.len,
                                            UI_FS_BODY, UI_C_FG);
                        }
                        cx += cw[c];
                        if (c < nc - 1)                     // column separator
                            ui_painter_fill_rect((int)cx, hy + 1, 1, row_h, UI_C_BORDER);
                    }
                    ui_painter_fill_rect(x + 1, hy + row_h, ww - 2, 1, UI_C_BORDER);  // header underline
                    cur++;
                }

                for (int r = 0; r < nr; r++) {              // body rows
                    int ry = y + cur * row_h;
                    // body rows keep the dark ui_c_panel fill from the table body above

                    float cx = (float)x;
                    for (int c = 0; c < nc; c++) {
                        Str cell = w->table_cells[(size_t)r * (size_t)nc + (size_t)c];
                        if (cell.ptr && cell.len > 0) {
                            TableColumn* col = &w->table_cols[c];
                            float tw = ui_text_measure_cached(ctx, cell.ptr, cell.len, UI_FS_BODY);
                            float tx = cx + UI_TABLE_CELL_PAD;
                            if (col->align == AL_END)         tx = cx + cw[c] - UI_TABLE_CELL_PAD - tw;
                            else if (col->align == AL_CENTER) tx = cx + (cw[c] - tw) * 0.5f;
                            float base = ry + (row_h + UI_FS_BODY * 0.7f) * 0.5f;
                            ui_draw_text_at(ctx, tx, base, cell.ptr, cell.len,
                                            UI_FS_BODY, UI_C_FG);
                        }
                        cx += cw[c];
                        if (c < nc - 1)                     // column separator
                            ui_painter_fill_rect((int)cx, ry, 1, row_h, UI_C_BORDER);
                    }
                    if (r < nr - 1)                         // row separator
                        ui_painter_fill_rect(x + 1, ry + row_h - 1, ww - 2, 1, UI_C_BORDER);
                    cur++;
                }
                break;
            }
            case WK_TREE:
                tree_render(ctx, w, x, y, ww, hh);
                break;
            case WK_STATUSBAR:
                ui_painter_fill_rect(x, y, ww, hh, UI_C_STATUSBAR_BG);
                ui_painter_fill_rect(x, y, ww, 1, UI_C_BORDER);  // top separator line
                break;
            case WK_STATUS_ITEM: {
                if (w->hovered)
                    ui_painter_fill_round(x + 2, y + 2, ww - 4, hh - 4, 3, UI_C_STATUSBAR_HOV);
                float fs = UI_FS_SMALL;
                float tw = ctx->font ? ui_text_measure_cached(ctx, w->text.ptr, w->text.len, fs) : w->text.len * 8.0f;
                float base = y + (hh + fs * 0.7f) * 0.5f;
                float tw_adj = tw;
                float tx = x + (ww - tw_adj) * 0.5f;
                if (w->icon_id >= 0) {                     // glyph replaces the caption
                    int isz = (int)(w->icon_size > 0 ? w->icon_size
                                                   : UI_STATUS_ICON_SIZE);
                    if (isz > hh - 2) isz = hh - 2;       // only trim if the box truly can't fit
                    if (isz < 8)     isz = 8;
                    int iy = y + (hh - isz) / 2;
                    tx = x + (ww - isz) * 0.5f;
                    if (w->text.len > 0 && ctx->font) {    // caption: icon left, text right
                        tx = x + (ww - (isz + 4 + tw)) * 0.5f;
                        ui_icon_blit(w->icon_id, (int)tx, iy, isz,
                                     w->disabled ? UI_C_DIS_FG : UI_C_FG);
                        ui_draw_text_at(ctx, (float)(tx + isz + 4), base,
                                        w->text.ptr, w->text.len, fs, UI_C_STATUSBAR_FG);
                    } else {
                        ui_icon_blit(w->icon_id, (int)tx, iy, isz,
                                     w->disabled ? UI_C_DIS_FG : UI_C_FG);
                    }
                    break;
                }
                ui_draw_text_at(ctx, tx, base, w->text.ptr, w->text.len, fs, UI_C_STATUSBAR_FG);
                break;
            }
            case WK_ICON: {
                // a standalone glyph: dimmed when disabled, dim grey until hovered
                float sz = w->icon_size > 0 ? w->icon_size : UI_ICON_DEFAULT_SIZE;
                if (sz > ww) sz = (float)ww;
                if (sz > hh) sz = (float)hh;
                int isz = (int)(sz + 0.5f);
                if (isz < 8) isz = 8;
                int ix = x + (ww - isz) / 2;
                int iy = y + (hh - isz) / 2;
                uint32_t ic = w->disabled ? UI_C_DIS_FG
                          : (w->hovered || w->pressed ? UI_C_FG : UI_C_FG_DIM);
                ui_icon_blit(w->icon_id, ix, iy, isz, ic);
                break;
            }
            case WK_TABS:
                tabs_render(ctx, w, x, y, ww, hh);
                break;
            case WK_SEPARATOR:
                ui_painter_fill_rect(x, y, ww, 1, UI_C_BORDER);  // 1px horizontal rule
                break;
            case WK_PANEL: {
                // rounded body: all four corners, same radius as WK_BUTTON
                ui_painter_fill_round(x, y, ww, hh, UI_RADIUS, UI_C_DOCK_BG);

                if (w->text.len > 0) {
                    // header background (highlight on hover)
                    int local_y = ctx->input.y - y;
                    bool header_hover = w->hovered && (local_y >= 0 && local_y < UI_DOCK_HEADER_H);
                    uint32_t hbg = header_hover ? UI_C_DOCK_HOV : UI_C_DOCK_HEADER;

                    // round only the top two corners of the header
                    ui_painter_push_clip(x, y, ww, UI_DOCK_HEADER_H);
                    ui_painter_fill_round(x, y, ww, UI_DOCK_HEADER_H + UI_RADIUS, UI_RADIUS, hbg);
                    ui_painter_pop_clip();

                    ui_painter_fill_rect(x, y + UI_DOCK_HEADER_H - 1, ww, 1, UI_C_BORDER);

                    // title text (small caps style)
                    char upper_buf[128];
                    int upper_len = w->text.len < 127 ? w->text.len : 127;
                    for (int i = 0; i < upper_len; i++) {
                        char c = w->text.ptr[i];
                        if (c >= 'a' && c <= 'z') c = c - 'a' + 'A';
                        upper_buf[i] = c;
                    }
                    upper_buf[upper_len] = 0;

                    float base = y + (UI_DOCK_HEADER_H + UI_FS_SMALL * 0.7f) * 0.5f;
                    ui_draw_text_at(ctx, (float)x + 12, base, upper_buf, upper_len, UI_FS_SMALL, UI_C_FG);

                    // close button (X)
                    int cx = x + ww - 18;
                    int cy = y + UI_DOCK_HEADER_H / 2 - 4;
                    uint32_t col = header_hover ? UI_C_FG : UI_C_FG_DIM;
                    blit_close_x_shared(cx, cy, col);
                }

                // border drawn last so it sits on top of both the header arc and the body arc
                ui_painter_stroke_round(x, y, ww, hh, UI_RADIUS, UI_C_BORDER);
                break;
            }
            case WK_SPACER:
                break;                                      // spacers draw nothing
            case WK_VSCROLL:
                break;                                      // clip already pushed above
            case WK_HSCROLL:
            case WK_VBOX:
            case WK_HBOX:
                break;                                      // pure containers: no own chrome
        }
    }

    for (int i = 0; i < w->child_count; i++)                // first pass: normal children
        if (!w->children[i]->on_top)
            draw_widget(ctx, w->children[i], d);

    for (int i = 0; i < w->child_count; i++)                // second pass: on-top overlay children
        if (w->children[i]->on_top)
            draw_widget(ctx, w->children[i], d);

    if (clip_pushed) ui_painter_pop_clip();                 // restore the clip after scroll children

    if (draw_self && w->kind == WK_VSCROLL) {
        if (w->content_h > (float)hh) {                     // scrollbar drawn last, above children
            int sb_x = x + ww - UI_SCROLL_W;
            ui_painter_fill_rect(sb_x, y, UI_SCROLL_W, hh, UI_C_SCROLL_T);   // track
            double maxs = w->content_h - hh;                // scrollable extent
            double t = maxs > 0 ? w->scroll_y / maxs : 0;
            int th = (int)(hh * (hh / w->content_h));       // thumb height proportional to viewport
            if (th < 24) th = 24;                           // enforce a minimum thumb size
            int ty = y + (int)(t * (hh - th));              // thumb position
            ui_painter_fill_round(sb_x+2, ty+2, UI_SCROLL_W-4, th-4,
                                  (UI_SCROLL_W-4)/2, UI_C_SCROLL_H);
        }
    }
    if (draw_self && w->kind == WK_HSCROLL) {
        if (w->content_h > (float)ww) {                     // horizontal scrollbar, above children
            int sb_y = y + hh - UI_SCROLL_W;
            ui_painter_fill_rect(x, sb_y, ww, UI_SCROLL_W, UI_C_SCROLL_T);   // track
            double maxs = w->content_h - ww;                // scrollable extent
            double t = maxs > 0 ? w->scroll_y / maxs : 0;
            int tw = (int)(ww * (ww / w->content_h));       // thumb width proportional to viewport
            if (tw < 24) tw = 24;                           // enforce a minimum thumb size
            int tx = x + (int)(t * (ww - tw));              // thumb position
            ui_painter_fill_round(tx+2, sb_y+2, tw-4, UI_SCROLL_W-4,
                                  (UI_SCROLL_W-4)/2, UI_C_SCROLL_H);
        }
    }
}

// paints open dropdowns on top of the tree, in pool order
static void draw_dropdown_popups(UiContext* ctx, const DamageRect* d) {
    for (int i = 0; i < ctx->pool_used; i++) {
        Widget* w = &ctx->pool[i];
        if (w->kind != WK_DROPDOWN || !w->drop_open || !w->visible) continue;
        if (w->drop_option_count == 0) continue;

        int x  = (int)floorf(w->x + 0.5f);
        int y  = (int)floorf(w->y + 0.5f);
        int ww = (int)floorf(w->w + 0.5f);
        int hh = (int)floorf(w->h + 0.5f);
        int dy = y + hh;
        int dh = w->drop_option_count * UI_INPUT_H;

        if (d) {
            if (x + ww <= d->x || x >= d->x + d->w ||
                dy + dh <= d->y || dy >= d->y + d->h) continue;
        }

        ui_painter_fill_round(x, dy, ww, dh, UI_RADIUS_SM, UI_C_PANEL);
        ui_painter_stroke_round(x, dy, ww, dh, UI_RADIUS_SM, UI_C_BORDER);

        for (int j = 0; j < w->drop_option_count; j++) {
            int oy = dy + j * UI_INPUT_H;
            bool hot = (ctx->input.x >= x && ctx->input.x < x + ww &&
                        ctx->input.y >= oy && ctx->input.y < oy + UI_INPUT_H);
            // flat full-width highlight, exactly like ui.list
            if (j == w->drop_selected)
                ui_painter_fill_rect(x + 1, oy, ww - 2, UI_INPUT_H, UI_C_ACCENT);
            else if (hot)
                ui_painter_fill_rect(x + 1, oy, ww - 2, UI_INPUT_H, UI_C_PANEL_ALT);
            float fs = UI_FS_BODY;
            float base = oy + (UI_INPUT_H + fs * 0.7f) * 0.5f;
            ui_draw_text_at(ctx, (float)(x + 8), base,
                         w->drop_options[j].ptr, w->drop_options[j].len,
                         fs, UI_C_FG);
        }
    }
}

// resolves the widget whose tooltip is shown plus its box; false when hidden
static bool tooltip_geometry(UiContext* ctx, Widget** out_w,
                             int* bx, int* by, int* bw, int* bh) {
    *out_w = NULL;
    if (!ctx->tooltip_shown_id || !ctx->font) return false;  // nothing shown

    Widget* w = NULL;
    for (int i = 0; i < ctx->pool_used; i++)
        if (ctx->pool[i].id == ctx->tooltip_shown_id &&
            ctx->pool[i].visible) {
            w = &ctx->pool[i];
            break;
        }
    if (!w || w->tooltip.len == 0) return false;              // widget gone or empty

    float fs = UI_FS_SMALL;
    float tw = ui_text_measure_cached(ctx, w->tooltip.ptr, w->tooltip.len, fs);

    *bw = (int)tw + UI_TOOLTIP_PAD_X * 2;
    *bh = (int)fs + UI_TOOLTIP_PAD_Y * 2 + 2;

    // below-right of the frozen cursor position
    *bx = ctx->tooltip_x + UI_TOOLTIP_OFFSET_X;
    *by = ctx->tooltip_y + UI_TOOLTIP_OFFSET_Y;

    // clamp to the window
    if (*bx + *bw > ctx->win_w - 4) *bx = ctx->win_w - 4 - *bw;
    if (*by + *bh > ctx->win_h - 4) *by = ctx->win_h - 4 - *bh;
    if (*bx < 4) *bx = 4;
    if (*by < 4) *by = 4;
    *out_w = w;
    return true;
}

// current tooltip rect; false when none is on screen
bool ui_tooltip_rect(UiContext* ctx, int* out_x, int* out_y, int* out_w, int* out_h) {
    Widget* w;
    return tooltip_geometry(ctx, &w, out_x, out_y, out_w, out_h);
}

// drops the tooltip immediately and erases exactly the box it occupied
static void tooltip_finish_hide(UiContext* ctx) {
    ctx->tooltip_shown_id   = 0;                              // hover timer re-arms later
    ctx->tooltip_closing    = false;
    ctx->tooltip_anim_t     = 0.0;
    ctx->tooltip_anim_from  = 0.0;
    ctx->tooltip_anim_start = 0.0;
    if (ctx->tooltip_last_valid) {                            // erase exactly the old box
        ui_overlay_damage_add(ctx, ctx->tooltip_last_x, ctx->tooltip_last_y,
                              ctx->tooltip_last_w, ctx->tooltip_last_h);
        ctx->tooltip_last_valid = false;
    }
    ctx->redraw_needed = true;                                // old box repaints next frame
}

// requests a hide: fades the shown tooltip out, or snaps it away when there is
// nothing left to fade (already closing, never visible, or its widget is gone)
void ui_tooltip_hide(UiContext* ctx) {
    if (!ctx->tooltip_shown_id) return;                       // already hidden
    if (ctx->tooltip_closing) return;                         // already fading out: let it finish
    int tx, ty, tw, th;
    bool renderable = ui_tooltip_rect(ctx, &tx, &ty, &tw, &th);
    if (ctx->tooltip_anim_t <= 0.0 || !renderable) {
        tooltip_finish_hide(ctx);                             // nothing to fade: snap
        return;
    }
    ctx->tooltip_closing    = true;                           // ease back down to 0
    ctx->tooltip_anim_from  = ctx->tooltip_anim_t;
    ctx->tooltip_anim_start = sinter_ui_monotonic_seconds();
    ctx->redraw_needed      = true;
}

// advances the tooltip fade and damages its box while the opacity moves
void ui_tooltip_tick(UiContext* ctx, double now) {
    if (!ctx->tooltip_shown_id) return;                       // nothing on screen

    // a closing tooltip whose widget vanished mid-fade has nothing left to draw
    if (ctx->tooltip_closing) {
        int tx, ty, tw, th;
        if (!ui_tooltip_rect(ctx, &tx, &ty, &tw, &th)) {
            tooltip_finish_hide(ctx);
            return;
        }
    }

    double dur    = ctx->tooltip_closing ? UI_TOOLTIP_FADE_OUT_SEC
                                         : UI_TOOLTIP_FADE_IN_SEC;
    double target = ctx->tooltip_closing ? 0.0 : 1.0;
    double t = (now - ctx->tooltip_anim_start) / dur;
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;
    // phase-appropriate progress: the entrance pops in promptly and settles
    // (ease-out), the exit holds its alpha briefly and then releases smoothly
    // (smoothstep). Driving the exit with ease-out collapsed half the opacity
    // in the first frame, so the fade-out read as an instant blink.
    double k = ctx->tooltip_closing
             ? (double)t * (double)t * (3.0 - 2.0 * (double)t)   // smoothstep
             : (double)ui_ease_out((float)t);                    // entrance curve
    double a = ctx->tooltip_anim_from + (target - ctx->tooltip_anim_from) * k;
    if (a < 0.0) a = 0.0;
    if (a > 1.0) a = 1.0;
    bool changed = (a != ctx->tooltip_anim_t);
    ctx->tooltip_anim_t = a;

    if (ctx->tooltip_closing && (t >= 1.0 || a <= 0.0)) {
        tooltip_finish_hide(ctx);                             // fade-out done: erase + drop
        return;
    }
    if (changed) {
        int tx, ty, tw, th;
        if (ui_tooltip_rect(ctx, &tx, &ty, &tw, &th))
            ui_overlay_damage_add(ctx, tx, ty, tw, th);       // repaint under the fade
        ctx->redraw_needed = true;
    }
}

// paints the tooltip body and label with the top-left at (bx, by)
static void tooltip_paint(UiContext* ctx, Widget* w, int bx, int by, int bw, int bh) {
    ui_painter_fill_round(bx, by, bw, bh, UI_TOOLTIP_RADIUS, UI_C_TOOLTIP_BG);
    ui_painter_stroke_round(bx, by, bw, bh, UI_TOOLTIP_RADIUS, UI_C_TOOLTIP_BORDER);

    // clip the text to the box so long strings never spill
    ui_painter_push_clip(bx + UI_TOOLTIP_PAD_X, by + UI_TOOLTIP_PAD_Y,
                         bw - 2 * UI_TOOLTIP_PAD_X,
                         bh - 2 * UI_TOOLTIP_PAD_Y);

    float tx   = (float)(bx + UI_TOOLTIP_PAD_X);
    float base = by + (bh + UI_FS_SMALL * 0.7f) * 0.5f;
    ui_draw_text_at(ctx, tx, base, w->tooltip.ptr, w->tooltip.len,
                    UI_FS_SMALL, UI_C_TOOLTIP_FG);

    ui_painter_pop_clip();
}

// paints the active tooltip above the tree, menubar and context menu
void ui_tooltip_render(UiContext* ctx) {
    Widget* w;
    int bx, by, bw, bh;
    if (!tooltip_geometry(ctx, &w, &bx, &by, &bw, &bh)) return;  // nothing to draw

    // remember the box so hiding can damage exactly this rect
    ctx->tooltip_last_x = bx;  ctx->tooltip_last_y = by;
    ctx->tooltip_last_w = bw;  ctx->tooltip_last_h = bh;
    ctx->tooltip_last_valid = true;

    float alpha = (float)ctx->tooltip_anim_t;
    if (alpha <= 0.0f) return;                                // invisible this frame

    if (alpha >= 1.0f) {                                      // settled: crisp native paint
        tooltip_paint(ctx, w, bx, by, bw, bh);
        return;
    }

    // fading: render the body to an offscreen layer and composite it at alpha
    uint32_t* img = (uint32_t*)malloc((size_t)bw * (size_t)bh * 4);
    if (!img) {                                               // oom: fall back to native
        tooltip_paint(ctx, w, bx, by, bw, bh);
        return;
    }
    ui_painter_target_begin(img, bw, bh);
    ui_painter_fill_rect(0, 0, bw, bh, UI_C_TOOLTIP_BG);
    tooltip_paint(ctx, w, 0, 0, bw, bh);
    ui_painter_target_end();
    ui_layer_draw(img, 0, bx, by, bw, bh, UI_TOOLTIP_RADIUS,
                  bx + bw * 0.5f, by + bh * 0.5f, 1.0f, 0.0f, alpha);
    free(img);
}

// clears the surface and paints the titlebar plus the whole widget tree;
// dialog_on_top=false renders the frame without the modal dialog for the
// fade cache, and stride lets that cache carry its own pitch
static void render_frame_impl(UiContext* ctx, bool dialog_on_top, int stride) {
    ui_metrics_render_begin();                                        // render stopwatch
    ui_painter_init_stride(ctx->pixels, ctx->win_w, ctx->win_h, stride);  // pitch can exceed the width
    ui_painter_clear(UI_C_BG);                                  // streaming full-surface clear
    ui_render_titlebar(ctx);                                    // sets ctx->title_end_x

    int top = ctx->custom_chrome ? UI_TITLEBAR_H : 0;           // top edge of the widget tree

    if (ctx->root) {
        if (top > 0) {                                          // keep the tree out of chrome
            ui_painter_push_clip(0, top, ctx->win_w, ctx->win_h - top);
            draw_widget(ctx, ctx->root, NULL);
            draw_dropdown_popups(ctx, NULL);
            ui_painter_pop_clip();
        } else {
            draw_widget(ctx, ctx->root, NULL);                  // full repaint, no damage mask
            draw_dropdown_popups(ctx, NULL);
        }
    }

    // draw the bar inside the titlebar, after the tree so dropdowns sit on top
    if (ctx->menubar) ui_menubar_render(ctx);
    ui_context_menu_render(ctx);                                // context menu above the tree
    ui_tooltip_render(ctx);                                     // tooltip above menu
    if (dialog_on_top) ui_render_dialog(ctx);                  // modal dialog on top of everything
    ui_metrics_render_end();                                          // render stopwatch
}

// clears the surface and paints the titlebar plus the whole widget tree
void ui_render_frame(UiContext* ctx) {
    render_frame_impl(ctx, true, ui_window_stride(ctx->window));  // dialog included
}

// paints the frame without the modal dialog, for the fade base cache
void ui_render_base_frame(UiContext* ctx, int stride) {
    render_frame_impl(ctx, false, stride);                    // dialog excluded
}

// repaints only the given damage rectangles, plus the titlebar when it is affected
void ui_render_frame_damage(UiContext* ctx, const DamageRect* rects, int n) {
    if (ctx->dialog.active) {                                   // modal dialog: repaint whole window
        ui_render_frame(ctx);
        return;
    }
    if (ui_menubar_has_open(ctx) || ui_menubar_busy(ctx)) {     // dropdown open or animating
        ui_render_frame(ctx);
        return;
    }
    if (n <= 0) return;                                         // nothing damaged, no work
    ui_metrics_render_begin();                                        // render stopwatch
    ui_painter_init_stride(ctx->pixels, ctx->win_w, ctx->win_h,
                           ui_window_stride(ctx->window));      // stride covers any slack in the buffer

    // overlay footprints, fetched once
    int mx, my, mw, mh;                                // context menu + submenu chain
    bool menu_on = ui_context_menu_rect(ctx, &mx, &my, &mw, &mh);
    int tx, ty, tw, th;                                // tooltip box
    bool tip_on = ui_tooltip_rect(ctx, &tx, &ty, &tw, &th);

    bool tb_damaged = false;                                    // did any rect touch the titlebar?

    for (int i = 0; i < n; i++) {                               // one pass per damage rect
        const DamageRect* d = &rects[i];                        // current damage rect
        if (ctx->custom_chrome && d->y < UI_TITLEBAR_H) tb_damaged = true;
        ui_painter_push_clip(d->x, d->y, d->w, d->h);           // restrict writes to this rect
        if (d->x == 0 && d->y == 0 &&
            d->w >= ctx->win_w && d->h >= ctx->win_h) {
            ui_painter_clear(UI_C_BG);                          // full surface: streaming path
        } else {
            ui_painter_fill_rect(d->x, d->y, d->w, d->h, UI_C_BG);  // partial: regular blend
        }
        if (ctx->root) {
            if (ctx->custom_chrome) {                           // keep the tree out of the titlebar
                ui_painter_push_clip(0, UI_TITLEBAR_H,
                                     ctx->win_w, ctx->win_h - UI_TITLEBAR_H);
                draw_widget(ctx, ctx->root, d);
                draw_dropdown_popups(ctx, d);
                ui_painter_pop_clip();
            } else {
                draw_widget(ctx, ctx->root, d);                 // redraw widgets touching rect
                draw_dropdown_popups(ctx, d);
            }
        }
        // overlays sit above the tree
        if (menu_on && d->x < mx + mw && d->x + d->w > mx &&
            d->y < my + mh && d->y + d->h > my)
            ui_context_menu_render(ctx);
        if (tip_on && d->x < tx + tw && d->x + d->w > tx &&
            d->y < ty + th && d->y + d->h > ty)
            ui_tooltip_render(ctx);
        ui_painter_pop_clip();                                  // restore previous clip
    }

    if (tb_damaged) {                                           // repaint the titlebar on top
        // chrome first, then the menu bar, then any overlay reaching into the strip
        ui_painter_push_clip(0, 0, ctx->win_w, UI_TITLEBAR_H);
        ui_painter_fill_rect(0, 0, ctx->win_w, UI_TITLEBAR_H, UI_C_BG);
        ui_render_titlebar(ctx);
        if (ctx->menubar) ui_menubar_render(ctx);
        if (menu_on && my < UI_TITLEBAR_H)                // only overlays reaching into it
            ui_context_menu_render(ctx);
        if (tip_on && ty < UI_TITLEBAR_H)
            ui_tooltip_render(ctx);
        ui_painter_pop_clip();
    }
    ui_metrics_render_end();                                          // render stopwatch
}
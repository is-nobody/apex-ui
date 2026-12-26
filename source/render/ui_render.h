// source/render/ui_render.h
// Painter and renderer declarations for the Sinter UI library
// https://github.com/is-nobody/sinter-ui
// MIT license

#ifndef UI_RENDER_H
#define UI_RENDER_H

#include "ui_internal.h"

// debug instrumentation hooks compiled in only by SINTERUI_ENABLE_METRICS
#include "ui_metrics.h"

// binds the painter to a framebuffer and clears the clip stack
void ui_painter_init(uint32_t* pixels, int w, int h);

// binds the painter to a framebuffer with an explicit row stride
void ui_painter_init_stride(uint32_t* pixels, int w, int h, int stride);

// binds the painter to a framebuffer with per-pixel alpha compositing
void ui_painter_init_alpha(uint32_t* pixels, int w, int h);

// binds the painter to an alpha framebuffer with an explicit row stride
void ui_painter_init_alpha_stride(uint32_t* pixels, int w, int h, int stride);

// fills an axis-aligned rectangle with the given color
void ui_painter_fill_rect(int x, int y, int w, int h, uint32_t c);

// clears the whole bound framebuffer to an opaque color using streaming stores
void ui_painter_clear(uint32_t c);

// fills a rounded rectangle with antialiased corners
void ui_painter_fill_round(int x, int y, int w, int h, int r, uint32_t c);

// strokes a 1px axis-aligned rectangle outline
void ui_painter_stroke_rect(int x, int y, int w, int h, uint32_t c);

// strokes a 1px rounded rectangle outline with antialiased corners
void ui_painter_stroke_round(int x, int y, int w, int h, int r, uint32_t c);

// pushes a scissor rect, intersected with the current top of the stack
void ui_painter_push_clip(int x, int y, int w, int h);

// pops the most recent scissor rect
void ui_painter_pop_clip(void);

// clears the whole clip stack
void ui_painter_reset_clip(void);

// releases the corner cache; called from ui_painter_shutdown
void ui_painter_shutdown(void);

// draws a single line of text at the given baseline position
void ui_draw_text_at(UiContext* ctx, float x, float baseline,
                     const char* s, int len, float size, uint32_t color);

// draws the 12x8 checkmark at (ox, oy) -- shared with the renderer
void blit_checkmark_shared(int ox, int oy, uint32_t c);

// draws the 9x9 close glyph at (ox, oy) -- shared with renderers
void blit_close_x_shared(int ox, int oy, uint32_t c);

// draws the custom titlebar into the current framebuffer
void ui_render_titlebar(UiContext* ctx);

// draws the tree into the current framebuffer
void ui_render_frame(UiContext* ctx);

// draws the frame without the modal dialog, for the fade cache
void ui_render_base_frame(UiContext* ctx, int stride);

// repaints only the given damage rectangles
void ui_render_frame_damage(UiContext* ctx, const DamageRect* rects, int n);

// pre-pass: shift viewports that only scrolled instead of re-rendering them
bool ui_scroll_blit_pass(UiContext* ctx, bool can_reuse);

// produce one synthesized frame for a pure-scroll slot
int ui_scroll_synth_frame(UiContext* ctx);

// copy a pure translation's pixels from its old rect to its new one
void ui_blit_widget_move(UiContext* ctx, const DamageRect* old_r,
                         const DamageRect* new_r, uint64_t id);

// records the quantized scroll each container was last painted at
void ui_scroll_quantize_publish(UiContext* ctx);

// re-publishes the animating scroll offsets onto the pool
void ui_scroll_publish_slot(UiContext* ctx);

// draws the currently open tooltip, if any
void ui_tooltip_render(UiContext* ctx);

// current tooltip rect; false when none is on screen
bool ui_tooltip_rect(UiContext* ctx, int* out_x, int* out_y, int* out_w, int* out_h);

// hides the shown tooltip and damages exactly the rect it occupied
void ui_tooltip_hide(UiContext* ctx);

// advance the tooltip fade (in or out) and damage its box while it moves
void ui_tooltip_tick(UiContext* ctx, double now);

// rect of titlebar button id (1 min, 2 max, 3 close); false without custom chrome
bool ui_titlebar_button_rect(UiContext* ctx, int id,
                             int* out_x, int* out_y, int* out_w, int* out_h);

// draws the currently open modal dialog on top of everything else
void ui_render_dialog(UiContext* ctx);

// paints one notification into its own framebuffer and blits
void ui_render_notification(UiNotification* n);

#endif
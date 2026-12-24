// source/core/ui_metrics.h
// Timing measurement and debug instrumentation counters for the Sinter UI library
// https://github.com/is-nobody/sinter-ui
// MIT license

#ifndef UI_METRICS_H
#define UI_METRICS_H
#include <stdint.h>
#include <stdbool.h>

// render-phase timing: wraps the whole ui_render_frame / ui_render_frame_damage pass
void ui_metrics_render_begin(void);
void ui_metrics_render_end(void);

// present-phase timing: wraps ui_window_present_rects in every backend
void ui_metrics_present_begin(void);
void ui_metrics_present_end(void);

// frame-phase timing: begins before the per-frame work, ends after present
void ui_metrics_begin_frame(void);
void ui_metrics_end_frame(void);
void ui_metrics_frame_anchor(double t0);
void ui_metrics_frame_class(int cls);

// smoothed cost of one real frame, seconds
double ui_metrics_cost_estimate(void);

// true once enough real frames have folded for the ewma to mean something
bool ui_metrics_cost_ready(void);

#ifdef SINTERUI_ENABLE_METRICS

// damage bookkeeping, called right after ui_damage_finalize
void ui_metrics_damage(int rects, long area);

// pixels copied by a scroll or motion blit
void ui_metrics_blit_pixels(long px);

// one glyph blit landed on the framebuffer
void ui_metrics_glyph(void);

// n pixels were written by a painter fill primitive
void ui_metrics_fill_pixels(long px);

// one display slot was targeted; error is actual_time - deadline in seconds
void ui_metrics_slot(double error_sec);

// debug invariant: the rect a blit assumed for widget id, checked against the snapshot
void ui_metrics_expect_rect(uint64_t id, int x, int y, int w, int h);
void ui_metrics_check_rect(uint64_t id, int x, int y, int w, int h);

// drops a pending blit expectation: a synthesized frame moved pixels without touching snapshots
void ui_metrics_forget_rect(void);

// aggregate report to stderr, once per report interval
void ui_metrics_report(void);

#else

// release build: the phase hooks and the verbose counters below vanish
#define ui_metrics_damage(r, a)     ((void)0)
#define ui_metrics_blit_pixels(p)  ((void)0)
#define ui_metrics_glyph()          ((void)0)
#define ui_metrics_fill_pixels(p)  ((void)0)
#define ui_metrics_slot(e)         ((void)0)
#define ui_metrics_expect_rect(i, x, y, w, h) ((void)0)
#define ui_metrics_check_rect(i, x, y, w, h)   ((void)0)
#define ui_metrics_forget_rect()              ((void)0)
#define ui_metrics_report()         ((void)0)

#endif // SINTERUI_ENABLE_METRICS
#endif // UI_METRICS_H
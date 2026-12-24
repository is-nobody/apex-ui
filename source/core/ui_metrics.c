// source/core/ui_metrics.c
// Timing measurement and debug instrumentation counters for the Sinter UI library
// https://github.com/is-nobody/sinter-ui
// MIT license

#include "ui_metrics.h"

#ifdef _WIN32
#include <windows.h>                         // queryperformancecounter stopwatch
#else
#include <time.h>                            // clock_gettime stopwatch
#endif

// ewma weight of a new sample (0.1 = ~10 frame memory)
#define UI_METRICS_ALPHA 0.1

// folded render samples before the cost estimate is trusted
#define UI_METRICS_WARMUP 8

// monotonic stopwatch source, self-contained so the module has no dependencies
static double ui_metrics_now(void) {
#ifdef _WIN32
    static LARGE_INTEGER freq;                              // qpc ticks per second
    LARGE_INTEGER c;
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)freq.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
#endif
}

#ifdef SINTERUI_ENABLE_METRICS
#include <stdio.h>                             // per-frame / aggregate report lines
#include <stdlib.h>                            // getenv for the per-frame flag
#include <string.h>                            // strcmp for the per-frame flag

// one line per frame when this env var is set; aggregates otherwise
#define UI_METRICS_PERFRAME_ENV "SINTERUI_METRICS_PERFRAME"

// frames between aggregate reports (~1 s at 60 hz)
#define UI_METRICS_REPORT_FRAMES 120

// samples kept for the window max of render / present time
#define UI_METRICS_WINDOW 120

// aggregate counters, process-wide
static struct {
    double  render_ring[UI_METRICS_WINDOW]; // recent render samples
    double  present_ring[UI_METRICS_WINDOW];// recent present samples
    int     ring_next;                     // ring fill cursor, shared by both
    double  slot_err_sum;                  // summed slot deadline error
    long    slot_err_n;                    // slots counted since the last report
    long    damage_area;                   // last frame's damage area
    int     damage_rects;                  // last frame's damage rect count
    uint64_t frames;                       // frames produced
    uint64_t frames_last_report;           // frames at the previous report
    uint64_t real_frames;                  // full pipeline frames
    uint64_t synth_frames;                 // blit-only frames
    uint64_t skipped_slots;                // slots with nothing new to show
    uint64_t slots;                        // display slots targeted
    uint64_t late_slots;                   // slots whose wake passed the deadline
    uint64_t glyphs;                        // glyph blits landed
    long long fill_px;                     // pixels written by fills
    long long copy_px;                     // pixels moved by blits
    uint64_t expect_id;                    // invariant: widget id of last blit
    int      expect_rect[4];               // invariant: rect the blit assumed
    bool     expect_valid;                 // invariant: expectation is live
    bool     invariant_failed;             // invariant: a mismatch was seen
    double   t_last_report;                // clock of the last report
    bool     per_frame;                    // env var requested per-frame lines
    bool     inited;                       // env var was read once
} g_metrics;

// reads the env var once, on the first frame
static void ui_metrics_lazy_init(void);

#endif // SINTERUI_ENABLE_METRICS

// cost measurement state, the part release builds keep because the pacing deadline
static struct {
    double  frame_start;                   // whole-frame stopwatch
    double  real_ewma;                    // smoothed real-frame cost, seconds
    int     real_samples;                 // real frames folded so far
    bool    frame_real;                    // frame_class of the running frame
    double  render_ewma;                   // smoothed render time, seconds
    double  present_ewma;                  // smoothed present time, seconds
    double  render_start, present_start;   // phase stopwatches
    int     samples;                      // render phases folded so far
} g_cost;

// starts the frame stopwatch
void ui_metrics_begin_frame(void) {
    g_cost.frame_start = ui_metrics_now();
#ifdef SINTERUI_ENABLE_METRICS
    ui_metrics_lazy_init();
#endif
}

// moves the frame stopwatch start to the moment the pacing wait ended
void ui_metrics_frame_anchor(double t0) {
    if (t0 <= 0.0) return;                            // nothing to anchor at
    double now = ui_metrics_now();
    if (now - t0 > 0.25) return;                      // stale stamp: not this frame
    g_cost.frame_start = t0;
}

// frame class accounting: 0 real, 1 synthesized, 2 skipped
void ui_metrics_frame_class(int cls) {
    g_cost.frame_real = (cls == 0);
#ifdef SINTERUI_ENABLE_METRICS
    if (cls == 0)      g_metrics.real_frames++;
    else if (cls == 1) g_metrics.synth_frames++;
    else               g_metrics.skipped_slots++;
#endif
}

// stops the frame stopwatch
void ui_metrics_end_frame(void) {
    double now = ui_metrics_now();
    double dt = now - g_cost.frame_start;
    if (g_cost.frame_real) {
        g_cost.real_ewma += (dt - g_cost.real_ewma) * UI_METRICS_ALPHA;
        g_cost.real_samples++;
    }
#ifdef SINTERUI_ENABLE_METRICS
    g_metrics.frames++;
    if (g_metrics.per_frame) {
        fprintf(stderr,
                "[sinter-ui] frame %llu (%.2fms): render %.2fms present %.2fms "
                "damage %d/%ldpx glyphs %llu fill %lld copy %lld\n",
                (unsigned long long)g_metrics.frames,
                dt * 1e3,
                g_cost.render_ewma * 1e3, g_cost.present_ewma * 1e3,
                g_metrics.damage_rects, g_metrics.damage_area,
                (unsigned long long)g_metrics.glyphs,
                g_metrics.fill_px, g_metrics.copy_px);
    }
    if (g_metrics.frames - g_metrics.frames_last_report >= UI_METRICS_REPORT_FRAMES)
        ui_metrics_report();
#endif
}

// render phase: start the stopwatch
void ui_metrics_render_begin(void) {
    g_cost.render_start = ui_metrics_now();
}

// render phase: fold the elapsed time into the ewma, and the ring in debug
void ui_metrics_render_end(void) {
    double dt = ui_metrics_now() - g_cost.render_start;
    g_cost.render_ewma += (dt - g_cost.render_ewma) * UI_METRICS_ALPHA;
    g_cost.samples++;                                // one more phase measured
#ifdef SINTERUI_ENABLE_METRICS
    g_metrics.render_ring[g_metrics.ring_next % UI_METRICS_WINDOW] = dt;
#endif
}

// present phase: start the stopwatch
void ui_metrics_present_begin(void) {
    g_cost.present_start = ui_metrics_now();
}

// present phase: fold the elapsed time into the ewma and ring, advance cursor
void ui_metrics_present_end(void) {
    double dt = ui_metrics_now() - g_cost.present_start;
    g_cost.present_ewma += (dt - g_cost.present_ewma) * UI_METRICS_ALPHA;
#ifdef SINTERUI_ENABLE_METRICS
    g_metrics.present_ring[g_metrics.ring_next % UI_METRICS_WINDOW] = dt;
    g_metrics.ring_next++;
#endif
}

// smoothed cost of one real frame, the budget input for pacing and cadence
double ui_metrics_cost_estimate(void) {
    if (g_cost.real_ewma > 0.0) return g_cost.real_ewma;
    return g_cost.render_ewma + g_cost.present_ewma;
}

// true once enough real frames have folded for the ewma to mean something
bool ui_metrics_cost_ready(void) {
    return g_cost.real_samples >= UI_METRICS_WARMUP;
}

#ifdef SINTERUI_ENABLE_METRICS

// reads the per-frame env var once, on the first frame
static void ui_metrics_lazy_init(void) {
    if (!g_metrics.inited) {
        const char* v = getenv(UI_METRICS_PERFRAME_ENV);
        g_metrics.per_frame    = (v && *v && strcmp(v, "0") != 0);
        g_metrics.inited      = true;
        g_metrics.t_last_report = ui_metrics_now();
    }
}

// damage bookkeeping for the frame just finalized
void ui_metrics_damage(int rects, long area) {
    g_metrics.damage_rects = rects;
    g_metrics.damage_area  = area;
}

// pixels moved by a scroll or motion blit
void ui_metrics_blit_pixels(long px) {
    g_metrics.copy_px += px;
}

// one glyph blit landed
void ui_metrics_glyph(void) {
    g_metrics.glyphs++;
}

// pixels written by a painter fill primitive
void ui_metrics_fill_pixels(long px) {
    g_metrics.fill_px += px;
}

// pacing bookkeeping: slot deadline error, positive means we were late for the deadline
void ui_metrics_slot(double error_sec) {
    g_metrics.slots++;
    g_metrics.slot_err_sum += error_sec;
    g_metrics.slot_err_n++;
    if (error_sec > 0) g_metrics.late_slots++;
}

// remembers the rect a blit produced, for the next frame's invariant check
void ui_metrics_expect_rect(uint64_t id, int x, int y, int w, int h) {
    g_metrics.expect_id     = id;
    g_metrics.expect_rect[0] = x;
    g_metrics.expect_rect[1] = y;
    g_metrics.expect_rect[2] = w;
    g_metrics.expect_rect[3] = h;
    g_metrics.expect_valid   = true;
}

// compares the snapshot rect of the same widget against the blit assumption
void ui_metrics_check_rect(uint64_t id, int x, int y, int w, int h) {
    if (!g_metrics.expect_valid || id != g_metrics.expect_id) return;
    const int* r = g_metrics.expect_rect;
    if (r[0] != x || r[1] != y || r[2] != w || r[3] != h) {
        fprintf(stderr,
                "[sinter-ui] metrics: blit invariant failed for widget %llu: "
                "blit (%d,%d,%d,%d) vs snapshot (%d,%d,%d,%d)\n",
                (unsigned long long)id, r[0], r[1], r[2], r[3], x, y, w, h);
        g_metrics.invariant_failed = true;
    }
    g_metrics.expect_valid = false;                        // checked once, either way
}

// drops a pending blit expectation: it is only meaningful frame-to-real-frame
void ui_metrics_forget_rect(void) {
    g_metrics.expect_valid = false;
}

// window max over the recent render samples
static double render_window_max(void) {
    int n = g_metrics.ring_next < UI_METRICS_WINDOW ? g_metrics.ring_next
                                                    : UI_METRICS_WINDOW;
    double m = 0;
    for (int i = 0; i < n; i++)
        if (g_metrics.render_ring[i] > m) m = g_metrics.render_ring[i];
    return m;
}

// window max over the recent present samples
static double present_window_max(void) {
    int n = g_metrics.ring_next < UI_METRICS_WINDOW ? g_metrics.ring_next
                                                    : UI_METRICS_WINDOW;
    double m = 0;
    for (int i = 0; i < n; i++)
        if (g_metrics.present_ring[i] > m) m = g_metrics.present_ring[i];
    return m;
}

// one aggregate line to stderr with everything the counters expose
void ui_metrics_report(void) {
    double now = ui_metrics_now();
    double dt = now - g_metrics.t_last_report;
    if (dt <= 0.0) dt = 1e-9;
    uint64_t frames = g_metrics.frames - g_metrics.frames_last_report;
    double fps = frames / dt;
    fprintf(stderr,
            "[sinter-ui] %llu frames (%.1f fps): real %llu synth %llu skip %llu | "
            "render %.2f/%.2fms present %.2f/%.2fms | damage %ldpx in %d rects | "
            "glyphs %llu fill %lldk copy %lldk | slots %llu late %llu | inv %s\n",
            (unsigned long long)g_metrics.frames, fps,
            (unsigned long long)g_metrics.real_frames,
            (unsigned long long)g_metrics.synth_frames,
            (unsigned long long)g_metrics.skipped_slots,
            g_cost.render_ewma * 1e3, render_window_max() * 1e3,
            g_cost.present_ewma * 1e3, present_window_max() * 1e3,
            g_metrics.damage_area, g_metrics.damage_rects,
            (unsigned long long)g_metrics.glyphs,
            g_metrics.fill_px >> 10, g_metrics.copy_px >> 10,
            (unsigned long long)g_metrics.slots,
            (unsigned long long)g_metrics.late_slots,
            g_metrics.invariant_failed ? "FAILED" : "ok");
    g_metrics.frames_last_report = g_metrics.frames;
    g_metrics.t_last_report      = now;
    g_metrics.invariant_failed   = false;
    if (g_metrics.slot_err_n > 0)
        fprintf(stderr, "[sinter-ui] mean slot error %.2fms\n",
                (g_metrics.slot_err_sum / g_metrics.slot_err_n) * 1e3);
    g_metrics.slot_err_sum = 0;
    g_metrics.slot_err_n   = 0;
}

#endif // SINTERUI_ENABLE_METRICS
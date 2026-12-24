// source/render/ui_layer.c
// Tweens and scaled layer compositing for UI animations
// https://github.com/is-nobody/sinter-ui
// MIT license

#include "ui_layer.h"
#include "ui_internal.h"
#include <math.h>

// one axis of the bezier with control values a and b
static float bez(float t, float a, float b) {
    float u = 1.0f - t;
    return 3.0f * u * u * t * a + 3.0f * u * t * t * b + t * t * t;
}

float ui_ease_out(float p) {
    if (p <= 0.0f) return 0.0f;
    if (p >= 1.0f) return 1.0f;
    float lo = 0.0f, hi = 1.0f;                        // solve x(t) = p by bisection
    for (int i = 0; i < 14; i++) {
        float mid = (lo + hi) * 0.5f;
        if (bez(mid, 0.2f, 0.2f) < p) lo = mid; else hi = mid;
    }
    return bez((lo + hi) * 0.5f, 0.8f, 1.0f);
}

bool ui_tween_step(UiTween* t, float to, float dur, double now) {
    if (to != t->to) {                                 // start again from where we are
        t->from = t->v;
        t->to   = to;
        t->t0   = now;
        t->dur  = dur;
    }
    if (t->v == t->to) return false;
    float p = (float)((now - t->t0) / t->dur);
    t->v = p >= 1.0f ? t->to : t->from + (t->to - t->from) * ui_ease_out(p);
    return true;
}

// blend src over dst with weight a (0..256), two channels at a time
static inline uint32_t mix(uint32_t dst, uint32_t src, uint32_t a) {
    uint32_t b = 256u - a;
    uint32_t rb = (((dst & 0x00FF00FFu) * b + (src & 0x00FF00FFu) * a) >> 8) & 0x00FF00FFu;
    uint32_t ag = (((dst >> 8) & 0x00FF00FFu) * b + ((src >> 8) & 0x00FF00FFu) * a) & 0xFF00FF00u;
    return rb | ag;
}

// bilinear sample with edge clamping
static inline uint32_t sample(const uint32_t* img, int w, int h, float u, float v) {
    if (u < 0) u = 0;
    if (v < 0) v = 0;
    if (u > w - 1) u = (float)(w - 1);
    if (v > h - 1) v = (float)(h - 1);
    int x0 = (int)u, y0 = (int)v;
    int x1 = x0 + 1 < w ? x0 + 1 : x0, y1 = y0 + 1 < h ? y0 + 1 : y0;
    uint32_t fx = (uint32_t)((u - x0) * 256.0f), fy = (uint32_t)((v - y0) * 256.0f);
    uint32_t top = mix(img[y0 * w + x0], img[y0 * w + x1], fx);
    uint32_t bot = mix(img[y1 * w + x0], img[y1 * w + x1], fx);
    return mix(top, bot, fy);
}

void ui_layer_draw(const uint32_t* img, uint32_t solid, int x, int y, int w, int h,
                   float radius, float ox, float oy, float s, float ty, float alpha) {
    if (w <= 0 || h <= 0 || alpha <= 0.0f || s <= 0.0f) return;
    uint32_t* px; int stride, cx0, cy0, cx1, cy1;
    ui_painter_surface(&px, &stride, &cx0, &cy0, &cx1, &cy1);

    float dx = ox + (x - ox) * s, dy = oy + (y - oy) * s + ty;    // placed rect
    float dw = w * s, dh = h * s, r = radius * s;
    int ix0 = (int)floorf(dx), iy0 = (int)floorf(dy);
    int ix1 = (int)ceilf(dx + dw), iy1 = (int)ceilf(dy + dh);
    if (ix0 < cx0) ix0 = cx0;
    if (iy0 < cy0) iy0 = cy0;
    if (ix1 > cx1) ix1 = cx1;
    if (iy1 > cy1) iy1 = cy1;

    float inv = 1.0f / s;
    for (int j = iy0; j < iy1; j++) {
        float yc = j + 0.5f;
        float qy = fabsf(yc - (dy + dh * 0.5f)) - (dh * 0.5f - r);
        float v  = (yc - dy) * inv - 0.5f;
        for (int i = ix0; i < ix1; i++) {
            float xc = i + 0.5f;
            float qx = fabsf(xc - (dx + dw * 0.5f)) - (dw * 0.5f - r);
            // signed distance to the rounded rect, for an antialiased edge
            float ax = qx > 0 ? qx : 0, ay = qy > 0 ? qy : 0;
            float in = qx > qy ? qx : qy;
            float dist = sqrtf(ax * ax + ay * ay) + (in < 0 ? in : 0) - r;
            float cov = 0.5f - dist;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            uint32_t c = img ? sample(img, w, h, (xc - dx) * inv - 0.5f, v) : solid;
            uint32_t* d = &px[(size_t)j * (size_t)stride + i];
            *d = mix(*d, c, (uint32_t)(cov * alpha * 256.0f));
        }
    }
}

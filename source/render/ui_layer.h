// source/render/ui_layer.h
// Tweens and scaled layer compositing for UI animations
// https://github.com/is-nobody/sinter-ui
// MIT license

#ifndef UI_LAYER_H
#define UI_LAYER_H

#include <stdint.h>
#include <stdbool.h>

// one eased value; zero-initialised means "at rest at 0"
typedef struct {
    float  v, from, to;          // current, start and target
    double t0;                   // monotonic start time
    float  dur;                  // seconds
} UiTween;

// cubic-bezier(.2, .8, .2, 1): fast start, long soft landing
float ui_ease_out(float p);

// retargets when needed and advances; true if the value moved
bool ui_tween_step(UiTween* t, float to, float dur, double now);

// draws a w*h image (or `solid` when img is NULL) as a rounded rect, placed
// with its top-left at (x,y), scaled by s around (ox,oy), moved by ty
void ui_layer_draw(const uint32_t* img, uint32_t solid, int x, int y, int w, int h,
                   float radius, float ox, float oy, float s, float ty, float alpha);

#endif

// source/common/ui_arena.h
// Per-frame bump allocator for the Sinter UI library
// https://github.com/is-nobody/sinter-ui
// MIT license

#ifndef UI_ARENA_H
#define UI_ARENA_H

#include "ui_internal.h"

// allocates n bytes (8-aligned) from the per-frame arena
void* ui_arena_alloc(UiContext* ctx, size_t n);

#endif
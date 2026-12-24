// source/render/ui_icon.h
// Built-in icon glyph set for the ui.icon widget of the Sinter UI library
// https://github.com/is-nobody/sinter-ui
// MIT license

#ifndef UI_ICON_H
#define UI_ICON_H

#include <stdint.h>

// number of glyphs in the built-in set
#define UI_ICON_COUNT 18

// native glyph resolution; glyphs scale to any widget size at draw time
#define UI_ICON_GRID 16

// resolves a length-delimited icon name to a glyph index
int ui_icon_lookup(const char* name, int len);

// the canonical name of a glyph index; "none" when out of range
const char* ui_icon_name(int id);

// number of glyphs in the built-in set
int ui_icon_count(void);

// the 16x16 coverage table of a glyph; null when out of range
const uint8_t* ui_icon_glyph(int id);

// draws a glyph scaled to a size x size box at (ox, oy); caller centers it
void ui_icon_blit(int id, int ox, int oy, int size, uint32_t color);

#endif // UI_ICON_H
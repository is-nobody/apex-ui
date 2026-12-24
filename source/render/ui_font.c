// source/render/ui_font.c
// TrueType font parser, glyph cache and metrics for the Sinter UI library
// https://github.com/is-nobody/sinter-ui
// MIT license

#include "ui_text.h"
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>
#include <math.h>

// big-endian readers for the ttf byte stream

// unsigned 16-bit
static uint16_t r16(const uint8_t* p){ return (uint16_t)((p[0]<<8)|p[1]); }

// signed 16-bit
static int16_t  ri16(const uint8_t* p){ return (int16_t)r16(p); }

// unsigned 32-bit
static uint32_t r32(const uint8_t* p){ return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3]; }

// counts the number of utf-8 codepoints in the first n bytes
int ui_utf8_len(const char* s, int n) {
    int c = 0; for (int i = 0; i < n;) {                            // walk byte-by-byte
        unsigned char b = (unsigned char)s[i];
        i += (b < 0x80) ? 1 : (b < 0xE0) ? 2 : (b < 0xF0) ? 3 : 4;  // skip a full codepoint
        c++;
    } return c;
}

// returns the byte offset of the codepoint preceding off
int ui_utf8_prev(const char* s, int off) {
    if (off <= 0) return 0;                                     // already at the start
    int i = off - 1;
    while (i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80) i--;  // skip continuation bytes
    return i;
}

// returns the byte offset of the codepoint following off, capped at n
int ui_utf8_next(const char* s, int off, int n) {
    if (off >= n) return n;                                           // already at the end
    unsigned char b = (unsigned char)s[off];
    int step = (b < 0x80) ? 1 : (b < 0xE0) ? 2 : (b < 0xF0) ? 3 : 4;  // length from the leading byte
    int r = off + step; if (r > n) r = n;                             // clamp to the end
    return r;
}

// decodes one utf-8 codepoint, advancing *adv past it
static uint32_t decode_cp(const char* s, int n, int* adv) {
    unsigned char b = (unsigned char)s[0];
    if (b < 0x80) { *adv = 1; return b; }                // 1-byte ascii
    if ((b & 0xE0) == 0xC0 && n >= 2) { *adv = 2; return ((b&0x1F)<<6)|((unsigned char)s[1]&0x3F); }
    if ((b & 0xF0) == 0xE0 && n >= 3) { *adv = 3; return ((b&0x0F)<<12)|(((unsigned char)s[1]&0x3F)<<6)|((unsigned char)s[2]&0x3F); }
    if ((b & 0xF8) == 0xF0 && n >= 4) { *adv = 4; return ((b&0x07)<<18)|(((unsigned char)s[1]&0x3F)<<12)|(((unsigned char)s[2]&0x3F)<<6)|((unsigned char)s[3]&0x3F); }
    *adv = 1; return 0xFFFD;                             // malformed sequence: replacement char
}

// one cached rasterized glyph at a fixed pixel size
typedef struct {
    int      gid;                 // glyph id in the font
    uint16_t size_q;              // size in half-pixels (size * 2)
    int      w, h, off_x, off_y;  // bitmap size and offsets from pen
    float    advance;             // horizontal advance in pixels
    uint8_t* cov;                 // coverage bitmap, one byte per pixel
    uint32_t last_use;            // font frame counter when this entry was last touched

    // per-row tight bounding box of nonzero coverage, [row_x0[r], row_x1[r])
    uint16_t* row_x0;
    uint16_t* row_x1;
} CacheEntry;

// glyph cache hash: one open-addressed slot per (gid, size_q) pair
#define GLYPH_HASH_SIZE 2048
#define GLYPH_HASH_MASK (GLYPH_HASH_SIZE - 1)

// glyph cache eviction thresholds
#define GLYPH_CACHE_MAX     8192
#define GLYPH_CACHE_MIN_AGE 120

// loaded TrueType font state and its glyph cache
struct UiFont {
    uint8_t* data;                                       // owned copy of the font file bytes
    size_t   size;                                       // size of the font file
    int      glyph_hash[GLYPH_HASH_SIZE];                // slot -> cache index, -1 = empty
    uint32_t cmap_off, glyf_off, loca_off, head_off, hhea_off, hmtx_off, maxp_off;  // table offsets
    uint16_t upem;                                       // units per em from the head table
    int16_t  loca_fmt;                                   // loca table format, 0 for short, 1 for long
    uint16_t num_glyphs, num_hmetrics;                   // glyph and hmetric counts
    int16_t  ascender, descender;                        // vertical metrics from hhea
    uint32_t cmap_sub;                                   // chosen cmap subtable offset
    int      cmap_fmt;                                   // chosen cmap format (4 or 12)
    CacheEntry* cache;                                   // glyph cache entries
    int cache_count, cache_cap;                          // live count and capacity of the cache
    uint32_t frame;                                      // bumped by ui_font_tick for eviction ages

    // direct bmp cmap: 64K entries, lazily filled
    uint16_t* cmap_bmp;

    // per-size advance tables
    struct AdvanceTable {
        uint16_t size_q;
        float*   values;                                 // [num_glyphs]
    } adv_tables[8];
    int adv_table_count;
};

// parses the sfnt directory to locate every required table and pick a cmap
static bool find_tables(UiFont* f) {
    if (f->size < 12) return false;                      // too small to hold a header
    uint32_t sfnt = r32(f->data);                        // sfnt version
    if (sfnt != 0x00010000 && sfnt != 0x74727565) return false;  // true or "true"
    uint16_t nt = r16(f->data + 4);                      // number of table records
    for (uint16_t i = 0; i < nt; i++) {
        const uint8_t* rec = f->data + 12 + (size_t)i*16;  // record at 16 bytes each
        uint32_t tag = r32(rec), off = r32(rec+8), len = r32(rec+12);  // tag, offset, length
        if (off >= f->size) continue;                    // skip out of range
        if ((uint64_t)off + len > f->size) len = (uint32_t)(f->size - off);  // clamp length to file
        switch (tag) {                                   // dispatch on the four-character tag
            case 0x636D6170: f->cmap_off = off; break;   // 'cmap'
            case 0x676C7966: f->glyf_off = off; break;   // 'glyf'
            case 0x6C6F6361: f->loca_off = off; break;   // 'loca'
            case 0x68656164: f->head_off = off; break;   // 'head'
            case 0x68686561: f->hhea_off = off; break;   // 'hhea'
            case 0x686D7478: f->hmtx_off = off; break;   // 'hmtx'
            case 0x6D617870: f->maxp_off = off; break;   // 'maxp'
        }
    }
    if (!f->cmap_off || !f->glyf_off || !f->loca_off ||
        !f->head_off || !f->hhea_off || !f->hmtx_off || !f->maxp_off) return false;  // missing required table

    f->upem = r16(f->data + f->head_off + 18);           // units per em
    f->loca_fmt = ri16(f->data + f->head_off + 50);      // loca offset format
    f->num_glyphs = r16(f->data + f->maxp_off + 4);      // glyph count
    f->num_hmetrics = r16(f->data + f->hhea_off + 34);   // number of hmtx entries
    f->ascender = ri16(f->data + f->hhea_off + 4);       // ascender in font units
    f->descender = ri16(f->data + f->hhea_off + 6);      // descender in font units

    uint16_t n = r16(f->data + f->cmap_off + 2);         // number of cmap records
    int best = -1, best_fmt = 0;
    uint32_t best_off = 0;
    for (uint16_t i = 0; i < n; i++) {
        const uint8_t* rec = f->data + f->cmap_off + 4 + (size_t)i*8;  // record at 8 bytes each
        uint16_t plat = r16(rec), enc = r16(rec+2);      // platform and encoding ids
        uint32_t sub = (uint32_t)f->cmap_off + r32(rec+4);  // subtable offset
        if (sub + 2 > f->size) continue;                 // out of range
        uint16_t fmt = r16(f->data + sub);               // subtable format
        int score = -1;                                  // preference score
        if (plat == 3 && enc == 10 && fmt == 12) score = 100;  // windows ucs-4 full
        else if (plat == 0 && fmt == 12)        score = 95;    // unicode full
        else if (plat == 3 && enc == 1 && fmt == 4) score = 90;  // windows bmp
        else if (plat == 0 && fmt == 4)         score = 85;    // unicode bmp
        else if (fmt == 12)                     score = 60;    // any other full format
        else if (fmt == 4)                      score = 50;    // any other bmp format
        if (score > best) { best = score; best_off = sub; best_fmt = fmt; }  // keep best
    }
    if (best < 0) return false;                          // no usable subtable
    f->cmap_sub = best_off; f->cmap_fmt = best_fmt;
    return true;
}

// loads a ttf from a memory buffer, making a private copy
UiFont* ui_font_load_memory(const uint8_t* data, size_t len) {
    if (!data || len < 12) return NULL;                  // trivial sanity check
    UiFont* f = (UiFont*)calloc(1, sizeof(UiFont));      // zeroed font struct
    f->data = (uint8_t*)malloc(len);                     // take ownership of a copy
    memcpy(f->data, data, len);
    f->size = len;
    for (int i = 0; i < GLYPH_HASH_SIZE; i++)            // mark every slot as empty
        f->glyph_hash[i] = -1;
    if (!find_tables(f)) { ui_font_free(f); return NULL; }  // parse failed: bail out

    // direct bmp cmap cache: lazily populated on first lookup of each codepoint
    f->cmap_bmp = (uint16_t*)malloc(0x10000u * sizeof(uint16_t));
    if (f->cmap_bmp) {
        for (uint32_t i = 0; i < 0x10000u; i++) f->cmap_bmp[i] = 0xFFFF;
    }

    return f;
}

// releases a font and its cached glyphs
void ui_font_free(UiFont* f) {
    if (!f) return;                                      // null guard
    for (int i = 0; i < f->cache_count; i++) {
        free(f->cache[i].cov);                           // free each coverage bitmap
        free(f->cache[i].row_x0);                        // free the per-row left edges
        free(f->cache[i].row_x1);                        // free the per-row right edges
    }
    free(f->cache);                                      // free the cache array
    for (int i = 0; i < f->adv_table_count; i++)         // free per-size advance tables
        free(f->adv_tables[i].values);
    free(f->cmap_bmp);                                   // free the direct BMP cmap
    free(f->data);                                       // free the font bytes
    free(f);                                             // free the font struct
}

// returns true when the font pointer is non-null, used by callers as a validity check
int ui_font_has(UiFont* f) { return f != NULL; }

// forward: defined with the glyph cache further down
static inline uint32_t glyph_slot(uint16_t gid, uint16_t size_q);

// advances the font's frame counter
void ui_font_tick(UiFont* f) {
    if (!f) return;
    f->frame++;
    if (f->cache_count < GLYPH_CACHE_MAX) return;        // under the cap: nothing to do

    uint32_t cutoff = f->frame > GLYPH_CACHE_MIN_AGE
                    ? f->frame - GLYPH_CACHE_MIN_AGE
                    : 1;                                 // keep everything on the first sweeps

    int out = 0;                                         // compact live entries forward
    for (int i = 0; i < f->cache_count; i++) {
        if (f->cache[i].last_use >= cutoff) {
            f->cache[out++] = f->cache[i];
        } else {
            free(f->cache[i].cov);                       // cold entry: release its bitmap
            free(f->cache[i].row_x0);                    // and its per-row edges
            free(f->cache[i].row_x1);
        }
    }
    f->cache_count = out;

    for (int i = 0; i < GLYPH_HASH_SIZE; i++)            // rebuild the id -> index hash
        f->glyph_hash[i] = -1;
    for (int i = 0; i < f->cache_count; i++) {
        uint32_t s = glyph_slot(f->cache[i].gid, f->cache[i].size_q);
        while (f->glyph_hash[s] >= 0) s = (s + 1) & GLYPH_HASH_MASK;
        f->glyph_hash[s] = i;
    }
}

// maps a unicode codepoint to a glyph index using the chosen cmap subtable
static uint16_t glyph_index(UiFont* f, uint32_t cp) {
    const uint8_t* p = f->data;
    uint32_t s = f->cmap_sub;
    if (f->cmap_fmt == 4) {                              // format 4: segmented bmp mapping
        if (cp > 0xFFFF) return 0;                       // outside the bmp
        uint16_t seg = r16(p + s + 6) / 2;               // segment count
        const uint8_t* end   = p + s + 14;               // end code array
        const uint8_t* start = end + seg*2 + 2;          // start code array, after reserved pad
        const uint8_t* delta = start + seg*2;            // id delta array
        const uint8_t* rng   = delta + seg*2;            // id range offset array
        for (uint16_t i = 0; i < seg; i++) {
            uint16_t ec = r16(end + i*2);                // segment end code
            if (cp > ec) continue;                       // not this segment
            uint16_t sc = r16(start + i*2);              // segment start code
            if (cp < sc) return 0;                       // before the segment start
            int16_t d = ri16(delta + i*2);               // id delta
            uint16_t ro = r16(rng + i*2);                // id range offset
            if (ro == 0) return (uint16_t)(cp + d);      // direct delta mapping
            const uint8_t* ga = rng + i*2 + ro + (cp - sc)*2;  // glyph id array lookup
            uint16_t g = r16(ga);
            if (g == 0) return 0;                        // missing glyph
            return (uint16_t)(g + d);                    // offset glyph id
        }
        return 0;                                        // no match
    }
    if (f->cmap_fmt == 12) {                             // format 12: sequential groups
        uint32_t ng = r32(p + s + 12);                   // number of groups
        const uint8_t* grp = p + s + 16;                 // groups array at 12 bytes each
        for (uint32_t i = 0; i < ng; i++) {
            uint32_t a = r32(grp + i*12), b = r32(grp + i*12 + 4);  // group start and end
            if (cp < a) return 0;                        // before the first group
            if (cp > b) continue;                        // past this group
            return (uint16_t)(r32(grp + i*12 + 8) + (cp - a));  // offset within the group
        }
    }
    return 0;                                            // no mapping
}

// returns the raw advance width in font units for a glyph
static float advance_raw(UiFont* f, uint16_t gid) {
    if (!f->num_hmetrics) return 0;                      // no hmtx table
    uint16_t idx = gid < f->num_hmetrics ? gid : (uint16_t)(f->num_hmetrics - 1);  // clamp to last entry
    uint32_t off = f->hmtx_off + (uint32_t)idx * 4;      // hmtx record at 4 bytes each
    if (off + 2 > f->size) return 0;                     // out of range
    return (float)r16(f->data + off);                    // first field is the advance width
}

// direct bmp cmap: lazily resolve codepoint -> glyph id once, then o(1) forever
static inline uint16_t glyph_index_cached(UiFont* f, uint32_t cp) {
    if (cp > 0xFFFF || !f->cmap_bmp) return glyph_index(f, cp);
    uint16_t cached = f->cmap_bmp[cp];
    if (cached != 0xFFFF) return cached;
    uint16_t gid = glyph_index(f, cp);
    f->cmap_bmp[cp] = gid;
    return gid;
}

// per-size advance table: num_glyphs floats per size_q, filled on first use
static float* advance_table(UiFont* f, uint16_t size_q) {
    for (int i = 0; i < f->adv_table_count; i++)
        if (f->adv_tables[i].size_q == size_q) return f->adv_tables[i].values;
    if (f->adv_table_count >= (int)(sizeof(f->adv_tables)/sizeof(f->adv_tables[0])))
        return NULL;

    float size  = size_q / 2.0f;                         // undo the half-pixel quantization
    float scale = size / (float)f->upem;                 // font units -> pixels
    float* values = (float*)malloc(sizeof(float) * (size_t)f->num_glyphs);
    if (!values) return NULL;
    for (int g = 0; g < f->num_glyphs; g++)
        values[g] = advance_raw(f, (uint16_t)g) * scale;

    int slot = f->adv_table_count++;
    f->adv_tables[slot].size_q = size_q;
    f->adv_tables[slot].values  = values;
    return values;
}

// advance in pixels for (gid, size_q); O(1) once the table for the size is warm.
static inline float advance_cached(UiFont* f, uint16_t gid, uint16_t size_q) {
    float* tbl = advance_table(f, size_q);
    if (tbl && gid < f->num_glyphs) return tbl[gid];
    // fallback: same math as advance_raw scaled by the half-pixel size
    return advance_raw(f, gid) * (size_q / 2.0f) / (float)f->upem;
}

// measures the advance width of a utf-8 string at the given pixel size
float ui_text_measure(UiFont* f, const char* s, int n, float size) {
    if (!f || !s) return 0;                              // nothing to measure
    uint16_t size_q = (uint16_t)(size * 2 + 0.5f);       // same quantization as the glyph cache
    float* adv_tbl = advance_table(f, size_q);           // build once, reuse forever
    float fallback_scale = size / (float)f->upem;        // used only if the table is unavailable

    float w = 0;
    int i = 0;
    while (i < n) {
        int adv; uint32_t cp = decode_cp(s + i, n - i, &adv);  // decode one codepoint
        i += adv;

        // control characters advance as a space
        if (cp < 0x20 || cp == 0x7F) {
            uint16_t sp_gid = glyph_index_cached(f, ' ');
            if (adv_tbl && sp_gid < f->num_glyphs)
                w += adv_tbl[sp_gid];
            else
                w += advance_raw(f, sp_gid) * fallback_scale;
            continue;
        }

        uint16_t gid = glyph_index_cached(f, cp);        // O(1) after first touch of cp
        if (adv_tbl && gid < f->num_glyphs)
            w += adv_tbl[gid];                           // O(1) table lookup
        else
            w += advance_raw(f, gid) * fallback_scale;   // cold path if table alloc failed
    }
    return w;
}

typedef struct { float x, y; } P2;                       // 2d point
typedef struct { P2* pts; int n, cap; } Poly;            // growable polygon

// appends a point to a polygon, growing the buffer as needed
static void poly_push(Poly* p, float x, float y) {
    if (p->n >= p->cap) {
        p->cap = p->cap ? p->cap * 2 : 32;               // start at 32, then double
        p->pts = (P2*)realloc(p->pts, sizeof(P2) * p->cap);
    }
    p->pts[p->n].x = x; p->pts[p->n].y = y; p->n++;
}

typedef struct { float x; int dir; } Crossing;

// rasterizes a set of polygons into a coverage bitmap using 16x vertical supersampling
static void raster_polys(Poly* polys, int npolys,
                         int W, int H, int ox, int oy, uint8_t* out) {
    memset(out, 0, (size_t)W * H);                       // start with an empty coverage map
    const int SS = 16;                                   // higher sub-scanline count for smooth AA
    static int cap = 0; 
    static Crossing* xs = NULL;                          // reused crossings buffer

    for (int y = 0; y < H; y++) {
        for (int sy = 0; sy < SS; sy++) {
            float fy = y + (sy + 0.5f) / SS + oy;        // y of this sub-scanline in glyph space
            int nx = 0;                                  // number of crossings found
            for (int pi = 0; pi < npolys; pi++) {        // collect edges crossing this scanline
                Poly* p = &polys[pi];
                for (int i = 0; i < p->n; i++) {
                    P2 a = p->pts[i], b = p->pts[(i + 1) % p->n];  // edge from a to b
                    if ((a.y <= fy && b.y > fy) || (b.y <= fy && a.y > fy)) {  // straddles the line
                        float t = (fy - a.y) / (b.y - a.y);    // parametric position along the edge
                        float x = a.x + t * (b.x - a.x);       // x of the crossing
                        int dir = (a.y <= fy && b.y > fy) ? 1 : -1; // winding direction
                        if (nx >= cap) { 
                            cap = cap ? cap * 2 : 64;
                            xs = (Crossing*)realloc(xs, sizeof(Crossing)*cap); 
                        }
                        xs[nx].x = x;
                        xs[nx].dir = dir;
                        nx++;
                    }
                }
            }
            // insertion sort the crossings by x
            for (int i = 1; i < nx; i++) {               
                Crossing v = xs[i]; int j = i - 1;
                while (j >= 0 && xs[j].x > v.x) { xs[j+1] = xs[j]; j--; }
                xs[j+1] = v;
            }
            
            // Non-Zero Winding fill rule (fixes transparent holes in letters)
            int winding = 0;
            float span_start = 0;
            for (int i = 0; i < nx; i++) {
                int prev_winding = winding;
                winding += xs[i].dir;
                if (prev_winding == 0 && winding != 0) {
                    span_start = xs[i].x;
                } else if (prev_winding != 0 && winding == 0) {
                    float xa = span_start - ox, xb = xs[i].x - ox;  // span in output space
                    if (xb <= 0 || xa >= W) continue;        // fully outside the bitmap
                    if (xa < 0) xa = 0;                      // clamp to the left edge
                    if (xb > W) xb = W;                      // clamp to the right edge
                    int ia = (int)xa, ib = (int)xb;
                    for (int x = ia; x <= ib && x < W; x++) {
                        float lo = (float)x, hi = lo + 1.0f; // pixel bounds
                        float a = xa > lo ? xa : lo;         // covered span within the pixel
                        float b = xb < hi ? xb : hi;
                        if (b <= a) continue;                // no coverage
                        int cov = (int)((b - a) * 255.0f / SS + 0.5f);  // coverage scaled by sub-scanlines
                        if (cov > 0) {
                            int cur = out[(size_t)y*W + x];  // accumulate across scanlines
                            int nv = cur + cov; if (nv > 255) nv = 255;
                            out[(size_t)y*W + x] = (uint8_t)nv;
                        }
                    }
                }
            }
        }
    }
}

// decodes a simple glyph's contours into font-unit polygons
//
// this is the positive-contour-count case. all coordinates stay in font
// units here; the scale into pixels is applied by the caller so that
// composite transforms (which are also in font units) compose cleanly.
static bool decode_simple_glyph(UiFont* f, uint32_t goff, uint32_t glen, int16_t nc,
                                Poly** polys_out, int* npolys_out,
                                int* xmin_out, int* ymin_out, int* xmax_out, int* ymax_out) {
    const uint8_t* p = f->data;
    uint32_t end = goff + glen;
    if (end > f->size) end = f->size;
    uint32_t c = goff + 10;                              // cursor past the header
    if (c > end) return false;

    uint16_t endpts[256];                                // end point indices per contour
    for (int i = 0; i < nc; i++) {                       // nc is guaranteed <= 256 by the caller
        if (c + 2 > end) return false;
        endpts[i] = r16(p + c);
        c += 2;
    }
    if (c + 2 > end) return false;
    uint16_t ins = r16(p + c);                           // instruction length
    c += 2 + ins;                                        // skip the hinting instructions
    if (c > end) return false;

    int np = endpts[nc-1] + 1;                           // total number of points
    if (np <= 0 || np > 2000) return false;              // sanity bounds

    static uint8_t flags[2048];                          // per-point flag byte
    int fi = 0;
    while (fi < np) {
        if (c >= end) return false;
        uint8_t fl = p[c++];                             // read a flag byte
        flags[fi++] = fl;
        if (fl & 0x08) {                                 // repeat flag set
            if (c >= end) return false;
            uint8_t r = p[c++];                          // run length
            for (int k = 0; k < r && fi < np; k++) flags[fi++] = fl;
        }
    }
    int xs[2048], ys[2048];                              // decoded point coordinates in font units
    int32_t x = 0;
    for (int i = 0; i < np; i++) {                       // decode x deltas
        if (flags[i] & 0x02) {
            if (c >= end) return false;
            int32_t d = p[c++];                          // 1-byte delta
            x += (flags[i] & 0x10) ? d : -d;             // sign from the "same/opposite" bit
        } else if (!(flags[i] & 0x10)) {
            if (c + 2 > end) return false;
            x += ri16(p + c); c += 2;                    // 2-byte signed delta
        }
        xs[i] = x;
    }
    int32_t y = 0;
    for (int i = 0; i < np; i++) {                       // decode y deltas
        if (flags[i] & 0x04) {
            if (c >= end) return false;
            int32_t d = p[c++];                          // 1-byte delta
            y += (flags[i] & 0x20) ? d : -d;             // sign from the "same/opposite" bit
        } else if (!(flags[i] & 0x20)) {
            if (c + 2 > end) return false;
            y += ri16(p + c); c += 2;                    // 2-byte signed delta
        }
        ys[i] = y;
    }

    Poly* polys = (Poly*)calloc(nc, sizeof(Poly));       // one polygon per contour
    int pi2 = 0, si = 0;                                 // output polygon index, start point index
    int xmin = 0x7FFFFFFF, ymin = 0x7FFFFFFF, xmax = -1, ymax = -1;  // font-unit bounds
    for (int ci = 0; ci < nc; ci++) {
        int ei = endpts[ci];                             // end point index of this contour
        Poly* pl = &polys[pi2++];
        for (int i = si; i <= ei; i++) {
            float px = xs[i], py = ys[i];                // keep raw font units
            if (xs[i] < xmin) xmin = xs[i];              // track raw bounds
            if (ys[i] < ymin) ymin = ys[i];
            if (xs[i] > xmax) xmax = xs[i];
            if (ys[i] > ymax) ymax = ys[i];
            int prev = (i == si) ? ei : i - 1;           // neighbouring points, wrapping at contour ends
            int next = (i == ei) ? si : i + 1;
            bool on = (flags[i] & 0x01) != 0;            // on-curve flag
            if (on) { poly_push(pl, px, py); continue; } // on-curve points pass through
            float ax = xs[prev], ay = ys[prev];          // previous point in font units
            float cx = px, cy = py;                      // current point (off-curve control)
            float bx = xs[next], by = ys[next];          // next point in font units
            bool prev_on = (flags[prev] & 0x01) != 0;    // neighbour on-curve flags
            bool next_on = (flags[next] & 0x01) != 0;
            if (!prev_on && next_on) {                   // implied start at the midpoint between controls
                float sx = (ax + cx) * 0.5f, sy = (ay + cy) * 0.5f;
                poly_push(pl, sx, sy);
                for (int k = 1; k <= 8; k++) {           // flatten the quadratic into 8 segments
                    float t = k / 8.0f, mt = 1 - t;
                    poly_push(pl, mt*mt*sx + 2*mt*t*cx + t*t*bx,
                                  mt*mt*sy + 2*mt*t*cy + t*t*by);
                }
            } else if (prev_on && next_on) {             // plain quadratic
                for (int k = 1; k <= 8; k++) {
                    float t = k / 8.0f, mt = 1 - t;
                    poly_push(pl, mt*mt*ax + 2*mt*t*cx + t*t*bx,
                                  mt*mt*ay + 2*mt*t*cy + t*t*by);
                }
            } else {
                poly_push(pl, px, py);                   // consecutive off-curve: keep the control
            }
        }
        si = ei + 1;                                     // advance to the next contour
    }
    *polys_out = polys; *npolys_out = pi2;
    *xmin_out = xmin; *ymin_out = ymin; *xmax_out = xmax; *ymax_out = ymax;
    return true;
}

// forward declaration: composite decoder recurses through the dispatcher
static bool decode_glyph_units(UiFont* f, uint16_t gid,
                               Poly** polys_out, int* npolys_out,
                               int* xmin_out, int* ymin_out, int* xmax_out, int* ymax_out,
                               int depth);

// growable list of polygons used while assembling a composite glyph
typedef struct { Poly* polys; int count, cap; } PolyList;

// decodes a composite glyph by transforming and concatenating its components
//
// composite glyphs (negative contour count) reference other glyphs, each
// with its own affine transform. we recurse into every component, apply the
// transform in font units, and merge the resulting polygons. depth caps the
// recursion against pathological or self-referential fonts. components that
// use point-matching instead of explicit offsets are skipped, which is the
// same convention as the reference rasterizers for the rare fonts that use
// it at all.
static bool decode_composite_glyph(UiFont* f, uint32_t goff, uint32_t glen,
                                   Poly** polys_out, int* npolys_out,
                                   int* xmin_out, int* ymin_out, int* xmax_out, int* ymax_out,
                                   int depth) {
    if (depth > 8) return false;                         // guard against cycles
    const uint8_t* p = f->data;
    uint32_t end = goff + glen;
    if (end > f->size) end = f->size;
    if (goff + 10 > end) return false;

    uint32_t c = goff + 10;                              // cursor past the 10-byte header
    PolyList pl = {0, 0, 0};                             // growing list of polygons
    int xmin = 0x7FFFFFFF, ymin = 0x7FFFFFFF, xmax = -1, ymax = -1;

    while (c + 4 <= end) {
        uint16_t flags   = r16(p + c);                   // component flags
        uint16_t sub_gid = r16(p + c + 2);               // referenced glyph id
        c += 4;

        int16_t arg1 = 0, arg2 = 0;                      // component arguments
        if (flags & 0x0001) {                            // ARG_1_AND_2_ARE_WORDS
            if (c + 4 > end) break;
            arg1 = ri16(p + c);
            arg2 = ri16(p + c + 2);
            c += 4;
        } else {                                         // byte-sized arguments
            if (c + 2 > end) break;
            arg1 = (int8_t)p[c];
            arg2 = (int8_t)p[c + 1];
            c += 2;
        }

        // scale / matrix fields, F2Dot14 fixed point
        float a = 1.0f, b = 0.0f, cc = 0.0f, d = 1.0f;
        if (flags & 0x0008) {                            // WE_HAVE_A_SCALE
            if (c + 2 > end) break;
            a = d = ri16(p + c) / 16384.0f;
            c += 2;
        } else if (flags & 0x0040) {                     // WE_HAVE_AN_X_AND_Y_SCALE
            if (c + 4 > end) break;
            a = ri16(p + c)     / 16384.0f;
            d = ri16(p + c + 2) / 16384.0f;
            c += 4;
        } else if (flags & 0x0080) {                     // WE_HAVE_A_TWO_BY_TWO
            if (c + 8 > end) break;
            a  = ri16(p + c)     / 16384.0f;
            b  = ri16(p + c + 2) / 16384.0f;
            cc = ri16(p + c + 4) / 16384.0f;
            d  = ri16(p + c + 6) / 16384.0f;
            c += 8;
        }

        bool more = (flags & 0x0020) != 0;               // MORE_COMPONENTS

        // translation is only meaningful in the xy-offset form; the
        // point-matching form is rare and is skipped whole
        float dx = 0.0f, dy = 0.0f;
        if (flags & 0x0002) {                            // ARGS_ARE_XY_VALUES
            dx = (float)arg1;
            dy = (float)arg2;
        } else {
            if (!more) break;                            // last component, still skipping it
            continue;
        }

        Poly* sub = NULL; int sub_n = 0;                 // recursively decoded component
        int sx0, sy0, sx1, sy1;
        if (decode_glyph_units(f, sub_gid, &sub, &sub_n, &sx0, &sy0, &sx1, &sy1, depth + 1)) {
            for (int i = 0; i < sub_n; i++) {
                if (sub[i].n < 2) continue;              // skip degenerate contours
                if (pl.count >= pl.cap) {                // grow the output list
                    pl.cap = pl.cap ? pl.cap * 2 : 8;
                    pl.polys = (Poly*)realloc(pl.polys, sizeof(Poly) * pl.cap);
                }
                Poly* dst = &pl.polys[pl.count++];
                dst->n   = sub[i].n;
                dst->cap = sub[i].n;
                dst->pts = (P2*)malloc(sizeof(P2) * sub[i].n);
                for (int j = 0; j < sub[i].n; j++) {
                    float x = sub[i].pts[j].x;           // source point in font units
                    float y = sub[i].pts[j].y;
                    float px = a*x + cc*y + dx;          // apply 2x2 matrix then translate
                    float py = b*x + d*y  + dy;
                    dst->pts[j].x = px;
                    dst->pts[j].y = py;
                    int ix = (int)floorf(px);            // track composite bounds
                    int iy = (int)floorf(py);
                    if (ix < xmin) xmin = ix;
                    if (iy < ymin) ymin = iy;
                    if (ix > xmax) xmax = ix;
                    if (iy > ymax) ymax = iy;
                }
            }
            for (int i = 0; i < sub_n; i++) free(sub[i].pts);  // release the temp component
            free(sub);
        }

        if (!more) break;                                // no further components
    }

    if (pl.count == 0 || xmin > xmax || ymin > ymax) {   // nothing valid was assembled
        free(pl.polys);
        return false;
    }
    *polys_out = pl.polys;
    *npolys_out = pl.count;
    *xmin_out = xmin; *ymin_out = ymin; *xmax_out = xmax; *ymax_out = ymax;
    return true;
}

// dispatches a glyph id to the simple or composite decoder
//
// everything returns polygons in font units. the top-level decode_glyph
// wrapper applies the pixel scale once, after composition, so composite
// transforms stay in a single consistent coordinate system.
static bool decode_glyph_units(UiFont* f, uint16_t gid,
                               Poly** polys_out, int* npolys_out,
                               int* xmin_out, int* ymin_out, int* xmax_out, int* ymax_out,
                               int depth) {
    if (depth > 8) return false;                         // recursion depth guard
    if (gid >= f->num_glyphs) return false;              // glyph id out of range

    const uint8_t* p = f->data;
    uint32_t g1, g2;                                     // glyph data start and end
    if (f->loca_fmt == 0) {                              // short loca: 2-byte offsets, times two
        uint32_t b = f->loca_off + gid*2;
        if (b + 4 > f->size) return false;
        g1 = (uint32_t)r16(p + b) * 2;
        g2 = (uint32_t)r16(p + b + 2) * 2;
    } else {                                             // long loca: 4-byte offsets
        uint32_t b = f->loca_off + (uint32_t)gid*4;
        if (b + 8 > f->size) return false;
        g1 = r32(p + b); g2 = r32(p + b + 4);
    }
    if (g2 <= g1) return false;                          // empty glyph
    uint32_t goff = f->glyf_off + g1;
    uint32_t glen = g2 - g1;
    if (goff + glen > f->size) return false;
    if (glen < 10) return false;                         // header must fit

    int16_t nc = ri16(p + goff);                         // signed contour count
    if (nc == 0) return false;                           // empty glyph (space etc.)
    if (nc > 0) {                                        // simple glyph
        if (nc > 256) return false;                      // endpts[] array bound
        return decode_simple_glyph(f, goff, glen, nc,
                                   polys_out, npolys_out,
                                   xmin_out, ymin_out, xmax_out, ymax_out);
    }
    return decode_composite_glyph(f, goff, glen,         // negative count: composite
                                  polys_out, npolys_out,
                                  xmin_out, ymin_out, xmax_out, ymax_out,
                                  depth);
}

// decodes a glyph into pixel-space polygons with the given pixel scale
//
// this is the public-facing helper used by the glyph cache. it dispatches
// to the unit-space decoders and then scales every point, so the pixel
// scale is applied exactly once at the boundary.
static bool decode_glyph(UiFont* f, uint16_t gid, Poly** polys_out, int* npolys_out,
                         int* xmin_out, int* ymin_out, int* xmax_out, int* ymax_out,
                         float scale) {
    Poly* polys = NULL;
    int npolys = 0;
    int xmin, ymin, xmax, ymax;
    if (!decode_glyph_units(f, gid, &polys, &npolys, &xmin, &ymin, &xmax, &ymax, 0))
        return false;
    for (int i = 0; i < npolys; i++)                     // apply pixel scale to every point
        for (int j = 0; j < polys[i].n; j++) {
            polys[i].pts[j].x *= scale;
            polys[i].pts[j].y *= scale;
        }
    *polys_out = polys; *npolys_out = npolys;
    *xmin_out = xmin; *ymin_out = ymin; *xmax_out = xmax; *ymax_out = ymax;
    return true;
}

// maps a (gid, size_q) pair to a starting slot in the glyph hash
static inline uint32_t glyph_slot(uint16_t gid, uint16_t size_q) {
    uint32_t h = (uint32_t)gid * 2654435761u;            // knuth multiplicative mix
    h ^= (uint32_t)size_q * 40503u;                      // fold the size in
    return h & GLYPH_HASH_MASK;                          // clamp to the table
}

// fetches a cached glyph bitmap, rasterizing and inserting on first miss
static CacheEntry* glyph_get(UiFont* f, uint16_t gid, uint16_t size_q) {
    uint32_t slot = glyph_slot(gid, size_q);             // starting slot
    uint32_t insert_at = GLYPH_HASH_MASK + 1;            // first empty slot seen, if any
    for (uint32_t probe = 0; probe < GLYPH_HASH_SIZE; probe++) {
        uint32_t s = (slot + probe) & GLYPH_HASH_MASK;   // linear probing
        int idx = f->glyph_hash[s];
        if (idx < 0) { insert_at = s; break; }           // empty: glyph not present
        if (f->cache[idx].gid == gid && f->cache[idx].size_q == size_q) {
            f->cache[idx].last_use = f->frame;           // stamp the hit for the age sweep
            return &f->cache[idx];                       // hit
        }
    }
    if (insert_at > GLYPH_HASH_MASK)                     // table is full: bail out
        return NULL;
    if (f->cache_count >= f->cache_cap) {                // cache full: grow
        f->cache_cap = f->cache_cap ? f->cache_cap * 2 : 128;
        f->cache = (CacheEntry*)realloc(f->cache, sizeof(CacheEntry) * f->cache_cap);
    }
    CacheEntry* e = &f->cache[f->cache_count];           // take the next slot
    memset(e, 0, sizeof(*e));
    e->gid = gid; e->size_q = size_q;
    e->last_use = f->frame;                              // fresh entry is live this frame
    float size = size_q / 2.0f;                          // undo the half-pixel quantization
    float scale = size / (float)f->upem;                 // font units to pixels
    e->advance = advance_cached(f, gid, size_q);         // o(1) from the per-size advance table

    Poly* polys = NULL; int npolys = 0;
    int xmin=0, ymin=0, xmax=0, ymax=0;
    if (!decode_glyph(f, gid, &polys, &npolys, &xmin, &ymin, &xmax, &ymax, scale)) {
        f->glyph_hash[insert_at] = f->cache_count;       // blank glyph still lives in the cache
        f->cache_count++;
        return e;
    }

    float fxmin = xmin * scale, fymin = ymin * scale;    // scaled bounds
    float fxmax = xmax * scale, fymax = ymax * scale;
    int ox = (int)floorf(fxmin) - 1;                     // one pixel of padding on each side
    int oy = (int)floorf(fymin) - 1;
    int W = (int)ceilf(fxmax) - ox + 1;                  // bitmap width
    int H = (int)ceilf(fymax) - oy + 1;                  // bitmap height
    if (W <= 0 || H <= 0 || W > 512 || H > 512) {        // sanity bounds
        for (int i = 0; i < npolys; i++) free(polys[i].pts);
        free(polys);
        f->glyph_hash[insert_at] = f->cache_count;       // oversized bitmap: cache the empty entry
        f->cache_count++;
        return e;
    }
    e->w = W; e->h = H; e->off_x = ox; e->off_y = oy;    // remember the placement
    e->cov = (uint8_t*)calloc((size_t)W*H, 1);           // allocate the coverage bitmap
    raster_polys(polys, npolys, W, H, ox, oy, e->cov);   // fill it

    // tighten the blit range per row
    e->row_x0 = (uint16_t*)calloc((size_t)H, sizeof(uint16_t));
    e->row_x1 = (uint16_t*)calloc((size_t)H, sizeof(uint16_t));
    for (int r = 0; r < H; r++) {
        const uint8_t* row = e->cov + (size_t)r * (size_t)W;
        int x0 = 0;
        while (x0 < W && row[x0] == 0) x0++;             // first nonzero column
        if (x0 == W) { e->row_x0[r] = 0; e->row_x1[r] = 0; continue; }
        int x1 = W;
        while (x1 > x0 && row[x1 - 1] == 0) x1--;        // one-past-last nonzero column
        e->row_x0[r] = (uint16_t)x0;
        e->row_x1[r] = (uint16_t)x1;
    }

    for (int i = 0; i < npolys; i++) free(polys[i].pts); // release temporary polygons
    free(polys);
    f->glyph_hash[insert_at] = f->cache_count;           // publish in the hash
    f->cache_count++;                                    // and advance the linear tail
    return e;
}

// exported wrapper used by ui_text.c for glyph rasterization
CacheEntry* ui_font_glyph_get(UiFont* f, uint16_t gid, uint16_t size_q) {
    return glyph_get(f, gid, size_q);
}

// exported wrapper used by ui_text.c to map a codepoint to a glyph id
uint16_t ui_font_glyph_index_cached(UiFont* f, uint32_t cp) {
    return glyph_index_cached(f, cp);
}

// exported wrapper for the private utf-8 decoder
uint32_t ui_font_decode_cp(const char* s, int n, int* adv) {
    return decode_cp(s, n, adv);
}

// exported accessor: the CacheEntry fields needed by ui_text.c
int      ui_font_cache_w(CacheEntry* e)     { return e->w; }
int      ui_font_cache_h(CacheEntry* e)     { return e->h; }
int      ui_font_cache_off_x(CacheEntry* e) { return e->off_x; }
int      ui_font_cache_off_y(CacheEntry* e) { return e->off_y; }
float    ui_font_cache_advance(CacheEntry* e){ return e->advance; }
uint8_t* ui_font_cache_cov(CacheEntry* e)   { return e->cov; }
uint16_t* ui_font_cache_row_x0(CacheEntry* e){ return e->row_x0; }
uint16_t* ui_font_cache_row_x1(CacheEntry* e){ return e->row_x1; }
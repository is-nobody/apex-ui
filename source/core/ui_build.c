// source/core/ui_build.c
// Descriptor -> widget tree materialization for the Sinter UI library
// https://github.com/is-nobody/sinter-ui
// MIT license

#include "ui_core.h"
#include "ui_hash.h"
#include "ui_table.h"
#include "ui_widgets.h"
#include "ui_icon.h"
#include <string.h>
#include <stdio.h>

// length-exact comparison against a string literal, no allocation
static inline bool str_eq_n(const char* s, int n, const char* lit, int lit_n) {
    return n == lit_n && memcmp(s, lit, (size_t)n) == 0;
}
#define STR_EQ(s, n, lit) str_eq_n((s), (n), (lit), (int)(sizeof(lit) - 1))

// length-aware variant of kind_from_str
static WidgetKind kind_from_str_n(const char* s, int n) {
    if (STR_EQ(s,n,"text"))      return WK_TEXT;
    if (STR_EQ(s,n,"heading"))   return WK_HEADING;
    if (STR_EQ(s,n,"button"))    return WK_BUTTON;
    if (STR_EQ(s,n,"checkbox"))  return WK_CHECKBOX;
    if (STR_EQ(s,n,"input"))     return WK_INPUT;
    if (STR_EQ(s,n,"dropdown"))  return WK_DROPDOWN;
    if (STR_EQ(s,n,"table"))     return WK_TABLE;
    if (STR_EQ(s,n,"tree"))      return WK_TREE;
    if (STR_EQ(s,n,"tabs"))      return WK_TABS;
    if (STR_EQ(s,n,"separator")) return WK_SEPARATOR;
    if (STR_EQ(s,n,"spacer"))    return WK_SPACER;
    if (STR_EQ(s,n,"vbox"))      return WK_VBOX;
    if (STR_EQ(s,n,"hbox"))      return WK_HBOX;
    if (STR_EQ(s,n,"panel"))     return WK_PANEL;
    if (STR_EQ(s,n,"vscroll"))   return WK_VSCROLL;
    if (STR_EQ(s,n,"hscroll"))   return WK_HSCROLL;
    if (STR_EQ(s,n,"number_input")) return WK_NUMBER_INPUT;
    if (STR_EQ(s,n,"text_area"))    return WK_TEXT_AREA;
    if (STR_EQ(s,n,"statusbar"))    return WK_STATUSBAR;
    if (STR_EQ(s,n,"status_item"))  return WK_STATUS_ITEM;
    if (STR_EQ(s,n,"icon"))         return WK_ICON;
    return WK_TEXT;
}

// length-aware variant of parse_align
static Align parse_align_n(const char* s, int n) {
    if (STR_EQ(s,n,"start"))   return AL_START;
    if (STR_EQ(s,n,"center"))  return AL_CENTER;
    if (STR_EQ(s,n,"end"))     return AL_END;
    if (STR_EQ(s,n,"stretch")) return AL_STRETCH;
    return AL_STRETCH;
}

// length-aware variant of parse_justify
static Justify parse_justify_n(const char* s, int n) {
    if (STR_EQ(s,n,"center"))        return JU_CENTER;
    if (STR_EQ(s,n,"end"))           return JU_END;
    if (STR_EQ(s,n,"space-between")) return JU_SPACE_BETWEEN;
    if (STR_EQ(s,n,"space-around"))  return JU_SPACE_AROUND;
    if (STR_EQ(s,n,"space-evenly"))  return JU_SPACE_EVENLY;
    return JU_START;
}

// copies n bytes of a c string into the context's per-frame arena
static Str arena_dup(UiContext* ctx, const char* s, int n) {
    char* p = (char*)ui_arena_alloc(ctx, (size_t)n + 1);    // payload plus null terminator
    memcpy(p, s, n);                                     // copy the payload
    p[n] = 0;                                            // null terminate
    Str r; r.ptr = p; r.len = n;                         // return by value
    return r;
}

// parses a left/right array into WK_STATUS_ITEM children under `parent`
static void build_status_items(UiContext* ctx, Widget* parent, Table* arr) {
    int n = arr->array_part ? arr->array_count : 0;
    for (int i = 0; i < n; i++) {
        Value item = arr->array_part[i];
        if (!IS_TABLE(item)) continue;
        Table* it = AS_TABLE(item);

        Widget* c = ui_widget_alloc(ctx);
        c->kind = WK_STATUS_ITEM;

        StrView tv;
        if (ui_table_get_str_view(it, ctx->key_cache[UK_TEXT], &tv))
            c->text = arena_dup(ctx, tv.ptr, tv.len);
        else if (ui_table_get_str_view(it, ctx->key_cache[UK_CONTENT], &tv))
            c->text = arena_dup(ctx, tv.ptr, tv.len);
        else if (ui_table_get_str_view(it, ctx->key_cache[UK_LABEL], &tv))
            c->text = arena_dup(ctx, tv.ptr, tv.len);

        StrView kv;
        if (ui_table_get_str_view(it, ctx->key_cache[UK_KEY], &kv)) {
            c->key_str = arena_dup(ctx, kv.ptr, kv.len).ptr;
            c->id = ui_hash_id_view(parent->id, &kv, i);
        } else {
            c->id = ui_hash_id(parent->id, NULL, i);
        }

        // restore persistent state (hover, press, focus) so the rebuild
        // doesn't visually reset the widget while the mouse is still over it
        WidgetState* st = ui_state_get(ctx, c->id);
        c->hovered = st->hovered;
        c->pressed = st->pressed;
        c->focused = (ctx->focused_id == c->id);

        StrView ttv;
        if (ui_table_get_str_view(it, ctx->key_cache[UK_TOOLTIP], &ttv))
            c->tooltip = arena_dup(ctx, ttv.ptr, ttv.len);

        // "icon" replaces the caption with a built-in glyph
        StrView sic;
        if (ui_table_get_str_view(it, ctx->key_cache[UK_ICON], &sic)) {
            int iid = ui_icon_lookup(sic.ptr, sic.len);
            if (iid >= 0) {
                c->icon_id = iid;
                double sz = ui_table_get_num_key(it, ctx->key_cache[UK_SIZE], 0);
                if (sz > 0 && sz <= 256) c->icon_size = (float)sz;
            }
        }

        widget_add_child(ctx, parent, c);
    }
}

// recursively builds a Widget subtree from a sinter table descriptor
Widget* ui_build_tree(UiContext* ctx, Value descr, Widget* parent, int idx) {
    if (!IS_TABLE(descr)) return NULL;                   // descriptors must be tables
    Table* t = AS_TABLE(descr);

    StrView tv;
    if (!ui_table_get_str_view(t, ctx->key_cache[UK_T], &tv)) return NULL;  // missing kind: skip

    Widget* w = ui_widget_alloc(ctx);                    // allocate the widget slot
    w->kind = kind_from_str_n(tv.ptr, tv.len);           // resolve the kind enum

    StrView kv;
    uint64_t parent_id = parent ? parent->id : 0;        // root widgets hash from 0
    if (ui_table_get_str_view(t, ctx->key_cache[UK_KEY], &kv)) {
        w->id = ui_hash_id_view(parent_id, &kv, idx);    // derive stable id
        w->key_str = arena_dup(ctx, kv.ptr, kv.len).ptr; // arena copy of the key
    } else {
        w->id = ui_hash_id(parent_id, NULL, idx);        // no key: positional fallback
    }

    StrView sv;
    if (ui_table_get_str_view(t, ctx->key_cache[UK_ALIGN], &sv))
        w->align = parse_align_n(sv.ptr, sv.len);
    if (ui_table_get_str_view(t, ctx->key_cache[UK_JUSTIFY], &sv))
        w->justify = parse_justify_n(sv.ptr, sv.len);

    w->gap      = (float)ui_table_get_num_key(t, ctx->key_cache[UK_GAP], 8);           // child spacing
    w->padding  = (float)ui_table_get_num_key(t, ctx->key_cache[UK_PADDING], 0);       // inner padding
    w->weight   = (float)ui_table_get_num_key(t, ctx->key_cache[UK_WEIGHT], 0);        // flex weight
    w->min_w    = (float)ui_table_get_num_key(t, ctx->key_cache[UK_MIN_WIDTH], 0);     // minimum width
    w->max_w    = (float)ui_table_get_num_key(t, ctx->key_cache[UK_MAX_WIDTH], 0);     // maximum width
    w->disabled = ui_table_get_bool_key(t, ctx->key_cache[UK_DISABLED], false);        // disabled flag
    w->visible  = ui_table_get_bool_key(t, ctx->key_cache[UK_VISIBLE], true);          // visibility flag
    w->on_top   = ui_table_get_bool_key(t, ctx->key_cache[UK_ON_TOP], false);          // draw after siblings
    w->bare     = ui_table_get_bool_key(t, ctx->key_cache[UK_BARE], false);            // borderless flag
    w->gutter   = ui_table_get_bool_key(t, ctx->key_cache[UK_GUTTER], false);          // line numbers flag

    Value wv;
    if (uival_table_get(t, ctx->key_cache[UK_WIDTH], &wv)) {   // explicit width override
        if (IS_NUMBER(wv)) w->req_w = (float)AS_NUMBER(wv);
        uival_value_decref(wv);
    }
    if (uival_table_get(t, ctx->key_cache[UK_HEIGHT], &wv)) {  // explicit height override
        if (IS_NUMBER(wv)) w->req_h = (float)AS_NUMBER(wv);
        uival_value_decref(wv);
    }

    StrView txt;
    bool has_txt = ui_table_get_str_view(t, ctx->key_cache[UK_CONTENT], &txt);  // "content" preferred
    if (!has_txt) has_txt = ui_table_get_str_view(t, ctx->key_cache[UK_LABEL], &txt);  // "label" fallback
    if (has_txt) w->text = arena_dup(ctx, txt.ptr, txt.len);

    StrView ttv;
    if (ui_table_get_str_view(t, ctx->key_cache[UK_TOOLTIP], &ttv))            // "tooltip" text
        w->tooltip = arena_dup(ctx, ttv.ptr, ttv.len);
    w->tooltip_delay = (float)ui_table_get_num_key(t, ctx->key_cache[UK_TOOLTIP_DELAY],
                                                UI_TOOLTIP_DELAY_DEFAULT);  // hover delay

    w->checked = ui_table_get_bool_key(t, ctx->key_cache[UK_CHECKED], false);  // checkbox state

    // "icon" names a built-in glyph on any widget that can draw one
    {
        StrView icv;
        if (ui_table_get_str_view(t, ctx->key_cache[UK_ICON], &icv)) {
            int iid = ui_icon_lookup(icv.ptr, icv.len);
            if (iid >= 0) w->icon_id = iid;            // unknown name: keep -1
        }
    }
    {
        double sz = ui_table_get_num_key(t, ctx->key_cache[UK_SIZE], 0);
        if (sz > 0 && sz <= 256) w->icon_size = (float)sz;
    }

    if (w->kind == WK_ICON && w->icon_id < 0) {
        // no resolvable glyph: fall back to text so the widget still renders
        w->kind = WK_TEXT;
    }

    WidgetState* st = ui_state_get(ctx, w->id);             // pull persistent state

    if (w->kind == WK_DROPDOWN) {                           // dropdown reads a string value + option list
        StrView vval;
        bool has_vval = ui_table_get_str_view(t, ctx->key_cache[UK_VALUE], &vval);
        if (has_vval) w->drop_value = arena_dup(ctx, vval.ptr, vval.len);

        Value optv;
        if (uival_table_get(t, ctx->key_cache[UK_OPTIONS], &optv)) {
            if (IS_TABLE(optv)) {
                Table* ot = AS_TABLE(optv);

                int n_arr = ot->array_part ? ot->array_count : 0;
                int n_opts = 0;
                for (int i = 0; i < n_arr; i++) {           // array part first
                    if (IS_NONE(ot->array_part[i])) break;
                    n_opts++;
                }
                for (int i = n_arr + 1; ; i++) {            // then numeric hash entries
                    Value ov;
                    if (!uival_table_get(ot, MAKE_NUMBER((double)i), &ov)) break;
                    uival_value_decref(ov);
                    n_opts++;
                }

                w->drop_options = (Str*)ui_arena_alloc(ctx, sizeof(Str) * (size_t)(n_opts ? n_opts : 1));
                w->drop_option_count = 0;

                for (int i = 0; i < n_arr; i++) {           // copy each option into the arena
                    Value ov = ot->array_part[i];
                    if (IS_NONE(ov)) break;
                    if (IS_STRING(ov)) {
                        StringObject* s = AS_STRING(ov);
                        w->drop_options[w->drop_option_count++] = arena_dup(ctx, s->chars, s->length);
                    }
                }
                for (int i = n_arr + 1; ; i++) {
                    Value ov;
                    if (!uival_table_get(ot, MAKE_NUMBER((double)i), &ov)) break;
                    if (IS_STRING(ov)) {
                        StringObject* s = AS_STRING(ov);
                        w->drop_options[w->drop_option_count++] = arena_dup(ctx, s->chars, s->length);
                    }
                    uival_value_decref(ov);
                }
            }
            uival_value_decref(optv);
        }

        w->drop_selected = -1;                             // resolve which option matches value
        if (has_vval) {
            for (int i = 0; i < w->drop_option_count; i++) {
                if (w->drop_options[i].len == vval.len &&
                    memcmp(w->drop_options[i].ptr, vval.ptr, (size_t)vval.len) == 0) {
                    w->drop_selected = i;
                    break;
                }
            }
        }
        w->drop_open = st->drop_open;                     // restore persisted open state
    }

    if (w->kind == WK_INPUT || w->kind == WK_NUMBER_INPUT || w->kind == WK_TEXT_AREA) {
        StrView ival;
        bool has_ival = ui_table_get_str_view(t, ctx->key_cache[UK_VALUE_TEXT], &ival);
        if (!has_ival) has_ival = ui_table_get_str_view(t, ctx->key_cache[UK_CONTENT], &ival);

        if (w->kind == WK_NUMBER_INPUT) {
            w->num_min  = ui_table_get_num_key(t, ctx->key_cache[UK_MIN], -1e15);
            w->num_max  = ui_table_get_num_key(t, ctx->key_cache[UK_MAX], 1e15);
            w->num_step = ui_table_get_num_key(t, ctx->key_cache[UK_STEP], 1.0);
            if (!(w->num_step > 0.0)) w->num_step = 1.0;    // reject zero / negative / NaN steps
            if (!has_ival) {
                Value val_v = MAKE_NONE();
                if (uival_table_get(t, ctx->key_cache[UK_VALUE], &val_v) && IS_NUMBER(val_v)) {
                    char tmp[64];
                    snprintf(tmp, sizeof(tmp), "%g", AS_NUMBER(val_v));
                    sync_input_buffer(w, st, tmp, (int)strlen(tmp)); // use actual string length!
                    has_ival = true;
                } else if (IS_STRING(val_v)) {
                    StringObject* s = AS_STRING(val_v);
                    sync_input_buffer(w, st, s->chars, s->length);
                    has_ival = true;
                }
                if ((val_v & QNAN) == QNAN) uival_value_decref(val_v);
            }
        }

        if (!has_ival) {
            sync_input_buffer(w, st, "", 0);
        } else if (w->input_value.ptr == NULL) {
            sync_input_buffer(w, st, ival.ptr, ival.len);
        }
    }

    if (w->kind == WK_TEXT_AREA) {
        Value rows_v;
        if (uival_table_get(t, ctx->key_cache[UK_ROWS], &rows_v)) {   // "rows" = visible row count
            if (IS_NUMBER(rows_v)) {
                int rows = (int)AS_NUMBER(rows_v);
                if (rows < 2)  rows = 2;                        // keep it usable
                if (rows > 20) rows = 20;                       // cap so it stays a widget
                w->text_area_rows = rows;
            }
            uival_value_decref(rows_v);
        }
    }

    if (w->kind == WK_TABLE) {                              // table reads a column list and a row list
        Value cols_v;
        if (uival_table_get(t, ctx->key_cache[UK_COLUMNS], &cols_v)) {
            if (IS_TABLE(cols_v)) {
                Table* ct = AS_TABLE(cols_v);
                // array literals live in array_part, not in the numeric hash
                int n_arr = ct->array_part ? ct->array_count : 0;
                int nc = n_arr;
                for (int i = n_arr + 1; ; i++) {            // any numeric hash entries past the array
                    Value cv;
                    if (!uival_table_get(ct, MAKE_NUMBER((double)i), &cv)) break;
                    uival_value_decref(cv);
                    nc++;
                }
                if (nc > 0) {
                    w->table_cols = (TableColumn*)ui_arena_alloc(ctx,
                                      sizeof(TableColumn) * (size_t)nc);
                    memset(w->table_cols, 0, sizeof(TableColumn) * (size_t)nc);
                    w->table_col_count = 0;

                    for (int i = 0; i < n_arr; i++) {       // array part first
                        Value cv = ct->array_part[i];
                        TableColumn* col = &w->table_cols[w->table_col_count];
                        col->align = AL_START;              // default alignment
                        col->width = 0;                     // 0 = auto-fit
                        if (IS_STRING(cv)) {                // bare string: just a label
                            StringObject* s = AS_STRING(cv);
                            col->label = arena_dup(ctx, s->chars, s->length);
                        } else if (IS_TABLE(cv)) {          // table: label/align/width fields
                            Table* cc = AS_TABLE(cv);
                            Value fv;
                            if (uival_table_get(cc, ctx->key_cache[UK_LABEL], &fv)) {
                                if (IS_STRING(fv)) {
                                    StringObject* s = AS_STRING(fv);
                                    col->label = arena_dup(ctx, s->chars, s->length);
                                }
                                uival_value_decref(fv);
                            }
                            if (uival_table_get(cc, ctx->key_cache[UK_ALIGN], &fv)) {
                                if (IS_STRING(fv)) {
                                    StringObject* s = AS_STRING(fv);
                                    col->align = parse_align_n(s->chars, s->length);
                                }
                                uival_value_decref(fv);
                            }
                            if (uival_table_get(cc, ctx->key_cache[UK_WIDTH], &fv)) {
                                if (IS_NUMBER(fv)) col->width = (float)AS_NUMBER(fv);
                                uival_value_decref(fv);
                            }
                        }
                        w->table_col_count++;
                    }
                    for (int i = n_arr + 1; i <= nc; i++) { // then any numeric hash entries
                        Value cv;
                        if (!uival_table_get(ct, MAKE_NUMBER((double)i), &cv)) break;
                        TableColumn* col = &w->table_cols[w->table_col_count];
                        col->align = AL_START;
                        col->width = 0;
                        if (IS_STRING(cv)) {
                            StringObject* s = AS_STRING(cv);
                            col->label = arena_dup(ctx, s->chars, s->length);
                        } else if (IS_TABLE(cv)) {
                            Table* cc = AS_TABLE(cv);
                            Value fv;
                            if (uival_table_get(cc, ctx->key_cache[UK_LABEL], &fv)) {
                                if (IS_STRING(fv)) {
                                    StringObject* s = AS_STRING(fv);
                                    col->label = arena_dup(ctx, s->chars, s->length);
                                }
                                uival_value_decref(fv);
                            }
                            if (uival_table_get(cc, ctx->key_cache[UK_ALIGN], &fv)) {
                                if (IS_STRING(fv)) {
                                    StringObject* s = AS_STRING(fv);
                                    col->align = parse_align_n(s->chars, s->length);
                                }
                                uival_value_decref(fv);
                            }
                            if (uival_table_get(cc, ctx->key_cache[UK_WIDTH], &fv)) {
                                if (IS_NUMBER(fv)) col->width = (float)AS_NUMBER(fv);
                                uival_value_decref(fv);
                            }
                        }
                        w->table_col_count++;
                        uival_value_decref(cv);
                    }
                }
            }
            uival_value_decref(cols_v);
        }

        Value rows_v;
        if (uival_table_get(t, ctx->key_cache[UK_ROWS], &rows_v)) {
            if (IS_TABLE(rows_v)) {
                Table* rt = AS_TABLE(rows_v);
                int nc = w->table_col_count;
                int n_arr = rt->array_part ? rt->array_count : 0;
                int nr = n_arr;
                for (int i = n_arr + 1; ; i++) {            // numeric hash entries past the array
                    Value rv;
                    if (!uival_table_get(rt, MAKE_NUMBER((double)i), &rv)) break;
                    uival_value_decref(rv);
                    nr++;
                }
                if (nc > 0 && nr > 0) {                     // allocate the flat cell array
                    size_t ncell = (size_t)nc * (size_t)nr;
                    w->table_cells = (Str*)ui_arena_alloc(ctx, sizeof(Str) * ncell);
                    memset(w->table_cells, 0, sizeof(Str) * ncell);
                }
                w->table_row_count = 0;

                for (int i = 0; i < n_arr; i++) {           // array part first
                    Value rv = rt->array_part[i];
                    if (IS_TABLE(rv)) {
                        Table* rct = AS_TABLE(rv);
                        int n_cells = rct->array_part ? rct->array_count : 0;
                        if (n_cells > nc) n_cells = nc;     // extra cells: ignore
                        for (int c = 0; c < n_cells; c++) {
                            Value cell_v = rct->array_part[c];
                            if (IS_STRING(cell_v)) {
                                StringObject* s = AS_STRING(cell_v);
                                w->table_cells[(size_t)w->table_row_count * (size_t)nc + (size_t)c] =
                                    arena_dup(ctx, s->chars, s->length);
                            }
                        }
                    }
                    w->table_row_count++;
                }
                for (int i = n_arr + 1; i <= nr; i++) {     // then any numeric hash entries
                    Value rv;
                    if (!uival_table_get(rt, MAKE_NUMBER((double)i), &rv)) break;
                    if (IS_TABLE(rv)) {
                        Table* rct = AS_TABLE(rv);
                        int n_cells = rct->array_part ? rct->array_count : 0;
                        if (n_cells > nc) n_cells = nc;
                        for (int c = 0; c < n_cells; c++) {
                            Value cell_v = rct->array_part[c];
                            if (IS_STRING(cell_v)) {
                                StringObject* s = AS_STRING(cell_v);
                                w->table_cells[(size_t)w->table_row_count * (size_t)nc + (size_t)c] =
                                    arena_dup(ctx, s->chars, s->length);
                            }
                        }
                    }
                    w->table_row_count++;
                    uival_value_decref(rv);
                }
            }
            uival_value_decref(rows_v);
        }

        w->table_header = ui_table_get_bool_key(t, ctx->key_cache[UK_HEADER], true);
        w->table_stripe = ui_table_get_bool_key(t, ctx->key_cache[UK_STRIPE], false);
    }

    if (w->kind == WK_TREE) {
        w->tree_indent = (int)ui_table_get_num_key(t, ctx->key_cache[UK_INDENT],
                                                UI_TREE_INDENT);
        if (w->tree_indent < 4)  w->tree_indent = 4;
        if (w->tree_indent > 64) w->tree_indent = 64;

        StrView sv;
        if (ui_table_get_str_view(t, ctx->key_cache[UK_SELECTED], &sv))
            w->tree_selected = arena_dup(ctx, sv.ptr, sv.len);

        Value nv = MAKE_NONE();
        if (uival_table_get(t, ctx->key_cache[UK_NODES], &nv)) {
            if (IS_TABLE(nv)) tree_build_nodes(ctx, w, AS_TABLE(nv));
            uival_value_decref(nv);
        }
    }

    if (w->kind == WK_TABS) {                                    // tabs widget: read its descriptor
        StrView sv;                                              // scratch for string views
        if (ui_table_get_str_view(t, ctx->key_cache[UK_SELECTED], &sv))
            w->tab_selected = arena_dup(ctx, sv.ptr, sv.len);    // key of the selected tab

        // must run before tabs_build_items, which reads tab_default_closeable
        w->tab_show_add          = ui_table_get_bool_key(t, ctx->key_cache[UK_ADD_BUTTON], true);  // render the "+" button
        w->tab_reorder           = ui_table_get_bool_key(t, ctx->key_cache[UK_REORDER],    true);  // allow drag-to-reorder
        w->tab_default_closeable = ui_table_get_bool_key(t, ctx->key_cache[UK_CLOSEABLE],  true);  // per-widget closeable default

        Value tv = MAKE_NONE();                                  // tab array slot
        if (uival_table_get(t, ctx->key_cache[UK_TABS], &tv)) {        // "tabs" field present?
            if (IS_TABLE(tv)) tabs_build_items(ctx, w, AS_TABLE(tv));  // flatten the array into w->tabs
            uival_value_decref(tv);                                    // release the tab array value
        }

        w->tab_hover_idx    = -1;                                // hovered tab index, -1 for none
        w->tab_press_idx    = -1;                                // pressed tab index, -1 for none
        w->tab_press_close  = false;                             // press was not on a close button
        w->tab_hover_close  = false;                             // hover is not on a close button
        w->tab_drag_idx     = -1;                                // no tab being dragged
        w->tab_drag_target  = -1;                                // no drag target slot yet
        w->tab_drag_start_x = 0;                                 // pointer x at press time
        w->tab_drag_cur_x   = 0;                                 // most recent pointer x
        w->tab_drag_grab_dx = 0;                                 // pointer offset from the tab's left edge
        w->tab_add_hover    = false;                             // "+" button not hovered
        w->tab_add_press    = false;                             // "+" button not pressed

        // publish the drag-animation arrays from the persistent state
        w->tab_anim_x = NULL;                                    // no eased x positions yet
        w->tab_anim_w = NULL;                                    // no eased widths yet
        w->tab_anim_n = 0;                                       // no eased entries
        if (st->tab_anim_init && st->tab_anim_n == w->tab_count) {  // animation live and still matching
            w->tab_anim_x = st->tab_anim_x;                      // hand the state's x array to the renderer
            w->tab_anim_w = st->tab_anim_w;                      // hand the state's w array to the renderer
            w->tab_anim_n = st->tab_anim_n;                      // publish the entry count
        }
    }

    if (w->kind == WK_PANEL) {
        StrView ttv;
        if (ui_table_get_str_view(t, ctx->key_cache[UK_TITLE], &ttv))
            w->text = arena_dup(ctx, ttv.ptr, ttv.len);

        w->min_w = (float)ui_table_get_num_key(t, ctx->key_cache[UK_MIN_WIDTH], 0);
        w->max_w = (float)ui_table_get_num_key(t, ctx->key_cache[UK_MAX_WIDTH], 0);
        w->resizable = ui_table_get_bool_key(t, ctx->key_cache[UK_RESIZABLE], (w->min_w > 0 || w->max_w > 0));

        WidgetState* st = ui_state_get(ctx, w->id);
        Value cv;
        if (uival_table_get(t, ctx->key_cache[UK_COLLAPSED], &cv)) {
            if (IS_BOOL(cv)) {
                w->collapsed = AS_BOOL(cv);
                st->collapsed = w->collapsed; // keep script and C in sync
            }
            uival_value_decref(cv);
        } else {
            w->collapsed = st->collapsed;     // fallback to internal state
        }
    }

    if (w->kind == WK_STATUSBAR) {
        Widget* left = ui_widget_alloc(ctx);
        left->kind = WK_HBOX;
        left->id = ui_hash_id(w->id, "__left__", 0);
        left->padding = 4; left->gap = 2;
        widget_add_child(ctx, w, left);

        Widget* spacer = ui_widget_alloc(ctx);
        spacer->kind = WK_SPACER;
        spacer->weight = 1;
        spacer->id = ui_hash_id(w->id, "__spacer__", 0);
        widget_add_child(ctx, w, spacer);

        Widget* right = ui_widget_alloc(ctx);
        right->kind = WK_HBOX;
        right->id = ui_hash_id(w->id, "__right__", 0);
        right->padding = 4; right->gap = 2;
        widget_add_child(ctx, w, right);

        Value lv, rv;
        if (uival_table_get(t, ctx->key_cache[UK_LEFT], &lv)) {
            if (IS_TABLE(lv)) build_status_items(ctx, left, AS_TABLE(lv));
            uival_value_decref(lv);
        }
        if (uival_table_get(t, ctx->key_cache[UK_RIGHT], &rv)) {
            if (IS_TABLE(rv)) build_status_items(ctx, right, AS_TABLE(rv));
            uival_value_decref(rv);
        }
    }

    w->hovered   = st->hovered;                             // restore hover flag
    w->hover_row = st->hover_row;                           // restore tree row hover
    w->pressed   = st->pressed;                             // restore press flag
    w->focused = (ctx->focused_id == w->id);                // reflect current focus
    w->cursor  = st->cursor < 0 ? (int)w->input_value.len : st->cursor;
    w->sel_anchor = st->sel_anchor;                         // restore the selection anchor
    w->scroll_y = st->scroll_y;                             // restore scroll offset

    Value cv;
    if (uival_table_get(t, ctx->key_cache[UK_CHILDREN], &cv)) {   // child descriptor present?
        if (IS_TABLE(cv)) {
            Table* ct = AS_TABLE(cv);

            // if this table is itself a widget descriptor (has a "__t" of its own), it is a single child
            StrView tv;
            bool is_descr = ui_table_get_str_view(ct, ctx->key_cache[UK_T], &tv);

            if (is_descr) {
                Widget* ch = ui_build_tree(ctx, cv, w, 0);
                if (ch) widget_add_child(ctx, w, ch);
            } else {
                // fast path: walk the array part directly
                int i = 1;
                int n_arr = ct->array_part ? ct->array_count : 0;
                for (; i <= n_arr; i++) {
                    Value vv = ct->array_part[i - 1];
                    if (IS_NONE(vv)) break;  // hole: fall through to the hash walk below
                    Widget* ch = ui_build_tree(ctx, vv, w, i - 1);
                    if (ch) widget_add_child(ctx, w, ch);
                }

                // slow path: indices past array_count, or holes inside it that
                // might still resolve to a numeric hash entry
                for (;; i++) {
                    Value vv;
                    if (!uival_table_get(ct, MAKE_NUMBER((double)i), &vv)) break;
                    Widget* ch = ui_build_tree(ctx, vv, w, i - 1);
                    if (ch) widget_add_child(ctx, w, ch);
                    uival_value_decref(vv);
                }
            }
        } else if (!IS_NONE(cv)) {                          // single non-table child
            Widget* ch = ui_build_tree(ctx, cv, w, 0);
            if (ch) widget_add_child(ctx, w, ch);
        }
        uival_value_decref(cv);
    }

    return w;                                               // return the built subtree
}

// mixes a descriptor Value into the running hash
static uint64_t hash_descr_value(UiContext* ctx, uint64_t h, Value v);

// recursive hash of a descriptor tree
static uint64_t hash_descr_table(UiContext* ctx, uint64_t h, Table* t) {
    // hash array-style numeric keys 1..n first
    int j = 1;
    int n_arr = t->array_part ? t->array_count : 0;
    for (; j <= n_arr; j++) {
        Value v = t->array_part[j - 1];
        if (IS_NONE(v)) break;
        uint64_t idx = (uint64_t)j;
        h = ui_hash_bytes64(h, &idx, sizeof(idx));
        h = hash_descr_value(ctx, h, v);
    }
    for (;; j++) {
        Value v;
        if (!uival_table_get(t, MAKE_NUMBER((double)j), &v)) break;
        uint64_t idx = (uint64_t)j;
        h = ui_hash_bytes64(h, &idx, sizeof(idx));
        h = hash_descr_value(ctx, h, v);
        uival_value_decref(v);
    }

    for (int i = 0; i < UK_COUNT; i++) {
        Value v;
        if (!uival_table_get(t, ctx->key_cache[i], &v)) continue;
        h = ui_hash_bytes64(h, &i, sizeof(i));
        if (i == UK_CHILDREN && IS_TABLE(v)) {
            Table* ct = AS_TABLE(v);
            int count = 0;

            // fast path: direct array walk, same trick as the other two callers.
            int jj = 1;
            int n_arr2 = ct->array_part ? ct->array_count : 0;
            for (; jj <= n_arr2; jj++) {
                Value cv = ct->array_part[jj - 1];
                if (IS_NONE(cv)) break;
                h = hash_descr_value(ctx, h, cv);
                count++;
            }
            for (;; jj++) {
                Value cv;
                if (!uival_table_get(ct, MAKE_NUMBER((double)jj), &cv)) break;
                h = hash_descr_value(ctx, h, cv);
                uival_value_decref(cv);
                count++;
            }

            if (count == 0) {
                // no iterable children
                h = hash_descr_value(ctx, h, v);
                count = 1;
            }
            h = ui_hash_bytes64(h, &count, sizeof(count));
        } else {
            h = hash_descr_value(ctx, h, v);
        }
        uival_value_decref(v);
    }
    return h;
}

static uint64_t hash_descr_value(UiContext* ctx, uint64_t h, Value v) {
    if (IS_TABLE(v))       return hash_descr_table(ctx, h, AS_TABLE(v));
    if (IS_STRING(v)) {
        StringObject* s = AS_STRING(v);
        return ui_hash_str_sampled(h, s->chars, s->length);
    }
    if (IS_NUMBER(v)) { double d = AS_NUMBER(v); return ui_hash_bytes64(h, &d, sizeof(d)); }
    if (IS_BOOL(v))   { bool b = AS_BOOL(v);    return ui_hash_bytes64(h, &b, sizeof(b)); }
    return ui_hash_bytes64(h, &v, sizeof(v));                  // none, function, etc.
}

// public wrapper: hash a whole descriptor Value
uint64_t hash_descr_recursive(UiContext* ctx, Value descr) {
    return hash_descr_value(ctx, 0xCBF29CE484222325ULL, descr);
}
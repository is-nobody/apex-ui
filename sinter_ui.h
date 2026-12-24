// sinter_ui.h
// Public C API of the Sinter UI library
// https://github.com/is-nobody/sinter-ui
// MIT license

#ifndef SINTER_UI_H
#define SINTER_UI_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// nan-boxed value cell: none / bool / number / string / table
typedef uint64_t sinter_ui_value;

// the always-available none value (compile-time constant)
#define SINTERUI_NONE ((sinter_ui_value)0x7FF8000000000000ULL)

// opaque ui context; one context owns at most one native window
typedef struct UiContext SinterUIContext;

// constructors; string constructors copy the bytes
sinter_ui_value sinter_ui_make_none(void);
sinter_ui_value sinter_ui_make_bool(bool v);
sinter_ui_value sinter_ui_make_number(double v);
sinter_ui_value sinter_ui_make_string(const char* s, int len);        // len bytes copied
sinter_ui_value sinter_ui_make_string_cstr(const char* s);            // null-terminated
sinter_ui_value sinter_ui_make_table(int hash_capacity);              // also used as array

// reference counting; every value you receive is one reference
void sinter_ui_value_retain(sinter_ui_value v);
void sinter_ui_value_release(sinter_ui_value v);

// type queries
bool sinter_ui_is_none(sinter_ui_value v);
bool sinter_ui_is_bool(sinter_ui_value v);
bool sinter_ui_is_number(sinter_ui_value v);
bool sinter_ui_is_string(sinter_ui_value v);
bool sinter_ui_is_table(sinter_ui_value v);

// accessors; call the matching type query first (undefined otherwise)
double      sinter_ui_get_number(sinter_ui_value v);
bool        sinter_ui_get_bool(sinter_ui_value v);
const char* sinter_ui_get_string_ptr(sinter_ui_value v);   // valid while v is alive
int         sinter_ui_get_string_len(sinter_ui_value v);
char*       sinter_ui_string_dup_cstr(sinter_ui_value v);  // malloc'd copy, free() it

// inserts or updates key -> value; table keeps its own reference to value
bool sinter_ui_table_set(sinter_ui_value t, sinter_ui_value key, sinter_ui_value value);

// looks a key up; on hit *out receives a new reference the caller must release
bool sinter_ui_table_get(sinter_ui_value t, sinter_ui_value key, sinter_ui_value* out);

// removes a key; no-op when absent
void sinter_ui_table_remove(sinter_ui_value t, sinter_ui_value key);

// number of live entries (array part + hash part)
int  sinter_ui_table_size(sinter_ui_value t);

// snapshot of all keys; free() the returned array and release each key value
sinter_ui_value* sinter_ui_table_keys(sinter_ui_value t, int* out_count);

// same as sinter_ui_table_set/get but with a plain c string key
bool sinter_ui_table_set_cstr(sinter_ui_value t, const char* key, sinter_ui_value value);
bool sinter_ui_table_get_cstr(sinter_ui_value t, const char* key, sinter_ui_value* out);

// typed convenience setters (c string key)
bool sinter_ui_table_set_number(sinter_ui_value t, const char* key, double v);
bool sinter_ui_table_set_bool(sinter_ui_value t, const char* key, bool v);
bool sinter_ui_table_set_string(sinter_ui_value t, const char* key, const char* v);

// typed convenience getters (c string key); return false on miss/type mismatch
bool sinter_ui_table_get_number(sinter_ui_value t, const char* key, double* out);
bool sinter_ui_table_get_bool(sinter_ui_value t, const char* key, bool* out);
bool sinter_ui_table_get_string(sinter_ui_value t, const char* key,
                             const char** out_ptr, int* out_len);  // borrowed ptr

// array helpers (1-based integer keys, like the sinter language)
bool sinter_ui_array_push(sinter_ui_value arr, sinter_ui_value v);   // append, returns success
sinter_ui_value sinter_ui_array_get(sinter_ui_value arr, int index); // 1-based; none if out of range
int  sinter_ui_array_count(sinter_ui_value arr);                  // length of the array part

// creates an empty ui context (no window yet); null on allocation failure
SinterUIContext* sinter_ui_context_create(void);

// destroys the context, closing the window if still open
void sinter_ui_context_destroy(SinterUIContext* ctx);

// opens the native window
sinter_ui_value sinter_ui_init(SinterUIContext* ctx, sinter_ui_value opts);

// value-free convenience for sinter_ui_init
bool sinter_ui_open(SinterUIContext* ctx, const char* title, int width, int height);

// closes the native window; the context stays usable for a new sinter_ui_init
void sinter_ui_shutdown(SinterUIContext* ctx);

// value-level render
void sinter_ui_render_value(SinterUIContext* ctx, sinter_ui_value tree);

// blocks until the next event and returns it as a table
sinter_ui_value sinter_ui_next_event(SinterUIContext* ctx);

// host callback for sinter_ui_run
typedef sinter_ui_value (*sinter_ui_run_fn)(void* user, sinter_ui_value event);

// drives the message loop with batched repaints until the window closes
sinter_ui_value sinter_ui_run(SinterUIContext* ctx, sinter_ui_run_fn fn, void* user);

// sets the native window title (and the custom titlebar text)
void sinter_ui_set_title(SinterUIContext* ctx, const char* title);

// current client area size as a {w, h} table
sinter_ui_value sinter_ui_window_size(SinterUIContext* ctx);

// native "open file" / "open folder" pickers
sinter_ui_value sinter_ui_open_file(SinterUIContext* ctx, sinter_ui_value opts);
sinter_ui_value sinter_ui_open_folder(SinterUIContext* ctx, sinter_ui_value opts);

// native "save file" picker
sinter_ui_value sinter_ui_save_as(SinterUIContext* ctx, const char* content,
                            int content_len, sinter_ui_value opts);

// fullscreen helpers; return the resulting fullscreen state
bool sinter_ui_set_fullscreen(SinterUIContext* ctx, bool enable);
bool sinter_ui_toggle_fullscreen(SinterUIContext* ctx);

// modal dialog. descr fields: key, title, message (strings)
void sinter_ui_dialog(SinterUIContext* ctx, sinter_ui_value descr);

// desktop notification popup
void sinter_ui_notification(SinterUIContext* ctx, sinter_ui_value descr);

// installs a window menu bar from a descriptor array
void sinter_ui_menubar(SinterUIContext* ctx, sinter_ui_value descr);

// context menu at the current cursor position / at explicit coordinates
void sinter_ui_context_menu_open(SinterUIContext* ctx, sinter_ui_value items);
void sinter_ui_context_menu_open_at(SinterUIContext* ctx, sinter_ui_value items, int x, int y);
void sinter_ui_context_menu_close(SinterUIContext* ctx);

// table of named key / modifier constants
sinter_ui_value sinter_ui_key_constants(void);

// name-based dispatcher over the value layer ("ui.button", "ui.init", ...)
bool sinter_ui_call(SinterUIContext* ctx, const char* name,
                 int argc, const sinter_ui_value* args, sinter_ui_value* result);

// widget options for the node constructors
typedef struct {
    const char* id;         // stable widget identity, reported back by events
    const char* css_class;  // styling tag; stored on the descriptor for hosts
    const char* size_name;  // built-in icon drawn inside the widget ("save", ...)
    double      width;      // explicit pixel width, 0 = auto
    double      height;     // explicit pixel height, 0 = auto
    double      size;       // explicit icon glyph size, 0 = widget default
    bool        disabled;   // greyed out and input-ignoring
    bool        checked;    // initial checkbox state
} SinterUIOpts;

// opaque, context-owned widget handle (see the ownership model up top)
typedef struct SinterUINode SinterUINode;

// a push button with a text label
SinterUINode* sinter_ui_button(SinterUIContext* ctx, const char* label);
SinterUINode* sinter_ui_button_ex(SinterUIContext* ctx, const char* label, SinterUIOpts opts);

// an icon widget showing a built-in glyph ("lightning", "home", "search", ...)
// from the 18-glyph set below; opts.size scales it, opts.id names it for events
SinterUINode* sinter_ui_icon(SinterUIContext* ctx, const char* name);
SinterUINode* sinter_ui_icon_ex(SinterUIContext* ctx, const char* name, SinterUIOpts opts);

// a line of body text
SinterUINode* sinter_ui_label(SinterUIContext* ctx, const char* text);
SinterUINode* sinter_ui_label_ex(SinterUIContext* ctx, const char* text, SinterUIOpts opts);

// a line of heading text (larger font)
SinterUINode* sinter_ui_heading(SinterUIContext* ctx, const char* text);
SinterUINode* sinter_ui_heading_ex(SinterUIContext* ctx, const char* text, SinterUIOpts opts);

// a horizontal rule
SinterUINode* sinter_ui_separator(SinterUIContext* ctx);
SinterUINode* sinter_ui_separator_ex(SinterUIContext* ctx, SinterUIOpts opts);

// an empty flexible gap; opts.width / opts.height make it a fixed-size gap
SinterUINode* sinter_ui_spacer(SinterUIContext* ctx);
SinterUINode* sinter_ui_spacer_ex(SinterUIContext* ctx, SinterUIOpts opts);

// a checkbox with a text label; opts.checked sets the initial state
SinterUINode* sinter_ui_checkbox(SinterUIContext* ctx, const char* label);
SinterUINode* sinter_ui_checkbox_ex(SinterUIContext* ctx, const char* label, SinterUIOpts opts);

// a single-line text input; text is the initial content
SinterUINode* sinter_ui_input(SinterUIContext* ctx, const char* text);
SinterUINode* sinter_ui_input_ex(SinterUIContext* ctx, const char* text, SinterUIOpts opts);

// a dropdown ("select") showing `selected`; items is an array of n labels
SinterUINode* sinter_ui_dropdown(SinterUIContext* ctx, const char* selected,
                            const char* const* items, size_t n);
SinterUINode* sinter_ui_dropdown_ex(SinterUIContext* ctx, const char* selected,
                               const char* const* items, size_t n, SinterUIOpts opts);

// vertical stack of children
SinterUINode* sinter_ui_column(SinterUIContext* ctx, SinterUINode* const* kids, size_t n);
SinterUINode* sinter_ui_column_ex(SinterUIContext* ctx, SinterUINode* const* kids,
                             size_t n, SinterUIOpts opts);

// horizontal row of children
SinterUINode* sinter_ui_row(SinterUIContext* ctx, SinterUINode* const* kids, size_t n);
SinterUINode* sinter_ui_row_ex(SinterUIContext* ctx, SinterUINode* const* kids,
                          size_t n, SinterUIOpts opts);

// grid laying the children out row-major into `cols` equal-weight columns
SinterUINode* sinter_ui_grid(SinterUIContext* ctx, int cols, SinterUINode* const* kids, size_t n);
SinterUINode* sinter_ui_grid_ex(SinterUIContext* ctx, int cols, SinterUINode* const* kids,
                           size_t n, SinterUIOpts opts);

// atomically commits a new tree from the root nodes
void sinter_ui_render(SinterUIContext* ctx, SinterUINode* const* roots, size_t n);

// convenience for a single root
void sinter_ui_render_one(SinterUIContext* ctx, SinterUINode* root);

// number of built-in icon glyphs ("lightning", "home", "search", ...)
int  sinter_ui_icon_count(void);

// canonical name of glyph index i; null when out of range
const char* sinter_ui_icon_name(int i);

// resolves a name (or alias: "bolt", "gear", "x", ...) to a glyph index; -1 when unknown
int  sinter_ui_icon_find(const char* name);

// null-terminated list of every built-in icon name, canonical order
const char* const* sinter_ui_icon_names(void);

// releases the staged nodes and the committed tree without rendering
void sinter_ui_clear(SinterUIContext* ctx);

// an event handed to a SinterUIHandler; only valid inside the callback
typedef struct SinterUIEvent SinterUIEvent;

// user callback; ev is owned by the framework and dies right after the call
typedef void (*SinterUIHandler)(const SinterUIEvent* ev, void* userdata);

// pumps the window once and hands every queued event to the handler in order
void sinter_ui_poll_events(SinterUIContext* ctx, SinterUIHandler handler, void* userdata);

// event kind
const char* sinter_ui_event_type(const SinterUIEvent* ev);

// identity (SinterUIOpts.id) of the widget that produced the event
const char* sinter_ui_event_id(const SinterUIEvent* ev);

// numeric field lookup ("value", "x", "y", "key_code", "mods", "scroll_dy")
double sinter_ui_event_num(const SinterUIEvent* ev, const char* key);

// string field lookup ("key", "value", "widget", "action", ...)
const char* sinter_ui_event_str(const SinterUIEvent* ev, const char* key);

// internal key codes used in key events
#define SINTERUI_KEY_ESCAPE     0xFF1B
#define SINTERUI_KEY_ENTER      0xFF0D
#define SINTERUI_KEY_TAB        0xFF09
#define SINTERUI_KEY_BACKSPACE  0xFF08
#define SINTERUI_KEY_DELETE     0xFFFF
#define SINTERUI_KEY_INSERT     0xFF63
#define SINTERUI_KEY_HOME       0xFF50
#define SINTERUI_KEY_END        0xFF57
#define SINTERUI_KEY_PAGE_UP    0xFF55
#define SINTERUI_KEY_PAGE_DOWN  0xFF56
#define SINTERUI_KEY_LEFT       0xFF51
#define SINTERUI_KEY_RIGHT      0xFF53
#define SINTERUI_KEY_UP         0xFF52
#define SINTERUI_KEY_DOWN       0xFF54
#define SINTERUI_KEY_SPACE      0x20
#define SINTERUI_KEY_F1         0xFFBE
#define SINTERUI_KEY_F2         0xFFBF
#define SINTERUI_KEY_F3         0xFFC0
#define SINTERUI_KEY_F4         0xFFC1
#define SINTERUI_KEY_F5         0xFFC2
#define SINTERUI_KEY_F6         0xFFC3
#define SINTERUI_KEY_F7         0xFFC4
#define SINTERUI_KEY_F8         0xFFC5
#define SINTERUI_KEY_F9         0xFFC6
#define SINTERUI_KEY_F10        0xFFC7
#define SINTERUI_KEY_F11        0xFFC8
#define SINTERUI_KEY_F12        0xFFC9
#define SINTERUI_MOD_SHIFT      1
#define SINTERUI_MOD_CTRL       2
#define SINTERUI_MOD_ALT        4

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SINTER_UI_H
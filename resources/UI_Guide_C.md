# Apex UI Guide for C (27.03)
Apex UI is a small native UI library: a real OS window with widgets, menus, dialogs, notifications and file pickers, drawn by the library itself. This guide is for people who know C and are using Apex UI for the first time. Everything is declared in `apex_ui.h`.

## Table of Contents
- [Building](#building)
- [Hello World](#hello-world)
- [How It Works](#how-it-works)
- [The Node API](#the-node-api)
- [Events](#events)
- [Values and Memory](#values-and-memory)
- [The Value API](#the-value-api)
- [Widget Reference](#widget-reference)
- [Layout](#layout)
- [Identity and State](#identity-and-state)
- [Menus](#menus)
- [Dialogs and Notifications](#dialogs-and-notifications)
- [Window and Files](#window-and-files)
- [Keyboard](#keyboard)
- [Function Index](#function-index)

## Building
The easiest way is to add Apex UI to your CMake project:

```cmake
cmake_minimum_required(VERSION 3.16)
project(hello C)

add_subdirectory(apex-ui)
add_executable(hello main.c)
target_link_libraries(hello PRIVATE apex-ui)
```

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The `apex-ui` target brings its include directory and platform libraries with it.

## Hello World
```c
#include "apex_ui.h"

#include <stdbool.h>
#include <string.h>

static void on_event(const ApexUIEvent* ev, void* userdata) {
    bool* running = userdata;
    if (strcmp(apex_ui_event_type(ev), "close") == 0)
        *running = false;
}

int main(void) {
    ApexUIContext* ui = apex_ui_context_create();
    if (!ui) return 1;
    if (!apex_ui_open(ui, "Hello", 640, 480)) {
        apex_ui_context_destroy(ui);
        return 1;
    }

    apex_ui_render_one(ui, apex_ui_label(ui, "Hello, World!"));

    bool running = true;
    while (running)
        apex_ui_poll_events(ui, on_event, &running);

    apex_ui_context_destroy(ui);
    return 0;
}
```

- `apex_ui_context_create` creates the library state. One context owns at most one window.
- `apex_ui_open` opens the window with a title, width and height.
- `apex_ui_label` describes a line of text, and `apex_ui_render_one` shows it.
- `apex_ui_poll_events` processes the window's messages and calls your handler once per event.
- `apex_ui_context_destroy` closes the window and frees everything.

## How It Works
You never change a widget after creating it. Instead you keep your data in your own variables, **describe** the whole window from that data, and render the description. When the data changes, describe and render again. The library compares the new tree with the old one and repaints only what changed.

There are two ways to describe a window:

|                | Node API                                                                                      | Value API                     |
|----------------|-----------------------------------------------------------------------------------------------|-------------------------------|
| Style          | Plain C functions                                                                             | Named constructors and tables |
| Memory         | Handled for you                                                                               | Reference counted             |
| Widgets        | Button, label, heading, icon, separator, spacer, checkbox, input, dropdown, column, row, grid | All widgets                   |
| Layout options | Width and height                                                                              | All options                   |

Start with the node API. Move to the value API when you need a table, tree, tabs, panel, scrolling, `weight` or `padding`.

## The Node API
Each constructor returns an `ApexUINode*`. Put nodes into containers, then pass the root to a render call. A counter:

```c
#include "apex_ui.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    ApexUIContext* ui;
    int count;
    bool running;
} App;

static void show(App* app) {
    char text[64];
    snprintf(text, sizeof text, "Clicked %d times", app->count);

    ApexUINode* rows[] = {
        apex_ui_heading(app->ui, "Counter"),
        apex_ui_label(app->ui, text),
        apex_ui_button_ex(app->ui, "Add one", (ApexUIOpts){ .id = "inc" }),
    };
    apex_ui_render_one(app->ui, apex_ui_column(app->ui, rows, 3));
}

static void on_event(const ApexUIEvent* ev, void* userdata) {
    App* app = userdata;
    const char* type = apex_ui_event_type(ev);

    if (strcmp(type, "close") == 0) {
        app->running = false;
    } else if (strcmp(type, "click") == 0 &&
               strcmp(apex_ui_event_id(ev), "inc") == 0) {
        app->count++;
        show(app);
    }
}

int main(void) {
    App app = { apex_ui_context_create(), 0, true };
    if (!app.ui) return 1;
    if (!apex_ui_open(app.ui, "Counter", 360, 200)) {
        apex_ui_context_destroy(app.ui);
        return 1;
    }
    show(&app);
    while (app.running)
        apex_ui_poll_events(app.ui, on_event, &app);
    apex_ui_context_destroy(app.ui);
    return 0;
}
```

Rules for nodes:
- A node handle is **consumed by the next render**. Never store it; build new ones each time.
- You do not free nodes.
- Strings are copied, so a local buffer such as `text` above is fine.
- `apex_ui_render(ui, roots, n)` renders several roots stacked vertically. `apex_ui_clear(ui)` empties the window.

### Node options
Every constructor has an `_ex` form that takes an `ApexUIOpts`. Set only the fields you need:

| Field             | Meaning                                                |
|-------------------|--------------------------------------------------------|
| `id`              | Identity of the widget, returned by `apex_ui_event_id` |
| `css_class`       | Stored on the widget; does not change its look         |
| `size_name`       | Name of a built-in icon drawn in the widget            |
| `width`, `height` | Fixed size in pixels; 0 means automatic                |
| `size`            | Icon size in pixels                                    |
| `disabled`        | Greyed out and ignores input                           |
| `checked`         | State of a checkbox                                    |

## Events
An event is valid **only inside the handler**. Copy any string you want to keep.

| Function                       | Returns                                              |
|--------------------------------|------------------------------------------------------|
| `apex_ui_event_type(ev)`       | Event kind                                           |
| `apex_ui_event_id(ev)`         | The source's id (`key`), or `""`                     |
| `apex_ui_event_str(ev, field)` | A string field, or `NULL` if missing or not a string |
| `apex_ui_event_num(ev, field)` | A number or boolean field, or 0 if missing           |

| Type          | `widget` field                                                   | Meaning                        | Other fields                            |
|---------------|------------------------------------------------------------------|--------------------------------|-----------------------------------------|
| `click`       | widget kind, `menuitem`, `tree`, `tab`, `tab_add`, `status_item` | Clicked or chosen              | `x`, `y`                                |
| `right_click` | widget kind                                                      | Right mouse button             |                                         |
| `change`      | `input`, `text_area`                                             | Text edited                    | `value`: full text                      |
| `change`      | `number_input`                                                   | Number stepped                 | `value`: number                         |
| `change`      | `checkbox`                                                       | Toggled                        | `value`: boolean                        |
| `change`      | `dropdown`                                                       | Option picked                  | `value`: string                         |
| `change`      | `tree`                                                           | Parent node clicked            | `value`: requested expanded state       |
| `change`      | `tab_close`                                                      | Tab close button               | `next`: tab to select                   |
| `change`      | `tab_move`                                                       | Tab dragged                    | `from`, `value`: 0-based indexes        |
| `change`      | `panel_resize`                                                   | Panel resized                  | `value`: width                          |
| `change`      | `panel_close`                                                    | Panel closed                   |                                         |
| `dialog`      | `dialog`                                                         | Dialog answered                | `value`: JSON string                    |
| `key`         |                                                                  | Key pressed                    | `key_code`, `mods`, `value`: typed text |
| `scroll`      |                                                                  | Wheel outside scrollable areas | `scroll_dy`                             |
| `resize`      |                                                                  | Window resized                 |                                         |
| `close`       |                                                                  | Window closing                 |                                         |
| `none`        | `notification`                                                   | Notification closed            |                                         |

Typing into a number input sends `widget = "input"` with a string value; stepping it sends `number_input` with a number.

A handler that reads a text field and a checkbox:

```c
static char name[128];
static bool loud;

static void on_form_event(const ApexUIEvent* ev, void* userdata) {
    (void)userdata;
    if (strcmp(apex_ui_event_type(ev), "change") != 0) return;

    const char* id = apex_ui_event_id(ev);
    if (strcmp(id, "name") == 0) {
        const char* text = apex_ui_event_str(ev, "value");
        snprintf(name, sizeof name, "%s", text ? text : "");
    } else if (strcmp(id, "loud") == 0) {
        loud = apex_ui_event_num(ev, "value") != 0;
    }
}
```

## Values and Memory
The value API works with `apex_ui_value`, which holds none, a boolean, a number, a string or a table. Tables serve both as records (string keys) and as arrays (1-based).

The ownership rules:
1. A value returned by a `make_` function, a constructor, a `_get` function or `apex_ui_next_event` is **yours**: call `apex_ui_value_release` when done.
2. Storing a value in a table does **not** take your reference. Release yours afterwards.
3. Booleans, numbers and none need no release, though releasing them is harmless.
4. `apex_ui_table_set_string`, `_set_number` and `_set_bool` manage the reference for you.

```c
static void table_demo(void) {
    apex_ui_value item = apex_ui_make_table(8);
    apex_ui_table_set_string(item, "label", "Open");
    apex_ui_table_set_string(item, "key", "open");

    apex_ui_value items = apex_ui_make_table(8);
    apex_ui_array_push(items, item);
    apex_ui_value_release(item);   /* the array keeps its own reference */

    apex_ui_value_release(items);
}
```

## The Value API
`apex_ui_call(ctx, name, argc, args, &result)` runs a constructor by name, such as `"ui.button"`. It returns `false` for an unknown name. The arguments stay yours.

Writing releases by hand gets long, so this guide uses four helpers. Each one **takes over** the references you pass in, so calls can be nested. Copy them into your program:

```c
/* helpers */
static apex_ui_value str(const char* s) {
    return apex_ui_make_string_cstr(s);
}

static apex_ui_value build(ApexUIContext* ui, const char* name, int argc,
                           apex_ui_value a, apex_ui_value b, apex_ui_value c) {
    apex_ui_value args[3] = { a, b, c };
    apex_ui_value out = APEXUI_NONE;
    apex_ui_call(ui, name, argc, args, &out);
    for (int i = 0; i < argc; i++) apex_ui_value_release(args[i]);
    return out;
}

static apex_ui_value list(int n, ...) {
    apex_ui_value arr = apex_ui_make_table(8);
    va_list ap;
    va_start(ap, n);
    for (int i = 0; i < n; i++) {
        apex_ui_value v = va_arg(ap, apex_ui_value);
        apex_ui_array_push(arr, v);
        apex_ui_value_release(v);
    }
    va_end(ap);
    return arr;
}

static apex_ui_value keyed(const char* key) {
    apex_ui_value o = apex_ui_make_table(8);
    apex_ui_table_set_string(o, "key", key);
    return o;
}
```

They need `<stdarg.h>`. Show a tree with `apex_ui_render_value`, which keeps its own reference:

```c
static void show_settings(ApexUIContext* ui) {
    apex_ui_value opts = apex_ui_make_table(8);
    apex_ui_table_set_number(opts, "padding", 16);

    apex_ui_value tree = build(ui, "ui.vbox", 2,
        list(2,
            build(ui, "ui.heading", 1, str("Settings"), APEXUI_NONE, APEXUI_NONE),
            build(ui, "ui.button", 2, str("Close"), keyed("close"), APEXUI_NONE)),
        opts, APEXUI_NONE);

    apex_ui_render_value(ui, tree);
    apex_ui_value_release(tree);
}
```

Events from such trees arrive in the same `apex_ui_poll_events` handler.

### Running with a callback
Instead of polling, `apex_ui_run` can own the loop until the window closes. Your callback receives the event as a table it must **not** release. It returns a new tree (the library takes it over) or `apex_ui_make_none()` to keep the current one.

```c
static apex_ui_value on_run_event(void* user, apex_ui_value event) {
    ApexUIContext* ui = user;
    const char* type = NULL;
    const char* key = NULL;
    apex_ui_table_get_string(event, "type", &type, NULL);
    apex_ui_table_get_string(event, "key", &key, NULL);

    if (type && key && strcmp(type, "click") == 0 && strcmp(key, "close") == 0)
        apex_ui_shutdown(ui);
    return apex_ui_make_none();
}

static void run_app(ApexUIContext* ui) {
    apex_ui_run(ui, on_run_event, ui);
}
```

A third option is `apex_ui_next_event(ui)`, which blocks and returns one event table that you must release. Use only one of the three loop styles.

## Widget Reference
The arguments are listed in the order `build` passes them. `opts` is always optional.

| Name                                                         | Arguments                                                     |
|--------------------------------------------------------------|---------------------------------------------------------------|
| `ui.text`, `ui.heading`                                      | content, opts                                                 |
| `ui.button`                                                  | label, opts                                                   |
| `ui.checkbox`                                                | label, checked, opts                                          |
| `ui.input`, `ui.text_area`                                   | current text, opts                                            |
| `ui.number_input`                                            | value, opts (`min`, `max`, `step`)                            |
| `ui.dropdown`                                                | selected string, array of strings, opts                       |
| `ui.table`                                                   | columns, rows, opts (`header`, `stripe`)                      |
| `ui.tree`                                                    | nodes, opts (`selected`, `indent`)                            |
| `ui.tabs`                                                    | tabs, opts (`selected`, `closeable`, `add_button`, `reorder`) |
| `ui.icon`                                                    | name, size or opts                                            |
| `ui.separator`                                               | opts                                                          |
| `ui.spacer`                                                  | size (fixed width) or none (flexible), opts                   |
| `ui.statusbar`                                               | table with `left` and `right` item arrays                     |
| `ui.vbox`, `ui.hbox`, `ui.panel`, `ui.vscroll`, `ui.hscroll` | array of children, opts                                       |

`ui.text_area` also accepts `rows` (2 to 20), `gutter` (line numbers) and `bare` (no border).

### Form controls
```c
static apex_ui_value form(ApexUIContext* ui) {
    apex_ui_value limits = keyed("port");
    apex_ui_table_set_number(limits, "min", 1);
    apex_ui_table_set_number(limits, "max", 65535);

    return build(ui, "ui.vbox", 1, list(4,
        build(ui, "ui.input", 2, str(""), keyed("name"), APEXUI_NONE),
        build(ui, "ui.checkbox", 3, str("Dark mode"),
              apex_ui_make_bool(false), keyed("dark")),
        build(ui, "ui.dropdown", 3, str("Medium"),
              list(3, str("Small"), str("Medium"), str("Large")), keyed("size")),
        build(ui, "ui.number_input", 2, apex_ui_make_number(8080), limits, APEXUI_NONE)),
        APEXUI_NONE, APEXUI_NONE);
}
```

Inputs have no placeholder; the first argument is the text in the field. Limits of a number input apply when it is stepped, so check typed values yourself.

### Table
Columns are strings, or tables with `label`, `align` (`start`, `center`, `end`) and `width`. **Cells must be strings.**

```c
static apex_ui_value goods(ApexUIContext* ui) {
    return build(ui, "ui.table", 2,
        list(2, str("Item"), str("Price")),
        list(2, list(2, str("Apple"), str("1.20")),
                list(2, str("Pear"), str("1.50"))),
        APEXUI_NONE);
}
```

### Tree and tabs
Tree nodes are tables with `label`, `key`, `expanded` and `nodes`. A click on a parent sends `change`: store the new state and render again. Tabs are tables with `label`, `key` and `closeable`. The tabs widget is only the strip, so draw the page below it yourself and apply select, add, close and move events to your own list.

```c
static apex_ui_value node(const char* label, const char* key) {
    apex_ui_value n = keyed(key);
    apex_ui_table_set_string(n, "label", label);
    return n;
}

static apex_ui_value browser_view(ApexUIContext* ui, bool open, const char* tab) {
    apex_ui_value folder = node("src", "src");
    apex_ui_table_set_bool(folder, "expanded", open);
    apex_ui_value files = list(1, node("main.c", "main"));
    apex_ui_table_set_cstr(folder, "nodes", files);
    apex_ui_value_release(files);

    apex_ui_value opts = apex_ui_make_table(8);
    apex_ui_table_set_string(opts, "selected", tab);

    return build(ui, "ui.vbox", 1, list(2,
        build(ui, "ui.tabs", 2,
              list(2, node("Files", "files"), node("About", "about")),
              opts, APEXUI_NONE),
        build(ui, "ui.tree", 1, list(1, folder), APEXUI_NONE, APEXUI_NONE)),
        APEXUI_NONE, APEXUI_NONE);
}
```

### Status bar
Items take `text`, `key`, `tooltip`, `icon` and `size`. An icon is drawn left of the text.

```c
static apex_ui_value status(ApexUIContext* ui) {
    apex_ui_value item = keyed("state");
    apex_ui_table_set_string(item, "text", "Ready");
    apex_ui_table_set_string(item, "icon", "info");

    apex_ui_value bar = apex_ui_make_table(8);
    apex_ui_value left = list(1, item);
    apex_ui_table_set_cstr(bar, "left", left);
    apex_ui_value_release(left);

    return build(ui, "ui.statusbar", 1, bar, APEXUI_NONE, APEXUI_NONE);
}
```

### Icons
The built-in names are `lightning`, `home`, `search`, `settings`, `user`, `star`, `heart`, `check`, `close`, `plus`, `minus`, `trash`, `folder`, `file`, `download`, `upload`, `info` and `warning`. `apex_ui_icon_count`, `apex_ui_icon_name` and `apex_ui_icon_names` list them, and `apex_ui_icon_find` returns the index for a name or alias (such as `gear` or `x`), or -1.

## Layout
`vbox`, `panel` and `vscroll` stack children vertically; `hbox` and `hscroll` place them side by side. In the node API these are `apex_ui_column` and `apex_ui_row`, plus `apex_ui_grid(ui, cols, kids, n)` for equal columns.

These options need the value API (except `width`, `height` and `disabled`):

| Option                          | Meaning                                                                                                    |
|---------------------------------|------------------------------------------------------------------------------------------------------------|
| `width`, `height`               | Fixed size                                                                                                 |
| `min_width`, `max_width`        | Width limits                                                                                               |
| `weight`                        | Share of the free space along the parent's direction                                                       |
| `align`                         | This widget across the parent: `start`, `center`, `end`, `stretch` (default)                               |
| `gap`                           | Space between children (default 8)                                                                         |
| `padding`                       | Inner space (default 0)                                                                                    |
| `justify`                       | `start`, `center`, `end`, `space-between`, `space-around`, `space-evenly`; ignored if a child has `weight` |
| `visible`, `disabled`, `on_top` | Booleans                                                                                                   |
| `tooltip`, `tooltip_delay`      | Hover text and delay in seconds                                                                            |

A panel also takes `title` (adds a header with a close button), `collapsed` and `resizable`. After `panel_close`, render it with `visible` set to false. Give a scroll container a `weight` or fixed size so its content can overflow:

```c
static apex_ui_value long_list(ApexUIContext* ui) {
    apex_ui_value lines = apex_ui_make_table(128);
    for (int i = 1; i <= 100; i++) {
        char text[32];
        snprintf(text, sizeof text, "Line %d", i);
        apex_ui_value line = build(ui, "ui.text", 1, str(text),
                                   APEXUI_NONE, APEXUI_NONE);
        apex_ui_array_push(lines, line);
        apex_ui_value_release(line);
    }
    apex_ui_value opts = apex_ui_make_table(8);
    apex_ui_table_set_number(opts, "weight", 1);
    return build(ui, "ui.vscroll", 2, lines, opts, APEXUI_NONE);
}
```

## Identity and State
The library remembers focus, caret, typed text and scroll position for each widget. It recognises a widget by its parent and its key (`id` in the node API), or by its position if it has none. Give every interactive widget a unique, stable key.

Checkboxes, dropdowns, tree expansion and tabs show **what you describe**: update your data on `change` and render again. A text field keeps the user's typing while you pass the same text; pass different text to replace it, or change the key to reset it.

## Menus
The menu bar and context menu take an array of tables. An item has `label`, `key`, `items` (submenu), `shortcut` (a hint only) or `separator`. Choosing one sends `click` with its key.

```c
static void install_menu(ApexUIContext* ui) {
    apex_ui_value open = keyed("open");
    apex_ui_table_set_string(open, "label", "Open");
    apex_ui_table_set_string(open, "shortcut", "Ctrl+O");

    apex_ui_value line = apex_ui_make_table(8);
    apex_ui_table_set_bool(line, "separator", true);

    apex_ui_value quit = keyed("quit");
    apex_ui_table_set_string(quit, "label", "Quit");

    apex_ui_value file = apex_ui_make_table(8);
    apex_ui_table_set_string(file, "label", "File");
    apex_ui_value items = list(3, open, line, quit);
    apex_ui_table_set_cstr(file, "items", items);
    apex_ui_value_release(items);

    apex_ui_value bar = list(1, file);
    apex_ui_menubar(ui, bar);
    apex_ui_value_release(bar);
}
```

`apex_ui_menubar(ui, APEXUI_NONE)` removes the bar. For context menus use `apex_ui_context_menu_open(ui, items)`, `apex_ui_context_menu_open_at(ui, items, x, y)` and `apex_ui_context_menu_close(ui)`.

## Dialogs and Notifications
A dialog has `key`, `title`, `message`, `fields` (`key`, `label`, `placeholder`, `default`) and `buttons` (`id`, `label`, `primary`). It needs at least one button. The call returns at once; the answer arrives as a `dialog` event.

```c
static void ask_delete(ApexUIContext* ui) {
    apex_ui_value cancel = apex_ui_make_table(8);
    apex_ui_table_set_string(cancel, "id", "cancel");
    apex_ui_table_set_string(cancel, "label", "Cancel");

    apex_ui_value ok = apex_ui_make_table(8);
    apex_ui_table_set_string(ok, "id", "ok");
    apex_ui_table_set_string(ok, "label", "Delete");
    apex_ui_table_set_bool(ok, "primary", true);

    apex_ui_value d = keyed("delete");
    apex_ui_table_set_string(d, "title", "Delete file?");
    apex_ui_table_set_string(d, "message", "This cannot be undone.");
    apex_ui_value buttons = list(2, cancel, ok);
    apex_ui_table_set_cstr(d, "buttons", buttons);
    apex_ui_value_release(buttons);

    apex_ui_dialog(ui, d);
    apex_ui_value_release(d);
}
```

The event's `value` is JSON such as `{"action":"ok"}`, with a `fields` object if the dialog has fields. Parse it with a JSON library; for a simple confirmation, `strstr(value, "\"action\":\"ok\"")` is enough. Do not use the event's `action` field: it currently reads `cancel` for every button.

A notification has `key`, `title`, `message`, `timeout` (seconds, default 4; 0 stays open) and `close` (show a close button):

```c
static void notify_saved(ApexUIContext* ui) {
    apex_ui_value n = keyed("saved");
    apex_ui_table_set_string(n, "title", "Saved");
    apex_ui_table_set_string(n, "message", "Your file was saved.");
    apex_ui_notification(ui, n);
    apex_ui_value_release(n);
}
```

## Window and Files
`apex_ui_open` is the short way to open a window. `apex_ui_init(ui, opts)` also accepts `min_width`, `min_height` and `titlebar` (false uses the system frame). Its result is a boolean value.

Other window functions are `apex_ui_set_title`, `apex_ui_window_size` (a table with `w` and `h`), `apex_ui_set_fullscreen`, `apex_ui_toggle_fullscreen` and `apex_ui_shutdown`.

The pickers take options with `title`, `default` and `filters` (tables with `name` and `pattern`). They block, need an open window, and return a path string or none. `apex_ui_save_as` also writes the content to the chosen file.

```c
static void save_text(ApexUIContext* ui, const char* text) {
    double w = 0;
    apex_ui_value size = apex_ui_window_size(ui);
    apex_ui_table_get_number(size, "w", &w);
    apex_ui_value_release(size);

    apex_ui_value path = apex_ui_save_as(ui, text, (int)strlen(text), APEXUI_NONE);
    if (apex_ui_is_string(path))
        apex_ui_set_title(ui, apex_ui_get_string_ptr(path));
    apex_ui_value_release(path);
}
```

## Keyboard
Key events carry `key_code`, `mods` and, for printable keys, `value`. Compare with `APEXUI_KEY_*` and `APEXUI_MOD_*`:

```c
static void on_key(const ApexUIEvent* ev, void* userdata) {
    ApexUIContext* ui = userdata;
    if (strcmp(apex_ui_event_type(ev), "key") != 0) return;

    int code = (int)apex_ui_event_num(ev, "key_code");
    if (code == APEXUI_KEY_F11)
        apex_ui_toggle_fullscreen(ui);
}
```

Text fields already handle select all, copy, cut, paste, undo, redo and word delete. Tab moves focus. `apex_ui_key_constants()` returns the same constants as a table.

## Function Index
| Group     | Functions                                                                                                                                                          |
|-----------|--------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| Context   | `apex_ui_context_create`, `apex_ui_context_destroy`                                                                                                                |
| Window    | `apex_ui_open`, `apex_ui_init`, `apex_ui_shutdown`, `apex_ui_set_title`, `apex_ui_window_size`, `apex_ui_set_fullscreen`, `apex_ui_toggle_fullscreen`              |
| Nodes     | `apex_ui_button`, `_label`, `_heading`, `_icon`, `_separator`, `_spacer`, `_checkbox`, `_input`, `_dropdown`, `_column`, `_row`, `_grid` (each with an `_ex` form) |
| Rendering | `apex_ui_render`, `apex_ui_render_one`, `apex_ui_render_value`, `apex_ui_clear`                                                                                    |
| Loop      | `apex_ui_poll_events`, `apex_ui_run`, `apex_ui_next_event`                                                                                                         |
| Events    | `apex_ui_event_type`, `_id`, `_num`, `_str`                                                                                                                        |
| Values    | `apex_ui_make_*`, `apex_ui_is_*`, `apex_ui_get_*`, `apex_ui_value_retain`, `_release`                                                                              |
| Tables    | `apex_ui_table_set`, `_get`, `_remove`, `_size`, `_keys` and typed forms; `apex_ui_array_push`, `_get`, `_count`                                                   |
| Overlays  | `apex_ui_menubar`, `apex_ui_context_menu_*`, `apex_ui_dialog`, `apex_ui_notification`                                                                              |
| Files     | `apex_ui_open_file`, `apex_ui_open_folder`, `apex_ui_save_as`                                                                                                      |
| Other     | `apex_ui_call`, `apex_ui_key_constants`, `apex_ui_icon_*`                                                                                                          |
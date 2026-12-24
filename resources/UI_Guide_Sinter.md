# Sinter UI Guide for Sinter (27.03)
The `ui` module lets you build native desktop applications in Sinter: a real OS window with widgets, menus, dialogs, notifications and file pickers. Everything is drawn by [Sinter UI](https://github.com/is-nobody/sinter-ui) on top of a thin per-platform window backend.

This document is for people who know Sinter basics (tables, functions, `if`, `for`, `import`) and have not used this UI library yet. It first teaches how the pieces fit together, then describes every function.

Two Sinter rules matter in all the examples: dot access works only on modules (`ui.button`), so table fields are read and written with brackets (`ev["key"]`), and conditions must be comparisons (`if flag == true`).

## Table of Contents
- **Concepts:** [Hello World](#hello-world) · [The Model](#the-model) · [Passing Options](#passing-options) · [Events](#events) · [Common Options](#common-options) · [Identity and State](#identity-and-state)
- **Window and loop:** [ui.init](#uiinitopts) · [ui.shutdown](#uishutdown) · [ui.set_title](#uiset_titletitle) · [ui.window_size](#uiwindow_size) · [ui.fullscreen](#uifullscreenenable) · [ui.render](#uirendertree) · [ui.run](#uiruncallback) · [ui.next_event](#uinext_event)
- **Widgets:** [ui.text](#uitextcontent-opts) · [ui.heading](#uiheadingcontent-opts) · [ui.button](#uibuttonlabel-opts) · [ui.checkbox](#uicheckboxlabel-checked-opts) · [ui.input](#uiinputvalue-opts) · [ui.text_area](#uitext_areavalue-opts) · [ui.number_input](#uinumber_inputvalue-opts) · [ui.dropdown](#uidropdownvalue-items-opts) · [ui.icon](#uiiconname-size_or_opts) · [ui.icon_names](#uiicon_names) · [ui.separator](#uiseparator) · [ui.spacer](#uispacersize-opts) · [ui.table](#uitablecolumns-rows-opts) · [ui.tree](#uitreenodes-opts) · [ui.tabs](#uitabstabs-opts) · [ui.statusbar](#uistatusbaropts)
- **Containers:** [Layout](#layout) · [ui.vbox / ui.hbox](#uivboxchildren-opts--uihboxchildren-opts) · [ui.panel](#uipanelchildren-opts) · [ui.vscroll / ui.hscroll](#uivscrollchildren-opts--uihscrollchildren-opts)
- **Overlays:** [ui.menubar](#uimenubarmenus) · [ui.context_menu](#uicontext_menuitems-x-y) · [ui.dialog](#uidialogdesc) · [ui.notification](#uinotificationdesc)
- **Files and keyboard:** [File Pickers](#file-pickers) · [ui.key](#uikey) · [Built-in Editing Shortcuts](#built-in-editing-shortcuts)
- **Appendix:** [A Complete Application](#a-complete-application)

# Concepts
## Hello World
Create `hello.sinter`:

```sinter
import ui

function on_event(ev)
    return none

ui.init()
ui.render(ui.text("Hello, World!"))
ui.run(on_event)
```

Run it:

```
sinter hello.sinter
```

A window opens and shows the text. Line by line:

- `ui.init()` opens the window with default settings.
- `ui.text("Hello, World!")` builds a description of one text widget. Nothing is on screen yet.
- `ui.render(...)` tells the library to show that description.
- `ui.run(on_event)` waits for user input, calls `on_event` for each event, and returns when the window is closed. The function returns `none` because nothing on screen ever changes.

## The Model
- A widget constructor (`ui.button`, `ui.vbox`, ...) returns a plain table, called a **descriptor**. It draws nothing.
- `ui.render(tree)` makes the window match a tree of descriptors.
- `ui.run(callback)` or `ui.next_event()` deliver user input as event tables.
- You never mutate widgets. When your data changes, you build a new tree and return it from the callback (or pass it to `ui.render`).

There is one window per script. Only the regions that changed are repainted, so rebuilding the whole tree is the intended workflow.

The root passed to `ui.render` may be one descriptor or an array of descriptors. An array is stacked vertically with 14 px padding and an 8 px gap. A single root container has no padding unless you set it.

Think of it as `view = f(state)`. Your data lives in your own variables, a function turns that data into a tree, and event handling changes the data. Here is the whole cycle in a counter:

```sinter
import ui

state = []
state["count"] = 0

function view()
    n = state["count"]
    o = []
    o["key"] = "inc"
    return ui.vbox([
        ui.heading("Counter"),
        ui.text("Clicked {n} times"),
        ui.button("Add one", o)
    ])

function on_event(ev)
    if ev["type"] == "click" and ev["key"] == "inc"
        state["count"] = state["count"] + 1
        return view()
    return none

ui.init()
ui.render(view())
ui.run(on_event)
```

1. `view()` reads `state` and describes the window.
2. The button has the key `"inc"`, so its clicks can be recognised.
3. On a click, `on_event` changes `state` and returns a new tree, which replaces the old one.
4. Any other event returns `none`, which keeps the current tree.

## Passing Options
Every option has a default. Build an options table and set the fields you need:

```sinter
o = []
o["key"] = "save"
o["width"] = 120
b = ui.button("Save", o)
```

A small helper keeps views short:

```sinter
function keyed(key)
    o = []
    o["key"] = key
    return o
```

Most `ui` functions return `none` on error. `ui.init` and `ui.fullscreen` return booleans.

With that helper, a toolbar that pushes its button to the right looks like this:

```sinter
bar = ui.hbox([
    ui.text("Status: ready"),
    ui.spacer(),
    ui.button("Run", keyed("run"))
])
```

The examples below use `keyed` without defining it again.

## Events
An event is a table describing one thing the user did. A typical handler checks what happened (`type`), then which widget it came from (`key`):

```sinter
function on_event(ev)
    if ev["type"] == "click" and ev["key"] == "save"
        ui.set_title("Saved")
    if ev["type"] == "change" and ev["key"] == "name"
        name = ev["value"]
        ui.set_title("Hello, {name}")
    return none
```

Which fields are present depends on the event.

| Field       | Type   | Meaning                                                                |
|-------------|--------|------------------------------------------------------------------------|
| `type`      | string | Event kind (see below)                                                 |
| `key`       | string | The `key` of the source widget, item, node or tab; `""` if it has none |
| `widget`    | string | Source kind, such as `"button"` or `"tab_close"`; `""` for window events |
| `value`     | any    | Payload; only meaningful where listed below                            |
| `x`, `y`    | number | Pointer position (`click` events)                                      |
| `key_code`  | number | Key events                                                             |
| `mods`      | number | Key events: shift = 1, ctrl = 2, alt = 4 (bitmask)                     |
| `scroll_dy` | number | Scroll events                                                          |
| `from`      | number | `tab_move` only                                                        |
| `next`      | string | `tab_close` only                                                       |

There is **no** `id` field. Identify the source with `ev["key"]`.

| `type`          | `widget`         | When it happens                          | Payload |
|-----------------|------------------|------------------------------------------|---------|
| `"click"`       | widget kind      | A widget was clicked (buttons and checkboxes also with Space / Enter when focused) | |
| `"click"`       | `"menuitem"`     | Menu bar or context menu item chosen     | |
| `"click"`       | `"tree"`         | Leaf node clicked                        | |
| `"click"`       | `"tab"`          | Tab selected; `key` is the tab's key     | |
| `"click"`       | `"tab_add"`      | The "+" button; `key` is the tabs widget's key | |
| `"right_click"` | widget kind      | Right mouse button on a widget or tree row | |
| `"change"`      | `"input"`, `"text_area"` | Text edited                      | `value`: the full new text |
| `"change"`      | `"input"`        | Typing into a **number input**           | `value`: string |
| `"change"`      | `"number_input"` | Number stepped (buttons, wheel, Up / Down) | `value`: number |
| `"change"`      | `"checkbox"`     | Toggled (follows its `click` event)      | `value`: new boolean |
| `"change"`      | `"dropdown"`     | Option picked                            | `value`: string |
| `"change"`      | `"tree"`         | Parent node clicked                      | `value`: the requested expanded state |
| `"change"`      | `"tab_close"`    | Tab close button; `key` is that tab      | `next`: key of the tab to select |
| `"change"`      | `"tab_move"`     | Tab dragged; `key` is that tab           | `value`: new index, `from`: old index (both **0-based**) |
| `"change"`      | `"panel_resize"` | Panel being resized                      | `value`: new width |
| `"change"`      | `"panel_close"`  | Panel header close button                | |
| `"dialog"`      | `"dialog"`       | Dialog closed; `key` is the dialog's key | `value`: JSON string, see [ui.dialog](#uidialogdesc) |
| `"key"`         | `""`             | A key was pressed                        | `key_code`, `mods`, `value`: typed text (a string only if the key produced text) |
| `"scroll"`      | `""`             | Wheel over an area that does not scroll  | `scroll_dy` |
| `"resize"`      | `""`             | Sent once after resizing stops           | call `ui.window_size()` |
| `"close"`       | `""`             | The window is closing                    | |
| `"none"`        | `"notification"` | A notification closed; `key` is its key  | `value`: `true` |

Key events do not say which widget has focus, and they are delivered even when a text field also used the key. While a dialog is open, the keyboard belongs to the dialog.

Test `type` together with `widget` or `key`. For example, a click on an input field is also a `click` event.

## Common Options
These work on widgets and containers:

| Option          | Type   | Default     | Meaning |
|-----------------|--------|-------------|---------|
| `key`           | string | none        | Stable identity, reported as `ev["key"]` (up to 63 bytes) |
| `width`, `height` | number | auto      | Fixed size in pixels |
| `min_width`, `max_width` | number | none | Width limits (there is no height equivalent) |
| `weight`        | number | 0           | Share of the parent's free space along its main axis; ignored if that size is fixed |
| `align`         | string | `"stretch"` | How **this** widget sits on its parent's cross axis: `"start"`, `"center"`, `"end"`, `"stretch"` |
| `disabled`      | bool   | false       | Greyed out, ignores input |
| `visible`       | bool   | true        | Hidden widgets take no space |
| `on_top`        | bool   | false       | Draw above siblings |
| `tooltip`       | string | none        | Hover text |
| `tooltip_delay` | number | 0.5         | Seconds before the tooltip appears |
| `icon`          | string | none        | Built-in glyph; on a button it is drawn left of the label |
| `size`          | number | auto        | Glyph size in pixels (up to 256) |

`weight`, `min_width` and `max_width` affect layout; there is no `css_class` or color option.

## Identity and State
The library keeps focus, caret, selection, undo history, typed text and scroll offsets for each widget. A widget is identified by its parent plus its `key`, or plus its position when it has no `key`. Give a `key` to every widget you handle events from, keep it stable, and make it unique among siblings.

**Who owns the value:**
- **Checkbox, dropdown, tree expansion, tab list and selection** show exactly what the descriptor says. On a `change` event, store the new value and return a new tree, or the widget will not update.
- **Text inputs** keep what the user typed while the descriptor value stays the same. Passing a *different* value overwrites the text. Passing the same value again does not reset it; to force a reset, change the `key`.

There are two kinds of state:

- **Your data** lives in your variables. The library never touches it.
- **Widget state** (focus, caret, scroll position) lives inside the library and survives rebuilds as long as the widget keeps its identity.

So for a text field you can simply record `ev["value"]` and return `none`. There is no need to rebuild on every keystroke.

# Window and Loop
## ui.init(opts?)
Opens the window. Call it before rendering. Returns `true` on success, also if the window is already open.

```sinter
o = []
o["title"] = "My App"
o["width"] = 800
o["height"] = 600
ok = ui.init(o)
```

`opts` is optional and takes these fields:

| Option       | Default     | Meaning |
|--------------|-------------|---------|
| `title`      | `"Sinter UI"` | Window title |
| `width`      | 640         | Initial width |
| `height`     | 480         | Initial height |
| `min_width`  | 150         | Minimum width |
| `min_height` | 34          | Minimum height |
| `titlebar`   | true        | Use the Sinter UI titlebar; `false` uses the system frame. Always off on Android |

## ui.shutdown()
Closes the window. A running `ui.run` returns.

Typical use is a Quit button:

```sinter
function on_event(ev)
    if ev["type"] == "click" and ev["key"] == "quit"
        ui.shutdown()
    return none
```

## ui.set_title(title)
Sets the window title. Call it after `ui.init`.

Use it to show the current document or status:

```sinter
ui.set_title("notes.txt - My App")
```

## ui.window_size()
Returns a table with `w` and `h`.

Read it after a `resize` event if your layout depends on the size:

```sinter
size = ui.window_size()
width = size["w"]
height = size["h"]
```

## ui.fullscreen(enable?)
With a boolean, sets fullscreen on or off; without one, toggles it. Returns the resulting state.

```sinter
state = ui.fullscreen()        // toggle
state = ui.fullscreen(true)    // on
state = ui.fullscreen(false)   // off
```

## ui.render(tree)
Sets the tree to display. The argument is required; `ui.render(none)` clears the window content.

You call it once before the loop to show the first screen. Inside `ui.run`, returning a tree does the same thing.

```sinter
ui.render(ui.vbox([
    ui.heading("Settings"),
    ui.button("Close", keyed("close"))
]))
```

## ui.run(callback)
Runs the event loop until the window closes. The callback is called once per event, and painting happens once per batch of events. Return a new tree to show it, or `none` to keep the current one.

This is the recommended way to run an app, because the library owns the loop and you only react to events.

## ui.next_event()
The manual alternative to `ui.run`: blocks until the next event and returns it. It can return `none`. Do not mix it with `ui.run`. Use it when you want to own the loop. After handling an event, call `ui.render` yourself if the screen should change.

```sinter
import ui

ui.init()
ui.render(ui.text("Close me to exit"))

running = true
for running == true
    ev = ui.next_event()
    if ev == none
        running = false
    else if ev["type"] == "close"
        running = false

ui.shutdown()
```

# Widgets
## ui.text(content, opts?)
A line of body text.

Use it for labels and to display values with string interpolation. It sends no events you normally need.

```sinter
name = "Ann"
greeting = ui.text("Hello, {name}")
```

## ui.heading(content, opts?)
Larger heading text.

Use it for page and section titles.

```sinter
title = ui.heading("Dashboard")
```

## ui.button(label, opts?)
A push button. Emits `click`.

Give it a `key` and check for that key in your handler. Add `icon` to draw a glyph to the left of the label.

```sinter
o = keyed("save")
o["icon"] = "download"
o["tooltip"] = "Save the file"
save = ui.button("Save", o)
```

## ui.checkbox(label, checked, opts?)
`checked` is required (boolean, or a number where non-zero means checked). Emits `click`, then `change`.

The checkbox shows what you pass in, so store the new value and rebuild, otherwise it will not visibly change.

```sinter
state = []
state["dark"] = false

function view()
    return ui.checkbox("Dark mode", state["dark"], keyed("dark"))

function on_event(ev)
    if ev["type"] == "change" and ev["key"] == "dark"
        state["dark"] = ev["value"]
        return view()
    return none
```

## ui.input(value, opts?)
A single-line text field. The first argument is the **current text**, not a placeholder; use `""` for an empty field. Inputs have no placeholder option (dialog fields do).

Record the text as the user types; the field keeps its own content and caret.

```sinter
state = []
state["name"] = ""

function on_event(ev)
    if ev["type"] == "change" and ev["key"] == "name"
        state["name"] = ev["value"]
    return none

field = ui.input(state["name"], keyed("name"))
```

## ui.text_area(value, opts?)
A multi-line text field. Enter inserts a new line.

| Option   | Meaning |
|----------|---------|
| `rows`   | Visible rows, clamped to 2–20 |
| `gutter` | `true` shows line numbers |
| `bare`   | `true` removes the border |

It works like `ui.input`: `change` events carry the whole text. This one is a small editor with line numbers:

```sinter
o = keyed("editor")
o["rows"] = 12
o["gutter"] = true
editor = ui.text_area("", o)
```

## ui.number_input(value, opts?)
A numeric field with step controls. Options: `min`, `max`, `step` (default 1). The wheel and the Up / Down keys step the value.

Typing and stepping report differently (see [Events](#events)), so convert with `number(ev["value"])` and match on `ev["key"]`. Limits are applied when stepping; validate typed values yourself.

```sinter
o = keyed("port")
o["min"] = 1
o["max"] = 65535
port = ui.number_input(8080, o)
```

## ui.dropdown(value, items, opts?)
`value` is the selected string and `items` is an array of strings. Both are required. Store `ev["value"]` on `change` and render again.

Click it to open the list, then click an option.

```sinter
size = ui.dropdown("Medium", ["Small", "Medium", "Large"], keyed("size"))
```

## ui.icon(name, size_or_opts?)
Draws a built-in glyph, which can act as a small icon button if you give it a key. The second argument is a size in pixels or an options table. An unknown name is shown as text. Clicks are reported with `widget == "icon"`.

| Name | Aliases | Name | Aliases |
|------|---------|------|---------|
| `lightning` | `bolt`, `flash` | `minus` | `remove` |
| `home` | `house` | `trash` | `delete` |
| `search` | `magnifier`, `zoom` | `folder` | `directory` |
| `settings` | | `file` | `document` |
| `user` | `person` | `download` | `save` |
| `star` | `favorite` | `upload` | |
| `heart` | `like` | `info` | |
| `check` | `done`, `ok` | `warning` | `alert` |
| `close` | `x`, `cancel` | `plus` | `add` |

```sinter
row = ui.hbox([
    ui.icon("lightning", 32),
    ui.icon("home", keyed("home")),
    ui.icon("search")
])
```

## ui.icon_names()
Returns the 18 canonical icon names. They are currently stored at indices 2–19 rather than 1–18, so loop over the table with `for name in names` instead of indexing it.

```sinter
names = ui.icon_names()
icons = []
i = 1
for name in names
    icons[i] = ui.icon(name, 24)
    i = i + 1
gallery = ui.hbox(icons)
```

## ui.separator()
A horizontal rule.

Use it to divide sections:

```sinter
box = ui.vbox([ui.text("Above"), ui.separator(), ui.text("Below")])
```

## ui.spacer(size?, opts?)
A spacer is empty room between widgets. Without arguments, it is a flexible gap (`weight = 1`) that pushes siblings apart. A number sets a fixed **width**, for use in an `hbox`. For a fixed vertical gap, use the `height` option:

```sinter
o = []
o["height"] = 24
gap = ui.spacer(none, o)
```

## ui.table(columns, rows, opts?)
`columns` is an array of strings, or of tables with `label`, `align` (`"start"`, `"center"`, `"end"`) and `width`. `rows` is an array of arrays.

**Cells must be strings.** Other values are shown empty, so convert with `string(n)`. Extra cells are ignored.

| Option   | Default | Meaning |
|----------|---------|---------|
| `header` | true    | Show the header row |
| `stripe` | false   | Alternate row shading |

Use it to show rows of data.

```sinter
price = []
price["label"] = "Price"
price["align"] = "end"

o = []
o["stripe"] = true

goods = ui.table(["Item", price], [["Apple", "1.20"], ["Pear", "1.50"]], o)
```

## ui.tree(nodes, opts?)
Each node is a table with `label`, `key`, `expanded` and `nodes` (child array).

| Option     | Default | Meaning |
|------------|---------|---------|
| `selected` | none    | Key of the highlighted node |
| `indent`   | 14      | Pixels per level, clamped to 4–64 |

Events use the **node's** key, so give every node a unique one. A leaf sends `click`; a parent sends `change`, and you must store `ev["value"]` in that node's `expanded` field and render again.

A tree shows nested data such as folders. This example keeps the open state in the node itself:

```sinter
file = []
file["label"] = "main.sinter"
file["key"] = "main"

folder = []
folder["label"] = "src"
folder["key"] = "src"
folder["expanded"] = false
folder["nodes"] = [file]

function view()
    return ui.tree([folder])

function on_event(ev)
    if ev["type"] == "change" and ev["key"] == "src"
        folder["expanded"] = ev["value"]
        return view()
    return none
```

## ui.tabs(tabs, opts?)
A tab strip. It does not hold page content: render the selected page yourself below it. Each tab is a table with `label`, `key` and optional `closeable`.

| Option       | Default | Meaning |
|--------------|---------|---------|
| `selected`   | none    | Key of the active tab |
| `closeable`  | true    | Default for tabs without their own setting |
| `add_button` | true    | Show the "+" button |
| `reorder`    | true    | Allow drag to reorder |

Your code applies every change (select, add, close, move) to its own tab list. See the [events table](#events).

A minimal two-page layout without closing or adding:

```sinter
one = []
one["label"] = "General"
one["key"] = "general"
two = []
two["label"] = "About"
two["key"] = "about"

state = []
state["tab"] = "general"

function view()
    o = []
    o["selected"] = state["tab"]
    o["closeable"] = false
    o["add_button"] = false
    o["reorder"] = false

    body = "General settings"
    if state["tab"] == "about"
        body = "Version 1.0"
    return ui.vbox([ui.tabs([one, two], o), ui.text(body)])

function on_event(ev)
    if ev["type"] == "click" and ev["widget"] == "tab"
        state["tab"] = ev["key"]
        return view()
    return none
```

## ui.statusbar(opts)
A bar with a `left` and a `right` item array. Each item is a table with `text` (or `content` / `label`), and optional `key`, `tooltip`, `icon` and `size`. An `icon` is drawn left of the text, or alone if the item has no text. Clicks are reported with `widget == "status_item"`.

The status bar is an ordinary widget: place it last in a full-height `vbox`, after a child with `weight = 1`.

```sinter
item = []
item["text"] = "Ready"
item["key"] = "state"
bar = []
bar["left"] = [item]
status = ui.statusbar(bar)
```

# Containers
## Layout
Containers are widgets that hold other widgets, and they can be nested freely: a `vbox` of `hbox`es of panels is normal. Widgets are sized from their content unless you say otherwise.

`vbox`, `panel` and `vscroll` arrange children vertically; `hbox` and `hscroll` horizontally.

| Option    | Default   | Meaning |
|-----------|-----------|---------|
| `gap`     | 8         | Space between children |
| `padding` | 0         | Inner padding |
| `justify` | `"start"` | `"start"`, `"center"`, `"end"`, `"space-between"`, `"space-around"`, `"space-evenly"`. Only applies when no child has a `weight` |

Cross-axis alignment is set on each child with `align`.

## ui.vbox(children, opts?) / ui.hbox(children, opts?)
A vertical or horizontal stack of an array of descriptors.

```sinter
o = []
o["padding"] = 16
o["gap"] = 12

form = ui.vbox([
    ui.text("Name"),
    ui.input("", keyed("name")),
    ui.hbox([ui.spacer(), ui.button("OK", keyed("ok"))])
], o)
```

## ui.panel(children, opts?)
A vertical container with a rounded background.

| Option      | Meaning |
|-------------|---------|
| `title`     | Adds a header with a close button |
| `collapsed` | Hides the body; controlled by your code (clicking the header does not toggle it) |
| `resizable` | Drag to change width; on by default when `min_width` or `max_width` is set |

After `panel_close`, set `visible = false` in your next tree, or the panel returns on rebuild.

Use it to group related widgets.

```sinter
o = keyed("tools")
o["title"] = "Tools"
o["padding"] = 12
o["min_width"] = 160
o["max_width"] = 320
tools = ui.panel([ui.button("Build", keyed("build"))], o)
```

## ui.vscroll(children, opts?) / ui.hscroll(children, opts?)
Scrollable containers. The mouse wheel scrolls them. Give them a `weight` or a fixed size so their content can overflow.

```sinter
lines = []
i = 1
for i <= 100
    lines[i] = ui.text("Line {i}")
    i = i + 1

o = []
o["weight"] = 1
list = ui.vscroll(lines, o)
```

# Overlays
## ui.menubar(menus)
Installs the window menu bar, which stays until replaced. Call `ui.menubar()` to remove it. It is not part of the render tree.

Each top-level menu has `label`, `key` and `items`. Each item has:

| Field       | Meaning |
|-------------|---------|
| `label`     | Text |
| `key`       | Reported as `ev["key"]` when chosen |
| `shortcut`  | Hint text only; handle the key yourself |
| `items`     | Submenu |
| `separator` | `true` draws a divider |

```sinter
open = []
open["label"] = "Open"
open["key"] = "open"
open["shortcut"] = "Ctrl+O"

line = []
line["separator"] = true

quit = []
quit["label"] = "Quit"
quit["key"] = "quit"

menu = []
menu["label"] = "File"
menu["items"] = [open, line, quit]

ui.menubar([menu])
```

Choosing an item sends a `click` event with the item's `key`.

## ui.context_menu(items, x?, y?)
Opens a menu at the pointer, or at `x`, `y`. Items have the same fields as menu bar items. `ui.context_menu()` closes it. Typically called on `right_click`.

```sinter
copy = []
copy["label"] = "Copy"
copy["key"] = "copy"

function on_event(ev)
    if ev["type"] == "right_click"
        ui.context_menu([copy])
    return none
```

## ui.dialog(desc)
Opens a modal dialog: the rest of the window is blocked until the user presses a button. The call returns immediately and the result arrives later as an event.

```sinter
field = []
field["key"] = "name"
field["label"] = "New name"
field["placeholder"] = "notes.txt"

cancel = []
cancel["id"] = "cancel"
cancel["label"] = "Cancel"

ok = []
ok["id"] = "ok"
ok["label"] = "Rename"
ok["primary"] = true

d = []
d["key"] = "rename"
d["title"] = "Rename file"
d["message"] = "Enter a new name."
d["fields"] = [field]
d["buttons"] = [cancel, ok]
ui.dialog(d)
```

| Field     | Meaning |
|-----------|---------|
| `key`     | Reported as `ev["key"]` |
| `title`   | Heading |
| `message` | Body text |
| `fields`  | Array of `key`, `label`, `placeholder`, `default` |
| `buttons` | Array of `id`, `label`, `primary` |

**At least one button is required**, or the dialog is not shown. Enter picks the primary button, Escape the first non-primary one, and Tab moves between fields.

`ev["value"]` is a JSON string such as `{"action":"ok","fields":{"name":"Ann"}}`. `fields` is omitted if the dialog has none. Decode it to get the chosen button `id`:

```sinter
import ui
import json

function on_event(ev)
    if ev["type"] == "dialog" and ev["key"] == "rename"
        result = json.decode(ev["value"])
        if result["action"] == "ok"
            ui.set_title(result["fields"]["name"])
    return none
```

Do not rely on the event's own `action` field: it currently reads `"cancel"` for every button.

## ui.notification(desc)
Shows a popup notification.

| Field     | Default | Meaning |
|-----------|---------|---------|
| `key`     | `""`    | Reported when it closes |
| `title`   | `""`    | Heading |
| `message` | `""`    | Body |
| `timeout` | 4       | Seconds; 0 or less stays until closed |
| `close`   | true    | Show a close button |

```sinter
n = []
n["key"] = "saved"
n["title"] = "Saved"
n["message"] = "Your file was saved."
n["timeout"] = 3
ui.notification(n)
```

# Files and Keyboard
## File Pickers
- `ui.open_file(opts?)` returns the chosen path.
- `ui.open_folder(opts?)` returns the chosen folder.
- `ui.save_as(content, opts?)` asks for a path, **writes `content` (a string) to it**, and returns the path.

All return `none` if cancelled, unavailable or (for `save_as`) if writing fails. The window must be open.

| Option    | Meaning |
|-----------|---------|
| `title`   | Dialog title |
| `default` | Initial path or file name |
| `filters` | Array of tables with both `name` and `pattern` (not used by `open_folder`) |

```sinter
filter = []
filter["name"] = "Text files"
filter["pattern"] = "*.txt"
o = []
o["title"] = "Open"
o["filters"] = [filter]
path = ui.open_file(o)
```

A picker blocks until the user chooses or cancels, so always check for `none`:

```sinter
path = ui.save_as("Hello from Sinter")
if path != none
    ui.set_title(path)
```

## ui.key()
Returns a table of constants to compare with `ev["key_code"]` and `ev["mods"]`:

`esc`, `enter`, `tab`, `backspace`, `delete`, `insert`, `home`, `end`, `page_up`, `page_down`, `left`, `right`, `up`, `down`, `space`, `f1` … `f12`, and the modifiers `shift`, `ctrl`, `alt`.

Letters have no constants; compare `ev["value"]` for typed text.

Use it for keyboard shortcuts:

```sinter
function on_event(ev)
    keys = ui.key()
    if ev["type"] == "key" and ev["key_code"] == keys["f11"]
        ui.fullscreen()
    return none
```

## Built-in Editing Shortcuts
Text fields handle these without any code: Ctrl+A (select all), Ctrl+C / X / V (clipboard), Ctrl+Z (undo), Ctrl+Shift+Z or Ctrl+Y (redo), Ctrl+Backspace (delete word), Shift with arrows or Home / End (extend selection). Tab and Shift+Tab move focus between widgets.

# Appendix
## A Complete Application
```sinter
import ui

state = []
state["name"] = ""
state["loud"] = false
state["count"] = 0

function keyed(key)
    o = []
    o["key"] = key
    return o

function view()
    n = state["count"]
    name = state["name"]
    mark = "."
    if state["loud"] == true
        mark = "!"

    root = []
    root["padding"] = 16
    return ui.vbox([
        ui.heading("Greeter"),
        ui.input(state["name"], keyed("name")),
        ui.checkbox("Loud", state["loud"], keyed("loud")),
        ui.button("Greet", keyed("greet")),
        ui.text("Greeted {name}{mark} Total: {n}")
    ], root)

function on_event(ev)
    if ev["type"] == "change" and ev["key"] == "name"
        state["name"] = ev["value"]
    if ev["type"] == "change" and ev["key"] == "loud"
        state["loud"] = ev["value"]
        return view()
    if ev["type"] == "click" and ev["key"] == "greet"
        state["count"] = state["count"] + 1
        return view()
    return none

o = []
o["title"] = "Greeter"
o["width"] = 420
o["height"] = 300
ui.init(o)
ui.render(view())
ui.run(on_event)
```

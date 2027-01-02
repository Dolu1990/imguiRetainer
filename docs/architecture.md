# rgui architecture notes

## Goal

`rgui` is a C++23 retained UI layer for Dear ImGui, with an optional Lua API
implemented through sol2. Dear ImGui is the only rendering target. The game
owns the ImGui context, frame lifecycle, platform backend, allocator, and Lua
state.

## Current implementation state

- Public target: `rgui::rgui`
- Core public headers: `<rgui/rgui.hpp>` and `<rgui/ui.hpp>`; the optional
  binding target additionally exposes `<rgui/lua.hpp>`.
- Retained nodes: `Window`, `Stack`, `Table`, `ScrollArea`, `AnchoredPanel`, `Text`, `Button`, `SliderInt`, `InputInt`, `ComboBox`, `Separator`, `ProgressBar`, and `Selectable`
- `Window` supports normal ImGui placement or anchored main-viewport layout,
  including fixed, fill, and content-sized extents, along with decoration,
  movement, resizing, and background-alpha controls.
- `Table` supports fit, fixed, and weighted columns; per-column alignment;
  headers; row colours; and independently configured inner and outer borders.
  It has 1 to `max_table_columns` (511) columns, Dear ImGui's limit, and a
  header has at most `max_table_header_bytes` (63) bytes: Dear ImGui keeps the
  place of each header of a table in 16 bits.
- `Text` and `Button` support font scaling; `Text` has an optional color override; `Text`, `Button`, and `Selectable` support queued click callbacks.
- `Selectable` uses Dear ImGui's default sizing and flags; its selected state is owned by the caller.
- `ScrollArea` uses Dear ImGui child flags to optionally show its border, which defaults to enabled.
- `UiTree` optionally converts fixed layout geometry from scale-1 logical
  pixels to Dear ImGui pixels for each draw; the default scale is `1.0`.
- `Container::replace()` swaps a direct child in place.
- Each node implements `draw()`; custom nodes may include
  `imgui.h` and use the Dear ImGui API directly.
- `UiTree::draw()` validates that a current ImGui context exists, establishes
  stable root identity, and draws the tree into the caller's current frame.
- `rgui::lua` remains an optional, superproject-only binding target.

The former renderer-neutral draw interface, independent retained geometry
engine, ImGui style extraction, and optional ImGui adapter target were removed.
Trying to reproduce ImGui layout rules outside ImGui made ordinary widgets
awkward and would make tables, tabs, popups, and similar scoped ImGui APIs
needlessly difficult.

## Dependencies

Dear ImGui is pinned under `ext/imgui` and used automatically when
`RGUI_IMGUI_TARGET` is empty, so the repository builds by itself. An embedding
game can instead provide its own ImGui target through `RGUI_IMGUI_TARGET`,
avoiding a second ImGui implementation. GLFW is a pinned submodule used only
by the opt-in graphical demo. sol2 is a pinned submodule; Lua remains supplied
by the embedding game through `RGUI_LUA_TARGET`.

Initialize submodules after cloning:

```sh
git submodule update --init --recursive
```

## Drawing model

`UiTree::draw()` must be called after `ImGui::NewFrame()` and before
`ImGui::Render()`. It does not create an ImGui context or start/end a frame.
`Window::draw()` always pairs `ImGui::Begin()` with `ImGui::End()`, and node
IDs—not labels or child positions—provide stable ImGui identity.

Containers own their children. A vertical `Stack` uses ImGui's normal flow; a
horizontal `Stack` uses `SameLine()` between visible children. `AnchoredPanel`
owns each child's anchor metadata. A primary anchor positions the child; an
optional secondary anchor derives a non-binding `SizeProposal` on each axis
where the two child anchor points differ. The child accepts, adjusts, or
ignores the proposal through `measure(SizeProposal)`, then is drawn with its
accepted size. `ScrollArea` accepts proposed width and height for bounded,
independently scrolling anchored regions; resolved dimensions are already in
physical pixels and are not scaled twice. The panel's dimensions can be fixed
or fill either available ImGui
content axis. A real overlay, table, popup, or other composite should be a
specialized node that expresses ImGui's own begin/end protocol directly.
`Table` is the first such composite: it derives directly from `Node`, owns a
fixed positive number of columns and an explicit resizable row/cell model, and
draws each modeled row through ImGui's table API. Empty and hidden cells retain
their coordinates, and empty rows are still emitted.
Each column can be fit-to-content, fixed width, or weighted, and can justify
its cell content horizontally and vertically with start, center, or end
alignment; the default is start on both axes. Tables can draw headers, colour
individual rows, and independently enable or disable inner and outer borders.

All caller-supplied fixed dimensions and anchor offsets are stored as logical
pixels. `Window`, `AnchoredPanel`, `ScrollArea`, and fixed table columns apply
the owning tree's layout scale only at their ImGui-facing measurement or draw
sites. Fill extents, normalized anchor fractions, fitted widths, stretch
weights, and natural text/button measurements remain in Dear ImGui's own
coordinate system. A secondary anchor derives its proposal after its scaled
offsets have been added to the physical target coordinates. Changing the
scale never rewrites stored geometry, and a tree's scale cannot change while
that tree is drawing.

Custom C++ nodes can call the protected `Node::layoutScale()` helper when they
convert their own logical geometry. It returns the owning tree's scale and
returns `1.0` for detached nodes.

`Window` normally leaves placement to Dear ImGui. Its optional `WindowLayout`
resolves fixed or fill dimensions against the main viewport on every draw; a
primary anchor positions the window and a secondary anchor can derive either
dimension. Automatic sizing uses ImGui's always-auto-resize behavior and
positions the window through the primary anchor as a pivot. Both dimensions
must be automatic together, and automatic sizing cannot use a secondary
anchor. Window decoration, movement, resizing, and background alpha map to the
corresponding Dear ImGui window controls.
Movable auto-sized windows apply their anchor when appearing, then retain the
user's dragged position. Non-movable auto-sized windows stay anchored each frame.

Button, text, and selectable nodes derive their Dear ImGui item identity from
their immutable node ID rather than their displayed text. Changing a label or
text value therefore does not interrupt Dear ImGui interaction state. A
selectable's selected state remains caller-owned. Click callbacks are queued and
must be delivered by `UiTree::flushEvents()` at an application-selected safe
point. A queued callback is discarded when its target is detached, reattached
to another tree, or destroyed before dispatch. In the Lua bindings a click
callback receives its node as an owning pointer, like the handle a factory
returns: the embedding may run the callback later, and a script may keep the
argument.
Callback errors, including Lua errors, propagate from `flushEvents()` to the
embedding application. Structural changes, including container edits and table
row/cell edits, are not permitted while `UiTree::draw()` is running.

A tree is at most `max_tree_depth` (64) levels deep, a root alone being one.
`append`, `replace` and `setCell` throw `std::length_error` for a node whose
subtree would not fit below its new parent, because attaching, drawing and
destroying a tree recurse once per level and the nodes may come from a script.

Dear ImGui keeps the tables being drawn in one array and moves it when it
grows; a table above a child window or a window is then left with its place in
the freed array. `UiTree::draw()` therefore reserves that array for
`max_tree_depth` tables before it draws, when no table is begun around the
call. An embedding that draws a tree inside a table of its own reserves the
array (`ImGuiContext::TablesTempData`), for `max_tree_depth` tables plus its
own, before its first table.

`SliderInt` provides bounded integer editing with a visible numeric value. Its
range is immutable and limited to ImGui's signed half-range bounds. An optional
constructor boolean enables logarithmic dragging, including zero endpoints; it
defaults to false. Ctrl-click retains ImGui's exact numeric entry. Programmatic
value assignment clamps without emitting an event. User changes queue the value
at the time of interaction through the same attachment-aware event mechanism;
Lua `onChange(callback)` receives that integer at the embedding's safe point.

`InputInt` provides decimal integer entry with a configurable positive step
(default 1, multiplied by 10 with Ctrl), bounded to an immutable range within
ImGui's signed half-range. The step is at most INT_MAX/20 to keep fast-step
arithmetic within range. Values
clamp on assignment and user edits. `ComboBox` owns immutable nonempty option
labels and a selected index (zero-based in C++, one-based in Lua). Invalid
selections throw rather than silently changing selection. Their `onChange`
callbacks capture the edited value and use the same attachment-aware deferred
event queue as `SliderInt`; programmatic assignments never emit events. Both
honor `enabled`, and fixed widths follow the tree's layout scale. `Separator`
draws a horizontal divider across the available content width. `ProgressBar`
is display-only: its fraction is clamped to [0, 1] (NaN reads as 0), its
optional overlay text is drawn over the bar, and it emits no events. Small exclusive
selection groups can use existing `Selectable` nodes in table columns instead
of requiring a separate segmented-control node.

`bindLua` receives an embedding-owned `std::recursive_mutex`. It serializes all
Lua-exposed rgui object access with the embedding application's draw and event
flush points. The embedding must still ensure Lua callbacks are flushed on the
Lua-owning thread; the mutex does not make Lua state access thread-safe.

`rgui.tree()` and `rgui.UiTree` let a script own a tree and call `draw()`, which
runs Dear ImGui on the calling thread. An embedding whose scripts run on another
thread than the one that draws, or are not trusted, passes `bindTree = false`:
scripts then build nodes only, and the embedding owns each `UiTree`.

## Build checks

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

`rgui_imgui_glfw_demo` is an opt-in manual GLFW/OpenGL visual demo:

```sh
cmake -S . -B build/imgui-demo -DRGUI_BUILD_IMGUI_GLFW_DEMO=ON
cmake --build build/imgui-demo --target rgui_imgui_glfw_demo
```

`rgui_lua_demo` is an opt-in GLFW/OpenGL visual demo that builds the retained
tree from Lua. It enables the binding target and finds Lua 5.4 when
`RGUI_LUA_TARGET` is not already supplied:

```sh
cmake -S . -B build/lua-demo -DRGUI_BUILD_LUA_DEMO=ON
cmake --build build/lua-demo --target rgui_lua_demo
```

## Deferred decisions

Add new retained node types only against concrete game requirements. Styling
should be represented as ImGui-facing flags or scoped style operations, rather
than a renderer-neutral theme model. Other deferred areas include focus and
gamepad navigation, input-consumption reporting, docking/modal policy,
animation, localization, accessibility metadata, and final Lua API
ergonomics/error reporting.

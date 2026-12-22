# MkUI

Game screen UI runtime, part of the [MealKit](https://github.com/MealKit-Engine/MealKit) tool family. Free, MIT.

> **Beta (v0.x).** APIs and the `.ui` format may change between versions. Feedback and bug reports are welcome.

Screens are text files (`.ui`, `@format ui 1`) that merge in git: a board with frames, text and images, Flex/Grid layout,
named styles, multi-style text with SDF glyphs, SDF shapes (radii, strokes, gradients, shadows), widgets (buttons, toggles, sliders,
selects, lists, scroll, text inputs), keyboard/gamepad focus, themes, components and world-space UI. Values are bound one
way to view models through a `Binder` the host implements; input widgets write back and fire actions.

The library includes no engine header. The host implements `mkui::Host` (files, log, string table, image decoding,
atlas upload) and `mkui::Binder`, and draws the `mkui::Quad` list `System::render()` returns (112 bytes each, one
instanced draw with the two atlases):

```cpp
mkui::System ui(host, binder);
mkui::ScreenId menu = ui.open("ui/menu.ui");
ui.bind(menu, {&menuVmType, &menuVm});
// every frame
ui.update(input, viewport, dt);
for (const mkui::Action& a : ui.actions()) { /* "menu.start" ... */ }
draw(ui.render());
```

## Styles

A style is a named group of property lines. Shared ones go in `ui/theme.ui`, ones for a single screen or component above its
`board`. A node takes them with `style <name> [name...]`:

```
style button
  radius $radius
  fill $button
  on hover fill $buttonHover
end
style danger
  style button            # builds on another style
  fill #802020
end

board menu 1920 1080
  frame quit
    style danger
    size 260 56           # the node's own lines win over its styles
  end
end
```

Order of precedence, lowest first: a style's bases, the style, later names on the line, the node's own lines. A later layer
replaces the earlier lines of the same property (`shadow` lines as a set, `span <n>` per tag, `on <state> <property>` per
state, `key`/`content` together, one widget). A style used twice applies once. Flags (`hidden`, `clip`, `absolute`,
`underline`, `strike`) can't be unset. A screen's style hides the theme's style of the same name in that file; theme styles
only build on theme styles. A state line from a style (`on hover fill`) still beats the node's plain `fill` while hovered.
Styles apply only where they are named, and `id`/`set` lines can't be in one. `set <child> style <name>` works on a `use`.

## Drawing

Two ways (`mkui/Draw.h`):

- **SDF quads** (what MealKit does): one instanced draw of 6 vertices per `mkui::Quad` with the reference shader
  `shaders/mkui_quad.hlsl` (HLSL; DXC also compiles it to SPIR-V). Per-pixel rounded corners, borders, gradients, blurred
  shadows and SDF text.
- **Triangles** for any 2D renderer: `mkui::tessellate(ui.render(), list)` gives vertices (position, atlas uv, straight-alpha
  RGBA8), u32 indices and commands per texture (none, glyph SDF atlas, image atlas) and clip rect. Blend SrcAlpha /
  OneMinusSrcAlpha; for glyph commands take alpha = smoothstep around 0.5 of the atlas value (or an alpha test at 0.5).
  Edges are feathered over one pixel; shadows fall off linearly and image brightness isn't applied.

Or derive from `mkui::DrawBackend` and override `drawQuads` (SDF) or only `drawList` (triangles), then `mkui::draw(ui, backend)`.

## View models without reflection

`mkui::ValueModel` holds named values, nested models and lists; make the `System` with `mkui::valueBinder()`:

```cpp
mkui::ValueModel hud;
hud.set("score", 120);
hud.child("stats").set("hp", 0.8f);   // "stats.hp"
hud.list("players").resize(3);        // "list players", each row a ValueModel
mkui::System ui(host, mkui::valueBinder());
ui.bind(ui.open("ui/hud.ui"), hud.model());
```

Engines with their own reflection implement `mkui::Binder` instead (MealKit binds `MEALKIT_VIEWMODEL` structs that way).

`System::focusMap(screen)` tells an editor or a test which widgets focus can stop on, where each direction leads, and what is out of reach.

`mkui/Source.h` edits `.ui` text while keeping comments and order (what an editor uses).

## MkUI Designer

`tool/` builds the **MkUI** program (SDL3 + Dear ImGui), which edits a project's `assets/ui/*.ui` without an engine: the
files the game reads as they are.

- **Files** lists `assets/ui` (and its subfolders); **Source** is the text with comments, **Tree** and **Properties** edit
  nodes and property lines through `mkui/Source.h`, so comments and order stay. Unsaved edits show in the preview at once.
  Properties has rows for the common settings above the raw lines: position, width/height as fixed / fit content / fill,
  the anchor grid with stretch and scale (`constraints`), children's layout, justify, align, gap, padding, fill and text
  color, radius, opacity, text content, font size, font and image pickers (`assets/fonts`, `assets/ui`, `assets/textures`)
  and behaviour (button, toggle, slider, list, scroll, text input with their words). `$token` values show as text.
  **Styles** picks the node's styles; the other rows show the value the node ends up with, and editing one writes the node's
  own line. Style blocks themselves are edited in **Source** (theme styles in `theme.ui` with a text editor).
- **Preview** draws through `mkui::tessellate` on SDL_Renderer at a chosen resolution, with the project's fonts, images,
  theme (`ui/theme.ui`) and strings (`assets/strings/<language>.txt`). Wheel zooms at the mouse, the middle button (or Space + drag) pans, F fits. A click selects the node under it; dragging moves a node that has a number `pos` (layout children follow their parent), the eight handles resize it (only the dragged axes become numbers), Shift snaps to 10 units, one drag is one undo step. With
  **Interact** on, buttons, sliders and inputs work and their actions are listed in **Problems**; the arrow keys, Enter and Esc or a
  gamepad (D-pad or left stick, A, B) move the focus as in the game. Orange boxes are cut text.
  **View > Show gamepad focus** draws where each direction leads from every widget (from the one under the mouse alone), with the
  widgets a gamepad can't get to or can't leave in red; those are also listed in **Problems**. The status bar shows what the screen
  costs: nodes, quads and CPU time.
  The row above the picture shows the selected button, toggle, slider or input (or the one around the selected node) in its Hover,
  Pressed, Focus, Disabled or On state without touching it.
- **Library** adds ready-made widgets (panel, text, image, button, toggle, slider, progress bar, text input, list, scroll
  area: the same set as the MealKit editor) and the project's components (`use` nodes) into the selected container or
  after the selection, or where they are dropped on the preview (into the deepest container under the mouse, at the
  mouse when its children are free). **Make component** moves a selected frame into `ui/components/<name>.ui` and leaves a `use`;
  **Edit component** opens the file behind a `use`. **New screen** writes `ui/<name>.ui` with an empty 1920×1080 board.
- **Values** fills the screen with fake view-model values (a `mkui::ValueModel` bound to it): the fields come from the
  screen itself (bindings, `{field}` in texts, widget fields) with a guessed kind, fields under a list belong to its rows,
  and the row count is a slider. Defaults: bools on, numbers 0.6, texts the field's name, pictures a placeholder box, lists
  3 rows. An image field has a picker: a file, the placeholder or none. "Use these values" off shows the screen unbound.
- **Value sets** (the list above the values and at the right end of the row above the picture) keep one screen in several
  situations, such as a HUD during play, in a chase and with the map open. Default is
  `<project>/art/ui/samples/<screen>.values`, a named set `<screen>.<set>.values` beside it (not shipped); **+** saves the
  values on screen as a new set. **Everything on** shows the made-up defaults, so every part of the screen at once; it is what a
  screen without saved values starts with, and it is read-only once there are sets.
- **From a running game** (bottom of Values): a game or editor of the same project started with the live connection
  (MealKit dev builds, engine `ui/` service) is listed with its open screens; **Take values** copies the view model it has
  bound to this screen, **Follow** keeps copying twice a second. Saved `.ui` files reload in the running game by themselves.
- A file changed on disk reloads by itself when there are no edits. Ctrl+S saves, Ctrl+Z / Ctrl+Y undo and redo.
- Every action is in one command table: Ctrl+P opens the command palette, F1 lists the shortcuts (click one to change it; kept in `shortcuts.txt` in the app's folder), and `--command <name>` / `--palette <text>` drive them from the command line.

Without a project it starts on the suite's recent projects and [Open folder...]. The project menu at the right of the menu bar switches projects and files (unsaved edits are asked about first) and opens this one in the editor or another tool. The status bar at the bottom shows unsaved work, problems, the open file, live connections and the selected node.

```
MkUI [--project <project folder>] [--file ui/menu.ui] [--select <node>] [--zoom 1.5] [--show Values] [--values <set>] [--follow] [--resolution 0-4] [--frames N --capture shot.png]
MkUI --focus-check --project <project folder> [--file ui/menu.ui]   # no window: "FOCUS ok|FAIL|off <screen> (<value set>)", every set checked, exit 1 when a gamepad can't get to a widget or back
```

The preview is close to the engine's SDF look but not the same (linear shadow falloff, image brightness not applied, a
fixed glyph edge). The MealKit editor lists the program in its **Tools** menu when `MkUI` and `mealkit-tool.txt` (both in
`build/<os>/bin`) are in `%LOCALAPPDATA%\MealKit\tools\ui\`, or with `--tool-path build/<os>/bin`. `-DMKUI_BUILD_TOOL=OFF` skips it.


### Penpot plugin

`penpot-plugin/` is the Penpot plugin that exports screen boards as `.ui` files, baked PNGs, strings and theme tokens (TypeScript;
`dist/` is committed, so nobody needs Node.js to use it). The Designer serves it while a project is open, on `127.0.0.1:27240`
(the next 9 if in use) under a token path that is kept per project in the user's MkUI folder, so the install address stays the
same. The **Penpot plugin** button in **Files** copies the address; in Penpot, Plugins > Install and paste it. Exports from the plugin panel are
written into the open project (`assets/ui`, `assets/strings/<language>.txt`, `art/ui/`); hand-written screens are not overwritten
unless asked. Without the Designer the panel downloads a zip instead. Changing the plugin: `npm install`, `npm run build`,
`npm test` in `penpot-plugin/`.

## Build

```
cmake -S . -B build/linux && cmake --build build/linux && ctest --test-dir build/linux   (build/<os>: windows, linux, macos)
```

Added to another project with `add_subdirectory`, only the library is built (no tests, no Designer). `MKUI_STB_DIR` and `MKUI_MKCONTRACT_DIR`
point to the including side's copies (defaults: `third_party/`). If an `mkcontract` target already exists it is used.

## The XAML-like layer (MealKit ROADMAP "UI 2", built)

Implemented in `src/Document.cpp` and `src/Ui.cpp` (see `tests/UiTests.cpp`): named styles; the theme's resource dictionary (`paint`/`shadow`/`font`/`image <name> ...` lines in `theme.ui`, used as `fill $name`, `shadow $name`, `font $name`, `src $name`); state transitions with easing, delay and per-property times (`transition fill 0.25 easeOut delay 0.05`); `on show` / `on hide` looks for nodes and screens; `when {field} < 0.25 fill #C03030` conditions; `animate <name>` ... `end` and `play <name>`; value conversions on the view side (`map <name> <value> <result>` with `{field:map name}`, `{field|fallback}`, `widthRatio hp range 0 100`); component parameters (`param <name> [default]` in a component, `with <name> <value>` after `use`, `@name` in its text), `slot` (where the children of a `use` block go) and `thumb` (a slider's thumb, a scroll bar's thumb).
Own format; no `.xaml` compatibility is promised.

Third-party code in `third_party/`: stb_truetype (public domain / MIT), mkcontract (MIT); for the Designer only, [MkKit](https://github.com/MealKit-Engine/MkKit) (MIT, the suite's theme, widgets and strings), Fluent UI System Icons (MIT), Pretendard (OFL-1.1), SDL 3.4.18 (Zlib) and Dear ImGui v1.92.9b-docking (MIT).

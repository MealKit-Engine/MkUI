# MkUI

Game screen UI runtime, part of the [MealKit Engine](https://github.com/MealKit-Engine/MealKit) tool family. Free, MIT.

> **Beta (v0.x).** APIs and the `.ui` format may change between versions. Feedback and bug reports are welcome.

Screens are text files (`.ui`, `@format ui 1`) that merge in git: a board with frames, text and images, Flex/Grid layout,
named styles, multi-style text with SDF glyphs, SDF shapes (radii, strokes, gradients, shadows), widgets (buttons, toggles, sliders,
selects, long lists, scroll, text inputs, tooltips, drag and drop), keyboard/gamepad focus and button prompts, safe areas and layouts per
screen shape, keyframe animations, themes, components and world-space UI. Values are bound one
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

## Screens, prompts and interaction

| Lines | What they do |
|---|---|
| `<action:confirm>` in a text | The key or button bound to that action on the device used last (`Host::actionInputs`; `mkui::bindingInputs` picks it out of a binding). Drawn as a keycap, or as the theme's `prompt <input> <picture or text>` (`prompt pad.A ui/prompts/a.png`). `Settings (<action:x>)` is "Settings" when nothing is bound |
| `safeArea`, `bleed` | The children stay out of `Viewport::safe` (notch, system bars) and `System::setSafeMargin` (TV edges); a `bleed` child goes to the edges all the same |
| `at portrait\|landscape\|ultrawide\|aspect <op> <n> <property line>` | The line applies while the screen has that shape (width / height; portrait below 1, ultrawide from 2.3). On the board, `at portrait size 1080 1920` changes the reference size |
| `at width\|height <op> <n>`, `at dpi <op> <n>`, `at device desktop\|phone\|tablet\|handheld\|tv\|headset` | The same by how large the screen is in the hand (`width` and `height` are pixels at 96 dpi, so 1080 pixels at 480 dpi are 216), how fine it is, and what it is (`Viewport::dpi`, `Viewport::device`). Several in a row must all hold: `at device phone at portrait gap 8` |
| `aspectRatio <w> [<h>]` | Keeps the box in that shape: the height follows the width, with `size hug <h>` the width the height, and with `size fill fill` it is the largest that fits |
| `virtual` | On a `list` in a `scroll` area: only the rows in view are made. In a column rows may have different heights (`hug`, `rowFor` templates): one is measured when it first comes into view, and what is on the screen stays where it is |
| `tooltip <frame> [key or text]` | Shows that frame beside the node after 0.4 s under the pointer or the focus; `{tooltip}` in it is the text |
| `drag <group> [field]`, `drop <group> <action>` | Carries a node to a `drop` node of the group (mouse, touch, gamepad). The action has `dragNode`, `dragIndex` and `dragScreen`. Looks: `on dragged`, `on drop` |
| `sweep <0..1>`, `sweepField <field> [range a b]`, `sweepFrom <degrees> [back]` | How much of the node's shape or picture is drawn around its center: cooldowns, progress rings |
| `clip round`, `mask <picture>` | Cuts children to the rounded corners; shows the node and its children through a picture's alpha |
| `blend invert\|add\|multiply\|screen` | How the node's own shape, picture or text goes over what is behind it. `invert`: white turns it to its negative, black does nothing. `blend normal` undoes a style's |
| `key <seconds> <property> <value> [easing]` in `animate` | Keys instead of a start and an end value. `x`, `y`, `scale`, `rotation` and `sweep` can be animated too; they change the drawing, not the layout |
| `sound press\|focus\|change\|open\|close\|refuse <event>` | A sound of the game when the node is pressed, gets the focus or the pointer, changes its value, shows, goes, or is pressed while disabled. The same line in `ui/theme.ui` is for every widget; `sound press none` keeps one quiet. The library plays nothing: `System::sounds()` has the events of the frame |

**Typing.** `textInput <field> [action]` has a caret, a selection (Shift, the mouse, double and triple click), clipboard
(`Host::clipboard`), undo, and shows what an input method composes (`FrameInput::composition`; put its window at `System::textCaret`).
The host sends editing keys as `FrameInput::textKeys`. A number field works too: it gets every value that is in range.

| Lines | What they do |
|---|---|
| `inputType text\|integer\|number\|password` | What can be typed. A password shows dots and can't be copied |
| `inputRange <min> <max>`, `minLength <n>` | Outside them the input is `on invalid` and Enter does nothing |
| `multiline [submit]` | Several lines, scrolled to the caret. With `submit`, Enter sends and Shift+Enter starts a line |
| `inputAction <action>` | Fired each time typing changes the text (the action of `textInput` comes on Enter) |

**Scrolling and touch.** Let go of a moving finger and the area goes on by itself. The thumb of a scroll bar can be dragged, and
pressing the bar beside it goes a page further. More fingers at once (`FrameInput::fingers`) each press a button or drag a slider of their own;
`System::wantsFinger` tells the game which of them to leave alone. The wheel moves the area around one that is at its end. `System::scrollTo` brings a node into view.

| Lines | What they do |
|---|---|
| `scrollSmooth [seconds]` | The wheel and the focus glide |
| `scrollBounce`, `refresh <action>` | A finger can pull past the ends; pulling the start 70 units and letting go fires the action |
| `scrollSnap items\|pages\|<size>` | Where it comes to rest; the wheel goes one step |
| `gesture double\|long\|alt\|swipeLeft\|swipeRight\|swipeUp\|swipeDown\|pinch <action>` | On any node. `alt` is the right button, `pinch` has `Action::value` |
| `repeat [<delay> <interval>]` | A held button fires again and again (0.4 s, then every 0.1 s) |

**Several players.** `System::setPlayer(screen, player, part)` gives a screen to one player's input and a part of the display;
`System::update(players, count, ...)` takes everyone's `FrameInput`, and `Action::player` says who fired it.

**Lists.** Lines on a `list`; the fields are those of a row.

| Lines | What they do |
|---|---|
| `sort <field> [descending] [<field> ...]` | `sort rank descending name` |
| `sortBy <field> [<field: descending>]` | The view model (or a `local`) names the field: the headers of a table |
| `filter {field} <op> <value> [and {field} ...]` | Only the rows all of it holds for |
| `filterBy <row field> <field>` | Only the rows that read like that field of the view model; an empty one shows all |
| `search <field> <row field> ...` | Only the rows with that text in one of the fields |
| `group <field>` | Rows with the same value together, in the order the values first come |
| `rowKey <field>` | What tells rows apart. When the array changes, a row keeps its focus and state, and glides with `moveTransition` |
| on a child: `rowFor {field} <op> <value>\|header\|empty` | A template for some rows, for the head of a group, for a list without rows. A child without it is for the rest |
| on a child: `leave <seconds> [<x> <y>]` | A row that went away fades. New ones come in with `on show` |

An action's `listIndex` is always the place in the array, not on the screen. The rows are worked out every frame (about one field lookup per row and
line), so sort very long arrays in the game. Rows in something turned or tilted go away at once.

**Numbers, dates and plurals.** `System::setLocale(mkui::localeOf("ko"))` sets how they are written (`mkui/Locale.h`; every part can be changed).

| In a text | Shows (English) |
|---|---|
| `{x:n}`, `{x:n2}`, `{x:+n}`, `{x:f1}` | 12,345; 12,345.68; +5; 3.1 (never grouped) |
| `{x:short}`, `{x:short2}` | 12.3K; 12.34K (Korean: 1.2만) |
| `{x:pct}`, `{x:pct1}`, `{x:pad3}` | 26%; 25.6%; 007 |
| `{x:time}`, `{x:hours}` | 2:05; 1:02:05 |
| `{x:date}`, `{x:clock}`, `{x:datetime}`, `{x:date YYYY.MM.DD HH:mm}` | Seconds since 1970; `Locale::offsetMinutes` is the player's clock |
| `{x:plural 0=none;one=# item;other=# items}` | By the language's plural forms (zero, one, two, few, many, other) |
| `{x:select male=he;female=she;other=they}` | By a word, an enum or a bool (`true`, `false`) |

**Accessibility.** The game's settings call these on the `System`; the Designer has them under View > Accessibility.

| Call | What it does |
|---|---|
| `setTextScale(1.5)` | Larger letters; boxes that hug them grow, `autoSize` stays in its box. Not where `textScale off` is |
| `setReducedMotion(true)` | States and scrolling jump, animations only fade and color, letters stand still, a typewriter is done at once. `keepMotion` lets a node move |
| `setMirrored(true)` | For right-to-left languages: layout, pointer, sliders, focus and scrolling the other way round. `mirror off` keeps a part as it is, `mirror picture` turns a picture too. Gradients and shapes aren't turned |
| `setThemeVariants({"dark"})`, `setHighContrast(true)` | The theme's `variant dark color ink #EEEEEE` lines (`color`, `number`, `paint`, `shadow`, `font`, `image`); high contrast is the variant `contrast` |
| `setColorVision(ColorVision::Deuteranopia, assist)` | How color-blind eyes see it, or with `assist` colors they can tell apart. Pictures keep theirs |
| `setScreenReader(true)` | `announcements()` has what to say each frame: the heading (`role heading`) of a screen that came on top, where the focus went, a new value, `live` nodes. `say(text)` adds to it |
| `accessTree(screen)`, `spoken(node)`, `perform(screen, id, action)` | The whole screen for a platform's accessibility interface (roles, names, values, boxes) and what it asks for |

| Lines | What they do |
|---|---|
| `label <key or text>`, `hint <key or text>` | What is said for the node (else the texts in it, its tooltip) |
| `value <key or text>` | Its value instead of the widget's own: what a slider's number means, what two arrow buttons choose. Said again when it changes |
| `role <kind>` | `heading`, `image`, `dialog`, `progress` ... when the widget doesn't tell |
| `live [now]`, `unread` | Said when it changes (`now`: at once); never read |

Speaking is the game's part: MkUI gives the sentences (`Locale` has the words around them) and has no voice of its own.

**More widgets.** The library of the Designer has a ready one of each.

| Lines | What they do |
|---|---|
| `radio <field> <value\|row> [action]` | One of several values: tabs, radio buttons, list rows (`row`: its number). `on checked` while the field has it |
| `visible {field} <op> <value>` | Shows while the condition holds (a tab's page) |
| `step <field> <amount> [<min> <max>] [wrap]` | Adds to a number; with `repeat` it goes on while held |
| `pad <field x> <field y> [action]`, `padRange <left> <right> <top> <bottom>` | A point dragged in a box; a `thumb` inside follows it. With a gamepad, confirm takes hold of it |
| `opens <frame> [below\|above\|left\|right\|pointer\|center] [alt]` | Shows that frame as a popup over everything (`alt`: with the right button). It has the list row of the node that opened it; `size fill` is as wide as that node |
| `closes [all]` | A press closes the popup it is in. A press outside and `ui.back` do too |
| `modal [color]` on the popup | A press outside doesn't close it; the color covers the rest |
| `popup` | A frame only code opens: `System::openPopup`, `closePopup`, `openedPopup` |
| `pageField <field>` on a scroll area | The page it is on, both ways (with `scrollSnap pages`: a carousel) |
| `layout radial <radius> [<start> <sweep>]`, `radialPick` | Children in a circle; the pointer or `FrameInput::stickX/Y` picks by direction |
| `sameWidth <group>` | As wide as the widest of the group: the columns of a table |
| `resizes <group> [<min> <max> [<field>]]` | A line to drag beside a heading: sets the width of that `sameWidth` group (left and right with the focus on it, a double click goes back to the widest). The field keeps the width |
| `indent <field> <units>` | The left edge moves in by the field: the rows of a tree (a flat list with each row's depth) |
| `foldBy <depth field> [closed]` on the list, `folds` on a node of the row | Rows that lie deeper than the one before them fold away under it when `folds` is pressed. `{row.folded}` and `{row.parent}` tell how a row stands. With `rowKey` a row stays folded when the array changes |
| `layout map <x> <y> <units> [turn <degrees>] [yUp]` | A minimap: the world point x, y in the middle, a unit of the world that many units large, turned. Fields or numbers |
| `mapAt <x> <y> [edge\|edgeCircle]`, `mapSize <w> <h>` | Where a child of the map lies in the world. `edge` holds it at the border when it is out of view; `mapSize` gives its size in the world and turns it with the map (the ground's picture) |
| `focusGroup` | The directions stay among the widgets in it while there is one that way, coming back goes to the one that had the focus last, and Tab passes it as one stop |
| `slot <name>` in a component, `into <name>` on a child of `use` | More than one place for children: a head, a body, buttons. A child without `into` goes to the plain `slot` |
| `typeKey <text\|space\|backspace\|enter\|left\|right\|shift\|close> [with shift]` | A key of an on-screen keyboard; `{typeKey}` in it is the letter it types now |
| `fillHsv <h> <s> <v>` | A color from fields or numbers (0 to 360, 0 to 1, 0 to 1) |

`System::toast(path, seconds, model)` shows a screen for some seconds, one after the other.

**Pictures that load beside the game.** `setImageStreaming(true)`: the host's jobs read and decode the pictures (`Host::runJob`, `loadImage`, `imageSize`),
and `render()` uploads what is finished within a time per frame. Until then the place of a picture stays empty, with its size already; a picture
from a field shows the one before it. `open()` asks for all that a screen names, `preload("ui/shop.ui")` does it ahead, and a loading screen waits
until `imagesLoading()` is 0. A host without threads needs nothing more: `render()` then loads them itself, one after the other.

**Drawing.** Gradients of many colors, shapes and vector pictures are drawn once into the image atlas at the size they are shown in.

| Lines | What they do |
|---|---|
| `fill linear <x0> <y0> <x1> <y1> <color> [place] <color> [place] ...`, `radial <x> <y> <rx> <ry> ...`, `conic <x> <y> <start> ...` | Any number of colors, each with its place (0 to 1) or spread evenly |
| `shape ellipse\|polygon <corners> [rounding]\|star <points> [inner] [rounding]\|ring <thickness> [start] [sweep]\|path <w> <h> <SVG path data>` | What the frame's fill, stroke and shadows follow instead of its box. A path is stretched from w × h to the box |
| `src live:<name>` | A picture the program makes, given each time it changes with `System::setPicture`: a video's frames, a portrait, a minimap. The Designer shows a box |
| `particles <a second> <seconds> [<most>]`, `particleBurst <count>` | Confetti, sparkles, coins: pieces from the node's box (round, or a frame's `src`), at once when it shows and then steadily. Up to 500 a node; none with reduced motion |
| `particleSpeed <min> [<max>]`, `particleDirection <degrees> [<spread>]`, `particleGravity <x> <y>` | How they fly, in units a second; direction 0 is up, without a spread all go that way |
| `particleSize <birth> [<death>]`, `particleSpin <min> [<max>]`, `particleColor <birth> [<death>]` | How they look over their life; without a color white, fading out |
| `src ui/icon.svg` | An SVG file: paths, shapes, strokes, gradients, groups and classes. No text, filters, masks or `use` (a warning says so). `currentColor` is white, for `tint` |
| `strokeAlign inside\|center\|outside`, `dash <drawn> <left out> [<speed>]`, `strokeCap butt\|round\|square`, `strokeJoin miter\|round\|bevel` | The line of `stroke`. A speed makes the dashes of a box run around it |
| `innerShadow <dx> <dy> <blur> <spread> <color>`, `glow <size> <color>` | Shadow inside the edge; a glow around it |
| `shadow` and `glow` on a text | Behind its letters. They reach as far as the glyph atlas knows the edge: about 0.15 of the font size |
| `fit fill\|contain\|cover`, `tile [<w> <h>]`, `tileSpeed <x> <y>` | How a picture fills its box; repeated, and scrolling by itself |
| `backdropBlur <radius>` | Blurs what is behind the box (glass), in a renderer that draws `kQuadBackdrop` |
| `blur <radius>` | Blurs the node with everything in it. Works in `on <state>` and `when` lines, `transition` and `animate`. It is drawn as a layer of its own (`Host::drawsLayers`); at 0 it costs nothing |

**Transforms.** They move the node with everything in it about its `pivot <x> <y>` (0 to 1, the middle by default) and leave the layout as it is.
All but `pivot` work in `on <state>` lines and blend with `transition transform <seconds>`: `on hover zoom 1.05`.

| Lines | What they do |
|---|---|
| `turn <degrees>`, `turnField <field>` | Turns it (`rotation` turns only the node's own shape or picture) |
| `zoom <times> [<times down>]`, `shift <x> <y>`, `skew <degrees>` | `skew` on a text slants only its letters |
| `tilt <around x> <around y>`, `backHidden` | Turns it over, without perspective. A card: two sides with `backHidden`, the back with `tilt 0 180`, and an animation of `tiltY` |

A click lands where the node is drawn, also while a state (`on checked`), a `when` line, `moveTransition` or an animation moves it, and a side
`backHidden` hides takes none. Only what the pointer itself causes (`on hover`, `pressed`, `focus`, `dragged`, `drop`, and an animation one of those
plays) doesn't move the click area: the node would slip away from under it. In `animate` they are `turn`, `zoomX`, `zoomY`,
`skew`, `tiltX` and `tiltY`.

**Text.** Tags in a text: `<1>...</1>` is `span 1`, `<img:ui/a.png>`, `<cap:E>` and `<action:name>` as above, and

| Tag | What it does |
|---|---|
| `<link:name>...</link>` | Pressing it fires the action `name` (with `linkAction <action>` on the text that one, and `name` as its field). Colored by the theme's `$link`; the focus goes through links with left and right |
| `<ruby:reading>...</ruby>` | Small letters over these (furigana) |
| `<wait:0.5>` | A typewriter rests here |

| Lines | What they do |
|---|---|
| `effect wave\|shake\|bounce\|swing\|pulse\|rainbow [<amount> [<speed>]]` | Letters that move by themselves. For a part: `span 1 effect shake` |
| `typewriter <letters a second> [pause <seconds>] [fade <seconds>]`, `typedAction <action>` | Letters appear one by one; `pause` after a sentence. The layout is that of the whole text. `System::finishTyping` shows the rest at once |
| `textFill linear <x0> <y0> <x1> <y1> <color> [place] <color> ...` | A gradient over the whole text (as in `fill`). A letter blends between the two colors at its ends |
| `autoSize <smallest> [<largest>]` | The largest font size that stays in the box |
| `textAlign justify`, `curve <degrees>`, `writing vertical` | Lines as wide as the box; on an arc; downwards, from right to left (Latin letters turned) |
| `direction auto\|ltr\|rtl` | Where a paragraph starts. Arabic and Hebrew are put in their order, Arabic letters are joined |
| `span <n> background <color>` | Behind its letters |

Emoji come in color from a font in `assets/fonts` with COLR (version 0), CBDT or sbix glyphs, also those made of several (families, flags).
Arabic uses the joined letters the font has at U+FB50 to U+FEFC.
Indic scripts, Thai, Lao, Tibetan, Burmese and Khmer are shaped by HarfBuzz (`MKUI_HARFBUZZ`: on in MkUI's own build and the Designer, off
under `add_subdirectory`, where `-DMKUI_HARFBUZZ=ON` turns it on). The project needs a font with those letters in `assets/fonts`. Carets still
step letter by letter, and a cluster's letters share its width. Thai and the other scripts written without spaces wrap between clusters, not
between words. A text input shows right-to-left text in its order too; its arrow keys go by the order of writing.

`fonts <language> <file> [<file> ...]` in `ui/theme.ui` says which fonts a language uses first: the one of texts without a `font` line, and where
letters the text's own font doesn't have are looked for (Chinese and Japanese draw the same letter differently). A language can also be a
variant of the theme (`variant ja number bodySize 20`). `mkui::pseudoText` (`mkui/Pseudo.h`) makes stand-in texts, longer and with accents, that show
what doesn't fit or was never translated.

**Motion.** Every easing (`transition`, `animate`, `moveTransition`) can be `linear`, `easeIn`, `easeOut`, `easeInOut`, the same with
`Sine`, `Quad`, `Expo` or `Back` behind it, `easeOutElastic`, `easeInBounce`, `easeOutBounce`, `hold`, `bezier(x1,y1,x2,y2)`,
`spring(<swings>)` or `steps(<count>)` (no spaces inside).

| Lines | What they do |
|---|---|
| in `animate`: `delay <seconds>`, `loop loop\|pingpong <times>` | Waits first; stops after that many times |
| in `animate`: `event <seconds> <action>`, `onEnd <action>` | Actions fired on the way (sounds) and when it is over |
| in `animate`: `path <x0> <y0> <x1> <y1> ... [turn]` | Moves along a smooth line through the points at an even speed; `turn` also turns the node |
| `animate` in `ui/theme.ui` | Every screen can `play` it; one of the same name in the screen comes first |
| `playDelay <seconds> [<more>]` | Waits before the animation and the show look, `<more>` longer for each row or sibling before it |
| `moveTransition <seconds> [easing]` | Glides when the layout puts the node elsewhere in its parent |
| `countUp <seconds>` | Numbers in a text run to their new value |

**Screen state.** Above the board, `local <name> <value>` declares a value the screen keeps itself (an open tab). Bindings read it like a view
model field, `setLocal <name> <value>|toggle|+=<n>` on a node sets it when pressed, `System::local` reaches it from code. A state machine:

```
machine door
  state shut
  state open door.opened          # fired on the way in
  go shut open on door.knock      # an action of the screen, or System::trigger
  go open shut after 2            # or: when {field} == value
end
```

`{machine.door}` is the state's name, for `when {machine.door} == open play swing`.

## Drawing

Two ways (`mkui/Draw.h`):

- **SDF quads** (what MealKit does): one instanced draw of 6 vertices per `mkui::Quad` with the reference shader
  `shaders/mkui_quad.hlsl` (HLSL; DXC also compiles it to SPIR-V). Per-pixel rounded corners, borders, gradients, blurred
  shadows and SDF text.
  `sweep`, `clip round` and `mask` are entries at the front of the list that draw nothing themselves; bits 6-15 of a quad's flags name
  its mask (`mkui/Ui.h`). A renderer with an older copy of the shader draws those quads whole.
  `blend invert` is bit 3 of the flags: draw each run of such quads with the color blend OneMinusDstColor / OneMinusSrcColor.
  Bits 16-17 are the other blends: 1 add (One, One), 2 multiply (DstColor, OneMinusSrcAlpha), 3 screen (OneMinusDstColor, One).
  A quad of kind 5 (`kQuadBackdrop`) asks for the pixels behind it blurred by `softness`; the shader draws nothing for it.
  With `Host::drawsLayers`, the quads between a `kQuadLayer` and its `kQuadLayerEnd` go into an empty layer, which is blurred by `softness` and
  drawn over the rest (`blur`). With `Host::atlasPages` above 1 the atlases may have several pages: a texture array, the page in the whole part of `u`.
  A glyph quad with `kQuadLinear` goes from `color0` to `color1` (`textFill`).
  A renderer that knows none of these draws the quads normally, in one color, and leaves the blur out. Letters over 64 pixels are baked larger, so
  that they stay sharp.
- **Triangles** for any 2D renderer: `mkui::tessellate(ui.render(), list)` gives vertices (position, atlas uv, straight-alpha
  RGBA8), u32 indices and commands per texture (none, glyph SDF atlas, image atlas) and clip rect. Blend SrcAlpha /
  OneMinusSrcAlpha; for glyph commands take alpha = smoothstep around 0.5 of the atlas value (or an alpha test at 0.5).
  Edges are feathered over one pixel; shadows follow the shader's falloff in a few straight pieces. An image is made darker (`brightness`
  below 0) but not brighter: draw such quads with `mkui/Raster.h` if you need them.

Or derive from `mkui::DrawBackend` and override `drawQuads` (SDF) or only `drawList` (triangles), then `mkui::draw(ui, backend)`.

### In the world

`System::setCamera(viewProj)` each frame, then between `update` and `render`:

- **Name tags** (they face the player): `drawAt(template, x, y, z, viewModel, options)` with a template of `openWorld`. `TagOptions`:
  `clampToEdges`, a size that follows the distance (`fullSizeAt`, `minScale`, `maxScale`), fading (`fadeFrom`, `fadeTo`) and the game's
  own `opacity` (0 behind a wall). `local distance 0`, `local onEdge false` and `local edgeAngle 0` above the board are filled in for
  each tag: `turnField edgeAngle` on an arrow points to what is off the screen. The near ones are drawn last.
- **Panels** (a screen on a wall, a tablet, a cockpit): `drawPanel(screen, panel)`. `Panel` has the middle, the directions of right and up,
  the length of a logical unit, a `curve` around the player, and `twoSided`. Every panel needs a screen of its own; one made with `open` is
  on the screen again as soon as it isn't drawn on a panel.

After `render()`, `panels()` lists what to draw, from far to near: the quads in the panel's own pixels, and a matrix to clip space. Either
`VSPanel` / `PSPanel` of `shaders/mkui_quad.hlsl` (6 × `panelColumns(panel)` vertices per quad; sharp from every distance), or
`tessellatePanel` for triangles with x, y, z, w. Draw them after the world and before the UI, testing the depth buffer when
`panel.depthTest` says so, without writing to it. Kind 5 (blur) isn't drawn on a panel.

**Pointing.** The mouse points at panels where no screen is in front. A motion controller or the middle of the view sets `FrameInput::ray`,
`rayOrigin` and `rayDirection` (`mouseDown`, `mousePressed` and `wheel` are its button). Everything works as on the screen: hover, sliders,
scrolling, dragging. Keys and gamepads go to the panel of `setPanelFocus` first. `castRay` tells how long to draw a laser, `pixelRay` gives the
ray through a pixel. The Designer shows a screen on a panel with View > In 3D.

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

`mkui/AnimationSource.h` does the same for `animate` blocks (`copyAnimation` shares one through the theme); `playSteps` (`mkui/Document.h`) lists what moves
when a screen opens, and when.

`mkui/Raster.h` draws the quads on the CPU with the math of the reference shader, the same picture on every PC, and `mkui/Check.h` uses it
to measure text size and contrast and to compare a screen with an earlier picture. For tools, not for games.

## MkUI Designer

`tool/` builds the **MkUI** program (SDL3 + Dear ImGui), which edits a project's `assets/ui/*.ui` without an engine: the
files the game reads as they are.

- Right-click a screen in **Files** or **Screens** for **Where it is used** and **Rename or move**: every place in the project that names it, also in game code, changes with it. **Edit > Undo asset rename** takes the newest rename back.
- **Files** lists `assets/ui` (and its subfolders); **Source** is the text with comments, **Tree** and **Properties** edit
  nodes and property lines through `mkui/Source.h`, so comments and order stay. Unsaved edits show in the preview at once.
  Properties has rows for the common settings above the raw lines: position, width/height as fixed / fit content / fill,
  the anchor grid with stretch and scale (`constraints`), children's layout, justify, align, gap, padding, fill and text
  color, radius, opacity, text content, font size, font and image pickers (`assets/fonts`, `assets/ui`, `assets/textures`)
  and behaviour (button, toggle, slider, list, scroll, text input with their words). `$token` values show as text.
  **Styles** picks the node's styles; the other rows show the value the node ends up with, and editing one writes the node's
  own line. The button at the end of a color row picks a theme color. A screen's own style blocks are edited in **Source**, the
  theme's in **Theme**.
  Below them are the screens of the installed modules, under each module's name. Saving a change to one makes the project's own copy in
  `assets/ui`, which the module `screens` uses instead; the module's file stays as it is, so updates keep working.
- **Find** (Ctrl+Shift+F) looks for a name, text, action or color in every screen and in the theme, by property if wanted, and replaces the
  ticked places in all files at once, as one undo step.
- **Back** and **Forward** (Alt+Left, Alt+Right, the mouse's thumb buttons) go through the screens that were open, with what was selected.
- **Assets** shows the project's pictures, screens and fonts with small pictures and a search. A picture or component is dragged onto the preview;
  a double click opens a screen or adds a picture to the screen.
- **Hide** and **Lock**: the eye and the lock in a row of the **Tree** (Ctrl+H, Ctrl+L). A hidden node isn't drawn in the preview, until MkUI closes;
  a locked one isn't picked by the mouse. Neither changes the `.ui` file.
- **View > Rulers and guides** (Shift+R): drag a line out of a ruler, and nodes snap to it; back onto the ruler takes it away. Guides and
  locks are kept in `<project>/art/ui/guides.txt`, which isn't shipped.
- **Tests** records clicks: press the round button, use the screen in the preview, and what was pressed and the actions it sent are a test in
  `<project>/art/ui/tests/<name>.uitest` (`mkui/UiTest.h` describes the lines). They run here, with `--ui-test`, and in code with `mkui::runUiTest`.
- **Picking**: a click takes a button, slider, component or bar as a whole. A double click goes one level into it (on its label:
  typing), Ctrl + click takes the innermost node. A node a layout places can be dragged: a line shows where it goes, in the same
  layout or another one (in a frame without a layout it lands where it is let go). The arrow keys move the selection by 1 (Shift: 10);
  in a layout they change its place in the order.
- **State looks**: while Hover, Pressed, Focus, Disabled, On ... is chosen above the preview, Properties writes that state's `on` lines
  (only what differs; the x beside a row takes it away) and the `transition`.
- **Game data** in Properties binds `visible`, `disabled`, `widthRatio`, `sweepField`, `src {field}`, `colorField` and values in texts, with a list of
  the fields the screen has. A board's **Screen** section has its size, background, `navigation`, `firstFocus` and `back`.
- Sections of Properties fold (kept between runs) and **Find a setting** narrows the rows. Alt + click on an anchor also moves the node there.
- **New screen** starts blank or as a main menu, HUD, settings or list. A button added from the Library sends `<screen>.<node>`. **Make style
  from this node** moves its look into `ui/theme.ui`. A project without fonts is offered the Designer's own font and a small theme.
- **Several nodes**: Shift + click, or drag a rectangle from an empty place. Dragging moves them together, and a value set
  in Properties goes to all of them (rows they differ in are marked `*`; of a position or size only the number that changed). The
  buttons at the top of Properties align them and make their gaps equal; one node alone aligns to its parent.
- **Several screens** stay open as tabs above the preview, each with its own unsaved edits, undo steps and selection; going to another screen asks
  nothing. A dot marks the ones not saved. Ctrl+Page Up / Down go from tab to tab, Ctrl+W closes one (asking first if it has edits), Save all
  (Ctrl+Alt+S) writes them all, and quitting lists them.
- **Words**: a double click on a text in the preview (or F2) types it in place; Enter keeps, Ctrl+Enter starts a line, Esc leaves it. A text with a
  strings key is typed in the language the preview shows, and Properties has it in every language of the project (`assets/strings/<language>.txt`;
  only that key's line changes). **Make translatable** turns a fixed text into a key named after the screen and the node. Ctrl+Z takes these back, the strings files too.
- **Cut, Copy, Paste, Duplicate** (Ctrl+X, C, V, D) and **Wrap in frame** (Ctrl+G) work in the tree and the preview. The clipboard holds
  plain `.ui` text with the file's styles and animations the nodes use, so it pastes into another screen. Copies get new names, and
  lines naming another copied node (`thumb`, `focusUp`...) follow. **Paste look** (Ctrl+Shift+V) gives the selected nodes only the look of the copied
  one: colors, styles, corners, letters and states, not place, size, text or behavior. In the tree, nodes are dragged to another place or parent; one that gets
  a free parent stays where it was drawn.
- **Theme** edits `ui/theme.ui`: colors, numbers, shadows (with layers), styles (the same rows as Properties), gradients, fonts and
  pictures. The screen follows while a value is dragged. The number at the end of a row is how often it is used: click it for the places
  (a click opens the screen at that node), to rename it in the theme and every screen at once, or to remove it when nothing
  uses it. Renaming needs saved files and is refused when a module's screen uses the name. Undo takes the name back in every file it changed
  (work saved since then stays), until another screen is opened. Other open work keeps the
  theme's unsaved edits; Ctrl+S saves the screen and the theme.
- **Preview** draws through `mkui::tessellate` on SDL_Renderer at a chosen resolution, with the project's fonts, images,
  theme (`ui/theme.ui`) and strings (`assets/strings/<language>.txt`). Wheel zooms at the mouse, the middle button (or Space + drag) pans, F fits. A click selects the node under it; dragging moves a node that has a number `pos` (one a layout places is dragged to another place in it), the eight handles resize it (only the dragged axes become numbers), smart guides snap to the edges, centers and equal gaps of the nodes beside it and to the parent (Ctrl: off for this drag, **View > Smart guides**: off), Shift snaps to 10 units, one drag is one undo step. With
  **Interact** on, buttons, sliders and inputs work and their actions are listed in **Problems**; the arrow keys, Enter and Esc or a
  gamepad (D-pad or left stick, A, B) move the focus as in the game. Orange boxes are cut text.
  **View > Show gamepad focus** draws where each direction leads from every widget (from the one under the mouse alone), with the
  widgets a gamepad can't get to or can't leave in red; those are also listed in **Problems**. The status bar shows what the screen
  costs: nodes, quads and CPU time.
  The first row above the picture picks the resolution, the game language and the value set, and turns **Interact** on. The second (hidden while it is on) shows the selected button, toggle, slider or input (or the one around the selected node) in its Hover,
  Pressed, Focus, Disabled or On state without touching it.
  The resolution list has an ultrawide screen, a tablet, a television and phones with a notch (with the `dpi` and `device` that `at` lines ask for); what they cover is tinted red (**View > Show covered edges**). A drag
  or resize changes the `at` line that is active on the chosen screen. **View > Gamepad prompts** shows `<action:name>` as on a gamepad;
  the bindings come from `assets/input.bindings`.
- **Timeline** (beside Problems) edits `animate` blocks of the screen: a track per property, keys that are dragged, added with a double
  click and removed with Delete, their value and easing in the row above. Dragging the time line shows that moment on the selected node, the
  play button plays it. Blocks with `$number` values are edited in **Source**, and so is an animation's name.
  Under the settings are the animation's `delay`, its `onEnd` action and its `path`, whose points are dragged in the preview (a double click on
  the line adds one); actions sent on the way (`event`) have a track of their own. **Whole screen** puts every node that plays something when
  the screen opens under the other, on one time line: a bar is dragged to let its node wait (`playDelay`), and the selected one shows its keys.
  An animation moves to the theme with one button, where every screen can play it, and one of the theme is copied into the screen to change it there alone.
  The easing lists end in a **curve** with two handles to drag, which writes `bezier(...)`, and a dot that shows how it feels.
- **Pen** (P over the preview) draws a `shape path`: a click makes a corner, a drag a curve, the first point closes it and Enter leaves it open.
  On a selected path it moves points and handles (Alt breaks a round point), a click on the outline adds a point, Delete takes one away
  and a double click makes a point round or a corner. The box follows the outline (`mkui/PathEdit.h`).
- **File > Import SVG or Figma file** (`mkui/Import.h`) brings a drawing into the open screen as frames that can be edited, and each frame
  of a saved Figma file (`GET /v1/files/<key>?geometry=paths`, as .json) as a new screen in `assets/ui`: auto layout, constraints, texts,
  gradients, shadows and shapes. A message says what is drawn differently here. Pictures aren't in that file: their frames are gray.
  The Designer doesn't sign in to Figma or fetch anything.
- **Screens** has a picture of every screen and component (**Gallery**; a component can be dragged onto the preview) and the way between
  the screens (**Flow**, `art/ui/flow.txt`, `mkui/Flow.h`): dragging from a card to another one makes one of its actions lead there, and
  screens that can't be reached are marked. **Try it** plays it: with Interact on, an action opens its screen in the preview. It is a map
  for people and for trying things out; in the game, code decides.
- **Before and after** in the preview's bar shows the saved file on the left of a line that can be dragged and the edited screen on the
  right. **View > Compare with how it is now** keeps the present look for that instead.
- **Machines** (beside Timeline) shows a `machine` as a picture: its states, the steps between them and the state the preview is in.
  Dragging from one state to another adds a step; the lists beside it hold the names, the actions and what each step waits for, and the
  play button of a step sends its action.
- **Runtime** tells what the runtime makes of the selected node (`System::inspect`): why it is hidden, which layout places it, the states
  that are blended in, every field it reads and what that reads now. **Speed** has the time of the last 240 frames, what they were made of
  (`System::stats`: time of the layout, draw calls as the engine makes them) and what is needlessly made again, and **Show overdraw** paints how often each place is drawn over.
- **Library** adds ready-made widgets (panel, text, image, button, toggle, slider, progress bar, text input, list, scroll
  area, cooldown ring, round picture, item slots, tooltip, key prompt, confetti, sparkles) and the project's components (`use` nodes) into the selected container or
  after the selection, or where they are dropped on the preview (into the deepest container under the mouse, at the
  mouse when its children are free). **Make component** moves a selected frame into `ui/components/<name>.ui` and leaves a `use`;
  **Edit component** opens the file behind a `use`. Each widget has a small picture (`tool/AppIcons.cpp`), and the same
  pictures in the **Tree** show what a node does: a frame with a `button` line looks like a button, a `list` like a list. **New screen** writes `ui/<name>.ui` with an empty 1920×1080 board.
- **Values** fills the screen with fake view-model values (a `mkui::ValueModel` bound to it): the fields come from the
  screen itself (bindings, `{field}` in texts, widget fields) with a guessed kind, fields under a list belong to its rows,
  and the row count is a slider. Defaults: bools on, numbers 0.6, texts the field's name, pictures a placeholder box, lists
  3 rows. An image field has a picker: a file, the placeholder or none. "Use these values" off shows the screen unbound.
- **Value sets** (the list above the values and at the right end of the row above the picture) keep one screen in several
  situations, such as a HUD during play, in a chase and with the map open. Default is
  `<project>/art/ui/samples/<screen>.values`, a named set `<screen>.<set>.values` beside it (not shipped); **+** saves the
  values on screen as a new set. Under **Made up** are the pages of the screen with made-up values: things whose `visible` flags put them in
  the same place (tabs, windows, a question over a window) never show together, and the Designer finds them by where they land
  (`tool/MadeUp.cpp`). A screen without saved values starts with the first page; **Everything on** shows every part at once. Made-up
  values are read-only once there are sets. **Own values in <language>** (in the list, while the preview shows another language than the
  project's) keeps what that language shows differently, such as names the game translates itself, in `<screen>[.<set>]@<language>.values`;
  the preview, the gallery and the checks read it over the set.
- **The game behind it**: a picture `<screen>.png` (or `<screen>.<set>.png` for one set) beside the values is drawn behind the screen in Preview
  instead of the gray. **Take picture** under a running game saves it from the game without its UI (engine module `ui` 0.3.1 or later), `--take-backdrop` does the
  same without a window. **View > Show the game behind it** hides it. The checks and approved pictures don't use it.
- **Checks** (a tab beside Preview) shows the screen in every resolution, language and value set at once (ultrawide and phones only for screens
  with `at` or `safeArea` lines). Marked are texts that are cut or
  run over the edge, and on a 1920×1080 screen texts under 18 px or with too little contrast (WCAG: 4.5, 3 from 24 px). Contrast is
  measured against what is drawn under the letters; where the game shows through, the list says between which values it depends on
  the game. A click on a picture shows that view in the preview, a click on a problem selects the node, right-click **Allow this** when it
  is meant to be like that. The numbers and what is allowed are in `<project>/art/ui/checks.txt`.
- **Changed pictures** (in Checks) compares the screens with their approved pictures, `<project>/art/ui/approved/*.png`: which nodes changed,
  and approved, now and the difference one over the other. **Approve** makes today's picture the approved one. A screen is expected to have one
  per value set in the game's language on a 1920×1080 screen; right-click any other view to approve that too.
- **From a running game** (bottom of Values): a game or editor of the same project started with the live connection
  (MealKit dev builds, engine `ui/` service) is listed with its open screens; **Take values** copies the view model it has
  bound to this screen, **Follow** keeps copying twice a second. `MkUI --take [<set>]` does the same without a window, for one screen
  (`--file`) or all the game has open, with the lists inside rows: real names, pictures and lengths to design with. Saved `.ui` files reload in the running game by themselves.
  With **Show unsaved edits in the game** on (also in **View**), it draws the open screen and the theme as they are here before they are saved.
- A file changed on disk reloads by itself when there are no edits. With edits, **Put both together** merges the two by nodes and properties
  (`mkui/Merge.h`); where both changed the same property yours stays and **Problems** says so.
- Ctrl+S saves, Ctrl+Z / Ctrl+Y undo and redo, and the **History** panel lists the steps by name (a click goes to one).
- Every action is in one command table: Ctrl+P opens the command palette, F1 lists the shortcuts (click one to change it; kept in `shortcuts.txt` in the app's folder), and `--command <name>` / `--palette <text>` drive them from the command line.

Without a project it starts on the suite's recent projects and [Open folder...]. The project menu at the right of the menu bar switches projects and files (unsaved edits are asked about first) and opens this one in the editor or another tool. Unsaved work is kept in the user's folder every 10 seconds; after a crash the next start offers to recover it. The status bar at the bottom shows unsaved work, problems, the open file, live connections and the selected node.

```
MkUI [--project <project folder>] [--file ui/menu.ui] [--select <node>] [--zoom 1.5] [--show Values] [--values <set>] [--game-lang <language>] [--follow] [--resolution 0-7] [--frames N --capture shot.png]
MkUI --focus-check --project <project folder> [--file ui/menu.ui]   # no window: "FOCUS ok|FAIL|off <screen> (<value set>)", every set checked, exit 1 when a gamepad can't get to a widget or back
MkUI --take-backdrop [<set>] --project <project folder> --file ui/menu.ui   # no window: a running game's picture without its UI, shown behind the screen in Preview
MkUI --take [<set>] [--game-lang <language>] --project <project folder> [--file ui/menu.ui]   # no window: saves what a running game shows as a value set; exit 1 when it has no such screen open
MkUI --convert [--dry-run] --project <project folder>   # no window: writes older `.ui` files, the modules' too, in today's version of the format (`include/mkui/Format.h`); exit 1 when one can't be read
MkUI --write <ui/x.ui> --from <text file> --project <folder> [--base <text file>] [--dry-run]   # no window: the whole new text of that file under assets, checked first; prints the difference, exit 1 when it brings in a mistake (MealKit-Contract docs/CONTRACT.md "Writing asset files")
MkUI --undo-write <ui/x.ui> --project <folder> [--dry-run]   # takes back the newest --write of that file, unless it was changed since
MkUI --check-files --project <folder>   # what --write would say about every .ui file of the project and its modules, exit 1 on an error; --check-file <ui/x.ui> for one
MkUI --uses <asset> --project <folder>   # no window: every place in the project that names the asset (a path under assets, or a folder of them)
MkUI --rename-asset <asset> --to <path> --project <folder> [--dry-run] [--anyway]   # renames or moves it and changes all these places, all or nothing
MkUI --undo-rename --project <folder> [--dry-run]   # takes the newest rename back, unless one of its files was changed since
MkUI --theme-check --project <project folder>   # no window: theme names the screens use that `theme.ui` doesn't have (exit 1), and entries nothing uses
MkUI [--layout-check] [--text-check] [--image-check] --project <project folder> [--file ui/menu.ui]   # no window: cut texts, text size and contrast, approved pictures; exit 1 when one fails
MkUI --find <text> [--replace <text>] [--match-case] [--whole-word] [--property <name>] [--dry-run] --project <folder> [--file ui/x.ui]   # no window: every place in the .ui files, or replaces it there (modules' files stay)
MkUI --ui-test [<name>] --project <folder>   # no window: the click tests of art/ui/tests; exit 1 when one fails
MkUI --diff <a.ui> <b.ui>   # what changed, by nodes and properties; exit 1 when something did
MkUI --merge <base> <ours> <theirs>   # writes both sides' changes into <ours>, notes where both changed the same line, exit 1 then. As a git merge driver: driver = MkUI --merge %O %A %B
MkUI --drive <script> --project <folder>   # no window: presses the Designer itself (tool/Drive.cpp has the lines); how tests/drive tests it
MkUI --image-check --approve --project <project folder>   # what the screens look like now becomes the approved pictures
```

`--image-check` writes changed pictures and their differences to `<project>/build/ui-check` (`--out <folder>`). A view without an approved
picture is listed and doesn't fail.

The preview is close to the engine's SDF look but not the same (a fixed glyph edge, shadows within a few percent). MkEditor lists the program in its **Tools** menu when `MkUI` and `mealkit-tool.txt` (both in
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
point to the including side's copies (defaults: `third_party/`). With `MKUI_HARFBUZZ` the configure step downloads HarfBuzz 15.1.0
(`MKUI_HARFBUZZ_DIR`: an unpacked copy instead). A program that ships with it includes HarfBuzz's license (its `COPYING`). If an `mkcontract` target already exists it is used.

## The XAML-like layer (MealKit ROADMAP "UI 2", built)

Implemented in `src/Document.cpp` and `src/Ui*.cpp` (`Ui.cpp` has a frame's course; `UiBind`, `UiLayout`, `UiDraw`, `UiInput`, `UiEdit` and `UiAccess` its parts, declared in `UiImpl.h`; see `tests/UiTests.cpp`): named styles; the theme's resource dictionary (`paint`/`shadow`/`font`/`image <name> ...` lines in `theme.ui`, used as `fill $name`, `shadow $name`, `font $name`, `src $name`); state transitions with easing, delay and per-property times (`transition fill 0.25 easeOut delay 0.05`); `on show` / `on hide` looks for nodes and screens; `when {field} < 0.25 fill #C03030` conditions; `animate <name>` ... `end` and `play <name>`; value conversions on the view side (`map <name> <value> <result>` with `{field:map name}`, `{field|fallback}`, `widthRatio hp range 0 100`); component parameters (`param <name> [default]` in a component, `with <name> <value>` after `use`, `@name` in its text), `slot` (where the children of a `use` block go) and `thumb` (a slider's thumb, a scroll bar's thumb). Later additions are in "Screens, prompts and interaction".
Own format; no `.xaml` compatibility is promised.

Third-party code in `third_party/`: stb_truetype (public domain / MIT), mkcontract (MIT); for the Designer only, stb_image (public domain / MIT; the engine's copy, so PNG and JPEG read the same), [MkKit](https://github.com/MealKit-Engine/MkKit) (MIT, the suite's theme, widgets and strings), Fluent UI System Icons (MIT), Pretendard (OFL-1.1), SDL 3.4.18 (Zlib) and Dear ImGui v1.92.9b-docking (MIT).

## Third-party notices

`THIRD_PARTY_NOTICES.txt` holds the licenses of everything the program links or ships; every package has it. It is written by
`pwsh -NoProfile -File tools/gen_notices.ps1` from `third_party/<lib>/mealkit.txt` and the libraries' own license files, never by hand.
A new library needs that `mealkit.txt`; the `mkui_notices` test fails without it, or when the file is out of date (also after copying in
another version of MkKit or another library of ours).

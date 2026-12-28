# Options page script: specification

What the script of the game's Options page (`tools/menu/lua/optHandler.lua`) must do and the interface it uses. The script
was written from this text alone, by an author who had not seen the game's own script; this text contains no code of the game.
Changes go here first, then into the script.

## 1. Context

Ratchet & Clank: Tools of Destruction (PS3) draws its menus with an embedded scene system ("Anark"). Each page has a
Lua 5.0 script attached to a scene object. The Options page exists in two scenes (front-end main menu and pause menu)
and both use the same script. Our PC port replaces this one script with ours, so that the page shows the game's six
audio/text options followed by the PC port's own settings (resolution, window mode, anti-aliasing, ...), which the
port's C++ code ("the host") provides through a bridge function.

The script is compiled by our own compiler `tools/menu/lua50c.py` (Lua 5.0 subset, see section 7) and must, once
compiled and stripped of debug info, be at most **9713 bytes** (the slot in the archive is 9719 bytes, and 6 bytes are
needed for a padding constant). `tools/menu/gen_menu_inc.py` stops when the script
is over that size.

## 2. The object the script runs in

The script body defines methods on the implicit global `self` (the page object), written as
`function self:name(...) ... end`. The scene system calls these methods:

| Method | When |
|---|---|
| `onInitialize()` | once, when the scene is loaded |
| `onActivate()` | every time the page is opened (requires the call in 2.1) |
| `onUp()`, `onDown()` | d-pad / stick up and down |
| `onLeft()`, `onRight()` | d-pad / stick left and right |
| `onBack()` | Circle / Escape (leave the page) |
| `onPostActivate()` | an event the page fires to itself at activation (see 4.2); it may do nothing |

### 2.1 Facilities available to the script (all must be used exactly as named)

- `self:_useOnActivateDeactivate()` — must be called in `onInitialize`, otherwise `onActivate` is never called.
- `self:getObjectReference(name)` — returns a named child object of the page. Names used: `"optGroup"`, `"highlight"`,
  `"desc"`, `"barControl"`.
- `self:fireEvent(Event:new("onPostActivate"))` — fires the page's post-activation event.
- `scene:goToSlide(1)` — returns to the previous menu (used by Back).
- `SetLocalizedText(textObject, value)` — sets a text object's text. `value` is either a NUMBER (an index into the
  page's own localized string table, already translated by the game) or a STRING (shown as is).
- `Color:new(r, g, b, a)` — a colour value.
- `EffectEvent(event, class)` — plays a UI sound/effect. Events: `EVENT_GAINED_FOCUS`, `EVENT_SUCCESS`, `EVENT_FAILED`.
  Classes: `CLASS_HIGHLIGHT_BOX`, `CLASS_BUTTON`.
- Standard Lua 5.0: `pcall`, `type`, `tostring`, `table.getn`, `table.insert`.

### 2.2 Scene objects

- `optGroup`: a group whose children are the visible ROW SLOTS (6 in the shipped scenes; read the count at run time
  with `optGroup:getNumChildren()`, child i with `optGroup:getChildByIndex(i)`, 1-based). Each slot has:
  - `optLabel` — text object (the option's name); `optValue` — text object (its value).
  - `bar` — a slider object for volume options: `bar.opacity` (0 hidden, 100 shown); its fill is `bar.value` with
    `bar.value.scale.x` and `bar.value.position.x`; `bar.scale:set(x, y, z)`.
  - every text object has `opacity` (0..100), `scale:set(x, y, z)` and `textColor:setColor(colour)`.
  - `lastGlobalTransform` — the slot's last screen transform; its fields `_41` and `_42` are the slot's x and y.
- `highlight`: the orange selection bar; `highlight.position:set(x, y, z)`, `highlight.position.z`.
- `desc`: text object for the description of the selected option.
- `barControl`: a reference slider; `barControl.value.scale.x` is the fill's scale at 100%
  (read it once at initialization).

## 3. The game's six options (always present, in this order)

Each option is read and written through two global functions of the game. Volumes are numbers from 0 to 1, the
others booleans.

| # | Label id | Description id | Read | Write | Value shown |
|---|---|---|---|---|---|
| 1 | 0 | 1 | `get_sound_vol` | `set_sound_vol` | slider |
| 2 | 2 | 3 | `get_music_vol` | `set_music_vol` | slider |
| 3 | 4 | 5 | `get_voice_vol` | `set_voice_vol` | slider |
| 4 | 8 | 9 | `is_help_text_on` | `set_help_text_on` | text id 22 when true ("On"), 23 when false ("Off") |
| 5 | 10 | 11 | `is_subtitles_on` | `set_subtitles_on` | 22 / 23 |
| 6 | 20 | 21 | `get_surround_on` | `set_surround_on` | text id 26 when true (surround), 27 when false |

"Label id", "Description id" and the value ids are numbers passed to `SetLocalizedText` (section 2.1).

Changing a value (Left = -1, Right = +1):
- slider: the value moves by 0.1 per press. At 0 going down, or at 1 going up, nothing changes and the
  `EVENT_FAILED` / `CLASS_HIGHLIGHT_BOX` effect plays; otherwise play `EVENT_SUCCESS` / `CLASS_BUTTON`.
- boolean: Left and Right both toggle it; play `EVENT_SUCCESS` / `CLASS_BUTTON`.

Slider drawing, for a value v (0..1) and the reference scale s read from `barControl`: show `bar` (opacity 100), clear
`optValue` (empty string), set the fill's `scale.x` to v*s and its `position.x` to (v - 1)*s*50 (the fill grows from
the left edge; a full fill is 100 units wide at scale 1). Non-slider rows hide `bar` (opacity 0).

## 4. The PC port's rows (from the host)

### 4.1 The bridge

The host re-points ONE game function, the global `is_rumble_on`, to its own code. The Options page of the stock game
never calls it, so it is free to use. Without our C++ host (or in an older build) it is the game's own function, which
returns a boolean: the script must work in that case too and then show only the six game options. EVERY call to the
bridge must go through `pcall`, and any error or non-number result must be treated as "nothing".

Call it `bridge(op, a, b)` below (keep a reference to `is_rumble_on` at initialization; if it is nil there is no bridge).

| Call | Returns |
|---|---|
| `bridge()` (no arguments) | the number 7071 when the host bridge is installed (anything else: no bridge) |
| `bridge(0, 0, 0)` | number of host rows N (rows are numbered 1..N) |
| `bridge(3, r, 0)` | text id of row r's label |
| `bridge(4, r, 0)` | text id of row r's description |
| `bridge(6, r, 0)` | text id of row r's description tail (e.g. " Applies at the next start."), shown right after the description |
| `bridge(1, r, 0)` | text id of row r's current value |
| `bridge(2, r, d)` | changes row r by d (+1 / -1); the host applies it; the new value is then read with op 1 |
| `bridge(5, 0, 0)` | call it at every activation, BEFORE reading any value: the host re-reads its settings and remembers them as they are now. 1 = open the page on the LAST row (a test hook), otherwise 0 |
| `bridge(10, 0, 0)` | the page is closing (see 5.1); the result is ignored |
| `bridge(11, r, 0)` | section of row r: 1 game, 2 graphics, 3 cheats, 4 remastered effects (any other result: treat as 1) |
| `bridge(23, 0, 0)` | which page the user opened: 1, 2, 3 or 4 = only that section's rows; anything else = the page with the SECTION row (5.2). The host hands the number over ONCE and then answers 0: call it exactly once per activation |
| `bridge(7, id, i)` | character i (1-based) of text id, as an index into the character table (4.3); 0 = past the end |

Host texts are NOT localized-string ids: they are host text ids, to be decoded into a Lua string with op 7 and then
shown as a STRING with `SetLocalizedText`. Decode a text once and remember it (the same id gives the same text while
the game runs). The host answers in the game's language.

### 4.2 Building the list

At initialization read N and, when the bridge answers 7071, the section of every host row (numbers only).
**Do not decode any text at initialization**: the page's Lua memory is small and there can be about 70 host rows. Label,
description and value texts are decoded only when a row is drawn (its label and value) or selected (its description +
tail, concatenated). Keep the text cache of decoded strings from growing without limit: empty it at every activation.

The list shown is built at every activation, and again when the section changes (5.2): it holds the entries of ONE
section. The six game options belong to section 1 and come first there, followed by the host rows of section 1 in order.
The other sections hold only their host rows, in order. Without a bridge the list is the six game options.

Changing a host row: play `EVENT_SUCCESS` / `CLASS_BUTTON`, call op 2, then redraw that row's value (op 1). A tail id of
0 (or less) means "no tail".

### 4.3 Character table

Index i (1-based) of op 7 is character i of the following string (UTF-8; each accented letter is ONE entry made of two
bytes; escape them in the Lua source as decimal escapes, e.g. "\195\129" for Á). The table must match exactly:

```
 %'(),-./0123456789:;=ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyzÁÂÃÄÅÆÇÈÉÊÍÓÔÕÖØÜàáâãäåæçèéêíñóôõöøûüù?¿ÀÌòúÙ
```

(entry 1 is the space, entry 2 '%', ..., entry 74 'z', then the other 45 characters in the order shown: 119 entries; "?" is one byte).
The compiler does not accept positional table items: write it as `[1] = " ", [2] = "%", ...` or fill it in a loop
from a string (see section 7 for what the compiler supports).

## 5. Page behaviour

- **Scrolling window.** The list can be longer than the number of slots K. Slot k shows list entry top + k
  (top starts at 0). The selected entry is always visible: when the selection moves below the window, top increases;
  above it, top decreases. Unused slots (list shorter than K) stay empty.
- **Up / Down** move the selection by one and WRAP around (down from the last goes to the first, up from the first to
  the last). Play `EVENT_GAINED_FOCUS` / `CLASS_HIGHLIGHT_BOX`. Move `highlight` to the selected slot's screen position
  (x = `_41`, y = `_42` of its `lastGlobalTransform`, keep the highlight's own z). Update the description.
- **Look of the rows:** the selected row's label and value use colour (255, 255, 255, 100) and opacity 100; the other
  rows colour (145, 164, 190, 100) and opacity 60. Scale is always 1 (label, value and bar).
- **Description:** `desc` shows the selected entry's description (a localized id for game options, a string for host
  rows).
- **Activation** (every `onActivate`): fire the `onPostActivate` event, clear every slot (label and value empty
  strings, bar hidden) and `desc`, keep the previous selection if it is still valid (else the first entry); if the
  host asks (op 5 = 1), select the last entry; place the window so the selection is visible; draw all visible rows,
  highlight the selected one as above.
- **Back:** return to the previous menu (`scene:goToSlide(1)`).

### 5.1 Leaving the page

Back first calls `bridge(10, 0, 0)` (the host may show its own "Restart the game?" question there; the call returns when
it has been answered), then returns to the previous menu.

### 5.2 Sections

- When op 23 gives 1..4 at activation: the list is that section, with no extra row.
- When it gives anything else and there is a bridge: the first list entry is the SECTION row: label = host text 159,
  description = host text 163 (no tail), value = host text 160 (section 1), 161 (section 2) or 166 (section 4). It is
  followed by the entries of the current section. Left / Right on this row go to the previous / next section in the order
  1, 2, 4, wrapping around, and skip a section (2 or 4) that has no host rows; section 3 (cheats) is never offered here.
  Play `EVENT_SUCCESS` / `CLASS_BUTTON`. After a change the list is rebuilt, the SECTION row stays selected, the window
  goes back to the top and every slot is redrawn (slots past the end empty, with no bar). The page always starts on
  section 1 when it is activated this way.
- Page title: the parent object of `optGroup` (`optGroup.parent`) may have a text object `Page_name2`. If parent and
  object exist and there is a bridge, set it, at activation and after a section change, to host text 167 (section 1),
  164 (section 2), 165 (section 3) or 166 (section 4). If text 167 is empty (older hosts have no
  titles) or the object is missing, never touch the title. Its absence must raise no error.
- A page can be opened after a longer one: the previous selection and window offset must be brought back inside the new
  list (offset never larger than list length minus K, never below 0).

## 6. Robustness

- No call may raise an error that escapes: the page must keep working if the bridge is missing, returns garbage, or
  N = 0. Treat any failed or non-number bridge result as -1/none.
- Do not call any other game function than the ones listed here.

## 7. Compiler subset (tools/menu/lua50c.py)

Supported: `local` variables, numeric `for i = a, b do`, `while`, `if/elseif/else`, function calls and method calls,
tables with `[key] = value` and `name = value` items, string concatenation `..`, arithmetic, comparisons, `and/or/not`,
`function self:name(args)` definitions. NOT supported (the compiler stops with an error): generic `for k, v in ...`,
`local function`, `repeat`, multiple assignment (`a, b = ...`) except `local ok, v = pcall(...)`, varargs, positional
table items (`{ "a", "b" }`), upvalues (a function using a local of an enclosing function). Keep shared state in
`self.<field>`.

## 8. Deliverable

The character table must sit between two comment lines `-- CH-BEGIN` and `-- CH-END`, one `[n] = "x"` item per character
(a check script reads it), spread over any number of lines.

- `tools/menu/lua/optHandler.lua`, with a header comment saying it is original code written from
  this specification (docs/OPTIONS_PAGE_SPEC.md) to replace the game's Options page handler, and that it contains no code
  of the game.
- It must compile: `python -I tools/menu/lua50c.py tools/menu/lua/optHandler.lua out.luac optHandler`, and the
  stripped size must be at most 9713 bytes.

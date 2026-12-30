# ENGO 3 HUD — layout and screen position

Since v0.0.16 the layout is **data, not code**: a list of elements in
`CONFIG.TXT`, each with a field, a position, a font and a precision, plus one
global offset that shifts the whole picture. The geometry lives in
`FlySight/hud_layout.{c,h}` (pure, host-tested in `Tests/test_hud_layout.c`);
`FlySight/activelook_mode0.c` draws it.

A `CONFIG.TXT` that positions nothing gets the built-in layout below, so an
untouched device looks exactly as it did before.

## Screen

304 x 256, text rotation 4.

- **X is mirrored**: `x=296` is the wearer's LEFT edge, `x=0` the right one,
  and a string grows from its anchor toward smaller x.
- **Y is not flipped**: larger y is higher, and glyphs hang DOWN from the
  anchor — so an element's y is its top edge.

## Built-in layout (tuned on hardware, approved pixel by pixel)

| element | field | x   | y   | font | px | content                              |
|---------|-------|-----|-----|------|----|--------------------------------------|
| status  | 100   | 296 | 232 | 0    | 24 | `X A:..% F:..% N:.. v<HUD_VER>`      |
| Flight time | 106 | 296 | 232 | 0  | 24 | `M:SS` since takeoff; lane indicator under HUD_Mode 1 |
| HSpd    | 0     | 268 | 208 | 3    | 64 | km/h, 0 dec, RAW GPS (no SAS)        |
| VSpd    | 1     | 134 | 208 | 3    | 64 | km/h, 0 dec, GNSS velD raw, + = down |
| GR      | 2     | 250 | 147 | 4    | 75 | 2 dec                                |
| Alt     | 14    | 250 |  73 | 4    | 75 | m baro, 0 dec                        |

No text labels — values only. HSpd and VSpd share one row (HSpd viewer-left,
VSpd viewer-right).

Status (100) and Flight time (106) share one spot and are never drawn together:
the status line on the ground, Flight time in flight (since v0.0.46 in the
built-in layout). A CONFIG.TXT layout that has a 100 but no 106 gets a 106 added
at the first 100's position, unless the layout is already full (8 elements); a
layout without a 100 (split pieces 101–105 only) is left as it is.

Speeds are raw GPS on purpose (they match the ground-speed charts used for track
analysis; the SAS air-density correction was removed from the HUD path —
`Use_SAS` in CONFIG.TXT still governs the audio tones). VSpd is GNSS velD rather than a
barometric estimate: real-jump log analysis showed baro altitude noise of
~11 m stddev in freefall (aerodynamic pressure on the body), which made a
baro-derived VSpd jump in 10-40 km/h steps, while velD stayed ~0.5 km/h stable.

## CONFIG.TXT keys

```
AL_Shift_X:    0   ; global offset, wearer's terms: + moves the picture right
AL_Shift_Y:    0   ; + moves it up. Both -120..120.

AL_Line:       0   ; opens an element; the keys below describe it
AL_Units:      0   ; 0 metric, 1 imperial, or one unit by name (see below)
AL_Dec:        0   ; decimal places, 0..3
AL_Unit_Show:  0   ; 0 = "148", 1 = "148 km/h" (unit drawn small)
AL_Color:      0   ; 0 = default, 1..255 = palette code (colour glasses only)
AL_X:        268   ; 0..303
AL_Y:        208   ; 0..255
AL_Font:       3   ; 0..7
```

Repeat the block per element, up to `FS_HUD_MAX_ELEMENTS` (8). Any of
`AL_X` / `AL_Y` / `AL_Font` anywhere in the file switches the HUD from the
built-in layout to the file's; a block that omits a coordinate inherits the
built-in position for that slot. Out-of-range numbers are clamped, not
rejected — a hand-edited file cannot push an element off the panel.

`AL_Unit_Show` (since v0.0.17) draws the element's unit — `km/h`, `m/s`,
`mph`, `ft/s`, `m`, `ft`, `km`, `mi`, `deg` — beside the value. **Since v0.0.19
the unit is a separate draw in font 0 (24 px), not part of the value's string**:
in the value's own font a `km/h` at 64 or 75 px was wider than the number it
belonged to. It sits bottom-aligned with the value (see below), and the key
still defaults to **0**, with the built-in layout leaving it off: those
coordinates were approved on hardware with bare numbers, and whether even a
24 px suffix clears the neighbouring element has not been checked through the
glasses. Glide ratio and inverse glide ratio have no unit, so the key does
nothing there. On
the split status pieces (101–103, below) it turns on the **prefix** instead —
`80%` becomes `A:80%` — and on 100, 104 and 105 it does nothing. Like `AL_Units`
and `AL_Dec`, it states no position, so it does not by itself switch the HUD
away from the built-in layout — a file that sets it must also state coordinates.

Fields: 0 HSpd, 1 VSpd, 2 GR, 3 1/GR, 4 total speed, 5 direction to
destination, 6 distance to destination, 7 direction to bearing, 11 dive angle,
12 GPS altitude above `DZ_Elev`, 13 course, **14 barometric altitude** (zeroed
at power-on), **15 the navigation arrow**, **100 status line**, **101–105 the
pieces of the status line**. None of 14 and 100–105 needs a GPS fix; everything
else reads `----` until the fix arrives.

## Field 15 — the navigation arrow (since v0.0.36)

The only element that draws a picture rather than a reading: a square frame
with an arrow turning inside it, **forward is up**, and the distance to the
destination in font 0 centred underneath. `AL_Font` sizes the square — the side
is that font's height, so 24 px at font 0 and 82 px at font 5 — and
`AL_Units` / `AL_Dec` / `AL_Unit_Show` describe the caption, not the arrow.

It needs `Lat` / `Lon` on the card, and shows an empty frame with `----`
under it when there is no fix, no fresh sample, or no destination set. An
arrow that pointed somewhere anyway would be a confident lie.

**It ignores `Max_Dist` on purpose.** Field 5 stops computing a direction past
that limit and answers 0.0, which draws as "dead ahead" — indistinguishable
from being on course. The bearing itself is good at any range, so the arrow
draws at any range.

The shape lives in `FlySight/nav_arrow.c`, apart from the renderer and with no
BLE in it, so it can be checked on the host (`Tests/test_nav_arrow.c`). The
app carries a port in `lib/model/nav_arrow.dart`, and its test compares the two
implementations pixel for pixel — if you change one, change the other.

✅ **Seen on glasses, and flown.** Checked through the ENGO 3 on 2026-08-28
(HUD 0.0.37) — direction and distance to a stored landing zone both correct —
and read in the air on 2026-09-06 with `v0.0.44`, which is the release that put
tenths of a kilometre under the arrow. To iterate without a jump:
`Tools/engo_mac_hud_mock.py` on the Mac bench, per the workflow below.

## Where the unit is drawn (since v0.0.19)

The unit is its own `txt`, always in **font 0 (24 px)** — the smallest font
loaded on ENGO 3, the one the status line uses. That is deliberately not a
CONFIG.TXT key: the whole point is that the unit stays out of the value's way.

- **Bottom-aligned with the value.** Glyphs hang down from the anchor, so the
  unit's `y` is the value's `y` minus the difference in font heights — 24 px
  text under a 64 px value starts 40 px lower and ends level with it.
- **One gap past the value**, and since X is mirrored that means a *smaller* x:
  `x_unit = x_value - width_reserved - 5`.
- `width_reserved` is a **reservation**, not the width of today's reading:
  a sign column, the integer digits the quantity can plausibly need (3 for a
  speed or an angle, 4 for an altitude in metres, 5 in feet, 5 for a distance
  in metres or feet, 3 in km or miles), and the decimal point and places the
  element asks for. Fixed per element on purpose — a unit that tracked the live
  string would slide left and right every time the reading crossed 100, which
  reads as a fault, and an under-estimate is worse still: ENGO glyph cells are
  opaque, so a cell landing on a digit erases part of it.

**The per-font character widths behind that are UPPER-BOUND ESTIMATES, not
measurements** (5/8 of the measured font height, rounded up). The protocol
offers no way to ask: `fontList` (0x50) returns id and height only, there is no
text-extent command, and a font cannot be read back. To replace them with real
numbers, on the Mac bench (`Tools/engo_mac_hud_mock.py`, glasses on) draw
`88888888` per font on a cleared screen and sweep a black `rectf` (0x25) in from
one edge, reading `pixelCount` (0xA5) after each step: the position where the
last lit pixel disappears is the string's true extent. The table and the
recipe live in `FlySight/hud_layout.c`.

Erring large only pushes the unit further from the value — empty space, which
costs nothing. Element overlap is **not** checked: two elements whose boxes
collide is still the wearer's business, exactly as it was before this release.

## The status line, whole or in pieces (since v0.0.18)

Field `100` draws all five readings as one string in one font in one place:

```
V A:80% F:76% N:12 v0.0.19
```

Fields `101`–`105` each draw one of them as an ordinary element, with its own
`AL_X`, `AL_Y` and `AL_Font` — so the version can be dropped, or the satellite
count moved somewhere it does not crowd an altitude, or nothing kept at all.

| id  | piece               | bare      | with `AL_Unit_Show: 1` |
|-----|---------------------|-----------|------------------------|
| 101 | glasses battery     | `80%`     | `A:80%`                |
| 102 | FlySight battery    | `76%`     | `F:76%`                |
| 103 | satellites          | `12`      | `N:12`                 |
| 104 | HUD version         | `v0.0.19` | `v0.0.19`              |
| 105 | flight-detect mark  | `V` / `X` | same                   |

The `%` is part of the value — a battery reading without it is a number nobody
can place — so `AL_Unit_Show` adds the *prefix*, which is what tells two battery
percentages side by side apart. `AL_Units` and `AL_Dec` mean nothing to any of
the six and are ignored, not rejected. Satellites read `0` before the first fix,
never `----`; the glasses battery reads `??%` until the link reports one.
An element of this family that states no coordinates lands on the status line's
own defaults (296, 232, font 0) rather than on a 64 px data row, so a file that
splits the line without positioning the pieces stacks them rather than blowing
one battery percentage up to fill the panel.

All six are rebuilt from **one snapshot behind one shared 5-tick divider**: sat
and battery jitter would otherwise change one string or another nearly every
tick, and any single changed string forces a full clear+redraw of the panel.
Splitting the line must not multiply the chances of that. The cost is that the
takeoff marker can be up to five ticks (1.25 s at `AL_Rate: 250`) late — which
is what it has already been inside field 100 since v0.0.14.

Field `100` itself is untouched, byte for byte. Every card in the field has it.

## Colour (`AL_Color`, since v0.0.49)

One number per element, a code of the ActiveLook red-green palette. It paints
the **whole element**: the value and its unit, the prefix of a status piece, the
navigation arrow with its box, warning mark and caption, the competition lane.

- `0`, or no key: the default. The element is drawn with the same commands, byte
  for byte, as before v0.0.49 — on colour glasses too. `0x00` is black in the
  palette, i.e. invisible on a see-through panel, so no usable colour is lost.
- Anything outside 0..255 means the default. It is **not** clamped: codes are
  names, not a scale.
- One `AL_Color` per element; a repeated one cancels the colour, and
  further ones do not bring it back. An app that predates the key leaves these
  lines in a heap under the last element when it rewrites a layout; this way the
  colours are lost instead of landing on the wrong element.
- Like `AL_Units`, `AL_Dec` and `AL_Unit_Show` it states no position, so it does
  not by itself switch the HUD away from the built-in layout.
- A clock (106) derived from a status line (100) takes that line's colour along
  with its position and font.

The palette has 81 codes, nine levels of red by nine of green:

```
code = red | green
red:   0x00 0x04 0x20 0x14 0x18 0x28 0x1C 0x38 0x3C   ; none .. most
green: 0x00 0x01 0x02 0x41 0x81 0x82 0x43 0x83 0xC3   ; none .. most
```

So `195` (0xC3) is the greenest, `60` (0x3C) the reddest and `255` (0xFF) both
at full. The file takes decimal numbers only.

**Glasses with a grey display ignore the key**: they are never sent a colour
command. Which display a pair has is read from the glasses themselves, from the
standard Hardware Revision String (GATT 0x2A27): `MDP08` in it means colour, and
everything else — `MDP05`, an unknown module, an error, no answer — means not.
The question is asked only when the layout has a colour in it — without one the
link carries exactly the traffic it did before v0.0.49 — and only after the link
is ready and the HUD is drawing, so the first frames of a connection are always
in the default look and the colours follow within a second or so. With a colour
set, EVENT.CSV gets one line per connection; with none there is no such line:

```
ENGO display: 'ALK03-MDP08ACRG' colour=1
ENGO display: unknown (read error 0x02) colour=0
```

Glasses that leave the question unanswered are not asked again until the
FlySight next enters active mode, because an unanswered GATT request eventually
closes the channel.

Checked on the ground through ENGO 3 glasses. Not confirmed there: shapes
switching between a grey level (0x30) and a colour (0x3D) inside one frame.

## Units (`AL_Units`)

| value | unit | applies to |
|-------|------|------------|
| 0 | the quantity's metric default | every field |
| 1 | the quantity's imperial default | every field |
| 2 | km/h | speed |
| 3 | m/s  | speed |
| 4 | mph  | speed |
| 5 | ft/s | speed |
| 6 | m    | altitude, distance |
| 7 | ft   | altitude, distance |
| 8 | km   | distance |
| 9 | mi   | distance |

Since v0.0.18. `0` and `1` are what they always were, and a card written before
this release renders identically — the multipliers behind them are the same
constants bit for bit, checked string by string in `Tests/test_activelook.c`
against a copy of the v0.0.17 conversion function.

A value that does not apply to the field's quantity — `AL_Units: 8` on a
vertical speed — reads as that quantity's **metric** default (km/h here), not as
a distance. No app writes that; a hand-edited card can. Anything above 9 is
metric too. Angles are `deg` whatever is asked for, and the glide ratios stay
bare. The whole table is `FS_HudLayout_UnitConv` in `hud_layout.c`; it used to
live in the renderer, where no host test could reach it.

## Refresh rate

```
AL_Rate:     250   ; ms between HUD frames, minimum 100
```

**250 ms (4 Hz) since v0.0.17**, up from 500 ms — the owner asked for it, 2 Hz
lagged visibly. Honesty about what that number rests on: **333 ms is the
fastest rate ever field-tested on this hardware**, and 250 has not been flown
yet. It is inside the range the pacing was built for — the glasses throttle us
with a CB9 flow-control STOP, honoured between chunks in
`FS_ActiveLook_Mode0_DrainFrame`, and a frame that hits a full CPU2 TX pool
resumes on `ACI_GATT_TX_POOL_AVAILABLE` instead of being dropped — but the
known failure mode of over-driving the glasses is the display processor hanging
while BLE stays up. If the HUD freezes and only a power-cycle of the glasses
brings it back, raise `AL_Rate` to 333 or 500 before looking anywhere else.

## Fonts loaded on ENGO 3 (fontList 0x50, verified on hardware)

id/height px: 0/24, 1/24, 6/32, 2/38, 7/48, 3/64, 4/75, 5/82. All render.
Smallest is 24 px; no bold variants pre-installed. Smaller/bold text would
require a custom font upload via fontSave (0x51).
The `vers` command is 0x06 (0x04 returns an 0xE2 error frame).

## Iterating on the layout

The Groundrush app does this live: its HUD tabs connect the phone straight to
the glasses, so dragging an element or nudging the position shows up on the
glasses immediately, and only the final layout is written to `CONFIG.TXT`.
The FlySight must not be holding the glasses at the same time — one link only.

Without the app, over BLE from a Mac:

1. Edit the `DRAW` table in `Tools/engo_mac_hud_mock.py` (zeros as placeholders).
2. Run it with the glasses on — they show the mock in ~15 s, no reflash needed.
3. When happy, put the coordinates in `CONFIG.TXT`, or — to change the built-in
   default — in `s_defaultSlots[]` in `FlySight/hud_layout.c`, bump
   `HUD_VERSION`, and build + deploy per `Docs/BUILDING.md`.

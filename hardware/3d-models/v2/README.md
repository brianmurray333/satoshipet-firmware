# Satoshi Pet case v2

A parametric rebuild of the v1 Tinkercad case (`../case-v1.stl`), keeping its layout
(screen window, keyring corner, front button, Bitcoin logo, paw on the back) and fixing
what didn't work in v1.

![classic](previews/classic-sheet.png)

## What changed from v1

| | v1 | v2 |
|---|---|---|
| Closed thickness | ~27 mm | **21.5 mm** |
| Screen window | 15.5 × 26.5 mm straight-walled, 2 mm wall | 13.5 × 25 mm over the OLED's dark area, 1.6 mm wall bevelled 45° |
| Lip fit | 0 mm clearance (lip 29.0 × 66.3 into a 29.0 × 66.2 opening) | 0.2 mm per side (`clr`) |
| Closing | friction only | snap ridges on both long sides (`snap`) |
| USB-C opening | 10 × 4 mm (most cable plugs don't seat) | 9.8 × 4.2 mm around the socket, which reaches to 0.9 mm from the outside |
| Battery | loose in the back cavity | 5.5 mm ribs hold an 802540 (8 × 25 × 40 mm) in a 42 mm pocket (room for its wire end); the wire end has open corners and a braced centre stop, now full height with a 1.2 mm ledge over the battery, and near the USB-C end two click lips (0.6 mm) hold it down (`BAT_LEDGE`); each lip's wall is solid out to the case's side wall and runs into the corner rib (a free-standing one snapped off). The USB-C end stays 5 mm short of the wall: the board's battery connector sits under there |
| Buzzer | glued | press-fit ring (crush ribs), fused to the board pocket, + 7-hole sound grille; a solder well under GPIO 46/45 |
| Button | glued | socket for a 6 × 6 mm tactile switch |
| Board | 0.7 mm pin holes in rails | rails fused to the side walls; USB-C end slides into its opening, the keyring end drops into a pocket: one continuous wall fused to the floor that wraps the board's end and the OLED glass under it (5 grip variants, see below) |

## Files

| File | What |
|---|---|
| `stl/classic-front.stl`, `stl/classic-back.stl` | Box shape like v1 with small edge chamfers |
| `stl/pebble-front.stl`, `stl/pebble-back.stl` | Same internals, rounded front/back edges and corners |
| `stl/pebble-front-prg-key.stl` | Pebble front with a flexing key over the Heltec's own PRG button instead of a wired button (use with `stl/pebble-back.stl`). **Recommended.** |
| `stl/pebble-front-prg-key-keyring-end.stl`, `stl/pebble-back-keyring-end.stl` | The same pair with both keyring openings on the end wall |
| `stl/pebble-front-prg-key-right-handed.stl`, `stl/pebble-back-right-handed.stl` | Right-handed pair: the same case held the other way round, so the key is under the right thumb and the keyring end is on the left. Only the Bitcoin logo and the paw turn 180° to read upright; every fit dimension is identical. Needs firmware that flips the screen. Source: `-D 'RIGHT_HANDED=true'` ([outline](previews/right-handed-outline.png)) |
| `stl/classic-front-prg-key.stl` | Same, in the classic box shape (use with `stl/classic-back.stl`) |
| `stl/prg-test-A.stl`, `-B`, `-C` | The USB-C end of that front (~12 min each), with the key's nub 0.3 / 0.6 / 0.9 mm above the button. Pick the one that clicks when pressed and not at rest |
| `stl/pebble-back-button-stopper.stl` | Pebble back with a post that holds the wired button's switch against the front wall, so it can't sink (use with `stl/pebble-front.stl`) |
| `stl/screen-test.stl` | Front wall + rails + board pocket, variant A (~10 min). Drop the board in (USB-C end first) to check the pocket, screen depth and window position before printing a full case |
| `stl/battery-test.stl` | The back wall under the battery pocket with everything that holds the battery (~25 min): tuck the battery's wire end under the ledge, press the USB-C end down past the click lips. It should stay put when shaken and lift out with a fingernail at the USB-C end |
| `stl/snap-test.stl` | The keyring-end 30 mm of both halves (~15 min): the first beam on each side with both anchors and the brace. Checks the snap click and hold before a full print |
| `stl/fit-test.stl` | The USB-C end of both halves (~15 min). Checks the lip/snap fit and the USB-C opening |
| `satoshipet_case.scad`, `artwork.scad` | OpenSCAD source; every dimension is a named parameter at the top |

All parts are already oriented for printing (outside face down, no supports needed).

## Printing

- PLA or PETG, 0.2 mm layers, 3 walls, 15–20 % infill, no supports.
- Print the two test pieces first:
  1. **screen-test**: the board should sit flat on the rails (screen glass just touching the
     front wall) with only the dark screen area showing in the window. If the board rocks on
     the glass, raise `oled_stack` (measured glass height + 0.2 mm). Adjust `win_cx`/`win_cy`
     if the window is off-centre.
  2. **fit-test**: the halves should press together with a click and pull apart by hand.
     Too tight → raise `clr` to 0.25–0.3 or lower `snap`; too loose → lower `clr` to 0.15 or raise `snap` to 0.45.
- Then print the front and back in the style you like.

## Assembly (PRG-key front)

1. Press the buzzer into its ring (face toward the grille). Eight crush ribs (11.55 mm across) hold it snug.
2. Put the board in screen-first, **USB-C end first**: tilt it so the socket slides into its opening,
   then lower the keyring end into the pocket at the buzzer end. The pocket is one continuous wall,
   fused to the floor and the buzzer ring, that hugs the board's end (measured on a V3.1: 10 mm
   middle flat, corners set back 4 mm, angled edges between). The OLED glass stays inside the
   board's outline but sits below it, so it swings a little further out as the board comes down;
   the pocket variants below leave room for that. The wall rises above the board along the middle
   (not at the corners, where the two screw heads sit).
   At the USB-C end, two 45-degree posts fill the board's cut corners so it can't slide side to
   side, and a small ridge at the top of each clicks over the board and holds that end down. At the keyring end, the two inside corners where each angled wall meets the short
   flat wall have a smooth 45-degree taper (1.2 mm at the top of the wall, 0.4 mm at the floor), so the screen glass clears them on the way down.
3. Wire the buzzer to the last two holes at the keyring end: **red (+) to GPIO 46** (the end hole,
   tone) and **white (−) to GPIO 45** (next to it, held low as ground). Solder the wires to the
   buzzer's prongs first, run them flat over the top of the board, push each end **down** through its
   hole and solder on top. The rail is cut away under those two holes, so the wire ends drop into the
   well; trim them to ~2 mm. Keep the wires flat: the battery sits ~3 mm above the board there.
4. Put the battery in the back half with its **wire end toward the keyring** (the end with the single
   centre stop); the leads leave through either open corner. A thin foam pad on top keeps it from
   rattling. Plug it in.
5. Snap the halves together and wind a 20–25 mm split ring through the keyring tunnel: it goes in
   through the front face (screen side) at the keyring corner and comes out of the end wall above
   the seam, so the back lies flat with a keyring on and the ring also holds the halves together at
   that corner (`TUN_MODE`; the `-keyring-end` files have both openings on the end wall instead).
   On each long side two 16 mm stretches of the back half's lip are beams (freed from the ledge
   above by a thin slot) that bow inward as the halves close; a bump in the middle of each clicks
   into a groove in the front. Four catches in all, each at full lip thickness (the old short, thin
   beam by the keyring was the weakest). Each beam hangs from at least 7 mm of lip at both ends, and a
   triangular brace at every one of those anchors ties the lip to the wall across the layer line it
   sits on (prying the case open peeled whole strips off along it). The catch lets go at ~40 degrees, so
   the case opens with a firm pull instead of being forced. The corner locating post at the keyring corner is a
   short, thick block (1.5 mm tall; the old 3 mm crescent snapped off). Try
   `stl/snap-test.stl` (~15 min) first. Too stiff: lower `beam_bump` (0.5); too soft: raise it.

To take the board out, lift the keyring end out of the pocket, then slide the USB-C end out.

![pocket variants](previews/variants-sheet.png) ![solder well](previews/solder-wells.png) ![battery pocket](previews/battery-pocket.png)

## Pocket variants (`stl/variants/`)

Three fronts that differ only in how much room the pocket leaves beyond the board's end (the
board is 51 mm from its keyring-end middle flat to the USB-C end's side extensions, which rest
against the end wall; the USB-C end's middle is recessed ~1 mm). Tilting the board in USB-C end
first needs a little extra room at the keyring end. Print all three with one `pebble-back.stl`
and keep the one the board drops into without rattling. `pebble-front-prg-key.stl` is variant 2.

**Variant 2 (0.8 mm) won** on the printed test, so it is now the only front: `pebble-front-prg-key.stl`.
(The 0.3 mm and 1.3 mm fronts were removed.)

**Corner locating post.** The back half has a thick crescent post in the keyring corner (about 2 mm
through, 3 mm long, stepped tip) that drops into a slot cut into the front's keyring tube, with
0.3 mm clearance per side. It replaces the thin sliver of lip that used to sit there and kept
snapping. To make room, the keyring hole is 4.5 mm (was 5.5); a normal split ring still fits.

**Depth.** The case is 24 mm thick (was 21.5, then 22.5): the back half is deeper so the battery
stack closes without forcing; at 22.5 the board's battery plug still pressed on the battery. The
front is unchanged.

Rebuild one with `openscad -D 'PART="front"' -D 'STYLE="pebble"' -D 'PRG_KEY=true' -D 'VARIANT="2"' -o front.stl satoshipet_case.scad`.

The OLED's ribbon cable (~12 mm wide, centred on the display) wraps around the glass's long edge
down to the board on the long side **away from the keyring corner**. On that side the rail is 1.2 mm
wide and left out entirely from 12 to 30 mm in from the board's keyring end, so nothing presses on the
ribbon (orange in the picture). The rail on the keyring-corner side is 2 mm.

![ribbon gap](previews/ribbon-gap.png)

Earlier wiring (buzzer on GPIO 48 + GND, wired button on GPIO 2) still works with the same firmware.

## Button stopper (wired button)

![side cut](previews/pebble-button-stopper-side.png)

`pebble-back-button-stopper.stl` adds a tapered post (3.2 mm tip) that comes
down from the back wall to 0.3 mm above the switch body when the case is
closed. Pressing the button pushes against the post instead of glue. The
post sits at the keyring end, past the end of the board and about 6 mm
short of the battery pocket. Bend the switch's two legs flat (sideways),
not straight back, so they lie beside the post.

## PRG key variant (no wired button)

![pebble front with PRG key](previews/pebble-prg-key-front.png)

The Heltec already has a PRG button beside its USB-C port, and the firmware
reads it as well as the wired button. In `pebble-front-prg-key.stl` a round pad
is cut free from the front wall on three sides and hangs off a thinned arm; a
nub under it presses PRG. No button to solder or glue. The Bitcoin logo moves
right, up and shrinks a little to make room. The v1 pinhole stays: it sits over the
board's RST button, so a paperclip can restart the pet without opening the case.

1. Print `prg-test-B` first. Set it over the USB-C end of the board (screen
   side down, USB-C against the end wall) and press the pad.
   - Clicks when pressed, nothing at rest: print `pebble-front-prg-key.stl`.
   - Needs a hard press or doesn't click: try `prg-test-A` (longer nub).
   - Clicks without pressing: try `prg-test-C` (shorter nub).
2. If A or C was the right one, rebuild the front with that clearance:
   `openscad -D 'PART="front"' -D 'STYLE="pebble"' -D 'PRG_KEY=true' -D 'prg_gap=0.3' -o front.stl satoshipet_case.scad`
   (`0.3` for A, `0.9` for C).

Holding PRG while plugging in USB starts the ESP32's flashing mode, so don't
press the key while connecting the cable.

## Changing it

Install [OpenSCAD](https://openscad.org) (free), open `satoshipet_case.scad`, change a parameter,
press F6 then File → Export → STL. Or from a terminal:

```bash
openscad -D 'PART="front"' -D 'STYLE="pebble"' -o front.stl satoshipet_case.scad
```

`PART` is `front`, `back`, `screen_test`, `fit_test`, `prg_test` or `assembly`; `STYLE` is `classic` or `pebble`; `PRG_KEY` is `true` or `false`.

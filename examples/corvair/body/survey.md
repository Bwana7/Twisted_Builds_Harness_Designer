# Corvair body survey

Builds the 1965 convertible body for the Vehicle tab from tape measurements on the car, on top of
the factory underbody points (Fisher Body 1967 underbody chart, all 1965-69 Corvair styles).

## Rough-in until it is measured

`estimates.csv` places every panel corner and part from Aaron's tape readings
(`tape-2026-12-13.csv`) and photos of the car with a tape in frame, plus published dimensions, so
the body can be used for placement and rough lengths now. Each row has its error band (`tol_in`:
1-2 in where taped, 3-4 in where inferred) and its basis. They are [VERIFY], not survey points:
do not cut wire to lengths taken from them.

Their x is the tape laid along the driver side (0 = body front, bumper off); `meta.yml`
(`estimates_frame`) ties it to the package frame through the master gage hole, which read 119.25
on the tape. Their z is above the ground, taken as the Fisher datum (the tape's 6 3/4 in rocker
bottom against Fisher's 6.81 in master gage hole supports that; the hole's own height is not yet
taken). A survey row with the same id replaces the estimate as soon as it has x, y and z; the build
prints which estimates were replaced. Survey numbers use another frame (x from the `fs` plumb
line, z above your floor): never copy one into the other.

## Exterior skin

`skin.yml` lofts the outside of the body and the raised top (Vehicle tab: Show > Exterior skin)
from side-view curves in the same tape frame: shoulder, crease, lower edge, wheel openings,
hood and deck centerline, windshield and roof, with the plan widths. Most curves were read off the
side photo through the perspective map fitted to the tape (within about 1 in on the side; 2-3 in
for the windshield and top, which lie inboard of the side). It is shape only, for judging a layout
by eye: clicks and grommet marks ignore it, and no length comes from it. The build prints any
point or part that stands more than 1/2 in outside it (the rear bumper face does, by design).

## Measure first

In this order; each group settles the most of the estimates:

1. The six reference rows (`ref-fs`, `ref-td`, `ref-mg`): without them no survey row can be placed.
2. Dash panel (`dash-bottom`, `dash-top`): splits the front compartment from the cabin; the RTMR,
   the 31S and the front pass-through hang on it.
3. Cabin floor corners (`cab-floor-front`, `cab-floor-rear`) and the rocker sills.
4. Engine compartment front wall (`bh-bottom`, `bh-top`): the engine harness bulkhead.
5. Front compartment (`fc-floor-front`, `fc-top-front`, `fc-top-rear`): battery and headlamps.
6. Engine compartment rear (`ec-rear-bottom`, `ec-top-rear`), then the parts (wheel housings,
   fuel tank, engine envelope).

Photos with a tape in frame help check the numbers; the numbers themselves go in `survey.csv`.

## Set up (once)

1. Car on a flat floor, not moved until the survey is done (wheels on the ground or on stands:
   either works, the reference points carry the body's own level).
2. Hang a plumb bob from the center of each front suspension attaching bolt (the `fs` points)
   and mark the floor; mark the midpoint between the two marks. Do the same from the two 3/4 in
   master gage holes in the motor compartment side rail to rocker braces (`mg`).
3. Snap a chalk line through the two midpoints: the centerline. Snap a second line through the
   `fs` marks, square to the centerline: x = 0.

## Each point

- **x**: along the centerline from the x = 0 line to where the point plumbs down. + rearward,
  - forward.
- **y**: square from the centerline. + passenger side, - driver side.
- **z**: height of the point above the floor.

Inches, as decimals or fractions (`12 3/8`). Leave a row blank until it is measured.

**Reference rows first** (`ref-fs`, `ref-td`, `ref-mg`, both sides): they tie the floor to the
factory datum and check your lines; the build prints how far each lands from the factory
geometry. A few millimeters is good.

**Mirror**: where the other side is the same, measure one side and put `yes` in `mirror`. A
side you measure always wins over a mirrored one.

**Parts** (`kind` = part): the box around the part, its center x y z and size dx (fore-aft),
dy (across), dz (height).

Add rows for anything else worth placing (bulkhead spots, the factory harness route, clips):
any id works; put it in `panels.yml` to make a surface of it.

## Build

```
examples/corvair/body/build.sh
```

writes the package to the app's vehicles folder (`~/.local/share/Twisted Builds/Harness Designer/vehicles/`),
where it replaces the built-in Corvair body: reopen the file in the app to see it. It lists
the estimates the survey replaced, any panel whose corners are off one flat plane, the
panels still waiting for points, and anything standing outside the skin.

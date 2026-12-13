# Corvair body survey

Builds the 1965 convertible body for the Vehicle tab from tape measurements on the car, on top of
the factory underbody points (Fisher Body 1967 underbody chart, all 1965-69 Corvair styles).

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
the panels still waiting for points.

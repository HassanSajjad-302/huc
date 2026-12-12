# Glowtide

Pilot a kite ray through the Kelp Gardens, Glass Caves and Midnight Rift.
Catch light, dodge spines and complete each guardian's song before you
run out of lives. A clean dive takes about two to three minutes.

![Glowtide running in a 96 by 28 terminal. The ray switches between cyan and amber to follow a trail of lights.](glowtide.webp)

## Play

From the HUC checkout on x86-64 Linux, use the
[release compiler](../../README.md#building-the-compiler).

```sh
export PATH="$PWD/build/release/src/driver:$PATH"
huc build examples/glowtide/glowtide.huc0 --out-dir build/glowtide -O2
build/glowtide/bin/glowtide
```

Use an interactive UTF-8 terminal with **80 × 24** cells or more.
**96 × 28** gives the guardians room. The playfield grows to 128 × 40
and centers itself in larger terminals. Shrinking below the minimum
pauses the dive. Enlarge the window and press **P** to resume.

On the title screen, use **Left / Right** to choose Drift (7 lives),
Arcade (5) or Tempest (3). Press **Enter** to dive or **V** to watch
the pilot play your route. **H** opens the field guide.

| Key | Action |
| --- | --- |
| W / S or Up / Down | Move one current per press |
| A / D or Left / Right | Set cyan / amber directly |
| Space | Switch between the two colors |
| X | Spend a full meter on a Bloom |
| P or Esc | Pause or resume |
| 1 / 2 / 3 | Take an upgrade between regions |
| R | Retry the same route from pause or results |
| M | Return to the title from pause, watch, upgrades or results |
| Q | Quit from any screen |

## Read the water

Watch the **dotted line** at the ray's nose. Only your lane and light at
the moment each beat crosses the line count. Move ahead of the next
beat. The ray's wings and tail are safe to overlap.

- Catch cyan `+` or amber `o` with the matching color. A miss breaks
  your chain. Every five consecutive catches raise the multiplier by one,
  up to ×5.
- A vertical veil covers all five lanes. Match its color in any lane.
  Crossing a veil with the wrong color or touching a pink `X` costs a life.
  A guardian can also mark a whole group of lanes with `!` before impact.
- A pearl `*` works in either color and scores four times as much as a light.
  Three pearls restore a life or award 250 points at full health.
- Nine catches charge a Bloom. Press **X** to take the next three beats
  automatically, even through hazards. These catches keep your chain and
  count toward the guardian's song. Save the Bloom for difficult turns.

Each region has 64 beats followed by a guardian. Collect 10, 13 and 16
lights respectively to wake The Chime, Veilwing and Old Lantern. Their
patterns repeat until you complete the song. Each of the first two
guardians offers three upgrades. Choose one to keep for the dive.
A win or loss shows your score, best chain, hits, Blooms and route number.

## Repeat a route

The title and results show session bests for each difficulty. Watch mode
is unranked. The game writes no save files. To replay a route in another
session, set its six-digit number and select the same difficulty.

```sh
GLOWTIDE_SEED=012345 build/glowtide/bin/glowtide
```

True color is the default. Set `GLOWTIDE_COLOR=256` for an indexed palette
or `NO_COLOR=1` for monochrome ASCII. Set `GLOWTIDE_COLOR=24` to request
true color explicitly in a shell that sets `NO_COLOR`.

## Read the source

Start with [the game loop](glowtide.huc0). Each frame polls for input,
steps a 30 Hz simulation and presents changed cells. The simulation counts
ticks until contact, so resizing a window changes distance on the screen
without changing reaction time.

| Module | What to look for |
| --- | --- |
| [chart](chart.huc0) | Eight-beat phrases, seeded choices, mirrored lanes and safe paths |
| [dive](dive.huc0) | Collision rules, guardian phases, upgrades and the watch-mode pilot |
| [controls](controls.huc0) | Incremental key decoding and screen transitions |
| [screen](screen.huc0) | Half-block pixels, a retained cell buffer and batched ANSI output |
| [ocean](ocean.huc0) and [creatures](creatures.huc0) | Parallax, light shafts, animated sprites and palettes |
| [field](field.huc0) and [menus](menus.huc0) | Playfield, status display, field guide and score screens |
| [terminal](terminal.huc0) | A non-relocatable session whose `drop` restores terminal settings |

The only embedded C block is in the terminal module. It handles POSIX
terminal I/O, timing, signals and system headers. The game needs only the
system C library at runtime.

## Check the game

With CTest and Python 3 available, run the following from the project root.

```sh
ctest --test-dir build/release -R '^glowtide$' --output-on-failure
```

[The replay](../../tests/glowtide/replay.huc0) checks controls and pickup
rules and plays 30 deterministic dives at both `-O0` and `-O2`. The
[visibility check](../../tests/glowtide/visibility.huc0) follows a light
through a fading halo, frame by frame. [The test driver](../../tests/glowtide/check.py)
also drives the game in a pseudo-terminal and checks that quitting and
interrupting restore the original settings.

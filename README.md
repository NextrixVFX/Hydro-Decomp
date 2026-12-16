# hydro-decomp
[![Listed on PlayPorted](https://playported.com/badge.svg)](https://playported.com/ports/1120-hydro-thunder-hurricane/)

A native recreation of **Hydro Thunder Hurricane** (the Windows / UWP release), rebuilt function by function
from the shipped binary - and checked against it.

**Status: playable, with sound.** It boots through the title sequence into retail's menus, and you can pick a
boat and a track and race to the finish against AI boats. In play it looks and now sounds very close to the
original: music, engines, impacts, voice-over, level ambience and reverb all play. It runs on Windows; Linux and
macOS builds are next. See [What runs today](#what-runs-today) and [Not there yet](#not-there-yet).

> **No game data is included, and none ever will be.** You need your own legally owned copy of the game.
> The executable, `Base.apf` and anything derived from their contents stay on your machine (see
> [Game data](#game-data)).

## How it is built

The rule the whole project follows: **recreate from the decompilation, 1:1.** Nothing is written from what a
feature "should" do, from key names, from the shape of the data or from convention. Where a path has not been
recreated yet it says so (it returns unknown / does nothing) rather than standing in for retail with a guess.
A visible difference from the original game is treated as missing coverage, not as a bug to patch around.

What makes "1:1" a measurement rather than a claim is the **differential oracle**: retail's own functions are
run under emulation (Unicorn), or natively for x87 code, on chosen inputs, and their outputs are captured as
*golden vectors*. `hydro.exe --selftest` then runs this repository's recreation on the same inputs and compares
every written word. Each new check is also **perturbed** on purpose - one constant changed, one rule broken -
with the number of failures predicted in writing first, so a check that cannot fail is caught.

## Progress

Measured, not estimated: see **[docs/INVENTORY.md](docs/INVENTORY.md)** (summary) and
[docs/inventory.csv](docs/inventory.csv) (one row per retail function, with its class, subsystem and status).

| retail functions | 8,638 |
|---|---:|
| **verified** - retail executed in an oracle case and recreated here | **3,698** |
| callee - executed inside a checked case, not recreated on its own (CRT / STL / engine helpers) | 760 |
| cited - recreated or referenced here, but no oracle case runs it yet | 631 |
| absent | 3,549 |

Those totals cover the whole binary, including the C++ runtime, platform code and dead code. The inventory also
splits functions by what a race actually reaches:

| tier | functions | verified | game + engine logic not verified yet |
|---|---:|---:|---:|
| race - what a race creates and runs | 4,905 | 2,772 | 1,763 |
| game - the rest of what is in scope, including the front end | 2,431 | 910 | 1,216 |

So the game can look finished while the count is well short of it. "Not verified" does not mean missing: code
can run in the game with no oracle case behind it yet (the *cited* row). `--selftest` currently passes 561 checks
and fails 7: four race / boat-load checks that cannot open the pack from the self-test build, and small
differences in `boat_load_sections`, `water_material` and `gfx_post`. These are open.

Most verified, by share of code: particles (86%), boat (82%), AI (76%), input (70%) and water (68%). Least
verified: network (6%), audio (22%) and save / settings (23%).

### What runs today

- **Front end:** the title sequence, retail's menus and screens, boat and track selection with the dock boat and
  track posters, loading screens, settings, key remapping, credits, the awards panel and the pause menu.
- **Racing:** Race, Time Trial, Slalom, Ghost and Championship modes, with AI opponents, checkpoints, laps, timing,
  results, boost, ramps and pickups, hidden packages, nuisance boats, the race HUD and the minimap.
- **Boats:** handling and fluid / buoyancy physics, skinned and animated hulls, the race camera, damage,
  destruction and respawn.
- **World:** levels load through retail's entity model, with event graphs, triggers, keyframed and attached props,
  breakables, mines and explosions, foliage, and dynamic lights.
- **Rendering:** retail's own shaders through retail's sort and frame composer, including the water, sky and
  reflections, particles and coronas.
- **Audio:** retail's FMOD Designer projects played by our own runtime, recreated from the shipped FMOD Ex /
  Event DLLs rather than linking them: the event system (layers, parameters, envelopes, playlists, categories,
  callbacks), 3D rolloff and panning, the DSP effects, the level reverb zones, the IMA ADPCM sound banks and the
  CELT music streams. The game's calls into it (music cues, ducking, engines, hull and impact sounds, voice-over,
  level emitters, nuisance boats) are recreated as the rest of the game is. Output goes through
  [miniaudio](https://miniaud.io/), the only part that talks to the device.
- **Saves:** profile, records, ghosts and hidden packages, in a local file that matches retail's byte for byte.

A few things here are ours, not retail's, and each is off or at retail's behaviour by default unless noted: extra
video settings (frame rate limit, VSync, FOV, camera shake, zoom out), a resizable window with borderless
fullscreen (Alt+Enter or F11, or `--fullscreen`), and a Benchmark button
on the Main Menu (it replaces retail's two store buttons) that runs AI boats through every level and logs the
frame rate.

**Widescreen and ultrawide** work as retail's own code does: the camera keeps its vertical field of view and
widens horizontally (Hor+), and the HUD and menus are anchored to the screen edges, so 21:9 and wider show more
of the scene with nothing stretched.

### Not there yet

The [inventory](docs/INVENTORY.md) is the full scope; this is what you would notice:

- **Audio details.** FMOD's surround fold-down is not recreated yet (some wind layers play louder than the
  original's stereo mix), nor doppler; voices are stolen oldest-first instead of quietest-first; emitters attached
  to a moving animated parent do not follow it yet.
- **Online.** Leaderboards, online ghosts, online play and achievements. These are platform services, so they
  will be remade for this project rather than recreated 1:1. Saves are local only.
- **Windows only.** Linux and macOS are next. The game code keeps Win32 out of the workspace, and audio already
  goes through miniaudio; the renderer needs a backend beside the Direct3D 11 one.
- **Rendering details:** a few visual differences remain, such as lens water, which is not on screen yet.
- **Unfinished checks.** Some of what runs is not yet covered by an oracle case, as the table above shows.

## Repository layout

| path | what |
|---|---|
| `engine/` | the engine library: platform, renderer, scene, assets (VUJB reader, pack), physics (Bullet 2.79 as retail ships it), utility; `engine/workspace/utility/*` holds the engine-side oracle checks |
| `hydro/` | the game: world loader, water, boat, particles, event graph, game loop; `hydro/workspace/utility/*` holds the game-side checks; `main.cxx` |
| `engine/impl/bullet`, `engine/impl/inflate` | vendored third-party code (Bullet, zlib licence; puff) |
| `third_party/` | miniaudio (audio device output) and CELT 0.11 (the music streams' codec, the version FMOD shipped) |
| `reference/` | earlier code kept for reference only - NOT compiled (it was written from inference and culled) |
| `docs/` | the function inventory |
| `hydro.slnx` | the solution |

Style: a unity build per project (`entry.cxx` / `main.cxx`), header-only `.hxx` modules with one-word file names,
no file over ~3k lines.

## Building

Requirements: Windows 10/11 x64, Visual Studio 2022 or newer with the C++ desktop workload (MSBuild, MASM
for `engine/x87.asm`).

```
MSBuild hydro.slnx /p:Configuration=Release /p:Platform=x64
```

The output is `build/hydro/Release/hydro.exe`: the game, with no test data in it.

The self-test is a separate build, because the oracle's golden vectors compile to tens of megabytes of
constants that the game has no use for:

```
MSBuild hydro.slnx /p:Configuration=Release /p:Platform=x64 /p:HydroSelftest=true
```

builds `build/hydro-selftest/Release/hydro.exe`, which carries the golden vectors and runs `--selftest`.
Without the golden data (below) it still builds; `--selftest` then reports that it has nothing to check
against.

## Game data

`hydro.exe` looks for your install, walking up from its own folder (up to 8 levels). At each level `Base.apf`
wins over `HydroThunderUWP\Base.apf`, so a copy beside the exe is used first. The simplest layout:

```
<any folder>\
    HydroThunderUWP\     <- your game install: HydroThunder.exe, Base.apf, ...
    hydro-decomp\        <- this repository
    hydro-tools\         <- the research / oracle tools (not in this repository)
```

## Running

```
hydro.exe                                   # the game: title sequence, then the menus
hydro.exe --menu                            # skip the title sequence, straight to the menus
hydro.exe --race Hydroelectric --mode Race --boat Vector --skin VectorSkin01
                                            # straight into a race (--course picks the course)
hydro.exe --race Tropical --mode Race --boat Vector --skin VectorSkin01 --autopilot
                                            # Monster Island, driven by the AI
hydro.exe --race Hydroelectric              # the level with no race (a race needs --boat)
hydro.exe --bench --still 200,400,800 --frames 820 --fixed-step 0.016666667 --race Hydroelectric --out <dir>
                                            # deterministic stills (the regression gate)
hydro.exe --selftest                        # every oracle check; exit 0 = all pass (the -selftest build)
hydro.exe --verbose                         # extra diagnostics
hydro.exe --no-audio                        # no audio device (the audio runtime still runs)
```

Every run writes `hydro.log` beside `hydro.exe`, however it is started; it can be read while the game runs.

Other switches: `--fullscreen`, `--unlock-all`, `--save-dir`, `--window-size`, `--frame-limit`, `--vsync`, `--fov`, `--language`,
`--freecam`, `--no-pfx`, `--no-rig`, `--autopilot`, `--input-script`, `--draw-stats`, `--spike-log`.

## The tools (kept outside this repository)

The reverse-engineering and verification tooling lives in a sibling folder, `hydro-tools/`, because it works
directly on the retail binary and the oracle's data embeds asset bytes:

| folder | what |
|---|---|
| `oracle/` | the differential oracle (`oracle.py`, Unicorn), its harness, the native x87 runner, `golden.py` (writes the golden headers the self-test compiles) and their data |
| `codegen/` | instruction-for-instruction translators from the retail listing to C (`asm2c.py`, `sse2c.py`) and `regen.py`, which regenerates every generated block in `hydro/workspace/core/boat/` (`regen.py --check` is a gate) |
| `census/` | data-driven censuses over the binary and the pack, including `inventory.py` (writes `docs/`) |
| `ida/` | IDA headless scripts and small binary-analysis helpers (callers, vtable owners, string references) |
| `audit/` | `constaudit.py` - every unit-conversion constant against retail's bits |
| `build/` | `cycle.ps1` (oracle -> golden -> build -> self-test) and `gates.ps1` (every gate) |

The projects find the generated golden headers through the MSBuild property `HydroGoldenDir` (default:
`..\hydro-tools\oracle\generated\`).

### The gates, after every change

Build exit 0 with a fresh exe; the bench and race stills' MD5s unchanged (or the change explained and the new
MD5s recorded); `--selftest` all pass; `constaudit` 0 differing; `regen.py --check` clean.

## Legal

This repository contains no files from the game: no executable, no asset pack, no extracted or derived asset
data. The recreation is written by hand (and by the translators in `hydro-tools/codegen`) from analysis of the
author's own legally owned copy, and you need your own copy to run it. Hydro Thunder Hurricane and its assets
belong to their respective owners.

## Acknowledgements

- **[VuDumper](https://github.com/NextrixVFX/VuDumper)** - the RTTI / SDK dumper for the Vu engine this
  game is built on. Its dump of the retail binary - 1,248 classes with their inheritance, vtable and
  type-descriptor addresses, named engine globals, and each property's loader address - is the map the
  reverse engineering starts from: it says which class a function belongs to and where to look before a
  single function is decompiled, and it is one of the two sources of the generated property schema
  (`engine/workspace/core/entity/schema.hxx`).
- **[Unicorn](https://github.com/unicorn-engine/unicorn)** - the CPU emulator the differential oracle runs on.
  Every "verified" in this project means retail's own machine code was executed under Unicorn on chosen inputs
  and this repository's recreation reproduced its output exactly; without it the claim "1:1" would rest on
  reading code rather than on measuring it.
- **[Bullet Physics](https://github.com/bulletphysics/bullet3)** (zlib licence) - the physics library the
  retail game ships statically linked, at version 2.79. The 2.82 source is vendored in `engine/impl/bullet` as
  reference only - it is not compiled: the physics this project runs is recreated function by function from retail's own
  build of it (collision, broadphase, the constraint solver, integration), which is the largest verified
  subsystem so far.

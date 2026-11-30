# Draconix

A dragon boss that sleeps until players come near, fights with a bite, fire and a leap, and goes back to sleep when left
alone. It lives in a den under the ground, and it may leave an egg that hatches into your own dragon.

## Features

- **Dragon dens:** some dungeons of level 50 or higher, in normal, snow, desert and lava lands, are dens, with a way
  down into a cave full of gold; the dungeon's quest is to slay the dragon inside.
- **Boss fight:** the red dragon bites, breathes fire and leaps; a well-timed dodge roll avoids the bite and the leap's
  impact.
- **Black dragon:** one den in ten holds a stronger black dragon whose landings leave burning circles; it wakes only
  for three players or more.
- **Music and health bar:** the fight has its own music, and a health bar if BossBar is installed.
- **Dragon eggs:** a slain dragon sometimes drops an egg; use it to set it down, then hit it five times to hatch it.
- **Dragon pet:** the hatched dragon follows you, swims, flies after you when you climb, and fights at your side.
- **Growth:** the pet grows as it levels, from the size of a dog to a large mount, and breathes fire from level 30.
- **Riding:** from level 50, with the Pet Riding skill, you can ride it; press R to get off.
- **Flying:** while riding, press Space to take off and climb and Shift to descend; flight uses your stamina.

## Options

| Option | Default | What it does |
|---|---|---|
| `dev_commands` | `false` | Turns on extra test commands, such as one that spawns a dragon |

Set it with `config draconix dev_commands true` in the console (the `` ` `` key); a server needs it in its own
`kyubu/config/draconix.toml`.

## Multiplayer

Client + Server

## Requirements

- [Kyubu](https://github.com/kyubumods/kyubu) 1.1.0 or newer
- EMTweaks (required)
- BossBar (optional: the dragon's health bar)

## Getting it

Players install it in the game: choose **Mods** on the title menu (ModManager, which the Kyubu installer adds)
and pick it from the catalog.

## Building

This repository builds against a checkout of the Kyubu repository, with the toolchain Kyubu's
`docs/building.md` describes (MinGW-w64 i686 or MSVC Win32):

```bash
cmake -S <kyubu checkout> -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DKYUBU_MODS=<this folder>
cmake --build build --target draconix
```

The built mod is in `build/gameplay-mods/draconix/`, ready to copy into the game's `mods/`.

With `-DKYUBU_BUILD_TESTS=ON` the target `draconix_tests` builds its unit tests (`ctest --test-dir build -R draconix`).

It also needs checkouts of the EMTweaks and BossBar repositories beside this one (or `-DEMTWEAKS_DIR=<folder>`
and `-DBOSSBAR_DIR=<folder>`).

## Licence

MIT, in [LICENSE](LICENSE).

# Teen Titans for 3DS

> **Version 1.0.** MercuryUwU tried the game shortly before this release. Every mission, the tutorial and the boss fights were started in a PC test build, and parts were played in a 3DS emulator at close to 60 fps. **Not tested:** the whole story from start to end and every room.

The Game Boy Advance game, with its code recompiled to run directly on the New 3DS and New 2DS XL. It is not an emulator.

![cover](images/cover.png)

![screens](images/screens.png)

*Pictures from test saves in a 3DS emulator.*

## Support

Donations are very much appreciated, but never required: ☕ [ko-fi.com/mercuryuwu](https://ko-fi.com/mercuryuwu)

## Download

- [Download 1.0 (.zip)](downloads/TeenTitans-3DS-v1.0.zip): `.cia` for FBI and `.3dsx` for the Homebrew Launcher.
  SHA-256 `3a15e0b0e42d7aa3aed9861547491c13af74a822d13eaa835bbfff7993cafbbf`

**No ROM is included.** You need your own copy: Teen Titans (USA) (En,Fr), 8 MB, SHA-1 `94bf3fc459321450ff2b1e75a0b98efacffd2d0b`.

## Install

Your New 3DS, New 3DS XL or New 2DS XL needs custom firmware (Luma3DS).
1. Unzip the download.
2. Put your ROM (`.gba`, any file name) in `/3ds/TeenTitans/` on the SD card.
3. Install `TeenTitans.cia` with FBI, or start `TeenTitans.3dsx` from the Homebrew Launcher.

## Bottom screen

- **Map:** the level drawn from its walls, with the name of the place at the top ("Titans Tower", "Sewers", "City" ...). The room you are in is bright, rooms you have been in are lighter than the others, and the white dot is you. No hints. Tap the map to see more of it.
- **Save:** quick save and load, 3 slots, and screen size (Original, Full height, Full).

The game's own saves are kept in `/3ds/TeenTitans/TeenTitans.sav`. Quick saves are separate.

## Controls

| 3DS | Game |
|---|---|
| D-Pad or Circle Pad | Move |
| A / X | A |
| B / Y | B |
| L / ZL, R / ZR | L, R |
| START / SELECT | START / SELECT |

## Known limits

- The map shows walls and floors, not doors, items or enemies.
- No link cable.

## Report a bug

Open a [bug report](../../issues/new?template=bug_report.yml) with your 3DS model, the app version, `/3ds/TeenTitans/log.txt` and a photo of the screen.

## Build it yourself

See [source/BUILD.txt](source/BUILD.txt). It needs your own ROM. Code and data made from the ROM are not in this repository's source.

## More 3DS ports

- [Beetle Adventure Racing! (N64)](https://github.com/MercuryUwU/beetle-adventure-racing-3ds)
- [Ogre Battle 64: Person of Lordly Caliber (N64)](https://github.com/MercuryUwU/ogre-battle-64-3ds)
- [Quest 64 (N64)](https://github.com/MercuryUwU/quest-64-3ds)
- [Blast Corps (N64)](https://github.com/MercuryUwU/blast-corps-3ds)
- [Hybrid Heaven (N64)](https://github.com/MercuryUwU/hybrid-heaven-3ds)
- [007 The World Is Not Enough (N64)](https://github.com/MercuryUwU/007-the-world-is-not-enough-3ds)
- [GoldenEye 007 (N64)](https://github.com/MercuryUwU/goldeneye-007-3ds)
- [1080 Snowboarding (N64)](https://github.com/MercuryUwU/1080-snowboarding-3ds)
- [Harvest Moon 64 (N64)](https://github.com/MercuryUwU/harvest-moon-64-3ds)
- [40 Winks (N64)](https://github.com/MercuryUwU/40-winks-3ds)
- [AeroGauge (N64)](https://github.com/MercuryUwU/aerogauge-3ds)
- [The New Tetris (N64)](https://github.com/MercuryUwU/the-new-tetris-3ds)
- [Super Robot Taisen 64 (N64)](https://github.com/MercuryUwU/super-robot-taisen-64-3ds)
- **Teen Titans (GBA)** ⬅ this repo
- [Teen Titans 2 (GBA)](https://github.com/MercuryUwU/teen-titans-2-3ds)
- [Final Fantasy (NES)](https://github.com/MercuryUwU/final-fantasy-3ds)
- [Final Fantasy II (SNES)](https://github.com/MercuryUwU/final-fantasy-2-3ds)
- [Final Fantasy III (SNES)](https://github.com/MercuryUwU/final-fantasy-3-3ds)
- [Final Fantasy V (SNES)](https://github.com/MercuryUwU/final-fantasy-5-3ds)
- [Lufia & the Fortress of Doom (SNES)](https://github.com/MercuryUwU/lufia-fortress-of-doom-3ds)
- [Lufia II (SNES)](https://github.com/MercuryUwU/lufia-2-3ds)
- [Super Mario RPG (SNES)](https://github.com/MercuryUwU/super-mario-rpg-3ds)
- [Lunar: The Silver Star (Sega CD)](https://github.com/MercuryUwU/lunar-the-silver-star-3ds)
- [Lunar: Eternal Blue (Sega CD)](https://github.com/MercuryUwU/lunar-eternal-blue-3ds)
- [Dungeon Explorer (Sega CD)](https://github.com/MercuryUwU/dungeon-explorer-3ds)
- [Chase H.Q. II (Genesis)](https://github.com/MercuryUwU/chase-hq-2-3ds)
- [Sonic The Hedgehog (Genesis)](https://github.com/MercuryUwU/sonic-the-hedgehog-3ds)
- [Sonic The Hedgehog 2 (Genesis)](https://github.com/MercuryUwU/sonic-the-hedgehog-2-3ds)
- [Digimon Rumble Arena (PS1)](https://github.com/MercuryUwU/digimon-rumble-arena-3ds)

## Credits and licenses

- 3DS port and testing: [MercuryUwU](https://github.com/MercuryUwU)
- OpenDSP (BSD-2), [devkitPro](https://github.com/devkitPro), libctru, citro3d and citro2d
- Bottom-screen font: DejaVu Sans (Bitstream Vera license)
- Cover, icon and banner: the game's own cover and logo, which belong to their owners

License: MIT (see LICENSE). Other licenses are in [licenses](licenses).

Teen Titans is a trademark of its owners. This is a free fan project, not made, approved or supported by the game's publishers. Please don't ask for ROMs or share them.

# Astro Arcade

**A multi-system decomp front end for the Nintendo Wii.** 60fps, no framedrops, no emulation. 
The goal of this project is to bring an accurate arcade experience at home since Wii's are cheap and plentiful.
Games are statically recompiled using available decomps and recomps to the Wii's native
PowerPC code. The Astro Arcade frontend helps you list, configure and launch your recompiled games.
As of today it runs Capcom CP System I and II games; more arcade ports are planned. 

This is a personal project, built on [tmcleroy/cps2recomp](https://github.com/tmcleroy/cps2recomp) (GPL-3.0). The
original project's readme is kept as [README.upstream.md](README.upstream.md).
It also grew out of my own Marvel vs. Capcom 2 Wii port, [astro-plane/MVC2-Naomi-WiiPort-Project](https://github.com/astro-plane/MVC2-Naomi-WiiPort-Project)

**No ROMs or game data are included, and none ever should be.** You supply your own legally obtained ROM sets.

100% vibecoded on my end

## Features

- Native recompiled games, no emulation loop, zero frame skipping
- Video: 240p (CRT), 480i or 480p; smooth or sharp pixels; GPU (GX)
- Per-game settings in the front end: DIP presets, named options, and cheats (from the RetroArch FBNeo cheat files)
- Per-game screen rotation (normal, rotate right, rotate left) for vertical games
- Arcade menu (NVRAM / service menu) for any game, booted from the front end
- Manage controller order for up to four players to help you manage who's P1,P2,P3,P4 instead of fighting over who's player one!!!!
- Compatible with a variety of game pads (GameCube, Classic Controllers, 8bitdo M30 USB, Wiimotes, Astro City Mini pad, and more to come 
- Menu music and UI sounds, each switchable in Settings (the audio files are not in this repository, see below)
- Homebrew Channel app with icon and description (AMAZING)
- Ability to add custom game art on the frontend

## Compatible games

| Game | Board | Year | Genre | ROM set (MAME name) |
|---|---|---|---|---|
| Alien vs. Predator | CPS-2 | 1994 | Beat-'em-up | `avspu` |
| Cadillacs and Dinosaurs | CPS-1 | 1993 | Beat-'em-up | `dino` |
| Cyberbots: Fullmetal Madness | CPS-2 | 1995 | Fighting | `cybots` |
| Darkstalkers | CPS-2 | 1994 | Fighting | `dstlk` |
| Dimahoo | CPS-2 | 2000 | Shoot-'em-up | `dimahoou` |
| Final Fight | CPS-1 | 1989 | Beat-'em-up | `ffight` |
| Ghouls n Ghosts | CPS-1 | 1988 | Action | `ghouls` |
| Giga Wing | CPS-2 | 1999 | Shoot-'em-up | `gigawing` |
| Hyper Street Fighter II | CPS-2 | 2004 | Fighting | `hsf2` |
| Marvel Super Heroes | CPS-2 | 1995 | Fighting | `msh` |
| Marvel Super Heroes vs. Street Fighter | CPS-2 | 1997 | Fighting | `mshvsf` |
| Marvel vs. Capcom | CPS-2 | 1998 | Fighting | `mvsc` |
| Marvel vs. Capcom (Asia) | CPS-2 | 1998 | Fighting | `mvsca` |
| Marvel vs. Capcom (US) | CPS-2 | 1998 | Fighting | `mvscu` |
| Night Warriors | CPS-2 | 1995 | Fighting | `nwarr` |
| Progear | CPS-2 | 2001 | Shoot-'em-up | `progearu` |
| Street Fighter Alpha | CPS-2 | 1995 | Fighting | `sfa` |
| Street Fighter Alpha 2 | CPS-2 | 1996 | Fighting | `sfa2u` |
| Street Fighter Alpha 3 | CPS-2 | 1998 | Fighting | `sfa3u` |
| Street Fighter II Champion Edition | CPS-1 | 1992 | Fighting | `sf2ce` |
| Street Fighter II Hyper Fighting | CPS-1 | 1992 | Fighting | `sf2hf` |
| Street Fighter II Hyper Fighting CSL Edition | CPS-1 | 1992 | Fighting | `sf2hf_csl` |
| Street Fighter II Hyper Fighting CSL Remix Edition | CPS-1 | 1992 | Fighting | `sf2hf_cslr` |
| Street Fighter II The World Warrior | CPS-1 | 1991 | Fighting | `sf2` |
| Street Fighter Zero 2 Alpha | CPS-2 | 1996 | Fighting | `sfz2al` |
| Super Gem Fighter Mini Mix | CPS-2 | 1997 | Fighting | `sgemf` |
| Super Puzzle Fighter II Turbo | CPS-2 | 1996 | Puzzle | `spf2t` |
| Super Street Fighter II | CPS-2 | 1993 | Fighting | `ssf2` |
| Super Street Fighter II Turbo | CPS-2 | 1994 | Fighting | `ssf2xjr1` |
| The Punisher | CPS-1 | 1993 | Beat-'em-up | `punisheru` |
| Vampire Hunter 2 | CPS-2 | 1997 | Fighting | `vhunt2` |
| Vampire Savior | CPS-2 | 1997 | Fighting | `vsavj` |
| Vampire Savior 2 | CPS-2 | 1997 | Fighting | `vsav2` |
| Vampire Savior Definitive | CPS-2 | 1997 | Fighting | `vsavj` |
| X-Men vs. Street Fighter | CPS-2 | 1996 | Fighting | `xmvsf` |
| X-Men: Children of the Atom | CPS-2 | 1994 | Fighting | `xmcota` |

The sets whose names end in a region letter (for example `sfa2u`, `progearu`) are the USA releases the port was made from.
Games are listed here when the repository has configuration for them. Which ones run well on a Wii depends on the
game, so treat this as "builds and boots", not a compatibility guarantee.

## Patched games (EX, MAX, Arrange)

Besides the stock sets, the repository has configuration for fan patches from **[Arcade Patches](https://arcadepatches.com)**
([changelog](https://arcadepatches.com/changelog/)). **None of their files are in this repository and none ever should
be.** Each patch ships as a *kit*: a small builder (Python) that rebuilds the finished set on your computer from ROMs and
discs you already own, checking every file against the expected checksums, so a wrong or missing input stops the build with
a message naming it. Download the kit from arcadepatches.com, run it, and use the set it writes.

| Game (`GAME=`) | Patch version used | Arcade ROM sets the kit needs | Discs the kit needs |
|---|---|---|---|
| Darkstalkers EX (`dstlkex`) | rc1 | `vampj` | none |
| Street Fighter Alpha EX (`sfaex`) | rc5 | `sfzj` | none |
| Street Fighter Alpha 2 EX (`sfa2ex`) | rc6 | `sfz2al` | PS2 Street Fighter Alpha Anthology (USA) |
| Street Fighter Alpha 3 MAX (`sfa3max`) | rc2 | the Street Fighter Alpha 3 Upper kit's sets, plus `sfz3ugd.zip` | PS2 Alpha Anthology (USA) and Zero Fighter's Generation (Japan), NAOMI GD-ROM CHD of Zero 3 Upper, and the PSP disc of the game you build |
| Super Street Fighter II EX (`ssf2ex`) | rc15 | `ssf2xj` | none |
| Marvel Super Heroes EX (`mshex`) | rc2 | `mshj` | none |
| Marvel Super Heroes vs. Street Fighter EX (`mshvsfex`) | rc7 | `mshvsfj` | none |
| X-Men vs. Street Fighter EX (`xmvsfex`) | rc2 | `xmvsfj` | none |
| Cyberbots EX (`cybotsex`) | see the kit | `cybotsj` | Saturn and PlayStation discs, as the kit says |
| Final Fight EX (`ffex`) | see the kit | Final Fight arcade ROMs | Final Fight CD |
| Night Warriors 2 Arrange (`nw2arr`) | rc6 | `vhunt2`, `vsav2`, `vsavj` | PS2 Vampire: Darkstalkers Collection (Japan) |
| Vampire Savior Arrange (`vsav_arrange`) | rc7 | `vsavj`, `vsav2` | PS2 Vampire: Darkstalkers Collection (Japan) |
| Darkstalkers Chronicle EX (`dstlkcex`) | rc1 | `vsav2`, `vsavj`, `vsav`, `vhunt2`, `vhuntj`, `vampj`, `qsound` | PS2 Vampire: Darkstalkers Collection (Japan) and PSP Vampire Chronicle: The Chaos Tower (Japan) (En,Ja) |

This table is a summary; each kit's own readme is the authority on exactly which sets and discs it wants. Region and
revision matter: the kit finds every ROM by its contents, so use the real MAME sets (for example Vampire Savior `vsav` is
the 970519 set, not the Phoenix Edition `vsavd`), and a differing set is reported by name. Patch versions above are the
ones the configuration was made for; a newer release candidate can change the files, so after updating a kit rebuild the
set **and the game's translated code** (see below).

### Building a patched game

1. Run the kit: `python3 apply.py --rompath ROMS --out-dir OUTPUT` plus the disc arguments its readme lists. The output
   folder holds `hbmame/`, `fbneo/` and `mister/` versions of the set.
2. Put the set where the build expects it: `rom/<GAME>/` (a folder, or the set's zip). For most plain CPS-2 patches
   the kit's zip is used as it is. CPS+ sets (SFA3 MAX, the Arrange games, Cyberbots EX, Chronicle EX) keep the added
   program, graphics and sample files in a `plus/` part of the set, as `games/<GAME>/game.cfg` lists; the build tells you
   which file is missing or has a different checksum.
3. `make GAME=<id>` (see [docs/BUILDING.md](docs/BUILDING.md)), then for the Wii `GAME=<id> bash wii/build.sh`.
4. Copy the set's zip to `sd:/cps2/rom/` and the game's `.dol` to `sd:/cps2/games/<id>.dol`. Games with a CD music pack
   (Vampire Savior Arrange, Chronicle EX) also need the pack, for example `vampire_ex.cpk` from the kit's `mister` folder,
   at `sd:/cps2/vampire_ex.cpk`.

**Rebuilding after a patch update.** `make` only translates a game's code if `work/<id>/program.bin` is missing, so a
new ROM zip with an old `program.bin` builds a game that runs stale code (symptoms: corrupted life bars, wrong text).
Whenever a kit is updated, move `work/<id>/program.bin*` and `work/<id>/gen` aside before `make GAME=<id>`. To list
games whose zip is newer than their program:

```sh
for z in rom/*/*.zip; do g=$(basename $(dirname $z)); p=work/$g/program.bin; [ -f "$p" ] && [ "$z" -nt "$p" ] && echo "STALE: $g"; done
```

Delete the old `<set>.gfxbase`, `.gfxext`, `.sndext` and `.warm` cache files from `sd:/cps2/rom/` when you replace a zip;
the Wii rebuilds them on the next launch (the first run hitches while it does).

## Playing the patched games on PC and Mac

There are two ways.

**1. Natively, with this project's desktop build (recommended).** The same recompiled game that runs on the Wii runs on
macOS and Linux (Windows through WSL2 or a Linux machine):

```sh
make GAME=sfa3max run          # builds if needed, then plays windowed
```

Install the toolchain from [docs/BUILDING.md](docs/BUILDING.md) (on macOS: Command Line Tools, then
`brew install cmake ninja sdl3 python`; SDL 3.4.16 or later), put the kit's set in `rom/<GAME>/`, and run the command with
the game's id from the tables above. `make GAME=<id> explore` (about ten minutes) improves coverage of the game's code.
`make collection` builds the front end with every game you have built beside it.

**2. In an emulator, with the kit's own output.** Every kit writes sets for HBMAME and FBNeo:

- *HBMAME* (Windows, macOS, Linux): copy the kit's `hbmame/<set>.zip` and `qsound.zip` (and the parent sets the kit names)
  into HBMAME's `roms` folder and run `hbmame <set>`.
- *FBNeo* (standalone on Windows, or the FBNeo core in RetroArch on macOS and Linux): use a build that includes the patch's
  set names, and the kit's `fbneo/<set>.zip`.
- *MiSTer*: copy the contents of the kit's `mister/` folder to the root of the SD card; the CPS+ games need its CPS+ core
  and 128 MB SDRAM.

Stock MAME does not run these sets. CPS+ sets (the MAX, Arrange and Chronicle ones) need HBMAME, a recent FBNeo or the
MiSTer core.

## What you need

- A Wii with the Homebrew Channel, and an SD or SDHC card (FAT32)
- [devkitPro](https://devkitpro.org/wiki/Getting_Started) with the `wii-dev` group (devkitPPC and libogc), plus `ppc-zlib`
  (`dkp-pacman -S ppc-zlib`)
- Python 3 and `make`
- A desktop build toolchain for the first step below (see [docs/BUILDING.md](docs/BUILDING.md))
- Your own ROM sets, named as MAME names them (the table above), as `.zip` or `.7z`

## Building

The recompiler learns each game's program by running it once on a desktop. That step writes
`work/<game>/program.bin` (and `.data`, `.z80`), which the Wii build translates to C++.

1. **Make the program files, once per game, on your computer.** Follow [docs/BUILDING.md](docs/BUILDING.md) with your ROM
   present, for example `make GAME=sf2ce`. Check that `work/sf2ce/program.bin` exists afterwards.
2. **Set up devkitPro** and export `DEVKITPRO` and `DEVKITPPC` (the devkitPro installer prints the lines to use):

   ```sh
   export DEVKITPRO=/opt/devkitpro
   export DEVKITPPC=$DEVKITPRO/devkitPPC
   ```

3. **Build the front end** (Homebrew Channel app). Plug the SD card in first and it is copied for you:

   ```sh
   wii/build.sh
   ```

   Output is `~/cps2-wii/wii-sd/apps/cps2/` (`boot.dol`, `icon.png`, `meta.xml`), and the same on the card when it is
   mounted as `/Volumes/WII SD`.

4. **Build games** (translate and compile each one; this takes a while):

   ```sh
   OPT=-Os bash wii/build_games.sh sf2ce hsf2 sfa3
   ```

   Pass any game ids from `games/`. Each one is written to `cps2/games/<id>.dol` on the card. To rebuild one game
   without translating again: `GAME=sf2ce wii/build.sh`.

5. **Install your ROMs** onto the card:

   ```sh
   bash wii/install_roms.sh ~/Downloads/roms
   ```

   Only sets that a game here uses are unpacked, into `sd:/cps2/rom/<set>/`.

6. Put the card in the Wii and start **Astro Arcade** from the Homebrew Channel.

### SD card layout

```
sd:/apps/cps2/            boot.dol, icon.png, meta.xml   (the Homebrew Channel app)
sd:/cps2/games/<id>.dol   the recompiled games
sd:/cps2/rom/<set>/       your ROM sets
sd:/cps2/                 settings the front end writes: cps2.cfg, launcher.cfg, <set>.dip, .rot, .eep, .cheats, players.cfg
```

## Compatible controllers

| Controller | How it connects | Status |
|---|---|---|
| Wii Remote (sideways), Classic Controller | Wii Bluetooth | Works |
| GameCube controller | GameCube port | Works |
| Astro City Mini pad (USB 0CA3:0027) | USB | Works, in the front end and in games |
| 8BitDo M30 (wired, USB-C, Switch mode) | USB (057E:2009) | Works |
| HORI pad (Switch 2 mode, 0F0D:0202) | USB | Works |
| PlayStation 1/2 to USB adapter ("Twin USB Joystick", 0810:0001) | USB | Works, port 1 |
| 8BitDo Pro 2, 8BitDo Ultimate C | USB | Found by the Wii, but sends no data (not working) |
| Mayflash Magic-NS (20D6:A710) | USB | Not working |
| Xbox One / Series pads (045E:0B12, 02EA, 02FF) | USB | Not working |
| HORI Pokken pad (0F0D:0092) | USB | Not working |
| Switch Pro Controllers (057E:2009) | USB | Supported in code, untested |
| HORI pad in PC mode (0F0D:01E0), Xbox 360-style pads (045E:028E) | USB | Supported in code, untested |

Notes for USB pads on the Wii. Plug the pad in before booting into Astro Arcade from the Homebrew Channel, only one USB pad can be used at a time. 
I'm still working out how my frontend manages the controller hierarchy. If you're using a USB pad and want to be P1 be sure to configure the order in the frontend controller settings before starting a game with a friend who's also P1 on the Wiimote.

## Controls

| | GameCube | Classic Controller | Wiimote |
|---|---|---|---|
| Move / menus | stick, D-pad | D-pad | D-pad |
| Select / start game | A / Start | A / Plus | A |
| Back | B | B | B |
| Switch tabs | L / R | ZL / ZR | Plus |
| Favourite | Y | Y | |
| Settings | Z | Minus | Minus |
| Return to frontend | | Home | Home|

The settings menu has video, scaling and renderer options, per-game settings, rotation, the arcade menu, Controller
Order, and the music and UI sound switches.

## Menu music and sounds (optional, not included)

The front end plays `sd:/cps2/theme.pcm` as menu music if that file exists, and uses `wii/launcher/sfx.h` for UI
sounds if that file exists. Neither is in this repository. Without them the front end builds and runs silently.

- **Music:** 32 kHz, 16-bit, stereo, big-endian raw PCM, for example
  `ffmpeg -i song.mp3 -ac 2 -ar 32000 -f s16be theme.pcm`, copied to `sd:/cps2/theme.pcm` (or placed at
  `wii/launcher/theme.pcm` so `wii/build.sh` copies it).
- **UI sounds:** a header defining `kSfxD[10]` and `kSfxN[10]` (pointers and byte sizes of ten 48 kHz mono 16-bit
  big-endian, 32-byte-aligned clips). Order: navigate, accept, cancel, L/R, not installed, controller assigned,
  settings open, settings close, game select, favourite.

## Notes

- Cheat addresses come from RetroArch FBNeo cheat files and assume the 68000 work RAM layout; if a cheat does the wrong
  thing, add `cheatswap = 0` to `sd:/cps2/cps2.cfg`.
- CPS-2 games keep their settings in the board's EEPROM, so their options are changed in the arcade menu rather than
  with DIP presets.
- Online play from the upstream project is not part of the Wii build.
- per controller and per game button mapping will be added later
- if you have an arcade stick create an issue with the type of stick you have and the logs in the `sd:/cps2/` folder
- I'm going to look into an Xbox 360 build once I feel this project is feature complete

## License and credits

GPL-3.0, like the project it is built on. See [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

- **Astro Arcade** (the Wii front end, Wii ports and this configuration): Rob (Astro-Plane).
- **Arcade Patches** ([arcadepatches.com](https://arcadepatches.com)): the EX, MAX, Arrange and Chronicle patches and their
  kits. The Street Fighter Alpha 3 MAX kit is by Steve Gordon. These are their work; this project only adds configuration
  to run the sets the kits build.
- **mGBA** ([mgba.io](https://mgba.io), by endrift and contributors, MPL 2.0): the Game Boy Advance emulator the front end starts as an extra entry. It is the official 0.10.5 Wii release, unmodified; copy its `boot.dol` to `cps2/games/mgba.dol`.
- **Arcade Atavism** ([patreon.com/arcade_atavism](https://www.patreon.com/arcade_atavism)): Final Fight Anniversary Edition for the CPS-2,
  by grego2d, Gnawtor and griefspammer. It is their game: you make the ROM with their
  [installer](https://github.com/originalgrego/FinalFightAE-CPS2-Installer) from your own `ffight` and `sfa3` sets.
- **cps2recomp** recompiler and runtime: Tommy McLeroy ([tmcleroy/cps2recomp](https://github.com/tmcleroy/cps2recomp)).
- **cheviman** ([simpsons-port](https://github.com/cheviman/simpsons-port), [tmnt-port](https://github.com/cheviman/tmnt-port)): the
  Simpsons, TMNT and Out Runners decompilations and ports. The Wii versions are his code built big-endian, so those games
  are his work. **Crowded Street**: 3SX / 3s-decomp.
- MAME authors; superctr and Valley Bell (QSound); Aaron Giles (ymfm); jotego (jtcps2); Loic Petit; superzazu (Z80);
  devkitPro and libogc; cheat data from RetroArch libretro-database (FBNeo).

Not affiliated with Capcom or Nintendo.

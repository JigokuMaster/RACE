# RACE for small ARM phones (SDL 1.2 frontend)

A Neo Geo Pocket / Pocket Color emulator for two very small targets:

* **Nokia E5 running rapuyama-linux** (kernel 6.12, 320x240, ARM1176 @ ~600 MHz) - static binary, SDL 1.2 `fbcon`.
* **Symbian S60 3rd edition** (S60v3, 240x320 / 320x240, ARM9 and ARM11) - ESDL (SDL 1.2).

The emulation core is **RACE** (the libretro fork: TLCS-900H interpreter, Z80 sound CPU, T6W28 PSG), with a few
speed patches. The frontend (`sdl12/race_sdl.c`, `race_gui.h`, `race_font.h`) is one small SDL 1.2 program with an
on-screen menu. The core can be linked **with libretro** (`libretro/libretro.c`) or **standalone**
(`standalone/race_direct.c`, no libretro at all); the Symbian build is standalone.

## Features

* Menu (Esc / `m`): load ROM, save state, load state, reset, settings, quit.
* ROM browser (`.ngp .ngc .ngpc .npc` and `.zip`; the first ROM inside a zip is loaded, no zlib needed). On Symbian it lists the drives; the start folder is `\Data\RACE` on E:, F: or C:.
* Save states in unlimited-feeling slots (0-99) with a **thumbnail preview** of the selected slot under the menu.
* **Screenshots** (own key, default `F12` / `p`): 160x152 BMP, with a short on-screen confirmation.
* Settings: screen size (1x / 1.5x / full screen / fit with aspect ratio), smoothing (bilinear filter: off / Full+Fit / all modes), sound, volume (default 4), audio rate (11025 - 48000 Hz; 22050 default on Symbian, 44100 elsewhere), auto frameskip, "draw frames" (all, or 1 of 2/3/4 - see below),
  idle-loop skip (default on), FPS counter, **key mapping**.
* The menu scales to the display: the 8x12 font is enlarged by the biggest integer that still leaves 8 list rows and
  28 columns (1x on 240x320 / 320x240, 2x on 640x360, 640x480, 800x352, ...). Works in portrait and landscape.
  Long file/ROM names and the title scroll sideways.
* Picture centred in a native-size surface, so ports that cannot open lower resolutions (ESDL) work.
* Exact 1.5x scaler (240x228), audio-clocked pacing, optional frameskip, idle-loop skipping in the CPU core.

## Supported features

| | |
|---|---|
| Games | Neo Geo Pocket (mono) and Pocket Color ROMs: `.ngp .ngc .ngpc .npc`, also inside a `.zip` |
| BIOS | none needed (the core replaces the console BIOS) |
| Video | 160x152, 1x / exact 1.5x / full screen / aspect-fit, optional bilinear smoothing |
| Sound | tone + noise PSG, the DAC channel and the Z80 sound CPU, 11025 / 16000 / 22050 / 32000 / 44100 / 48000 Hz (Symbian: up to 44100), volume 0-10 |
| Saves | in-game (flash) saves `.ngf`, 100 save-state slots per ROM with thumbnails, screenshots |
| Input | D-pad, A, B, Option; keys are rebindable; keyboard only (no touch screen / joystick code) |
| Clock / language | the real-time clock is deterministic (advances per emulated frame); console language is English |

Not supported: link cable / multiplayer, cheats, rewind, fast-forward toggle (`-u` runs unlimited speed from the
command line), the "accurate" band-limited audio path of the libretro build (the standalone build always uses the
fast one), per-game settings, and the libretro core options (language, RTC mode) outside the libretro build.

### Audio rate (settings) / `-r R`

The rate is the number of samples the emulator synthesises, resamples-free, per second and the number it writes to
the audio device, so it is one of the biggest levers on slow phones: 22050 Hz is half the work of 44100 Hz. The
PSG tones above half the rate fold back (aliasing) and the sound gets duller, which most games hide well; the 8 kHz
DAC samples (speech, digitised drums) are unaffected up to 16000 Hz. Changing it in the menu applies immediately
and keeps the music playing; save states made at another rate load fine. The choice is stored in `race_sdl.cfg`.

### Symbian audio output (`DIRECTAUDIO=1`, macro `USE_DIRECTAUDIO`)

The ESDL audio driver adds a lot of latency. With `make DIRECTAUDIO=1` (or `MACRO USE_DIRECTAUDIO` and
`symbian/src/SysAudioStream.cpp` in an `.mmp`) the sound goes straight to a `CMdaAudioOutputStream`
(`CSymbianAudioStream`): each frame's audio is one `WriteL()` and the emulator waits until the device has taken it,
which is also what paces the game. If the stream can't be opened the SDL driver is used; if it dies while playing
(phone call, headset) the sound is switched off and the timer takes over; changing the audio rate in Settings tries
to open it again. Needs the `mediaclientaudiostream` library (already in `Makefile.gcce`).

### Draw frames (settings) / `-V n`

The emulator always runs every frame (so game speed and sound stay correct) but can draw only every n-th one:
"All" = every frame, "1 of 2" = every second frame and so on. It only saves time spent scaling and copying the picture,
so it helps on slow screens or with large scaled modes; the picture looks less smooth. Do not confuse it with
"Auto frameskip", which drops frames only when the emulator falls behind.

## DrZ80 build (ARM-assembly Z80)

The Neo Geo Pocket's sound CPU is a Z80. By default it is emulated by a portable C core (`CZ80`). With `DRZ80=1`
the build uses **DrZ80** instead: Reesy's Z80 core written in ARM assembly (`DrZ80.s` + `DrZ80_support.c`,
compiled with `-DDRZ80`), which costs less CPU per frame on an ARM phone.

```
make -f Makefile.e5 STANDALONE=1 DRZ80=1        # Linux / E5  ->  ./race
make DRZ80=1                                    # Symbian, in symbian/ (symbian.mk)
```

* **ARM only** (32-bit ARM instruction set, no Thumb): it can not be built for x86 / x86_64 or AArch64 - build
  without `DRZ80=1` there, or when you are debugging sound.
* The assembler file uses GNU `as` syntax, so the tool chain must assemble `.s` files (the Linux ARM cross
  compiler and GCCE do).
* Same features and file formats as the C core; the choice only affects speed. If a game has broken sound with DrZ80
  but not without it, build with the C core and report it.
* Licence: DrZ80 is (c) Reesy, **free for non-commercial use only**; commercial use needs a separate licence. The
  CZ80 build has no such restriction.
* Each variant builds in its own `build/` directory, so you can keep both.

## Controls (defaults, all rebindable in Settings > Key mapping)

| Action      | Keys                         |
|-------------|------------------------------|
| D-pad       | arrow keys                   |
| Button A    | `z`, Return, Left Ctrl       |
| Button B    | `x`, Backspace, Left Alt     |
| Option      | Space, `s`                   |
| Menu        | Esc, `m`                     |
| Quit        | `q`                          |
| Screen size | Tab                          |
| Screenshot  | F12, `p`                     |
| Volume +/-  | `+` / `=` / keypad +, `-` / keypad - |

In menus the arrows, Return and Backspace always work, so a bad mapping can not lock you out. Left/Right changes
a value or the state slot, PgUp/PgDn jumps +-10 slots on the Save/Load rows.
Key mapping: choose an action, press the new key within 8 seconds. It becomes that action's only key and is taken
away from other actions (the last Menu key can not be stolen).

## Files the emulator reads and writes

| What                | Where                                                        |
|---------------------|--------------------------------------------------------------|
| Save states         | `<rom folder>/sav/<rom>.stN` and thumbnail `<rom>.stN.bmp`   |
| Screenshots         | `<rom folder>/shots/<rom>_NNN.bmp`                           |
| Flash saves (`.ngf`)| `<rom folder>/sav/<rom>.ngf` (an old one in the `-S` directory is copied there once) |
| Settings            | `<save dir>/race_sdl.cfg`                                    |
| Key bindings        | `<save dir>/race_sdl.keys` (lines `action sdlkeycode`; `-k file` overrides) |

Key file action names: `up down left right a b option quit scale menu shot volup voldown`.

## Command line (Linux)

```
race [options] [rom]
 -s N  scale 0 = 1x, 1 = 1.5x (default), 2 = full, 3 = fit      -S D  directory for flash saves / settings
 -k F  key binding file                                       -r R  audio rate 11025 | 16000 | 22050 | 32000 | 44100 | 48000
 -n    no audio        -u unlimited speed       -f show fps    -F    auto frameskip
 -b n  smoothing 0 = off, 1 = Full/Fit only (default), 2 = also 1.5x
 -V n  present every n-th frame (n=2 helps slow games)        -N    draw nothing (benchmark)
 -p    timing breakdown once per second        -v verbose / key codes
```
Without a ROM argument the menu opens at start. Options given on the command line override the saved settings.

## Building

### Linux / rapuyama-linux (E5)

```
make -f Makefile.e5                    # core + libretro glue
make -f Makefile.e5 STANDALONE=1       # no libretro (recommended)
make -f Makefile.e5 STANDALONE=1 DRZ80=1   # ARM-asm Z80 core
make -f Makefile.e5 PROFILE=1          # adds the cpu/gfx/snd split to `-p`
make -f Makefile.e5 clean              # removes build/ and ./race
```
Objects go to `build/<variant>/` (every option combination has its own directory, so switching never needs
`make clean`); the static ARM executable is `./race`. Run it from the SD card.

### Symbian S60v3 (GCCE)

```
cd symbian
export EPOCROOT=/path/to/symbian-sdks/s60_31/
make info             # check resolved paths and flags first
make -j2              # RACE.exe, resources
make sis              # package;  sisx = sign (CERT=... KEY=...)
```
`symbian.mk` is a reusable direct-GCCE make engine (no abld / bldmake); `Makefile` holds the project settings.
`Makefile.sbs` drives the stock tool chain instead (`make -f Makefile.sbs`: build, sis, sisx, deploy, run; `make -f Makefile.sbs help`).

**Important: build soft-float.** Use `-march=armv5t` (the default) and never `-mfpu=vfp` / `-mfloat-abi=softfp`.
Some ARM11 ROMs (for example the Nokia 6110 Navigator) do not allow user code to execute VFP instructions; the
first function that saves a VFP register faults (KERN-EXEC 3). `objdump -d x.o | grep -E "fld|fst|fmsr|vpush"`
must print nothing.

A debug log is written by the Symbian build (`D:\race.log`), including the heap size at the main steps.

## Patches to the core (apply to the RACE tree, `patch -p1`)

`race-libretro-memory-fix.patch` (state/memory corruption), `race-e5-opt.patch`, `race-e5-idle.patch`,
`race-e5-idle2.patch` (CPU-loop and idle-loop speed ups). `race-rate-core.patch` (any audio rate: the DAC speed and
the sound chip periods follow the rate, `sound_set_rate()` for switching at run time; run `patch -p1` inside the
directory that holds `neopopsound.c`). `race-blip-lazy.patch` is optional (fixes an 18 KB leak
per ROM load in the unused band-limited audio path).

## Layout

```
libretro/ ...            RACE core (+ libretro glue)
standalone/              libretro-free glue: race_direct.c/.h and shim headers
sdl12/race_sdl.c         frontend: video, audio, input, pacing, scalers
sdl12/race_gui.h         menu, browser, states, settings, key mapping, screenshots
sdl12/race_font.h        embedded 8x12 bitmap font
sdl12/race_zip.h         small zip reader + inflate (no external library)
symbian/gfx/RACE.svg      application icon (SVG Tiny 1.1, converted by mifconv)
symbian/                 symbian.mk, Makefile (direct GCCE), Makefile.sbs (bldmake/abld), src/RaceFs.cpp (file-server and heap helpers)
Makefile.e5              Linux build (build/ + ./race)
```

## Known limits 

* States store the whole core state. Each state file starts with a 76 byte header (core type, size, the cartridge header),
  so loading a state of another game or of another build (C Z80 vs DrZ80, a changed core) is refused with a message
  ("other game" / "other build") instead of crashing. States are still not portable between core versions that change
  the state layout. Files from older versions have no header and load as before when their size matches.
* Zip support: stored/deflate entries, no zip64, no password, CRC not checked, ROM <= 8 MB (standalone build only).
* A key still held when the menu closes is ignored by the game until it is released.

## Credits and licences

RACE (the libretro fork) is based on NeoPop and carries the GPL v2; see the licence files in the core. The menu font is
generated from IBM Plex Mono (SIL OFL 1.1). The frontend is released under the same terms as the core.

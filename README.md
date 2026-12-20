# ScarmmVM

A SCUMM adventure-game interpreter for 32-bit Acorn machines running RISC OS 3, written
for the **ARM250 in the A3020** (12 MHz, 4 MB, no FPU, no cache). It runs the Amiga version
of *The Secret of Monkey Island*, at the game's full 10 frames per second, with TFMX music.

[![ScarmmVM running The Secret of Monkey Island on a real Acorn A3020 (YouTube)](https://img.youtube.com/vi/GjBecCQ_YKo/maxresdefault.jpg)](https://www.youtube.com/watch?v=GjBecCQ_YKo)

*The first run on real hardware: an A3020 on an LCD monitor ([watch on YouTube](https://www.youtube.com/watch?v=GjBecCQ_YKo)).*

This repository contains **only the engine**. It contains no game data. To play, you need
your own copy of the game, converted with an import tool:

- **[ScarmmVM-MI1](https://github.com/ScarmmVM/ScarmmVM-MI1)**: imports Monkey Island 1 from your Amiga disk images and
  builds a ready-to-run `!Monkey` application plus ADFS install floppies. **Start there.**

## Status

| | |
|---|---|
| Game | Monkey Island 1, Amiga (SCUMM v4), English 1.2. The intro and opening scenes play; a full play-through has not been done yet |
| Graphics | Mode 13 (320×256, 256 colours). Room palettes fitted to VIDC's 16 registers at import time. Masks, scaling, text, verbs, inventory |
| Sound | TFMX music and effects (a port of ScummVM's player), through 8 VIDC channels from a SoundDMA handler |
| Saving | F5: save/load menu (9 slots, stored in `Data.Saves`) |
| Tested on | Real A3020 (RISC OS 3.10, IDE hard disc), Arculator (A3020 configuration) |

Not done yet: room transition effects, some game-specific special effects, title-screen
speed (about 4–9 fps, the game itself runs at 10), colour fine-tuning against real monitors.

### Requirements on the Acorn

- RISC OS 3.1 or later, 4 MB RAM (the game needs a 2.5 MB WimpSlot).
- An ARM250 or faster. An ARM2 machine (A3000, A440) should run it, but more slowly. Untested.
- About 3.2 MB on a hard disc, or HostFS in an emulator.

## Controls

| | |
|---|---|
| Mouse | As in the original game: pick a verb, then click on things |
| Escape | Skip a cutscene (when the game allows it) |
| `.` | Skip the current line of dialogue |
| F5 | Save / load / quit menu |
| F10 | Show / hide the performance numbers at the top of the screen |
| Ctrl-Q | Quit to RISC OS at once |

`*Set ScarmmVM$NoSound 1` before starting turns sound off. That gives about 20% more CPU
to the game on an ARM250.

F10 shows two lines at the top of the screen: frames per second, the average engine time per
frame, the time per phase (input, scripts, walking, room, actors, text, screen copy) in ms, and
sound buffer refills per second (75 is right). `*Set ScarmmVM$Stats 1` starts with them shown.

## Building

The RISC OS binary needs GCC 7 (the last GCC series with `-march=armv2a`). The repository
includes a Docker image for it:

```sh
docker build -t scarmmvm-tc toolchain      # once
./tc make                                 # builds build/scarmmvm,ff8 and build/Installer,ff8
```

There is no C library and no floating point. `src/rt` holds the start-up code, the divide
routines and LDM/STM `memcpy`/`memset`. The Makefile rejects any instruction an ARM250 cannot
execute (halfword loads, `bx`, long multiplies…).

### Mac / desktop development build

The same engine core with an SDL2 front end. The window simulates the VIDC palette hardware,
so what you see is what the A3020 shows. It is the quickest way to develop and debug:

```sh
make mac                                  # needs sdl2-config and zlib
build/scarmmvm-mac ../scarmmvm-mi1/out/Data
```

For automated testing (headless runs, injected clicks and keys, screenshots at given
frames, WAV capture), see the environment variables at the top of `src/plat/mac/main.c`.

## Layout

```
src/core/          the interpreter: scripts (vm.c, ops.c), rooms, objects, actors, walk boxes,
                   costumes, text, verbs, save/load, TFMX music (tfmx.c, sound.c)
src/plat/riscos/   RISC OS front end: screen, input, files, heap, SoundDMA handler
src/plat/mac/      SDL2 front end for development
src/install/       the floppy installer (copies Install.* from each disk to the hard disc)
src/rt/            freestanding ARMv2 runtime
test/              small RISC OS test programs (memtest checks the assembler copies)
toolchain/         Dockerfile for the cross compiler
dev/arculator/     patches that let scripts drive the Arculator emulator on macOS (input,
                   screenshots, disc changes over a socket), and dev/tools/arcctl.py
docs/NOTES.md      engineering notes: data formats, VIDC details, performance, decisions
```

## Thanks

- **In memory of Chris Curry**, who co-founded Acorn Computers with Hermann Hauser.
- **Sophie Wilson** and **Steve Furber**, who designed the ARM processor (and the BBC Micro
  before it). ScarmmVM runs on the ARM250 in the A3020, a descendant of their 1985 design.

## Credits and licence

*The Secret of Monkey Island* and the SCUMM system were created by **Ron Gilbert** (SCUMM with
Aric Wilmunder) at Lucasfilm Games. ScarmmVM is a new interpreter for his game data.

ScarmmVM follows the behaviour of [ScummVM](https://www.scummvm.org)'s SCUMM engine and its
TFMX player, and parts are ports of that code. It is therefore licensed under the GNU
General Public License, version 3 or later (see `LICENSE`). Thanks to the ScummVM team, and
to Sarah Walker for Arculator.

*Monkey Island* and SCUMM are trademarks of Lucasfilm Ltd. ScarmmVM is an independent
project, not affiliated with or endorsed by Lucasfilm, LucasArts or Disney. It includes no
game data. Please use your own copy of the game.

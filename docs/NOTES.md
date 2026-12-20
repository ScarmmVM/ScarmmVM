# ScarmmVM engineering notes: SCUMM / Monkey Island 1 → Acorn A3020

Paths: `src/`, `dev/` are in this repo (ScarmmVM). `mi1:tools/...` is the scarmmvm-mi1 import-tool
repo. `References/`, `emu/` and `build/` are local working folders (game data, ROM, emulator
checkouts) that are never committed.

## Source data: Amiga Monkey Island 1 (References/Amiga)

- `monke1-1..4.adf`: standard AmigaDOS OFS disks (a SkidRow crack: custom bootblocks plus a
  `s/SkidRow` intro on disk 1; the game files themselves are untouched).
- Extract with `python3 -I mi1:tools/adfextract.py <adf> <outdir>` (output already in
  `References/Amiga/extracted/disk1..4`).

| Disk | Files |
|------|-------|
| 1 | `Main` (68k exe, 67 KB), `Rooms/000.LFL` (index), `901–904.LFL`, `disk01.lec` (411 KB), `music.dat` (46 KB), `sample.dat` (179 KB) |
| 2 | `disk02.lec` (841 KB) |
| 3 | `DISK03.LEC` (840 KB), `903.LFL` (dup of disk 1) |
| 4 | `DISK04.LEC` (815 KB) |

Total game data is about 3.2 MB.

### Format: SCUMM v4
- `000.LFL`: **plaintext** index with 6-byte block headers (`u32le size, 2-char tag`):
  `RN` room names, `0R` rooms (≈100), `0S` scripts (199), `0N` sounds, `0C` costumes, `0O` objects (1000).
- `*.LEC`: every byte XOR `0x69`. Inside: `LE` → `FO` (room offset table) → `LF` (room file) → `RO` → `CC SP PA SA BM OI OC EX LS …`.
- `music.dat` starts `TFMX-SONG`: music is TFMX (ScummVM: `audio/mods/tfmx.cpp`, `engines/scumm/players/player_v4a.cpp`).
  `sample.dat` holds the raw 8-bit TFMX sample data.
- `90x.LFL`: small plaintext v4 files (charsets).

### Palette: 32 colours per room
- `PA` block = 32 RGB triples stored as VGA 6-bit×4+3 values; the top nibble is the 4-bit Amiga value.
  Entries 0–15 are always the EGA palette; entries 16–31 are per-room (76 distinct room palettes).
- Amiga OCS and Acorn VIDC1 both use 12-bit colour, so each colour fits exactly. The limit is how many can show at once.
- VIDC1 8bpp (mode 13/15): pixel bits 4–7 hard-wire R3, G2, G3, B3. Only 16 registers can be programmed,
  each supplying R0–2/G0–1/B0–2. Exact reproduction needs 18–30 low-bit patterns per room,
  so 8bpp needs an offline per-room solver that approximates a few colours, weighted by pixel use.
- Alternative: a 4bpp mode (16 colours, fully programmable) with remapping or mid-frame palette splits.
- **The PA block starts with a u16 byte count (96)**; the triples follow it.
- **The Amiga ignores PA entries 0–15** and uses a fixed palette instead (ScummVM `tableAmigaMIPalette`, in
  `mi1:tools/scumm/v4.py`). Room backgrounds draw only with entries 16–31: the BMCOMP_PIX32 codec stores 4-bit
  colours with +16 added. Checked across all 81 rooms: indices 16..31 only. Every screen is therefore 16 fixed colours
  (UI, text, presumably actors) plus 16 per-room colours.

### Room backgrounds (decoded)
- `mi1:tools/scumm/v4.py` parses the LEC/LFL files; `mi1:tools/dumprooms.py References/Amiga/extracted build/rooms [n…]`
  writes a PNG per room. 81 of 82 rooms decode; room 88 has an empty BM (no background).
- BM: u32 smapLen, one u32 strip offset per 8-px column (relative to smapLen), strips, then Z-planes.
  Strip = codec byte 10 (BMCOMP_PIX32) + column-major RLE (ScummVM `Gdi::drawStripEGA`).
- Room sizes: mostly 320×144; scrolling rooms up to 1008×144 (the dock); full-screen 320×200 for cut-scenes and the map.

## Target: Acorn A3020
- ARM250 (ARM2-class core plus MEMC/VIDC/IOC) at 12 MHz, 26-bit, no cache, no FPU. 1–2 MB RAM (often upgraded to 4). RISC OS 3.1.
- VIDC1 video, 8-channel 8-bit µ-law-style log sound DMA, 3.5" floppy (800K/1.6M ADFS), optional 2.5" IDE.

## Dev machine setup

### Emulator: Arculator (emu/arculator)
Built from https://github.com/sarah-walker-pcem/arculator with two local fixes:
- `configure.ac`: added `*-*-darwin*` to the no-X11 case.
- Regenerated with `autoreconf -fi -I /opt/homebrew/Cellar/wxwidgets/<ver>/share/wx/3.4/aclocal`
  (the shipped auxiliary files were broken symlinks into /usr/share/automake-1.15).
- `./configure --enable-release-build CFLAGS="-O2 -std=gnu11 -Wno-incompatible-function-pointer-types"`, then `make`.
- Dependencies (Homebrew): wxwidgets, sdl2, automake, libtool, autoconf, pkgconf.
- That alone still crashes on macOS: Arculator opens its SDL window from the emulation thread, and AppKit forbids that.
  Fixes:
  - `dev/arculator/patches/macos-main-thread.py` makes the main thread own the window. A 10 ms dispatch timer pumps events and presents frames;
    the emulation thread only runs the machine and copies frames into a staging buffer.
  - Link against real SDL2 2.30.11 built statically into `emu/sdl2`, not Homebrew's sdl2-compat.
  - `-O2` instead of the Makefile's forced `-O0`.
  - Rebuild with `dev/arculator/build-arculator.sh`.
- Run: `cd emu/arculator && ./arculator A3020`. Boots RISC OS 3.10 to the desktop at 100% speed.
- ROM: RISC OS 3.10 is **2 MB** (`&3800000`, +&200000). It was dumped in two 1 MB halves to PC 1.44M floppies:
  `*Save ADFS::0.$.ROM_A 3800000 +100000` / `ROM_B 3900000 +100000`, read with the Greaseweazle, then joined into
  `References/ROM/RISCOS310.rom`. Its module chain has 86 modules and ends cleanly. Copied to `emu/arculator/roms/riscos310/ROM310`.
  It is copyrighted, so keep it out of any public repo.
- HostFS (icon bar) maps to the `emu/arculator/hostfs` folder on the Mac. That is the quickest edit→run loop.
- Input on macOS: wx owns the Cocoa event loop, so `dev/arculator/patches/mac-events.m` (an NSEvent monitor) feeds keys and mouse
  to SDL. Left ⌘ = Menu button, and Ctrl-End (Ctrl-Fn-→) releases the mouse.
- Control socket (`dev/arculator/patches/arcctl.c`, `emu/arculator/arculator.sock`), driven by `dev/tools/arcctl.py`:
  `key F12`, `type Run HostFS:$.scarm.hello\n`, `mouse x y` (screenshot pixels), `click select|menu|adjust`,
  `screenshot file.png` (taken from the emulated framebuffer), `reset`, `wait ms`. Use `arcctl.py -` to read a script from stdin.
  The mouse is calibrated for desktop mode 12 (640×256): 1 mickey = 1.5 px across, 0.75 px down. Use `calib` for other modes.
  `dev/tools/findptr.py shot.png` finds the pointer.
- IDE drive: `arculator_drive/arculator_drive` (203/16/63, ~100 MB), formatted with !HForm 2.19 (in `hostfs/!HForm`).

### Real hardware
A3020, 4 MB RAM, IDE hard disk, RISC OS 3.10. Install floppies are written with a Greaseweazle.

### Cross toolchain (Docker)
- Image `scarm-tc` (`toolchain/Dockerfile`): Debian buster's `gcc-arm-none-eabi` 7.3.1. GCC 9 removed `-march=armv2a`.
- `./tc <cmd>` runs a command in the container from the repo root, e.g. `./tc make`.
- Flags: `-march=armv2a -marm -mno-thumb-interwork -mfloat-abi=soft -ffreestanding -nostdlib`. GCC then uses byte loads
  instead of halfword ones and returns with `mov pc, lr`.
- GCC's bundled libgcc is built for newer CPUs, so don't link it. `src/rt/divide.s` provides `__aeabi_[u]idiv[mod]`.
- `src/rt/crt0.s` + `link.ld` make a RISC OS Absolute file (`,ff8`, loaded and entered at &8000): stack at the
  OS_GetEnv RAM limit, .bss zeroed, OS_Exit on return.
- The Makefile rejects any binary containing bx/blx/ldrh/strh/ldrsb/ldrsh/mrs/msr/clz/umull/smull, and copies
  the outputs into `HostFS (set HOSTFS in local.mk; `make hostfs`)`.

### Room display on the A3020 (mode 13) — working in the emulator
- `mi1:tools/acorn/vidc.py` fits the 16 VIDC registers per room, weighted by pixel use. The 16 fixed colours get
  2% of the pixel count each. `mi1:tools/mkrooms.py` writes `Rooms/rNNN,ffd` (header, 16 registers, a 32-byte
  SCUMM colour→pixel byte table, pre-mapped pixels) plus `Index,ffd`. These are generated from the user's ADFs and never committed.
- `test/roomview.c`: mode 13; registers set with VDU 19,n,16,r,g,b (n=0..15 programs register n directly, as verified);
  pixels copied to ScreenStart (VDU var 148). Keys: ←/→ scroll, Space/Backspace next/previous room, Escape quits.
- `mi1:tools/checkshot.py shot.png rNNN,ffd [scroll]` compares an arcctl screenshot with the predicted colours.
  Every pixel matches, including scrolled positions in the 1008-px dock.
- **Black level:** by default Arculator models VIDC1 output as gun levels 0–3 = black, 3..15 = full range. Untreated,
  the Amiga's dark night palettes (levels 1–4) are crushed to near black. `mkrooms.py` lifts levels with L → 3 + 0.8·L
  (0 stays 0), which restores the Amiga look. **Check this on the real A3020 and monitor.**

### ADFS floppy images (mi1:tools/acorn/adfs.py)
- Writes ADFS **E** (800 KB, double density: use for DD/Amiga disks) and **F** (1.6 MB, HD media) new-map images
  with Nick directories. Every object gets its own fragment id, taken from the zone where its data starts.
- Verified: `adfs.selftest()` blanks are byte-identical to RISC OS 3.10 `*Format 0 E|F Scarm Y`. The references were made
  in the emulator, in `build/adfs/`, and are not committed. Filled images pass `*CheckMap` both before and after
  RISC OS writes to them.
- `mi1:tools/mktestdisk.py` builds a room test disc (roomview, !RunRooms Obey file, Rooms, Index).
  Write it with `gw write --format acorn.adfs.800 <img>`; read it back with `gw read --format acorn.adfs.800` and compare.
- arcctl `disc <drive> <path>` / `eject <drive>` insert images in the emulator (a .adf of 819200 bytes = E, 1638400 = F).

### Open: tune colour on real hardware (good enough for now)
- First real A3020 test (user's monitor, lift 3): generally OK, but the SCUMM Bar windows look too purple and the interior
  slightly washed out. The real output is less crushed than Arculator's black-level model.
- Knobs: `mkrooms.py --lift 0..3` (default 3) and the solver weights in `mi1:tools/acorn/vidc.py` (`WR/WG/WB`, `WHUE`; a hue
  term was added after the purple report).
- `mi1:tools/mkliftdisk.py <amiga> roomview,ff8 out.adf 28 38` builds an E floppy that shows each room at lifts 0–3 in turn,
  so the best level can be picked on the real monitor. Built (`build/disks/lifttest_e.adf`) but not yet tested.

### Objects and costumes (decoded, Mac side)
- **Objects** (`Room.objects()`, per ScummEngine_v4::resetRoomObject). OC: +6 id, +9 x/8, +10 y/8 (bit 7 = parent
  state), +11 w/8, +12 parent (local slot, 1-based), +13/+15 walk x/y, +17 dir (&7) | height (&0xF8).
  The image is OI+8, a BM-style smap (codec 10). Objects are drawn in reverse slot order when state&0xF is set and the
  parent chain agrees. Index `0O`: 1000 × (3 bytes class data, owner|state<<4). **All initial states are 0**;
  scripts turn objects on. `mi1:tools/dumpobjects.py` writes each image plus an "all on" debug composite.
- **Costumes** (`Game.costume(n)`, `draw_actor`). Index `0C`: u16 count, then (u8 room, u32 offset from the room's RO block).
  All 116 are format 0x58: 16 colours, and the colour table points into the fixed Amiga colours 0–15.
  Header: +6 numAnim, +7 format (bit 7 = mirror), +8 16-byte palette, u16 animCmds offset, 16 × u16 limb frame tables,
  numAnim × u16 anim offsets. Frame: u16 w, h, s16 relX, relY, moveX, moveY, then column-major RLE (colour = b>>4,
  run = b&15, 0 means the next byte; colour 0 is transparent). Anim = facing(0 W, 1 E, 2 S, 3 N) + 4·frame; actors apply
  init (1) then stand (3). Left-facing frames are drawn mirrored unless the costume's mirror bit is set.
- Costume 1 = Guybrush. Costume 16's index entry (room 37 +54894) has no CO block there. Investigate when needed.
- Not yet done: Z-plane masks (actors walking behind scenery) and actor scaling.

### Scripts (disassembler) — all 2039 scripts / entry points decode cleanly (46,559 instructions, 0 errors)
- `mi1:tools/scumm/disasm.py` (+ `mi1:tools/scumm/opcodes_v5.txt`, ScummVM's v5 table with v4 overrides applied in code).
  `mi1:tools/disasm.py <amiga> global N | room N | stats`. Full listings go to `build/disasm/` (game-derived, not committed).
- Script locations: index `0S` (room, offset from RO) → `SC` block; room `EN`/`EX` blocks (code at +6); `LS` (+6 script
  number, code at +7); object verbs: OC+19 holds (verb u8, u16 offset from the OC start) entries, 0-terminated;
  the object name is at OC + OC[18].
- v4 quirks versus v5: actorOps sub-ops go through convertTable (small header) and **scale takes one operand**;
  drawObject is `obj, x, y` with no sub-op; **doSentence verb 254 takes no object operands**.
- 91 distinct opcode handlers are used. The top ones are breakHere, jumpRelative, stopObjectCode, move, isEqual, print,
  startScript, wait, printEgo and animateActor. `mi1:tools/disasm.py stats` prints the full usage list.
- Boot script (global 1) sets V40-based memory checks and strings ("The Secret of Monkey Island -- Amiga version 1.2").

## Engine (src/core) — portable C SCUMM v4 interpreter
- Ported from ScummVM's behaviour (so the project will be GPL). Freestanding C99: no floats, no libc (util.c
  supplies mem*/fmt when built with SCARM_FREESTANDING), byte-wise little-endian reads (no halfword loads).
- Modules: res (data dir from mi1:tools/mkdata.py), vm (scheduler/vars), ops (101 opcode handlers, table generated
  from mi1:tools/scumm/opcodes_v5.txt), object, room (startScene, camera), box (walk boxes, routing, path finding),
  actor (placement, animation, walking), costume (renderer), gfx (room/object decode pre-mapped to VIDC
  bytes, frame composition), text (charsets, talking, drawString), verb, sound (timing only), scumm (main loop).
- Platform API: src/core/plat.h. Mac front end: src/plat/mac/main.c (SDL2; simulates VIDC exactly).
- Build/run on the Mac: `make mac && ./build/scarmmvm-mac <out>/Data` (data from `mi1:tools/mkdata.py`).
  Headless testing: SCARM_HEADLESS=1 SCARM_FRAMES=N SCARM_SHOTS=f1,f2 SCARM_CLICKS=f:x:y SCARM_TRACE=1;
  snapshots land in build/shots/, `dev/tools/sheet.py` tiles them.
- Status (2026-12-20): boots, title + credits (paced by the music timer), Lookout scene, Mêlée dock with the
  verb UI; clicking walks Guybrush with box routing and camera scrolling.
  Copy protection is skipped by default (script 152), as ScummVM does. `g.copy_protection` enables it.
- Done since: RISC OS front end (runs on the real A3020 at the game's 10 fps), walk-behind masks (room + object
  Z-planes, rebuilt only when object states change), actor scaling (ScummVM scale table, v4 +1 column stepping,
  slot scales re-evaluated at draw time), sentence line / hover text (verb names converted like drawVerb; script
  strings copied escape-aware: their parameters contain zero bytes), 0xFE escapes, Ctrl-Q quit,
  TFMX music + SFX (see below).
- Missing/TODO: save/load, room fades/effects, inventory icons (MI1 uses text inventory, so maybe none),
  Arculator shutdown hang, title-screen speed (actors ~120 ms there; gameplay is fine).


## Sound (TFMX) — 2026-12-20
- `src/core/tfmx.c`: port of ScummVM's Tfmx + Paula (GPL). Two players share the module: music and effects
  (Player_V4A); `src/core/sound.c` maps AM resources (byte 9 → monkeyCommands) to songs or SFX, the song signal
  answers isSoundRunning, VAR_MUSIC_TIMER = song time / 357 ms. Data: Music/mdat + Music/smpl (from the ADFs).
- Mac: SDL audio at 44.1 kHz through `tfmx_mix` (32-bit mix, Paula panning, clamp). Headless runs always render
  audio (TFMX signals must advance); `SCARM_WAV=file.wav` captures it. `build/intro_music.wav` = intro capture.
- RISC OS (`src/plat/riscos/sound.c`, `sndirq.s`): own SoundDMA Level 1 handler (Sound_Configure, 8 channels,
  64 µs = 15.6 kHz, 208-sample buffers). Each Paula voice → one VIDC channel, no mixing. Samples converted in place
  to VIDC log bytes (bit 0 sign, bits 1-7 mu-law-style magnitude, RISC OS SoundDMA convtable); volume = log
  subtraction. The C renderer runs in SVC mode with IRQs disabled. The veneer switches mode, because the IRQ stack is small.
  On RISC OS 3.10 **r8 is not the sample period** (garbage), so the configured period is used.
  Old handler restored on exit/fatal. `*Set ScarmmVM$NoSound 1` disables sound.
  Cost: title screen 6.5 → 5.3 fps; gameplay has headroom. Not yet heard on real hardware!

## Save / load (src/core/save.c)
- F5 (VAR_MAINMENU_KEY = 319, ScummVM's code for F5) opens a modal menu: S/L/Q/Escape, slots 1–9.
  RISC OS: `OS_Byte 225,0x80` makes F1–F9 return &81–&89, mapped to 315–323; restored on exit.
- A save is "SCV1", sizeof(Engine), the whole `g` struct raw, then variable-length blobs (strings, new
  object names, inventory code), walk-box state and sound state. Written to `<Data>/Saves/sN` (directories
  created on demand). Only loadable by the same build (struct size check); fine while there are no releases.
- Load keeps the resource caches and palettes, reloads the room (`room_reload`), then resets text layers.
- Verified on the Mac (play on after load, clicks work) and in Arculator (save, load, Lookout resumes).
- Open question: once in Arculator F5 was ignored on the dock about 60 s after start (later it worked).
  Probably the script had not set VAR_MAINMENU_KEY yet; check which script sets var 50 and when.

## Packaging (mi1:import.py, mi1:tools/mkinstall.py)
- `import.py --engine <dir> adf adf adf adf` identifies disks by content (and checks known MD5s), extracts,
  converts (`mkdata`), writes `out/!Monkey` (HostFS ,xxx suffixes) and install floppies.
- F format: 2 disks (1499 KB + 1488 KB incl. Music). E format: 5 disks.
- Installer: `Installer [dest]`, default ADFS::4.$.!Monkey; creates missing parent directories.
  Verified in Arculator: install to ADFS::4.$.Games.!Monkey, 92 files, game runs.

## Performance notes (emulated A3020, 2026-12-20)
- Dock/Lookout gameplay: 10 fps (game cap), 30–65 ms engine time per frame with music.
- Title screen with music was 4–6 fps: the three cloud actors (122–128 × 45–55, masked behind the
  mountain) cost ~133 ms/frame. Experiments (sysvar switches, since removed): masks off → 111 ms, sound off
  → 125 ms, actors off → 38 ms/frame total. So the cost was RLE run overhead (dithered clouds average
  <3 px per run, ~180 cycles per run on the ARM250).
- Fix: decoded-picture cache in costume.c (96 KB pool, unscaled pictures decoded once to row-major colour
  indices, keyed by picture address; costume data is never freed). Title now 10 fps, actors ~47–53 ms.
  Pixel-identical to the RLE path on 13 test frames (title, Lookout, dock walking both ways);
  `-DSCARM_NO_PCACHE` builds the old path for comparisons.

## Room effects and palette commands (src/core/effects.c)
What MI1 (Amiga) actually uses, from the disassembly of every script:
- `oldRoomEffect setEffect(-32383)` (129/129, instant) 42×, `setEffect(257)` (iris out/in) 2×.
  Implemented as ScummVM fadeOut/fadeIn/transitionEffect, all six wipe tables; Amiga timing
  (ceil(VAR_FADE_DELAY/4) × 10 ms per step). Effect 129 shows a black room area during the room change.
- `roomOps setPalColor(a, b)` 10× (room 29 flashes, room 48 blinking sign): shadow palette, applied as a
  pixel-byte translation of the finished frame in `scumm_present` (only while not the identity).
- `roomOps roomColor` 190×: sets _roomPalette[0..15], which the Amiga strip codec never reads
  (it uses entries 16–31), so it has no visible effect in ScummVM either. Left as a no-op.
- `lights 11 0 0` 4×: sets VAR_CURRENT_LIGHTS. Never used: shake, intensity, fades (roomOps 10),
  scale slots (roomOps 7), loadFlObject.
- Mac test hook: `SCARM_FX=frame:value` sets the room-change effects (e.g. 257 for the iris).
- Note for Mac screenshot comparisons: each instant room change adds one present, so `SCARM_SHOTS`
  frame numbers after a room change are one higher than before this change.

## Colour: lift off by default (2026-12-20)
- `mi1:tools/compare.py` renders Amiga | A3020 (lift 3) | A3020 (lift 0) per room. The lift adds the same
  offset to every gun, which desaturates dark colours: the SCUMM Bar's main brown (3,2,0) became (5,5,0),
  olive. Matches the user's real-hardware report (bar "washed out", not too dark).
- Default is now lift 0: 93.9% of background pixels exact across all rooms, the rest ~1.5 levels off
  (R+G+B summed). `import.py --lift 3` for Arculator, which shows levels 0-3 as black.
- Still to confirm on the real A3020: a night scene (dock/Lookout) at lift 0.
- lift(v, 0) used to return 0 (black), so the old lift-test disk's "lift 0" pages were useless.
- Palette fitting now also counts object image pixels (the forest is all objects).

## VGA screen and the mouse (2026-12-20)
- On VGA/multisync monitors the RISC OS build starts from mode 27 and rewrites the VIDC line
  registers for 320 pixels at 12 MHz, 8 bpp (see select_screen in src/plat/riscos/main.c).
  RISC OS still drives the pointer, which appears 72 pixels right of where mode 27 would put
  it, so the mouse box runs from x = -72 pixels.
- RISC OS 3.10 returns y = 0 from OS_Mouse for buffered button events when x is negative.
  Clicks in the leftmost 72 game pixels then landed on the bottom row: the left verb column
  could not be selected and objects there could not be clicked. The position is therefore
  read with OS_Word 21,4 (current mouse position, signed 16-bit); OS_Mouse supplies only the
  buttons.
- Debugging on RISC OS: `*Set ScarmmVM$Dump 1` before running. Quitting (Ctrl-Q) then writes
  the engine state (ego, input, cutscenes, inventory, script slots, boxes, room objects) and a
  log of clicks, ego walks and raw mouse button reads to `<datadir>.Dump`. A save from a real
  machine loads in Arculator with the same build, so a save copied off on a floppy can be
  examined this way.
- MI1 uses spare actor numbers as containers: an object owned by 13 is in the kitchen pot, for
  example, so an owner other than the ego is not necessarily a bug.

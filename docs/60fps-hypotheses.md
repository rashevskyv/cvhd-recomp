# Castlevania HD on Switch 1: how to reach a stable 60 fps

Study by Opus, 2026-12-30. Read-only: no product code was changed. Part 1 is the evidence, part 2 the hypotheses
in work order, part 3 the brief for the coding model (Sonnet).

Evidence labels: **measured** = timer or PC samples on the console; **static** = read in the code or the ELF;
**estimate** = calculated from the two; **guess** = no number behind it.

Builds: release 0.353 = `a5ecaf0`; **B** = 0.356 (profiled build); **C** = 0.357 `a0317db` (current, merged to local
main `8dd952b`, not released). Numbers from B are marked. B's profile contains `GetRegisterInfo` (0.8-0.9 ms a frame);
C already removed it, so do not look for it again.

## 1. Evidence

### 1.1 Where we are (measured, CPU 1020 / GPU 307 / memory 2131 MHz, two runs each)

| level | B fps | C fps | needed |
|---|---|---|---|
| 0 | 46.2 / 46.2 | 50.2 / 50.9 | 60 |
| 2 | 39.8 / 39.8 | 43.2 / 43.3 | 60 |
| 5 | 58.6 / 58.4 | 59.3 / 59.3 | 60 |

- The GPU is not the limit: 11-12 ms a frame at 307 MHz in 1920x1080.
- Memory runs at 2131 MHz (Kefir OC profile). Real stock is 1600 docked / 1331 handheld. The last proof needs that clock.
- TMNT's 60 fps was measured at CPU 1785 / GPU 768 / memory 1600: its `raise_clocks()` also runs beside sys-clk.
  CVHD returns early when sys-clk runs (`switch/host/switch_nx.cpp:133`). It is not proof for 1020 MHz.

### 1.2 The budget: total CPU work, not one slow thread

Three cores give 3 x 16.67 = 50 core-ms a frame. Frame time is about W/3 plus a part of the serial path.
W must fall to about 45-47 core-ms.

| busy core-ms a frame | level 0 | level 2 | level 5 |
|---|---|---|---|
| build B, measured | 52.4 | 59.7 | 47.5 |
| build C, estimate | 50.4 | 57.7 | 45.5 |
| **must go** | **4-5** | **11-13** | about 0 |

Parts (B): GPU Commands 12.0 / 12.2 / 9.6; four big workers 7-10 each; six small threads 2.5-3.7 each (14 together,
**never sampled**); Main 2. About 10 ms of the level-2 frame is a serial path on one thread.

### 1.3 What the workers do (measured, B, gameplay only, sum of the four big workers, includes preempted time)

| item | level 0 (28.0 ms) | level 2 (35.8 ms) |
|---|---|---|
| box natives `sub_824D3CB8` + `sub_825FF700` + `sub_825FFA78` | **5.8** | 2.1 |
| guest spin lock `sub_82615358` (shares its page) | small | **up to 3.2** |
| spring/cloth step `sub_82384A80` (page shared with its family, 3.5) | 0 | **about 2.6** |
| host critical sections (`NxCsEnter`, leave, try) | 0.75 | 1.3 |
| job wrapper `sub_82607D20` | 0.5 | 0.74 |
| time-base reads `sub_825FCFC0` | 0.3 | 0.87 |
| guest allocator pages | under 0.4 | about 0.6-1.1 |
| `BaseHeap::AllocRange` | 0.5 | 0.5 |

Multiply by about 0.84 to get CPU time (35.8 ms of samples = 29.9 ms of CPU on level 2).

### 1.4 What the GPU command thread does (measured by its own timers, build C, ms a frame)

| level | busy | draws + resolves | sync | tex | state | vtx | **uni** | rest: packet decoding |
|---|---|---|---|---|---|---|---|---|
| 0 | 9.0 | 5.94 | 1.12 | 1.91 | 0.41 | 0.42 | **1.74** | about 3 |
| 2 | 9.8 | 5.97 | 1.23 | 1.50 | 0.43 | 0.48 | **1.96** | about 3.8 |
| 5 | 7.6 | 4.85 | 0.88 | 1.48 | 0.34 | 0.40 | **1.42** | about 2.8 |

The vertex constants are uploaded at every draw (447 / 503 uploads a frame), the pixel constants at 80-85 % of them.

### 1.5 Volume

PGO counters, average over 30,133 frames **including menus and loading**: 5.4 M PPC instructions a frame, 1.01 M loads,
0.66 M stores. Jobs are 432 a frame there but 680 / 1092 in gameplay on levels 0 / 2, so scale the counts by about
1.6 / 2.5. That gives 3.5-5 cycles per PPC instruction: **the amount of instructions dominates, not stalls**.
50 % of the instructions are in 29 functions, 95 % in 293, 99 % in 775.

## 2. Hypotheses, in work order

Gains are core-ms a frame, level 0 / level 2.

| # | change | gain | evidence | risk |
|---|---|---|---|---|
| H1 | native box list scan | -5 / -1.7 | measured cost, estimate gain | medium: gameplay |
| H2 | constant upload: run list per shader | -1 / -1 | measured phase, static loop | low |
| H3 | type-0 packets in bulk | -1...-2 both | measured pages (B), static | low |
| H4 | dirty-page scan per draw | -0.6 both | measured phase, estimate | medium: old bugs here |
| H5 | real memory mirrors instead of the fold test | -2...-5 / -3...-8 | static, proven to work in TMNT | high: memory map |
| H6 | guest spin lock | small / -2 | measured upper bound | medium |
| H7 | native spring step `sub_82384A80` | 0 / -2 | measured | medium |
| H8 | LTO + PGO | guess, 5-9 % in a similar port | public report | medium: build |
| H9 | function order, hot code on 2 MB pages | guess | static | low |
| H10 | `AllocRange` scan | -0.4 both | measured page, cause inferred | low |
| H11 | do not draw off-screen sprites | unknown | counted, no share known | high: gameplay if done wrong |
| H12 | small items | -0.3...-0.8 each | mixed | low |

H1-H4 bring level 0 to about 42-43. Level 2 needs H1-H7: 57.7 - 1.7 - 1 - 1.5 - 0.6 - 5 - 2 - 2 = about 44.
That is inside the target with no large reserve, so H8/H9 are the reserve.

### H1. Native box list scan (first, largest certain item)

Chain: `sub_823C3F30` -> `sub_823C3FB8` (two calls) -> `sub_823C4410` for each item -> for type 1 (99 %)
`sub_825FF700` + `sub_825FFA78`, which call `sub_824D3CB8`.

- These natives in `src/guest_hooks.cpp` (223-501) copy every dead stack write of the original. In the ELF they have
  968, 789 and 614 instructions and **5, 1 and 3 FPCR writes**. Each value goes to the guest stack with fold tests and is
  read back at another width (store-forward stall).
- The real work is about 10 float operations: centre = (a+b)*0.5, half = |(b-a)*0.5|, then two range tests per axis.
- `sub_823C3FB8(r3 list {+4 begin, +8 end}, r4 bucket, r5 x int, r6 y int, r7 mask byte, r8 excluded item or 0, r9 flag)`
  walks item pointers, skips by flags at item+4 and by id, tests the shape at item+8 (type at +4: 1 box with corners at
  +8 and +16; 2 `sub_823C5920`; 3 two triangle tests) and returns the item or 0.
- Do: one native at the `sub_823C3FB8` level with type 1 inline. Call the original `sub_823C4410` for types 2 and 3.
  Set FPCR once. Keep the rounding order and the compare form ("not greater", so NaN behaves the same).
- Then rewrite the three shared natives without stack traffic. They have 284, 11 and 8 callers.

**Contract trap (static, checked over 889 call sites).** The game was linked with cross-function optimisation.
114 sites read volatile registers (f1, f7, f8, f10, f11, r4...) after `sub_824D3CB8`; `sub_82600008` reads r4 after
`sub_825FFA78`. A native must not touch a register that the original leaves alone, and must still set every register that
the original sets and a caller reads. For `sub_823C3F30` / `sub_823C3FB8` / `sub_823C4410` no such read was found,
but the check stops at the first branch. Repeat it over the control flow before the contract is reduced.

### H2. Constant upload: the 257-step bit loop

`CopyConstantSpan` (`src/gpu/deko3d_backend.cpp:1917`) tests 256 bits, 8 instructions each, for every upload: about
830-910 uploads x 257 steps = 1.7-1.9 M instructions a frame. This loop is the hottest block of `IssueDraw` in the profile.
The bitmap belongs to the shader and never changes: store the list of runs in `DkShaderObj` once and loop over the runs.
Second step, only if `uni` stays above 0.7 ms: mark the constants dirty only when a value changes
(`WriteRegistersFromMem`, :1365).

### H3. Type-0 packets write registers one at a time

`ExecutePacketType0` (SDK `src/graphics/command_processor.cpp:749`) reads one dword and calls the virtual `WriteRegister`
for each register. The three pages cost up to 3 ms a frame in B (loop 1.0, base function about 1.5, deko override 0.64).
`WriteRegisterRangeFromRing` (:560) already does the bulk form for type-3 packets.

- Do: `if (!write_one_reg) { WriteRegisterRangeFromRing(reader, base_index, count); return true; }`.
- Extend the deko fast path in `WriteRegistersFromMem`: any range without a special register is a plain swap-copy.
  Special = SCRATCH_REG0-7, COHER_STATUS_HOST and the DC_LUT registers (the cases of the switch at :430), and any index
  at or above `kRegisterCount`. Keep the constant dirty marks.
- Unknown: the share of packets with count 1. Count it once in the log; if most are single, make the one-register path
  non-virtual with the same "special" test.

### H4. Dirty-page scan at every draw

`SyncDirtyPages` (:1383) makes 64 group tests and visits each recent region, for about 450-520 draws a frame.
Do: OR the 512 coarse bytes with vector loads first, and keep the recent regions as a short list instead of a scan.
Do not remove the fence or the two-frame "recent" rule: both fix real picture bugs (0.266, grey portrait, green flashes).

### H5. Real mirrors (TMNT `b985e40`)

Each guest load or store outside the stack carries a fold test of 4-5 instructions (`nx_guest_mem.h`), and GCC repeats
the constant every time. TMNT maps the views for real, and the test disappears: -28 % instructions in its ELF (static).
TMNT runs this on the same console, so the system calls are proven; its fps share was not measured alone.

- Source: branch `switch-perf`, `D:\git\dev\renut-wt\tmnt-perf`, commit `b985e40`, `switch/host/memory_nx.cpp` and the
  exit change in `switch_nx.cpp`.
- **Switch 1 only.** `__SWITCH2__` has one heap arena and no such system calls: keep the fold macros there.
- `0x7F000000`: CVHD folds it onto `0xA0000000` exactly as TMNT does (static). The game uses it only for device
  registers (0x7FC8xxxx, 0x7FEAxxxx) through `REX_MM_LOAD/STORE`. Those macros must keep their own route.
- Stores at or above `0xA0000000` must still mark the dirty page, and `0xE0000000` keeps its +0x1000 shift.
- CVHD has extra parts that TMNT dropped (the fence, the coarse map). Keep them.
- Generated code changes, so the old PGO profile no longer fits: run a new `CVHD_PGO=gen` cycle.

### H6. Guest spin lock `sub_82615358`

1273 entries a frame on average, 60 callers, lock word 0x8291CF88. Do: spin on a plain read, use a real pause for `db16cyc`,
then yield after a short limit. Also remove the trailing `dmb` of the guest compare-and-swap when `lwsync`/`isync` follows.
Measure the wait share first: if the time is the locked section itself, shorten `sub_82616648` instead (527 calls).

### H7. Native spring step `sub_82384A80`

One caller (`sub_82383F60`), about 24 nodes, up to 4 neighbours each (56-byte nodes). The original writes a float four times and
loads it as a vector: 3219 store-forward stalls a frame, the most of all functions. A plain float loop with the same order
of operations replaces it. Compare bit for bit with the generated code in the native test.

### H8. LTO with PGO

Public report from another 360 port: +9 % fps. TMNT has `TMNT_LTO=ON` but never measured it on the console.
Try `-flto -fno-fat-lto-objects`, link `-flto=N -flto-partition=balanced`, `-fno-lto` for files with `--wrap`.
Watch the memory of the board; one try, then decide.

### H9. Code placement

.text is 126 MB on 4 KB pages, without order. TMNT recipe: `b5d8f52` (order file), `22066a3` + `0553da5` (hot code on
2 MB pages). The 293 functions of 95 % are enough. Do it after H1-H7, because they change the list.

### H10. `BaseHeap::AllocRange`

Costs 0.5 ms in every gameplay frame. Most likely cause: about 0.7 physical allocations a frame
(`sub_82623EB8` -> `sub_826559D0` -> `MmAllocatePhysicalMemoryEx`), each scans the page table of 131,072 entries from the
top. Do: log the callers once, then start the scan at a hint that a free moves back up.

### H11. Off-screen objects (the owner's idea)

- The game does not skip at job level: 171 of 178 draw jobs and 174 of 178 update jobs a frame reach the object's own code.
  No screen test was found on the sprite path (`sub_82472DC8` -> `sub_82472478` -> `sub_82472688` -> `sub_8261BF30`).
- Half-rate **updates** change collisions, damage and timers. Do not do that.
- Skipping the **draw** of an off-screen sprite is the safe half. It also unloads the small threads and the GPU thread.
- The off-screen share is unknown, so no gain is promised. First a counter at `sub_82472478` against the camera
  rectangle on levels 0 and 2. Continue only when 20 % or more are off screen.

### H12. Small items

`VectorMaskL` table as an aligned constant (0.3-0.5, guess); time-base reads, 6 per job (0.3-0.9, measured upper bound);
`dcbt` as prefetch; the "splat" pattern in codegen (0.4-0.5, estimate); direct `IssueDraw` past `TraceCommandProcessor`
(0.3-0.4, measured page); split the largest draw list of threads A-D (-1.2...-1.5 ms of the serial path, estimate).

### Rejected, do not try again

Higher priority for threads A-D (lost 3-4 fps), third swapchain image (no change), pinned workers, draw merging,
frame generation, half-rate object updates, cache in front of `new`/`delete` (too little in gameplay for its risk).

### Corrected claims

- `sub_825BF680` (2.4-2.8 ms, serial) is probably **not** mainly a memory copy. It looks like serial virtual calls
  (vtbl+8, +16, +20). Do not plan a bulk copy there without a sample.
- The guest function with 286 calls a frame near `NtAllocateVirtualMemory` is the game's own heap, not a system call.

## 3. Brief for Sonnet

**Goal.** Levels 0, 2 and 5: at least 97 % of the frames at or under 17 ms, average 59.5 fps or more, with CPU 1020 and GPU 307.

**Place.** Worktree `D:\git\dev\renut-wt\cvhd-codegen`, branch `codegen` (its paths match the PGO data on the board). First
bring local main in, so that this file is there. Build: `bcb env CVHD_PGO=use bash switch/build.sh`.
SDK changes go only through `switch/sdk-edits.py`.

**Packages.** One package = one commit = one NRO. Do not mix them: a mixed result cannot be read.

| package | content | gate before the next one |
|---|---|---|
| P0 | sampler covers the six small threads (A-D, C77, CC7); log counters: type-0 count-1 share, `AllocRange` callers, off-screen sprites | one run on levels 0 and 2 |
| P1 | H2 + H3 | `uni` under 0.9 ms, GPU Commands busy down by 1.5 ms or more, same picture |
| P2 | H1 | level 0 up by 4 fps or more, native test passes |
| P3 | H5 + new PGO cycle | boots, all three levels, exit to HOME works, fps up on level 2 |
| P4 | H6, then H7 | level 2 |
| P5 | H4, H10 | no picture bugs in portraits and menus |
| P6 | H8, H9 | only when 60 is not reached |
| P7 | H11 | only when P0 shows 20 % or more |

P1 is before P2 because it is small and cannot change gameplay. After P2 and P3, review by Opus before the next package.

**Rules.**

1. Every sampled number here is from build B. Read each function in the current code before you change it.
2. `tests/guest_native_test.py` compares all guest memory and the whole register context today. For the new natives, change it to:
   same guest memory **except the stack below the caller's r1**, same r3, same non-volatile registers, and same value for each
   volatile register that any caller can read (check over the control flow, see the trap in H1). Without this change the
   test forces the slow form again.
3. `edit()` in `sdk-edits.py` prints a warning and goes on when it does not find its anchor. The build of C printed 11 such
   warnings, 6 of them for `pch_h.inja`. Later edits rewrite the same places, so they can be harmless. For P1 and P3 run it on a
   fresh SDK checkout with `STRICT=1`, or show each new edit in the ELF.
4. Each risky package (P2, P3, P4, P5) gets an off-switch file on the SD card during the tests, where that is possible
   at run time. P3 is compile-time: keep build C as the way back.
5. Console runs go through the console queue, in the order old-new-new-old, levels 0, 2, 5, with the self-playing bench.
   Do not change the sys-clk settings of the console. Check the clocks in the log before you compare.
6. No push and no release without the owner's word. No game data and no generated code in the repository.
7. Delete frames, logs and copies after each package. Keep one line of numbers per run in this file.

**Decisions of the owner (not Sonnet's).**

- Release clocks: keep "do nothing when sys-clk runs", or take TMNT's rule (1785 / 768 / 1600 always).
- One run of build C at 1785 / 768 / 1600: shows how far an ordinary player is from 60 today.
- One final run at the stock memory clock.

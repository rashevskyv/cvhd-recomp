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

### 1.2 The budget: total CPU work plus a serial part

Three cores share all threads. Measured in the `busy/frame` lines (two runs per level; W = sum of the threads the line
shows; one or two threads print "no waits seen" and are not in W):

| | level 0 | level 2 | level 5 |
|---|---|---|---|
| B: frame ms / W core-ms | 21.1 / 50.6 | 24.2 / 58.1 | 17.5 / 43.5 |
| **C: frame ms / W core-ms** | **19.6 / 47.5** | **22.3 / 56.3** | **17.3 / 41.0** |
| C: W/3 | 15.8 | 18.8 | 13.7 |
| C: frame minus W/3 (serial part) | 3.8 | 3.6 | 3.6 (includes the wait for vsync) |

- Level 5 is the anchor: it holds 60 (p95 17.3 ms) with W = 41.
- **Target: W about 40 with the serial part as it is now.** (16.67 - 3.6) x 3 = 39.
- **To remove: 7-8 core-ms on level 0, about 16 on level 2.** Or shorten the serial part: 1 ms there is worth 3 core-ms.
- C, by thread: GPU Commands 8.5 / 8.7 / 7.2; big workers 6.5 / 8.5 / 5.7 each; small threads about 2-3 each, **never
  sampled**; Main 2.
- Frames are locked to vsync: a frame of 17 ms costs 33 ms. Judge by p95 and the share under 16.7 ms, not by the mean.
  C today: 77-81 % on level 0, 59-60 % on level 2, 97 % on level 5.

The serial part (trace of B, wall ms, levels 0 / 2): threads A-D 4.2 / 4.6; end of A-D to the first job **4.1 / 3.6**;
job phase 13.9 / 16.7, of it `sub_825BF680` alone 2.8 / 2.5; end 0.3.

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
| 0 | 8.5 | 5.94 | 1.12 | 1.91 | 0.41 | 0.42 | **1.74** | 2.6 |
| 2 | 8.7 | 5.97 | 1.23 | 1.50 | 0.43 | 0.48 | **1.96** | 2.7 |
| 5 | 7.2 | 4.85 | 0.88 | 1.48 | 0.34 | 0.40 | **1.42** | 2.4 |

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
| H0 | shorten the serial part | 1 ms = 3 core-ms | measured spans (B), cause open | medium |
| H13 | no FPU flush-mode switches (`mrs` + `msr fpcr`) | -3 / -3.8 | P1 samples (199 / 249 on the switch), gain estimate | low to medium: VMX denormals |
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

**Sum against the target of about 40.** Level 0: 47.5 - 5 - 1 - 1.5 - 0.6 = 39.4 with H1-H4, about 36 with H5: reachable.
Level 2: 56.3 - 1.7 - 1 - 1.5 - 0.6 - 5.5 - 2 - 2 = **42 with H1-H7: still about 2 short.** Level 2 therefore needs H0,
or H8/H9, on top. These are middle values of estimates, not promises.

### H0. The serial part

Two spans have almost no parallel work: "end of A-D to first job" (3.6-4.1 ms) and `sub_825BF680` (2.5-2.8 ms, serial virtual
calls vtbl+8, +16, +20). It is **not known** which thread works in the first span and on what: it can be Main, the
submit thread (`sub_826268F0` -> `sub_826252B0`, 283 k instructions a frame) or a plain wait. P0 must answer this first. Then:
start the job phase earlier when nothing depends on the span, or split the largest draw list of A-D
(-1.2...-1.5 ms, estimate). The next frame's guest work may not overlap the translation before its data sharing is checked.

### H13. FPU flush-mode switches (found in the P1 samples, before H1 in work order)

- The PPC FPU keeps denormals, the PPC vector unit flushes them. The generated code copies this: it sets or clears the
  flush bits of the ARM FPCR before float work (90974 `msr fpcr` in the ELF of `8184c93`). The samples on those
  instructions are 3.82 (level 0) and 4.28 (level 2) core-ms a frame, all in the four job workers.
- New rule: the flush bits in FPCR stay 0. The cached word `ctx.fpscr.csr` still changes as before. The file
  `sdmc:/switch/cvhd/fpcr` brings the old rule back in the same NRO.
- Not bit-exact: VMX float instructions now see and make denormals. Never fix the bits at 1 (`lfs`/`stfs` of small
  integers would turn into 0).
- PGO: keep two volatile `asm` statements in each flush switch, no C `if`, and no moved line in `context.h`.
- Stop rule: a gain below 1.5 core-ms on both levels means the default goes back to the old rule.

### H1. Native box list scan (largest certain item)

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

**Contract trap (static).** The game was linked with cross-function optimisation: 114 call sites read volatile registers
(f1, f7, f8, f10, r4...) after `sub_824D3CB8`, and `sub_82600008` reads r4 after `sub_825FFA78`. In our build only
the registers that stay in `ctx` can cross a call: r1, r3-r10, r13, f1-f13, v1-v13 (the others are locals).
So a native must leave alone each of these that the original leaves alone, and must set each one that the original sets and
a caller reads. For `sub_823C3F30` / `sub_823C3FB8` / `sub_823C4410` no such read was found, but the check was a
straight-line scan of r4-r12 and f0-f13 up to the first branch. **Not covered:** v registers and code after a branch.
Repeat it over the control flow before the contract is reduced.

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
  Special (full list of the function, :420-548) = SCRATCH_REG0-7, COHER_STATUS_HOST, DC_LUT_RW_INDEX, DC_LUT_SEQ_COLOR,
  DC_LUT_PWL_DATA, DC_LUT_30_COLOR, and any index at or above `kRegisterCount`. Keep the constant dirty marks.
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
(0.3-0.4, measured page).

### Rejected, do not try again

Higher priority for threads A-D (lost 3-4 fps), third swapchain image (no change), pinned workers, draw merging,
frame generation, half-rate object updates, cache in front of `new`/`delete` (too little in gameplay for its risk).

### Looked at, no package

Host critical sections cost 0.75 / 1.3 ms, but `nx_cs.h` already has the short path (one compare-and-swap in, one exchange
out). The way down is fewer locks: about 1600 `new`/`delete` pairs a frame take them, for example one per sprite in
`sub_82472478` (296 a frame). Look at it again only if level 2 stays short after H7.

`FlushDirtyPages` (`switch/host/memory_nx.cpp`; the Vulkan renderer of Switch 2, not deko3d) can lose a mark: the GPU
thread clears a coarse byte while a guest thread marks the fine bytes of that region. Old code, found by the review of
P1b, not reproduced. The one range mark of the packer makes such a hit cost a whole buffer instead of its last page.
If Switch 2 shows old vertices, fix it there (rescan recent regions, as deko3d does), not in the packer.

SDK bug on ARM, old, found by the review of H13: `FPSCRRegister::HostToGuest` (`rex/ppc/context.h`) has the x86 order,
so `mffs` returns rounding modes 2 and 3 swapped. Guest code that saves the mode and writes it back gets the opposite
direction. 11 guest functions use `mtfsf`. Fix it apart from a speed package: a table per platform, and test modes 0-3.

### Corrected claims

- `sub_825BF680` (2.4-2.8 ms, serial) is probably **not** mainly a memory copy. It looks like serial virtual calls
  (vtbl+8, +16, +20). Do not plan a bulk copy there without a sample.
- The guest function with 286 calls a frame near `NtAllocateVirtualMemory` is the game's own heap, not a system call.

## 3. Brief for Sonnet

**Goal.** Levels 0, 2 and 5: at least 97 % of the frames at or under 16.7 ms in the bench report, p95 at or under 17.4 ms, with CPU 1020 and GPU 307.
(Level 5 in build C is almost there: 96.6-96.7 %, p95 17.3 ms.)

**Place.** Worktree `D:\git\dev\renut-wt\cvhd-codegen`, branch `codegen` (its paths match the PGO data on the board). First
bring local main in, so that this file is there. Build: `bcb env CVHD_PGO=use bash switch/build.sh`.
SDK changes go only through `switch/sdk-edits.py`.
The generated code with the PPC listing in comments is only on the board: `ssh bc250`,
`~/ports/cvhd-recomp@cvhd-codegen/src/generated/default/*.cpp` (`DEFINE_REX_FUNC(sub_XXXXXXXX)`); the patched SDK is in
`~/ports/cvhd-recomp@cvhd-codegen/rexglue-sdk`. Never copy the generated code into the repository.

**Packages.** One package = one commit = one NRO. Do not mix them: a mixed result cannot be read.

| package | content | gate before the next one |
|---|---|---|
| P0 | sampler covers the six small threads (A-D, C77, CC7); log counters: type-0 count-1 share, `AllocRange` callers, off-screen sprites; which thread runs between the end of A-D and the first job, and on what | one run on levels 0 and 2 |
| P1 | H2 + H3 | `uni` under 0.9 ms, GPU Commands busy down by 1.5 ms or more, frame time not worse, same picture |
| P1b | faster vertex packer `sub_8261B130` (H0 answer, section 4) | native test passes; fewer packer samples; level 2 fps up |
| P1c | H13 | rule test passes; against the same NRO with the file `fpcr`: W down by 2.3 (level 0) and 2.6 (level 2) or more; same picture |
| P2 | H1 | level 0: W down by 4 or more and the share under 16.7 ms up; native test passes |
| P3 | H5 + new PGO cycle | boots, all three levels, exit to HOME works, fps up on level 2 |
| P4 | H6, then H7 | W on level 2 down by 3 or more |
| P4b | H0, by the answer from P0 | serial part down by 1 ms or more |
| P5 | H4, H10 | no picture bugs in portraits and menus |
| P6 | H8, H9 | only when 60 is not reached |
| P7 | H11 | only when P0 shows 20 % or more |

P1 is before P2 because it is small and cannot change gameplay. After P2 and P3, review by Opus before the next package.

**Rules.**

1. Every sampled number here is from build B. Read each function in the current code before you change it.
2. `tests/guest_native_test.py` compares all guest memory and the whole register context today. For the new natives, change it to:
   same guest memory **except the stack below the caller's r1**, same r3, and same value for each register that can cross a
   call (the list in H1) and that a caller can read. Without this change the test forces the slow form again.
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

## 4. Results

### 4.1 Console runs

CPU 1020 / GPU 307 / memory 2131 MHz, self-playing bench, sampler off. Each cell: run 1 / run 2, or one value when
both runs gave the same. No audio underrun during play, no dropped frame, no crash. `busy` and `uni` are the GPU command
thread. The share of frames is the bench line `<=17 ms`.

| build | level | fps | frames <= 16.7 ms, % | `busy` ms | `uni` ms |
|---|---|---|---|---|---|
| C `a0317db` | 0 | 50.2 / 50.9 | 77.4 / 80.8 | 9.42 / 9.32 | 1.82 |
| C | 2 | 43.2 / 43.3 | 59.0 / 60.0 | 9.75 / 9.63 | 2.07 |
| C | 5 | 59.3 | 96.6 / 96.7 | 7.86 | 1.47 |
| P0 `ef63881` | 0 | 51.4 / 51.0 | 82.0 / 81.8 | 9.33 / 9.40 | 1.84 |
| P0 | 2 | 43.6 / 43.4 | 61.5 / 61.1 | 9.75 / 9.69 | 2.14 / 2.07 |
| P0 | 5 | 59.7 / 59.6 | 98.6 | 7.96 | 1.50 / 1.55 |
| **P1 `eb3c379`** | 0 | **56.4 / 56.2** | 92.2 / 91.7 | 6.63 / 6.50 | 0.20 |
| P1 | 2 | **46.2 / 46.1** | 69.4 / 69.1 | 6.62 / 6.57 | 0.21 |
| P1 | 5 | 59.8 | 98.6 / 99.1 | 5.68 | 0.17 |
| **P1b `8184c93`** | 0 | **59.7 / 59.0** | 98.7 / 98.3 | 6.44 / 6.62 | 0.18 / 0.20 |
| P1b | 2 | **50.1 / 50.4** | 79.4 / 80.1 | 6.68 | 0.22 / 0.21 |
| P1b | 5 | 59.9 | 99.0 / 99.2 | 5.63 | 0.16 |
| **P1c `a9f019f`**, new rule | 0 | **59.8 / 59.9** | 99.0 | 6.44 / 6.39 | 0.19 |
| P1c, new rule | 2 | **55.1 / 56.1** | 90.4 / 92.0 | 6.85 / 6.63 | 0.23 / 0.21 |
| P1c, new rule | 5 | 60.0 | 99.3 | 5.66 | 0.16 |
| P1c with the file `fpcr` (old rule) | 0 | 59.8 | 98.8 / 99.0 | 6.53 / 6.42 | 0.19 |
| P1c, old rule | 2 | 50.5 / 50.3 | 80.2 / 79.9 | 6.65 / 6.58 | 0.21 |
| P1c, old rule | 5 | 59.9 | 99.4 | 5.70 | 0.16 |
| P1b again, in the P1c series | 0 | 59.8 | 99.2 / 99.1 | 6.42 / 6.47 | 0.18 |
| P1b again, in the P1c series | 2 | 50.3 / 50.6 | 79.9 / 80.4 | 6.63 / 6.57 | 0.21 |
| **A `76884bd`**, mode all | 0 | 59.9 | 99.2 | 6.33 | 0.18 |
| A, all | 2 | **60.0 / 59.9 / 59.9** | 99.2 / 99.2 / 99.3 | 6.44 / 6.39 / 6.35 | 0.21 |
| A, all | 5 | 60.0 | 99.3 | 5.68 | 0.16 |
| A, all, 30 s each | 1, 7, 8 | 60.0 | 99.5 / 98.9 / 99.2 | 5.96 / 6.48 / 4.27 | 0.17 / 0.18 / 0.10 |
| A, all, second series | 0 | 59.9 / 59.9 | 99.0 / 99.1 | | |
| A, all, second series | 1 | 59.9 / 60.0 | 99.2 / 99.3 | | |
| A, all, second series | 5 | 60.0 / 60.0 | 99.2 / 99.1 | | |
| A, all, second series | 7 | 59.8 / 59.9 | 98.9 / 98.9 | | |
| A, all, second series | 8 | 60.0 / 60.0 | 99.0 / 99.0 | | |
| A, base (all three off) | 0 | 59.8 | 99.0 | 6.46 | 0.18 |
| A, base | 2 | 55.5 / 55.5 | 91.1 / 91.2 | 6.66 / 6.62 | 0.21 |
| A, lock only | 2 | 59.9 | 99.1 | 6.37 | 0.21 |
| A, batch order only | 2 | 57.5 | 95.1 | 6.60 | 0.21 |

**P1c passes the H13 gate.** Against the same NRO with the old rule, W is 3.6 core-ms less on level 0 and 3.9 on level 2.
The new rule stays the default. 18 screenshots show no difference in shapes and effects; hair, cloth and chains are too
small at this camera to judge. One old-rule shot of level 2 (70 s) shows the chest as a white shape with the chest's
outline: probably the game's own flash, not checked. The audio counter has 16-24 underruns in every log, P1b too; all of them are
from the start and the counter does not move during play. Sampled runs (levels 0 / 2): new 59.9 / 56.0 fps, old
59.7 / 50.4.

P1 passes its gate. P1b passes its gate: no broken sprite in the screenshots, no crash. In the P1b series P1 ran again
and gave 56.9 / 56.6, 45.9 / 46.2 and 59.9 / 59.8 fps. **60 fps is not reached on level 2** (level 0 is near it).

W (mean `sum` of the `busy/frame` lines in the counted part), mean of two runs:

| | level 0 | level 2 | level 5 |
|---|---|---|---|
| P1: frame ms / W core-ms | 17.6 / 48.8 | 21.7 / 60.5 | 16.7 / 43.4 |
| P1b: frame ms / W core-ms | 16.9 / 46.1 | 19.9 / 55.5 | 16.7 / 40.2 |
| of W, P1b: GPU thread / main / four job workers / small threads | 6.5 / 1.8 / 25.0 / 12.9 | 6.7 / 2.0 / 34.0 / 12.8 | 5.6 / 1.7 / 21.9 / 11.0 |
| P1c, new rule: frame ms / W core-ms | 16.7 / 42.2 | 18.0 / 51.4 | 16.7 / 38.5 |
| of W: GPU thread / main / four job workers / small threads | 6.4 / 1.8 / 21.5 / 12.6 | 6.8 / 2.1 / 29.9 / 12.8 | 5.7 / 1.7 / 20.1 / 11.0 |
| P1c, old rule: frame ms / W core-ms | 16.7 / 45.8 | 19.9 / 55.3 | 16.7 / 40.4 |

The packer change took its W from the small threads (17.4 to 12.8 on level 2). On level 2, 4.7 core-ms less gave a
frame 1.8 ms shorter (0.38 ms for 1 core-ms). Level 2 still needs 3.2 ms: about 8.5 core-ms at that rate, and more to
keep 97 % of the frames under 16.7 ms.

### 4.2 What P0 showed

- **H0.** The job-free time (7.5 / 7.3 ms a frame on levels 0 / 2) is mostly **not serial**. Four guest threads work in
  parallel in the vertex packer `sub_8261B130` (1.7-2.3 ms each), 59-69 % of their samples. So 1 ms there is not worth
  3 core-ms: the lever is the cost of one vertex.
- **Packer samples** in 198 frames (levels 0 / 2): P0 292 / 343 (about 4.7 / 5.3 core-ms a frame), P1 261 / 311.
  On level 0 (P0) 35 % were in the five guest stores, 22 % in the loads and the loop top, 18 % in the normal math.
- **H10.** `AllocRange`: 0.45 ms a frame, 470-580 us a call.
- **H3.** Type-0 packets: about 35 % write one register; 10.2-10.8 registers a packet.

### 4.3 Level 2 after H13: plan and package A

**Target.** 97 % of the frames of level 2 at or under 16.7 ms. P1c gives 90.4-92.0 %. About 2 ms of frame must go, and
the 10 ms convoys must go.

**Two causes found in the P1c traces (197 frames of level 2):**
- Convoys: 7 groups, 7.9-10.1 ms each. A worker holds the guest lock `0x8291CF88` (`sub_82615358`) and walks the page
  table in `BaseHeap::AllocRange`. The scheduler takes it off the core for a 10 ms slice. The other workers spin.
- Draw tail: batch 0 of the draw pass starts last and ends last in 197 of 197 frames. Its first item is the strip mesh
  `sub_823BD910`, about 1.05 ms. The tail is 1.57 ms.

| package | content | gain, level 2 (calculated) | gate |
|---|---|---|---|
| A1 | native spin lock; free-page search over a bitmap | -0.45 ms, convoys gone | at most 1 convoy group in 197 frames, 3 runs; `AllocRange` under 0.1 ms a call; no hang |
| A2 | batch 0 of the draw pass first | -0.85 ms | draw tail under 0.5 ms; level 0 not slower; same picture |
| B | H1 natives | -0.2 ms | W down 0.4 or more |
| C | native draw work: jelly constants, sprite texture key, strip colours once a row | -0.75 ms | draw pass down 1.2 core-ms; same picture |
| D | H7, only if A + B + C stays under 98 % | -0.25 ms | W down 0.5 or more |

Gate for A1 + A2 together: level 2 at 97 % or more in two runs, mean 16.8 ms or less, longest frame 35 ms or less
(target). Stop and measure before B.

How the trace gates are counted (the same way for every claim order; one trace is 198 frames):
- Convoy: overlapping worker jobs that take over 4 ms of wall time and under 2.5 ms on a core, merged into one group of
  7 ms or longer. Level 2 traces of P1b and P1c have 3-10.
- Draw tail: end of the last draw chunk of the last worker, minus the same end of the second-last worker. P1c gives
  1.47-1.61 ms on level 2 and 0.14-0.16 ms on level 0.
- W of a build with the native lock is not comparable with W of the game's lock: the new lock counts its sleeps as
  waiting. Judge package A on the share of frames, the mean and longest frame, and the convoys.

**Package A passes its gate on level 2, at memory 2131 MHz and handheld only.** 17 runs, no crash, no hang. Levels 0, 1,
5, 7 and 8 are at 59.9-60.0 fps too. Trace gates, level 2 (mode all / base / lock only / order only):
- Convoy groups: **0** in three traces / 4-5 / 0 / 9.
- `AllocRange`: **13-15 us** a call / 445-560 / 417 / 487. The bitmap does this, not the lock.
- Draw pass tail: **0.27-0.30 ms** / 1.53-1.56 / 1.56 / 0.26. Wall time of the draw pass 3.30-3.36 ms / 5.3 / 4.34 / 4.44.
  Batch 0 first gives about 1 ms of margin here, which vsync hides in the fps: lock only is 59.9 fps too.
- `checkpages`: 0 differences on levels 0 and 2 (the rex logs carry warnings, so an error line would be there). No error
  line in any rex log. The audio underruns (20-24) are from the start and do not move during play.

**Package A, code and review.** `3d3c1cb` (lock, batch order), `76884bd` (bitmap). Off files:
`slowlock`, `oldorder`, `oldpages`; `checkpages` compares both page searches. Tests: hook differential test on aarch64,
lock test with 4 threads, 1.8 million page searches against the SDK loop. An Opus review found no proven defect.
Open points:
- With batch 0 first, two sprites of one layer with the same depth can swap. Most object sprites get their own depth
  from the object slot; a few classes use a constant. Compare screenshots with and without `oldorder`.
- The yield stage of the lock does not give core 0 to a lower-priority owner: the main thread could spin about 0.5 ms.
  Nothing shows that the main thread takes this lock.
- A second run of `sdk-edits.py` on an already edited SDK prints one more "anchor not found" warning (section 44 sits
  inside an older edit). Harmless unless `STRICT=1`.

### 4.4 What the package A series does not prove

Two Opus agents checked the pictures and attacked the claim. "60 fps reached" is **not** proven yet. Three blockers:

1. Memory ran at 2131 MHz. Stock is 1331 handheld. The source is the global profile `[A111111111111111]` in
   `sdmc:/config/sys-clk/config.ini` (all four handheld values and `docked_mem`).
2. No docked run. No number for 1080p.
3. The bench hardly plays. The hero stays in the first room and strikes the air. The numbers describe the start of
   a level, not the level. No boss, crowd, death, stage end, second stage load, pause, sleep or HOME.

Closed by the second series (10 runs, 90 s, two on each of levels 0, 1, 5, 7, 8; no crash, no error line): all six
levels are at 59.8-60.0 fps with 98.9 % or more of the frames in time **at their start**. Levels 1 and 7 are as heavy
as level 2 (W 44-46). 12 screenshots of levels 1, 5, 7 and 8 show nothing wrong. Late seconds: 2-13 of 89.

Also say with any claim:
- A new install runs at **30 fps** (`switch/host/nx_menu.cpp:31`). The player sets FRAME RATE to 60.
- Without sys-clk the port raises the clocks to 1785 / 768 / 1600 by itself (`switch_nx.cpp`, `raise_clocks()`). No
  build of this study was measured there.
- Only Soma, no DLC, normal difficulty.
- Late frames remain: 4 to 9 of 89 counted seconds hold a frame over 20 ms on levels 2 and 5, 13 of 90 on level 0.
  Longest 34 ms.
- The first 10 s after entry are not counted, and they are worse: the lowest second is 47-57 fps.
- The 60 fps on level 2 needs the new lock. With all three changes off the same NRO gives 55.5.
- The wait loop of the lock has no limit and no log line, so a lock that is never released would freeze the game
  silently (by reading, not seen). Add one log line for a wait over 1 s in the next build.

**Pictures.** No swapped, missing or flickering sprite between `all` and `base` (levels 0 and 2, shots 1.3 s apart, so
frame-to-frame flicker cannot be seen). Treasure chests turn solid white in single shots, in both modes. This is older
than the speed work: a crop of 2026-10-31 already has it. So it is not from P1, P1b, P1c or A. The cause is not proven
(game effect or an old port fault; no reference picture of the original).
Sheets: `E:\conker-data\cvhd-ab\A\picture\`.

**Decisions of the owner, open.** What "stable 60" means (recommended: 98 % of the frames); one final run at the stock
memory clock; the default FRAME RATE after that; what to give up if the sum stays short (visual shortcuts, about 96 %,
or higher clocks on level 2).

### 4.5 Build R: away from the start, and the three camera views

R = `0.380.e7180cf`: A, plus the bench words `roam` (walk through the level) and `zoom` (next camera view at 40 and
70 s), plus one log line for a lock wait over 1 s. Handheld, CPU 1020 / GPU 307 / memory 2131. 6 runs: no crash, no
hang, no error line, no lock wait over 1 s, audio underruns 20-24 as in A. Logs: `E:\conker-data\cvhd-ab\R\`.

| run | level | fps | frames <= 17 ms, % | longest, ms |
|---|---|---|---|---|
| control, old walk, 90 s | 2 | 60.0 | 99.4 | 33 |
| control, old walk, 90 s | 0 | 59.9 | 99.2 | 33 |
| `roam`, level ended at 104 s | 0 | 59.8 | 98.1 | 50 |
| `roam`, level ended at 134 s | 1 | 59.7 | 98.8 | 33 |
| `zoom`, 90 s | 0 | 59.9 | 98.8 | 34 |
| `zoom`, 90 s | 7 | 59.5 | 98.4 | 34 |

`zoom` by view, 30 s each (fps / frames in time). The order on this port: middle (start), close, whole castle.

| view | level 0 | level 7 |
|---|---|---|
| middle | 59.9 / 99.2 | 59.9 / 99.2 |
| close | 59.9 / 99.1 | 59.8 / 99.1 |
| whole castle | 59.7 / 98.1 | **58.6 / 96.9** |

- **The whole-castle view of level 7 is under 98 %.** It is the weakest spot measured so far.
- `roam` leaves the start room on both levels, but it sees little of them: 2-3 rooms. On level 1 the hero stops at a
  wall. Both levels ended early (scene 12) with the HP falling; the log does not say why.
- The stock-memory run moves from A to R: the control of R matches A.

### 4.6 All six levels, and why the whole-castle view costs GPU time

Build R, `90 zoom`, one run per level (same clocks). Each cell: fps / frames in 17 ms, % / GPU ms per frame.

| level | middle view | close view | whole castle |
|---|---|---|---|
| 0 | 59.9 / 99.2 / 11.7 | 59.9 / 99.1 / 11.4 | 59.7 / 98.1 / 14.2 |
| 1 | 60.0 / 99.2 / 11.3 | 60.0 / 99.2 / 10.7 | 59.9 / 99.1 / 13.1 |
| 2 | 60.0 / 99.1 / 11.1 | 60.0 / 99.2 / 10.1 | **55.5 / 91.1 / 15.1** |
| 5 | 60.0 / 98.8 / 10.9 | 60.0 / 99.4 / 10.4 | 59.9 / 98.8 / 13.0 |
| 7 | 59.9 / 99.2 / 11.2 | 59.8 / 99.1 / 10.9 | **58.6 / 96.9 / 14.5** |
| 8 | 59.9 / 99.1 / 11.0 | 60.0 / 99.3 / 10.4 | 60.0 / 98.6 / 12.1 |

- **Level 2 is the weakest, not level 7** (4.5 said 7 before the other levels were measured).
- In the whole-castle view of levels 0, 2 and 7 the GPU never idles. Between the end of one scene and the start of the
  next lies a fixed **2.35 ms** (median equals minimum). So the scene has about 14.3 ms, not 16.67. That time is mostly
  the present pass (inferred from the order of the commands; build U measures it).
- **Mip maps are not the cause.** Trace build T: the sprite textures have mip filter 2 (base level only), so the game
  itself samples no mips. In this view the game draws the castle layers from its own half-size images.
- Level 7, middle view against whole castle (one traced frame each): sprite draws 352 and 364, **visible** 119 and 354,
  visible sprite pixels 0.069 and 0.071 screens, vertices 27928 and 2993. The layers are three meshes in the middle
  view and three full-screen quads in the whole-castle view; the mesh coverage is not known.
- Candidate, not measured: a cost per visible small sprite draw (+235 draws against +3.3 ms).

Build U measures it: the present pass fetches once in handheld and skips the overlay maths outside its box; the log
gets the present pass's own GPU time; a traced frame gets a time per draw, clear and resolve.

- The two layer quads of the whole-castle view read the guest's mip level 1 (base address 0, mip addresses
  `0x15760000` and `0x12578000`). They have their own cache keys and are not uploaded again each frame (staging
  4-33 KB a frame in build T).
- A review found that `dkQueuePresentImage` decompresses the whole 1920x1080 swap image after the present pass.
  Build U times that wait as `drain` (in `dk time/s` and as `step drain`). `gpu` still includes it: the scene alone
  is `gpu − drain`. A `drain` near 0 where the GPU idles does not mean the decompress is free.
- The file `sdmc:/switch/cvhd/swapplain` turns the swap image compression off. Compare `present + drain` and the
  level 2 whole-castle view with and without it.

### 4.7 Build U: the cheaper present pass reaches the cap on levels 2 and 7

`90 zoom`, same clocks as 4.6 (memory 2131 MHz, forced by sys-clk), handheld, bench start area, one run per
configuration. Cells: fps / frames under 17.5 ms, % (a CPU-side sample) / GPU ms. The three views are the windows
10-40 s, 40-70 s and 70-100 s; the first 10 s are not counted and are worse.

| build, level | middle view | close view | whole castle |
|---|---|---|---|
| U, 2 | 59.9 / 99.3 / 11.1 | 59.9 / 99.2 / 10.1 | 60.0 / 99.3 / 15.0 |
| U `swapplain`, 2 | 59.9 / 99.2 / 11.1 | 59.9 / 99.4 / 10.1 | 60.0 / 99.3 / 15.0 |
| U, 7 | 59.9 / 99.1 / 11.2 | 60.0 / 99.3 / 10.9 | 59.9 / 98.9 / 14.3 |
| U `swapplain`, 7 | 60.0 / 99.2 / 11.2 | 59.9 / 98.7 / 10.9 | 59.9 / 99.0 / 14.4 |

- The present pass costs 0.87 ms (1.05 ms with `swapplain`). The decompress of a compressed swap image comes on
  top (0.1-0.25 ms, outside the `present` stamps; `drain` shows 0.25-0.27 ms in saturated windows of level 7).
  So `swapplain` and the compressed swap cost about the same. The switch is not needed.
- The scene's own GPU time did not change (R 15.03 ms, U 15.00 ms on frames that start after an idle gap). The GPU
  work after the scene fell from 2.35 to 0.90 ms.
- At memory 2131 MHz the whole castle is **at the cap**: about 0.5-0.7 ms left on level 2, 1.1-1.3 ms on level 7.
  At stock memory (1331 MHz handheld) nothing is measured.
- **White chests** in U's level 2 whole-castle view: the same chest is white at one moment and normal at another in an
  older build (P1c). It is most likely the game's blink, not yet proven (build V takes a burst of screenshots).

**Late frames** (about 0.5 % in U and V) are single frames. They do not follow the GPU time or the draw load of their
second. In the seven frame-chain traces of package A (200 frames each), two frames took 33 ms. In both, the command
thread was off the CPU for 11-13 ms outside a traced wait; what it waits for is not known. In build W's six traces
(198 frames each), 2 of 1188 frames take over 17.5 ms: 20.4 and 21.0 ms, each followed by a 12.6-13.7 ms frame.
Build Y, levels 2 and 7: 1 of 396 (18.7 ms, then 14.7 ms).

**Resolves cost 5.1 ms of every traced frame**, and most of it copies nothing. The game clears its two effect layers
(1024x600, twice each) and one full-screen surface and copies them before any draw: r0 1.04 ms (1920x1080), r1-r4
0.57 ms each. Commit `8929f0e` (build V) tracks which parts of a colour image are one colour (`FlatRegion`); such a
resolve fills its destination once and then does nothing.

**Build W** added the barriers that a review asked for, and a skip of the composite draws of the two empty layers
(PS `430B7499374DB49F`, about 0.96 ms). **The skip never fired on the console**: W's traced frames still hold both
composite draws, and the log did not print the alpha blend factors or the flat state, so the failing term is not
known. Build X prints every term once. The 0.96 ms is not gained yet. W on all six levels, one run each: 59.9-60.0
fps; frames under 17.5 ms: level 0 98.9 %, 1 99.2 %, 2 98.2 %, 5 99.4 %, 7 98.8 %, 8 99.0 %.

The bench never draws into the two effect layers. The paths "layer in use, then empty again" never ran on the
console; an effect that covers the screen must be checked by eye.

### 4.8 Builds X and Y: an empty layer becomes an alpha-only clear

- X printed the terms. The composite blends colour with SrcAlpha / InvSrcAlpha and alpha with One / Zero. An empty
  layer keeps the colour, but it sets the target's alpha to 0. The draw does work, so W was right not to skip it.
- Y (`8a7c597`) clears only the alpha channel instead, when the three vertices cover the viewport (`IsViewportRect`).
- Gate on level 7: the traced frame has two `empty layer, alpha cleared` lines; the front picture matches X.
- GPU ms per frame, W then Y, one run each:

| level | middle view | close view | whole castle |
|---|---|---|---|
| 2 | 7.73, 7.34 | 6.70, 6.31 | 11.77, 11.25 |
| 7 | 7.88, 7.49 | 7.51, 7.10 | 10.99, 10.60 |

- So Y saves 0.4-0.5 ms of GPU time. Frames in 17 ms (whole run): level 2 98.2 then 99.2 %, level 7 98.8 then 98.9 %.
  One run each does not show a change in stability. Fps mean 59.9 on levels 2 and 7 and in `120 roam 0`.
- CPU times did not change.
- Picture: the zoom shots show the same layers and effects as W; roam on level 0 shows no black area or lost effect.
  Some shots show chests as white squares. Base build A shows the same, so these changes did not cause it.
- Not run on Y: levels 1, 5, 8, and 1080p docked. "Layer in use, then empty again" still never ran on the console.
- A `dk_trace` run holds the picture still for about a minute while it writes 200+ images. Tell the user first: on Y's
  first run it looked like a hang and the game was closed.

### 4.9 Build Z: the port asks for handheld memory 1600 MHz

- Z (`891553f`) asks apm for configuration `0x00020001` (CPU 1020, GPU 307.2, memory 1600) in `raise_clocks()`.
  Without sys-clk the port already set memory 1600 through clkrst, together with CPU 1785 and GPU 768.
  With sys-clk and no memory override it set nothing, so memory stayed at 1331.
- The test forced memory to 1600 with a temporary per-title sys-clk section, restored after it (crc32 436ed680).
  So the run does not prove that the apm request alone gives 1600 MHz. The sys-clk log shows `0x00020001` at the
  start of all six runs, so the request is applied.
- All six levels, `90 zoom`, one run each, frames in 17 ms (and fps mean), Z at 1600 against the same level at 2131
  (W; Y on levels 2 and 7):

| level | Z, 1600 MHz | 2131 MHz |
|---|---|---|
| 0 | 98.9 % (59.9) | 98.9 % (59.9) |
| 1 | 98.7 % (59.3) | 99.2 % (60.0) |
| 2 | 99.1 % (59.9) | 99.2 % (59.9) |
| 5 | 98.3 % (60.0) | 99.4 % (60.0) |
| 7 | 98.5 % (59.9) | 98.9 % (59.9) |
| 8 | 99.3 % (60.0) | 99.0 % (60.0) |

- Cost of 1600 against 2131 on the same GPU code (Y and Z, levels 2 and 7): GPU +0.07 to +0.17 ms a frame; busy
  time of all threads +1.8 to +3.0 ms (workers most, command thread +0.3 to +0.5, main thread +0.06 to +0.21).
  Three cores share that sum, so it is not frame time. Memory read latency 130 ns at 2131, 158 ns at 1600.
- Level 1 lost its fps to 14 frames of 50 to 100 ms (mostly 83), in which the command thread stood still in the
  texture phase or the swap. Memory 1600 is not needed for this: V at 2131 had the same on level 5, and old builds
  had single runs like it. Cause open. Candidates, both SD card access on the command thread: `Log()` calls
  `fflush` on every line, and `ReadFpsMode()` calls `unlink` and `access` every 60 swaps.

### 4.10 The 83 ms frames: SD card access on the threads that draw and run the game

- Seconds with a frame over 40 ms go with `Log()` lines for new textures, shaders and images in the same second:
  Z level 1 had 0 of 5 seconds with no such line, 4 of 40 with 1-4, 11 of 54 with 5-19, 5 of 10 with 20 or more.
  V level 5: 0 of 15, 4 of 32, 9 of 44, 6 of 11. The other Z runs wrote as many lines and had almost no long
  frames, so the card is slow only in some launches. This is a correlation, not a proof.
- The test harness is not the cause: the only console call during the Z level-1 bench was one Capture press, about
  46 s after level entry. Frames over 34 ms came 6, 6 and 2 in the three 30 s parts; the first part had no call.
- Three writers on the GPU command thread: `Log()` (`fflush` of `cvhd_log.txt` for every line), the SDK's log
  (`flush_on(info)`, so each `cp/s:` line, twice a second, went to `cvhd_rex_log.txt`), `ReadFpsMode()`.
- Fix (`c7b7a56` and the next commit): stdout and stderr are a memory buffer that the log thread writes and fsyncs
  twice a second; the SDK's file loggers are spdlog async loggers; `vblank60` is read once at start and
  `record_now` by the log thread. The log thread prints `[nx] log: N card writes in 2 s, longest M ms`.
- What the fix gives up: the SDK log's lines still in the queue can be lost at a fault (the crash paths wait 100 ms
  for them); the ImGui log console gets no lines on Switch.
- Review (Opus, three agents) found no blocker. The log worker runs at priority 0x3B and cannot preempt the GPU
  command thread (0x28). Still on that thread, older than this change: the first use of each shader reads its file
  (`LoadDksh`), and closing the settings menu writes `settings.txt` under the mutex the present pass takes.
- Console, the same day, `90 zoom`, levels 1 and 5, CPU 1020 / GPU 307 / memory 2131 MHz:

| build | launches | fps mean | frames in 17 ms | longest frame | measured 1 s windows with a frame over 20 ms |
|---|---|---|---|---|---|
| Z (`891553f`) | 4 | 60.0 | 98.7 to 99.3 % | 33 to 34 ms | 13 of 356 |
| AB (`971f72d`) | 6 | 60.0 | 99.1 to 99.9 % | 17 to 18 ms | 0 of 534 |

- So AB dropped no frame in the measured 90 s of six runs; every Z run dropped at least one. The long 83 ms frames did
  not come in the Z runs that day, but the single dropped frames did, and they are gone too.
- Card writes of the log thread in the measured 90 s: 9 to 17 ms at most. Before the level they reached 148 ms. The
  SDK log files have about as many lines as with Z, so there is no sign that the async log lost any.
- Levels 0, 2, 7 and 8 with AB, one launch each, same clocks: 60.0 fps, 99.1 to 99.5 % of the frames in 17 ms,
  longest 17 to 18 ms. So all six levels have no dropped frame in the measured 90 s.
- The first 10 s after level entry are outside that measure. With AB the longest frame there is 17 to 18 ms on levels
  0, 2, 5, 7 and 8. Level 1 still has one second there with a 49 to 66 ms frame (3 of 3 launches; Z had 33 to 50 ms
  that day). V and W had 50 ms there too, so the log change did not add it. The log of that second shows many textures
  used for the first time. Cause not measured.
- What this does not show: the bench walks and strikes near the start of a level. It meets no boss and no crowd
  deeper in the level. Memory 1600 MHz with AB and docked 1080p are not measured.

### Build AC: memory 1600 MHz, no overclock

- Since `619ebaf` the port raises only the memory clock, to 1600 MHz at most. The CPU stays at 1020 and the GPU at 307 MHz
  in handheld mode. A sys-clk profile that names memory wins. The older text in this file about 1785 / 768 is history.
- Console, 2026-12-31, AC (`42c7729`), handheld, the four `handheld_*_mem=2131` lines removed from sys-clk for the
  test and restored after it (crc32 436ED680). `90 zoom` on levels 1, 5, 0, 2, 7, 8, 1, 1, then two level 1 runs.
  All ten runs: CPU 1020, GPU 307, memory 1600 MHz; 60.0 fps; no crash. The nine runs without a trace have no window
  with a frame over 20 ms in the measured 90 s.
- Level 1 entry hitch: still there. One frame of 34 to 66 ms in the first 10 s (runs 1, 7, 8, 9, 10).
- Run 10 (`dk_trace` `slow`) traced a slow frame before `stage 1 entered`: the GPU burst, not the frame inside the level.
- The raise itself was not observed: this console's loader reads 1600 MHz in handheld mode without any profile.
- Not measured: docked 1080p.

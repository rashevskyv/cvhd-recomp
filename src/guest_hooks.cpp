// Guest function hooks: a strong definition of a generated function replaces its weak thunk (DEFINE_REX_FUNC);
// __imp__<name> is the recompiled body.
#include <rex/ppc.h>
#include <rex/system/xmemory.h>  // GuestPtr: the Switch address fold
#include <cstdint>
#include <cstdio>
#include <cstring>
#ifdef __SWITCH__
#include <switch.h>
#include "cvhd_pch.h"  // REX_LOAD_* / REX_STORE_*: the generated code's accessors (address fold, dirty mark)
#include "../switch/host/include/rex/nx_trace.h"
#else
#include <rex/cvar.h>
#include <thread>
#endif

extern "C" void __imp__sub_8263D048(PPCContext& __restrict ctx, uint8_t* base);

// The XDK's "block until the GPU has consumed the ring to a position": one iteration (32x db16cyc, a no-op here,
// then the ring's read-pointer write-back word against the awaited position; returns 1 = keep waiting), looped by
// sub_826275C0 (TU: the loop around sub_8263D048; base exe sub_82620BD0). The guest's main thread spun through it at priority 0x3A on core 0 (24% of its samples in Eden
// 0.213), starving the time-sliced worker on that core. A short sleep per iteration frees the core; the wait's
// granularity becomes ~20-50 us, which the frame does not notice.
#ifdef __SWITCH__
extern "C" void rex_nx_waited_add(unsigned long long ticks);  // switch_nx.cpp: the busy/frame line
#endif
#ifdef __SWITCH__
static uint8_t* g_bench_base;  // the guest memory, for rex_nx_bench_guest
#endif
extern "C" void sub_8263D048(PPCContext& __restrict ctx, uint8_t* base) {
#ifdef __SWITCH__
  g_bench_base = base;
  const uint64_t t0 = armGetSystemTick();
  NxTraceSpan nx_trace_span(kNxRingWait, 0);
  svcSleepThread(20000);
  rex_nx_waited_add(armGetSystemTick() - t0);  // a wait, not work
#else
  std::this_thread::yield();  // PC: many cores, and a Windows sleep is 1 ms coarse
#endif
  __imp__sub_8263D048(ctx, base);
}

#ifdef __SWITCH__
// The frame-chain trace: one job of the guest's job system (executed here by a worker or by its submitter; r5 = the
// job, [[r5]] its object, slot 1 of the object's table the function).
extern "C" void __imp__sub_82607D20(PPCContext& __restrict ctx, uint8_t* base);
extern "C" void sub_82607D20(PPCContext& __restrict ctx, uint8_t* base) {
  uint32_t fn = 0;
  if (rex_nx_trace_on && ctx.r5.u32) {
    const uint32_t object = REX_LOAD_U32(ctx.r5.u32);
    if (object) fn = REX_LOAD_U32(REX_LOAD_U32(object) + 4);
  }
  NxTraceSpan nx_trace_span(kNxJob, fn);
  __imp__sub_82607D20(ctx, base);
}

// The D3D flip callback the guest's Swap queues into the ring. r3 = front buffer | interval << 8 | threshold: a frame
// that misses its vblank flips at once only while the elapsed part of the refresh, in percent, is at most the
// threshold, else at the next vblank (the command thread waits in WAIT_REG_MEM until then). The game passes 0; the
// bench word "lateflip" makes it 100, so a late frame flips at once (no tearing: the
// host presents with its own swapchain, an early frame still waits for its vblank).
extern "C" void __imp__sub_82644538(PPCContext& __restrict ctx, uint8_t* base);
extern "C" void sub_82644538(PPCContext& __restrict ctx, uint8_t* base) {
  if (rex_nx_trace_on) rex_nx_trace_point(kNxFlip, ctx.r3.u32);
  if (rex_nx_ab_lateflip && (ctx.r3.u32 & 0xF00) && !(ctx.r3.u32 & 0xFF)) ctx.r3.u64 = ctx.r3.u32 | 100;
  __imp__sub_82644538(ctx, base);
}
#endif

// Subweapon / spell experience (issue #4). sub_8245D008(attacker, category, index) gives the points of one hit and is the
// only writer of the save's experience table (save + 4120 + (player * 50 + index + 2446) * 4, capped at 99999); the level
// comes from sub_823CA6D8 over the thresholds at 821D48BC (0 16 64 256 1024 4096 16384 32768 99999). The multiplier
// repeats the call, so the game's own checks and its cap stay in force. 1 = the original game.
#ifdef __SWITCH__
extern "C" int rex_nx_setting_subweapon_exp(void);  // nx_menu.cpp: SUBWEAPON EXP
#define CVHD_SUBWEAPON_EXP() rex_nx_setting_subweapon_exp()
#else
REXCVAR_DEFINE_INT32(subweapon_exp, 1, "Game", "Subweapon and spell experience multiplier (1 = the original game)").range(1, 100);
#define CVHD_SUBWEAPON_EXP() REXCVAR_GET(subweapon_exp)
#endif
extern "C" void __imp__sub_8245D008(PPCContext& __restrict ctx, uint8_t* base);
extern "C" void sub_8245D008(PPCContext& __restrict ctx, uint8_t* base) {
  const PPCRegister r3 = ctx.r3, r4 = ctx.r4, r5 = ctx.r5;
  for (int i = CVHD_SUBWEAPON_EXP(); i > 1; i--) {
    __imp__sub_8245D008(ctx, base);
    ctx.r3 = r3, ctx.r4 = r4, ctx.r5 = r5;
  }
  __imp__sub_8245D008(ctx, base);
}

// The XDK CRT's memcpy / memmove / memset (the main module and each character DLL carry their own copy; found
// by their first instructions, CLAUDE.md Findings 2026-10-29): one host call instead of a recompiled byte/word
// loop that paid the address fold and a dirty-page mark per store. r3 (the return value) is left as it was.
// memcpy is memmove here: the PPC loop copies forward, std::memcpy with an overlap is undefined.
// The DLL names are weak aliases kept global by tools/module_keep_symbols.py (it reads this file).
#ifdef __SWITCH__
extern "C" void rex_nx_mark_range(uint32_t guest, uint32_t length);  // memory_nx.cpp: the GPU's dirty pages
#define CVHD_MARK(guest, n) rex_nx_mark_range((guest), (n))
#else
#define CVHD_MARK(guest, n) ((void)0)  // SharedMemory watches the pages with faults on the other hosts
#endif
#define CVHD_MEMMOVE_HOOK(name) \
  extern "C" void name(PPCContext& __restrict ctx, uint8_t* base) { \
  const uint32_t dst = ctx.r3.u32, src = ctx.r4.u32, n = ctx.r5.u32; \
  std::memmove(rex::memory::GuestPtr(base, dst), rex::memory::GuestPtr(base, src), n); \
  CVHD_MARK(dst, n); \
  }
#define CVHD_MEMSET_HOOK(name) \
  extern "C" void name(PPCContext& __restrict ctx, uint8_t* base) { \
  const uint32_t dst = ctx.r3.u32, n = ctx.r5.u32; \
  std::memset(rex::memory::GuestPtr(base, dst), int(ctx.r4.u32 & 0xFF), n); \
  CVHD_MARK(dst, n); \
  }
// title update exe (0.0.2.4; base exe: sub_8273A030 / sub_8273AD00 / sub_8273A590): memcpy 1208 call sites, memset 606, memmove falls into memcpy for dst < src
CVHD_MEMMOVE_HOOK(sub_827567D0)
CVHD_MEMMOVE_HOOK(sub_827574A0)
CVHD_MEMSET_HOOK(sub_82756D30)
// dllalucard
CVHD_MEMMOVE_HOOK(sub_83024C40)
CVHD_MEMMOVE_HOOK(sub_83025170)
CVHD_MEMSET_HOOK(sub_83024BA0)
// dllaxearmor
CVHD_MEMMOVE_HOOK(sub_835307D0)
CVHD_MEMMOVE_HOOK(sub_83530D00)
CVHD_MEMSET_HOOK(sub_83530730)
// dllcharlotte
CVHD_MEMMOVE_HOOK(sub_831D19D0)
CVHD_MEMMOVE_HOOK(sub_831D1F00)
CVHD_MEMSET_HOOK(sub_831D1930)
// dlljonathan
CVHD_MEMMOVE_HOOK(sub_83142AC0)
CVHD_MEMMOVE_HOOK(sub_83142FF0)
CVHD_MEMSET_HOOK(sub_83142A20)
// dllshanoa
CVHD_MEMMOVE_HOOK(sub_83262AC0)
CVHD_MEMMOVE_HOOK(sub_83262FF0)
CVHD_MEMSET_HOOK(sub_83262A20)
// dllsoma
CVHD_MEMMOVE_HOOK(sub_830B2AE0)
CVHD_MEMMOVE_HOOK(sub_830B3010)
CVHD_MEMSET_HOOK(sub_830B2A40)

#ifdef __SWITCH__  // proven against the Switch build's code only; other hosts keep the recompiled bodies
// The bench run (switch/host/input/nx_input_driver.cpp, sdmc:/switch/cvhd/bench): what the guest shows, and the stage it
// starts. Addresses: title update exe 0.0.2.4.
#include "../switch/host/include/rex/nx_bench.h"

extern "C" int rex_nx_bench_index(void);  // nx_input_driver.cpp: the stage table index to start, -1 = no bench

static int g_bench_scene = -1;
static bool g_bench_starting;

extern "C" void rex_nx_bench_guest(NxBenchGuest* out) {
  *out = NxBenchGuest{};
  out->starting = g_bench_starting;
  uint8_t* base = g_bench_base;
  if (!base) return;
  out->scene = g_bench_scene;
  const auto pointer = [](uint32_t p) { return p >= 0x10000 && !(p & 3); };
  if (const uint32_t g = REX_LOAD_U32(0x8291D9C8); pointer(g)) {
    out->load = int(REX_LOAD_U32(g + 4));
    out->index = int(REX_LOAD_U32(g + 12));
    out->id = int(REX_LOAD_U32(g + 16));
  }
  uint32_t mgr = REX_LOAD_U32(0x8291D954);
  if (!pointer(mgr) || !pointer(mgr = REX_LOAD_U32(mgr))) return;
  const uint32_t slot = REX_LOAD_U32(mgr + 832);
  if (slot > 3) return;
  const uint32_t page = REX_LOAD_U32(mgr + 800 + 8 * slot);
  if (!pointer(page)) return;
  out->state = REX_LOAD_U8(mgr + 916);
  out->page = int(REX_LOAD_U32(page + 128));
  if (out->page == 40) {
    const uint32_t body = REX_LOAD_U32(page + 156);
    if (pointer(body)) out->row = int(REX_LOAD_U32(body + 80));
  }
}

// Menu page turn: r4 = the page id.
extern "C" void __imp__sub_82417E48(PPCContext& __restrict ctx, uint8_t* base);
extern "C" void sub_82417E48(PPCContext& __restrict ctx, uint8_t* base) {
  if (rex_nx_bench_index() >= 0) {
    g_bench_base = base;
    std::printf("[nx] bench: page turn %u\n", ctx.r4.u32);
  }
  __imp__sub_82417E48(ctx, base);
}

// The gameplay scene's tick: its state is at this + 32.
extern "C" void __imp__sub_82479998(PPCContext& __restrict ctx, uint8_t* base);
extern "C" void sub_82479998(PPCContext& __restrict ctx, uint8_t* base) {
  const uint32_t scene = ctx.r3.u32;
  __imp__sub_82479998(ctx, base);
  if (rex_nx_bench_index() < 0) return;
  const int state = int(REX_LOAD_U32(scene + 32));
  if (state != g_bench_scene) std::printf("[nx] bench: scene state %d\n", state);
  g_bench_scene = state;
}

// StageStart(index, flag): the one place where the stage's files, set data, id and music are chosen. A bench run puts
// its stage (normal difficulty) there; offline play only (no replay, no survival mode).
extern "C" void __imp__sub_82593438(PPCContext& __restrict ctx, uint8_t* base);
extern "C" void sub_82593438(PPCContext& __restrict ctx, uint8_t* base) {
  constexpr uint32_t kSession = 0x82933588;
  const int index = rex_nx_bench_index();
  if (index >= 0) {
    g_bench_starting = true;
    const uint32_t g = REX_LOAD_U32(0x8291D9C8);
    const uint32_t stages = g ? (REX_LOAD_U32(g + 208) - REX_LOAD_U32(g + 204)) / 4 : 0;
    const bool force = uint32_t(index) < stages && REX_LOAD_U8(kSession + 4038) && !REX_LOAD_U8(kSession + 4040) &&
                       REX_LOAD_U32(kSession + 4024) != 2;
    std::printf("[nx] bench: stage start, menu's index %u, forced to %d: %s (%u stages)\n", ctx.r3.u32, index,
                force ? "yes" : "no", stages);
    if (force) {
      ctx.r3.u64 = uint32_t(index);
      REX_STORE_U8(kSession + 4035, uint8_t(index));
      REX_STORE_U8(kSession + 4036, 0);
    }
  }
  __imp__sub_82593438(ctx, base);
}

// BEGIN native leaf functions (tests/guest_native_test.py cuts this block out and compares it with the generated code)
// Hot guest functions rewritten natively. Same memory writes (dead stack slots too) and same PPCContext on return as
// the recompiled bodies, except which bits a NaN carries (the compiler picks them per site). Precondition (the guest ABI): no pointer argument points below the caller's r1.

static inline float cvhd_lfs(uint8_t* base, uint32_t ea) {
  PPCRegister t;
  t.u32 = REX_LOAD_U32(ea);
  return t.f32;
}
static inline void cvhd_stfs(uint8_t* base, uint32_t ea, float f) {
  PPCRegister t;
  t.f32 = f;
  REX_STORE_U32(ea, t.u32);
}
static inline simde__m128i cvhd_lvx(uint8_t* base, uint32_t ea) {  // guest word 0 = lane 3
  return simde_mm_shuffle_epi8(simde_mm_load_si128((simde__m128i*)REX_RAW_ADDR(ea & ~0xFu)),
                               simde_mm_load_si128((simde__m128i*)VectorMaskL));
}
static inline void cvhd_stvx(uint8_t* base, uint32_t ea, simde__m128 v) {
  simde_mm_store_si128((simde__m128i*)REX_RAW_STORE_ADDR(ea & ~0xFu),
                       simde_mm_shuffle_epi8(simde_mm_castps_si128(v), simde_mm_load_si128((simde__m128i*)VectorMaskL)));
}
static inline void cvhd_splat(uint8_t* base, uint32_t ea, float f) {  // four stfs of the same value
  cvhd_stfs(base, ea, f), cvhd_stfs(base, ea + 4, f), cvhd_stfs(base, ea + 8, f), cvhd_stfs(base, ea + 12, f);
}
// vpkd3d128 FLOAT16: truncates, saturates to 0x7FFF above 65504 (NaN and infinity too)
static inline uint32_t cvhd_half(uint32_t x) {
  const uint32_t a = x & 0x7FFFFFFF, sign = (x >> 16) & 0x8000, e = a >> 23, m = (a >> 13) & 0x3FF;
  if (a > 0x477FE000) return sign | 0x7FFF;
  return sign | (e > 0x70 ? ((e - 0x70) << 10) + m : e < 0x52 ? 0 : (0x400 + m) >> (0x71 - e));
}

// Vertex packer, 40 bytes -> 20: the largest hot spot (~21,000 vertices a frame).
// r4 = object (+404 != 0: already packed data, +416 count, +424 source), r5 = receives the buffer handle.
extern "C" void __imp__sub_8261B130(PPCContext& __restrict ctx, uint8_t* base);
extern "C" void sub_8261B070(PPCContext& __restrict ctx, uint8_t* base);  // allocates the destination buffer
extern "C" void sub_8261B130(PPCContext& __restrict ctx, uint8_t* base) {
  const uint32_t obj = ctx.r4.u32, out = ctx.r5.u32;
  // the copy path, and a source the word loads below do not cover: the recompiled body
  if (REX_LOAD_U32(obj + 404) != 0 || (REX_LOAD_U32(obj + 424) & 3) != 0) {
    __imp__sub_8261B130(ctx, base);
    return;
  }
  uint32_t ea = ctx.r1.u32 - 128;
  REX_STORE_U32(ea, ctx.r1.u32);
  ctx.r1.u32 = ea;
  const uint64_t count0 = REX_LOAD_U32(obj + 416);
  ctx.r4.s64 = ctx.r1.s64 + 80;
  ctx.r5.s64 = static_cast<int64_t>(count0 * 20);
  ctx.lr = 0x8261B164;
  sub_8261B070(ctx, base);
  if ((ctx.r3.u32 & 0xFF) == 0) {
    ctx.r3.s64 = 0;
    ctx.r1.s64 += 128;
    return;
  }
  uint32_t count = REX_LOAD_U32(obj + 416);
  ctx.r6.s64 = 0;
  ctx.r9.u64 = REX_LOAD_U32(obj + 424);
  if (count != 0) {
    const int64_t kData = -2111897600;  // 0x821F0000: the packer's constant vectors
    ctx.r10.u64 = REX_LOAD_U32(ctx.r1.u32 + 84);
    ctx.r10.s64 += 12;
    ctx.r4.s64 = 12;
    ctx.r5.s64 = 4;
    ctx.r3.s64 = kData + 28128;
    ctx.fpscr.enableFlushMode();
    ctx.r7.s64 = kData + 28112;
    const simde__m128i offset = cvhd_lvx(base, uint32_t(kData + 28144));
    simde_mm_store_si128((simde__m128i*)ctx.v6.u8, simde_mm_castps_si128(simde_mm_set1_ps(3.0f)));
    simde_mm_store_si128((simde__m128i*)ctx.v8.u8, cvhd_lvx(base, uint32_t(kData + 28096)));
    simde_mm_store_si128((simde__m128i*)ctx.v7.u8, cvhd_lvx(base, uint32_t(kData + 28112)));
    const simde__m128 add = simde_mm_load_ps(ctx.v8.f32), mul = simde_mm_load_ps(ctx.v7.f32);
    const simde__m128 three = simde_mm_load_ps(ctx.v6.f32);
    const simde__m128i sign = simde_mm_set1_epi32(int(0x80000000));
    // ponytail: constants read once (the original re-reads one per vertex); they are the exe's read-only data
    const simde__m128i k = cvhd_lvx(base, ctx.r3.u32);
    const simde__m128 scale = simde_mm_castsi128_ps(simde_mm_shuffle_epi32(k, 0xF3));
    const simde__m128i shift = simde_mm_and_si128(k, simde_mm_set1_epi32(0x1F));
    const simde__m128i flags = simde_mm_srli_epi32(k, 8);
    const simde__m128i sel10 = simde_mm_shuffle_epi32(flags, 0xAA), sel9 = simde_mm_shuffle_epi32(flags, 0x55);
    simde__m128i v0, v11, v12, v13;
    do {
      const uint32_t src = ctx.r9.u32;
      const uint32_t pos0 = REX_LOAD_U32(src), pos1 = REX_LOAD_U32(src + 4);
      const uint32_t pos2 = REX_LOAD_U32(src + 8), pos3 = REX_LOAD_U32(src + 12);
      const uint32_t n0 = REX_LOAD_U32(src + 16), n1 = REX_LOAD_U32(src + 20), n2 = REX_LOAD_U32(src + 24);
      const uint32_t color = REX_LOAD_U32(src + 28), uv0 = REX_LOAD_U32(src + 32), uv1 = REX_LOAD_U32(src + 36);

      // vertex colour bytes as 1.0 + byte * 2^-23, then vmaddfp
      const simde__m128 c = simde_mm_add_ps(
          simde_mm_mul_ps(mul, simde_mm_castsi128_ps(simde_mm_set_epi32(
                                   int(((color >> 16) & 0xFF) | 0x3F800000), int(((color >> 8) & 0xFF) | 0x3F800000),
                                   int((color & 0xFF) | 0x3F800000), int((color >> 24) | 0x3F800000)))),
          add);
      const uint32_t dst = ctx.r10.u32 - 12;
      ea = dst & ~3u;
      REX_STORE_U32(ea, (cvhd_half(pos0) << 16) | cvhd_half(pos1));
      ea = (dst + 4) & ~3u;
      REX_STORE_U32(ea, (cvhd_half(pos2) << 16) | cvhd_half(pos3));

      const simde__m128 packed = simde_mm_xor_ps(
          simde_mm_sub_ps(simde_mm_mul_ps(simde_mm_shuffle_ps(c, c, 0xB1), simde_mm_castsi128_ps(offset)), three),
          simde_mm_castsi128_ps(sign));
      v12 = simde_mm_castps_si128(packed);
      alignas(16) float lane[4];
      simde_mm_store_ps(lane, packed);
      uint32_t argb = 0;  // vpkd3d128 D3DCOLOR: clamp to [3.0, 3.0 + 255 ulp], keep the low byte
      for (int i = 0; i < 4; i++) {
        PPCRegister t;
        t.u32 = 0x404000FF;
        t.f32 = !(lane[i] >= 3.0f) ? 3.0f : (lane[i] > t.f32 ? t.f32 : lane[i]);
        argb |= (t.u32 & 0xFF) << ((i == 0) ? 24 : (i - 1) * 8);
      }

      // the normal, scaled, rounded and shifted into one word (lane 0 never reaches the result)
      const simde__m128 n = simde_mm_mul_ps(simde_mm_castsi128_ps(simde_mm_set_epi32(int(n0), int(n1), int(n2), 0)), scale);
      const simde__m128i bits = simde_mm_sllv_epi32(
          rex::ppc::simde_mm_vctsxs(simde_mm_round_ps(n, SIMDE_MM_FROUND_TO_NEAREST_INT | SIMDE_MM_FROUND_NO_EXC)), shift);
      v13 = simde_mm_shuffle_epi32(bits, 0xFF);
      v11 = simde_mm_shuffle_epi32(bits, 0x55);
      v12 = simde_mm_shuffle_epi32(bits, 0xAA);
      v12 = simde_mm_or_si128(simde_mm_andnot_si128(sel10, v12), simde_mm_and_si128(sel10, v13));
      v0 = simde_mm_or_si128(simde_mm_andnot_si128(sel9, v11), simde_mm_and_si128(sel9, v12));

      ea = (ctx.r10.u32 - 4) & ~3u;
      REX_STORE_U32(ea, uint32_t(simde_mm_cvtsi128_si32(v0)));  // a splat: every lane is the same
      ea = ctx.r10.u32 & ~3u;
      REX_STORE_U32(ea, argb);
      ea = (ctx.r10.u32 + 4) & ~3u;
      REX_STORE_U32(ea, (cvhd_half(uv0) << 16) | cvhd_half(uv1));

      ctx.r7.s64 = ctx.r10.s64 - 12;
      ctx.r6.s64 += 1;
      ctx.r9.s64 += 40;
      ctx.r10.s64 += 20;
      count = REX_LOAD_U32(obj + 416);
    } while (ctx.r6.u32 < count);
    ctx.r8.u64 = count;
    simde_mm_store_si128((simde__m128i*)ctx.v0.u8, v0);
    simde_mm_store_si128((simde__m128i*)ctx.v9.u8, sel9);
    simde_mm_store_si128((simde__m128i*)ctx.v10.u8, sel10);
    simde_mm_store_si128((simde__m128i*)ctx.v11.u8, v11);
    simde_mm_store_si128((simde__m128i*)ctx.v12.u8, v12);
    simde_mm_store_si128((simde__m128i*)ctx.v13.u8, v13);
  }
  REX_STORE_U32(out, REX_LOAD_U32(ctx.r1.u32 + 80));
  ctx.r3.s64 = 1;
  ctx.r1.s64 += 128;
}

// vec2 add: *r3 = *r4 + *r5 (2,500-3,700 calls a frame, with the two below)
extern "C" void sub_824D3CB8(PPCContext& __restrict ctx, uint8_t* base) {
  const uint32_t sp = ctx.r1.u32, r3 = ctx.r3.u32, r4 = ctx.r4.u32, r5 = ctx.r5.u32;
  ctx.fpscr.disableFlushMode();
  const float ax = cvhd_lfs(base, r4), bx = cvhd_lfs(base, r5);
  ctx.f12.f64 = double(cvhd_lfs(base, r4 + 4));
  const float by = cvhd_lfs(base, r5 + 4);
  cvhd_stfs(base, sp - 16, ax), cvhd_stfs(base, sp - 12, bx);
  cvhd_stfs(base, sp - 8, float(ctx.f12.f64)), cvhd_stfs(base, sp - 4, by);
  ctx.fpscr.enableFlushMode();  // vaddfp: denormals flush here, not in the loads above
  const simde__m128 sum = simde_mm_add_ps(
      simde_mm_setr_ps(cvhd_lfs(base, sp - 16), cvhd_lfs(base, sp - 8), 0, 0),
      simde_mm_setr_ps(cvhd_lfs(base, sp - 12), cvhd_lfs(base, sp - 4), 0, 0));
  cvhd_stfs(base, sp - 32, simde_mm_cvtss_f32(sum));
  cvhd_stfs(base, sp - 28, simde_mm_cvtss_f32(simde_mm_shuffle_ps(sum, sum, 0x55)));
  ctx.fpscr.disableFlushMode();
  cvhd_stfs(base, sp - 24, float(ctx.f12.f64)), cvhd_stfs(base, sp - 20, float(ctx.f12.f64));
  ctx.f13.f64 = double(cvhd_lfs(base, sp - 28));
  cvhd_splat(base, sp - 16, float(ctx.f13.f64));
  REX_STORE_U64(r3, REX_LOAD_U64(sp - 32));
  ctx.r6.s64 = ctx.r8.s64 = ctx.r9.s64 = ctx.r10.s64 = ctx.r1.s64 - 16;
  ctx.r7.s64 = ctx.r1.s64 - 32;
}

// Box from two corners: *r3 = {(a + b) * k, |(b - a) * k|} for a = *r4, b = *r5 (k: the vector at 0x821F88C0, one half)
extern "C" void sub_825FF700(PPCContext& __restrict ctx, uint8_t* base) {
  const uint32_t sp = ctx.r1.u32, r3 = ctx.r3.u32, r4 = ctx.r4.u32, r5 = ctx.r5.u32;
  ctx.lr = 0x825FF708;
  ctx.fpscr.disableFlushMode();
  cvhd_stfs(base, sp - 80, cvhd_lfs(base, r4)), cvhd_stfs(base, sp - 76, cvhd_lfs(base, r4 + 4));
  cvhd_stfs(base, sp - 96, cvhd_lfs(base, r5)), cvhd_stfs(base, sp - 92, cvhd_lfs(base, r5 + 4));
  ctx.fpscr.enableFlushMode();
  const simde__m128 k = simde_mm_castsi128_ps(cvhd_lvx(base, 0x821F88C0u));
  simde__m128 sum = simde_mm_add_ps(
      simde_mm_setr_ps(cvhd_lfs(base, sp - 96), cvhd_lfs(base, sp - 92), 0, 0),
      simde_mm_setr_ps(cvhd_lfs(base, sp - 80), cvhd_lfs(base, sp - 76), 0, 0));
  const simde__m128 cx = simde_mm_mul_ps(simde_mm_shuffle_ps(sum, sum, 0x00), k);
  const simde__m128 cy = simde_mm_mul_ps(simde_mm_shuffle_ps(sum, sum, 0x55), k);
  cvhd_stfs(base, sp - 80, simde_mm_cvtss_f32(simde_mm_shuffle_ps(cx, cx, 0xFF)));  // lane 3 = guest word 0
  cvhd_stfs(base, sp - 76, simde_mm_cvtss_f32(simde_mm_shuffle_ps(cy, cy, 0xFF)));
  REX_STORE_U64(r3, REX_LOAD_U64(sp - 80));

  ctx.fpscr.disableFlushMode();  // the arguments are read again: r3 may alias them
  const float bx = cvhd_lfs(base, r5), ax = cvhd_lfs(base, r4);
  ctx.f12.f64 = double(cvhd_lfs(base, r4 + 4));
  ctx.f11.f64 = double(cvhd_lfs(base, r5 + 4));
  cvhd_stfs(base, sp - 96, ax), cvhd_stfs(base, sp - 92, float(ctx.f12.f64));
  cvhd_stfs(base, sp - 64, bx), cvhd_stfs(base, sp - 60, float(ctx.f11.f64));
  cvhd_stfs(base, sp - 72, float(ctx.f12.f64)), cvhd_stfs(base, sp - 68, float(ctx.f12.f64));
  ctx.fpscr.enableFlushMode();
  const simde__m128 diff = simde_mm_sub_ps(
      simde_mm_setr_ps(cvhd_lfs(base, sp - 64), cvhd_lfs(base, sp - 60), 0, 0),
      simde_mm_setr_ps(cvhd_lfs(base, sp - 96), cvhd_lfs(base, sp - 92), 0, 0));
  cvhd_stfs(base, sp - 72, simde_mm_cvtss_f32(simde_mm_shuffle_ps(diff, diff, 0x55)));  // the unscaled dy stays
  cvhd_stfs(base, sp - 68, simde_mm_cvtss_f32(simde_mm_shuffle_ps(diff, diff, 0x55)));
  const simde__m128 ex = simde_mm_mul_ps(simde_mm_shuffle_ps(diff, diff, 0x00), k);
  const simde__m128 ey = simde_mm_mul_ps(simde_mm_shuffle_ps(diff, diff, 0x55), k);
  cvhd_stvx(base, sp - 96, ex);
  cvhd_stfs(base, sp - 80, simde_mm_cvtss_f32(simde_mm_shuffle_ps(ex, ex, 0xFF)));
  cvhd_stfs(base, sp - 76, simde_mm_cvtss_f32(simde_mm_shuffle_ps(ey, ey, 0xFF)));
  REX_STORE_U64(r3 + 8, REX_LOAD_U64(sp - 80));

  const simde__m128 negate = simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x80000000)));
  const simde__m128 hx = simde_mm_set1_ps(cvhd_lfs(base, r3 + 8));
  const simde__m128 hy = simde_mm_set1_ps(cvhd_lfs(base, r3 + 12));
  const simde__m128 absx = simde_mm_max_ps(hx, simde_mm_xor_ps(hx, negate));
  const simde__m128 absy = simde_mm_max_ps(hy, simde_mm_xor_ps(hy, negate));
  cvhd_stvx(base, sp - 64, absy);
  ctx.fpscr.disableFlushMode();
  ctx.f13.f64 = double(simde_mm_cvtss_f32(absy));
  cvhd_stfs(base, r3 + 12, float(ctx.f13.f64));
  cvhd_stfs(base, r3 + 8, simde_mm_cvtss_f32(absx));
  ctx.r4.s64 = ctx.r1.s64 - 96;
  ctx.r5.s64 = ctx.r1.s64 - 80;
  ctx.r6.s64 = ctx.r7.s64 = ctx.r8.s64 = ctx.r9.s64 = ctx.r10.s64 = ctx.r1.s64 - 64;
}

// Point in box: r3 = the point *r3 is inside *r4 = {centre x, y, half width, height}, edges included
extern "C" void sub_825FFA78(PPCContext& __restrict ctx, uint8_t* base) {
  const uint32_t point = ctx.r3.u32, box = ctx.r4.u32;
  REX_STORE_U32(ctx.r1.u32 - 8, uint32_t(ctx.lr));
  const uint32_t lr = uint32_t(ctx.lr);
  REX_STORE_U64(ctx.r1.u32 - 16, 0);  // std r31: a local of the generated function, zero there
  uint32_t ea = ctx.r1.u32 - 160;
  REX_STORE_U32(ea, ctx.r1.u32);
  ctx.r1.u32 = ea;
  const uint32_t sp = ea;
  ctx.r5.s64 = ctx.r4.s64 + 8;
  ctx.r3.s64 = ctx.r1.s64 + 80;
  sub_824D3CB8(ctx, base);  // {x + w, y + h} at sp + 80
  ctx.f12.f64 = double(cvhd_lfs(base, box));
  cvhd_stfs(base, sp + 96, cvhd_lfs(base, box + 12)), cvhd_stfs(base, sp + 112, cvhd_lfs(base, box + 4));
  cvhd_stfs(base, sp + 100, cvhd_lfs(base, box + 8)), cvhd_stfs(base, sp + 104, float(ctx.f12.f64));
  const float px = cvhd_lfs(base, point);

  ctx.fpscr.enableFlushMode();  // stays on to the return, as in the original
  const auto greater = [](float a, float b) {  // vcmpgtfp. of two splats
    return simde_mm_movemask_ps(simde_mm_cmpgt_ps(simde_mm_set1_ps(a), simde_mm_set1_ps(b))) == 0xF;
  };
  const auto sub = [](float a, float b) { return simde_mm_sub_ps(simde_mm_set1_ps(a), simde_mm_set1_ps(b)); };
  cvhd_stvx(base, sp + 128, sub(cvhd_lfs(base, sp + 112), cvhd_lfs(base, sp + 96)));  // y - h
  const float xmin = simde_mm_cvtss_f32(sub(cvhd_lfs(base, sp + 104), cvhd_lfs(base, sp + 100)));
  // what each exit leaves in the two scratch vectors (sp+96, sp+112), f13 and r10
  float left = cvhd_lfs(base, sp + 104), right = xmin, last = xmin;
  uint32_t r10 = 112;
  bool inside = false;
  if (!greater(xmin, px)) {
    left = last = cvhd_lfs(base, sp + 80), right = px, r10 = 96;
    if (!greater(px, left)) {
      const float py = cvhd_lfs(base, point + 4);
      left = py, right = last = cvhd_lfs(base, sp + 128);
      if (!greater(right, py)) {
        right = last = cvhd_lfs(base, sp + 84);
        inside = !greater(py, right);
      }
    }
  }
  cvhd_splat(base, sp + 96, left);
  cvhd_splat(base, sp + 112, right);
  ctx.f13.f64 = double(last);
  ctx.r5.s64 = ctx.r6.s64 = ctx.r7.s64 = ctx.r9.s64 = ctx.r1.s64 + 112;
  ctx.r8.s64 = ctx.r1.s64 + 96;
  ctx.r10.s64 = ctx.r1.s64 + r10;
  ctx.r3.s64 = inside;
  ctx.r1.s64 += 160;
  ctx.lr = lr;
}
// END native leaf functions
#endif

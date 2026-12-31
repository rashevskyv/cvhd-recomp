// Differential test of the native leaf functions (tests/guest_native_test.py writes the two .inc files and explains).
// Every case runs the generated body and the hook from the same guest memory and PPCContext, then compares both byte
// for byte. Build with the flags of the Switch build (-O3 -std=gnu++23: GCC contracts a*b+c) for a result that counts.
// -DBARE: freestanding aarch64 Linux (devkitA64 has no Linux libc), for qemu-aarch64.
// aarch64: the FLAGS / INCLUDES / DEFINES of guest_hooks.o in build.ninja, plus -DBARE -fno-pie -I OUT_DIR -c, then
//   aarch64-none-elf-g++ -nostdlib -static -Wl,-e_start -Wl,--gc-sections -specs=/dev/null t.o -lc -lgcc -o t
// -DSHIPPED: compare with the Switch build's own objects (see below) instead of a recompile of the generated text.
// -DSTRICT: NaN bits count too. -DNO_NAN: no NaN inputs; STRICT must then pass.
// x86 (without SHIPPED): -O0 -DFMT_HEADER_ONLY passes; -O3 differs on denormal inputs (likely GCC reordering float
// ops around the FTZ/DAZ switches, not checked in the disassembly).
#include "cvhd_pch.h"
#include <rex/ppc.h>
#include <cstdint>
#include <cstring>
#ifndef BARE
#include <cstdio>
#endif

#ifdef __SWITCH__
extern "C" {
volatile uint8_t rex_nx_dirty[0x20000];
volatile uint8_t rex_nx_dirty_coarse[0x200];
}
// sdk-edits.py 43: 0 = no FPU flush switches. Defined in the namespace where the SDK header declares it: with a second
// declaration at global scope GCC takes them for two objects and reads the old value after a write.
namespace rex::platform {
extern "C" {
uint32_t rex_nx_fpcr_flush;
}
}  // namespace rex::platform
#endif

// a small window over the constants the bodies read, the data and the stack
constexpr uint32_t kData = 0x821F0000u, kBase = kData + 0x6000, kSize = 0x4000;
constexpr uint32_t kObj = kBase + 0x1000, kSrc = kBase + 0x1400, kDst = kBase + 0x1A00, kOut = kBase + 0x2000,
                   kBox = kBase + 0x2400, kConst = kData + 0x88C0, kStack = kBase + 0x3800;
alignas(64) static uint8_t arena[kSize], start[kSize], after[kSize];
static uint32_t g_dst, g_ok;

static uint64_t rng_state = 0x9E3779B97F4A7C15ull;
static uint32_t rnd() {
  rng_state ^= rng_state << 13, rng_state ^= rng_state >> 7, rng_state ^= rng_state << 17;
  return uint32_t(rng_state >> 16);
}
static uint32_t rnd_any_float() {  // edge cases as often as plain values
  static const uint32_t edges[] = {0x00000000, 0x80000000, 0x3F800000, 0xBF800000, 0x7F800000, 0xFF800000,
                                   0x7FC00000, 0xFFC00001, 0x7F800001, 0xFF812345, 0x00000001, 0x80000001,
                                   0x007FFFFF, 0x00800000, 0x80800000, 0x477FE000, 0x477FE001, 0x477FDFFF,
                                   0x47800000, 0x38800000, 0x387FFFFF, 0x33800000, 0x337FFFFF, 0x29000000,
                                   0x28FFFFFF, 0x7F7FFFFF, 0x00FFFFFF, 0x3F000000};
  switch (rnd() % 5) {
    case 0: return edges[rnd() % (sizeof(edges) / 4)];
    case 1: return rnd();
    case 2: {  // small grid: equal values, so compares hit their edges
      PPCRegister t;
      t.f32 = float(int(rnd() % 9) - 4) * 0.5f;
      return t.u32;
    }
    default: {
      PPCRegister t;
      t.f32 = float(int(rnd() % 4000001) - 2000000) / 997.0f;
      return t.u32;
    }
  }
}
static uint32_t rnd_float() {
  const uint32_t v = rnd_any_float();
#ifdef NO_NAN
  if ((v & 0x7FFFFFFF) > 0x7F800000) return v & 0xFF800000;  // infinity
#endif
  return v;
}
static void put(uint8_t* mem, uint32_t guest, uint32_t value) {
  const uint32_t be = __builtin_bswap32(value);
  std::memcpy(mem + (guest - kBase), &be, 4);
}

// the destination allocator of the packer: a stand-in that hands out g_dst and clobbers what a call may
extern "C" void sub_8261B070(PPCContext& __restrict ctx, uint8_t* base) {
  REX_STORE_U32(ctx.r4.u32, 0x12345678);
  REX_STORE_U32(ctx.r4.u32 + 4, g_dst);
  ctx.r3.s64 = g_ok;
  ctx.r8.u64 = 0x1111, ctx.r10.u64 = 0x2222, ctx.r7.u64 = 0x3333;
}
extern "C" void sub_826567D8(PPCContext& __restrict, uint8_t*) {}  // the packed-data copy: the hook leaves that path to the body
#ifdef SHIPPED
// the reference is the machine code of the Switch build: link its cvhd_recomp.{20,117,127}.o (-Wl,--gc-sections);
// the hooks are renamed so that the calls inside those objects stay on the recompiled bodies
extern "C" void __imp__sub_824D3CB8(PPCContext& __restrict, uint8_t*);
extern "C" void __imp__sub_825FF700(PPCContext& __restrict, uint8_t*);
extern "C" void __imp__sub_825FFA78(PPCContext& __restrict, uint8_t*);
extern "C" void __imp__sub_8261B130(PPCContext& __restrict, uint8_t*);
extern "C" void __imp__sub_82607140(PPCContext& __restrict, uint8_t*);  // cvhd_recomp.116.o
extern "C" void __imp__sub_82615358(PPCContext& __restrict, uint8_t*);  // cvhd_recomp.108.o
#define orig_82607140 __imp__sub_82607140
#define orig_82615358 __imp__sub_82615358
#define sub_82607140 native_82607140
#define sub_82615358 native_82615358
#define orig_824D3CB8 __imp__sub_824D3CB8
#define orig_825FF700 __imp__sub_825FF700
#define orig_825FFA78 __imp__sub_825FFA78
#define orig_8261B130 __imp__sub_8261B130
#define sub_824D3CB8 native_824D3CB8
#define sub_825FF700 native_825FF700
#define sub_825FFA78 native_825FFA78
#define sub_8261B130 native_8261B130
#else
#include "guest_orig.inc"
extern "C" void __imp__sub_8261B130(PPCContext& __restrict ctx, uint8_t* base) { orig_8261B130(ctx, base); }
#endif
// the job hooks of guest_hooks.cpp: the switches, and the outside calls of the lock's waiter (never made here)
#include "../switch/host/include/rex/nx_guest_lock.h"
extern "C" {
int rex_nx_fast_lock = 1, rex_nx_batch0_first = 1;
}
#ifdef __SWITCH__
extern "C" void rex_nx_waited_add(unsigned long long) {}
extern "C" void rex_nx_lock_stuck(const void*) {}
void svcSleepThread(s64) {}
#endif
#ifndef SHIPPED
extern "C" void __imp__sub_82607140(PPCContext& __restrict ctx, uint8_t* base) { orig_82607140(ctx, base); }
extern "C" void __imp__sub_82615358(PPCContext& __restrict ctx, uint8_t* base) { orig_82615358(ctx, base); }
#endif
// the window here is outside the physical arena, so the dirty mark of the packer is recorded, not compared
static uint32_t g_mark_at, g_mark_len;
#define CVHD_MARK(guest, n) (g_mark_at = (guest), g_mark_len = (n))
#include "guest_native.inc"

#ifdef BARE
static long sys3(long n, long a, long b, long c) {
  register long x8 asm("x8") = n, x0 asm("x0") = a, x1 asm("x1") = b, x2 asm("x2") = c;
  asm volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2) : "memory");
  return x0;
}
static void print(const char* s) { sys3(64, 1, long(s), long(std::strlen(s))); }
#else
static void print(const char* s) { std::fputs(s, stdout); }
#endif
static void print_num(long long v) {
  char buf[24], *p = buf + 23;
  *p = 0;
  unsigned long long u = v;
  do *--p = char('0' + u % 10); while (u /= 10);
  print(p);
}

using Fn = void (*)(PPCContext& __restrict, uint8_t*);
alignas(64) static PPCContext in, ca, cb;
static int failures, nan_cases;

// GCC may swap the operands of an add or multiply, and two NaN operands then leave the other one's payload: words
// that are NaN on both sides are counted apart, not failed.
static bool nan32(uint32_t v) { return (v & 0x7FFFFFFF) > 0x7F800000; }
static bool nan64(uint64_t v) { return (v & 0x7FFFFFFFFFFFFFFFull) > 0x7FF0000000000000ull; }
static void forgive_nans(uint8_t* got, const uint8_t* want, size_t size, bool guest_memory, bool* forgiven) {
  for (size_t i = 0; i + 8 <= size; i += 8) {
    if (std::memcmp(got + i, want + i, 8) == 0) continue;
    uint64_t a, b;
    std::memcpy(&a, got + i, 8), std::memcpy(&b, want + i, 8);
    if (!guest_memory && nan64(a) && nan64(b)) {
      std::memcpy(got + i, want + i, 8), *forgiven = true;
      continue;
    }
    for (size_t j = i; j < i + 8; j += 4) {
      uint32_t x, y;
      std::memcpy(&x, got + j, 4), std::memcpy(&y, want + j, 4);
      if (guest_memory) x = __builtin_bswap32(x), y = __builtin_bswap32(y);
      if (x != y && nan32(x) && nan32(y)) std::memcpy(got + j, want + j, 4), *forgiven = true;
    }
  }
}

#if defined(__SWITCH__) && !defined(__SWITCH2__) && defined(__aarch64__)
#define HAS_RULES  // the two FPU flush rules of sdk-edits.py 43: FlushMask = the SDK's, 0 = no switches
using Platform = rex::platform::FPSCRPlatform;
constexpr uint32_t kFz = 1u << 24;  // FZ16 (bit 19) does not exist on the Cortex-A57
static uint64_t read_fpsr() {
  uint64_t v;
  asm volatile("mrs %0, fpsr" : "=r"(v));
  return v;
}
static void clear_fpsr() { asm volatile("msr fpsr, xzr"); }
#endif

// fn from the start state; either flush mode on entry
static void run_once(Fn fn, PPCContext& ctx, int iteration) {
  std::memcpy(arena, start, kSize);
  std::memcpy(&ctx, &in, sizeof(PPCContext));
  ctx.fpscr.disableFlushModeUnconditional();
  if (iteration & 1) ctx.fpscr.enableFlushModeUnconditional();
#ifdef HAS_RULES
  clear_fpsr();
#endif
  fn(ctx, arena - kBase);
}

static void compare(const char* name, Fn orig, Fn native, int iteration) {
  run_once(orig, ca, iteration);
  std::memcpy(after, arena, kSize);
  run_once(native, cb, iteration);
  bool forgiven = false;
#ifndef STRICT
  forgive_nans(arena, after, kSize, true, &forgiven);
  forgive_nans(reinterpret_cast<uint8_t*>(&cb), reinterpret_cast<uint8_t*>(&ca), sizeof(PPCContext), false, &forgiven);
#endif
  nan_cases += forgiven;
  const bool mem = std::memcmp(arena, after, kSize) != 0, regs = std::memcmp(&ca, &cb, sizeof(PPCContext)) != 0;
  if (!mem && !regs) return;
  if (failures++ < 10) {
    print("FAIL "), print(name), print(" case "), print_num(iteration);
    if (mem)
      for (uint32_t i = 0; i < kSize; i++)
        if (arena[i] != after[i]) {
          uint32_t x, y;
          std::memcpy(&x, after + (i & ~3u), 4), std::memcpy(&y, arena + (i & ~3u), 4);
          print(" memory at "), print_num(kBase + (i & ~3u)), print(" generated "), print_num(__builtin_bswap32(x));
          print(" native "), print_num(__builtin_bswap32(y)), print(" sp "), print_num(in.r1.u32);
          break;
        }
    if (regs)
      for (size_t i = 0; i < sizeof(PPCContext); i++)
        if (reinterpret_cast<uint8_t*>(&ca)[i] != reinterpret_cast<uint8_t*>(&cb)[i]) {
          print(" context offset "), print_num(i);
          break;
        }
    print("\n");
  }
}

static void fail(const char* what, const char* name, int iteration) {
  if (failures++ < 10) print("FAIL "), print(what), print(" "), print(name), print(" case "), print_num(iteration), print("\n");
}

#ifdef HAS_RULES
static int clean_cases, denorm_cases, denorm_differ;

static void set_rule(uint32_t flush) {
  rex::platform::rex_nx_fpcr_flush = flush;
  Platform::setcsr(Platform::getcsr() & ~uint32_t(Platform::FlushMask));  // no FZ left from the run before
}

// The new rule against the SDK's, the same machine code twice: byte-equal whenever no operation met a denormal.
static void compare_rules(const char* name, Fn fn, int iteration) {
  set_rule(Platform::FlushMask);
  run_once(fn, ca, iteration);
  const uint64_t flags = read_fpsr();
  if (bool(Platform::getcsr() & kFz) != bool(ca.fpscr.csr & kFz)) fail("FZ under the SDK's rule", name, iteration);
  std::memcpy(after, arena, kSize);
  set_rule(0);
  run_once(fn, cb, iteration);
  if (Platform::getcsr() & kFz) fail("FZ under the new rule", name, iteration);
  const bool differ = std::memcmp(arena, after, kSize) != 0 || std::memcmp(&ca, &cb, sizeof(PPCContext)) != 0;
  if (flags & 0x88) {  // IDC (input denormal) or UFC (underflow): the rules may differ
    denorm_cases++, denorm_differ += differ;
  } else {
    clean_cases++;
    if (differ) fail("rules differ without a denormal,", name, iteration);
  }
}

static void check_rules_setup() {
  // the flags that split the cases must work here
  volatile float tiny = 1e-40f, small = 1e-20f, one = 1.0f, r;
  set_rule(0);
  Platform::setcsr(Platform::getcsr() | kFz);
  clear_fpsr();
  r = tiny * one;
  const bool idc = read_fpsr() & 0x80;
  clear_fpsr();
  r = small * small;
  const bool ufc = read_fpsr() & 0x08;
  if (!idc || !ufc) fail("flush flags", "probe", 0);
  // under both rules a rounding mode still reaches FPCR (mtfsf, context restore); FZ only under the SDK's rule
  for (uint32_t rule : {uint32_t(Platform::FlushMask), 0u}) {
    const auto expect = [rule](const char* what) {
      const uint32_t fpcr = Platform::getcsr();
      if ((fpcr & Platform::RoundMaskVal) != Platform::GuestToHost[1] || bool(fpcr & kFz) != bool(rule) ||
          !(ca.fpscr.csr & kFz) || ca.fpscr.loadFromHost() != 1)
        fail("rounding", what, rule != 0);
      ca.fpscr.storeFromGuest(0);
    };
    set_rule(rule);
    ca.fpscr = PPCContext{}.fpscr;
    ca.fpscr.loadFromHost();
    ca.fpscr.enableFlushModeUnconditional();
    ca.fpscr.storeFromGuest(1);
    expect("storeFromGuest");
    ca.fpscr.restoreGuestBits(uint32_t(Platform::FlushMask) | uint32_t(Platform::GuestToHost[1]));
    expect("restoreGuestBits");
  }
  // InitHost (XThread::Execute) leaves no FZ that the host had
  set_rule(0);
  Platform::setcsr(Platform::getcsr() | kFz);
  ca.fpscr = PPCContext{}.fpscr;
  ca.fpscr.InitHost();
  if (Platform::getcsr() & kFz) fail("FZ after", "InitHost", 0);
}
#endif

// native == generated under each rule; new rule == SDK rule for both
static void check(const char* name, Fn orig, Fn native, int iteration) {
#ifdef HAS_RULES
  set_rule(Platform::FlushMask);
  compare(name, orig, native, iteration);
  set_rule(0);
  compare(name, orig, native, iteration);
  compare_rules(name, orig, iteration);
  compare_rules(name, native, iteration);
#else
  compare(name, orig, native, iteration);
#endif
}

static void reset() {
  uint32_t* words = reinterpret_cast<uint32_t*>(&in);
  for (size_t i = 0; i < sizeof(PPCContext) / 4; i++) words[i] = rnd();
  in.fpscr = PPCContext{}.fpscr;
  in.fpscr.loadFromHost();
  in.r1.u64 = kStack;
  for (uint32_t i = 0; i < 0x200; i += 4) put(start, kStack - 0x100 + i, rnd());
}

static uint32_t get(const uint8_t* mem, uint32_t guest) {
  uint32_t be;
  std::memcpy(&be, mem + (guest - kBase), 4);
  return __builtin_bswap32(be);
}

// The job hooks. A job struct of the guest's job system, its items and the worker's TLS inside the window.
constexpr uint32_t kJob = kBase + 0x200, kItems = kBase + 0x400, kJobObj = kBase + 0x2800, kVtable = kBase + 0x2840,
                   kTlsPtr = kBase + 0x2900, kTls = kBase + 0x2A00, kDraw = 0x825BD850u;
static void job_setup(uint32_t total, uint32_t chunk, uint32_t left, uint32_t object, uint32_t fn) {
  put(start, kJob + 80, kItems), put(start, kJob + 84, left), put(start, kJob + 100, chunk), put(start, kJob + 104, total);
  put(start, kItems, object), put(start, kJobObj, kVtable), put(start, kVtable + 4, fn);
  put(start, kTlsPtr, kTls);
  in.r3.u64 = kJob, in.r13.u64 = kTlsPtr;
}

static void check_job_hooks() {
  static uint8_t seen[600];
  for (int it = 0; it < 20000; it++) {
    reset();
    // the lock, free: any word of the window
    in.r3.u64 = kBox + 4 * (rnd() % 64);
    put(start, in.r3.u32, 0);
    check("82615358", orig_82615358, sub_82615358, it);

    // one claim, where the hook must leave the body's answer: switched off, another pass, no object, nothing left
    const bool main_case = it % 3 == 0;  // level 2's draw pass: 481 items in batches of 16
    const uint32_t total = main_case ? 481 : 1 + rnd() % 600;
    const uint32_t chunk = main_case ? 16 : rnd() % 4 == 0 ? 1 : 1 + rnd() % 16;
    const uint32_t batches = (total - 1) / chunk + 1;
    rex_nx_batch0_first = it & 1;
    job_setup(total, chunk, rnd() % (batches + 1), it % 7 ? kJobObj : 0, rex_nx_batch0_first ? 0x825BD7D0u : kDraw);
    check("82607140", orig_82607140, sub_82607140, it);

    // the draw pass with the switch on: every item once, batch 0 first, then N-1 ... 1
    rex_nx_batch0_first = 1;
    reset();
    job_setup(total, chunk, batches, kJobObj, kDraw);
    std::memcpy(arena, start, kSize);
    std::memcpy(&ca, &in, sizeof(PPCContext));
    std::memset(seen, 0, sizeof(seen));
    uint32_t claims = 0, sum = 0;
    for (; claims <= batches; claims++) {
      ca.r3.u64 = kJob;
      sub_82607140(ca, arena - kBase);
      const uint32_t item = ca.r3.u32;
      if (!item) break;
      uint32_t first = (item - kItems) / 8, count = 1;
      if (chunk != 1) {
        if (item != kTls + 8 || get(arena, item) != 0x829032A0u || get(arena, item + 4) != kTls + 16) fail("span item", "82607140", it);
        first = (get(arena, item + 8) - kItems) / 8, count = get(arena, item + 12);
      }
      if (first != (claims ? batches - claims : 0) * chunk) fail("batch order", "82607140", it);
      for (uint32_t i = first; i < first + count && i < total; i++) seen[i]++;
      sum += count;
    }
    if (claims != batches || sum != total) fail("batch count", "82607140", it);
    for (uint32_t i = 0; i < total; i++)
      if (seen[i] != 1) {
        fail("an item not exactly once", "82607140", it);
        break;
      }
  }
  rex_nx_batch0_first = 1;
}

static int run() {
  static const uint32_t half[4] = {0x3F000000, 0x3F000000, 0x3F000000, 0x3F000000};
  for (uint32_t i = 0; i < kSize; i++) start[i] = uint8_t(rnd());
#ifdef HAS_RULES
  check_rules_setup();
#endif
  check_job_hooks();

  for (int it = 0; it < 400000; it++) {
    reset();
    for (uint32_t i = 0; i < 0x40; i += 4) put(start, kBox + i, rnd_float());
    for (int i = 0; i < 4; i++) put(start, kConst + 4 * i, it & 2 ? rnd_float() : half[i]);
    // vec2 add; the two-corner box with its output over an input in some cases; point in box
    in.r3.u64 = kBox + 4 * (rnd() % 12), in.r4.u64 = kBox + 4 * (rnd() % 12), in.r5.u64 = kBox + 4 * (rnd() % 12);
    check("824D3CB8", orig_824D3CB8, sub_824D3CB8, it);
    check("825FF700", orig_825FF700, sub_825FF700, it);
    in.r3.u64 = kBox + 4 * (rnd() % 12), in.r4.u64 = kBox + 4 * (rnd() % 12);
    check("825FFA78", orig_825FFA78, sub_825FFA78, it);
  }

  for (int it = 0; it < 6000; it++) {
    reset();
    // constants: random (finite or not) in half of the cases, small plain ones in the other
    for (uint32_t i = 0; i < 64; i += 4) {
      PPCRegister t;
      t.f32 = float(int(rnd() % 2001) - 1000) / 16.0f;
      put(start, kData + 28096 + i, it & 2 ? rnd_float() : t.u32);
    }
    if (it & 4)  // the flag / shift vector as integers
      for (uint32_t i = 0; i < 16; i += 4) put(start, kData + 28128 + i, rnd());
    const uint32_t count = it % 17 == 0 ? 0 : 1 + rnd() % 24;
    const uint32_t src = kSrc + 4 * (rnd() % 8) + (it % 31 == 0 ? 2 : 0);  // any word alignment; some not word aligned
    for (uint32_t i = 0; i < 0x500; i += 4) put(start, kSrc + i, rnd_float());
    g_dst = it % 5 == 0 ? src + 4 * (rnd() % 24) - 32 : kDst + 4 * (rnd() % 8);  // some overlap the source
    g_ok = it % 19 != 0;
    put(start, kObj + 404, 0), put(start, kObj + 416, count), put(start, kObj + 424, src);
    in.r3.u64 = kObj, in.r4.u64 = kObj, in.r5.u64 = kOut;
    g_mark_at = g_mark_len = 0;
    check("8261B130", orig_8261B130, sub_8261B130, it);
    const bool packs = g_ok && count && (src & 3) == 0;  // else: nothing written, or the recompiled body
    if (g_mark_len != (packs ? count * 20 : 0) || (packs && g_mark_at != (g_dst & ~3u))) {
      if (failures++ < 10) print("FAIL dirty mark, case "), print_num(it), print("\n");
    }
  }
#ifdef HAS_RULES
  if (!clean_cases || !denorm_cases || !denorm_differ) fail("empty group", "rules", 0);  // the switch must do something
  print("rules: equal without denormals "), print_num(clean_cases), print(", with denormals "), print_num(denorm_cases);
  print(" of which different "), print_num(denorm_differ), print("\n");
#endif
  print("failures: "), print_num(failures), print(", NaN-payload-only cases: "), print_num(nan_cases), print("\n");
  return failures != 0;
}

#ifdef BARE
extern "C" void _start() { sys3(93, run(), 0, 0); __builtin_unreachable(); }
#else
int main() { return run(); }
#endif

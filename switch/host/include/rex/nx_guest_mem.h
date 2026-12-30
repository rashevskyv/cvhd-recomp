// Cheaper guest loads and stores in the generated code (Switch). tools/nx_fast_codegen.py includes this file at the end
// of the memory macros of every generated *_pch.h and puts REX_LOOP_BARRIER() at every guest loop that loads.
// From the TMNT port (branch tmnt-perf: 6113faf, 3a55729, 1207061). Same host addresses and dirty marks as the macros
// it replaces, with two changes:
//  - a predicted branch on the top four address bits replaces the fold table load. An access through r1 (the guest
//    stack, 0x70000000-0x7EFFFFFF: never folded) has no branch, and a stack store no dirty mark.
//  - loads are not volatile (CVHD_KEEP_VOLATILE=ON: as before, to compare). Stores stay volatile, the mark stays
//    after its store.
#pragma once

#include <string_view>

// The text of the macro argument tells a stack access at compile time: "ctx.r1.u32" or "ctx.r1.u32 + <number>".
// An index register ("ctx.r1.u32 + r12.u32", r12 is a local) can point anywhere and is not one.
consteval bool rex_nx_stack_ea(std::string_view s) {
  if (!s.starts_with("ctx.r1.u32")) return false;
  s.remove_prefix(10);
  return s.empty() || (s.starts_with(" + ") && s.find_first_not_of("-0123456789", 3) == std::string_view::npos);
}
// stwu / stwux r1, the store at the entry of every function with a frame: the codegen prints its address as `ea`,
// which is the new r1 there (tools/nx_fast_codegen.py checks every place).
consteval bool rex_nx_frame(std::string_view ea, std::string_view value) { return ea == "ea" && value == "ctx.r1.u32"; }
static_assert(rex_nx_stack_ea("ctx.r1.u32") && rex_nx_stack_ea("ctx.r1.u32 + 80") && rex_nx_stack_ea("ctx.r1.u32 + -16"));
static_assert(!rex_nx_stack_ea("ctx.r1.u32 + r12.u32") && !rex_nx_stack_ea("ctx.r11.u32 + 8") &&
              !rex_nx_stack_ea("ctx.r10.u32") && !rex_nx_stack_ea("r31.u32 + 4") && !rex_nx_stack_ea("ea"));
static_assert(rex_nx_frame("ea", "ctx.r1.u32") && !rex_nx_frame("ea", "ctx.r11.u32"));

// Top nibbles with a fold: 7 (only 0x7F...), 9, C-F. A store takes the slow way for A and B too (dirty marks).
static_assert([] {
  for (u32 i = 0; i < 256; i++) {
    const u32 f = (i << 24) + 0x123456u + (u32)rex_nx_offsets.v[i];
    if (rex_nx_offsets.v[i] && !((0xF280u >> (i >> 4)) & 1u)) return false;
    if ((rex_nx_offsets.v[i] || f >= 0xA0000000u) && !((0xFE80u >> (i >> 4)) & 1u)) return false;
  }
  return true;
}());

static inline __attribute__((always_inline)) u8* rex_nx_load_addr(u8* base, u32 a, bool stack) {
  if (!stack && __builtin_expect((0xF280u >> (a >> 28)) & 1u, 0)) return base + a + rex_nx_host_offset(a);
  return base + a;
}
static inline __attribute__((always_inline)) u8* rex_nx_store_addr(u8* base, u32 a, bool stack) {
  if (!stack && __builtin_expect((0xFE80u >> (a >> 28)) & 1u, 0)) {
    rex_nx_mark(a);
    return base + a + rex_nx_host_offset(a);
  }
  return base + a;
}
template <typename T>
static inline __attribute__((always_inline)) void rex_nx_store(u8* base, u32 a, T v, bool stack) {
  if (!stack && __builtin_expect((0xFE80u >> (a >> 28)) & 1u, 0)) {
    *(volatile T*)(base + a + rex_nx_host_offset(a)) = v;
    rex_nx_mark(a);
    return;
  }
  *(volatile T*)(base + a) = v;
}

// Without volatile, GCC -O3 takes the load of a polling loop (a wait for another thread or the GPU) out of the loop.
// The barrier at the loop header makes every iteration read guest memory again. It clobbers the guest window only.
#if defined(CVHD_KEEP_VOLATILE)
#define REX_GUEST_VOLATILE volatile
#define REX_LOOP_BARRIER() ((void)0)
#else
#define REX_GUEST_VOLATILE
#define REX_LOOP_BARRIER() __asm__ __volatile__("" : "+m"(*(uint8_t (*)[0x100000000ull])base))
#endif

#undef REX_RAW_ADDR
#undef REX_RAW_STORE_ADDR
#undef REX_LOAD_U8
#undef REX_LOAD_U16
#undef REX_LOAD_U32
#undef REX_LOAD_U64
#undef REX_STORE_U8
#undef REX_STORE_U16
#undef REX_STORE_U32
#undef REX_STORE_U64
#define REX_RAW_ADDR(x) rex_nx_load_addr(base, (u32)(x), rex_nx_stack_ea(#x))
#define REX_RAW_STORE_ADDR(x) rex_nx_store_addr(base, (u32)(x), rex_nx_stack_ea(#x))
#define REX_LOAD_U8(x) (*(REX_GUEST_VOLATILE u8*)rex_nx_load_addr(base, (u32)(x), rex_nx_stack_ea(#x)))
#define REX_LOAD_U16(x) __builtin_bswap16(*(REX_GUEST_VOLATILE u16*)rex_nx_load_addr(base, (u32)(x), rex_nx_stack_ea(#x)))
#define REX_LOAD_U32(x) __builtin_bswap32(*(REX_GUEST_VOLATILE u32*)rex_nx_load_addr(base, (u32)(x), rex_nx_stack_ea(#x)))
#define REX_LOAD_U64(x) __builtin_bswap64(*(REX_GUEST_VOLATILE u64*)rex_nx_load_addr(base, (u32)(x), rex_nx_stack_ea(#x)))
#define REX_STORE_U8(x, y) rex_nx_store<u8>(base, (u32)(x), (y), rex_nx_stack_ea(#x))
#define REX_STORE_U16(x, y) rex_nx_store<u16>(base, (u32)(x), __builtin_bswap16(y), rex_nx_stack_ea(#x))
#define REX_STORE_U32(x, y) rex_nx_store<u32>(base, (u32)(x), __builtin_bswap32(y), rex_nx_stack_ea(#x) || rex_nx_frame(#x, #y))
#define REX_STORE_U64(x, y) rex_nx_store<u64>(base, (u32)(x), __builtin_bswap64(y), rex_nx_stack_ea(#x))

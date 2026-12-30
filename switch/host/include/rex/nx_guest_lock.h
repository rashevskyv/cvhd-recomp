#pragma once
// The game's spin lock (sub_82615358, guest_hooks.cpp) as a native lock. The guest body adds 1 to the word until the
// old value was 0 and releases with a store of 0, so a waiter burns its whole time slice; on a core shared by
// time-sliced priority-0x3B threads the owner then waits up to 10 ms for the core (console 0.368, level 2: 28-35 ms
// frames with three workers in this loop). Here a waiter waits for 0 and takes the word with 0 -> 1 (guest big-endian),
// in the same three steps as __wrap_rmutexLock (switch_compat.c): spin 20 us, yield with core migration up to 500 us,
// then sleep 20 us in a loop.
#include <cstdint>
#ifdef __SWITCH__
#include <switch.h>
extern "C" void rex_nx_waited_add(unsigned long long ticks);  // switch_nx.cpp: a wait is not work
#else
#include <chrono>
#include <thread>
#endif

inline void nx_guest_lock(uint32_t* word) {
  constexpr uint32_t kHeld = 0x01000000u;  // guest 1
  uint32_t expected = 0;
  if (__atomic_compare_exchange_n(word, &expected, kHeld, false, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED)) return;
#ifdef __SWITCH__
  const uint64_t t0 = armGetSystemTick();
  const auto waited = [t0] { return armGetSystemTick() - t0; };
  constexpr uint64_t kSpin = 384, kYield = 9600;  // 20 us and 500 us at 19.2 MHz
#else
  const auto t0 = std::chrono::steady_clock::now();
  const auto waited = [t0] {
    return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
  };
  constexpr uint64_t kSpin = 20, kYield = 500;
#endif
  for (;;) {
    if (__atomic_load_n(word, __ATOMIC_RELAXED) == 0) {
      expected = 0;
      if (__atomic_compare_exchange_n(word, &expected, kHeld, false, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED)) return;
    }
    const uint64_t w = waited();
#ifdef __SWITCH__
    if (w < kSpin) {
      __asm__ volatile("yield");
      continue;
    }
    const uint64_t t = armGetSystemTick();
    svcSleepThread(w < kYield ? -1 : 20000);  // -1 = YieldWithCoreMigration
    rex_nx_waited_add(armGetSystemTick() - t);
#else
    if (w < kSpin) continue;
    if (w < kYield) std::this_thread::yield();
    else std::this_thread::sleep_for(std::chrono::microseconds(20));
#endif
  }
}

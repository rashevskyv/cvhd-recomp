// Guest critical sections on a futex, Switch 1 (switch/sdk-edits.py section 39; host test: switch/host/cs_test.cpp).
// The SDK's own path hands the lock to a sleeping waiter: with four job workers on one lock every release waits ~15 us
// for that thread to wake (a lock convoy, 800+ waits in a long frame). Here the release frees the word and wakes one
// sleeper; whoever runs takes it.
// lock_count: -1 free (static guest data holds it), 0 held, 1 held and maybe slept on. Recursion leaves it alone.
#pragma once

#include <chrono>
#include <cstdint>

#ifdef __SWITCH__
#include <switch.h>

#include <rex/nx_trace.h>

// switch_nx.cpp, set in userAppInit before any guest code: spin microseconds before the sleep (file
// sdmc:/switch/cvhd/cslock_us), -1 = the SDK's event path. One protocol for the whole run: never change it later.
extern "C" volatile int rex_nx_cs_spin_us;
extern "C" void rex_nx_waited_add(unsigned long long ticks);

inline void NxCsSleep(int32_t* word) {  // returns at once when *word != 1
  svcWaitForAddress(word, ArbitrationType_WaitIfEqual, 1, -1);
}
inline void NxCsWake(int32_t* word) {
  svcSignalToAddress(word, SignalType_Signal, 0, 1);
}
#else
#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>

inline void NxCsSleep(int32_t* word) {
  syscall(SYS_futex, word, FUTEX_WAIT_PRIVATE, 1, nullptr, nullptr, 0);
}
inline void NxCsWake(int32_t* word) {
  syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, 1, nullptr, nullptr, 0);
}
#endif

template <class CS>
int32_t* NxCsWord(CS* cs) {  // the guest struct is packed; the word is 4-byte aligned in it
  return reinterpret_cast<int32_t*>(reinterpret_cast<char*>(cs) + __builtin_offsetof(CS, lock_count));
}

inline bool NxCsTake(int32_t* word) {
  int32_t free_word = -1;
  return __atomic_compare_exchange_n(word, &free_word, 0, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

// id: the guest address of the critical section, for the trace.
template <class CS>
void NxCsEnter(CS* cs, uint32_t self, uint32_t id, int spin_us) {
  if (cs->owning_thread == self) {
    cs->recursion_count++;
    return;
  }
  int32_t* word = NxCsWord(cs);
  if (!NxCsTake(word)) {
    bool taken = false;
    const auto end = std::chrono::steady_clock::now() + std::chrono::microseconds(spin_us);
    while (!taken && std::chrono::steady_clock::now() < end) {
#ifdef __aarch64__
      __asm__ volatile("yield");
#else
      __builtin_ia32_pause();
#endif
      taken = __atomic_load_n(word, __ATOMIC_RELAXED) == -1 && NxCsTake(word);
    }
    if (!taken) {
#ifdef __SWITCH__
      NxTraceSpan nx_trace_span(kNxWait, id);
      const uint64_t t0 = armGetSystemTick();
#endif
      // Taken as 1, not 0: others may still sleep, so this owner's release wakes one.
      while (__atomic_exchange_n(word, 1, __ATOMIC_SEQ_CST) != -1) NxCsSleep(word);
#ifdef __SWITCH__
      rex_nx_waited_add(armGetSystemTick() - t0);  // the busy/frame line
#endif
    }
  }
  (void)id;
  cs->owning_thread = self;
  cs->recursion_count = 1;
}

template <class CS>
bool NxCsTryEnter(CS* cs, uint32_t self) {
  if (cs->owning_thread == self) {
    cs->recursion_count++;
    return true;
  }
  if (!NxCsTake(NxCsWord(cs))) return false;
  cs->owning_thread = self;
  cs->recursion_count = 1;
  return true;
}

template <class CS>
void NxCsLeave(CS* cs, uint32_t id) {
  if (--cs->recursion_count != 0) return;
  cs->owning_thread = 0;
  int32_t* word = NxCsWord(cs);
  if (__atomic_exchange_n(word, -1, __ATOMIC_SEQ_CST) == 1) {
#ifdef __SWITCH__
    if (rex_nx_trace_on) rex_nx_trace_point(kNxSignal, id);
#endif
    NxCsWake(word);
  }
  (void)id;
}

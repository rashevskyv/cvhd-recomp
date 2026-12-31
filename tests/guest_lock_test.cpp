// The waiter of rex/nx_guest_lock.h under contention (PC build of the same loop; the Switch build yields and sleeps
// with svcSleepThread). The release is the game's: a store of 0.
//   g++ -O2 -std=c++20 -pthread -idirafter switch/host/include tests/guest_lock_test.cpp && ./a.out
// (-idirafter: switch/host/include has an endian.h for the Switch build that must not hide the PC's one)
#include <rex/nx_guest_lock.h>
#include <cstdio>
#include <vector>

int main() {
  uint32_t word = 0;
  long long counter = 0;
  constexpr int kThreads = 4, kRounds = 100000;
  std::vector<std::thread> threads;
  for (int t = 0; t < kThreads; t++)
    threads.emplace_back([&] {
      for (int i = 0; i < kRounds; i++) {
        nx_guest_lock(&word);
        counter++;  // not atomic: only the lock keeps it right
        if (i % 5000 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));  // waiters reach the sleep stage
        __atomic_store_n(&word, 0, __ATOMIC_RELEASE);
      }
    });
  for (std::thread& t : threads) t.join();
  std::printf("counter %lld of %d, word %u\n", counter, kThreads * kRounds, word);
  // a lock held for over 1 s: the waiter says so once, and still gets it
  const uint32_t before = g_nx_lock_stuck;
  nx_guest_lock(&word);
  std::thread late([&] { nx_guest_lock(&word); __atomic_store_n(&word, 0, __ATOMIC_RELEASE); });
  std::this_thread::sleep_for(std::chrono::milliseconds(1300));
  __atomic_store_n(&word, 0, __ATOMIC_RELEASE);
  late.join();
  std::printf("long waits said: %u\n", g_nx_lock_stuck - before);
  return counter != kThreads * kRounds || word != 0 || g_nx_lock_stuck - before != 1;
}

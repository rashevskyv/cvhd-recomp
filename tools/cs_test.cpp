// Host stress test of rex/nx_cs.h (Linux futex in place of the address arbiter):
// (-idirafter, not -I: switch/host/include has its own endian.h, which must not replace glibc's)
//   g++ -std=c++20 -O2 -Wall -pthread -idirafter switch/host/include tools/cs_test.cpp -o /tmp/cs_test && /tmp/cs_test
#include <rex/nx_cs.h>

#include <atomic>
#include <cstdio>
#include <random>
#include <thread>
#include <vector>
#undef NDEBUG
#include <cassert>

#pragma pack(push, 1)
struct Cs {  // the layout of X_RTL_CRITICAL_SECTION
  uint8_t header[16];
  int32_t lock_count;
  int32_t recursion_count;
  uint32_t owning_thread;
};
#pragma pack(pop)
static_assert(sizeof(Cs) == 28);

int main() {
  alarm(120);  // a lost wake-up ends the test by SIGALRM instead of a hang
  for (int spin_us : {0, 10}) {
    Cs cs{{}, -1, 0, 0};  // as static guest data, never initialised
    uint64_t counter = 0, expected[8] = {}, refused[8] = {};
    std::atomic<int> inside{0};
    std::vector<std::thread> threads;
    for (uint32_t self = 1; self <= 8; self++) {
      threads.emplace_back([&, self] {
        std::minstd_rand rng(self);
        for (int i = 0; i < 100000; i++) {
          if (rng() % 4 == 0) {
            if (!NxCsTryEnter(&cs, self)) {
              refused[self - 1]++;
              continue;
            }
          } else {
            NxCsEnter(&cs, self, 0, spin_us);
          }
          assert(inside.fetch_add(1) == 0);
          const int32_t word = cs.lock_count;
          assert(word == 0 || word == 1);
          const int depth = rng() % 3;
          for (int d = 0; d < depth; d++) {
            if (d & 1) assert(NxCsTryEnter(&cs, self));
            else NxCsEnter(&cs, self, 0, spin_us);
          }
          assert(cs.recursion_count == depth + 1);
          counter++;
          expected[self - 1]++;
          if (rng() % 1000 == 0) std::this_thread::sleep_for(std::chrono::microseconds(50));  // make others sleep
          for (int d = 0; d < depth; d++) NxCsLeave(&cs, 0);
          assert(cs.owning_thread == self && cs.recursion_count == 1);
          inside.fetch_sub(1);
          NxCsLeave(&cs, 0);
        }
      });
    }
    for (auto& t : threads) t.join();
    uint64_t total = 0, no = 0;
    for (int i = 0; i < 8; i++) total += expected[i], no += refused[i];
    assert(counter == total && total + no == 800000);
    assert(cs.lock_count == -1 && cs.recursion_count == 0 && cs.owning_thread == 0);
    std::printf("spin %2d us: %llu sections, %llu TryEnter refused: ok\n", spin_us, (unsigned long long)total,
                (unsigned long long)no);
  }
}

// src/gpu/gpu_fast_paths.h against the plain per-bit and per-register answers. No SDK:
//   g++ -std=c++20 -O1 -Wall -Wextra -Isrc/gpu tests/gpu_fast_paths_test.cpp -o gpu_fast_paths_test && ./gpu_fast_paths_test
#include <cassert>
#include <cstdio>
#include <random>

#include "gpu_fast_paths.h"

static bool Special(uint32_t i) { return (i >= 0x578 && i <= 0x57F) || i == 0xA31 || (i >= 0x1922 && i <= 0x1925); }

int main() {
  std::mt19937_64 rng(1);
  for (int n = 0; n < 2000; n++) {
    uint64_t map[4];
    for (auto& w : map) w = n == 0 ? 0 : n == 1 ? ~0ull : (n & 1) ? rng() : rng() & rng() & rng();
    int used = 0, in_runs = 0, end = -1;
    for (const cvhd::ConstRun& r : cvhd::BuildConstRuns(map)) {
      assert(r.count && int(r.start) > end);  // in order, never two runs that touch
      end = r.start + r.count;
      assert(end <= 256);
      for (int i = r.start; i < end; i++) assert((map[i >> 6] >> (i & 63)) & 1);
      in_runs += r.count;
    }
    for (int i = 0; i < 256; i++) used += (map[i >> 6] >> (i & 63)) & 1;
    assert(used == in_runs);
  }
  const uint32_t file = 0x5003;
  for (uint32_t start = 0; start < 0x2000; start++)
    for (uint32_t count : {0u, 1u, 2u, 7u, 64u, 0x900u}) {
      bool plain = count != 0;
      for (uint32_t i = start; i < start + count; i++) plain &= !Special(i);
      assert(cvhd::PlainRegisterRange(start, count, file) == plain);
    }
  assert(cvhd::PlainRegisterRange(file - 4, 4, file) && !cvhd::PlainRegisterRange(file - 4, 5, file));
  std::puts("gpu_fast_paths_test: ok");
}

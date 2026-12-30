// rex/nx_page_scan.h against the SDK's top-down loop (copied from BaseHeap::AllocRange) on random heaps.
//   g++ -O2 -std=c++20 -I switch/host/include tests/nx_page_scan_test.cpp && ./a.out
#include <rex/nx_page_scan.h>
#include <cstdio>
#include <random>
#include <vector>

static int64_t sdk_loop(const std::vector<uint8_t>& state, uint32_t low, uint32_t max_base, uint32_t count, uint32_t stride) {
  uint32_t start = UINT32_MAX;
  max_base -= max_base % stride;
  for (int64_t base = max_base; base >= low; base -= stride) {
    if (state[base] != 0) continue;
    start = uint32_t(base);
    const uint32_t end = uint32_t(base) + count - 1;
    bool any_taken = false;
    for (uint32_t page = uint32_t(base); !any_taken && page <= end; ++page) {
      if (state[page] != 0) {
        any_taken = true;
        if (count > page) {
          base = -1;
        } else {
          base = page - count;
          base -= base % stride;
          base += stride;
        }
        break;
      }
    }
    if (!any_taken) break;
    start = UINT32_MAX;
  }
  return start == UINT32_MAX ? -1 : int64_t(start);
}

int main() {
  std::mt19937 rng(1);
  const auto pick = [&](uint32_t n) { return uint32_t(rng() % n); };
  long long cases = 0, found = 0, failures = 0;
  for (int heap = 0; heap < 4000; heap++) {
    const uint32_t size = 1 + pick(heap % 4 ? 700 : 9000);
    std::vector<uint8_t> state(size, 0);
    std::vector<uint64_t> used((size + 63) / 64, 0);
    // regions of used pages, then some released again: from empty to full
    for (uint32_t i = 0, n = pick(1 + size / 3); i < n; i++) {
      const uint32_t first = pick(size), length = 1 + pick(i % 5 ? 8 : 200);
      const bool take = pick(4) != 0;
      for (uint32_t p = first; p < first + length && p < size; p++) state[p] = take, nx_page_mark(used.data(), p, take);
    }
    if (heap % 97 == 0)
      for (uint32_t p = 0; p < size; p++) state[p] = 1, nx_page_mark(used.data(), p, true);
    for (int call = 0; call < 500; call++) {
      const uint32_t stride = 1u << (call % 3 ? 0 : pick(5));
      const uint32_t low = pick(size), high = low + pick(size - low);
      const uint32_t count = 1 + pick(call % 4 ? 16 : high - low + 1);
      if (count > high - low + 1) continue;  // AllocRange refuses it before the search
      const uint32_t max_base = high + 1 - count;
      const int64_t want = sdk_loop(state, low, max_base, count, stride);
      const int64_t got = nx_page_find_top_down(used.data(), low, max_base, count, stride);
      cases++, found += want >= 0;
      if (want != got && failures++ < 10)
        std::printf("FAIL heap %d call %d: size %u low %u max_base %u count %u stride %u: sdk %lld bitmap %lld\n", heap, call,
                    size, low, max_base, count, stride, (long long)want, (long long)got);
    }
  }
  std::printf("%lld searches, %lld found a range, %lld differ\n", cases, found, failures);
  return failures != 0 || found == 0 || found == cases;
}

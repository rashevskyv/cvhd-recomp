#pragma once
// The free-range search of BaseHeap::AllocRange, top down, over one bit per used page instead of the SDK's page table
// (sdk-edits.py 44). The table has 16 bytes a page, ~2 MB for the 4 KB physical heap, and the SDK walks it page by
// page from the top: ~0.5 ms a call (console 0.368, level 2: every sample of AllocRange sat on the load of the base
// page's state). Same answer as the SDK's loop. Bit p % 64 of used[p / 64] = page p has a state.
#include <cstdint>

// the highest free page <= p, or -1
inline int64_t nx_page_prev_free(const uint64_t* used, int64_t p) {
  uint64_t mask = ~0ull >> (63 - (p & 63));
  for (int64_t w = p >> 6; w >= 0; w--, mask = ~0ull)
    if (const uint64_t free = ~used[w] & mask) return w * 64 + 63 - __builtin_clzll(free);
  return -1;
}

// the first used page in [from, to), or `to`
inline int64_t nx_page_next_used(const uint64_t* used, int64_t from, int64_t to) {
  for (int64_t p = from; p < to; p = (p | 63) + 1)
    if (const uint64_t bits = used[p >> 6] >> (p & 63)) {
      const int64_t q = p + __builtin_ctzll(bits);
      return q < to ? q : to;
    }
  return to;
}

// The highest base in [low, max_base] that is a multiple of `stride` with `count` free pages from it, or -1.
inline int64_t nx_page_find_top_down(const uint64_t* used, int64_t low, int64_t max_base, int64_t count, int64_t stride) {
  for (int64_t base = max_base - max_base % stride; base >= low;) {
    const int64_t free = nx_page_prev_free(used, base);
    if (free < 0) break;
    if (free != base) {  // no base above `free` can be free itself
      base = free - free % stride;
      continue;
    }
    const int64_t taken = nx_page_next_used(used, base, base + count);
    if (taken == base + count) return base;
    if (count > taken) break;
    base = taken - count;  // the next base has to end before the taken page
    base -= base % stride;
  }
  return -1;
}

inline void nx_page_mark(uint64_t* used, uint32_t page, bool is_used) {
  const uint64_t bit = 1ull << (page & 63);
  if (is_used) used[page >> 6] |= bit;
  else used[page >> 6] &= ~bit;
}

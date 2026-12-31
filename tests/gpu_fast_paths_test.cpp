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
  // FlatRegion against a 32x32 pixel model: a pixel it reports as covered must hold that colour.
  const float colors[2][4] = {{0, 0, 0, 0}, {1, 0, 0, 1}};
  auto rect = [&] {
    cvhd::Rect r{uint32_t(rng() % 4) * 8, uint32_t(rng() % 4) * 8, uint32_t(rng() % 4) * 8, uint32_t(rng() % 4) * 8};
    r.width = std::min(r.width, 32 - r.x);
    r.height = std::min(r.height, 32 - r.y);
    return r;
  };
  int hits = 0;
  for (int n = 0; n < 2000; n++) {
    cvhd::FlatRegion flat;
    int model[32][32];  // -1: unknown, else the colour index
    for (auto& row : model) for (int& p : row) p = -1;
    for (int op = 0; op < 40; op++) {
      const cvhd::Rect r = rect();
      const uint32_t kind = uint32_t(rng() % 10);
      if (kind == 0) {  // a draw or an upload
        flat.Reset();
        for (auto& row : model) for (int& p : row) p = -1;
      } else {
        const int c = kind == 1;
        flat.Fill(colors[c], r);
        for (uint32_t y = r.y; y < r.y + r.height; y++)
          for (uint32_t x = r.x; x < r.x + r.width; x++) model[y][x] = c;
      }
      const cvhd::Rect q = rect();
      for (int c = 0; c < 2; c++) {
        if (!q.width || !q.height || !flat.Holds(colors[c], q)) continue;
        hits++;
        for (uint32_t y = q.y; y < q.y + q.height; y++)
          for (uint32_t x = q.x; x < q.x + q.width; x++) assert(model[y][x] == c);
      }
    }
  }
  assert(hits > 1000);
  // The game's clear of the effect layer: three rectangles make the 1024x600 the resolve reads.
  cvhd::FlatRegion layer;
  layer.Fill(colors[0], {960, 0, 64, 600});
  layer.Fill(colors[0], {0, 592, 960, 8});
  assert(!layer.Covers({0, 0, 1024, 600}));
  layer.Fill(colors[0], {0, 0, 960, 592});
  assert(layer.Holds(colors[0], {0, 0, 1024, 600}) && !layer.Holds(colors[1], {0, 0, 1024, 600}));

  // The game's composite quad (as traced), then: a repeated corner, a half screen.
  const float quad[12] = {-1, -1, 0, 1, -1, 1, 0, 0, 1, -1, 1, 1};
  const float twice[12] = {-1, -1, 0, 1, -1, -1, 0, 0, 1, -1, 1, 1};
  const float half[12] = {-1, -1, 0, 1, -1, 0, 0, 0, 1, -1, 1, 1};
  assert(cvhd::IsViewportRect(quad) && !cvhd::IsViewportRect(twice) && !cvhd::IsViewportRect(half));
  std::puts("gpu_fast_paths_test: ok");
}

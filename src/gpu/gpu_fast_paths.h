// Hot paths of the command thread, without SDK types so that tests/gpu_fast_paths_test.cpp checks them on the PC.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace cvhd {

struct Rect {
  uint32_t x, y, width, height;
};

// What a colour image is known to hold: rectangles that are all one colour (clears since the last other write). A
// resolve of such an area needs no copy: the game clears an effect layer and copies the empty layer every frame.
// Every write that is not a fill of one colour must call Reset().
struct FlatRegion {
  static constexpr size_t kMaxRects = 16;
  float color[4] = {};
  std::vector<Rect> rects;

  void Reset() { rects.clear(); }

  void Fill(const float (&c)[4], Rect r) {
    if (std::memcmp(c, color, sizeof(color)) != 0) {
      rects.clear();
      std::memcpy(color, c, sizeof(color));
    }
    if (Covers(r)) return;
    if (rects.size() >= kMaxRects) rects.clear();
    rects.push_back(r);
  }

  // True when the rectangles cover r completely.
  bool Covers(Rect r) const { return !r.width || !r.height || CoveredFrom(0, r); }

  bool Holds(const float (&c)[4], Rect r) const { return std::memcmp(c, color, sizeof(color)) == 0 && Covers(r); }

  // Transparent black is the same bytes in every colour format of the backend.
  bool ColorIsZero() const { return !color[0] && !color[1] && !color[2] && !color[3]; }

 private:
  bool CoveredFrom(size_t i, Rect r) const {
    if (!r.width || !r.height) return true;
    if (i == rects.size()) return false;
    const Rect& a = rects[i];
    const uint32_t x0 = std::max(a.x, r.x), y0 = std::max(a.y, r.y);
    const uint32_t x1 = std::min(a.x + a.width, r.x + r.width), y1 = std::min(a.y + a.height, r.y + r.height);
    if (x0 >= x1 || y0 >= y1) return CoveredFrom(i + 1, r);
    // The parts of r around rect i: above, below, left, right.
    return CoveredFrom(i + 1, {r.x, r.y, r.width, y0 - r.y}) && CoveredFrom(i + 1, {r.x, y1, r.width, r.y + r.height - y1}) &&
           CoveredFrom(i + 1, {r.x, y0, x0 - r.x, y1 - y0}) && CoveredFrom(i + 1, {x1, y0, r.x + r.width - x1, y1 - y0});
  }
};

// True when three vertices of x, y, u, v are three different corners of the [-1, 1] square: as a rectangle list they
// cover the whole viewport.
inline bool IsViewportRect(const float (&v)[12]) {
  uint32_t corners = 0;
  for (int i = 0; i < 3; i++) {
    const float x = v[i * 4], y = v[i * 4 + 1];
    if ((x != 1.0f && x != -1.0f) || (y != 1.0f && y != -1.0f)) return false;
    corners |= 1u << ((x > 0) + 2 * (y > 0));
  }
  return __builtin_popcount(corners) == 3;
}

// A run of consecutive float constants a shader reads; start counts from its type's block of 256.
struct ConstRun {
  uint16_t start, count;
};

// The runs of a shader's constant map. The map never changes, and walking its 256 bits at every uniform upload was the
// hottest loop of a draw.
inline std::vector<ConstRun> BuildConstRuns(const uint64_t (&bitmap)[4]) {
  std::vector<ConstRun> runs;
  for (int i = 0; i < 256; i++) {
    if (!((bitmap[i >> 6] >> (i & 63)) & 1)) continue;
    if (!runs.empty() && runs.back().start + runs.back().count == i)
      runs.back().count++;
    else
      runs.push_back({uint16_t(i), 1});
  }
  return runs;
}

// Registers whose write does more than store the value (CommandProcessor::WriteRegister): scratch write-back,
// COHER_STATUS_HOST, the gamma ramp.
struct RegisterSpan {
  uint32_t first, last;
};
inline constexpr RegisterSpan kSpecialRegisters[] = {{0x0578, 0x057F}, {0x0A31, 0x0A31}, {0x1922, 0x1925}};

// True when [start, start + count) has no such register and lies inside the register file: the values can be
// byte-swapped straight into it.
inline bool PlainRegisterRange(uint32_t start, uint32_t count, uint32_t register_count) {
  const uint32_t end = start + count;
  if (!count || end > register_count) return false;
  for (const RegisterSpan& s : kSpecialRegisters)
    if (start <= s.last && end > s.first) return false;
  return true;
}

}  // namespace cvhd

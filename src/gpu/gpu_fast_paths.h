// Two hot paths of the command thread, without SDK types so that tests/gpu_fast_paths_test.cpp checks them on the PC.
#pragma once

#include <cstdint>
#include <vector>

namespace cvhd {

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

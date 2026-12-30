// The bench run's plain logic (no libnx, no SDK): the request file and the way through the menus.
// Used by switch/host/input/nx_input_driver.cpp and src/guest_hooks.cpp; host check: tools/nx_bench_test.cpp.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// What the guest shows now (src/guest_hooks.cpp reads it). -1 = not there.
struct NxBenchGuest {
  int page = -1;   // menu page id: 39 main, 40 single player, 30 character, 32 chapter, 34 start
  int state = -1;  // page manager: 5 = the page takes input
  int row = -1;    // page 40's cursor, 0..4 (4 = Start the Game)
  int scene = -1;  // gameplay scene state: 11 = play, 12 and up = the end and the results
  int load = -1;   // GameManager load state: 3 = running
  int index = -1;  // stage table index 0..5
  int id = -1;     // stage id
  bool starting = false;  // StageStart has run: no more menu presses
};

// The stage table's file suffixes (data/stage/stage00_NN) by table index.
inline constexpr int kNxBenchStages[] = {0, 1, 2, 5, 7, 8};

struct NxBenchRequest {
  unsigned seconds = 0;
  long long written = 0;  // "@<unix time>": the game wrote it for its next run; 0 = a person or the launcher did
  int stages[16] = {};    // suffixes
  int count = 0;
  bool lateflip = false, yield0 = false;  // A/B words (nx_trace.h), for every stage of the list
};

// "<seconds> [@time] [lateflip] [yield0] <stage> <stage> ...", for example "90 0 1 2 5 7 8". No stage = stage 0.
inline bool NxBenchParse(const char* line, NxBenchRequest& r) {
  r = NxBenchRequest{};
  char* p = nullptr;
  r.seconds = unsigned(std::strtoul(line, &p, 10));
  if (p == line || !r.seconds) return false;
  while (*p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (!*p) break;
    const size_t word = std::strcspn(p, " \t\r\n");
    const bool lateflip = word == 8 && !std::strncmp(p, "lateflip", 8), yield0 = word == 6 && !std::strncmp(p, "yield0", 6);
    if (lateflip || yield0) {
      r.lateflip |= lateflip;
      r.yield0 |= yield0;
      p += word;
      continue;
    }
    const bool stamp = *p == '@';
    char* end = nullptr;
    const long long v = std::strtoll(p + stamp, &end, 10);
    if (end == p + stamp) return false;
    p = end;
    if (stamp) {
      r.written = v;
      continue;
    }
    bool known = false;
    for (int s : kNxBenchStages) known |= s == v;
    if (!known || r.count == 16) return false;
    r.stages[r.count++] = int(v);
  }
  if (!r.count) r.count = 1;
  return true;
}

inline int NxBenchIndex(int suffix) {
  for (int i = 0; i < 6; i++)
    if (kNxBenchStages[i] == suffix) return i;
  return 0;
}

// The request for the runs after this one; false = this was the last stage.
inline bool NxBenchRest(const NxBenchRequest& r, long long now, char* out, size_t size) {
  if (r.count < 2) return false;
  int n = std::snprintf(out, size, "%u @%lld%s%s", r.seconds, now, r.lateflip ? " lateflip" : "",
                        r.yield0 ? " yield0" : "");
  for (int i = 1; i < r.count; i++) n += std::snprintf(out + n, size - n, " %d", r.stages[i]);
  return true;
}

enum class NxBenchKey { None, Start, A, B, Up, Down };

// One press for the screen shown. downs = presses of Down on page 40 since it came up (the caller keeps it).
inline NxBenchKey NxBenchMenu(int page, int row, int downs) {
  switch (page) {
    case 34: return NxBenchKey::None;          // the stage starts
    case 39:
    case 37: return NxBenchKey::A;             // main menu, the cursor is on Single Player
    case 40:                                   // Single Player: down to Start the Game
      if (row == 4 || downs > 10) return NxBenchKey::A;
      // ten downs and no row 4: the cursor read is wrong. Ten = twice round the five rows, so Up is Start the Game.
      return downs == 10 ? NxBenchKey::Up : NxBenchKey::Down;
    case 30:                                   // character, colour, chapter select: back
    case 32: return NxBenchKey::B;
    default: return NxBenchKey::Start;         // the title, or a page not seen before
  }
}

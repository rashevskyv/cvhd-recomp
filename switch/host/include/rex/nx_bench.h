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
  bool roam = false;                      // walk through the level (NxBenchRoam) instead of the walk near the start
  bool zoom = false;                      // the next camera view every 30 s (NxBenchZoomPress)
  bool entry = false;                     // the frame-chain trace at the stage's entry instead of mid-run
};

// "<seconds> [@time] [lateflip] [yield0] [roam] [zoom] [entry] <stage> ...", for example "90 0 1 2 5 7 8". No stage = stage 0.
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
    const bool roam = word == 4 && !std::strncmp(p, "roam", 4), zoom = word == 4 && !std::strncmp(p, "zoom", 4);
    const bool entry = word == 5 && !std::strncmp(p, "entry", 5);
    if (lateflip || yield0 || roam || zoom || entry) {
      r.lateflip |= lateflip;
      r.yield0 |= yield0;
      r.roam |= roam;
      r.zoom |= zoom;
      r.entry |= entry;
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
  int n = std::snprintf(out, size, "%u @%lld%s%s%s%s%s", r.seconds, now, r.lateflip ? " lateflip" : "",
                        r.yield0 ? " yield0" : "", r.roam ? " roam" : "", r.zoom ? " zoom" : "", r.entry ? " entry" : "");
  for (int i = 1; i < r.count; i++) n += std::snprintf(out + n, size - n, " %d", r.stages[i]);
  return true;
}

struct NxBenchMove {
  int dir = 0;  // -1 left, 0 stand, +1 right
  bool jump = false, blow = false;
};

// The roam walk (word "roam"), ms = since the stage was entered, stage = its file suffix. There is no position feedback,
// so the schedule is fixed: walk without blows (a ground blow stops the walk: the hero of the other walk stays in the
// first room), jump and double jump, blow in the air only; a climb block of short legs both ways; clear the enemies.
inline NxBenchMove NxBenchRoam(uint64_t ms, int stage) {
  const int d = stage == 1 ? -1 : 1;  // chapter 2 starts at the right end of its floor
  const auto hop = [](uint64_t t, int dir) {  // 2 s
    t %= 2000;
    return NxBenchMove{dir, t < 350 || (t >= 450 && t < 800), t >= 900 && t < 1000};
  };
  if (ms < 3000) return {d};
  if (ms < 45000) return hop(ms - 3000, d);
  const uint64_t t = (ms - 45000) % 77000;
  if (t < 4000) return {d};  // through low doors, into openings
  if (t < 28000) return hop(t - 4000, (t - 4000) / 4000 % 2 ? -d : d);
  if (t < 31000) return {0, false, (t - 28000) % 400 < 100};
  if (t < 71000) return hop(t - 31000, d);
  return hop(t - 71000, -d);  // out of a dead corner
}

// The right stick's press (word "zoom"): the game's next camera view at 40 s and then every 30 s. With the 10 s warm-up
// a 90 s run has 30 s in each of the three views.
inline bool NxBenchZoomPress(uint64_t ms) { return ms >= 40000 && (ms - 40000) % 30000 < 200; }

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

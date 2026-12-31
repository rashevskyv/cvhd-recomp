// Host check of the bench run's logic: g++ -std=c++17 tools/nx_bench_test.cpp -o /tmp/nx_bench_test && /tmp/nx_bench_test
#undef NDEBUG
#include <cassert>

#include "../switch/host/include/rex/nx_bench.h"

int main() {
  NxBenchRequest r;
  char rest[96];
  assert(NxBenchParse("90 0 1 2 5 7 8\r\n", r) && r.seconds == 90 && r.count == 6 && r.stages[5] == 8 && !r.written);
  assert(NxBenchRest(r, 1000, rest, sizeof(rest)) && !std::strcmp(rest, "90 @1000 1 2 5 7 8"));
  assert(NxBenchParse(rest, r) && r.written == 1000 && r.count == 5 && r.stages[0] == 1);
  assert(NxBenchParse("60", r) && r.count == 1 && r.stages[0] == 0 && !NxBenchRest(r, 1, rest, sizeof(rest)));
  assert(!NxBenchParse("", r) && !NxBenchParse("x", r) && !NxBenchParse("90 3", r) && !NxBenchParse("90 a", r));
  assert(NxBenchParse("90 lateflip yield0 0 1", r) && r.lateflip && r.yield0 && r.count == 2);
  assert(NxBenchRest(r, 1000, rest, sizeof(rest)) && !std::strcmp(rest, "90 @1000 lateflip yield0 1"));
  assert(NxBenchParse(rest, r) && r.lateflip && r.yield0 && r.count == 1 && r.stages[0] == 1);
  assert(NxBenchParse("90 0", r) && !r.lateflip && !r.yield0 && !NxBenchParse("90 yield 0", r));
  assert(NxBenchIndex(0) == 0 && NxBenchIndex(5) == 3 && NxBenchIndex(8) == 5);
  assert(NxBenchParse("90 roam 0 1", r) && r.roam && r.count == 2);
  assert(NxBenchRest(r, 1000, rest, sizeof(rest)) && !std::strcmp(rest, "90 @1000 roam 1"));
  assert(NxBenchParse(rest, r) && r.roam && !r.zoom && NxBenchParse("90 0", r) && !r.roam && !r.zoom);
  assert(NxBenchParse("90 zoom roam 0 1", r) && r.zoom && r.roam);
  assert(NxBenchRest(r, 1000, rest, sizeof(rest)) && !std::strcmp(rest, "90 @1000 roam zoom 1"));
  assert(NxBenchParse("90 entry 1 5", r) && r.entry && !r.zoom);
  assert(NxBenchRest(r, 1000, rest, sizeof(rest)) && !std::strcmp(rest, "90 @1000 entry 5"));
  // the roam walk: both ways, more of it away from the start, chapter 2 mirrored, a blow only when standing or in the air
  int away = 0, back = 0, jumps = 0;
  for (uint64_t ms = 0; ms < 200000; ms += 50) {
    const NxBenchMove m = NxBenchRoam(ms, 0), mirrored = NxBenchRoam(ms, 1);
    assert(m.dir >= -1 && m.dir <= 1 && mirrored.dir == -m.dir && mirrored.jump == m.jump);
    assert(!(m.blow && m.jump));
    away += m.dir > 0, back += m.dir < 0, jumps += m.jump;
  }
  assert(back > 0 && away > 3 * back && jumps > 0);
  assert(!NxBenchZoomPress(0) && NxBenchZoomPress(40000) && !NxBenchZoomPress(40200) && NxBenchZoomPress(70100) &&
         NxBenchZoomPress(100000));

  // page 40 from the top: four downs, then A
  int row = 0, downs = 0;
  while (NxBenchMenu(40, row, downs) == NxBenchKey::Down) row = (row + 1) % 5, downs++;
  assert(downs == 4 && NxBenchMenu(40, row, downs) == NxBenchKey::A);
  // the row cannot be read: ten downs, one up (row 4), A
  row = 0, downs = 0;
  while (NxBenchMenu(40, -1, downs) == NxBenchKey::Down) row = (row + 1) % 5, downs++;
  assert(row == 0 && NxBenchMenu(40, -1, downs) == NxBenchKey::Up && NxBenchMenu(40, -1, downs + 1) == NxBenchKey::A);
  assert(NxBenchMenu(-1, -1, 0) == NxBenchKey::Start && NxBenchMenu(39, -1, 0) == NxBenchKey::A);
  assert(NxBenchMenu(30, -1, 0) == NxBenchKey::B && NxBenchMenu(34, -1, 0) == NxBenchKey::None);
  std::puts("nx_bench_test: ok");
}

// Frame-chain trace, see include/rex/nx_trace.h. File: "FCT1", u32 threads, u64 tick frequency; per thread a header
// (char name[32], u32 priority, u32 core, u32 records, u32 dropped); then every thread's records in the same order.
#include <switch.h>

#include <atomic>
#include <cstdio>
#include <new>

#include <rex/nx_trace.h>

extern "C" void rex_nx_current_thread_name(char* out, unsigned long size);  // switch_nx.cpp

extern "C" {
volatile int rex_nx_trace_on = 0;
volatile int rex_nx_ab_lateflip = 0;
volatile int rex_nx_ab_yield0 = 0;
}

namespace {

constexpr uint32_t kSlots = 40;
// 2 MB a thread, made at its first record. A full buffer stops that thread; the reader cuts the frames there.
constexpr uint32_t kRecords = 65536;

struct Slot {
  char name[32];
  uint32_t priority, core;
  std::atomic<uint32_t> count;
  uint32_t dropped;
  NxTraceRecord* records;
};
Slot g_slots[kSlots];
std::atomic<uint32_t> g_used{0};
std::atomic<int> g_frames{0};
bool g_armed = false;
thread_local Slot* t_slot = nullptr;
thread_local bool t_out = false;  // no slot or no memory: this thread is not traced

uint32_t CpuTicks() {
  uint64_t v = 0;
  svcGetInfo(&v, InfoType_ThreadTickCount, CUR_THREAD_HANDLE, UINT64_MAX);
  return uint32_t(v);
}

Slot* Mine() {
  if (t_slot || t_out) return t_slot;
  t_out = true;  // also stops a second entry from the name lookup below
  const uint32_t i = g_used.fetch_add(1);
  if (i >= kSlots) return nullptr;
  Slot& s = g_slots[i];
  s.records = new (std::nothrow) NxTraceRecord[kRecords];
  if (!s.records) return nullptr;
  rex_nx_current_thread_name(s.name, sizeof(s.name));
  s32 priority = 0;
  svcGetThreadPriority(&priority, CUR_THREAD_HANDLE);
  s.priority = uint32_t(priority);
  s.core = svcGetCurrentProcessorNumber();
  t_slot = &s;
  return t_slot;
}

void Put(const NxTraceRecord& r) {
  Slot* s = Mine();
  if (!s) return;
  const uint32_t n = s->count.load(std::memory_order_relaxed);
  // a polling loop of one sleep (the guest's idle workers, ~10,000 a second; the 20 us ring waits) stays one record
  if ((r.kind == kNxSleep || r.kind == kNxRingWait) && n) {
    NxTraceRecord& last = s->records[n - 1];
    if (last.kind == r.kind && last.obj == r.obj && r.t0 - last.t1 < armGetSystemTickFreq() / 5000) {
      last.t1 = r.t1;
      last.cpu1 = r.cpu1;
      return;
    }
  }
  if (n == kRecords) {
    s->dropped++;
    return;
  }
  s->records[n] = r;
  s->count.store(n + 1, std::memory_order_release);
}

}  // namespace

extern "C" void rex_nx_trace_start(NxTraceRecord* r, uint32_t kind, uint32_t obj) {
  r->t0 = armGetSystemTick();
  r->cpu0 = CpuTicks();
  r->obj = obj;
  r->kind = kind;
}

extern "C" void rex_nx_trace_end(const NxTraceRecord* r) {
  if (!rex_nx_trace_on) return;
  NxTraceRecord done = *r;
  done.t1 = armGetSystemTick();
  done.cpu1 = CpuTicks();
  Put(done);
  if (done.kind == kNxCpSwap && g_frames.fetch_sub(1) == 1) rex_nx_trace_on = 0;
}

extern "C" void rex_nx_trace_point(uint32_t kind, uint32_t obj) {
  if (!rex_nx_trace_on) return;
  const uint64_t t = armGetSystemTick();
  const uint32_t cpu = CpuTicks();
  Put({t, t, cpu, cpu, obj, kind});
}

extern "C" void rex_nx_trace_sample(uint32_t thread, uint32_t name_hex, uint32_t pc) {
  if (!rex_nx_trace_on) return;
  const uint64_t t = armGetSystemTick();
  Put({t, t, thread, name_hex, pc, kNxSample});  // cpu0/cpu1 are not CPU ticks here: the reader skips them
}

extern "C" void rex_nx_trace_arm(unsigned frames) {
  if (g_armed) return;
  g_armed = true;
  g_frames = int(frames);
  rex_nx_trace_on = 1;
}

extern "C" void rex_nx_trace_write(const char* path) {
  if (!g_armed) return;
  rex_nx_trace_on = 0;
  svcSleepThread(10000000);  // a record on its way is finished
  FILE* fp = std::fopen(path, "wb");
  if (!fp) {
    std::printf("[nx] trace: cannot write %s\n", path);
    return;
  }
  const uint32_t n = g_used.load() < kSlots ? g_used.load() : kSlots;
  const uint64_t freq = armGetSystemTickFreq();
  std::fwrite("FCT1", 4, 1, fp);
  std::fwrite(&n, 4, 1, fp);
  std::fwrite(&freq, 8, 1, fp);
  uint32_t counts[kSlots], total = 0, dropped = 0;
  for (uint32_t i = 0; i < n; i++) {
    const Slot& s = g_slots[i];
    counts[i] = s.count.load(std::memory_order_acquire);
    total += counts[i];
    dropped += s.dropped;
    std::fwrite(s.name, sizeof(s.name), 1, fp);
    const uint32_t meta[4] = {s.priority, s.core, counts[i], s.dropped};
    std::fwrite(meta, sizeof(meta), 1, fp);
  }
  for (uint32_t i = 0; i < n; i++)
    if (counts[i]) std::fwrite(g_slots[i].records, sizeof(NxTraceRecord), counts[i], fp);
  std::fclose(fp);
  std::printf("[nx] trace: %s, %u threads, %u records, %u dropped, %d frame(s) not reached\n", path, n, total, dropped,
              g_frames.load() > 0 ? g_frames.load() : 0);
}

// Frame-chain trace (bench runs only) and the bench file's A/B words. Implementation: switch/host/nx_trace.cpp; reader:
// tools/frame_chain.py (same record layout). Each thread writes its own buffer: no lock and no log on the hot path.
#pragma once

#include <cstdint>

// One record. A span has t1 > t0; a point has t1 == t0. cpu = the thread's own CPU ticks (low 32 bits).
struct NxTraceRecord {
  uint64_t t0, t1;
  uint32_t cpu0, cpu1, obj, kind;
};
static_assert(sizeof(NxTraceRecord) == 32);

enum : uint32_t {
  kNxWait = 1,   // blocked: obj = the wait object
  kNxMultiWait,  // blocked: obj = the handle that woke it, 0 = the time limit
  kNxSleep,      // blocked: obj = the asked microseconds
  kNxRegWait,    // blocked: WAIT_REG_MEM, obj = the polled address
  kNxRingWait,   // blocked: the guest waits for the command thread (ring space or a D3D fence)
  kNxSignal,     // point: obj = the signalled object
  kNxVblank,     // span: the graphics interrupt, obj = source (0 = vblank)
  kNxGuestSwap,  // point: VdSwap
  kNxCpSwap,     // span: the command thread's swap; ends a traced frame
  kNxJob,        // span: one guest job, obj = its guest function
  kNxFlip,       // point: the guest's flip callback, obj = its argument as the game passed it
  kNxSample,     // point in the sampler thread's buffer: one PC sample of another thread. cpu0 = sampler's thread index,
                 // cpu1 = the hex of an "XThread%08X" name (0 = not one), obj = PC - NRO base
};

extern "C" {
extern volatile int rex_nx_trace_on;
extern volatile int rex_nx_ab_lateflip;  // bench word "lateflip": a late frame flips at once (src/guest_hooks.cpp)
extern volatile int rex_nx_ab_yield0;    // bench word "yield0": the guest's Sleep(0) yields (XThread::Delay)
void rex_nx_trace_start(NxTraceRecord* r, uint32_t kind, uint32_t obj);
void rex_nx_trace_end(const NxTraceRecord* r);
void rex_nx_trace_point(uint32_t kind, uint32_t obj);
void rex_nx_trace_sample(uint32_t thread, uint32_t name_hex, uint32_t pc);  // kNxSample, from the PC sampler
void rex_nx_trace_arm(unsigned frames);   // record until `frames` command-thread swaps are done
void rex_nx_trace_write(const char* path);  // no file when rex_nx_trace_arm was never called
}

struct NxTraceSpan {
  NxTraceRecord r;
  NxTraceSpan(uint32_t kind, uint32_t obj) {
    r.kind = 0;
    if (rex_nx_trace_on) rex_nx_trace_start(&r, kind, obj);
  }
  ~NxTraceSpan() {
    if (r.kind) rex_nx_trace_end(&r);
  }
};

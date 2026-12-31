// Nintendo Switch (libnx) start-up for the cvhd port: the log on the SD card, the clocks, the exit
// path and the crash report. Everything lives in sdmc:/switch/cvhd/. Adapted from the N64 port's
// host/switch/switch_nx.cpp (rashevskyv/CBFD-Recompiled, branch switch).
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <fcntl.h>
#include <sys/iosupport.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include <switch.h>

#include <rex/nx_menu.h>
#include <rex/nx_trace.h>

#include "cvhd_version.h"  // written by switch/build.sh: CVHD_VERSION, CVHD_BUILD_UTC

extern "C" {
// libnx's own exit (init.c): __appExit (userAppExit, then the services), then the function from
// envGetExitFuncPtr. No static destructors.
[[noreturn]] void __libnx_exit(int rc);
// The NRO's load address: _start, the first instruction (ELF address 0). Not __start__, which is an
// absolute 0 that is not relocated (the Xbox port). Crash addresses are given relative to it.
void _start(void);
// __libnx_exception_handler runs on this stack when a thread faults.
alignas(16) u8 __nx_exception_stack[0x4000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);
// Report crashes even when a debugger is attached.
u32 __nx_exception_ignoredebug = 1;
// nvdrv's transfer memory: libnx gives 8 MB; the N64 port needed 32 MB on hardware.
u32 __nx_nv_transfermem_size = 0x2000000;
const uint8_t* rex_nx_physical_base(void);  // memory_nx.cpp: the physical (0xA0000000) block
#ifdef __SWITCH2__
void rex_nx2_thread_start(void);  // switch2/host/nx2_exit.cpp: the thread that called this runs main
#else
// membench_nx.cpp
void rex_nx_membench(void);
// memory_nx.cpp: the RAM behind the guest memory, taken first.
void rex_nx_reserve_pool(void);
// libnx's heap bounds (newlib.c).
extern char* fake_heap_start;
extern char* fake_heap_end;
#endif
// Counted by the SDK's command processor (sdk-edits.py, WAIT_REG_MEM), printed every 2 s here.
volatile uint64_t rex_nx_wait_polls = 0, rex_nx_wait_sleep_ms = 0, rex_nx_wait_yields = 0, rex_nx_wait_slept_ticks = 0;
// WAIT_REG_MEM polls spin this long (ticks at 19.2 MHz) before the 1 ms sleeps: file sdmc:/switch/cvhd/cpspin_us, default 300.
volatile uint64_t rex_nx_cp_spin_ticks = 0;
// The sleep of an unmet WAIT_REG_MEM poll after the spin (microseconds): file sdmc:/switch/cvhd/cpsleep_us, default 100
// (the SDK capped it at 1 ms). The guest's main thread waits for the command processor to pass these packets (console
// 0.187: 8 sleeping polls per frame), so the sleep is latency on the frame's critical path. Eden 0.231: 1000 -> 100 us
// took the stage from 35.5 to 37.9 fps and the frames under 17 ms from 29% to 39%.
volatile uint64_t rex_nx_cp_sleep_us = 100;
void rex_nx_wait_report(void);  // threading_switch.cpp (sdk-edits): per-object wait profile
void rex_nx_rm_spin_enable(int on);  // switch_compat.c: recursive mutexes without the kernel hand-off
extern volatile unsigned long long rex_nx_rm_contended, rex_nx_rm_sleeps, rex_nx_rm_yields;
// Counted by the SDK's multi-object wait (threading_switch.cpp): calls, and waits that ended by the 20 ms cap.
volatile unsigned long long rex_nx_multi_waits = 0, rex_nx_multi_timeouts = 0;
// Spin before a plain wait sleeps (sdk-edits, PosixConditionBase::Wait): nanoseconds, file sdmc:/switch/cvhd/waitspin_us.
volatile unsigned long long rex_nx_wait_spin_ns = 30000, rex_nx_wait_spin_hits = 0, rex_nx_wait_spin_misses = 0;
// Guest critical sections (Switch 1, rex/nx_cs.h): spin microseconds before the futex sleep, -1 = the SDK's event
// path. File sdmc:/switch/cvhd/cslock_us, read once in userAppInit: two protocols must never meet on one lock word.
volatile int rex_nx_cs_spin_us = 10;
#ifndef __SWITCH2__
// The FPU flush bits that may reach FPCR (sdk-edits.py 43): 0 = the guest's mode switches leave FPCR alone. File
// sdmc:/switch/cvhd/fpcr = the SDK's rule. Set once in userAppInit, before the first guest thread.
uint32_t rex_nx_fpcr_flush = 0;
#endif
// The wait profile (threading_switch.cpp: two global mutexes on every wait and signal) and the PC sampler (it
// pauses the busy threads 100 times a second): only with the file sdmc:/switch/cvhd/prof (the sampler alone: sample).
volatile int rex_nx_waitprof = 0;
// memory_nx.cpp: dirty-page flushes asked by the command processor.
extern volatile uint64_t rex_nx_flush_calls, rex_nx_flush_pages;
// Counted by the SDK (sdk-edits.py: ExecutePacketType0, BaseHeap::AllocRange), printed every 2 s here: the type-0
// packets (single = one register, one-register = the same register count times) and the guest's page allocations.
volatile uint64_t rex_nx_type0_packets = 0, rex_nx_type0_single = 0, rex_nx_type0_onereg = 0, rex_nx_type0_regs = 0;
volatile uint64_t rex_nx_alloc_calls = 0, rex_nx_alloc_ticks = 0;
// Level 2 fixes, each with a file that turns it off (read once in userAppInit, before the first guest thread):
// the game's spin lock as a native lock (guest_hooks.cpp, file slowlock), batch 0 of the draw pass first (guest_hooks.cpp,
// file oldorder), the free-page search over a bitmap (sdk-edits.py 44; file oldpages = the SDK's walk of the page
// table, file checkpages = both, a line for every difference).
int rex_nx_fast_lock = 1, rex_nx_batch0_first = 1, rex_nx_page_scan = 1;
}

namespace {

const char* const kDataDir = "sdmc:/switch/cvhd";

Thread log_flush_thread;
volatile bool log_flush_running = false;

#ifdef __SWITCH2__
// Switch 2 (kaiHEN): no clock control. The process's cores, from the kernel (never assume 0-2 there).
u64 process_core_mask() {
    static u64 mask = 0;
    if (mask == 0 && (R_FAILED(svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0)) || mask == 0)) mask = 1;
    return mask;
}

// The n-th core of the process, counted round.
int process_core(unsigned n) {
    u64 mask = process_core_mask();
    for (n %= unsigned(__builtin_popcountll(mask)); n > 0; n--) mask &= mask - 1;
    return __builtin_ctzll(mask);
}

// A libnx thread at `priority`, or at the caller's own priority when the process may not use that level.
bool start_host_thread(Thread* thread, ThreadFunc func, int priority) {
    s32 own = 0x3B;
    svcGetThreadPriority(&own, CUR_THREAD_HANDLE);
    if (R_FAILED(threadCreate(thread, func, nullptr, nullptr, 0x4000, priority, -2)) &&
        R_FAILED(threadCreate(thread, func, nullptr, nullptr, 0x4000, own, -2))) {
        return false;
    }
    return R_SUCCEEDED(threadStart(thread));
}
#else
// Handheld memory is 1331 MHz by default: the port sets 1600 MHz itself (Hard Corps: Uprising's code with clocks=1).
// CPU and GPU stay at the system's rates (no overclock). The old rate comes back on exit.
struct Clock {
    const char* name;
    PcvModuleId module;
    u32 wanted;  // 0 = only read
    ClkrstSession session;
    bool open;
    u32 old;
    volatile u32 set;
    bool lowered;  // keep_clocks set it again last time
};
Clock clocks[] = {
    {"CPU", PcvModuleId_CpuBus, 0},
    {"GPU", PcvModuleId_GPU, 0},
    {"memory", PcvModuleId_EMC, 1600000000},
};
bool clkrst_up = false;
bool sysclk = false;

// Is another process serving this name? (sys-clk's own check.)
bool service_running(const char* name) {
    Handle handle;
    const Result rc = smRegisterService(&handle, smEncodeName(name), false, 1);
    if (R_SUCCEEDED(rc)) {
        smUnregisterService(smEncodeName(name));
        svcCloseHandle(handle);
        return false;
    }
    return rc == MAKERESULT(21, 4);
}

void raise_clocks() {
    // The system's own 1600 MHz configuration too (CPU 1020 and GPU 307 as stock): sys-clk goes back to it, not to
    // 1331, when the title changes. The apm session stays open for the life of the process.
    Result apm_rc = apmInitialize();
    if (R_SUCCEEDED(apm_rc)) {
        apm_rc = apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, 0x00020001);
    }
    std::printf("[clock] handheld configuration 0x00020001 (memory 1600 MHz): result 0x%x\n", apm_rc);
    // Horizon OC puts stock rates back every tick; fighting it froze consoles (NFSU2's port).
    if (service_running("hoc:clk")) {
        std::printf("[clock] Horizon OC is running: the clocks are left to it\n");
        return;
    }
    // Kefir's sys-clk leaves alone the modules its profile does not name, so the port sets its rate as without it.
    // A profile that names memory wins (keep_clocks).
    sysclk = service_running("sys:clk");
    if (sysclk) std::printf("[clock] sys-clk is running: a sys-clk profile for memory wins over the port\n");
    if (!hosversionAtLeast(8, 0, 0) || R_FAILED(clkrstInitialize())) {
        std::printf("[clock] no clkrst: the clocks are unchanged\n");
        return;
    }
    clkrst_up = true;
    for (Clock& clock : clocks) {
        if (clock.wanted == 0) {
            continue;
        }
        if (R_FAILED(clkrstOpenSession(&clock.session, clock.module, 3))) {
            std::printf("[clock] no clkrst session for the %s: unchanged\n", clock.name);
            continue;
        }
        clock.open = true;
        clkrstGetClockRate(&clock.session, &clock.old);
        // Never lower a rate (docked memory, or someone else's overclock).
        const Result rc = clock.old < clock.wanted ? clkrstSetClockRate(&clock.session, clock.wanted) : 0;
        u32 now = 0;
        clkrstGetClockRate(&clock.session, &now);
        // Never hold or restore more than the port's own rate: a higher one is a sys-clk profile's, and goes with it.
        clock.set = now < clock.wanted ? now : clock.wanted;
        std::printf("[clock] %s %u -> %u MHz%s\n", clock.name, clock.old / 1000000, now / 1000000,
                    R_FAILED(rc) ? " (refused)" : "");
        if (clock.old >= clock.wanted) clock.old = 0;
    }
}

// HOME, docking and sleep put the system's clocks back: set ours again.
void keep_clocks() {
    for (Clock& clock : clocks) {
        u32 now = 0;
        if (clock.set == 0 || R_FAILED(clkrstGetClockRate(&clock.session, &now)) || now >= clock.set) {
            clock.lowered = false;
            continue;
        }
        // sys-clk: lower again 2 s after our re-set = its profile (it sets it every tick). The profile wins; the
        // old rate does not come back on exit either.
        if (sysclk && clock.lowered) {
            std::printf("[clock] %s held at %u MHz by a sys-clk profile: left to it\n", clock.name, now / 1000000);
            clock.set = clock.old = 0;
            continue;
        }
        clock.lowered = true;
        clkrstSetClockRate(&clock.session, clock.set);
        std::printf("[clock] %s was put back to %u MHz: set to %u MHz again\n", clock.name, now / 1000000,
                    clock.set / 1000000);
    }
}

// The rates the console really runs at, read only: sys-clk or Horizon OC may set other ones than ours.
void log_clocks() {
    if (!hosversionAtLeast(8, 0, 0) || R_FAILED(clkrstInitialize())) {
        std::printf("[clock] now: not readable (no clkrst)\n");
        return;
    }
    u32 mhz[3] = {};  // 0 = not readable
    for (int i = 0; i < 3; i++) {
        ClkrstSession own;
        u32 hz = 0;
        if (clocks[i].open) {
            clkrstGetClockRate(&clocks[i].session, &hz);
        } else if (R_SUCCEEDED(clkrstOpenSession(&own, clocks[i].module, 3))) {
            clkrstGetClockRate(&own, &hz);
            clkrstCloseSession(&own);
        }
        mhz[i] = hz / 1000000;
    }
    clkrstExit();
    std::printf("[clock] now: CPU %u MHz, GPU %u MHz, memory %u MHz\n", mhz[0], mhz[1], mhz[2]);
}

void restore_clocks() {
    if (!clkrst_up) {
        return;
    }
    for (Clock& clock : clocks) {
        if (clock.open) {
            if (clock.old != 0 && clock.set != clock.old) {
                clkrstSetClockRate(&clock.session, clock.old);
            }
            clkrstCloseSession(&clock.session);
        }
    }
    clkrstExit();
    clkrst_up = false;
}

// libnx's exit ends here instead of returning to hbl, with the services closed. Returning to hbl
// unmapped the NRO while threads still ran (the probe's exit crash, 2026-10-21).
[[noreturn]] void end_process(int) {
    svcExitProcess();
}
#endif  // __SWITCH2__

// Per-thread CPU time (svcGetInfo ThreadTickCount) for the 2-s profile line: which thread burns the
// time, the guest's, the GPU command processor's or another. Threads register in the create wrap
// (libnx's pthread_t is its Thread*), names come from the SDK's pthread_setname_np.
struct NxThread {
    Thread* thread;  // null = free
    Handle handle;
    char name[40];
    u64 last_ticks;
    u64 last_waited;  // rex_nx_waited_ticks at the last report
    u32 base_priority;   // the placement table's level for the name, or 0x3A for a job worker (rex_nx_thread_name)
    u32 guest_priority;  // the game's SetThreadPriority mapped to Horizon (rex_nx_guest_priority), 0 = none
    int guest_cpu;       // the game's XSetThreadProcessor hardware thread (0-5), -1 = none
    u8 prio_logs;        // "game priority" lines printed for this thread (capped: one thread toggles 7 times a second)
    bool counted;        // seen by the job-worker count (the SDK names a guest thread twice: with and without its handle)
};
NxThread nx_threads[64];
Mutex nx_threads_lock;
// Ticks each thread spent blocked in the SDK's wait primitives (threading_switch.cpp's WaitScope adds them
// through rex_nx_waited_add): busy = wall - waited, the CPU work measure that Eden can give (its
// ThreadTickCount is 0). Sleeps (svcSleepThread) and the guest's own spins count as busy.
extern "C" volatile u64 rex_nx_waited_ticks[64];
volatile u64 rex_nx_waited_ticks[64];
extern "C" volatile unsigned rex_nx_swaps;  // deko3d_backend.cpp: frames presented
volatile unsigned rex_nx_swaps = 0;
extern "C" volatile double rex_nx_main_busy_ms;  // the main thread's busy ms per frame of the last period (the HUD)
volatile double rex_nx_main_busy_ms = 0;

void register_thread(Thread* thread, const char* name) {
    mutexLock(&nx_threads_lock);
    for (NxThread& t : nx_threads) {
        if (t.thread == nullptr) {
            t.thread = thread;
            t.handle = thread->handle;
            std::snprintf(t.name, sizeof(t.name), "%s", name);
            t.last_ticks = 0;
            t.last_waited = 0;
            t.base_priority = 0x3B;
            t.guest_priority = 0;
            t.guest_cpu = -1;
            t.prio_logs = 0;
            t.counted = false;
            rex_nx_waited_ticks[&t - nx_threads] = 0;
            break;
        }
    }
    mutexUnlock(&nx_threads_lock);
}

// The calling thread's slot in nx_threads, cached per thread (-1 = not a registered thread).
extern "C" void rex_nx_waited_add(u64 ticks) {
    static thread_local int slot = -2;
    if (slot == -2) {
        slot = -1;
        const Thread* self = threadGetSelf();
        mutexLock(&nx_threads_lock);
        for (const NxThread& t : nx_threads) {
            if (t.thread == self) {
                slot = int(&t - nx_threads);
                break;
            }
        }
        mutexUnlock(&nx_threads_lock);
    }
    if (slot >= 0) rex_nx_waited_ticks[slot] += ticks;
}

// nx_guest_lock.h: once per waiter, after 1 s.
extern "C" void rex_nx_lock_stuck(const void* word) {
    std::printf("[nx] guest spin lock: a wait is over 1 s (word %p)\n", word);
    std::fflush(stdout);
}

// One line per 2 s: each thread's busy time (wall minus the waits) per presented frame, and the share of
// the period. Comparable between Eden and the console as "work per frame", unlike the fps.
void print_busy_profile(u64 period_ticks, unsigned frames) {
    char line[1024];
    int n = std::snprintf(line, sizeof(line), "[nx] busy/frame (%u frames):", frames);
    double total_ms = 0;
    mutexLock(&nx_threads_lock);
    for (NxThread& t : nx_threads) {
        if (t.thread == nullptr) continue;
        // Guest threads and the command thread only: the host threads block outside the SDK's primitives
        // (the UI loop, the vsync worker's sleeps, the timer queue) and would show 100%.
        if (std::strstr(t.name, "XThread") == nullptr && std::strncmp(t.name, "GPU Commands", 12) != 0) continue;
        const u64 waited = rex_nx_waited_ticks[&t - nx_threads];
        const u64 dw = waited >= t.last_waited ? waited - t.last_waited : 0;
        t.last_waited = waited;
        const u64 busy = dw < period_ticks ? period_ticks - dw : 0;
        const double busy_ms = double(armTicksToNs(busy)) / 1e6;
        const double per_frame = frames ? busy_ms / frames : 0;
        if (std::strncmp(t.name, "Main XThread", 12) == 0) rex_nx_main_busy_ms = per_frame;
        const unsigned pct = (unsigned)(busy * 100 / period_ticks);
        if (dw == 0 && pct >= 99) {
            // Blocked outside the SDK's primitives for the whole period (its samples sit in the condvar svc): not busy.
            if (n < (int)sizeof(line) - 48) n += std::snprintf(line + n, sizeof(line) - n, " %s (no waits seen) |", t.name);
            continue;
        }
        if (pct >= 2) {
            total_ms += per_frame;
            if (n < (int)sizeof(line) - 48) n += std::snprintf(line + n, sizeof(line) - n, " %s %.1f ms (%u%%) |", t.name, per_frame, pct);
        }
    }
    mutexUnlock(&nx_threads_lock);
    n += std::snprintf(line + n, sizeof(line) - n, " sum %.1f ms", total_ms);
    std::printf("%s\n", line);
}

// One line per 2 s: percent of one core per thread over the period (threads under 1% left out).
void print_cpu_profile(u64 period_ticks) {
    char line[1024];
    int n = std::snprintf(line, sizeof(line), "[nx] cpu:");
    unsigned threads = 0, unreadable = 0;
    Result last_rc = 0;
    mutexLock(&nx_threads_lock);
    for (NxThread& t : nx_threads) {
        if (t.thread == nullptr) continue;
        threads++;
        u64 ticks = 0;
        const Result rc = svcGetInfo(&ticks, InfoType_ThreadTickCount, t.handle, UINT64_MAX);
        if (R_FAILED(rc)) {
            // An exited thread (closed handle) or an emulator without this InfoType (Eden).
            unreadable++;
            last_rc = rc;
            continue;
        }
        const u64 delta = t.last_ticks ? ticks - t.last_ticks : 0;
        t.last_ticks = ticks;
        const unsigned pct = (unsigned)(delta * 100 / period_ticks);
        if (pct >= 1 && n < (int)sizeof(line) - 48) {
            // Horizon time-slices only priority 0x3B (sa2-nx's notes): the priority matters.
            s32 prio = 0;
            svcGetThreadPriority(&prio, t.handle);
            n += std::snprintf(line + n, sizeof(line) - n, " %s %u%% p%02X |", t.name, pct, prio);
        }
    }
    mutexUnlock(&nx_threads_lock);
    if (unreadable) {
        n += std::snprintf(line + n, sizeof(line) - n, " %u of %u threads unreadable (rc 0x%X)", unreadable,
                           threads, last_rc);
    }
    std::printf("%s\n", line);
}


// PC sampler: 100 times a second the busiest threads are paused for a few microseconds and their
// program counter read (svcSetThreadActivity + svcGetThreadContext3). Counts per 256-byte bucket
// of the NRO; the 2-s line prints the top buckets, addr2line on cvhd.elf names the functions.
struct SampledThread {
    const char* prefix;  // thread name prefix to sample
    int ordinal;         // the n-th thread with that prefix (the game's XThreads)
    char name[48];       // the matched thread's name, for the line
    struct Bucket {
        u64 key;  // (pc - _start) >> 8, 0 = free
        u32 count;
        u64 last_pc;  // the latest exact PC seen in the bucket (svc stubs are 16 bytes apart)
    } buckets[512];
    u32 samples, outside, failed;
    Result last_rc;
    // Samples parked in svcArbitrateLock: which mutex, who owns it, the caller chain (ELF offsets).
    struct LockWait {
        u64 mutex;
        u32 owner;  // owner thread handle
        u64 chain[4];
        u32 count;
    } locks[12];
};
// The main thread, the command processor, the audio worker and the game's other threads (named "XThread..." by the
// SDK, up to 21 of them: the four job workers and the six small threads too); a silent loader shows where it sits.
// sampler_loop fills in the XThread entries.
constexpr u32 kSampled = 24;
SampledThread sampled[kSampled] = {{"Main XThread", 0}, {"GPU Commands", 0}, {"Audio Worker", 0}};
Thread sampler_thread;
volatile bool sampler_running = false;

// Cumulative histogram per thread over the whole run, 4 KB buckets (one recompiled function or a few): the 2-s
// line keeps only its top 6, and guest code is spread over thousands of 256-byte buckets, so no profile of the
// workers' guest code could be read from it. Every 30 s: [nx] pctop <thread> (N samples): +0xOFF P% ... (top 24).
struct CumBucket {
    u64 key;  // (thread index << 48) | ((pc - base) >> 12) + 1, 0 = free
    u32 count;
};
constexpr u32 kCumBuckets = 32768;
CumBucket cum_buckets[kCumBuckets];
u32 cum_samples[kSampled];
u32 cum_dropped = 0;  // samples that found the table full

void cum_add(u32 thread_index, u64 off) {
    const u64 key = (u64(thread_index) << 48) | ((off >> 12) + 1);
    cum_samples[thread_index]++;
    for (u32 i = (u32)(key * 2654435761u) % kCumBuckets, n = 0; n < kCumBuckets; i = (i + 1) % kCumBuckets, n++) {
        if (cum_buckets[i].key == key) {
            cum_buckets[i].count++;
            return;
        }
        if (cum_buckets[i].key == 0) {
            cum_buckets[i].key = key;
            cum_buckets[i].count = 1;
            return;
        }
    }
    cum_dropped++;
}

void print_pc_cumulative() {
    // The top 24 of each thread in one pass over the table (24 threads x 24 scans of it would stall the log thread).
    static const CumBucket* top[kSampled][24];
    u32 n_top[kSampled] = {};
    for (const CumBucket& b : cum_buckets) {
        if (b.key == 0) continue;
        const u32 t = u32(b.key >> 48);
        u32 i = n_top[t] < 24 ? n_top[t]++ : 24;
        for (; i > 0 && top[t][i - 1]->count < b.count; i--) {
            if (i < 24) top[t][i] = top[t][i - 1];
        }
        if (i < 24) top[t][i] = &b;
    }
    for (u32 t = 0; t < kSampled; t++) {
        if (cum_samples[t] == 0) continue;
        const SampledThread& st = sampled[t];
        char line[1024];
        int n = std::snprintf(line, sizeof(line), "[nx] pctop %s (%u samples):", st.name[0] ? st.name : st.prefix, cum_samples[t]);
        for (u32 k = 0; k < n_top[t]; k++) {
            const CumBucket& b = *top[t][k];
            if (b.count * 1000 < cum_samples[t] || n > (int)sizeof(line) - 32) break;  // under 0.1%: stop
            n += std::snprintf(line + n, sizeof(line) - n, " +0x%llX %.1f%% |", (unsigned long long)(((b.key & 0xFFFFFFFFFFFFull) - 1) << 12),
                               b.count * 100.0 / cum_samples[t]);
        }
        std::printf("%s\n", line);
    }
    if (cum_dropped) std::printf("[nx] pctop: %u samples dropped, the table is full\n", cum_dropped);
}

void sample_pc(SampledThread& st, u64 pc) {
    const u64 base = reinterpret_cast<u64>(&_start);
    st.samples++;
    if (pc < base || pc - base >= 0x10000000ull) {
        st.outside++;
        return;
    }
    cum_add(u32(&st - sampled), pc - base);
    const u64 key = ((pc - base) >> 8) + 1;
    for (u32 i = (u32)(key * 2654435761u) % 512, n = 0; n < 512; i = (i + 1) % 512, n++) {
        if (st.buckets[i].key == key) {
            st.buckets[i].count++;
            st.buckets[i].last_pc = pc - base;
            return;
        }
        if (st.buckets[i].key == 0) {
            st.buckets[i].key = key;
            st.buckets[i].count = 1;
            st.buckets[i].last_pc = pc - base;
            return;
        }
    }
}

// A thread parked in svcArbitrateLock: x0 = owner handle, x1 = the mutex word (libnx: the owner's
// handle, plus bit 30 when threads wait). Keyed by mutex + owner + the first caller addresses.
void record_lock_wait(SampledThread& st, const ThreadContext& ctx) {
    const u64 base = reinterpret_cast<u64>(&_start);
    u64 chain[4] = {ctx.lr - base, 0, 0, 0};
    u64 fp = ctx.fp, sp = ctx.sp;
    for (int i = 1; i < 4; i++) {
        if (fp < sp || fp - sp > 0x200000 || (fp & 15) != 0) break;
        const u64* frame = reinterpret_cast<const u64*>(fp);
        chain[i] = frame[1] - base;
        fp = frame[0];
    }
    const u64 mutex = ctx.cpu_gprs[1].x;
    const u32 owner = (u32)ctx.cpu_gprs[0].x;
    for (SampledThread::LockWait& w : st.locks) {
        if (w.count != 0 && w.mutex == mutex && w.owner == owner && w.chain[0] == chain[0] && w.chain[1] == chain[1]) {
            w.count++;
            return;
        }
    }
    for (SampledThread::LockWait& w : st.locks) {
        if (w.count == 0) {
            w.mutex = mutex;
            w.owner = owner;
            std::memcpy(w.chain, chain, sizeof(chain));
            w.count = 1;
            return;
        }
    }
}

void sampler_loop(void*) {
    for (u32 i = 3; i < kSampled; i++) {
        sampled[i].prefix = "XThread";
        sampled[i].ordinal = int(i) - 3;
    }
    while (sampler_running) {
        // About 200 Hz while the frame trace records (bench runs, about 5 s): its samples go into the trace. Not a
        // divisor of the frame, so the samples move over the frame's phases.
        svcSleepThread(rex_nx_trace_on ? 4'300'000LL : 10'000'000LL);
        for (SampledThread& st : sampled) {
            Handle handle = INVALID_HANDLE;
            mutexLock(&nx_threads_lock);
            int seen = 0;
            for (const NxThread& t : nx_threads) {
                if (t.thread != nullptr && std::strncmp(t.name, st.prefix, std::strlen(st.prefix)) == 0) {
                    if (seen++ < st.ordinal) continue;
                    handle = t.handle;
                    std::strncpy(st.name, t.name, sizeof(st.name) - 1);
                    break;
                }
            }
            mutexUnlock(&nx_threads_lock);
            if (handle == INVALID_HANDLE) continue;
            if (R_FAILED(svcSetThreadActivity(handle, ThreadActivity_Paused))) {
                st.failed++;
                continue;
            }
            ThreadContext ctx;
            const Result rc = svcGetThreadContext3(&ctx, handle);
            svcSetThreadActivity(handle, ThreadActivity_Runnable);
            if (R_FAILED(rc)) {
                st.failed++;
                st.last_rc = rc;
                continue;
            }
            sample_pc(st, ctx.pc.x);
            if (rex_nx_trace_on) {
                const u64 off = ctx.pc.x - reinterpret_cast<u64>(&_start);
                if (off < 0x10000000ull) {
                    // "XThread9414DE60" -> 0x9414DE60: the trace reader rebuilds the name from it
                    const u32 hex = std::strncmp(st.name, "XThread", 7) == 0 ? u32(std::strtoul(st.name + 7, nullptr, 16)) : 0;
                    rex_nx_trace_sample(u32(&st - sampled), hex, u32(off));
                }
            }
            const u64 fn = reinterpret_cast<u64>(&svcArbitrateLock);
            const u64 cv = reinterpret_cast<u64>(&svcWaitProcessWideKeyAtomic);
            // memcpy too (mutex 0 in the line): its callers name which copy costs the command thread 17-30%.
            const u64 mc = reinterpret_cast<u64>(&std::memcpy);
            if ((ctx.pc.x >= fn && ctx.pc.x < fn + 16) || (ctx.pc.x >= cv && ctx.pc.x < cv + 16) ||
                (ctx.pc.x >= mc && ctx.pc.x < mc + 0x400)) record_lock_wait(st, ctx);
        }
    }
}

// The top buckets of each sampled thread since the last report, as ELF offsets.
void print_pc_profile() {
    for (SampledThread& st : sampled) {
        if (st.samples == 0 && st.failed == 0) continue;
        char line[512];
        int n = std::snprintf(line, sizeof(line), "[nx] pc %s (%u samples):", st.name[0] ? st.name : st.prefix, st.samples);
        for (int top = 0; top < 6; top++) {
            SampledThread::Bucket* best = nullptr;
            for (SampledThread::Bucket& b : st.buckets) {
                if (b.key != 0 && (best == nullptr || b.count > best->count)) best = &b;
            }
            if (best == nullptr || best->count == 0) break;
            n += std::snprintf(line + n, sizeof(line) - n, top == 0 ? " +0x%llX %u%% (pc +0x%llX) |" : " +0x%llX %u%% |",
                               (unsigned long long)((best->key - 1) << 8), best->count * 100 / st.samples,
                               (unsigned long long)best->last_pc);
            best->key = 0;
            best->count = 0;
        }
        if (st.outside) n += std::snprintf(line + n, sizeof(line) - n, " outside %u%%", st.outside * 100 / st.samples);
        if (st.failed) n += std::snprintf(line + n, sizeof(line) - n, " (%u failed, rc 0x%X)", st.failed, st.last_rc);
        std::printf("%s\n", line);
        for (int top = 0; top < 3; top++) {
            SampledThread::LockWait* best = nullptr;
            for (SampledThread::LockWait& w : st.locks) {
                if (w.count != 0 && (best == nullptr || w.count > best->count)) best = &w;
            }
            if (best == nullptr) break;
            char owner[40] = "?";
            mutexLock(&nx_threads_lock);
            for (const NxThread& t : nx_threads) {
                if (t.thread != nullptr && t.handle == (best->owner & ~0x40000000u)) std::snprintf(owner, sizeof(owner), "%s", t.name);
            }
            mutexUnlock(&nx_threads_lock);
            std::printf("[nx] lockwait %s: %u of %u samples, mutex 0x%llX (elf +0x%llX) owner %s (0x%X) callers +0x%llX +0x%llX +0x%llX +0x%llX\n",
                        st.name[0] ? st.name : st.prefix, best->count, st.samples, (unsigned long long)best->mutex,
                        (unsigned long long)(best->mutex - reinterpret_cast<u64>(&_start)), owner, best->owner,
                        (unsigned long long)best->chain[0], (unsigned long long)best->chain[1],
                        (unsigned long long)best->chain[2], (unsigned long long)best->chain[3]);
            best->count = 0;
        }
        std::memset(st.locks, 0, sizeof(st.locks));
        std::memset(st.buckets, 0, sizeof(st.buckets));
        st.samples = st.outside = st.failed = 0;
    }
}

// stdout and stderr are a memory buffer, so a thread that prints never waits for the SD card: fsync() on them (the
// log thread twice a second, the fatal paths at once) writes the text to the log file. Before, the GPU command thread
// wrote its lines to the card itself, and in some runs frames took 83 ms (console, build 891553f).
int log_fd = -1;
// Recursive: a fault or an out-of-memory throw inside log_write_r or log_drain must still get its report out.
RMutex log_text_lock, log_file_lock;
// Pointers, never freed: userAppInit runs before the global constructors, the last lines come after the destructors.
std::vector<char>* log_text = nullptr;
std::vector<char>* log_out = nullptr;
std::atomic<u32> log_writes{0}, log_write_max_ms{0};

void log_drain() {
    if (log_fd < 0) return;
    rmutexLock(&log_file_lock);
    rmutexLock(&log_text_lock);
    log_out->swap(*log_text);
    rmutexUnlock(&log_text_lock);
    const u64 start = armGetSystemTick();
    if (!log_out->empty()) write(log_fd, log_out->data(), log_out->size());
    fsync(log_fd);
    const u32 ms = u32(armTicksToNs(armGetSystemTick() - start) / 1'000'000);
    log_writes++;
    if (ms > log_write_max_ms) log_write_max_ms = ms;
    log_out->clear();
    rmutexUnlock(&log_file_lock);
}

ssize_t log_write_r(struct _reent*, void*, const char* text, size_t size) {
    rmutexLock(&log_text_lock);
    log_text->insert(log_text->end(), text, text + size);
    rmutexUnlock(&log_text_lock);
    return ssize_t(size);
}

int log_fsync_r(struct _reent*, void*) {
    log_drain();
    return 0;
}

const devoptab_t log_device = {.name = "cvhdlog", .write_r = log_write_r, .fsync_r = log_fsync_r};

// The log is flushed twice a second; fsync commits it to the card (after a hang and
// a hard reboot, a log that was only flushed ended in garbage). Every 2 s a line gives the time
// and the memory, so a hang shows when it happened.
void log_flush_loop(void*) {
    const u64 start = armGetSystemTick();
    u64 last_profile = start;
    for (unsigned tick = 1; log_flush_running; tick++) {
        svcSleepThread(500'000'000LL);
        if (tick % 4 == 0) {
            u64 used = 0;
            svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
            const u64 now = armGetSystemTick();
            std::printf("[nx] %llu s, %llu MB used\n",
                        (unsigned long long)(armTicksToNs(now - start) / 1'000'000'000ULL),
                        (unsigned long long)(used >> 20));
            print_cpu_profile(now - last_profile);
            {
                static unsigned last_swaps = 0;
                const unsigned swaps = rex_nx_swaps;
                print_busy_profile(now - last_profile, swaps - last_swaps);
                last_swaps = swaps;
            }
            print_pc_profile();
            std::printf("[nx] log: %u card writes in 2 s, longest %u ms\n", log_writes.exchange(0),
                        log_write_max_ms.exchange(0));
            // Scripted runs ask for a 5 s recording with this file (checked here, not on the GPU command thread).
            if (unlink("sdmc:/switch/cvhd/record_now") == 0) rex_nx_debug_record_set(1);
            {
                static unsigned reports = 0;
                if (++reports % 15 == 0) {  // every 30 s
                    if (sampler_running) print_pc_cumulative();
#ifndef __SWITCH2__
                    log_clocks();
#endif
                }
            }
            rex_nx_wait_report();
            {
                static unsigned long long last_c = 0, last_s = 0, last_y = 0;
                const unsigned long long c = rex_nx_rm_contended, s = rex_nx_rm_sleeps, y = rex_nx_rm_yields;
                std::printf("[nx] wait spin: %llu hits, %llu misses (total)\n", rex_nx_wait_spin_hits, rex_nx_wait_spin_misses);
                std::printf("[nx] rmutex: %llu contended locks, %llu yields, %llu 20 us sleeps in 2 s\n", c - last_c, y - last_y, s - last_s);
                last_c = c;
                last_s = s;
                last_y = y;
            }
            {
                // The GPU register window 0x7FC80000 folds onto physical 0xC80000: a guest store that
                // codegen did not recognise as MMIO lands there instead of in the command processor.
                // CP_RB_RPTR is register 0x1C4, CP_RB_WPTR 0x1C5.
                const uint8_t* phys = rex_nx_physical_base();
                if (phys != nullptr) {
                    const u32 rptr = __builtin_bswap32(*reinterpret_cast<const volatile u32*>(phys + 0xC80710));
                    const u32 wptr = __builtin_bswap32(*reinterpret_cast<const volatile u32*>(phys + 0xC80714));
                    std::printf("[nx] mmio probe: RAM behind CP_RB_RPTR 0x%08X, CP_RB_WPTR 0x%08X\n", rptr, wptr);
                }
            }
            {
                // The command processor's WAIT_REG_MEM polls since the last line (command_processor.cpp).
                static u64 last_polls = 0, last_sleep = 0, last_yields = 0, last_slept = 0;
                const u64 polls = rex_nx_wait_polls, sleep = rex_nx_wait_sleep_ms, yields = rex_nx_wait_yields;
                const u64 slept = rex_nx_wait_slept_ticks;
                if (polls != last_polls || yields != last_yields) {
                    std::printf("[nx] gpu waits: %llu sleeping polls (%llu ms asked, %llu ms really slept), %llu yield polls\n",
                                (unsigned long long)(polls - last_polls), (unsigned long long)(sleep - last_sleep),
                                (unsigned long long)(armTicksToNs(slept - last_slept) / 1000000ULL),
                                (unsigned long long)(yields - last_yields));
                }
                last_polls = polls;
                last_sleep = sleep;
                last_yields = yields;
                last_slept = slept;
                static unsigned long long last_mw = 0, last_mt = 0;
                const unsigned long long mw = rex_nx_multi_waits, mt = rex_nx_multi_timeouts;
                if (mw != last_mw) std::printf("[nx] multi waits: %llu calls, %llu ended by the 20 ms cap\n", mw - last_mw, mt - last_mt);
                last_mw = mw;
                last_mt = mt;
                static u64 last_fc = 0, last_fp = 0;
                const u64 fc = rex_nx_flush_calls, fp = rex_nx_flush_pages;
                if (fc != last_fc) {
                    std::printf("[nx] dirty pages: %llu flushes, %llu pages re-marked for upload\n",
                                (unsigned long long)(fc - last_fc), (unsigned long long)(fp - last_fp));
                }
                last_fc = fc;
                last_fp = fp;
                static u64 last_tp = 0, last_ts = 0, last_to = 0, last_tr = 0, last_ac = 0, last_at = 0;
                const u64 tp = rex_nx_type0_packets, ts = rex_nx_type0_single, to = rex_nx_type0_onereg, tr = rex_nx_type0_regs;
                if (tp != last_tp) {
                    std::printf("[nx] type0: %llu packets (%llu single, %llu one-register), %llu registers\n",
                                (unsigned long long)(tp - last_tp), (unsigned long long)(ts - last_ts),
                                (unsigned long long)(to - last_to), (unsigned long long)(tr - last_tr));
                }
                last_tp = tp;
                last_ts = ts;
                last_to = to;
                last_tr = tr;
                const u64 ac = rex_nx_alloc_calls, at = rex_nx_alloc_ticks;
                if (ac != last_ac) {
                    std::printf("[nx] alloc: %llu AllocRange calls, %llu us\n", (unsigned long long)(ac - last_ac),
                                (unsigned long long)(armTicksToNs(at - last_at) / 1000ull));
                }
                last_ac = ac;
                last_at = at;
            }
            last_profile = now;
#ifndef __SWITCH2__
            keep_clocks();
#endif
        }
        std::fflush(stdout);
        fsync(fileno(stdout));
    }
}

void open_log() {
    mkdir("sdmc:/switch", 0777);
    mkdir(kDataDir, 0777);
    char path[256];
    std::snprintf(path, sizeof(path), "%s/cvhd_log.txt", kDataDir);
    // No-GPU runs (Eden, a host file) write straight to the file, line by line, so an abort keeps every line.
    const bool line_buffered = access("sdmc:/switch/cvhd/nogpu", F_OK) == 0;
    if (line_buffered) {
        if (std::freopen(path, "w", stdout) == nullptr) return;
    } else {
        log_fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (log_fd < 0) return;
        log_text = new std::vector<char>;
        log_out = new std::vector<char>;
        log_text->reserve(256 * 1024);
        log_out->reserve(256 * 1024);
        devoptab_list[STD_OUT] = devoptab_list[STD_ERR] = &log_device;
    }
    std::setvbuf(stdout, nullptr, line_buffered ? _IOLBF : _IOFBF, 64 * 1024);
    // stderr goes to the same file, through stdout's buffer, so the lines stay in order.
    std::fclose(stderr);
    stderr = stdout;
    log_flush_running = true;
    // Above the game's threads, on core 0 (never core 3). It sleeps between flushes.
#ifdef __SWITCH2__
    start_host_thread(&log_flush_thread, log_flush_loop, 0x20);
#else
    if (R_SUCCEEDED(threadCreate(&log_flush_thread, log_flush_loop, nullptr, nullptr, 0x4000, 0x20, 0))) {
        threadStart(&log_flush_thread);
    }
#endif
    {
        // Default 0 since 0.207: the 300 us spin of 0.189-0.206 held core 1 at priority 0x28 for up to 8 polls a frame
        // and is the one scheduling change between 0.187 (smooth ~50 fps) and 0.200 (40-45, 17/33 ms alternation).
        unsigned us = 0;
        if (FILE* f = std::fopen("sdmc:/switch/cvhd/cpspin_us", "r")) {
            if (std::fscanf(f, "%u", &us) != 1) us = 0;
            std::fclose(f);
        }
#ifdef __SWITCH2__
        rex_nx_cp_spin_ticks = armNsToTicks(u64(us) * 1000);  // 31.25 MHz there
#else
        rex_nx_cp_spin_ticks = uint64_t(us) * 192 / 10;  // armGetSystemTick: 19.2 MHz
#endif
        std::printf("[nx] WAIT_REG_MEM polls spin %u us before they sleep (file sdmc:/switch/cvhd/cpspin_us, 0 = off)\n", us);
        unsigned sleep_us = 100;
        if (FILE* f = std::fopen("sdmc:/switch/cvhd/cpsleep_us", "r")) {
            if (std::fscanf(f, "%u", &sleep_us) != 1 || sleep_us < 10) sleep_us = 100;
            std::fclose(f);
        }
        rex_nx_cp_sleep_us = sleep_us;
        std::printf("[nx] WAIT_REG_MEM polls sleep %u us each (file sdmc:/switch/cvhd/cpsleep_us)\n", sleep_us);
    }
    rex_nx_waitprof = access("sdmc:/switch/cvhd/prof", F_OK) == 0;
    // the sampler alone: the wait profile's two global mutexes change the timing that the frame trace measures
    sampler_running = rex_nx_waitprof || access("sdmc:/switch/cvhd/sample", F_OK) == 0;
    std::printf("[nx] wait profile %s, PC sampler %s (file sdmc:/switch/cvhd/prof turns on both, sample only the sampler)\n",
                rex_nx_waitprof ? "on" : "off", sampler_running ? "on" : "off");
#ifdef __SWITCH2__
    if (sampler_running) start_host_thread(&sampler_thread, sampler_loop, 0x1C);
#else
    if (sampler_running && R_SUCCEEDED(threadCreate(&sampler_thread, sampler_loop, nullptr, nullptr, 0x4000, 0x1C, 0))) {
        threadStart(&sampler_thread);
    }
#endif
}

}  // namespace

// Thread placement by name (see place_thread below); sdmc:/switch/cvhd/nopin turns it off.
bool pinning = true;
// The guest's other threads run on cores 0-2 (console 0.177 stage: core 0 was 93% idle under the waiting main thread
// while the workers and GPU Commands filled cores 1-2). sdmc:/switch/cvhd/core12 keeps them on cores 1-2 (A/B).
bool all_cores = true;
// The game's own thread priorities (SetThreadPriority -> KeSetBasePriorityThread) reach Horizon only with the file
// sdmc:/switch/cvhd/gameprio (the SDK ignores them: cvar ignore_thread_priorities). Eden 0.241-0.244: honouring them
// puts the audio mixer (TIME_CRITICAL) above the workers and main; the workers' busy time per frame rose from
// 6.0-6.4 ms (0.233/0.237) to 7.2-7.5 ms and the stage lost 3-4 fps in the same window. Logged either way.
bool guest_priorities = false;
// The game's four job workers (the frame's critical path) run at 0x3A, above the time-sliced background guest
// threads, with the file sdmc:/switch/cvhd/boost. Off by default: Eden 0.246 (boost alone) ran the stage at 29.4 fps
// against 35.7 for 0.237 in the same window, the workers' busy time 7.5-8.6 ms per frame against 6.3 (more spin
// contention between workers that now run side by side, or Eden's scheduler model); the console A/B decides.
bool worker_boost = false;

// An uncaught C++ exception ends in std::terminate -> abort -> libnx's exit, with nothing in the log.
// Name it first.
[[noreturn]] void terminate_handler() {
    std::printf("[nx] std::terminate called");
    if (std::exception_ptr ex = std::current_exception()) {
        try {
            std::rethrow_exception(ex);
        } catch (const std::exception& e) {
            std::printf(": uncaught exception: %s", e.what());
        } catch (...) {
            std::printf(": uncaught exception of an unknown type");
        }
    }
    std::printf("\n");
    std::fflush(stdout);
    fsync(fileno(stdout));
    svcSleepThread(100'000'000);  // time for the SDK's async log to write its last lines
    std::abort();
}

extern "C" void userAppInit(void) {
    open_log();
    std::set_terminate(terminate_handler);
    std::printf("[nx] Castlevania: Harmony of Despair, version " CVHD_VERSION ", built " CVHD_BUILD_UTC "\n");
    // The NRO is not a registered module, so an Atmosphere crash report shows its addresses without a name:
    // ELF offset = address - this base (addr2line on /root/cvhd/elf/cvhd-<version>.elf).
    std::printf("[nx] nro base 0x%llX\n", (unsigned long long)reinterpret_cast<uintptr_t>(&_start));
    AppletType type = appletGetAppletType();
    const bool application = type == AppletType_Application || type == AppletType_SystemApplication;
    std::printf("[nx] launch: %s (applet type %d)\n",
                application ? "application (title takeover)" : "APPLET: not the full memory, start with title "
                                                               "takeover (hold R while starting a game)",
                (int)type);
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
#ifdef __SWITCH2__
    // memory_nx.cpp takes the guest memory from this heap (3 GB in one piece): the first lines to read when it fails.
    std::printf("[nx] Switch 2 build. memory: pool %llu MB, %llu MB used at start; heap %llu MB, %llu MB free\n",
                (unsigned long long)(total >> 20), (unsigned long long)(used >> 20),
                (unsigned long long)(heapGetTotalSize() >> 20), (unsigned long long)(heapGetFreeSize() >> 20));
    std::printf("[nx] cores: mask 0x%llX; system tick %llu Hz\n", (unsigned long long)process_core_mask(),
                (unsigned long long)armGetSystemTickFreq());
    std::fflush(stdout);
    fsync(fileno(stdout));
    appletSetAutoSleepDisabled(true);
    rex_nx2_thread_start();
#else
    // "used" counts libnx's heap, which takes almost all of the pool at start (fake_heap_*).
    std::printf("[nx] memory: pool %llu MB, %llu MB used at start (the heap itself: %llu MB)\n",
                (unsigned long long)(total >> 20), (unsigned long long)(used >> 20),
                (unsigned long long)((fake_heap_end - fake_heap_start) >> 20));
    // The RAM behind the guest memory: the first allocation of the program (memory_nx.cpp).
    rex_nx_reserve_pool();
    appletSetAutoSleepDisabled(true);
    raise_clocks();
    log_clocks();
    envSetExitFuncPtr(end_process);
#endif
    register_thread(threadGetSelf(), "main");
    const bool rm_spin = access("sdmc:/switch/cvhd/nospin", F_OK) != 0;
    rex_nx_rm_spin_enable(rm_spin);
    if (FILE* f = std::fopen("sdmc:/switch/cvhd/waitspin_us", "r")) {
        unsigned us = 0;
        if (std::fscanf(f, "%u", &us) == 1) rex_nx_wait_spin_ns = (unsigned long long)us * 1000;
        std::fclose(f);
    }
    std::printf("[nx] wait spin: %llu us before a plain wait sleeps (sdmc:/switch/cvhd/waitspin_us, 0 = off)\n", rex_nx_wait_spin_ns / 1000);
#ifndef __SWITCH2__
    if (FILE* f = std::fopen("sdmc:/switch/cvhd/cslock_us", "r")) {
        int us = 0;
        if (std::fscanf(f, "%d", &us) == 1) rex_nx_cs_spin_us = us;
        std::fclose(f);
    }
    std::printf("[nx] guest critical sections: %s, spin %d us (sdmc:/switch/cvhd/cslock_us, -1 = the SDK's events)\n",
                rex_nx_cs_spin_us < 0 ? "SDK events (hand-off)" : "futex", rex_nx_cs_spin_us);
    if (access("sdmc:/switch/cvhd/fpcr", F_OK) == 0) rex_nx_fpcr_flush = (1u << 24) | (1u << 19);  // FZ, FZ16
    std::printf("[nx] FPCR flush switches: %s\n", rex_nx_fpcr_flush ? "on (sdmc:/switch/cvhd/fpcr)" : "off");
#endif
    rex_nx_fast_lock = access("sdmc:/switch/cvhd/slowlock", F_OK) != 0;
    rex_nx_batch0_first = access("sdmc:/switch/cvhd/oldorder", F_OK) != 0;
    if (access("sdmc:/switch/cvhd/oldpages", F_OK) == 0) rex_nx_page_scan = 0;
    if (access("sdmc:/switch/cvhd/checkpages", F_OK) == 0) rex_nx_page_scan = 2;
    std::printf("[nx] guest spin lock: %s, draw batch 0 first: %s, page search: %s\n", rex_nx_fast_lock ? "native" : "game's (slowlock)",
                rex_nx_batch0_first ? "on" : "off (oldorder)",
                rex_nx_page_scan == 1 ? "bitmap" : rex_nx_page_scan ? "both (checkpages)" : "SDK's (oldpages)");
    std::printf("[nx] recursive mutexes: %s (sdmc:/switch/cvhd/nospin restores libnx's)\n", rm_spin ? "spin then 20 us sleeps" : "libnx kernel hand-off");
    pinning = access("sdmc:/switch/cvhd/nopin", F_OK) != 0;
    guest_priorities = access("sdmc:/switch/cvhd/gameprio", F_OK) == 0;
    worker_boost = access("sdmc:/switch/cvhd/boost", F_OK) == 0;
    std::printf("[nx] game thread priorities %s (file sdmc:/switch/cvhd/gameprio = honour them: above normal -> 0x3A, time critical -> 0x39)\n",
                guest_priorities ? "honoured (gameprio)" : "logged, not applied");
    std::printf("[nx] job workers (the first four game threads) %s (file sdmc:/switch/cvhd/boost = 0x3A, above the other game threads)\n",
                worker_boost ? "at 0x3A, above the other game threads (boost)" : "time-sliced at 0x3B with the other game threads");
    all_cores = access("sdmc:/switch/cvhd/core12", F_OK) != 0;
    std::printf("[nx] guest threads on cores %s (file sdmc:/switch/cvhd/core12 = 1-2)\n", all_cores ? "0-2" : "1-2");
    std::printf("[nx] thread placement %s\n", pinning ? "on (sdmc:/switch/cvhd/nopin turns it off)" : "off (nopin)");
#ifndef __SWITCH2__
    // Is the guest arena's memory as fast as malloc memory? (membench_nx.cpp, ~1 s, once.)
    rex_nx_membench();
#endif
}

// Cores and priorities by thread name (Horizon: lower number = more urgent; only 0x3B is time-sliced,
// in 10 ms slices; svcSleepThread(0) yields only to the same priority). The guest's main thread owns
// core 0 at 0x3A: it preempts the time-sliced workers that share the core when it wakes (in the stage it
// waits 80% of the time for them); the command processor polls the guest's values in 1 ms sleeps and
// must preempt the guest at once, so it sits above every guest thread on core 1; the vsync worker and
// audio go to core 2; the other guest threads start on cores 0, 2, 1 in turn and may run on all three.
// sdmc:/switch/cvhd/nopin turns this off (A/B). ponytail: a fixed table; revisit with the cpu line.
struct Placement {
    const char* prefix;
    u32 priority;
    int core;
    u64 mask;
};
const Placement placements[] = {
    {"Main XThread", 0x3A, 0, 0x1},
    {"GPU Commands", 0x28, 1, 0x2},
    {"GPU VSync", 0x27, 2, 0x4},
    {"Audio Worker", 0x2A, 2, 0x4},
    {"XMA", 0x2B, 2, 0x4},
    {"XThread", 0x3B, -1, 0x6},  // the game's other threads, time-sliced; mask 0x7 unless core12
};

// The Horizon priority for a game thread's SetThreadPriority increment (XDK: TIME_CRITICAL = 16/17, HIGHEST = 2,
// ABOVE_NORMAL = 1, NORMAL = 0, below normal negative, IDLE = -16). Only 0x3B is time-sliced. Eden 0.241/0.242: the
// game asks TIME_CRITICAL for its audio mixer (3 ms per frame) and for a streaming thread that toggles 16/0 seven
// times a second, HIGHEST for one helper, NORMAL for everything else, the four job workers included. Above normal
// becomes cooperative 0x3A, time critical 0x39; below normal stays 0x3B (a lower non-sliced level invites
// inversion against the game's spin locks).
u32 horizon_priority_for(int increment) {
    if (increment >= 15) return 0x39;
    if (increment >= 1) return 0x3A;
    return 0x3B;
}

// The placement table's default for a thread name (0x3B for an unlisted one).
u32 placement_priority(const char* name) {
    for (const Placement& p : placements)
        if (std::strncmp(name, p.prefix, std::strlen(p.prefix)) == 0) return p.priority;
    return 0x3B;
}

// A thread's level: its base (the table, or the worker boost) raised by the game's request, never lowered by it
// (a thread reset to NORMAL keeps its base: main stays at 0x3A).
u32 effective_priority(const NxThread& t) {
    return std::min(t.base_priority, t.guest_priority ? t.guest_priority : 0x3Fu);
}

extern "C" void rex_nx_guest_priority(void* pthread, int increment, const char* name) {
    const u32 mapped = horizon_priority_for(increment);
    Handle handle = INVALID_HANDLE;
    u32 before = 0, after = 0;
    bool log = true;
    mutexLock(&nx_threads_lock);
    for (NxThread& t : nx_threads) {
        if (t.thread == static_cast<Thread*>(pthread)) {
            before = effective_priority(t);
            if (guest_priorities) t.guest_priority = mapped;  // place_thread keeps it if it runs after us
            after = effective_priority(t);
            handle = t.handle;
            if (t.prio_logs < 8) {
                t.prio_logs++;
            } else {
                log = false;
                if (t.prio_logs == 8) {
                    t.prio_logs++;
                    std::printf("[nx] game priority \"%s\": further changes not logged\n", name);
                }
            }
            break;
        }
    }
    mutexUnlock(&nx_threads_lock);
    const bool applied = guest_priorities && handle != INVALID_HANDLE && pinning && before != after;
    Result rc = applied ? svcSetThreadPriority(handle, after) : 0;
    if (!log) return;
    std::printf("[nx] game priority \"%s\": increment %d -> 0x%X%s%s%s\n", name, increment, mapped,
                applied ? "" : guest_priorities ? " (no change)" : " (not applied: no gameprio file)",
                handle == INVALID_HANDLE ? ", thread not registered" : "", R_FAILED(rc) ? ", svc failed" : "");
    std::fflush(stdout);
}

// The game's XSetThreadProcessor (the 360's six hardware threads: 0-1 core 0, 2-3 core 1, 4-5 core 2). Logged and
// kept per thread; the placement does not follow it (Eden 0.242: the game spreads workers and helpers alike over
// hardware threads 0-5, the four workers on 0-3 next to main; the dealer's spread over cores 0-2 is as good).
extern "C" void rex_nx_guest_cpu(void* pthread, int cpu_index, const char* name) {
    mutexLock(&nx_threads_lock);
    for (NxThread& t : nx_threads) {
        if (t.thread == static_cast<Thread*>(pthread)) {
            if (t.guest_cpu == cpu_index) {
                mutexUnlock(&nx_threads_lock);
                return;
            }
            t.guest_cpu = cpu_index;
            break;
        }
    }
    mutexUnlock(&nx_threads_lock);
    std::printf("[nx] game cpu \"%s\": hardware thread %d\n", name, cpu_index);
    std::fflush(stdout);
}

void place_thread(Handle handle, const char* name) {
    if (!pinning) return;
    for (const Placement& p : placements) {
        if (std::strncmp(name, p.prefix, std::strlen(p.prefix)) == 0) {
            u32 priority = p.priority;
            mutexLock(&nx_threads_lock);
            for (const NxThread& t : nx_threads) {
                if (t.thread && t.handle == handle) priority = effective_priority(t);
            }
            mutexUnlock(&nx_threads_lock);
#ifdef __SWITCH2__
            // The table's cores are the process's first, second and third core here; the game's other threads are dealt
            // over the rest. The mask stays the whole process: a preferred core, not a prison (nothing was measured yet).
            // A level that the process may not use is refused and the thread keeps the one it has: the line shows it.
            {
                static std::atomic<unsigned> dealt2{0};
                const unsigned cores = unsigned(__builtin_popcountll(process_core_mask()));
                const int core2 = process_core(p.core >= 0   ? unsigned(p.core)
                                               : cores > 3 ? 3 + dealt2.fetch_add(1) % (cores - 3)
                                                           : dealt2.fetch_add(1));
                svcSetThreadPriority(handle, priority);
                const Result rc = svcSetThreadCoreMask(handle, core2, u32(process_core_mask()));
                s32 now = -1;
                svcGetThreadPriority(&now, handle);
                std::printf("[nx] thread \"%s\": priority 0x%X (asked 0x%X), core %d (rc 0x%X)\n", name, now, priority, core2, rc);
                return;
            }
#endif
            svcSetThreadPriority(handle, priority);
            const u64 mask = (all_cores && p.mask == 0x6) ? 0x7 : p.mask;
            static const int deal[3] = {0, 2, 1};
            static unsigned dealt = 0;
            const int core = p.core >= 0 ? p.core : all_cores ? deal[dealt++ % 3] : 1 + int(dealt++ % 2);
            svcSetThreadCoreMask(handle, core, mask);
            std::printf("[nx] thread \"%s\": priority 0x%X, core %d (mask 0x%llX)\n", name, priority, core,
                        (unsigned long long)mask);
            return;
        }
    }
}

// The SDK names its threads through pthread_setname_np (switch_compat.c sends it here). The game's first four
// threads (handles F8000040/44/48/50 in every Eden run; 7 ms of work per frame each, main waits for them 80% of
// its time on the console) are its job workers: they get base 0x3A so a worker that wakes for a job preempts the
// time-sliced background threads (audio mixer, helpers) on its core instead of queueing behind their 10 ms
// slices. ponytail: creation order identifies them; a name or start-address check if another build reorders them.
extern "C" void rex_nx_thread_name(void* pthread, const char* name) {
    static unsigned game_threads = 0;
    Handle handle = INVALID_HANDLE;
    bool worker = false;
    mutexLock(&nx_threads_lock);
    for (NxThread& t : nx_threads) {
        if (t.thread == static_cast<Thread*>(pthread)) {
            std::snprintf(t.name, sizeof(t.name), "%s", name);
            if (std::strncmp(name, "XThread", 7) == 0 && !t.counted) {
                t.counted = true;
                if (game_threads++ < 4 && worker_boost) worker = true;
            }
            if (t.base_priority == 0x3B || !worker_boost) t.base_priority = placement_priority(name);
            if (worker) t.base_priority = 0x3A;
            handle = t.handle;
            break;
        }
    }
    mutexUnlock(&nx_threads_lock);
    if (worker) std::printf("[nx] job worker \"%s\": base priority 0x3A\n", name);
    if (handle != INVALID_HANDLE) place_thread(handle, name);
}

extern "C" void __gcov_dump(void) __attribute__((weak));  // libgcov, in a CVHD_PGO=gen build only

extern "C" void userAppExit(void) {
    static bool done = false;  // rex_nx_quick_exit runs it before libnx's exit does
    if (done) return;
    done = true;
    if (__gcov_dump) {  // CVHD_PGO=gen (CMakeLists.txt): the branch counts of this run
        std::printf("[nx] pgo: writing sdmc:/switch/cvhd/gcda\n");
        std::fflush(stdout);
        __gcov_dump();
    }
    if (sampler_running) {
        sampler_running = false;
        threadWaitForExit(&sampler_thread);
        threadClose(&sampler_thread);
    }
    log_flush_running = false;
    threadWaitForExit(&log_flush_thread);
    threadClose(&log_flush_thread);
#ifndef __SWITCH2__
    restore_clocks();
#endif
    std::fflush(stdout);
    fsync(fileno(stdout));
    log_drain();  // also when stdio has closed stdout by now
}

#ifdef __SWITCH2__
// For the exit (switch2/host/nx2_exit.cpp): the threads made with pthread_create / std::thread that still live, the
// calling one left out. `names` gets their names.
extern "C" unsigned rex_nx2_live_threads(char* names, size_t size) {
    unsigned live = 0;
    size_t n = 0;
    if (size) names[0] = 0;
    const Thread* self = threadGetSelf();
    mutexLock(&nx_threads_lock);
    for (const NxThread& t : nx_threads) {
        if (t.thread == nullptr || t.thread == self) continue;
        live++;
        if (n + sizeof(t.name) + 2 < size) n += size_t(std::snprintf(names + n, size - n, " \"%s\"", t.name));
    }
    mutexUnlock(&nx_threads_lock);
    return live;
}

// The calling thread is about to end: its slot is free again.
extern "C" void rex_nx2_thread_gone(void) {
    const Thread* self = threadGetSelf();
    mutexLock(&nx_threads_lock);
    for (NxThread& t : nx_threads)
        if (t.thread == self) t.thread = nullptr;
    mutexUnlock(&nx_threads_lock);
}

// The very last step: only svcs, no locks (a paused thread may hold any lock).
extern "C" void rex_nx2_pause_threads(void) {
    const Thread* self = threadGetSelf();
    for (const NxThread& t : nx_threads)
        if (t.thread && t.thread != self) svcSetThreadActivity(t.handle, ThreadActivity_Paused);
}
#else
// The way out (the settings menu's EXIT GAME, HOME -> Close, the game's own title end), from hcu-switch 8703eba and
// 613eed9. Neither the SDK's teardown nor a plain libnx exit may run with the other threads alive: _exit(0)
// (0.248-0.254) closed nvdrv/audout/hid under the GPU command thread and the audio threads (console 0.254: the error
// screen after "[nx] menu: exit game"); a bare svcExitProcess (0.256-0.272) skipped libnx's exit, so the applet
// session was never closed and the system showed "the software was closed because an error occurred" (console 0.272,
// hcu-switch 0.250: the same). So: the log and the clocks first, then every other registered thread is paused
// (svcSetThreadActivity), the applet's Exit is sent (libnx sends ISelfController::Exit only as an NSO; as an NRO it
// leaves that to hbloader, and a title-takeover application that ends without it gets the error screen), then libnx's
// own exit closes the services and ends the process.
extern "C" [[noreturn]] void rex_nx_quick_exit(const char* why) {
    std::printf("[nx] exit: %s: the other threads are paused, then libnx's exit\n", why);
    userAppExit();
    const Handle self = threadGetCurHandle();
    unsigned paused = 0, failed = 0;
    mutexLock(&nx_threads_lock);
    for (NxThread& t : nx_threads)
        if (t.thread && t.handle != self) (R_SUCCEEDED(svcSetThreadActivity(t.handle, ThreadActivity_Paused)) ? paused : failed)++;
    mutexUnlock(&nx_threads_lock);
    std::printf("[nx] exit: %u threads paused, %u not\n", paused, failed);
    std::fflush(stdout);
    fsync(fileno(stdout));
    const AppletType type = appletGetAppletType();
    if (type == AppletType_Application || type == AppletType_SystemApplication)
        serviceDispatch(appletGetServiceSession_SelfController(), 0);  // ISelfController::Exit
    __libnx_exit(0);
}
#endif  // __SWITCH2__

// libnx gives a thread made without a stack size only 128 KB (every std::thread). The linker
// sends pthread_create's call here (CMakeLists.txt, --wrap) to raise it to 2 MB.
constexpr size_t min_thread_stack = 2 * 1024 * 1024;

extern "C" int __real___syscall_thread_create(void** thread, void* (*func)(void*), void* arg, void* stack_addr,
                                              size_t stack_size);

// Every new thread starts on its creator's core (0) in libnx: deal them over cores 0-2 (never 3, the
// system's), as the Xbox port's xbox_nx_spread_thread does. ponytail: round robin; pin the GPU
// command processor and the guest's main thread to their own cores once the profile says where
// the time goes.
struct ThreadStart {
    void* (*func)(void*);
    void* arg;
#ifdef __SWITCH2__
    std::atomic<bool> registered{false};
#endif
};

static void* spread_and_run(void* p) {
#ifdef __SWITCH2__
    // The slot is freed when the thread ends (rex_nx2_thread_gone), so it must exist first: a short thread would
    // otherwise end before its creator registers it, and stay in the table for good.
    auto* const heap_start = static_cast<ThreadStart*>(p);
    while (!heap_start->registered.load(std::memory_order_acquire)) svcSleepThread(50'000);
    const struct { void* (*func)(void*); void* arg; } start{heap_start->func, heap_start->arg};
    delete heap_start;
#else
    ThreadStart start = *static_cast<ThreadStart*>(p);
    delete static_cast<ThreadStart*>(p);
#endif
    // Named (and placed) by the creator before this ran? Then keep that placement; otherwise deal
    // the thread over cores 0-2 round robin.
    char name[40] = "thread";
    Thread* self = threadGetSelf();
    mutexLock(&nx_threads_lock);
    for (const NxThread& t : nx_threads) {
        if (t.thread == self) {
            std::snprintf(name, sizeof(name), "%s", t.name);
            break;
        }
    }
    mutexUnlock(&nx_threads_lock);
    if (std::strcmp(name, "thread") != 0 && pinning) {
        place_thread(CUR_THREAD_HANDLE, name);
    } else {
        static std::atomic<int> next{1};
#ifdef __SWITCH2__
        svcSetThreadCoreMask(CUR_THREAD_HANDLE, process_core(unsigned(next.fetch_add(1, std::memory_order_relaxed))),
                             u32(process_core_mask()));
    }
    void* const result = start.func(start.arg);
    rex_nx2_thread_gone();
    return result;
#else
        const int core = next.fetch_add(1, std::memory_order_relaxed) % 3;
        svcSetThreadCoreMask(CUR_THREAD_HANDLE, core, 0x7);
    }
    return start.func(start.arg);
#endif
}

extern "C" int __wrap___syscall_thread_create(void** thread, void* (*func)(void*), void* arg, void* stack_addr,
                                              size_t stack_size) {
    if (stack_addr == nullptr && stack_size < min_thread_stack) {
        stack_size = min_thread_stack;
    }
#ifdef __SWITCH2__
    auto* const start = new ThreadStart{func, arg};
    const int rc = __real___syscall_thread_create(thread, spread_and_run, start, stack_addr, stack_size);
    if (rc != 0) {
        delete start;
        return rc;
    }
    register_thread(static_cast<Thread*>(*thread), "thread");
    start->registered.store(true, std::memory_order_release);
#else
    const int rc = __real___syscall_thread_create(thread, spread_and_run, new ThreadStart{func, arg},
                                                  stack_addr, stack_size);
    if (rc == 0 && thread != nullptr && *thread != nullptr) {
        // libnx's pthread_t is its Thread*; the SDK names it right after this call.
        register_thread(static_cast<Thread*>(*thread), "thread");
    }
#endif
    return rc;
}

extern "C" void __libnx_exception_handler(ThreadExceptionDump* ctx) {
    const uintptr_t base = reinterpret_cast<uintptr_t>(&_start);
    std::fprintf(stdout,
                 "[nx] crash: exception 0x%X, pc 0x%llX (ELF +0x%llX), lr 0x%llX (ELF +0x%llX), far 0x%llX, "
                 "sp 0x%llX\n",
                 ctx->error_desc, (unsigned long long)ctx->pc.x, (unsigned long long)(ctx->pc.x - base),
                 (unsigned long long)ctx->lr.x, (unsigned long long)(ctx->lr.x - base),
                 (unsigned long long)ctx->far.x, (unsigned long long)ctx->sp.x);
    for (int i = 0; i < 29; i++) {
        std::fprintf(stdout, "  x%-2d 0x%016llX%s", i, (unsigned long long)ctx->cpu_gprs[i].x,
                     (i % 4 == 3) ? "\n" : "");
    }
    std::fprintf(stdout, "\n  fp 0x%016llX\n", (unsigned long long)ctx->fp.x);
    std::fflush(stdout);
    fsync(fileno(stdout));
    svcSleepThread(100'000'000);  // time for the SDK's async log to write its last lines
}

// Name of the calling thread as registered by the thread-create wrap (xobject.cpp's wait profile).
extern "C" void rex_nx_current_thread_name(char* out, unsigned long size) {
    out[0] = 0;
    const Thread* self = threadGetSelf();
    mutexLock(&nx_threads_lock);
    for (const NxThread& t : nx_threads) {
        if (t.thread == self) {
            std::snprintf(out, size, "%s", t.name);
            break;
        }
    }
    mutexUnlock(&nx_threads_lock);
    if (out[0] == 0) std::snprintf(out, size, "?");
}

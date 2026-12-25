// Switch 2 (kaiHEN): the way out. The loader runs one NRO after another in the same process, so the program has to
// return to it: svcExitProcess kills the whole homebrew session, and a thread left behind keeps running this program's
// code in memory that the next one (the homebrew menu) gets. The order: the UI loop ends (rex_nx_quick_exit sets a flag),
// the game's threads end (rex_nx2_end_title), the SDK closes the GPU and the audio (ReXApp::OnDestroy, switch/sdk-edits.py
// section 36), main returns, and exit() below ends the threads that are left.
//
// Ending the threads that wait on a condition variable is the method of Dusklight's Switch 2 port
// (hen/platform/hen_cond.c, CC0), where it was tested on the console. Nothing in this file has run on a console yet.
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <sys/lock.h>
#include <unistd.h>

#include <pthread.h>
#include <switch.h>

#include <rex/system/kernel_state.h>
#include <rex/thread.h>

extern "C" {
void userAppExit(void);
// switch_nx.cpp: the table of the threads made with pthread_create / std::thread.
unsigned rex_nx2_live_threads(char* names, size_t size);
void rex_nx2_thread_gone(void);
void rex_nx2_pause_threads(void);
void rex_nx_current_thread_name(char* out, unsigned long size);

int __real___syscall_cond_wait(_COND_T* cond, _LOCK_T* lock, uint64_t timeout_ns);
int __real___syscall_cond_wait_recursive(_COND_T* cond, _LOCK_RECURSIVE_T* lock, uint64_t timeout_ns);
[[noreturn]] void __real___syscall_thread_exit(void* value);
}

namespace {

const Thread* g_main = nullptr;
std::atomic<bool> g_exit_requested{false};
std::atomic<bool> g_ending{false};  // from here on a condition-variable wait ends its thread

constexpr unsigned kSlots = 256;
std::atomic<_COND_T*> g_waiting[kSlots];

void say(const char* text) {
    std::printf("[nx] exit: %s\n", text);
    std::fflush(stdout);
    fsync(fileno(stdout));
}

bool must_end() { return g_ending.load() && threadGetSelf() != g_main; }

// The lock is given back first: the next thread woken from the same variable needs it.
void release(_LOCK_T* lock) { __libc_lock_release(lock); }
void release(_LOCK_RECURSIVE_T* lock) { __libc_lock_release_recursive(lock); }

template <class Lock>
[[noreturn]] void leave(Lock* lock) {
    release(lock);
    rex_nx2_thread_gone();
    svcExitThread();
    __builtin_unreachable();
}

template <class Lock>
int noted_wait(_COND_T* cond, Lock* lock, uint64_t timeout_ns, int (*wait)(_COND_T*, Lock*, uint64_t)) {
    static thread_local unsigned slot = 0;  // where the last search ended: the first try finds it free again
    bool noted = false;
    for (unsigned i = 0; i < kSlots && !noted; i++) {
        _COND_T* none = nullptr;
        noted = g_waiting[slot].compare_exchange_strong(none, cond);
        if (!noted) slot = (slot + 1) % kSlots;
    }
    if (must_end()) {
        if (noted) g_waiting[slot].store(nullptr);  // the variable may be on this thread's stack
        leave(lock);
    }
    const int rc = wait(cond, lock, timeout_ns);
    if (noted) g_waiting[slot].store(nullptr);
    if (must_end()) leave(lock);
    return rc;
}

unsigned wait_for_threads(int ms, bool wake) {
    unsigned live = rex_nx2_live_threads(nullptr, 0);
    for (int waited = 0; live != 0 && waited < ms; waited += 10) {
        // Again on every round: a thread may have noted its variable and not slept yet when the first wake came.
        if (wake) {
            for (auto& w : g_waiting)
                if (_COND_T* cond = w.load()) __libc_cond_broadcast(cond);
        }
        svcSleepThread(10'000'000);
        live = rex_nx2_live_threads(nullptr, 0);
    }
    return live;
}

// On the main thread, after the SDK's teardown.
void end_threads() {
    g_exit_requested = true;  // the audout thread reads it
    if (wait_for_threads(1000, false) != 0) {
        g_ending = true;
        wait_for_threads(500, true);
        svcSleepThread(20'000'000);  // a thread that has left the table is on its last instructions
    }
    static char names[1024];
    const unsigned left = rex_nx2_live_threads(names, sizeof(names));
    std::printf("[nx] exit: %u threads left%s%s\n", left, left ? ", paused:" : "", names);
    userAppExit();  // the log thread ends; the log is on the card
    // ponytail: a paused thread keeps the locks it holds and its stack. The names above say which one to end properly.
    rex_nx2_pause_threads();
}

}  // namespace

extern "C" void rex_nx2_thread_start(void) { g_main = threadGetSelf(); }

extern "C" bool rex_nx_exit_requested(void) { return g_exit_requested.load(); }

// Unlike the Switch 1 build's: it returns, and the UI loop ends within 16 ms.
extern "C" void rex_nx_quick_exit(const char* why) {
    if (!g_exit_requested.exchange(true)) say(why);
}

// After the UI loop, before the SDK's teardown: the game's threads end at their next kernel wait.
extern "C" void rex_nx2_end_title(void) {
    g_exit_requested = true;
    auto* ks = REX_KERNEL_STATE();
    if (!ks) return;
    if (ks->is_terminating_title()) {  // the game quit by itself: its own thread is doing this right now
        for (int i = 0; i < 400 && ks->is_terminating_title(); i++) svcSleepThread(10'000'000);
    } else {
        ks->TerminateTitle();
    }
    say("the title has ended");
}

extern "C" int __wrap___syscall_cond_wait(_COND_T* cond, _LOCK_T* lock, uint64_t timeout_ns) {
    return noted_wait(cond, lock, timeout_ns, __real___syscall_cond_wait);
}

extern "C" int __wrap___syscall_cond_wait_recursive(_COND_T* cond, _LOCK_RECURSIVE_T* lock, uint64_t timeout_ns) {
    return noted_wait(cond, lock, timeout_ns, __real___syscall_cond_wait_recursive);
}

// "Wake one" wakes all: a thread that an earlier program left on the kernel's queue under the same address would take
// the only wake-up (Dusklight: a black screen at start, at every launch after the first bad exit).
extern "C" int __wrap___syscall_cond_signal(_COND_T* cond) { return __libc_cond_broadcast(cond); }

extern "C" [[noreturn]] void __wrap___syscall_thread_exit(void* value) {
    rex_nx2_thread_gone();
    __real___syscall_thread_exit(value);
}

// Every exit() in the program, the start-up code's after main included. No atexit handlers and no static destructors:
// they would run under threads that still use the objects (libounce runs no static destructors anyway).
extern "C" [[noreturn]] void __wrap_exit(int rc) {
    if (threadGetSelf() == g_main) {
        end_threads();
        _exit(rc);  // libnx's own exit: the services, then back to the loader
    }
    // On another thread (the game's HalReturnToFirmware, an abort): the main thread does the work, this one ends.
    rex_nx_quick_exit("exit() on a thread");
    rex::thread::Thread::Exit(rc);
    svcExitThread();
    __builtin_unreachable();
}

extern "C" [[noreturn]] void __wrap_abort(void) {
    char name[40];
    rex_nx_current_thread_name(name, sizeof(name));
    std::printf("[nx] abort() on thread \"%s\"\n", name);
    std::fflush(stdout);
    fsync(fileno(stdout));
    __wrap_exit(EXIT_FAILURE);
}

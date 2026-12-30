"""Reads the frame-chain trace of a bench run (sdmc:/switch/cvhd/frame_chain_<stage>.bin, switch/host/nx_trace.cpp).

For every frame (command-thread swap to swap) it walks back from the swap: who the swap waited for, and how long each
thread on that path ran, waited, or was off the CPU outside a traced wait (runnable and not running, preempted, or
blocked in a primitive that is not traced).

    python tools/frame_chain.py frame_chain_0.bin [--frames]     # --frames: the whole path of every frame
    python tools/frame_chain.py --selftest
"""
import bisect
import collections
import struct
import sys

WAIT, MULTI, SLEEP, REGWAIT, RINGWAIT, SIGNAL, VBLANK, GUEST_SWAP, CP_SWAP, JOB, FLIP, SAMPLE = range(1, 13)
# the PC sampler's first three threads; the others are "XThread%08X" and a sample carries the number
NAMED = ('Main XThread', 'GPU Commands', 'Audio Worker')
BLOCKED = (WAIT, MULTI, SLEEP, REGWAIT, RINGWAIT)
HEAD = struct.Struct('<4sIQ')
THREAD = struct.Struct('<32s4I')
RECORD = struct.Struct('<QQIIII')  # t0, t1, cpu0, cpu1, obj, kind
assert RECORD.size == 32

Rec = collections.namedtuple('Rec', 't0 t1 cpu0 cpu1 obj kind')


class Thread:
    def __init__(self, name, priority, core, records, dropped):
        self.name, self.priority, self.core, self.records, self.dropped = name, priority, core, records, dropped
        # CPU time samples (tick, unwrapped CPU ticks); between samples the CPU time is interpolated
        self.st, self.sc, total, last = [], [], 0, None
        own = [r for r in records if r.kind != SAMPLE]  # a sample's cpu0/cpu1 are not CPU ticks
        for t, c in sorted([(r.t0, r.cpu0) for r in own] + [(r.t1, r.cpu1) for r in own]):
            if last is not None:
                d = (c - last) & 0xFFFFFFFF
                total += d if d < 0x80000000 else 0
            last = c
            self.st.append(t)
            self.sc.append(total)
        # blocked spans: nested ones dropped, the slices of one wait (alertable waits, sleep loops) joined
        self.spans = []
        for r in sorted((r for r in records if r.kind in BLOCKED), key=lambda r: (r.t0, -r.t1)):
            prev = self.spans[-1] if self.spans else None
            if prev and r.t1 <= prev.t1:
                continue
            if prev and (r.kind, r.obj) == (prev.kind, prev.obj) and r.t0 - prev.t1 < JOIN:
                self.spans[-1] = prev._replace(t1=r.t1)
            else:
                self.spans.append(r)
        self.starts = [s.t0 for s in self.spans]
        self.jobs = []  # (t0, t1) of the outermost jobs
        for r in sorted((r for r in records if r.kind == JOB), key=lambda r: (r.t0, -r.t1)):
            if not self.jobs or r.t1 > self.jobs[-1][1]:
                self.jobs.append((r.t0, r.t1))

    def cpu(self, t):
        i = bisect.bisect_right(self.st, t)
        if i == 0:
            return 0
        if i == len(self.st):
            return self.sc[-1]
        t0, t1, c0, c1 = self.st[i - 1], self.st[i], self.sc[i - 1], self.sc[i]
        return c0 + (c1 - c0) * (t - t0) / (t1 - t0)

    def ran(self, a, b):
        return max(0, min(b - a, self.cpu(b) - self.cpu(a)))


def load(data):
    global JOIN
    magic, n, freq = HEAD.unpack_from(data, 0)
    if magic != b'FCT1':
        raise SystemExit('not a frame-chain trace')
    JOIN = freq // 5000  # 200 us
    at, heads = HEAD.size, []
    for _ in range(n):
        heads.append(THREAD.unpack_from(data, at))
        at += THREAD.size
    threads = []
    for i, (name, priority, core, count, dropped) in enumerate(heads):
        records = [Rec(*RECORD.unpack_from(data, at + k * RECORD.size)) for k in range(count)]
        at += count * RECORD.size
        label = name.split(b'\0')[0].decode('utf-8', 'replace') or '?'
        threads.append(Thread('%s#%d' % (label, i), priority, core, records, dropped))
    return freq, threads


class Trace:
    def __init__(self, data):
        self.freq, self.threads = load(data)
        self.signals = collections.defaultdict(list)  # obj -> [(t, thread)]
        vblank, swaps = [], []
        self.samples = []  # (t, sampled index, XThread number, pc)
        for i, th in enumerate(self.threads):
            for r in th.records:
                if r.kind == SAMPLE:
                    self.samples.append((r.t0, r.cpu0, r.cpu1, r.obj))
                elif r.kind == SIGNAL:
                    self.signals[r.obj].append((r.t0, i))
                elif r.kind == VBLANK and r.obj == 0:
                    vblank.append(r.t0)
                elif r.kind == CP_SWAP:
                    swaps.append((r.t0, i))
        for v in self.signals.values():
            v.sort()
        self.vblank = sorted(vblank)
        self.job_ends = sorted((b, i) for i, th in enumerate(self.threads) for _, b in th.jobs)
        swaps.sort()
        # a full buffer stops its thread: the frames after that are not complete
        cut = min((max(r.t1 for r in t.records) for t in self.threads if t.dropped and t.records), default=None)
        self.frames = [(a[0], b[0], b[1]) for a, b in zip(swaps, swaps[1:]) if cut is None or b[0] <= cut]
        if len(self.frames) > 2:
            del self.frames[0]  # the recording starts inside it: not every thread is there yet

    def job_free(self, min_ticks):
        """The stretches of the frames, at least min_ticks long, in which no job runs on any thread."""
        first, last = self.frames[0][0], self.frames[-1][1]
        out, t = [], first
        for a, b in sorted(j for th in self.threads for j in th.jobs) + [(last, last)]:
            if min(a, last) - t >= min_ticks:
                out.append((t, min(a, last)))
            t = max(t, b)
        return out

    def sample_thread(self, index, number):
        """The traced thread a PC sample belongs to, or None."""
        for i, th in enumerate(self.threads):
            name = th.name.rsplit('#', 1)[0]
            if number:
                if name.startswith('XThread') and int(name[7:] or '0', 16) == number:
                    return i
            elif index < len(NAMED) and name.startswith(NAMED[index]):
                return i
        return None

    def job_end(self, who, a, b):
        """(time, thread) of the last job another thread ended in [a, b), or None."""
        k = bisect.bisect_left(self.job_ends, (b, 0)) - 1
        while k >= 0 and self.job_ends[k][1] == who:
            k -= 1
        return self.job_ends[k] if k >= 0 and self.job_ends[k][0] >= a else None

    def chain(self, begin, end, who):
        """[(thread, category, ticks, from)] back from `end` to `begin`; the ticks add up to the frame."""
        out, t, cp = [], end, who

        def add(thread, category, a, b):
            a = max(a, begin)
            if b > a:
                out.append((thread, category, b - a, a))

        def work(thread, a, b):
            a = max(a, begin)
            if b > a:
                ran = self.threads[thread].ran(a, b)
                add(thread, 'ran', b - ran, b)
                add(thread, 'off-CPU', a, b - ran)

        while t > begin:
            th = self.threads[who]
            i = bisect.bisect_left(th.starts, t) - 1
            if i < 0:
                work(who, begin, t)
                break
            span = th.spans[i]
            if span.t1 < t:
                work(who, span.t1, t)
                t = span.t1
                if t <= begin:
                    break
            t0, t1 = span.t0, t
            if span.kind == REGWAIT:
                k = bisect.bisect_left(self.vblank, t0)
                flip = k < len(self.vblank) and self.vblank[k] <= t1
                add(who, 'flip wait (vblank)' if flip else 'regwait (guest word)', t0, t1)
            elif span.kind == RINGWAIT and who != cp:
                # ring space and D3D fences both come from the command thread: the path goes on there, at the same time
                who = cp
                continue
            elif span.kind == SLEEP and span.obj in (0, 100) and th.jobs and self.job_end(who, t0, t1):
                # an idle worker polls the job queue: the last job that ended meanwhile made its next one ready. No
                # record says so, it is a guess (the submitter can be the one as well)
                at, by = self.job_end(who, t0, t1)
                add(who, 'job poll (inferred)', at, t1)
                t, who = at, by
                continue
            else:
                sig = None
                if span.kind != SLEEP:
                    s = self.signals.get(span.obj, [])
                    k = bisect.bisect_right(s, (t1, len(self.threads))) - 1
                    while k >= 0 and s[k][1] == who:
                        k -= 1
                    if k >= 0 and s[k][0] >= t0 and s[k][0] < t:  # an earlier one did not end this wait
                        sig = s[k]
                if sig:
                    add(who, 'wake latency', sig[0], t1)
                    t, who = sig
                    continue
                ran = th.ran(max(t0, begin), t1)
                add(who, 'ran', t1 - ran, t1)
                add(who, 'sleep' if span.kind == SLEEP else 'wait, no signal', t0, t1 - ran)
            t = t0
        out.reverse()
        return out

    def usage(self, begin, end):
        """{thread: [ran, waited, off-CPU]} of one frame."""
        out = {}
        for i, th in enumerate(self.threads):
            if not th.st or th.st[0] >= end or th.st[-1] <= begin:
                continue
            blocked = waited = 0
            for s in th.spans[max(0, bisect.bisect_right(th.starts, begin) - 1):]:
                a, b = max(s.t0, begin), min(s.t1, end)
                if s.t0 >= end:
                    break
                if b > a:
                    blocked += b - a
                    waited += b - a - th.ran(a, b)
            ran = th.ran(begin, end)
            out[i] = [ran, waited, max(0, end - begin - ran - waited)]
        return out


def serial(tr, show=4):
    """Who runs while no job does (the frame's serial part), and on which code by the PC samples (prof runs only)."""
    ms, n = 1000.0 / tr.freq, len(tr.frames)
    first = tr.frames[0][0]
    free = tr.job_free(tr.freq // 1000)
    total = [sum(th.ran(a, b) for a, b in free) for th in tr.threads]
    pcs, starts, who = collections.defaultdict(collections.Counter), [a for a, _ in free], {}
    for t, index, number, pc in tr.samples:
        k = bisect.bisect_right(starts, t) - 1
        if k < 0 or t >= free[k][1]:
            continue
        if (index, number) not in who:
            who[index, number] = tr.sample_thread(index, number)
        i = who[index, number]
        if i is None:
            continue
        th = tr.threads[i]
        s = bisect.bisect_right(th.starts, t) - 1
        if s < 0 or th.spans[s].t1 <= t:  # a sample inside a traced wait shows only the wait
            pcs[i][pc] += 1
    # a trace without CPU ticks (Eden) still has the samples
    busy = sorted((i for i in range(len(tr.threads)) if total[i] * ms / n >= 0.05 or pcs.get(i)),
                  key=lambda i: (-total[i], -sum(pcs.get(i, {}).values())))
    print('\njob-free stretches of 1 ms or more: %u, %.2f ms/frame; who ran in them, mean ms/frame (top sample PCs, ELF offset x samples)'
          % (len(free), sum(b - a for a, b in free) * ms / n))
    for i in busy:
        print('  %-28s %6.2f  %s' % (tr.threads[i].name, total[i] * ms / n,
                                     ' '.join('+0x%X x%u' % kv for kv in pcs[i].most_common(12))))
    step = tr.freq // 2000
    for a, b in free[::max(1, len(free) // show)][:show]:
        print('\n  at +%.2f ms, %.2f ms long; 0.5 ms a char: # ran over half of it, + over a tenth' % ((a - first) * ms, (b - a) * ms))
        for i in busy:
            th = tr.threads[i]
            if th.ran(a, b) * ms >= 0.2:
                strip = ''
                for x in range(a, b, step):
                    part = th.ran(x, min(x + step, b)) / (min(x + step, b) - x)
                    strip += '#' if part > 0.5 else '+' if part > 0.1 else '.'
                print('    %-28s %s' % (th.name, strip))
    return free, total, pcs, busy


def report(data, all_frames=False):
    tr = Trace(data)
    ms = 1000.0 / tr.freq
    if not tr.frames:
        raise SystemExit('no complete frame in the trace')
    n = len(tr.frames)
    if not any(t.sc and t.sc[-1] for t in tr.threads):
        print('WARNING: no CPU ticks (Eden): "off-CPU" and "wait" hold the running time too')
    for t in tr.threads:
        print('thread %-28s prio 0x%02X core %u, %u records%s' % (t.name, t.priority, t.core, len(t.records),
              ', FULL, %u dropped' % t.dropped if t.dropped else ''))
    chain_sum, usage_sum = collections.Counter(), collections.defaultdict(lambda: [0, 0, 0])
    print('\n%u frames; per frame: length, then the largest parts of the path back from the swap' % n)
    for f, (begin, end, who) in enumerate(tr.frames):
        path = tr.chain(begin, end, who)
        parts = collections.Counter()
        for thread, category, ticks, _ in path:
            parts[tr.threads[thread].name, category] += ticks
        chain_sum.update(parts)
        for i, u in tr.usage(begin, end).items():
            for k in range(3):
                usage_sum[i][k] += u[k]
        print('%4u %6.2f ms | %s' % (f, (end - begin) * ms, ', '.join(
            '%s %s %.2f' % (name, category, v * ms) for (name, category), v in parts.most_common(5))))
        if all_frames:
            for thread, category, ticks, at in path:
                print('        +%6.2f  %-28s %-22s %.3f' % ((at - begin) * ms, tr.threads[thread].name, category, ticks * ms))
    length = sum(e - b for b, e, _ in tr.frames) / n
    print('\nmean frame %.2f ms (%.1f fps)\ncritical path, mean ms/frame:' % (length * ms, tr.freq / length))
    for (name, category), v in chain_sum.most_common():
        if v * ms / n >= 0.05:
            print('  %6.2f  %-28s %s' % (v * ms / n, name, category))
    first, last = tr.frames[0][0], tr.frames[-1][1]
    print('\nthreads, mean ms/frame:      ran  waited  off-CPU  (ran in jobs)')
    for i, u in sorted(usage_sum.items(), key=lambda kv: -kv[1][0]):
        t = tr.threads[i]
        in_jobs = sum(t.ran(a, b) for a, b in t.jobs if first <= a < last)
        print('  %-28s %6.2f %7.2f %8.2f %8.2f' % (t.name, u[0] * ms / n, u[1] * ms / n, u[2] * ms / n, in_jobs * ms / n))
    print('  all traced threads ran %.2f ms a frame; 60 fps on 3 cores has 50 ms' % (
        sum(u[0] for u in usage_sum.values()) * ms / n))
    jobs, flips, counts = collections.defaultdict(list), collections.Counter(), collections.Counter()
    for t in tr.threads:
        for r in t.records:
            if first <= r.t0 < last:
                counts[r.kind, r.obj if r.kind == VBLANK else 0] += 1
                if r.kind == JOB:
                    jobs[r.obj].append(r.t1 - r.t0)
                elif r.kind == FLIP:
                    flips[r.obj & 0xFFF] += 1
    if jobs:
        print('\njobs (guest function: calls/frame, mean ms/frame, longest ms)')
        for fn, d in sorted(jobs.items(), key=lambda kv: -sum(kv[1]))[:15]:
            print('  sub_%08X %6.1f %7.2f %7.2f' % (fn, len(d) / n, sum(d) * ms / n, max(d) * ms))
    print('\nvblanks %u, guest swaps %u, swaps %u; flip callback argument (interval<<8 | threshold): %s' % (
        counts[VBLANK, 0], counts[GUEST_SWAP, 0], n, ', '.join('0x%03X x%u' % kv for kv in flips.items()) or 'none'))
    serial(tr)
    return tr


def synthetic(case):
    """One 18 ms frame. 0: a fork to a worker, a join, a late vblank. 1: a D3D wait of the guest, a polling worker, a wait
    that a signal before its start did not end. Ticks of 19.2 MHz."""
    def t(ms):
        return int(ms * 19200)

    def rec(t0, t1, cpu0, cpu1, obj, kind):
        return RECORD.pack(t(t0), t(t1), t(cpu0), t(cpu1), obj, kind)

    def point(at, cpu, obj, kind):
        return rec(at, at, cpu, cpu, obj, kind)

    E, S, W = 0xE, 0x5, 0x3
    threads = [
        ('cp', 0x28, 1, [rec(0, 1, 0, 1, 0, CP_SWAP), rec(1, 9, 1, 1, E, WAIT), rec(9, 18, 1, 1, 0x1FC9B016, REGWAIT),
                         rec(18, 19, 1, 2, 0, CP_SWAP)]),
        ('guest', 0x3A, 0, [point(0, 0, 0x99, SIGNAL), point(2, 2, W, SIGNAL), rec(2, 6, 2, 2, S, WAIT), point(8.5, 4.5, E, SIGNAL)]),
        ('worker', 0x3B, 2, [rec(0, 3, 0, 0, W, WAIT), point(5, 1, S, SIGNAL)]),
        ('vsync', 0x2C, 2, [rec(17.9, 17.95, 0, 0, 0, VBLANK)]),
    ]
    if case:
        threads = [
            ('cp', 0x28, 1, [rec(0, 1, 0, 1, 0, CP_SWAP), rec(10, 14, 10, 10, E, WAIT), rec(15, 15.5, 11, 11, S, WAIT),
                             rec(18, 19, 13.5, 14.5, 0, CP_SWAP)]),
            ('guest', 0x3A, 0, [rec(1, 3, 0, 0, 0, RINGWAIT), rec(3, 8, 0, 5, 0, JOB), point(14.95, 5, S, SIGNAL)]),
            ('worker', 0x3B, 2, [rec(6, 9, 0, 0, 100, SLEEP), rec(9, 13, 0, 4, 0, JOB), point(13.5, 4.5, E, SIGNAL)]),
        ]
    data = HEAD.pack(b'FCT1', len(threads), 19200000)
    for name, priority, core, records in threads:
        data += THREAD.pack(name.encode(), priority, core, len(records), 0)
    return data + b''.join(b''.join(r) for _, _, _, r in threads)


def selftest():
    def path(case):
        tr = report(synthetic(case), all_frames=True)
        got = collections.Counter()
        for thread, category, ticks, _ in tr.chain(*tr.frames[0]):
            got[tr.threads[thread].name.split('#')[0], category] += round(ticks / 19200.0, 3)
        assert abs(sum(got.values()) - 18) < 0.01
        return tr, dict(got)

    got = path(1)[1]
    assert got == {('cp', 'ran'): 6.5, ('cp', 'wake latency'): 0.5, ('cp', 'wait, no signal'): 0.5, ('guest', 'ran'): 5,
                   ('worker', 'ran'): 4.5, ('worker', 'job poll (inferred)'): 1}, got
    tr, got = path(0)
    begin, end, _ = tr.frames[0]
    want = {('cp', 'flip wait (vblank)'): 9, ('cp', 'wake latency'): 0.5, ('guest', 'ran'): 4.5,
            ('guest', 'wake latency'): 1, ('worker', 'ran'): 1, ('worker', 'off-CPU'): 1, ('worker', 'wake latency'): 1}
    assert got == want, got
    usage = {tr.threads[i].name.split('#')[0]: [round(v / 19200.0, 2) for v in u] for i, u in tr.usage(begin, end).items()}
    assert usage['worker'][1] == 3, usage
    # the serial part: an XThread runs 6 of the 18 ms, evenly; jobs run 3-8 and 9-13; two samples of it, one in a job
    ms = 19200

    def raw(records):
        return b''.join(RECORD.pack(*r) for r in records)

    extra = [('XThread000000AB', raw([(0, 18 * ms, 0, 6 * ms, 0, 0)]), 1),
             ('sampler', raw([(at * ms, at * ms, 5, 0xAB, pc, SAMPLE) for at, pc in ((2, 0x1000), (5, 0x2000))]), 2)]
    base = synthetic(1)
    head_end = HEAD.size + 3 * THREAD.size
    data = HEAD.pack(b'FCT1', 5, 19200000) + base[HEAD.size:head_end]
    data += b''.join(THREAD.pack(name.encode(), 0x3B, 0, count, 0) for name, _, count in extra)
    data += base[head_end:] + b''.join(body for _, body, _ in extra)
    free, total, pcs, _ = serial(Trace(data))
    assert [(a // ms, b // ms) for a, b in free] == [(0, 3), (8, 9), (13, 18)], free
    assert abs(total[3] / ms - 3) < 0.01, total
    assert {i: dict(c) for i, c in pcs.items() if c} == {3: {0x1000: 1}}, pcs
    # the same without CPU ticks, as in Eden: the thread with a sample stays in the table
    idle = raw([(0, 18 * ms, 0, 0, 0, 0)])
    assert 3 in serial(Trace(data.replace(extra[0][1], idle)))[3]
    print('\nframe_chain selftest: ok')


if __name__ == '__main__':
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    if '--selftest' in sys.argv:
        selftest()
    elif len(args) == 1:
        with open(args[0], 'rb') as fp:
            report(fp.read(), '--frames' in sys.argv)
    else:
        sys.exit(__doc__)

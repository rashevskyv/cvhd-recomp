#!/usr/bin/env python3
"""Post-codegen step of the Switch build (switch/build.sh): tools/nx_fast_codegen.py <generated>

For every module under <generated> (a folder with a *_pch.h):
  - REX_LOOP_BARRIER() after every label that a later goto of the same function jumps back to, if there is a guest
    load between the label and that goto. Every cycle with a load passes such a label. The plain (not volatile)
    guest loads need it, or a polling loop hangs (or GCC drops it: an endless loop is undefined in C++). Loops
    without a load (the db16cyc delay loops) stay as they were.
  - the pch includes rex/nx_guest_mem.h (the cheaper load and store macros) after the generated ones.
Idempotent. The barriers go in first: a pch with the plain loads never meets units without barriers.
"""
import pathlib
import re
import sys

LABEL = re.compile(r'^(loc_[0-9A-F]{8}):')
GOTO = re.compile(r'goto (loc_[0-9A-F]{8});')
EA = re.compile(r'^\tea = (.*);')
LOAD = re.compile(r'REX_LOAD_|REX_MM_LOAD_|REX_RAW_ADDR\(')  # every guest read of the generated code
BARRIER = '\tREX_LOOP_BARRIER();'
ANCHOR = '#define REX_MEMORY_SIZE '
# __has_include: generated/ stays in the build folder, so an older checkout built over it must still compile.
INCLUDE = ('// cvhd: tools/nx_fast_codegen.py\n#if defined(__SWITCH__) && __has_include(<rex/nx_guest_mem.h>)\n'
           '#include <rex/nx_guest_mem.h>\n#else\n#define REX_LOOP_BARRIER() ((void)0)\n#endif\n\n')


def unit(text):
    """The unit's text with its barriers, and how many there are."""
    lines = [l for l in text.split('\n') if l != BARRIER]
    labels, heads, ea = {}, set(), ''
    for i, line in enumerate(lines):
        if line.startswith('DEFINE_REX_FUNC('):
            labels, ea = {}, ''
        if m := LABEL.match(line):
            labels[m[1]] = i
        if m := EA.match(line):
            ea = m[1]
        # nx_guest_mem.h takes this store for a stack store by its text.
        if 'REX_STORE_U32(ea, ctx.r1.u32)' in line and 'ctx.r1.u32' not in ea:
            sys.exit(f'nx_fast_codegen: r1 stored at "{ea}", not on the stack: line {i + 1}')
        heads.update(labels[t] for t in GOTO.findall(line)
                     if t in labels and any(map(LOAD.search, lines[labels[t]:i + 1])))
    out = []
    for i, line in enumerate(lines):
        out.append(line)
        if i in heads:
            out.append(BARRIER)
    return '\n'.join(out), len(heads)


def write_if_changed(path, old, new):
    if new != old:
        path.write_text(new, encoding='utf-8', newline='\n')
    return new != old


def main(root):
    modules = barriers = changed = 0
    for pch in sorted(pathlib.Path(root).rglob('*_pch.h')):
        units = sorted(pch.parent.glob('*_recomp.*.cpp'))
        if not units:
            sys.exit(f'nx_fast_codegen: no *_recomp.*.cpp next to {pch}')
        for path in units:
            old = path.read_text(encoding='utf-8')
            new, n = unit(old)
            barriers += n
            changed += write_if_changed(path, old, new)
        text = pch.read_text(encoding='utf-8')
        if INCLUDE not in text:
            if ANCHOR not in text or 'rex_nx_offsets' not in text:
                sys.exit(f'nx_fast_codegen: {pch} is not the expected pch (run switch/sdk-edits.py and the codegen)')
            changed += write_if_changed(pch, text, text.replace(ANCHOR, INCLUDE + ANCHOR, 1))
        modules += 1
    if not barriers:
        sys.exit(f'nx_fast_codegen: no guest loops under {root}')
    print(f'nx_fast_codegen: {modules} modules, {barriers} loop barriers, {changed} files changed')


if __name__ == '__main__':
    main(sys.argv[1])

#!/usr/bin/env python3
"""tools/nx_fast_codegen.py: barriers at loop headers only, the pch include, a second run changes nothing."""
import pathlib
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'tools'))
import nx_fast_codegen as tool

UNIT = """DEFINE_REX_FUNC(sub_1) {
\tif (a) goto loc_00000010;
loc_00000004:
\tr11.u64 = REX_LOAD_U32(ctx.r3.u32 + 0);
loc_00000010:
\tif (b) goto loc_00000004;
loc_00000018:
\tREX_STORE_U32(ea, r11.u32);
\tif (d) goto loc_00000018;
}
DEFINE_REX_FUNC(sub_2) {
\tea = -96 + ctx.r1.u32;
\tREX_STORE_U32(ea, ctx.r1.u32);
loc_00000004:
\tif (c) goto loc_00000020;
loc_00000020:
}
"""

with tempfile.TemporaryDirectory() as tmp:
    pch, unit = pathlib.Path(tmp, 'x_pch.h'), pathlib.Path(tmp, 'x_recomp.0.cpp')
    pch.write_text('rex_nx_offsets\n#define REX_MEMORY_SIZE 1\n')
    unit.write_text(UNIT)
    tool.main(tmp)
    first = pch.read_text(), unit.read_text()
    assert first[1] == UNIT.replace('loc_00000004:\n', 'loc_00000004:\n\tREX_LOOP_BARRIER();\n', 1), first[1]
    assert 'nx_guest_mem.h' in first[0] and first[0].index('nx_guest_mem.h') < first[0].index('REX_MEMORY_SIZE')
    tool.main(tmp)
    assert (pch.read_text(), unit.read_text()) == first
    try:
        tool.unit('\tea = ctx.r4.u32;\n\tREX_STORE_U32(ea, ctx.r1.u32);\n')
        raise AssertionError('an r1 store off the stack passed')
    except SystemExit:
        pass
print('ok')

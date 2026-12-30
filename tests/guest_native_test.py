#!/usr/bin/env python3
"""Differential test: the native hooks of src/guest_hooks.cpp against the generated guest bodies.

    tests/guest_native_test.py REPO GENERATED_DIR OUT_DIR

Writes OUT_DIR/guest_orig.inc (the generated bodies, renamed orig_*) and OUT_DIR/guest_native.inc (the hook block);
compile tests/guest_native_test.cpp with -I OUT_DIR. Nothing generated is stored in the repo."""
import pathlib
import re
import sys

NAMES = ["824D3CB8", "825FF700", "825FFA78", "8261B130", "82607140", "82615358"]
repo, generated, out = map(pathlib.Path, sys.argv[1:4])
sources = [p.read_text() for p in generated.glob("*.cpp")]
bodies = []
for name in NAMES:
    pattern = re.compile(r"^DEFINE_REX_FUNC\(sub_%s\) (\{.*?^\})" % name, re.M | re.S)
    found = [m[1] for s in sources for m in pattern.finditer(s)]
    assert len(found) == 1, (name, len(found))
    body = re.sub(r"\bsub_(824D3CB8)\(ctx, base\)", r"orig_\1(ctx, base)", found[0])
    bodies.append("static void orig_%s(PPCContext& __restrict ctx, uint8_t* base) %s\n" % (name, body))
(out / "guest_orig.inc").write_text("".join(bodies))
hooks = (repo / "src" / "guest_hooks.cpp").read_text()
block = "".join(hooks[hooks.index("// BEGIN " + b):hooks.index("// END " + b)]
                for b in ("job hooks", "native leaf functions"))
(out / "guest_native.inc").write_text(block)

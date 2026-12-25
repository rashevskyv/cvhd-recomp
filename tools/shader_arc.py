#!/usr/bin/env python3
"""The microcode dumps of every shader in the game's data/arc/shader.arc, without playing to the scene that uses it
(a shader with no DKSH drops its draws: the invisible platforms of chapter 3, issue #3).

    python3 -I tools/shader_arc.py <data/arc/shader.arc> <dump dir> <ucode_disasm>

<ucode_disasm> is tools/ucode_disasm.cpp, built for Linux (command in its header). The dump dir is the one that
switch/build.sh and tools/xenos2glsl.py read (CVHD_SHADER_DUMPS); the names are the backend's hashes.

Pixel shaders are stored as the GPU gets them. Vertex shaders are not: Direct3D writes the vertex declaration (format,
stride, offsets) into the vfetch instructions at run time. VERTEX holds the declarations; every hash in it was seen in a
log or a dump of the running game, so a wrong rule stops the tool (the one exception: the second sys_copy_stretch, which
has the same single vfetch as the first). Not covered, because the game cannot draw with them: gs_model_skinning_default
(neither of the game's two .model files has bone weights) and gs_primitive, gs_packet, gs_screencommand_movie, primitive,
font, sys_filltexture and the debug shaders (the executable does not hold their names).
"""
import os
import struct
import subprocess
import sys
import tempfile
import zlib

# Vertex element type -> dwords, Xenos format, signed, integer flag, component order (k_16_16* formats swap pairs).
ELEMENTS = {
    'FLOAT4': (4, 38, 1, 1, (0, 1, 2, 3)),
    'FLOAT3': (3, 57, 1, 1, (0, 1, 2, 5)),
    'FLOAT16_4': (2, 32, 1, 1, (1, 0, 3, 2)),
    'FLOAT16_2': (1, 31, 1, 1, (1, 0, 4, 5)),
    'UBYTE4N': (1, 6, 0, 0, (0, 1, 2, 3)),
    'HEND3N': (1, 16, 1, 0, (0, 1, 2, 5)),
}
POS, UV, COLOR, MASK_UV = ('FLOAT16_4', 0), ('FLOAT16_2', 4), ('UBYTE4N', 3), ('HEND3N', 2)
# Shader name -> hash after binding, stride in dwords, (which vfetch of the file, element) in the bound order.
VERTEX = {
    'dchd_default': ('9DC6ADB3E4AA3763', 5, [(0, POS), (1, UV), (2, COLOR)]),
    'dchd_constant_color': ('7B7C787BDB5CE03E', 5, [(0, POS), (1, COLOR)]),
    'dchd_normalmap': ('FD5A08101C2DF3DC', 5, [(0, POS), (1, UV), (2, COLOR)]),
    'dchd_optcam': ('27516F1D27D71784', 5, [(0, POS), (1, UV)]),
    'dchd_mask': ('5211879D08E4F67E', 5, [(0, POS), (2, MASK_UV), (1, UV), (3, COLOR)]),
    'gs_model_default': ('6CFBDF850321F74E', 5, [(0, ('FLOAT3', 0)), (1, UV)]),
    'gs_screencommand_default': ('D5A8AAF7EDC85E5D', 3, [(0, ('FLOAT16_2', 0)), (1, ('FLOAT16_2', 1)), (2, ('UBYTE4N', 2))]),
    'sys_copy_stretch': ('7B9C607C9BBB2E1A 746E9635E91E5DCD', 4, [(0, ('FLOAT4', 0))]),  # the file holds two
}


def ucode_hash(code):  # src/gpu/ucode_hash.h
    h = 1469598103934665603
    for b in code:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return '%016X' % h


def programs(arc):
    """(shader name, 'vert' or 'frag', microcode) of every XDK shader container in the archive."""
    if arc[:4] != b'\x19\x75\x11\x20':
        raise SystemExit('not the game\'s archive format')
    for i in range(struct.unpack_from('>I', arc, 8)[0]):
        name_at, at, size, stored = struct.unpack_from('>4I', arc, 16 + 16 * i)
        name = os.path.basename(arc[name_at:arc.index(b'\0', name_at)].decode()).split('.')[0]
        data = arc[at:at + stored]
        if stored != size:
            data = zlib.decompress(data)
        for magic, stage in ((b'\x10\x2a\x11\x00', 'frag'), (b'\x10\x2a\x11\x01', 'vert')):
            at = data.find(magic)
            while at >= 0:
                header, area = struct.unpack_from('>2I', data, at + 4)
                w = struct.unpack_from('>%dI' % (header // 4), data, at)
                # The header's last (offset, size) pair that ends at the end of the area is the program: constants precede it.
                ends = [w[k] for k in range(3, len(w) - 1) if w[k] + w[k + 1] == area and w[k] % 4 == 0 and w[k] < area]
                start = ends[-1] if ends else 0
                yield name, stage, data[at + header + start:at + header + area]
                at = data.find(magic, at + 4)


def bind(code, stride, fetches):
    """What Direct3D does with a vertex declaration: vfetch dwords 0 (prefetch), 1 (swizzle, format) and 2 (stride, offset)."""
    w = list(struct.unpack('>%dI' % (len(code) // 4), code))
    first = (w[0] & 0xFFF) * 3  # the first exec clause starts with the vertex fetches
    source = [w[first + 3 * n:first + 3 * n + 3] for n in range(len(fetches))]
    last = max(offset + ELEMENTS[kind][0] for _, (kind, offset) in fetches) - 1
    for n, (which, (kind, offset)) in enumerate(fetches):
        _, fmt, signed, integer, order = ELEMENTS[kind]
        swizzle = 0
        for i in range(4):
            c = (source[which][1] >> (3 * i)) & 7
            swizzle |= (order[c] if c < 4 else c) << (3 * i)
        w[first + 3 * n] = (source[which][0] & ~(7 << 27)) | ((last if n == 0 and len(fetches) > 1 else 0) << 27)
        w[first + 3 * n + 1] = swizzle | signed << 12 | integer << 13 | fmt << 16 | ((1 << 30) if n else 0)  # bit 30: mini fetch
        w[first + 3 * n + 2] = stride | offset << 8
    return struct.pack('>%dI' % len(w), *w)


def main():
    if len(sys.argv) != 4:
        raise SystemExit(__doc__)
    arc, out, disasm = sys.argv[1:]
    done = {}
    for name, stage, code in programs(open(arc, 'rb').read()):
        if stage == 'vert':
            if name not in VERTEX:
                continue
            expected, stride, fetches = VERTEX[name]
            code = bind(code, stride, fetches)
            if ucode_hash(code) not in expected.split():
                raise SystemExit('%s: bound hash %s, expected %s' % (name, ucode_hash(code), expected))
        done.setdefault((ucode_hash(code), stage), (name, code))
    os.makedirs(out, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        for (h, stage), (name, code) in sorted(done.items()):
            path = os.path.join(tmp, 'in.bin')
            open(path, 'wb').write(code)
            got = subprocess.run([disasm, path, stage, 'big', out], check=True, capture_output=True, text=True).stdout.strip()
            if got != h:
                raise SystemExit('%s: ucode_disasm says %s, not %s' % (name, got, h))
            print(h, stage, name)
    print('%d shaders written to %s' % (len(done), out))


if __name__ == '__main__':
    main()

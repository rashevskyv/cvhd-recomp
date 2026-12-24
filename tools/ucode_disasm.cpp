// The SDK's disassembly of one Xenos shader, offline (tools/shader_arc.py runs it):
//   ucode_disasm <in.bin> <vert|frag> <big|little> <out dir>
// writes <out dir>/shader_<hash>.ucode.<vert|frag> (the text tools/xenos2glsl.py reads) and .ucode.bin.<vert|frag>,
// the same two files and the same hash as the deko3d backend's missing/ dumps (src/gpu/deko3d_backend.cpp DumpMissing),
// and prints the hash. <in.bin> holds the dwords big-endian (as in the game's files) or little-endian (a dump's .bin).
// Checked on 2026-12-24: the 17 dumps of the title screen and stage 1 give the same hash and the same text, byte for byte.
//
// Build (Linux, after the SDK's Linux build; $B = the CMake build folder that has include/rex/version.h):
//   clang++-20 -std=c++23 -O1 -mssse3 -msse4.1 -I$SDK/include -I$B/include -I$SDK/thirdparty/fmt/include
//     -I$SDK/thirdparty/spdlog/include -I$SDK/thirdparty/simde -Isrc/gpu tools/ucode_disasm.cpp
//     $SDK/src/graphics/pipeline/shader/{shader,translator,translator_disasm}.cpp $SDK/src/graphics/format/ucode.cpp
//     -L$SDK/out/linux-amd64 -lrexruntime -lfmt -Wl,-rpath,$SDK/out/linux-amd64 -o ucode_disasm
#include <cstdio>
#include <string>
#include <vector>
#include <rex/cvar.h>
#include <rex/graphics/pipeline/shader/shader.h>
#include <rex/string/buffer.h>
#include "ucode_hash.h"

// The SDK's translator.cpp reads this flag; graphics/flags.cpp, which defines it, pulls in RenderDoc.
REXCVAR_DEFINE_STRING(dump_shaders, "", "GPU", "unused by this tool");

using namespace rex::graphics;

int main(int argc, char** argv) {
  if (argc != 5) {
    std::fprintf(stderr, "usage: ucode_disasm <in.bin> <vert|frag> <big|little> <out dir>\n");
    return 2;
  }
  FILE* f = std::fopen(argv[1], "rb");
  if (!f) return 1;
  std::vector<uint32_t> host;
  uint32_t x;
  while (std::fread(&x, 4, 1, f) == 1) host.push_back(x);
  std::fclose(f);
  if (std::string(argv[3]) == "big") for (auto& v : host) v = __builtin_bswap32(v);
  // The backends hash the guest's bytes (big-endian); the Shader keeps the host's dwords.
  std::vector<uint32_t> guest = host;
  for (auto& v : guest) v = __builtin_bswap32(v);
  const uint64_t hash = cvhd::UcodeHash(guest.data(), uint32_t(guest.size()));
  const bool vs = std::string(argv[2]) == "vert";
  Shader s(vs ? xenos::ShaderType::kVertex : xenos::ShaderType::kPixel, hash, host.data(), host.size(), std::endian::little);
  rex::string::StringBuffer buf;
  s.AnalyzeUcode(buf);
  auto write = [&](const char* kind, const void* data, size_t bytes) {
    char name[1024];
    std::snprintf(name, sizeof(name), "%s/shader_%016llX.%s.%s", argv[4], (unsigned long long)hash, kind, argv[2]);
    FILE* o = std::fopen(name, "wb");
    if (!o) return false;
    const bool ok = std::fwrite(data, 1, bytes, o) == bytes;
    return std::fclose(o) == 0 && ok;
  };
  if (!write("ucode", s.ucode_disassembly().data(), s.ucode_disassembly().size()) ||
      !write("ucode.bin", host.data(), host.size() * 4)) {
    std::fprintf(stderr, "cannot write to %s\n", argv[4]);
    return 1;
  }
  std::printf("%016llX\n", (unsigned long long)hash);
  return 0;
}

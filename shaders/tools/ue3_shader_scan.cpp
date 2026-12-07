// remember-me-nx (2026-12-07, gate 4): offline shader collection from Remember Me's Unreal Engine 3 packages, Mass
// Effect's tool with its LZO decoder replaced by libmspack's lzxd. Decompress every compressed chunk of each package
// (tag 0x9E2A83C1, block size 0x20000, total compressed and uncompressed sizes, then (compressed, uncompressed) per
// block), whether the package is compressed whole (the chunk at offset 0) or only its body (chunks after a normal
// header), then scan the result and the raw file (uncompressed packages, GlobalShaderCache-Xbox360.bin) for shader
// containers (0x102A11xx, tools/renut_shader_dump.py's checks) and write each distinct one as
// {vs,ps}_<xxh3_64>.bin, that script's naming.
//   usage: ue3_shader_scan <output folder> <package files... | @list file>
//   UE3_SCAN_PLAIN=<file>: also write the (last) package's decompressed chunks there, to check them
// Build: powershell -File shaders	oolsuild_ue3_scan.ps1 (libmspack's lzxd.c with one change, there)
// The output is game data.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <utility>
#include <vector>

extern "C" {
#include "system.h"
#include "lzx.h"
}
#define XXH_INLINE_ALL
#include <xxhash.h>

namespace {

// The memory-backed mspack_system of sdk/src/system/lzx.cpp.
struct MemFile {
  uint8_t* buffer;
  size_t size, offset;
};
int MemRead(mspack_file* file, void* buffer, int chars) {
  auto* f = reinterpret_cast<MemFile*>(file);
  const size_t n = std::min(size_t(chars), f->size - f->offset);
  std::memcpy(buffer, f->buffer + f->offset, n);
  f->offset += n;
  return int(n);
}
int MemWrite(mspack_file* file, void* buffer, int chars) {
  auto* f = reinterpret_cast<MemFile*>(file);
  const size_t n = std::min(size_t(chars), f->size - f->offset);
  std::memcpy(f->buffer + f->offset, buffer, n);
  f->offset += n;
  return int(n);
}
void* MemAlloc(mspack_system*, size_t n) { return std::calloc(n, 1); }
void MemFree(void* p) { std::free(p); }
void MemCopy(void* src, void* dest, size_t n) { std::memcpy(dest, src, n); }
void MemMessage(mspack_file*, const char*, ...) {}

// One block of an Xbox 360 UE3 chunk: XMemCompress frames of up to 32 KB output, each preceded by its compressed
// size (big-endian 16 bits), or by FF, uncompressed size, compressed size for a short frame; zero padding after the
// last. The frames' payloads are one LZX stream (window 128 KB), reset per block. Returns the bytes the frames take
// (0: not frames that add up to out_len).
size_t Frames(const uint8_t* in, size_t in_len, size_t out_len, std::vector<uint8_t>* stream) {
  size_t i = 0, planned = 0;
  while (planned < out_len) {
    if (i + 2 > in_len) return 0;
    size_t usize = 0x8000, csize;
    if (in[i] == 0xFF) {
      if (i + 5 > in_len) return 0;
      usize = size_t(in[i + 1]) << 8 | in[i + 2];
      csize = size_t(in[i + 3]) << 8 | in[i + 4];
      i += 5;
    } else {
      csize = size_t(in[i]) << 8 | in[i + 1];
      i += 2;
    }
    if (csize == 0 || usize == 0 || usize > 0x8000 || i + csize > in_len) return 0;
    if (stream) stream->insert(stream->end(), in + i, in + i + csize);
    i += csize;
    planned += usize;
  }
  return planned == out_len ? i : 0;
}

bool Lzx(const uint8_t* in, size_t in_len, uint8_t* out, size_t out_len) {
  std::vector<uint8_t> stream;
  stream.reserve(in_len);
  if (!Frames(in, in_len, out_len, &stream)) return false;

  mspack_system sys{};
  sys.read = MemRead;
  sys.write = MemWrite;
  sys.alloc = MemAlloc;
  sys.free = MemFree;
  sys.copy = MemCopy;
  sys.message = MemMessage;
  MemFile src{stream.data(), stream.size(), 0};
  MemFile dst{out, out_len, 0};
  lzxd_stream* lzx = lzxd_init(&sys, reinterpret_cast<mspack_file*>(&src), reinterpret_cast<mspack_file*>(&dst),
                               17, 0, 0x8000, off_t(out_len), 0);
  if (!lzx) return false;
  const int err = lzxd_decompress(lzx, off_t(out_len));
  lzxd_free(lzx);
  return err == MSPACK_ERR_OK && dst.offset == out_len;
}

uint32_t BE(const uint8_t* p) { return uint32_t(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

// find_shader_headers of tools/renut_shader_dump.py (aligned=False).
bool IsContainer(const std::vector<uint8_t>& b, size_t o) {
  if (o + 0x24 > b.size()) return false;
  const uint32_t virt = BE(&b[o + 4]), phys = BE(&b[o + 8]);
  const uint32_t ct = BE(&b[o + 0x10]), dt = BE(&b[o + 0x14]), so = BE(&b[o + 0x18]);
  if (!(virt >= 0x24 && virt < 0x10000 && phys > 0 && phys < 0x100000)) return false;
  if (o + size_t(virt) + phys > b.size()) return false;
  if (ct >= virt || dt >= virt || !(so >= 0x24 && so < virt - 8)) return false;
  return uint64_t(BE(&b[o + so])) + BE(&b[o + so + 4]) == phys;
}

// The export table of a package, for its shader cache objects. img is the package uncompressed from file offset
// `base` on; head is the file itself (the summary of a package not compressed whole is outside the chunks).
// Returns false when the tables do not parse.
bool ShaderCaches(const std::vector<uint8_t>& head, const std::vector<uint8_t>& img, bool body_only,
                  std::vector<std::pair<size_t, size_t>>& found) {
  const std::vector<uint8_t>& h = body_only ? head : img;
  if (h.size() < 16 || BE(&h[0]) != 0x9E2A83C1u) return false;
  const size_t folder = BE(&h[12]);
  if (folder > 1024 || 16 + folder + 20 > h.size()) return false;
  const uint8_t* t = &h[16 + folder];
  const size_t name_count = BE(t + 4), name_offset = BE(t + 8), export_count = BE(t + 12), export_offset = BE(t + 16);
  const size_t base = body_only ? name_offset : 0;
  size_t p = name_offset - base;
  std::vector<std::string> names;
  for (size_t i = 0; i < name_count; ++i) {
    if (p + 4 > img.size()) return false;
    const int32_t len = int32_t(BE(&img[p]));
    const size_t bytes = len < 0 ? size_t(-int64_t(len)) * 2 : size_t(len);
    p += 4;
    if (bytes > 4096 || p + bytes + 8 > img.size()) return false;
    names.emplace_back(len > 0 ? std::string(reinterpret_cast<const char*>(&img[p]), bytes - 1) : std::string());
    p += bytes + 8;
  }
  if (export_offset < base) return false;
  p = export_offset - base;
  for (size_t i = 0; i < export_count; ++i) {
    if (p + 48 > img.size()) return false;
    const size_t name = BE(&img[p + 12]), size = BE(&img[p + 32]), offset = BE(&img[p + 36]);
    const size_t generations = BE(&img[p + 44]);
    if (name >= names.size() || generations > 4096) return false;
    if (names[name].find("ShaderCache") != std::string::npos && size) {
      if (offset < base || offset - base + size > img.size()) return false;
      found.emplace_back(offset - base, size);
    }
    p += 48 + generations * 4 + 20;
  }
  return true;
}

// The shader caches keep their code LZX compressed once more: per chunk the uncompressed and compressed sizes
// (big-endian 32 bits), then frames as above and zero padding. Found by that layout inside the cache objects.
void InnerChunks(const uint8_t* b, size_t n, std::vector<uint8_t>& out, size_t& chunks, size_t& bad) {
  for (size_t i = 0; i + 16 <= n; ++i) {
    if (b[i] != 0 || b[i + 4] != 0) continue;
    const uint32_t usize = BE(&b[i]), csize = BE(&b[i + 4]);
    if (usize < 0x24 || usize > 0x40000 || csize < 12 || csize > 0x48000 || i + 8 + size_t(csize) > n) continue;
    const uint8_t* in = &b[i + 8];
    if (usize < 0x8000 && in[0] != 0xFF) continue;
    const size_t used = Frames(in, csize, usize, nullptr);
    if (!used || used + 5 > csize || csize - used > 16) continue;
    if (in[used] | in[used + 1] | in[used + 2] | in[used + 3] | in[used + 4]) continue;
    const size_t at = out.size();
    out.resize(at + usize);
    if (!Lzx(in, csize, &out[at], usize)) {
      out.resize(at);
      std::fprintf(stderr, "bad shader code chunk: %u bytes from %u\n", usize, csize);
      ++bad;
      continue;
    }
    ++chunks;
    i += 8 + size_t(csize) - 1;
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: ue3_shader_scan <out> <packages...>\n");
    return 1;
  }
  const std::filesystem::path outdir = argv[1];
  std::filesystem::create_directories(outdir);
  std::vector<std::string> inputs;
  for (int a = 2; a < argc; ++a) {
    if (argv[a][0] != '@') {
      inputs.emplace_back(argv[a]);
      continue;
    }
    std::ifstream list(argv[a] + 1);
    for (std::string line; std::getline(list, line);) {
      if (!line.empty()) inputs.push_back(line);
    }
  }
  std::set<uint64_t> seen;
  size_t packages = 0, chunks = 0, bad_blocks = 0, found = 0, written = 0;
  size_t whole = 0, partly = 0, uncompressed = 0, unreadable = 0, marks_rejected = 0, vertex = 0;
  size_t code_chunks = 0, bad_code_chunks = 0, with_cache = 0, bad_tables = 0;
  for (const std::string& input : inputs) {
    std::ifstream f(input, std::ios::binary);
    if (!f) {
      std::fprintf(stderr, "cannot open %s\n", input.c_str());
      ++unreadable;
      continue;
    }
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
    ++packages;
    std::vector<uint8_t> plain;
    // Compressed chunks: found by their header pattern (tag, block size 0x20000, sizes that add up), which covers
    // both the chunk at offset 0 of a package compressed whole and the summary's chunk table of the others.
    bool at_start = false;
    size_t file_chunks = 0;
    for (size_t off = 0; off + 16 <= d.size(); ++off) {
      if (BE(&d[off]) != 0x9E2A83C1u || BE(&d[off + 4]) != 0x20000u) continue;
      const uint32_t csize = BE(&d[off + 8]), usize = BE(&d[off + 12]);
      if (usize == 0 || usize > 0x4000000 || csize == 0 || csize > d.size()) continue;
      const size_t nblocks = (usize + 0x1FFFF) / 0x20000;
      const size_t hdr = off + 16;
      size_t data = hdr + nblocks * 8;
      if (data > d.size()) continue;
      uint64_t sum_c = 0, sum_u = 0;
      for (size_t k = 0; k < nblocks; ++k) {
        sum_c += BE(&d[hdr + k * 8]);
        sum_u += BE(&d[hdr + k * 8 + 4]);
      }
      if (sum_c != csize || sum_u != usize || data + csize > d.size()) continue;
      std::vector<uint8_t> out(usize);
      size_t produced = 0;
      bool ok = true;
      for (size_t k = 0; k < nblocks && ok; ++k) {
        const uint32_t bc = BE(&d[hdr + k * 8]), bu = BE(&d[hdr + k * 8 + 4]);
        if (!Lzx(&d[data], bc, out.data() + produced, bu)) {
          std::fprintf(stderr, "bad block %zu of the chunk at %zu in %s\n", k, off, input.c_str());
          ++bad_blocks;
          ok = false;
        }
        produced += bu;
        data += bc;
      }
      if (!ok) continue;
      ++chunks;
      ++file_chunks;
      if (off == 0) at_start = true;
      plain.insert(plain.end(), out.begin(), out.end());
      off = data - 1;
    }
    if (at_start) ++whole;
    else if (file_chunks) ++partly;
    else ++uncompressed;
    if (const char* to = std::getenv("UE3_SCAN_PLAIN")) {
      std::ofstream o(to, std::ios::binary);
      o.write(reinterpret_cast<const char*>(plain.data()), plain.size());
    }
    std::vector<uint8_t> code;
    const std::vector<uint8_t>& image = plain.empty() ? d : plain;
    std::vector<std::pair<size_t, size_t>> caches;
    // GlobalShaderCache-Xbox360.bin is no package (its containers are found as they are).
    if (d.size() >= 4 && BE(&d[0]) == 0x9E2A83C1u) {
      if (!ShaderCaches(d, image, file_chunks && !at_start, caches)) {
        std::fprintf(stderr, "cannot read the tables of %s\n", input.c_str());
        ++bad_tables;
      }
    }
    if (!caches.empty()) ++with_cache;
    for (const auto& cache : caches) {
      InnerChunks(&image[cache.first], cache.second, code, code_chunks, bad_code_chunks);
    }
    // Scan the uncompressed data (and the raw file, for uncompressed packages) and the shader caches' code.
    for (const std::vector<uint8_t>* buf : {&plain, &d, &code}) {
      const auto& b = *buf;
      for (size_t i = 0; i + 24 <= b.size(); ++i) {
        const uint32_t sig = BE(&b[i]);
        if ((sig & 0xFFFFFF00u) != 0x102A1100u) continue;
        if (!IsContainer(b, i)) {
          ++marks_rejected;
          continue;
        }
        const uint32_t vs = BE(&b[i + 4]), ps = BE(&b[i + 8]);
        ++found;
        const uint64_t h = XXH3_64bits(&b[i], vs + ps);
        if (!seen.insert(h).second) continue;
        if (sig & 1) ++vertex;
        char name[64];
        std::snprintf(name, sizeof(name), "%s_%016llx.bin", (sig & 1) ? "vs" : "ps",
                      static_cast<unsigned long long>(h));
        const auto path = outdir / name;
        if (!std::filesystem::exists(path)) {
          std::ofstream o(path, std::ios::binary);
          o.write(reinterpret_cast<const char*>(&b[i]), vs + ps);
          ++written;
        }
      }
    }
  }
  std::printf("%zu packages read (%zu compressed whole, %zu in chunks, %zu not compressed), %zu unreadable\n",
              packages, whole, partly, uncompressed, unreadable);
  std::printf("%zu chunks, %zu bad blocks\n", chunks, bad_blocks);
  std::printf("%zu packages with a shader cache, %zu with unreadable tables, %zu shader code chunks, %zu bad\n",
              with_cache, bad_tables, code_chunks, bad_code_chunks);
  std::printf("%zu containers seen, %zu marks rejected, %zu distinct shaders (%zu vertex, %zu pixel), %zu new files\n",
              found, marks_rejected, seen.size(), vertex, seen.size() - vertex, written);
  return bad_blocks || bad_code_chunks || bad_tables || unreadable ? 1 : 0;
}

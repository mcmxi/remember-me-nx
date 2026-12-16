// remember-me-nx (2026-12-08): diagnostic for textures scrambled in guest memory (playbooks\ESCALATE.md). Off by default.
// rm_diag_copy_check: after each of the game's block copies the destination is compared with the source; the copies are
// also kept in a ring, so the texture upload dump can say which copies wrote a texture.
// Gate 7 (2026-12-16): compiled out unless the CMake option RM_DIAG_COPY is ON. Switched off at run time, the
// wrapper alone was still 1.06 % of the render thread's samples (playbooks\g7_codegen_waste.md step 0). To use it:
// configure with -DRM_DIAG_COPY=ON and run RM_DIAG_COPY=1 python tools\post_codegen.py, so the game's calls go
// through the hooks again (tools/direct_calls.py leaves the block below out of its scan otherwise).
#include <cstdint>

#ifndef RM_DIAG_COPY
void RmDiagCopiesInto(const char*, uint32_t, uint32_t) {}
#else  // RM_DIAG_COPY
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>

#include <atomic>
#include <cstring>

REXCVAR_DEFINE_BOOL(rm_diag_copy_check, false, "RememberMe/Diagnostics",
                    "Diagnostic: compare source and destination after the game's block copies (82F6A6F0, 82F7C508, "
                    "82F7C328) and log the first differences")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_82F6A6F0);
REX_EXTERN(__imp__sub_82F7C508);
REX_EXTERN(__imp__sub_82F7C328);

namespace {
struct Copy {
  uint32_t dst, src, bytes, lr;
  uint8_t which, bad_mask;
};
constexpr uint32_t kRing = 1u << 18;
Copy g_ring[kRing];
std::atomic<uint32_t> g_next{0};
std::atomic<int> g_logged{0};

bool On() {
  static const bool on = REXCVAR_GET(rm_diag_copy_check);
  return on;
}

template <typename Original>
inline void Checked(PPCContext& ctx, uint8_t* base, int which, Original original) {
  if (!On() || ctx.r5.u32 < 128) {
    original(ctx, base);
    return;
  }
  const uint32_t dst = ctx.r3.u32, src = ctx.r4.u32, bytes = ctx.r5.u32, lr = uint32_t(ctx.lr);
  original(ctx, base);
  uint8_t mask = 0;
  uint32_t first = 0;
  const uint32_t whole = bytes & ~7u;
  const uint8_t* d = base + dst;
  const uint8_t* s = base + src;
  const bool overlap = dst < src + bytes && src < dst + bytes;
  if (!overlap && std::memcmp(d, s, whole) != 0) {
    for (uint32_t i = 0; i < whole; i += 8) {
      if (std::memcmp(d + i, s + i, 8) != 0) {
        if (!mask) first = i;
        mask |= uint8_t(1u << (((dst + i) >> 3) & 7));
      }
    }
  }
  g_ring[g_next.fetch_add(1, std::memory_order_relaxed) % kRing] = {dst, src, bytes, lr, uint8_t(which), mask};
  if (mask && g_logged.fetch_add(1) < 60)
    REXLOG_WARN("[rm copy] fn {} dst {:08X} src {:08X} bytes {:X} lr {:08X}: differs from +{:X}, slots {:02X}", which, dst,
                src, bytes, lr, first, mask);
}
}  // namespace

REX_HOOK_RAW(sub_82F6A6F0) { Checked(ctx, base, 0, __imp__sub_82F6A6F0); }
REX_HOOK_RAW(sub_82F7C508) { Checked(ctx, base, 1, __imp__sub_82F7C508); }
REX_HOOK_RAW(sub_82F7C328) { Checked(ctx, base, 2, __imp__sub_82F7C328); }

// The last copies that wrote into [physical, physical + bytes).
void RmDiagCopiesInto(const char* name, uint32_t physical, uint32_t bytes) {
  if (!On()) return;
  const uint32_t end = g_next.load();
  int shown = 0;
  for (uint32_t k = 1; k <= kRing && k <= end && shown < 6; ++k) {
    const Copy c = g_ring[(end - k) % kRing];
    const uint32_t p = c.dst & 0x1FFFFFFF;
    if (c.dst < 0xA0000000u || p >= physical + bytes || physical >= p + c.bytes) continue;
    REXLOG_INFO("[rm copy] {}: fn {} dst {:08X} src {:08X} bytes {:X} lr {:08X} slots {:02X}, {} copies ago", name, c.which,
                c.dst, c.src, c.bytes, c.lr, c.bad_mask, k);
    ++shown;
  }
  if (!shown) REXLOG_INFO("[rm copy] {}: no copy into {:08X} in the last {}", name, physical, end < kRing ? end : kRing);
}
#endif  // RM_DIAG_COPY

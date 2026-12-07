// asura_keys.cpp: stub cvars and functions for subsystems not built for Asura's
// Wrath.

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/types.h>

#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#include <rex/platform.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

#include "profiler/profiler.h"
#include "renut_engine/display_sync.h"
#include "renut_engine/perf/frame_stats.h"
#include "renut_engine/gpu/banjo_renut_select.h"

// XAudio natives (not in this port)
REXCVAR_DEFINE_BOOL(banjo_native_reverb, false, "Asura/Not built",
                    "native XAudio reverb (not in this port)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_native_reverb_verify, false, "Asura/Not built",
                    "Verify mode of the above (not in this port)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_native_xaudio_src, false, "Asura/Not built",
                    "native XAudio SRC (not in this port)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_native_xaudio_src_verify, false, "Asura/Not built",
                    "Verify mode of the above (not in this port)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

// MSAA switch
REXCVAR_DEFINE_BOOL(
    disable_msaa, false, "Asura/Graphics",
    "Not read in this port: msaa_level sets the samples (4, 2 or 1)");

// Frame cap
REXCVAR_DEFINE_STRING(frame_cap, "Off", "Asura/Performance",
                      "Frame rate cap: Off (the game's own, uncapped as on the "
                      "Xbox 360) or a number of frames a second")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

static std::atomic<int> g_frame_cap_live{-1};
void BlurSetFrameCapLive(int fps) {
  g_frame_cap_live.store(fps < 0 ? 0 : fps, std::memory_order_relaxed);
}
int BlurFrameCapNow() {
  const int live = g_frame_cap_live.load(std::memory_order_relaxed);
  if (live >= 0)
    return live;
  const std::string &v = REXCVAR_GET(frame_cap);
  return v.empty() || v == "Off" ? 0 : std::atoi(v.c_str());
}

void renutFrameLimit() {
  using clock = std::chrono::steady_clock;
  static const int configured = [] {
    const std::string &v = REXCVAR_GET(frame_cap);
    return v.empty() || v == "Off" ? 0 : std::atoi(v.c_str());
  }();
  const int live = g_frame_cap_live.load(std::memory_order_relaxed);
  const int fps = live >= 0 ? live : configured;
  if (fps <= 0) {
    static const bool pacing = banjo::display_sync::FramePacingOn();
    if (pacing)
      banjo::display_sync::WaitForFrameStart();
    return;
  }
  static const bool drain = banjo::display_sync::QueueDrainOn();
  const bool hold = drain && banjo::display_sync::TakeHold();
  constexpr uint64_t kRefreshNs = 16'666'667ull;
  banjo::display_sync::Start();
  static clock::time_point next = clock::now();
  static uint64_t previous_release = 0;
  const clock::time_point wait_start = clock::now();
  clock::time_point now = wait_start;
  const auto frame = std::chrono::duration_cast<clock::duration>(
      std::chrono::duration<double>(1.0 / fps));
  constexpr auto kTail = std::chrono::microseconds(400);
  const auto wait_until = [&](clock::time_point target) {
    for (;;) {
      now = clock::now();
      if (now >= target)
        break;
      if (target - now > kTail)
        std::this_thread::sleep_for(target - now - kTail);
      else
        std::this_thread::yield();
    }
  };
  bool anchored = false;
  uint64_t release = banjo::display_sync::NextRelease(
      uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                   now.time_since_epoch())
                   .count()),
      previous_release,
      uint64_t(
          std::chrono::duration_cast<std::chrono::nanoseconds>(frame).count()),
      &anchored);
  if (release && hold)
    release += kRefreshNs;
  if (release) {
    previous_release = release;
    next = clock::time_point(std::chrono::duration_cast<clock::duration>(
        std::chrono::nanoseconds(release)));
    wait_until(next);
    banjo::display_sync::NoteRelease(release, anchored);
  } else {
    previous_release = 0;
    next += frame;
    if (next <= now)
      next = now;
    else
      wait_until(next);
  }
  banjo::profiler::RecordLimiterWait(
      std::chrono::duration<double, std::milli>(clock::now() - wait_start)
          .count());
}

// PM4 renderer D3D-level fast path stubs
REXCVAR_DEFINE_BOOL(banjo_d3d_api_clear, false, "Asura/Not built",
                    "PM4 renderer: Clear markers (not in this port)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_d3d_api_resolve, false, "Asura/Not built",
                    "PM4 renderer: Resolve markers (not in this port)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_d3d_native_draw_indexed, false, "Asura/Not built",
                    "PM4 renderer: native DrawIndexed (not in this port)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_d3d_native_draw_vertices, false, "Asura/Not built",
                    "PM4 renderer: native DrawVertices (not in this port)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

// Game frames presented
std::atomic<uint64_t> g_banjo_game_frames{0};

namespace katamari::stage_diag {
void Start() {}
} // namespace katamari::stage_diag

void RenutSaveConfig() {}

// Settings only: Asura's address hooks are not part of this port.
REXCVAR_DECLARE(double, renut_gpu_profile);
REXCVAR_DEFINE_DOUBLE(
    asura_physx_max_dt, 0.034, "Asura/Performance",
    "Clamp PhysX fixed-timestep elapsedTime (seconds) in sub_82C256B0 to "
    "prevent substep spiral of death during frame spikes (0 = disabled).");
REXCVAR_DEFINE_INT32(
    asura_physx_max_substeps, 1, "Asura/Performance",
    "Cap PhysX fixed-timestep maxIter in sub_82C256B0 (0 = disabled).")
    .range(0, 16);
REXCVAR_DEFINE_DOUBLE(
    asura_physx_min_timestep, 0.0334, "Asura/Performance",
    "Minimum PhysX fixed-timestep maxTimestep (seconds) in sub_82C256B0 so "
    "1 substep per 30 FPS frame runs at 1.0x realtime speed (0 = disabled).");
REXCVAR_DEFINE_BOOL(asura_char_shadows, true, "Asura/Graphics",
                    "Enable or disable dynamic character shadows in the "
                    "renderer. Applies live.");
REXCVAR_DEFINE_BOOL(asura_env_shadows, true, "Asura/Graphics",
                    "Enable or disable static environment shadows in the "
                    "renderer. Applies live.");
REXCVAR_DEFINE_BOOL(
    asura_sync_view_skip_overwrite, true, "Asura/Graphics",
    "Skip redundant SyncColorView before opaque fullscreen overwrite draws.");
REXCVAR_DEFINE_BOOL(asura_shadow_dirty_rect, true, "Asura/Graphics",
                    "Scissor shadow depth clear and float-only resolve to the "
                    "dirty drawn region when cleared to 1.0.");
REXCVAR_DEFINE_BOOL(
    asura_native_physx_solver, true, "Asura/Performance",
    "Use native ARM64 NEON implementations of PhysX PGS contact/friction "
    "solver kernels (sub_82D99518, sub_82D9A3F8, sub_82D9AFE8).");
REXCVAR_DEFINE_BOOL(
    asura_native_anim_decode, true, "Asura/Performance",
    "Use native ARM64 NEON implementation of UE3 rotation track "
    "decompression (sub_822AF870).");

// Gate 1 (RENUT=OFF): the renderer's sources are not built, and neither are the hot copies (banjo_hot_guest.cpp).
// These stand in for the symbols the kept files still read.
REXCVAR_DEFINE_BOOL(banjo_hand_memcpy, false, "Asura/Not built", "hand-written memcpy (not in this port)");
REXCVAR_DEFINE_BOOL(banjo_hand_memset, false, "Asura/Not built", "hand-written memset (not in this port)");
REXCVAR_DEFINE_BOOL(banjo_hand_constants, false, "Asura/Not built", "hand-written constants (not in this port)");
REXCVAR_DEFINE_BOOL(banjo_hand_state_flush, false, "Asura/Not built", "hand-written state flush (not in this port)");

namespace banjo::hot {
void ForEachKey(void (*)(void *, const char *, bool), void *) {}
void Report() {}
} // namespace banjo::hot

#if !BANJO_RENUT_RENDERER
namespace banjo::display_sync {
void Start() {}
uint64_t NextRelease(uint64_t, uint64_t, uint64_t, bool *) { return 0; }
void NoteRelease(uint64_t, bool) {}
bool QueueDrainOn() { return false; }
bool FramePacingOn() { return false; }
void WaitForFrameStart() {}
bool TakeHold() { return false; }
} // namespace banjo::display_sync

namespace renut::frame_stats {
void OnGameThreadWait(double, int) {}
PacingSnapshot GetPacingSnapshot() { return {}; }
} // namespace renut::frame_stats

extern "C" void AsuraRequestFrameDiag() {}
#endif

// remember-me-nx: banjo_hot_guest.cpp is not built here, so its answer for Renut is given in this file (same text as
// cpu/banjo_hot_guest.cpp): whether the generated code marks the store cards (tools/store_cards.py).
#include "renut_pch.h"
#if defined(REX_CARD) && !defined(REX_STORE_CARDS_OFF)
extern "C" const bool g_banjo_store_cards = true;
#else
extern "C" const bool g_banjo_store_cards = false;
#endif

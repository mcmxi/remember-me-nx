// remember-me-nx (2026-12-16, playbooks\g7_ue3_settings.md): the game's own UE3 graphics settings, overridden after the
// engine loads them. The game keeps them in [SystemSettings] of Xbox360-ExampleEngine.ini (Coalesced_<lang>.bin);
// sub_8244CD30 loads one section into an FSystemSettingsData (r3 = the data, r4 = the section, r5 = the ini). The
// live object is GSystemSettings at 0x83A9B728 (its data at 0x83A9B72C; ctor sub_8244EA58, sub_82450830 calls the
// loader on object+4). Every key defaults to "the game's own", so this file changes nothing until the toml says so.
// The disc files are not touched.
// REF: references/alice-nx/app/src/alice_settings.cpp:152 (same UE3 loader hook: call the original, then StoreBE the
// fields); the offsets, address and key names are OUR xex's (g7_ue3_settings.md, "Our retail values and offsets").
//
// Readback (ours; the report's "Not verified": does later code write the fields back?): every load logs the fields
// before and after the override, and RmSettingsReadbackTick (the 10 s [renut] report calls it) logs the live fields of
// GSystemSettings once, 60 s into the run. After that it costs one relaxed load a report.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/system/kernel_state.h>

REXCVAR_DEFINE_BOOL(rm_dynamic_shadows, true, "RM", "UE3 DynamicShadows; false = off. Read at each settings load");
REXCVAR_DEFINE_BOOL(rm_light_env_shadows, true, "RM",
                    "UE3 LightEnvironmentShadows; false = off. Read at each settings load");
REXCVAR_DEFINE_BOOL(rm_motion_blur, true, "RM", "UE3 MotionBlur and MotionBlurPause; false = off. Read at each settings load");
REXCVAR_DEFINE_DOUBLE(rm_max_draw_distance, 0.0, "RM",
                      "UE3 MaxDrawDistanceScale (the game's 1.0); 0 = the game's own. Read at each settings load")
    .range(0.0, 1.0);
REXCVAR_DEFINE_INT32(rm_detail_mode, -1, "RM", "UE3 DetailMode 0-2 (the game's 2); -1 = the game's own. Read at each settings load")
    .range(-1, 2);
REXCVAR_DEFINE_INT32(rm_skeletal_lod_bias, -1, "RM",
                     "UE3 SkeletalMeshLODBias (the game's 0); -1 = the game's own. Read at each settings load")
    .range(-1, 4);
REXCVAR_DEFINE_INT32(rm_particle_lod_bias, -1, "RM",
                     "UE3 ParticleLODBias (the game's 0); -1 = the game's own. Read at each settings load")
    .range(-1, 8);

namespace {
constexpr uint32_t kGSystemSettingsData = 0x83A9B72Cu;  // GSystemSettings (0x83A9B728) + 4

uint32_t LoadBE(uint32_t va) {
  const uint8_t* p = REX_KERNEL_MEMORY()->TranslateVirtual<const uint8_t*>(va);
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

void StoreBE(uint32_t va, uint32_t v) {
  uint8_t* p = REX_KERNEL_MEMORY()->TranslateVirtual<uint8_t*>(va);
  p[0] = uint8_t(v >> 24);
  p[1] = uint8_t(v >> 16);
  p[2] = uint8_t(v >> 8);
  p[3] = uint8_t(v);
}

float AsFloat(uint32_t bits) {
  float f;
  std::memcpy(&f, &bits, 4);
  return f;
}

void LogFields(const char* what, uint32_t data) {
  REXLOG_INFO(
      "[rm] system settings {:08X} {}: DetailMode {} MaxDrawDistanceScale {} MotionBlur {} MotionBlurPause {} "
      "OneFrameThreadLag {} SkeletalMeshLODBias {} ParticleLODBias {} DynamicShadows {} LightEnvironmentShadows {}",
      data, what, int32_t(LoadBE(data + 0x00)), AsFloat(LoadBE(data + 0x04)), LoadBE(data + 0x34), LoadBE(data + 0x38),
      LoadBE(data + 0x68), int32_t(LoadBE(data + 0x6C)), int32_t(LoadBE(data + 0x70)), LoadBE(data + 0x374),
      LoadBE(data + 0x378));
}

std::atomic<int> g_loads{0};
std::atomic<uint32_t> g_main_loads{0};  // loads whose data was GSystemSettings' (0x83A9B72C)
std::atomic<uint32_t> g_last_data{0};
std::atomic<bool> g_readback_done{false};
}  // namespace

REX_EXTERN(__imp__sub_8244CD30);

extern "C" REX_FUNC(sub_8244CD30) {
  const uint32_t data = ctx.r3.u32;
  __imp__sub_8244CD30(ctx, base);
  if (!data)
    return;
  const int n = g_loads.fetch_add(1, std::memory_order_relaxed);
  g_last_data.store(data, std::memory_order_relaxed);
  if (data == kGSystemSettingsData)
    g_main_loads.fetch_add(1, std::memory_order_relaxed);
  if (n < 16)
    LogFields("loaded", data);
  if (!REXCVAR_GET(rm_dynamic_shadows))
    StoreBE(data + 0x374, 0);
  if (!REXCVAR_GET(rm_light_env_shadows))
    StoreBE(data + 0x378, 0);
  if (!REXCVAR_GET(rm_motion_blur)) {
    StoreBE(data + 0x34, 0);
    StoreBE(data + 0x38, 0);
  }
  if (const float f = float(REXCVAR_GET(rm_max_draw_distance)); f > 0.0f) {
    uint32_t bits;
    std::memcpy(&bits, &f, 4);
    StoreBE(data + 0x04, bits);
  }
  if (const int32_t v = REXCVAR_GET(rm_detail_mode); v >= 0)
    StoreBE(data + 0x00, uint32_t(v));
  if (const int32_t v = REXCVAR_GET(rm_skeletal_lod_bias); v >= 0)
    StoreBE(data + 0x6C, uint32_t(v));
  if (const int32_t v = REXCVAR_GET(rm_particle_lod_bias); v >= 0)
    StoreBE(data + 0x70, uint32_t(v));
  if (n < 16) {
    LogFields("forced", data);
    REXLOG_INFO("[rm] system settings {:08X} applied", data);
  }
}

// Called from the 10 s [renut] report (src/renut_engine/gpu/banjo_renut_tuning.cpp), on the game thread. Once, 60 s after
// its first call: the live fields of GSystemSettings, and whether the loader's data was that object's.
void RmSettingsReadbackTick() {
  if (g_readback_done.load(std::memory_order_relaxed))
    return;
  static const auto first = std::chrono::steady_clock::now();
  if (std::chrono::steady_clock::now() - first < std::chrono::seconds(60))
    return;
  g_readback_done.store(true, std::memory_order_relaxed);
  if (g_loads.load(std::memory_order_relaxed) == 0) {
    REXLOG_INFO("[rm] system settings readback: the loader sub_8244CD30 never ran");
    return;
  }
  REXLOG_INFO("[rm] system settings readback (60 s): {} loads, {} of them on GSystemSettings {:08X}, last load {:08X}",
              g_loads.load(std::memory_order_relaxed), g_main_loads.load(std::memory_order_relaxed),
              kGSystemSettingsData, g_last_data.load(std::memory_order_relaxed));
  LogFields("live", kGSystemSettingsData);
  if (const uint32_t last = g_last_data.load(std::memory_order_relaxed); last != kGSystemSettingsData)
    LogFields("live (last loader data)", last);
}

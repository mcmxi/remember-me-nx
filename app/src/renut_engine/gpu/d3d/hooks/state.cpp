/**
 * @file    gpu/d3d/hooks/state.cpp
 * @brief   N&B's D3D state calls, hooked with the native ports (d3d_native.h).
 *
 * The render and sampler state setters are the ones N&B's state tables name
 * (D3D::InitializeApiState puts them into every device's dispatch table,
 * which the game's inline SetRenderState / SetSamplerState call through).
 * The rest are D3DDevice_Set* and the CDevice internals that write the ring.
 */
#include <cstring>

#include <rex/hook.h>

#include "renut_engine/gpu/banjo_renut_select.h"
#include <rex/types.h>

#include "renut_engine/gpu/d3d/d3d_native.h"
#include "renut_engine/gpu/guest/guest_memory.h"
#include "renut_engine/gpu/banjo_renut_tuning.h"  // blur-nx (2026-11-10, port 76; its key 213): OcclusionQueriesOn
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/guest/guest_records.h"  // remember-me-nx (2026-12-17): FindRecord (occlusion box key)
#include "renut_engine/gpu/guest/resources.h"      // ShaderRecord, VertexDeclarationRecord
#include "renut_engine/gpu/render/draw.h"          // GuestBytesReadable
#include "renut_engine/gpu/render/surfaces.h"  // blur-nx (2026-11-10, port 76; its key 215): NoteSurfaceHeader
// gears-nx (2026-11-20): real occlusion queries (gears_occlusion_real); copied 2026-12-11
#include "renut_engine/gpu/backend/backend.h"
#include "renut_engine/gpu/backend/queued.h"
#include "renut_engine/gpu/backend/render_thread.h"
#include "renut_engine/gpu/backend/video.h"
#include "renut_engine/gpu/guest/command_buffers.h"
#if defined(PLUME_DEKO3D)
#include <plume_deko3d.h>  // gears-nx (2026-12-11): Deko3DReportCounter / Deko3DQueryPoolWords (as gpu_profile.cpp:19)
#endif
#include <rex/cvar.h>
#include <rex/input/route_pose.h>  // remember-me-nx (2026-12-18): route steering
#include <atomic>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <algorithm>
#include <deque>
#include <bit>
#include <chrono>
#include <string>
#include <fmt/format.h>

using namespace renut::gpu;
extern std::atomic<uint64_t> g_banjo_game_frames;  // ue3_keys.cpp: game frames swapped (D3DDevice_Swap_hook)

namespace {

template <u32 State>
void SetRenderStateHook(u32 device, u32 value) {
  native::SetRenderState(native::DeviceAt(device), State, value);
}

template <u32 State>
void SetSamplerStateHook(u32 device, u32 sampler, u32 value) {
  native::SetSamplerState(native::DeviceAt(device), sampler, State, value);
}

template <u32 State>
u32 GetRenderStateHook(u32 device) {
  return native::GetRenderState(native::DeviceAt(device), State);
}

template <u32 State>
u32 GetSamplerStateHook(u32 device, u32 sampler) {
  return native::GetSamplerState(native::DeviceAt(device), sampler, State);
}

// The device's AddRef of a resource it hands out (D3DResource_AddRef,
// resource.cpp).
u32 AddRefResource(u32 resource) {
  return native::AddRefResource(resource);
}

// D3DSurface *GetRenderTarget(D3DDevice*, DWORD Index) [0x82636ED0]
u32 D3DDevice_GetRenderTarget_hook(u32 device, u32 index) {
  const native::Device d = native::DeviceAt(device);
  const u32 surface = d && index < 4 ? d.W(native::off::RenderTargets + index * 4) : 0;
  if (surface)
    AddRefResource(surface);
  return surface;
}

// D3DSurface *GetDepthStencilSurface(D3DDevice*) [0x82636F10]
u32 D3DDevice_GetDepthStencilSurface_hook(u32 device) {
  const native::Device d = native::DeviceAt(device);
  const u32 surface = d ? d.W(native::off::DepthStencil) : 0;
  if (surface)
    AddRefResource(surface);
  return surface;
}

// D3DVertexBuffer *GetStreamSource(D3DDevice*, UINT StreamNumber,
//     UINT *pOffsetInBytes, UINT *pStride) [0x82636E40]: the offset is the
// stream's fetch constant address less the buffer's.
u32 D3DDevice_GetStreamSource_hook(u32 device, u32 stream, mapped_u32 offset, mapped_u32 stride) {
  const native::Device d = native::DeviceAt(device);
  if (!d || stream >= 16)
    return 0;
  const u32 buffer = d.W(native::off::StreamSources + stream * 4);
  u32 bytes = 0;
  if (buffer) {
    const u32 fetch = d.W(native::off::TextureFetch + (95 - stream) * 8);
    bytes = fetch - native::GpuAddress(GuestPtr<const be_u32>(buffer)[6]);
    AddRefResource(buffer);
  }
  if (offset)
    *offset = bytes;
  if (stride)
    *stride = u32(d.B(native::off::StreamStrides + stream)) << 2;
  return buffer;
}

// void D3DDevice_GetViewport(D3DDevice*, D3DVIEWPORT9*) [0x82244B18]
void D3DDevice_GetViewport_hook(u32 device, mapped_u32 viewport) {
  const native::Device d = native::DeviceAt(device);
  if (!d || !viewport)
    return;
  for (u32 i = 0; i < 4; ++i)  // fctidz, the low word
    viewport[i] = u32(native::TruncateToI64(d.F(0x32E0 + i * 4)));
  viewport[4] = d.W(0x32F0);
  viewport[5] = d.W(0x32F4);
}

// void D3DDevice_SetClipPlane(D3DDevice*, DWORD Index, const float *pPlane) [0x826370E8]
void D3DDevice_SetClipPlane_hook(u32 device, u32 index, mapped_u32 plane) {
  native::Device d = native::DeviceAt(device);
  if (!d || !plane || index >= 6)
    return;
  for (u32 i = 0; i < 4; ++i)
    d.SetW(0x2820 + index * 16 + i * 4, plane[i]);
  d.Dirty(4, u64(1) << (54 - index));
}

// void D3DDevice_SetVertexFetchConstant(D3DDevice*, UINT VertexFetchRegister,
//     D3DVertexBuffer*, UINT Offset) [0x82637138]: a vertex fetch slot of the
// 3 in a fetch constant, made a vertex fetch constant first.
void D3DDevice_SetVertexFetchConstant_hook(u32 device, u32 reg, u32 vertex_buffer, u32 offset) {
  native::Device d = native::DeviceAt(device);
  const auto *vb = vertex_buffer ? GuestPtr<const be_u32>(vertex_buffer) : nullptr;
  if (!d || !vb || reg > 0x5F)
    return;
  const u32 slot = (0x5F - reg) / 3;
  const u32 part = (0x5F - reg) - slot * 3;
  const u32 constant = native::off::TextureFetch + slot * 24;
  const u32 type = d.W(constant) & 3;
  if (type == 0 || type == 2)
    std::memset(d.bytes + constant, 0, 24);
  d.TouchRange(constant, 24);  // banjo-nx (2026-10-26, banjo_renut_tags)
  d.SetW(constant, native::Insert(d.W(constant), 1, 0, 2));
  d.Dirty(3, u64(1) << (31 - slot));
  d.SetW(constant + part * 8, native::GpuAddress(u32(vb[6]) + offset));
  d.SetW(constant + part * 8 + 4, native::Insert(u32(vb[7]) - offset, 1, 28, 2));
}

// The boolean and integer shader constants (D3DDevice_Set{Vertex,Pixel}
// ShaderConstant{B,I}): bits from 0x2780 (vertex) / 0x2790 (pixel), a word
// of x, y, z bytes each from 0x27A0 / 0x27E0.
void SetShaderConstantsB(u32 device, u32 base, u32 start, mapped_u32 data, u32 count) {
  native::Device d = native::DeviceAt(device);
  if (!d || !data)
    return;
  for (u32 i = 0; i < count; ++i, ++start) {
    const u32 word = base + (start >> 5) * 4;
    const u32 bit = 1u << (start & 31);
    d.SetW(word, (d.W(word) & ~bit) | ((u32(data[i]) & 1) << (start & 31)));
  }
  d.Dirty(4, u64(1) << 56);
}

void SetShaderConstantsI(u32 device, u32 base, u32 start, mapped_u32 data, u32 count) {
  native::Device d = native::DeviceAt(device);
  if (!d || !data)
    return;
  for (u32 i = 0; i < count; ++i) {
    const u32 x = u32(data[i * 4]) & 0xFF, y = u32(data[i * 4 + 1]) & 0xFF;
    const u32 z = u32(data[i * 4 + 2]) & 0xFF;
    d.SetW(base + (start + i) * 4, (z << 16) | (y << 8) | x);
  }
  d.Dirty(4, u64(1) << 56);
}

// void D3DDevice_SetVertexShaderConstantB(D3DDevice*, UINT StartRegister,
//     const BOOL*, UINT BoolCount) [0x821F0B40], and the others alike.
void D3DDevice_SetVertexShaderConstantB_hook(u32 device, u32 start, mapped_u32 data, u32 count) {
  SetShaderConstantsB(device, 0x2780, start, data, count);
}
void D3DDevice_SetPixelShaderConstantB_hook(u32 device, u32 start, mapped_u32 data, u32 count) {
  SetShaderConstantsB(device, 0x2790, start, data, count);
}
void D3DDevice_SetVertexShaderConstantI_hook(u32 device, u32 start, mapped_u32 data, u32 count) {
  SetShaderConstantsI(device, 0x27A0, start, data, count);
}
void D3DDevice_SetPixelShaderConstantI_hook(u32 device, u32 start, mapped_u32 data, u32 count) {
  SetShaderConstantsI(device, 0x27E0, start, data, count);
}

// void D3DDevice_EndIndexedVertices(D3DDevice*) [0x8263ED90]: the inline end
// of BeginIndexedVertices, back to the ring pointer it saved.
void D3DDevice_EndIndexedVertices_hook(u32 device) {
  native::Device d = native::DeviceAt(device);
  if (d)
    d.SetW(native::off::Ring, d.W(0x3614));
}

// void D3DDevice_SetTexture(D3DDevice*, DWORD Sampler, D3DBaseTexture*,
//     UINT64 PendingMask3) [0x821FE558]; the mask is the sampler's fetch
// constant bit, which the port derives from Sampler.
void D3DDevice_SetTexture_hook(u32 device, u32 sampler, u32 texture) {
  native::SetTexture(native::DeviceAt(device), sampler, texture);
}

// void D3DDevice_SetStreamSource(D3DDevice*, UINT StreamNumber, D3DVertexBuffer*,
//     UINT OffsetInBytes, UINT Stride, UINT64 PendingMask3) [0x821F9438]
void D3DDevice_SetStreamSource_hook(u32 device, u32 stream, u32 vertex_buffer, u32 offset,
                                    u32 stride) {
  native::SetStreamSource(native::DeviceAt(device), stream, vertex_buffer, offset, stride);
}

// void D3DDevice_SetIndices(D3DDevice*, D3DIndexBuffer*) [0x821DE438]
void D3DDevice_SetIndices_hook(u32 device, u32 index_buffer) {
  native::SetIndices(native::DeviceAt(device), index_buffer);
}

// void D3DDevice_SetVertexDeclaration(D3DDevice*, D3DVertexDeclaration*) [0x821D5060]
void D3DDevice_SetVertexDeclaration_hook(u32 device, u32 declaration) {
  native::SetVertexDeclaration(native::DeviceAt(device), declaration);
}

// void D3DDevice_SetViewport(D3DDevice*, const D3DVIEWPORT9*) [0x821F2090]
void D3DDevice_SetViewport_hook(u32 device, u32 viewport) {
  native::SetViewport(native::DeviceAt(device), viewport);
}

// void D3D::SetViewport(D3DDevice*, float X, float Y, float Width, float Height,
//     float MinZ, float MaxZ) [0x821F2110]
void D3D_SetViewport_hook(u32 device, float x, float y, float width, float height, float min_z,
                          float max_z) {
  native::SetViewport(native::DeviceAt(device), x, y, width, height, min_z, max_z);
}

// void D3DDevice_SetScissorRect(D3DDevice*, const RECT*) [0x821F2368]
void D3DDevice_SetScissorRect_hook(u32 device, mapped_u32 rect) {
  if (!rect)
    return;
  native::SetScissorRect(native::DeviceAt(device), i32(u32(rect[0])), i32(u32(rect[1])),
                         i32(u32(rect[2])), i32(u32(rect[3])));
}

// void D3D::SetSurfaceClip(CDevice*, int, int, int, int) [0x821F2460]: the
// window scissor and per-tile clip packets, nothing else.
void D3D_SetSurfaceClip_hook(u32 /*device*/, u32, u32, u32, u32) {}

// void D3DDevice_SetRenderTarget(D3DDevice*, DWORD Index, D3DSurface*) [0x82248BD0]
void D3DDevice_SetRenderTarget_hook(u32 device, u32 index, u32 surface) {
  NoteSurfaceHeader(surface);  // blur-nx (2026-11-10, port 76; its key 215: blur_renut_stack_surface_headers)
  native::SetRenderTarget(native::DeviceAt(device), index, surface);
}

// void D3DDevice_SetDepthStencilSurface(D3DDevice*, D3DSurface*) [0x82248FB0]
void D3DDevice_SetDepthStencilSurface_hook(u32 device, u32 surface) {
  NoteSurfaceHeader(surface);  // blur-nx (2026-11-10, port 76; its key 215: blur_renut_stack_surface_headers)
  native::SetDepthStencilSurface(native::DeviceAt(device), surface);
}

// void D3D::SetSurfaceInfo(CDevice*, D3DSurface*) [0x82248F20]
void D3D_SetSurfaceInfo_hook(u32 device, u32 surface) {
  native::SetSurfaceInfo(native::DeviceAt(device), surface);
}

// void D3DDevice_SetPredication(D3DDevice*, DWORD PredicationMask) [0x821F9A48]
void D3DDevice_SetPredication_hook(u32 device, u32 mask) {
  native::SetPredication(native::DeviceAt(device), mask);
}

// void D3DDevice_SetCommandBufferPredication(D3DDevice*, DWORD TilePredication,
//     DWORD RunPredication) [0x826411C0]
void D3DDevice_SetCommandBufferPredication_hook(u32 device, u32 tile_predication,
                                                u32 run_predication) {
  native::SetCommandBufferPredication(native::DeviceAt(device), tile_predication,
                                      run_predication);
}

// void D3DDevice_SetShaderGPRAllocation(D3DDevice*, DWORD Flags,
//     DWORD VertexShaderCount, DWORD PixelShaderCount) [0x821EFD38]
void D3DDevice_SetShaderGPRAllocation_hook(u32 device, u32 flags, u32 vertex_count,
                                           u32 pixel_count) {
  native::SetShaderGPRAllocation(native::DeviceAt(device), flags, vertex_count, pixel_count);
}

// void D3D::CleanupGprAllocationSetup(CDevice*) [0x82637208]
void D3D_CleanupGprAllocationSetup_hook(u32 device) {
  native::CleanupGprAllocationSetup(native::DeviceAt(device));
}

// void D3DDevice_SetScreenExtentQueryMode(D3DDevice*, D3DSCREENEXTENTQUERYMODE)
// [0x826414C0]
void D3DDevice_SetScreenExtentQueryMode_hook(u32 device, u32 mode) {
  native::SetScreenExtentQueryMode(native::DeviceAt(device), mode);
}

// void D3DDevice_UnsetAll(D3DDevice*) [0x82634C10]
void D3DDevice_UnsetAll_hook(u32 device) {
  native::UnsetAll(native::DeviceAt(device));
}

// void D3D::ResetAllState(CDevice*, BOOL) [0x82255C98]
void D3D_ResetAllState_hook(u32 device, u32 /*skip_packets*/) {
  native::ResetAllState(native::DeviceAt(device));
}

// void D3D::InvalidateConstants(D3DDevice*) [0x82634B90]
void D3D_InvalidateConstants_hook(u32 device) {
  native::InvalidateConstants(native::DeviceAt(device));
}

// void D3DDevice_BlockUntilIdle(D3DDevice*) [0x82640010] (IDA: the second
// D3D::InvalidateConstants): waits for the device's current fence (N&B calls
// it before releasing a device).
void D3DDevice_BlockUntilIdle_hook(u32 device) {
  native::InvalidateConstantsAndWait(native::DeviceAt(device));
}

} // namespace

// blur-nx (2026-11-10/11, port 76; its key 213: blur_renut_occlusion_queries): D3DQuery_GetData's answer. Renut runs no
// GPU packets, so the counts an occlusion query waits for never come: under Renut, Issue(END) leaves the sample blocks
// as they were (zeros, then whatever the memory held) and GetData said "not ready" to every query for ever, so whatever
// a game hides by a query was never drawn (Blur's light glows, the tail lights' red glow). AnswerOcclusionQuery, called
// before the game's own GetData runs, writes into every block of an issued occlusion query what the reference's GPU
// writes at the ZPASS event (the SDK's command_processor.cpp, ExecutePacketType3_EVENT_WRITE_ZPD): the block zeroed,
// Total_A and ZPass_A = 1000 samples passed (little-endian, as the GPU writes them), and clears the issue's fence word,
// which GetData compares with the GPU's read pointer: the counts are in.
// The query object as XDK 2.0.11164's GetData reads it (blur-nx, sub_8224CD70; D3DQuery_Issue is sub_8224CAE8, the two
// functions holding the 0xFFFFFEED sentinel): type 9 (occlusion) at +4, issued (bit 0x40) in the byte at +20, the fence
// at +24, up to 30 sample-block pointers from +28 and their number at +148, 64-byte blocks (END counts at +0, BEGIN at
// +32). A game at another XDK checks its own GetData against this before it registers it.
// Not hooked in the base: Beautiful Katamari's XDK 2.0.5632 image links no D3DQuery_Issue / GetData (no instruction or
// data word of it holds 0xFFFFFEED). A game whose image has GetData adds RENUT_D3DQUERY_GETDATA_HOOK(sub_<address>) to
// the hook list below (or calls AnswerOcclusionQuery from a GetData hook of its own), and runs post-codegen again
// (tools/post_codegen.py: direct_calls.py --redo) so GetData's callers go through the hooked entry.
// gears-nx (2026-11-20): real occlusion queries. Gears' UE3 culls nearly everything it draws by occlusion queries (the
// measuring key below at 0: draws at Fish in a Barrel's start 442,000 -> 33,000 a 10 s window), and every query read
// "1000 samples passed": nothing behind a wall was ever culled. With this on, D3DQuery_Issue's BEGIN and END each
// put a samples-passed report of the GPU (deko3d's DkCounter_SamplesPassed) into the render thread's stream, in order
// with the draws, into a ring of report pairs; GetData answers with END minus BEGIN once the GPU has written both (the
// report's timestamp word, zeroed when the pair is handed out, is no longer 0), and "1000 passed" until then, as
// before. Never a wait: UE3's result spins on GetData until it is ready, so a query the GPU has not run yet reads
// visible instead of stalling the game on the GPU.
// remember-me-nx (2026-12-11): copied from Gears-NX (StevensND/Gears-NX app/src/renut_engine/gpu/d3d/hooks/state.cpp:
// 471-637, 709-717; same UE3, same Renut base). Remember Me's log answers occlusion queries the same way (the
// "[renut] occlusion query ...: answered with 1000 samples passed" lines): its UE3 culled nothing behind a wall either.
// Changes: our addresses (Issue sub_82C5A080, GetData sub_82C5A330: the two functions holding 0xFFFFFEED; Issue tests
// flags 2 = BEGIN and 1 = END like Gears'), our query layout (Blur's, kept from AnswerOcclusionQuery), and the report
// made with plume's call directly (Gears' record::ReportCounter exists only for the base's command stage, port 251,
// which this tree does not have; gpu_profile.cpp makes the same call on the same list).
REXCVAR_DEFINE_BOOL(gears_occlusion_real, false, "Gears/Graphics",
                    "Occlusion queries answered with the GPU's real count of samples passed when it is in by the time "
                    "the game asks (visible until then): primitives behind walls are culled as on the console")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// gears-nx (2026-11-20): a measuring key, not for play. Every occlusion query is answered "1000 samples passed", so UE3
// never culls a primitive behind a wall (the console's GPU gives the real count and Gears culls by it). 0 here hides
// everything a query tests: the drop in draws a frame is the most real queries could save.
REXCVAR_DEFINE_INT32(gears_occlusion_fake_samples, 1000, "Gears/Debug",
                     "Measuring only: the samples every occlusion query reads as passed (1000, the reference's; 0 culls "
                     "everything a query tests)")
    .range(0, 1000000)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// remember-me-nx (2026-12-17, ESCALATE occlusion attempt 3): Mass Effect's latency-1 history
// (references/masseffect-nx-upstream/docs/occlusion-queries.md section D; code masseffect_native_targets.cpp:3687-3787
// QueryEndLatent / PruneOcclusionHistory / FoldOcclusionHistory, cvars me_native_system.cpp:174-191), on top of
// gears_occlusion_real. Identity = ME's history key 1 (box content): a hash of the vertex data the query's draws upload
// (UE3 draws its boxes with Begin*Vertices from world-space corners), not the query object (UE3 pools those).
REXCVAR_DEFINE_BOOL(rm_occlusion_census, false, "RememberMe/Debug",
                    "Occlusion census (gears_occlusion_real): per query, answered in time or late, what the GPU said "
                    "later for the late ones (0 samples = drawn only because the answer was late), and what the box "
                    "history would have answered; a [rm] occlusion census line every 5,000 GetData calls")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(rm_occlusion_history, 0, "RememberMe/Graphics",
                     "1: an occlusion query whose GPU count is not in yet is answered 0 samples (hidden) when the same "
                     "box (hash of its vertex data) had rm_occlusion_hidden_after zero results in a row, the last one "
                     "issued at most rm_occlusion_max_age frames ago (Mass Effect's query mode 3); 0: 'visible' as before")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(rm_occlusion_hidden_after, 2, "RememberMe/Graphics",
                     "rm_occlusion_history: zero results in a row before a late query reads hidden (ME's default 2)")
    .range(1, 16)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(rm_occlusion_max_age, 4, "RememberMe/Graphics",
                     "rm_occlusion_history: a box result older than this many game frames is not used (ME's default 4)")
    .range(1, 120)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// remember-me-nx (2026-12-17, gate 7 next (a)): the history's bookkeeping, slimmed and measured. Ryujinx
// (emu_runs\g7lean_old / g7lean_new, playbooks\tools\g7_occl_cost.py): hooks 840 -> 681 us/frame, box draw 5.1 -> 2.9
// us, history answers alike (wrong 0.10 % both). On by default since then.
REXCVAR_DEFINE_BOOL(rm_occlusion_lean, true, "RememberMe/Graphics",
                    "rm_occlusion_history: without rm_occlusion_census skip the census-only bookkeeping (key gaps, "
                    "dup/moved counts, the box VS check), and ask the heap whether a box's vertex memory is readable "
                    "once per 4 KB page and game frame instead of on every read; false: as b00a15a3")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(rm_occlusion_cost_timer, false, "RememberMe/Debug",
                    "Time the occlusion hooks (query box draws, D3DQuery_Issue, GetData) and log their cumulative cost "
                    "([rm] occlusion cost, with the [gears] occlusion line every 5,000 GetData calls)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
namespace renut::gpu::native {
namespace {
constexpr u32 kQueryFakeSamples = 1000;  // the SDK's query_occlusion_fake_sample_count
u32 QueryBe(const u8 *p) { return u32(p[0]) << 24 | u32(p[1]) << 16 | u32(p[2]) << 8 | u32(p[3]); }
void QueryLe(u8 *p, u32 v) {
  p[0] = u8(v);
  p[1] = u8(v >> 8);
  p[2] = u8(v >> 16);
  p[3] = u8(v >> 24);
}
}  // namespace

// blur-nx (2026-11-11, port 76; its key 213): a query block's physical address as the game's GetData forms it from a
// pointer at query +28: (p & 0x1FFFFFFF) + (((p >> 20) + 0x200) & 0x1000), read through the 0xC0000000 mapping. A
// pointer in the 0xE0000000 range (Blur's blocks: E6D8DFC0) is a page further on (the console's 4 KB offset of that
// range). Answers written at the pointer's own page were never read: GetData read the sentinel there and said not ready.
u32 QueryBlockPhysical(u32 p) { return (p & 0x1FFFFFFFu) + ((((p >> 20) + 0x200u) & 0x1000u)); }

// gears-nx (2026-11-20, gears_occlusion_real): the ring of samples-passed report pairs and the queries' pairs.
namespace {
constexpr u32 kOcclusionPairs = 4096;  // ~100 queries a frame: a pair is handed out again ~40 frames later
std::unique_ptr<plume::RenderQueryPool> g_occlusion_pool;           // render thread
std::atomic<const volatile uint64_t *> g_occlusion_words{nullptr};  // its memory (CPU uncached), 2 words a report
std::atomic<bool> g_occlusion_pool_asked{false};
std::mutex g_occlusion_mutex;
struct OcclusionPair {
  u32 pair = 0;
  bool ended = false;
};
// remember-me-nx (2026-12-18, gate 7 GetData trim): the query object -> pair table as a flat open-addressed array
// (was std::unordered_map<u32, OcclusionPair>, Gears-NX state.cpp:520): no allocation, no node chasing, on every Issue
// and GetData (~440 + ~480 a frame on the console in the door stretch, run 19). Entries are never erased one by one
// (the map never erased either); at 3/4 full the table is cleared: a query that loses its pair answers "without a
// pair (visible)", the existing fallback. g_occlusion_mutex.
struct QuerySlot {
  u32 query = 0;  // 0 = empty (no guest object at 0)
  OcclusionPair value;
};
constexpr u32 kQuerySlotBits = 13, kQuerySlots = 1u << kQuerySlotBits;  // 8192; the pool of query objects is far fewer
QuerySlot g_query_slots[kQuerySlots];
u32 g_query_used = 0;
inline u32 QuerySlotStart(u32 query) { return (query * 0x9E3779B1u) >> (32 - kQuerySlotBits); }
OcclusionPair *FindQueryLocked(u32 query) {
  for (u32 i = QuerySlotStart(query);; i = (i + 1) & (kQuerySlots - 1)) {
    QuerySlot &s = g_query_slots[i];
    if (s.query == query)
      return &s.value;
    if (!s.query)
      return nullptr;  // never full: cleared at 3/4
  }
}
OcclusionPair &InsertQueryLocked(u32 query) {
  if (OcclusionPair *p = FindQueryLocked(query))
    return *p;
  if (g_query_used >= kQuerySlots / 4 * 3) {
    static uint32_t clears = 0;
    if (++clears <= 4)
      RGPU_WARN("[rm] occlusion: query table {} / {} full, cleared (clear {})", g_query_used, kQuerySlots, clears);
    std::fill(std::begin(g_query_slots), std::end(g_query_slots), QuerySlot{});
    g_query_used = 0;
  }
  u32 i = QuerySlotStart(query);
  while (g_query_slots[i].query)
    i = (i + 1) & (kQuerySlots - 1);
  g_query_slots[i].query = query;
  ++g_query_used;
  return g_query_slots[i].value;
}
u32 g_occlusion_next = 0;
std::atomic<uint64_t> g_occlusion_counts[4];  // answered with a count above 0, with 0, not in yet, without a pair

// remember-me-nx (2026-12-17): the census and the box history (rm_occlusion_census / rm_occlusion_history). All under
// g_occlusion_mutex except t_census (the thread that issues the query and draws its box: UE3's rendering thread).
bool CensusOn() {
  static const bool on = REXCVAR_GET(rm_occlusion_census) || REXCVAR_GET(rm_occlusion_history) != 0;
  return on;
}
struct CensusOpen {
  bool open = false;
  u32 query = 0;
  u32 draws = 0;   // draws queued between BEGIN and END
  u32 hashed = 0;  // of them, Begin*Vertices draws whose vertex data went into the hash
  uint64_t hash = 0;
};
thread_local CensusOpen t_census;
enum Verdict : u8 { kVerdictNone, kVerdictUnknown, kVerdictStale, kVerdictVisible, kVerdictHidden };
struct PairInfo {
  uint64_t seq = 0;    // issue number (BEGIN), to tell a reused pair
  uint64_t key = 0;    // box identity, 0 = none
  uint64_t frame = 0;  // game frame of the END
  u8 asked = 0;        // 0 not asked, 1 answered in time, 2 answered late
  u8 verdict = kVerdictNone;  // the history's answer when it was asked late
  bool pending = false;       // waiting for its GPU count to be folded
};
PairInfo g_pair_info[kOcclusionPairs];
std::deque<std::pair<u32, uint64_t>> g_fold_fifo;  // (pair, seq) in END order = the GPU's order
uint64_t g_occlusion_seq = 0;
struct HistoryEntry {
  uint64_t frame = 0;  // game frame of the folded issue's END
  u32 last_nonzero = 0;
  u32 zero_streak = 0;
};
std::unordered_map<uint64_t, HistoryEntry> g_history;              // box identity -> its results
std::unordered_map<uint64_t, std::pair<u32, uint64_t>> g_key_last;  // box identity -> (query object, frame) of its last END
uint64_t g_history_pruned = 0;
enum Census {
  kIssued,          // BEGINs
  kNoIdentity,      // ENDs whose draws could not all be hashed (or none): never answered from the history
  kDupInFrame,      // ENDs whose box identity was already issued this frame (two boxes alike: unsafe key)
  kMovedObject,     // ENDs whose box identity came with another query object than last time (UE3's pooling)
  kAskedInTime,     // first GetData of a query: the GPU's count was in
  kAskedInTimeZero, //   of them 0 samples (culled)
  kAskedLate,       // first GetData: not in yet ('visible')
  kLateZero,        //   later folded with 0 samples: drawn only because the answer was late
  kLateNonzero,     //   later folded with samples: really visible
  kLateNeverIn,     //   never folded (pair reused or given up)
  kHistUnknown,     // late, the history's verdict: no identity or no entry
  kHistStale,       //   entry older than rm_occlusion_max_age
  kHistVisible,     //   visible
  kHistHidden,      //   hidden
  kHistHiddenRight, //   hidden, and the GPU later said 0
  kHistHiddenWrong, //   hidden, but the GPU later counted samples (would pop in)
  kHistUsed,        // late answers given as 0 from the history (rm_occlusion_history 1)
  kFolded,          // GPU counts folded into the history
  kCensusCount
};
uint64_t g_census[kCensusCount];
uint64_t g_census_draws = 0, g_census_draw_hashed = 0, g_census_empty = 0;
// remember-me-nx (2026-12-17, ESCALATE occlusion attempt 3): why a query draw got no box key (cumulative, the render
// thread's draws; read unlocked by the summary like the counters above), and how many query draws used UE3's box VS.
enum : u32 { kBoxNotUe3, kBoxNoDecl, kBoxNoElement, kBoxNotFloat3, kBoxCount, kBoxRange, kBoxUnreadable, kBoxNotFinite, kBoxWhyCount };
uint64_t g_box_why[kBoxWhyCount];
// remember-me-nx (2026-12-17, census 10): frame gap since a key was last issued (new, 1, 2, 3, 4, 5-8, 9-16, 17-64)
// and boxes per query draw (1..8): is the key stable but queried rarely, or does UE3's batching change it?
uint64_t g_key_gap[8];
uint64_t g_boxes_per_draw[9];
uint64_t g_box_vs_match = 0, g_box_vs_other = 0;

uint64_t CensusFrame() { return g_banjo_game_frames.load(std::memory_order_relaxed); }

// remember-me-nx (2026-12-17, gate 7 next (a)): rm_occlusion_lean, and the census-only work it skips.
bool OcclusionLean() {
  static const bool on = REXCVAR_GET(rm_occlusion_lean);
  return on;
}
bool CensusDiag() {
  static const bool on = REXCVAR_GET(rm_occlusion_census) || !REXCVAR_GET(rm_occlusion_lean);
  return on;
}

// rm_occlusion_cost_timer: wall time spent in each hook, any thread (relaxed atomics), read by the summary line.
enum : u32 { kCostDraw, kCostIssue, kCostGet, kCostCount };
std::atomic<uint64_t> g_cost_ns[kCostCount];
std::atomic<uint64_t> g_cost_calls[kCostCount];
bool CostOn() {
  static const bool on = REXCVAR_GET(rm_occlusion_cost_timer);
  return on;
}
class CostScope {
 public:
  explicit CostScope(u32 which) : which_(which), on_(CostOn()) {
    if (on_)
      t0_ = std::chrono::steady_clock::now();
  }
  ~CostScope() { Stop(); }
  void Stop() {
    if (!on_)
      return;
    on_ = false;
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0_);
    g_cost_ns[which_].fetch_add(uint64_t(ns.count()), std::memory_order_relaxed);
    g_cost_calls[which_].fetch_add(1, std::memory_order_relaxed);
  }

 private:
  u32 which_;
  bool on_;
  std::chrono::steady_clock::time_point t0_{};
};

// A pair whose GPU count is no longer coming (its pair handed out again, or the FIFO gave up on it).
void CensusDropLocked(PairInfo &pi) {
  if (pi.pending && pi.asked == 2)
    ++g_census[kLateNeverIn];
  pi.pending = false;
}

// FoldOcclusionHistory (ME): in the GPU's order, every pair whose two reports are in.
void CensusFoldLocked(const volatile uint64_t *words) {
  while (!g_fold_fifo.empty()) {
    const auto [pair, seq] = g_fold_fifo.front();
    PairInfo &pi = g_pair_info[pair];
    if (pi.seq != seq || !pi.pending) {
      g_fold_fifo.pop_front();
      continue;
    }
    const volatile uint64_t *w = words + size_t(pair) * 4;
    if (!(w[1] && w[3])) {
      if (g_occlusion_seq - seq < kOcclusionPairs / 2)
        break;  // the GPU has not got there yet
      CensusDropLocked(pi);  // never coming (a list without its reports?): do not block the rest
      g_fold_fifo.pop_front();
      continue;
    }
    const uint64_t a = w[0], b = w[2];
    const u32 samples = b >= a ? u32(std::min<uint64_t>(b - a, 0xFFFFFFFFull)) : 1;
    pi.pending = false;
    g_fold_fifo.pop_front();
    ++g_census[kFolded];
    if (pi.asked == 2) {
      ++g_census[samples ? kLateNonzero : kLateZero];
      if (pi.verdict == kVerdictHidden)
        ++g_census[samples ? kHistHiddenWrong : kHistHiddenRight];
    }
    if (!pi.key)
      continue;
    HistoryEntry &h = g_history[pi.key];
    if (h.frame > pi.frame)
      continue;  // a newer issue was folded already
    h.frame = pi.frame;
    if (samples) {
      h.last_nonzero = samples;
      h.zero_streak = 0;
    } else if (h.zero_streak < UINT32_MAX) {
      ++h.zero_streak;
    }
  }
}

// PruneOcclusionHistory (ME): entries no answer can use any more, every 64 frames; bounded tables.
void CensusPruneLocked(uint64_t frame) {
  if (frame - g_history_pruned < 64)
    return;
  g_history_pruned = frame;
  static const uint64_t keep = std::max<uint64_t>(64, uint64_t(REXCVAR_GET(rm_occlusion_max_age)));
  for (auto it = g_history.begin(); it != g_history.end();)
    it = frame - it->second.frame > keep ? g_history.erase(it) : std::next(it);
  for (auto it = g_key_last.begin(); it != g_key_last.end();)
    it = frame - it->second.second > keep ? g_key_last.erase(it) : std::next(it);
  if (g_history.size() > 65536)
    g_history.clear();
  if (g_key_last.size() > 65536)
    g_key_last.clear();
}

// QueryEndLatent's answer part (ME), as a verdict.
Verdict CensusVerdictLocked(uint64_t key, uint64_t frame) {
  static const uint64_t max_age = uint64_t(REXCVAR_GET(rm_occlusion_max_age));
  static const u32 hidden_after = u32(REXCVAR_GET(rm_occlusion_hidden_after));
  if (!key)
    return kVerdictUnknown;
  const auto it = g_history.find(key);
  if (it == g_history.end())
    return kVerdictUnknown;
  if (frame - it->second.frame > max_age)
    return kVerdictStale;
  return it->second.zero_streak >= hidden_after ? kVerdictHidden : kVerdictVisible;
}

uint64_t CensusMix(uint64_t h, uint64_t v) {
  h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
  return h * 0xFF51AFD7ED558CCDull;
}
}  // namespace
std::atomic<bool> g_occlusion_census_open{false};  // queued.cpp: a census query is open on some thread

// remember-me-nx (2026-12-17, ESCALATE occlusion attempt 3): box key copied from lp3-nx occlusion.cpp ReadFloat3/GuestBox (docs/diag/t25-box-white.md 1.4).
// UE3 draws its occlusion boxes as one non-indexed DrawVertices of 36 vertices a box (start_vertex = 36 * b) with a box
// VS that places box b at POSITION0 * POSITION2[b] + POSITION1[b]; stream 0 is one shared unit cube, so the identity
// is POSITION1[b] (origin) and POSITION2[b] (extent), elements of the bound vertex declaration read at index b.
namespace {
constexpr uint64_t kUe3BoxVs = 0x75B5565FBC0392F8ull;  // lp3-nx's box VS hash: counted, not required (not confirmed here)
constexpr u32 kUe3BoxVertices = 36;
constexpr u32 kUe3MaxBoxes = 8;     // lp3-nx: a batched query draws 1-8 boxes
constexpr u8 kDeclUsagePosition = 0;  // D3DDECLUSAGE_POSITION

// remember-me-nx (2026-12-17, rm_occlusion_lean): GuestBytesReadable asks the heap (LookupHeap + QueryRangeAccess under
// the heap's recursive mutex) and ReadFloat3 asked it twice a read, 4 times a box, ~55 boxes a frame on UE3's rendering
// thread. Lean: a 'readable' answer is kept per 4 KB page (host address; the heaps commit whole pages of 4 KB or more)
// for the rest of the game frame, on the box thread only. 'Not readable' is never kept. 'len' <= 4 KB: 1 or 2 pages.
struct ReadablePage {
  uintptr_t page = 0;
  uint64_t frame = UINT64_MAX;
};
thread_local ReadablePage t_readable_pages[64];
bool BoxBytesReadable(const u8 *p, size_t len) {
  if (!OcclusionLean() || !p || !len)
    return GuestBytesReadable(p, len);
  const uint64_t frame = CensusFrame();
  const uintptr_t first = reinterpret_cast<uintptr_t>(p) >> 12;
  const uintptr_t last = (reinterpret_cast<uintptr_t>(p) + len - 1) >> 12;
  const auto known = [frame](uintptr_t page) {
    const ReadablePage &e = t_readable_pages[page & 63];
    return e.page == page && e.frame == frame;
  };
  if (last - first <= 1 && known(first) && known(last))
    return true;
  if (!GuestBytesReadable(p, len))
    return false;
  if (last - first <= 1) {
    t_readable_pages[first & 63] = {first, frame};
    t_readable_pages[last & 63] = {last, frame};
  }
  return true;
}

// The first three words of element 'e' of vertex 'index' of its stream, swapped as the GPU's vfetch would, as floats.
// Stream's fetch constant: VertexFetch[17 - stream] (word 0 the GPU address, word 1 bits 2-25 the size and bits 0-1 the
// endian swap), stride from StreamStrides (stride / 4); read through the vertex buffer's CPU address when its header holds
// the fetch constant's address (as draw.cpp GetStreamSource). False with 'why' set otherwise.
bool ReadFloat3(const native::Device &d, const GuestVertexElement &e, u32 index, float out[3], u32 &why,
                const u32 (&bind_strides)[d3d::kMaxStreams]) {
  const u32 stream = u32(e.Stream);
  if (stream >= d3d::kMaxStreams) {
    why = kBoxNoElement;
    return false;
  }
  const u32 fetch = native::off::VertexFetch + 8 * d3d::StreamFetchIndex(stream);
  const u32 w0 = d.W(fetch), w1 = d.W(fetch + 4);
  // lp3-nx (t28): under a Bind its stride first, the device's only when it has none (draw.cpp GetStreamSource).
  u32 stride = bind_strides[stream];
  if (!stride)
    stride = u32(d.B(native::off::StreamStrides + stream)) * 4u;
  const u32 offset = u32(e.Offset) & ~3u;
  const u32 base = w0 & ~3u, size = w1 & 0x3FFFFFCu, endian = w1 & 3u;
  const uint64_t begin = uint64_t(index) * stride + offset;
  if (!base || !stride || offset + 12 > stride || begin + 12 > size ||
      uint64_t(base & 0x1FFFFFFFu) + begin + 12 > 0x20000000ull) {
    why = kBoxRange;
    return false;
  }
  const u8 *data = GuestPhysicalPtr<const u8>(base);
  const auto *vb = GuestPtr<const d3d::VertexBuffer>(d.W(native::off::StreamSources + 4 * stream));
  if (vb && BoxBytesReadable(reinterpret_cast<const u8 *>(vb), sizeof(d3d::VertexBuffer))) {
    const u32 cpu_base = u32(vb->Format.dword[0]) & ~3u;
    const u32 gpu_base = d3d::CpuToGpuAddress(cpu_base);
    if (cpu_base >= 0x20000000u && base >= gpu_base && base - gpu_base < (u32(vb->Format.dword[1]) & 0x3FFFFFCu) &&
        uint64_t(cpu_base) + (base - gpu_base) + begin + 12 <= 0x100000000ull)
      data = GuestPtr<const u8>(cpu_base + (base - gpu_base));
  }
  const u8 *src = data + begin;
  if (!BoxBytesReadable(src, 12)) {  // committed memory only
    why = kBoxUnreadable;
    return false;
  }
  for (u32 c = 0; c < 3; ++c) {
    u32 raw;
    std::memcpy(&raw, src + 4 * c, 4);  // the bytes in memory order (little-endian load)
    const u32 v = endian == 2   ? __builtin_bswap32(raw)
                  : endian == 1 ? ((raw & 0x00FF00FFu) << 8) | ((raw >> 8) & 0x00FF00FFu)
                  : endian == 3 ? (raw << 16) | (raw >> 16)
                                : raw;
    const float f = std::bit_cast<float>(v);
    if (!std::isfinite(f) || std::fabs(f) >= 1e7f) {
      why = kBoxNotFinite;
      return false;
    }
    out[c] = f;
  }
  return true;
}

// The boxes of a non-indexed query draw (vertices first_vertex .. + vertex_count): per box its origin and extent, or
// false with 'why' set. The VS is not required to be UE3's box VS (its hash is only reported).
bool GuestBoxes(const native::Device &d, const DrawCall &call, u32 &boxes, float origin[kUe3MaxBoxes][3],
                float extent[kUe3MaxBoxes][3], u32 &first_box, u32 &why) {
  why = kBoxNotUe3;
  u32 bind_strides[d3d::kMaxStreams] = {};  // a Bind's strides (bytes), when its declaration is used
  if (call.indexed)
    return false;
  boxes = call.count / kUe3BoxVertices;
  if (call.count % kUe3BoxVertices || call.start_vertex % kUe3BoxVertices || !boxes || boxes > kUe3MaxBoxes) {
    why = kBoxCount;
    return false;
  }
  // lp3-nx (t28, occlusion.cpp:706-720): the device's declaration (a record of ours) or, when the device's word is 0, the
  // shader's last D3DVertexShader_Bind declaration with that bind's strides. Census 8 (2026-12-17, emu_runs\g7occ_census8):
  // without the fallback every query draw (448,710) had no declaration and its VS no record.
  const u32 decl_va = d.W(d3d::kDeviceOffsetVertexDeclaration);
  const VertexDeclarationRecord *decl = FindRecord<VertexDeclarationRecord>(decl_va, RecordKind::VertexDeclaration);
  const u32 vs_va = d.W(d3d::kDeviceOffsetVertexShader);
  u32 binding = 0;
  if (!decl && !decl_va) {
    binding = LastBindingOf(vs_va);
    decl = BindingDeclaration(binding, bind_strides);
  }
  if (!decl) {
    static u32 logged = 0;  // which case: a device word that is not ours, or no bind for the shader
    if (logged < 4) {
      ++logged;
      RGPU_INFO("[rm] occlusion census: box draw with no declaration: device word {:08X} vs {:08X} binding {}", decl_va,
                vs_va, binding);
    }
    why = kBoxNoDecl;
    return false;
  }
  const GuestVertexElement *o = nullptr, *x = nullptr;
  for (const GuestVertexElement &e : decl->elements) {
    if (e.Usage != kDeclUsagePosition)
      continue;
    if (e.UsageIndex == 1 && !o)
      o = &e;
    else if (e.UsageIndex == 2 && !x)
      x = &e;
  }
  if (!o || !x) {
    why = kBoxNoElement;
    return false;
  }
  // FLOAT3 (format 57) or FLOAT4 (38) as bound, x, y, z in order (bound swizzles at bits 10-18).
  auto xyz_float = [](const GuestVertexElement &e) {
    const u32 type = BoundDeclType(u32(e.Type));
    const u32 format = type & 0x3Fu;
    return (format == 57 || format == 38) && ((type >> 10) & 0x1FFu) == (0u | 1u << 3 | 2u << 6);
  };
  if (!xyz_float(*o) || !xyz_float(*x)) {
    why = kBoxNotFloat3;
    return false;
  }
  first_box = call.start_vertex / kUe3BoxVertices;
  for (u32 i = 0; i < boxes; ++i)
    if (!ReadFloat3(d, *o, first_box + i, origin[i], why, bind_strides) ||
        !ReadFloat3(d, *x, first_box + i, extent[i], why, bind_strides))
      return false;
  return true;
}
}  // namespace

// queued.cpp, QueueDraw / QueueDeferredDraw: a draw inside the open query. A Begin*Vertices draw (up_vertices) is
// hashed at its flush (NoteOcclusionVertices); any other draw here is UE3's box draw: the key is the raw origin and
// extent floats of each box it draws (GuestBoxes). A draw with no box leaves the query unhashed: key 0, no history.
// Remember Me (2026-12-18, gate 7: replay drift): the camera, logged every N ms from the first box draw of a frame's
// occlusion queries (the scene view's constants are bound then). c5.xyz = UE3's pre-view translation (= -camera
// position, b00a15a3); c0-c3 = the view-projection rows, whose w column (or c3.xyz) is the camera forward. Read by
// playbooks\tools\g7_pose.py to compare replays path against path.
REXCVAR_DEFINE_INT32(rm_pose_log_ms, 0, "Remember Me/Diagnostics",
                     "Log the camera (VS c0-c3, c5) every this many ms during occlusion queries (0 = off)");

void NoteOcclusionDraw(u32 device_va, const DrawCall &call) {
  if (!t_census.open)
    return;
  CostScope cost(kCostDraw);
  ++t_census.draws;
  if (call.up_vertices)
    return;
  const native::Device d = native::DeviceAt(device_va);
  if (!d)
    return;
  // Route steering (rex/input/route_pose.h): the camera for input_record / input_play_steer, at most every 30 ms.
  // Position = -c5 (UE3 pre-view translation); facing = the view-projection's w column (c0.w c1.w c2.w), length 1.000
  // in Ryujinx (emu_runs\g7_pose_emu, 2026-12-18).
  if (rex::input::RoutePoseWanted()) {
    static std::chrono::steady_clock::time_point next_route_pose{};
    const auto now = std::chrono::steady_clock::now();
    if (now >= next_route_pose) {
      next_route_pose = now + std::chrono::milliseconds(30);
      const auto F = [&](u32 i) { return std::bit_cast<float>(d.W(0x780 + i * 4)); };
      const float fx = F(3), fy = F(7), fz = std::clamp(F(11), -1.f, 1.f);
      rex::input::SetRoutePose(-F(20), -F(21), -F(22), std::atan2(fy, fx) * 57.2957795f, std::asin(fz) * 57.2957795f);
    }
  }
  if (const int32_t pose_ms = REXCVAR_GET(rm_pose_log_ms); pose_ms > 0) {
    static std::chrono::steady_clock::time_point next_pose{};
    const auto now = std::chrono::steady_clock::now();
    if (now >= next_pose) {
      next_pose = now + std::chrono::milliseconds(pose_ms);
      float k[24];
      for (u32 i = 0; i < 24; ++i)
        k[i] = std::bit_cast<float>(d.W(0x780 + i * 4));  // VS c0-c5
      RGPU_INFO("[rm] pose c5 {:.1f} {:.1f} {:.1f} | c0 {:.4f} {:.4f} {:.4f} {:.4f} | c1 {:.4f} {:.4f} {:.4f} {:.4f} | c2 {:.4f} "
                "{:.4f} {:.4f} {:.4f} | c3 {:.4f} {:.4f} {:.4f} {:.4f}",
                k[20], k[21], k[22], k[0], k[1], k[2], k[3], k[4], k[5], k[6], k[7], k[8], k[9], k[10], k[11], k[12],
                k[13], k[14], k[15]);
    }
  }
  uint64_t vs_hash = 0;
  if (CensusDiag())  // rm_occlusion_lean: the VS check only reports
    if (const auto *vs = FindRecord<ShaderRecord>(d.W(d3d::kDeviceOffsetVertexShader), RecordKind::VertexShader))
      vs_hash = vs->hash;
  if (!CensusDiag()) {
  } else if (vs_hash == kUe3BoxVs) {
    ++g_box_vs_match;
  } else {
    ++g_box_vs_other;
    static uint64_t seen[4];
    static u32 seen_count = 0;
    bool known = false;
    for (u32 i = 0; i < seen_count; ++i)
      known |= seen[i] == vs_hash;
    if (!known && seen_count < 4) {
      seen[seen_count++] = vs_hash;
      RGPU_INFO("[rm] occlusion census: query draw with vs hash {:016X} (not {:016X}), vs {:08X}", vs_hash, kUe3BoxVs,
                d.W(d3d::kDeviceOffsetVertexShader));
    }
  }
  static uint32_t logged = 0;  // the first query draws, to see what a box draw reads
  const bool log_box = logged < 12;
  if (log_box) {
    ++logged;
    const u32 fetch = native::off::VertexFetch + 17 * 8;  // stream 0 (SetStreamSource: VertexFetch[17 - n])
    RGPU_INFO("[rm] occlusion census: query draw prim {} indexed {} count {} start_index {} start_vertex {} base_vertex "
              "{} stream0 fetch {:08X} {:08X} stride {} source {:08X} index buffer {:08X} vs hash {:016X}", call.primitive,
              call.indexed, call.count, call.start_index, call.start_vertex, call.base_vertex, d.W(fetch), d.W(fetch + 4),
              u32(d.B(native::off::StreamStrides)) * 4, d.W(native::off::StreamSources), d.W(native::off::IndexBuffer),
              vs_hash);
  }
  u32 boxes = 0, first_box = 0, why = kBoxNotUe3;
  float origin[kUe3MaxBoxes][3], extent[kUe3MaxBoxes][3];
  if (!GuestBoxes(d, call, boxes, origin, extent, first_box, why)) {
    ++g_box_why[why];
    return;
  }
  ++g_boxes_per_draw[boxes];
  float cam[3];
  for (u32 c = 0; c < 3; ++c)
    cam[c] = std::bit_cast<float>(d.W(0x780 + 5 * 16 + c * 4));  // c5.xyz
  uint64_t h = CensusMix(t_census.hash, boxes);
  for (u32 i = 0; i < boxes; ++i) {
    // Census 11 (2026-12-17): a box's origin drifts ~0.0005-0.004 units frame to frame (its extent is exact), so the
    // floats are rounded before hashing: origin to a 4-unit grid, extent to 2 (UE3 units, cm). Two primitives in one
    // grid cell with the same extent share a key (dup_in_frame counts it).
    // Console run 17 / census 14 (2026-12-17): the origin is camera-relative; VS constant c5.xyz moves with it (UE3's
    // pre-view translation, guessed): origin - c5 is the box in world space.
    for (u32 c = 0; c < 3; ++c)
      h = CensusMix(h, uint64_t(int64_t(std::floor((origin[i][c] - cam[c]) * 0.25f + 0.5f))));
    for (u32 c = 0; c < 3; ++c)
      h = CensusMix(h, uint64_t(int64_t(std::floor(std::fabs(extent[i][c]) * 0.5f + 0.5f))));
    if (log_box)
      RGPU_INFO("[rm] occlusion census: box {} origin ({} {} {}) extent ({} {} {})", first_box + i, origin[i][0],
                origin[i][1], origin[i][2], extent[i][0], extent[i][1], extent[i][2]);
  }
  t_census.hash = h;
  ++t_census.hashed;
  ++g_census_draw_hashed;
}

// queued.cpp, FlushDeferredVertices: a Begin*Vertices draw's data, now copied (the box's world-space corners).
void NoteOcclusionVertices(const u8 *vertices, u32 bytes, const u8 *indices, u32 index_bytes) {
  if (!t_census.open)
    return;
  uint64_t h = CensusMix(t_census.hash, uint64_t(bytes) << 32 | index_bytes);
  for (const auto &[p, n] : {std::pair{vertices, bytes}, std::pair{indices, index_bytes}}) {
    if (!p)
      continue;
    u32 i = 0;
    for (; i + 8 <= n; i += 8) {
      uint64_t v;
      std::memcpy(&v, p + i, 8);
      h = CensusMix(h, v);
    }
    for (; i < n; ++i)
      h = CensusMix(h, p[i]);
  }
  t_census.hash = h;
  ++t_census.hashed;
  ++g_census_draw_hashed;
}
bool g_occlusion_query_open = false;  // render thread: between a BEGIN and its END (draw.cpp keeps such draws)

bool RealOcclusionOn() {
#if defined(PLUME_DEKO3D)
  static const bool on = REXCVAR_GET(gears_occlusion_real) && IsDeko3D();
  return on;
#else
  return false;
#endif
}

namespace {
void OcclusionReportLocked(u32 index) {
#if defined(PLUME_DEKO3D)
  VideoState &s = State();
  if (s.command_list && g_occlusion_pool)
    plume::Deko3DReportCounter(s.command_list, g_occlusion_pool.get(), index, 2);  // DkCounter_SamplesPassed
#else
  (void)index;
#endif
}
}  // namespace

// D3DQuery_Issue(query, flags), on the game's thread, after the game's own: BEGIN (flags bit 2) hands the query a pair
// and queues its first report, END (bit 1) its second; the draws between went into the stream in between (the deferred
// Begin*Vertices ones are flushed first).
void NoteOcclusionIssue(u32 query, u32 flags) {
  if (!RealOcclusionOn())
    return;
  CostScope cost(kCostIssue);
  const u8 *q = GuestPtr<u8>(query);
  if (!q || QueryBe(q + 4) != 9 || !(flags & 3))
    return;
  const u32 device_va = QueryBe(q);
  if (IsRecordingCommandBuffer(device_va))
    return;
  const volatile uint64_t *words = g_occlusion_words.load(std::memory_order_acquire);
  if (!words) {
    if (!g_occlusion_pool_asked.exchange(true)) {
      render_thread::Queue([] {
        VideoState &s = State();
        g_occlusion_pool = s.device ? s.device->createQueryPool(kOcclusionPairs * 2) : nullptr;
#if defined(PLUME_DEKO3D)
        if (g_occlusion_pool)
          g_occlusion_words.store(plume::Deko3DQueryPoolWords(g_occlusion_pool.get()), std::memory_order_release);
#endif
        RGPU_INFO("[gears] occlusion queries: a ring of {} report pairs {} (gears_occlusion_real)", kOcclusionPairs,
                  g_occlusion_pool ? "made" : "NOT made");
      });
    }
    return;
  }
  FlushDeferredVertices(device_va);
  u32 index;
  {
    std::lock_guard lock(g_occlusion_mutex);
    if (flags & 2) {  // BEGIN
      const u32 pair = g_occlusion_next++ % kOcclusionPairs;
      auto *w = const_cast<uint64_t *>(words) + size_t(pair) * 4;  // both reports' value and timestamp words
      w[0] = w[1] = w[2] = w[3] = 0;
      InsertQueryLocked(query) = OcclusionPair{pair, false};
      index = pair * 2;
      if (CensusOn()) {  // remember-me-nx (2026-12-17): census / box history
        PairInfo &pi = g_pair_info[pair];
        CensusDropLocked(pi);
        pi = PairInfo{};
        pi.seq = ++g_occlusion_seq;
        ++g_census[kIssued];
        t_census = CensusOpen{true, query, 0, 0, 0x6A09E667F3BCC908ull};
        g_occlusion_census_open.store(true, std::memory_order_relaxed);
      }
    } else {  // END
      OcclusionPair *entry = FindQueryLocked(query);
      if (!entry || entry->ended)
        return;
      entry->ended = true;
      index = entry->pair * 2 + 1;
      if (CensusOn()) {  // remember-me-nx (2026-12-17): the box identity, and the pair waits for its fold
        PairInfo &pi = g_pair_info[entry->pair];
        const bool whole = t_census.open && t_census.query == query && t_census.draws &&
                           t_census.hashed == t_census.draws;
        const uint64_t frame = CensusFrame();
        pi.key = whole ? (t_census.hash | 1) : 0;
        g_census_draws += t_census.open && t_census.query == query ? t_census.draws : 0;
        if (t_census.open && t_census.query == query && !t_census.draws)
          ++g_census_empty;
        pi.frame = frame;
        pi.pending = true;
        g_fold_fifo.push_back({entry->pair, pi.seq});
        if (!pi.key) {
          ++g_census[kNoIdentity];
        } else if (CensusDiag()) {  // rm_occlusion_lean: g_key_last only feeds the census's gap/dup/moved counts
          const auto [last, inserted] = g_key_last.try_emplace(pi.key, query, frame);
          {
            const uint64_t gap = inserted ? 0 : frame - last->second.second;
            ++g_key_gap[inserted ? 0 : gap <= 4 ? u32(gap) : gap <= 8 ? 5 : gap <= 16 ? 6 : 7];
          }
          if (!inserted) {
            if (last->second.second == frame)
              ++g_census[kDupInFrame];
            if (last->second.first != query)
              ++g_census[kMovedObject];
            last->second = {query, frame};
          }
        }
        t_census.open = false;
        g_occlusion_census_open.store(false, std::memory_order_relaxed);
        CensusPruneLocked(frame);
      }
    }
  }
  const bool begin = (flags & 2) != 0;
  render_thread::Queue([index, begin] {
    OcclusionReportLocked(index);
    g_occlusion_query_open = begin;
  });
}

// The samples GetData reads for an issued query: the GPU's count once both reports are in, else the fallback.
u32 OcclusionSamples(u32 query, u32 fallback) {
  if (!RealOcclusionOn())
    return fallback;
  CostScope cost(kCostGet);
  const volatile uint64_t *words = g_occlusion_words.load(std::memory_order_acquire);
  u32 pair = 0;
  bool have = false;
  // remember-me-nx (2026-12-18, GetData trim): one g_occlusion_mutex hold for the lookup and the census below (it was
  // taken twice a call).
  std::unique_lock lock(g_occlusion_mutex);
  if (const OcclusionPair *entry = FindQueryLocked(query); entry && entry->ended) {
    pair = entry->pair;
    have = true;
  }
  u32 samples = fallback;
  bool in_time = false;
  if (!have || !words) {
    g_occlusion_counts[3].fetch_add(1, std::memory_order_relaxed);
  } else {
    const volatile uint64_t *w = words + size_t(pair) * 4;
    if (w[1] && w[3]) {
      in_time = true;
      const uint64_t a = w[0], b = w[2];
      samples = b >= a ? u32(std::min<uint64_t>(b - a, 0xFFFFFFFFull)) : fallback;
      g_occlusion_counts[samples ? 0 : 1].fetch_add(1, std::memory_order_relaxed);
    } else {
      g_occlusion_counts[2].fetch_add(1, std::memory_order_relaxed);
    }
  }
  // remember-me-nx (2026-12-17): census / box history. The first GetData of an issue is counted; a late one gets the
  // history's verdict (and with rm_occlusion_history 1 a hidden verdict answers 0, on every GetData of that issue).
  if (have && words && CensusOn()) {
    static const bool use_history = REXCVAR_GET(rm_occlusion_history) != 0;
    CensusFoldLocked(words);
    PairInfo &pi = g_pair_info[pair];
    if (!pi.asked) {
      if (in_time) {
        pi.asked = 1;
        ++g_census[kAskedInTime];
        if (!samples)
          ++g_census[kAskedInTimeZero];
      } else {
        pi.asked = 2;
        ++g_census[kAskedLate];
        pi.verdict = CensusVerdictLocked(pi.key, CensusFrame());
        ++g_census[pi.verdict == kVerdictHidden    ? kHistHidden
                   : pi.verdict == kVerdictVisible ? kHistVisible
                   : pi.verdict == kVerdictStale   ? kHistStale
                                                   : kHistUnknown];
        if (use_history && pi.verdict == kVerdictHidden)
          ++g_census[kHistUsed];
      }
    }
    if (use_history && pi.asked == 2 && pi.verdict == kVerdictHidden)
      samples = 0;
  }
  lock.unlock();  // the summary below takes it again itself
  cost.Stop();  // the summary below is not counted
  static std::atomic<uint32_t> calls{0};
  if ((calls.fetch_add(1, std::memory_order_relaxed) + 1) % 5000 == 0) {
    RGPU_INFO("[gears] occlusion queries (gears_occlusion_real), so far: {} answered with the GPU's count ({} of them 0 "
              "samples: culled), {} not in yet (visible), {} without a pair (visible)",
              g_occlusion_counts[0].load() + g_occlusion_counts[1].load(), g_occlusion_counts[1].load(),
              g_occlusion_counts[2].load(), g_occlusion_counts[3].load());
    if (CostOn()) {  // remember-me-nx (2026-12-17, rm_occlusion_cost_timer): cumulative; diff two lines for a window
      uint64_t ns[kCostCount], n[kCostCount];
      for (u32 i = 0; i < kCostCount; ++i) {
        ns[i] = g_cost_ns[i].load(std::memory_order_relaxed);
        n[i] = g_cost_calls[i].load(std::memory_order_relaxed);
      }
      RGPU_INFO("[rm] occlusion cost: frame {} lean {} census {} history {} | draw calls {} us {} | issue calls {} us {} "
                "| getdata calls {} us {} | total us {}",
                CensusFrame(), OcclusionLean() ? 1 : 0, REXCVAR_GET(rm_occlusion_census) ? 1 : 0,
                REXCVAR_GET(rm_occlusion_history), n[kCostDraw], ns[kCostDraw] / 1000, n[kCostIssue],
                ns[kCostIssue] / 1000, n[kCostGet], ns[kCostGet] / 1000,
                (ns[kCostDraw] + ns[kCostIssue] + ns[kCostGet]) / 1000);
    }
    if (CensusOn()) {
      uint64_t c[kCensusCount];
      size_t history = 0, fifo = 0;
      {
        std::lock_guard lock(g_occlusion_mutex);
        std::copy(std::begin(g_census), std::end(g_census), c);
        history = g_history.size();
        fifo = g_fold_fifo.size();
      }
      RGPU_INFO("[rm] occlusion census, so far: frame {} issued {} no_identity {} dup_in_frame {} moved_object {} | "
                "asked in_time {} in_time_zero {} late {} | late later: zero {} nonzero {} never {} | history verdict: "
                "unknown {} stale {} visible {} hidden {} (right {} wrong {}) used {} | folded {} entries {} fifo {} | draws {} hashed {} empty {} | box why notue3 {} nodecl {} noelem {} notf3 {} count {} range {} unreadable {} notfinite {} vs match {} other {}",
                CensusFrame(), c[kIssued], c[kNoIdentity], c[kDupInFrame], c[kMovedObject], c[kAskedInTime],
                c[kAskedInTimeZero], c[kAskedLate], c[kLateZero], c[kLateNonzero], c[kLateNeverIn], c[kHistUnknown],
                c[kHistStale], c[kHistVisible], c[kHistHidden], c[kHistHiddenRight], c[kHistHiddenWrong],
                c[kHistUsed], c[kFolded], history, fifo, g_census_draws, g_census_draw_hashed, g_census_empty, g_box_why[kBoxNotUe3], g_box_why[kBoxNoDecl], g_box_why[kBoxNoElement], g_box_why[kBoxNotFloat3], g_box_why[kBoxCount], g_box_why[kBoxRange], g_box_why[kBoxUnreadable], g_box_why[kBoxNotFinite], g_box_vs_match, g_box_vs_other);
      uint64_t gap[8];
      {
        std::lock_guard lock(g_occlusion_mutex);
        std::copy(std::begin(g_key_gap), std::end(g_key_gap), gap);
      }
      RGPU_INFO("[rm] occlusion census keys: gap new {} 1 {} 2 {} 3 {} 4 {} 5-8 {} 9-16 {} 17-64 {} | boxes/draw 1 {} 2 {} 3 {} "
                "4 {} 5 {} 6 {} 7 {} 8 {}", gap[0], gap[1], gap[2], gap[3], gap[4], gap[5], gap[6], gap[7],
                g_boxes_per_draw[1], g_boxes_per_draw[2], g_boxes_per_draw[3], g_boxes_per_draw[4], g_boxes_per_draw[5],
                g_boxes_per_draw[6], g_boxes_per_draw[7], g_boxes_per_draw[8]);
    }
  }
  return samples;
}

bool AnswerOcclusionQuery(u32 query) {
  if (!banjo::renut_gpu::OcclusionQueriesOn())
    return false;
  u8 *q = GuestPtr<u8>(query);
  if (!q || QueryBe(q + 4) != 9 || !(q[20] & 0x40))
    return false;
  const u32 blocks = std::min<u32>(QueryBe(q + 148), 30);
  // gears-nx (2026-11-20): gears_occlusion_fake_samples, or the GPU's count (gears_occlusion_real).
  static const u32 fake = u32(REXCVAR_GET(gears_occlusion_fake_samples));
  u32 samples = OcclusionSamples(query, fake);
  bool answered = false;
  for (u32 i = 0; i < blocks; ++i) {
    const u32 pointer = QueryBe(q + 28 + 4 * i);
    if (!pointer)
      continue;
    // Every issued query, not only blocks holding the sentinel (under Renut they hold zeros or leftover memory): the
    // reference's answer for every query is 1000 passed.
    u8 *block = GuestPhysicalPtr<u8>(QueryBlockPhysical(pointer));
    std::memset(block, 0, 64);
    QueryLe(block + 0, samples);   // Total_A
    QueryLe(block + 16, samples);  // ZPass_A
    samples = 0;  // gears-nx: the later blocks add nothing (the count is the first block's)
    answered = true;
  }
  if (answered) {
    std::memset(q + 24, 0, 4);
    static uint32_t logged = 0;
    if (logged++ < 4)
      RGPU_INFO("[renut] occlusion query {:08X}: {} block(s) answered with {} samples passed, as the reference's GPU "
                "does (blur_renut_occlusion_queries)", query, blocks, kQueryFakeSamples);
  }
  return answered;
}
}  // namespace renut::gpu::native

// blur-nx (2026-11-10/11, port 76; its key 213): D3DQuery_GetData(query, data, size, flags) at the game's own address:
// the answer above, then the game's GetData (its __imp__), whose result the game gets. Under the emulated renderer the
// game's GetData alone (BANJO_RENUT_HOOK). One line in the hook list: RENUT_D3DQUERY_GETDATA_HOOK(sub_8224CD70);
// (blur-nx's address; the base registers none, see AnswerOcclusionQuery).
#define RENUT_D3DQUERY_GETDATA_HOOK(subroutine)                                                                   \
  REX_IMPORT(__imp__##subroutine, renut_query_get_data_original_##subroutine, u32(u32, u32, u32, u32));          \
  static u32 renut_query_get_data_##subroutine(u32 query, u32 data, u32 size, u32 flags) {                        \
    ::renut::gpu::native::AnswerOcclusionQuery(query);                                                            \
    return renut_query_get_data_original_##subroutine(query, data, size, flags);                                  \
  }                                                                                                               \
  BANJO_RENUT_HOOK(subroutine, renut_query_get_data_##subroutine)

// Render states, by their index in Remember Me's table (0x839E8248).
BANJO_RENUT_HOOK(sub_82C4D678, SetRenderStateHook<10>);
BANJO_RENUT_HOOK(sub_82C4D6E8, SetRenderStateHook<11>);
BANJO_RENUT_HOOK(sub_82C4D6B8, SetRenderStateHook<12>);
BANJO_RENUT_HOOK(sub_82C4CF70, SetRenderStateHook<13>);
BANJO_RENUT_HOOK(sub_82C4CF40, SetRenderStateHook<14>);
BANJO_RENUT_HOOK(sub_82C4CFD8, SetRenderStateHook<15>);
BANJO_RENUT_HOOK(sub_82C4D368, SetRenderStateHook<16>);
BANJO_RENUT_HOOK(sub_82C4D490, SetRenderStateHook<17>);
BANJO_RENUT_HOOK(sub_82C4D0F8, SetRenderStateHook<18>);
BANJO_RENUT_HOOK(sub_82C4D188, SetRenderStateHook<19>);
BANJO_RENUT_HOOK(sub_82C4D068, SetRenderStateHook<20>);
BANJO_RENUT_HOOK(sub_82C4D288, SetRenderStateHook<21>);
BANJO_RENUT_HOOK(sub_82C4D2F8, SetRenderStateHook<22>);
BANJO_RENUT_HOOK(sub_82C4D218, SetRenderStateHook<23>);
BANJO_RENUT_HOOK(sub_82C4CFA0, SetRenderStateHook<24>);
BANJO_RENUT_HOOK(sub_82C4D400, SetRenderStateHook<25>);
BANJO_RENUT_HOOK(sub_82C4D460, SetRenderStateHook<26>);
BANJO_RENUT_HOOK(sub_82C4D720, SetRenderStateHook<27>);
BANJO_RENUT_HOOK(sub_82C4D760, SetRenderStateHook<28>);
BANJO_RENUT_HOOK(sub_82C4D7C8, SetRenderStateHook<29>);
BANJO_RENUT_HOOK(sub_82C4D800, SetRenderStateHook<30>);
BANJO_RENUT_HOOK(sub_82C4D838, SetRenderStateHook<31>);
BANJO_RENUT_HOOK(sub_82C4D798, SetRenderStateHook<32>);
BANJO_RENUT_HOOK(sub_82C4D938, SetRenderStateHook<33>);
BANJO_RENUT_HOOK(sub_82C4D958, SetRenderStateHook<34>);
BANJO_RENUT_HOOK(sub_82C4D978, SetRenderStateHook<35>);
BANJO_RENUT_HOOK(sub_82C4D898, SetRenderStateHook<36>);
BANJO_RENUT_HOOK(sub_82C4D8D0, SetRenderStateHook<37>);
BANJO_RENUT_HOOK(sub_82C4D908, SetRenderStateHook<38>);
BANJO_RENUT_HOOK(sub_82C4D868, SetRenderStateHook<39>);
BANJO_RENUT_HOOK(sub_82C4D998, SetRenderStateHook<40>);
BANJO_RENUT_HOOK(sub_82C4D9B8, SetRenderStateHook<41>);
BANJO_RENUT_HOOK(sub_82C4D9D8, SetRenderStateHook<42>);
BANJO_RENUT_HOOK(sub_82C4D9F8, SetRenderStateHook<43>);
BANJO_RENUT_HOOK(sub_82C4DD40, SetRenderStateHook<44>);
BANJO_RENUT_HOOK(sub_82C4DDA0, SetRenderStateHook<45>);
BANJO_RENUT_HOOK(sub_82C4DD30, SetRenderStateHook<46>);
BANJO_RENUT_HOOK(sub_82C4DDF8, SetRenderStateHook<47>);
BANJO_RENUT_HOOK(sub_82C4DBE0, SetRenderStateHook<48>);
BANJO_RENUT_HOOK(sub_82C4DC10, SetRenderStateHook<49>);
BANJO_RENUT_HOOK(sub_82C4DA50, SetRenderStateHook<50>);
BANJO_RENUT_HOOK(sub_82C4DA68, SetRenderStateHook<51>);
BANJO_RENUT_HOOK(sub_82C4DB30, SetRenderStateHook<52>);
BANJO_RENUT_HOOK(sub_82C4DC30, SetRenderStateHook<53>);
BANJO_RENUT_HOOK(sub_82C4DC70, SetRenderStateHook<54>);
BANJO_RENUT_HOOK(sub_82C4DCB0, SetRenderStateHook<55>);
BANJO_RENUT_HOOK(sub_82C4DCF0, SetRenderStateHook<56>);
BANJO_RENUT_HOOK(sub_82C4E4D0, SetRenderStateHook<57>);
BANJO_RENUT_HOOK(sub_82C4E460, SetRenderStateHook<58>);
BANJO_RENUT_HOOK(sub_82C4E498, SetRenderStateHook<59>);
BANJO_RENUT_HOOK(sub_82C4DE50, SetRenderStateHook<60>);
BANJO_RENUT_HOOK(sub_82C4DE70, SetRenderStateHook<61>);
BANJO_RENUT_HOOK(sub_82C4DE98, SetRenderStateHook<62>);
BANJO_RENUT_HOOK(sub_82C4DEC0, SetRenderStateHook<63>);
BANJO_RENUT_HOOK(sub_82C4DEE8, SetRenderStateHook<64>);
BANJO_RENUT_HOOK(sub_82C4DF10, SetRenderStateHook<65>);
BANJO_RENUT_HOOK(sub_82C4DF38, SetRenderStateHook<66>);
BANJO_RENUT_HOOK(sub_82C4DF60, SetRenderStateHook<67>);
BANJO_RENUT_HOOK(sub_82C4DF80, SetRenderStateHook<68>);
BANJO_RENUT_HOOK(sub_82C4DFA0, SetRenderStateHook<69>);
BANJO_RENUT_HOOK(sub_82C4DFC8, SetRenderStateHook<70>);
BANJO_RENUT_HOOK(sub_82C4DFF0, SetRenderStateHook<71>);
BANJO_RENUT_HOOK(sub_82C4E018, SetRenderStateHook<72>);
BANJO_RENUT_HOOK(sub_82C4E040, SetRenderStateHook<73>);
BANJO_RENUT_HOOK(sub_82C4E068, SetRenderStateHook<74>);
BANJO_RENUT_HOOK(sub_82C4E090, SetRenderStateHook<75>);
BANJO_RENUT_HOOK(sub_82C4E1B0, SetRenderStateHook<76>);
BANJO_RENUT_HOOK(sub_82C4E200, SetRenderStateHook<77>);
BANJO_RENUT_HOOK(sub_82C4E298, SetRenderStateHook<78>);
BANJO_RENUT_HOOK(sub_82C4E330, SetRenderStateHook<79>);
BANJO_RENUT_HOOK(sub_82C4E3C8, SetRenderStateHook<80>);
BANJO_RENUT_HOOK(sub_82C4E508, SetRenderStateHook<81>);
BANJO_RENUT_HOOK(sub_82C4E540, SetRenderStateHook<82>);
BANJO_RENUT_HOOK(sub_82C4E570, SetRenderStateHook<83>);
BANJO_RENUT_HOOK(sub_82C4E598, SetRenderStateHook<84>);
BANJO_RENUT_HOOK(sub_82C4E5C8, SetRenderStateHook<85>);
BANJO_RENUT_HOOK(sub_82C4E5F0, SetRenderStateHook<86>);
BANJO_RENUT_HOOK(sub_82C4E620, SetRenderStateHook<87>);
BANJO_RENUT_HOOK(sub_82C4E650, SetRenderStateHook<88>);
BANJO_RENUT_HOOK(sub_82C4E678, SetRenderStateHook<89>);
BANJO_RENUT_HOOK(sub_82C4E740, SetRenderStateHook<90>);
BANJO_RENUT_HOOK(sub_82C4E770, SetRenderStateHook<91>);
BANJO_RENUT_HOOK(sub_82C4E7A0, SetRenderStateHook<92>);
BANJO_RENUT_HOOK(sub_82C4E7D0, SetRenderStateHook<93>);
BANJO_RENUT_HOOK(sub_82C4E7F0, SetRenderStateHook<94>);
BANJO_RENUT_HOOK(sub_82C4E800, SetRenderStateHook<95>);
BANJO_RENUT_HOOK(sub_82C4E6A8, SetRenderStateHook<96>);
BANJO_RENUT_HOOK(sub_82C4E6D8, SetRenderStateHook<97>);
BANJO_RENUT_HOOK(sub_82C4D598, SetRenderStateHook<98>);
BANJO_RENUT_HOOK(sub_82C4D5D0, SetRenderStateHook<99>);
BANJO_RENUT_HOOK(sub_82C4D648, SetRenderStateHook<100>);

// Sampler states, by their index in Remember Me's table (0x839E8708).
BANJO_RENUT_HOOK(sub_82C4EFA0, SetSamplerStateHook<0>);
BANJO_RENUT_HOOK(sub_82C4EFF0, SetSamplerStateHook<1>);
BANJO_RENUT_HOOK(sub_82C4F040, SetSamplerStateHook<2>);
BANJO_RENUT_HOOK(sub_82C4EF30, SetSamplerStateHook<3>);
BANJO_RENUT_HOOK(sub_82C4E9C8, SetSamplerStateHook<4>);
BANJO_RENUT_HOOK(sub_82C4E820, SetSamplerStateHook<5>);
BANJO_RENUT_HOOK(sub_82C4EB68, SetSamplerStateHook<6>);
BANJO_RENUT_HOOK(sub_82C4ED88, SetSamplerStateHook<7>);
BANJO_RENUT_HOOK(sub_82C4EE30, SetSamplerStateHook<8>);
BANJO_RENUT_HOOK(sub_82C4EC68, SetSamplerStateHook<9>);
BANJO_RENUT_HOOK(sub_82C4EAC8, SetSamplerStateHook<10>);
BANJO_RENUT_HOOK(sub_82C4E920, SetSamplerStateHook<11>);
BANJO_RENUT_HOOK(sub_82C4EBC0, SetSamplerStateHook<12>);
BANJO_RENUT_HOOK(sub_82C4EEB0, SetSamplerStateHook<13>);
BANJO_RENUT_HOOK(sub_82C4F090, SetSamplerStateHook<14>);
BANJO_RENUT_HOOK(sub_82C4ECE0, SetSamplerStateHook<15>);
BANJO_RENUT_HOOK(sub_82C4F0E8, SetSamplerStateHook<16>);
BANJO_RENUT_HOOK(sub_82C4F140, SetSamplerStateHook<17>);
BANJO_RENUT_HOOK(sub_82C4F198, SetSamplerStateHook<18>);
BANJO_RENUT_HOOK(sub_82C4F1F0, SetSamplerStateHook<19>);

BANJO_RENUT_HOOK(sub_82C4C6B0, D3DDevice_SetTexture_hook);  // D3DDevice_SetTexture
BANJO_RENUT_UNHOOKED_HOOK(sub_824A3D40, D3DDevice_SetTexture_hook);
BANJO_RENUT_HOOK(sub_82C4F3C8, D3DDevice_SetStreamSource_hook);  // D3DDevice_SetStreamSource
BANJO_RENUT_HOOK(sub_82C4F4E8, D3DDevice_SetIndices_hook);  // D3DDevice_SetIndices
BANJO_RENUT_UNHOOKED_HOOK(sub_824D4B48, D3DDevice_SetVertexDeclaration_hook);
BANJO_RENUT_HOOK(sub_82C4F348, D3DDevice_SetViewport_hook);  // D3DDevice_SetViewport
BANJO_RENUT_HOOK(sub_82C4CCE0, D3D_SetViewport_hook);  // D3D_SetViewport
BANJO_RENUT_HOOK(sub_82C4F250, D3DDevice_SetScissorRect_hook);  // D3DDevice_SetScissorRect
BANJO_RENUT_HOOK(sub_82C4C9F8, D3D_SetSurfaceClip_hook);  // D3D_SetSurfaceClip
BANJO_RENUT_HOOK(sub_82C4F578, D3DDevice_SetRenderTarget_hook);  // D3DDevice_SetRenderTarget
BANJO_RENUT_HOOK(sub_82C4F908, D3DDevice_SetDepthStencilSurface_hook);  // D3DDevice_SetDepthStencilSurface
BANJO_RENUT_HOOK(sub_82C4C968, D3D_SetSurfaceInfo_hook);  // D3D_SetSurfaceInfo
BANJO_RENUT_UNHOOKED_HOOK(sub_824EFA58, D3DDevice_SetPredication_hook);
BANJO_RENUT_UNHOOKED_HOOK_SHARED(sub_826411C0, D3DDevice_SetCommandBufferPredication_hook);
BANJO_RENUT_HOOK(sub_82C59350, D3DDevice_SetShaderGPRAllocation_hook);  // D3DDevice_SetShaderGPRAllocation
BANJO_RENUT_HOOK(sub_82C58A20, D3D_CleanupGprAllocationSetup_hook);  // D3D_CleanupGprAllocationSetup
BANJO_RENUT_HOOK(sub_82C5A690, D3DDevice_SetScreenExtentQueryMode_hook);  // D3DDevice_SetScreenExtentQueryMode
BANJO_RENUT_UNHOOKED_HOOK(sub_824D0488, D3DDevice_UnsetAll_hook);
BANJO_RENUT_UNHOOKED_HOOK(sub_82C4A670, D3D_ResetAllState_hook);  // D3D_ResetAllState (label inside sub_82C4A470)
BANJO_RENUT_HOOK(sub_82C59A70, D3D_InvalidateConstants_hook);  // D3D_InvalidateConstants
BANJO_RENUT_HOOK(sub_82C52F18, D3DDevice_BlockUntilIdle_hook);  // D3DDevice_BlockUntilIdle
BANJO_RENUT_UNHOOKED_HOOK(sub_82636EC8, D3DDevice_SetRenderTarget_hook);
BANJO_RENUT_UNHOOKED_HOOK(sub_82636ED0, D3DDevice_GetRenderTarget_hook);
BANJO_RENUT_UNHOOKED_HOOK(sub_82636F10, D3DDevice_GetDepthStencilSurface_hook);
BANJO_RENUT_UNHOOKED_HOOK(sub_82636E40, D3DDevice_GetStreamSource_hook);
BANJO_RENUT_UNHOOKED_HOOK(sub_82244B18, D3DDevice_GetViewport_hook);
BANJO_RENUT_UNHOOKED_HOOK(sub_826370E8, D3DDevice_SetClipPlane_hook);
BANJO_RENUT_UNHOOKED_HOOK(sub_82637138, D3DDevice_SetVertexFetchConstant_hook);
BANJO_RENUT_UNHOOKED_HOOK(sub_824D4470, D3DDevice_SetVertexShaderConstantB_hook);
BANJO_RENUT_UNHOOKED_HOOK(sub_824D44D0, D3DDevice_SetPixelShaderConstantB_hook);
BANJO_RENUT_UNHOOKED_HOOK(sub_826374B0, D3DDevice_SetVertexShaderConstantI_hook);
BANJO_RENUT_UNHOOKED_HOOK(sub_82637500, D3DDevice_SetPixelShaderConstantI_hook);
BANJO_RENUT_UNHOOKED_HOOK(sub_8263ED90, D3DDevice_EndIndexedVertices_hook);
// Remember Me's D3DQuery_GetData (sub_82C5A330: r3 = query, r4 = data):
BANJO_RENUT_HOOK_RAW(sub_82C5A330) {
  ::renut::gpu::native::AnswerOcclusionQuery(ctx.r3.u32);
  __imp__sub_82C5A330(ctx, base);
}
// gears-nx (2026-11-20, gears_occlusion_real): D3DQuery_Issue (Remember Me's sub_82C5A080: the device at query +0,
// flags bit 2 BEGIN, bit 1 END: rlwinm. r11,r4,0,30,30 / clrlwi. r11,r4,31), the game's own first, then the query's
// report into the render thread's stream. Gears-NX state.cpp:709-717 (its sub_82242AC0), in the raw form of the
// GetData hook above.
BANJO_RENUT_HOOK_RAW(sub_82C5A080) {
  const u32 query = ctx.r3.u32, flags = ctx.r4.u32;
  __imp__sub_82C5A080(ctx, base);
  ::renut::gpu::native::NoteOcclusionIssue(query, flags);
}

// Render state getters (0x839E8248, field 0).
BANJO_RENUT_HOOK(sub_82C4D6B0, GetRenderStateHook<10>);
BANJO_RENUT_HOOK(sub_82C4D710, GetRenderStateHook<11>);
BANJO_RENUT_HOOK(sub_82C4D6D8, GetRenderStateHook<12>);
BANJO_RENUT_HOOK(sub_82C4CF90, GetRenderStateHook<13>);
BANJO_RENUT_HOOK(sub_82C4CF60, GetRenderStateHook<14>);
BANJO_RENUT_HOOK(sub_82C4D058, GetRenderStateHook<15>);
BANJO_RENUT_HOOK(sub_82C4D3F0, GetRenderStateHook<16>);
BANJO_RENUT_HOOK(sub_82C4D528, GetRenderStateHook<17>);
BANJO_RENUT_HOOK(sub_82C4D178, GetRenderStateHook<18>);
BANJO_RENUT_HOOK(sub_82C4D208, GetRenderStateHook<19>);
BANJO_RENUT_HOOK(sub_82C4D0E8, GetRenderStateHook<20>);
BANJO_RENUT_HOOK(sub_82C4D2E8, GetRenderStateHook<21>);
BANJO_RENUT_HOOK(sub_82C4D358, GetRenderStateHook<22>);
BANJO_RENUT_HOOK(sub_82C4D278, GetRenderStateHook<23>);
BANJO_RENUT_HOOK(sub_82C4CFC8, GetRenderStateHook<24>);
BANJO_RENUT_HOOK(sub_82C4D438, GetRenderStateHook<25>);
BANJO_RENUT_HOOK(sub_82C4D480, GetRenderStateHook<26>);
BANJO_RENUT_HOOK(sub_82C4D758, GetRenderStateHook<27>);
BANJO_RENUT_HOOK(sub_82C4D788, GetRenderStateHook<28>);
BANJO_RENUT_HOOK(sub_82C4D7F0, GetRenderStateHook<29>);
BANJO_RENUT_HOOK(sub_82C4D828, GetRenderStateHook<30>);
BANJO_RENUT_HOOK(sub_82C4D858, GetRenderStateHook<31>);
BANJO_RENUT_HOOK(sub_82C4D7B8, GetRenderStateHook<32>);
BANJO_RENUT_HOOK(sub_82C4D950, GetRenderStateHook<33>);
BANJO_RENUT_HOOK(sub_82C4D970, GetRenderStateHook<34>);
BANJO_RENUT_HOOK(sub_82C4D990, GetRenderStateHook<35>);
BANJO_RENUT_HOOK(sub_82C4D8C0, GetRenderStateHook<36>);
BANJO_RENUT_HOOK(sub_82C4D8F8, GetRenderStateHook<37>);
BANJO_RENUT_HOOK(sub_82C4D928, GetRenderStateHook<38>);
BANJO_RENUT_HOOK(sub_82C4D888, GetRenderStateHook<39>);
BANJO_RENUT_HOOK(sub_82C4D9B0, GetRenderStateHook<40>);
BANJO_RENUT_HOOK(sub_82C4D9D0, GetRenderStateHook<41>);
BANJO_RENUT_HOOK(sub_82C4D9F0, GetRenderStateHook<42>);
BANJO_RENUT_HOOK(sub_82C4DA40, GetRenderStateHook<43>);
BANJO_RENUT_HOOK(sub_82C4DD90, GetRenderStateHook<44>);
BANJO_RENUT_HOOK(sub_82C4DDE8, GetRenderStateHook<45>);
BANJO_RENUT_HOOK(sub_82C4DD38, GetRenderStateHook<46>);
BANJO_RENUT_HOOK(sub_82C4DE40, GetRenderStateHook<47>);
BANJO_RENUT_HOOK(sub_82C4DC00, GetRenderStateHook<48>);
BANJO_RENUT_HOOK(sub_82C4DC28, GetRenderStateHook<49>);
BANJO_RENUT_HOOK(sub_82C4DA60, GetRenderStateHook<50>);
BANJO_RENUT_HOOK(sub_82C4DB10, GetRenderStateHook<51>);
BANJO_RENUT_HOOK(sub_82C4DBD0, GetRenderStateHook<52>);
BANJO_RENUT_HOOK(sub_82C4DC68, GetRenderStateHook<53>);
BANJO_RENUT_HOOK(sub_82C4DCA8, GetRenderStateHook<54>);
BANJO_RENUT_HOOK(sub_82C4DCE8, GetRenderStateHook<55>);
BANJO_RENUT_HOOK(sub_82C4DD28, GetRenderStateHook<56>);
BANJO_RENUT_HOOK(sub_82C4E4F8, GetRenderStateHook<57>);
BANJO_RENUT_HOOK(sub_82C4E488, GetRenderStateHook<58>);
BANJO_RENUT_HOOK(sub_82C4E4C0, GetRenderStateHook<59>);
BANJO_RENUT_HOOK(sub_82C4E0B0, GetRenderStateHook<60>);
BANJO_RENUT_HOOK(sub_82C4E0C0, GetRenderStateHook<61>);
BANJO_RENUT_HOOK(sub_82C4E0D0, GetRenderStateHook<62>);
BANJO_RENUT_HOOK(sub_82C4E0E0, GetRenderStateHook<63>);
BANJO_RENUT_HOOK(sub_82C4E0F0, GetRenderStateHook<64>);
BANJO_RENUT_HOOK(sub_82C4E100, GetRenderStateHook<65>);
BANJO_RENUT_HOOK(sub_82C4E110, GetRenderStateHook<66>);
BANJO_RENUT_HOOK(sub_82C4E120, GetRenderStateHook<67>);
BANJO_RENUT_HOOK(sub_82C4E130, GetRenderStateHook<68>);
BANJO_RENUT_HOOK(sub_82C4E140, GetRenderStateHook<69>);
BANJO_RENUT_HOOK(sub_82C4E150, GetRenderStateHook<70>);
BANJO_RENUT_HOOK(sub_82C4E160, GetRenderStateHook<71>);
BANJO_RENUT_HOOK(sub_82C4E170, GetRenderStateHook<72>);
BANJO_RENUT_HOOK(sub_82C4E180, GetRenderStateHook<73>);
BANJO_RENUT_HOOK(sub_82C4E190, GetRenderStateHook<74>);
BANJO_RENUT_HOOK(sub_82C4E1A0, GetRenderStateHook<75>);
BANJO_RENUT_HOOK(sub_82C4E1F0, GetRenderStateHook<76>);
BANJO_RENUT_HOOK(sub_82C4E290, GetRenderStateHook<77>);
BANJO_RENUT_HOOK(sub_82C4E328, GetRenderStateHook<78>);
BANJO_RENUT_HOOK(sub_82C4E3C0, GetRenderStateHook<79>);
BANJO_RENUT_HOOK(sub_82C4E458, GetRenderStateHook<80>);
BANJO_RENUT_HOOK(sub_82C4E530, GetRenderStateHook<81>);
BANJO_RENUT_HOOK(sub_82C4E560, GetRenderStateHook<82>);
BANJO_RENUT_HOOK(sub_82C4E590, GetRenderStateHook<83>);
BANJO_RENUT_HOOK(sub_82C4E5B8, GetRenderStateHook<84>);
BANJO_RENUT_HOOK(sub_82C4E5E8, GetRenderStateHook<85>);
BANJO_RENUT_HOOK(sub_82C4E618, GetRenderStateHook<86>);
BANJO_RENUT_HOOK(sub_82C4E648, GetRenderStateHook<87>);
BANJO_RENUT_HOOK(sub_82C4E670, GetRenderStateHook<88>);
BANJO_RENUT_HOOK(sub_82C4E6A0, GetRenderStateHook<89>);
BANJO_RENUT_HOOK(sub_82C4E760, GetRenderStateHook<90>);
BANJO_RENUT_HOOK(sub_82C4E790, GetRenderStateHook<91>);
BANJO_RENUT_HOOK(sub_82C4E7C0, GetRenderStateHook<92>);
BANJO_RENUT_HOOK(sub_82C4E7E8, GetRenderStateHook<93>);
BANJO_RENUT_HOOK(sub_82C4E7F8, GetRenderStateHook<94>);
BANJO_RENUT_HOOK(sub_82C4E810, GetRenderStateHook<95>);
BANJO_RENUT_HOOK(sub_82C4E6C8, GetRenderStateHook<96>);
BANJO_RENUT_HOOK(sub_82C4E730, GetRenderStateHook<97>);
BANJO_RENUT_HOOK(sub_82C4D5C0, GetRenderStateHook<98>);
BANJO_RENUT_HOOK(sub_82C4D610, GetRenderStateHook<99>);
BANJO_RENUT_HOOK(sub_82C4D668, GetRenderStateHook<100>);

// Sampler state getters (0x839E8708, field 0).
BANJO_RENUT_HOOK(sub_82C4EFD8, GetSamplerStateHook<0>);
BANJO_RENUT_HOOK(sub_82C4F028, GetSamplerStateHook<1>);
BANJO_RENUT_HOOK(sub_82C4F078, GetSamplerStateHook<2>);
BANJO_RENUT_HOOK(sub_82C4EF78, GetSamplerStateHook<3>);
BANJO_RENUT_HOOK(sub_82C4EA90, GetSamplerStateHook<4>);
BANJO_RENUT_HOOK(sub_82C4E8E8, GetSamplerStateHook<5>);
BANJO_RENUT_HOOK(sub_82C4EBA8, GetSamplerStateHook<6>);
BANJO_RENUT_HOOK(sub_82C4EDE8, GetSamplerStateHook<7>);
BANJO_RENUT_HOOK(sub_82C4EEA0, GetSamplerStateHook<8>);
BANJO_RENUT_HOOK(sub_82C4ECD0, GetSamplerStateHook<9>);
BANJO_RENUT_HOOK(sub_82C4EB58, GetSamplerStateHook<10>);
BANJO_RENUT_HOOK(sub_82C4E9B8, GetSamplerStateHook<11>);
BANJO_RENUT_HOOK(sub_82C4EC58, GetSamplerStateHook<12>);
BANJO_RENUT_HOOK(sub_82C4EF20, GetSamplerStateHook<13>);
BANJO_RENUT_HOOK(sub_82C4F0D0, GetSamplerStateHook<14>);
BANJO_RENUT_HOOK(sub_82C4ED40, GetSamplerStateHook<15>);
BANJO_RENUT_HOOK(sub_82C4F128, GetSamplerStateHook<16>);
BANJO_RENUT_HOOK(sub_82C4F180, GetSamplerStateHook<17>);
BANJO_RENUT_HOOK(sub_82C4F1D8, GetSamplerStateHook<18>);
BANJO_RENUT_HOOK(sub_82C4F238, GetSamplerStateHook<19>);

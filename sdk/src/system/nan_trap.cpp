// Remember Me (2026-12-10, playbooks/ESCALATE.md step 2): where does the combat audio NaN come from?
// debug_nan_trap (PC x64 only, off by default): every guest thread runs with the SSE "invalid operation" exception
// unmasked. A vectored handler records each instruction that creates a NaN (address, first time, thread, count), then
// lets it finish exactly as before: IM masked, one single step, IM unmasked again. Only NaN creation traps (0/0,
// inf-inf, 0*inf, sqrt of a negative, a signalling NaN operand); a quiet NaN passing through an add does not, and the
// compiler's float compares are quiet (ucomiss). NanTrapReport logs the table (module + offset, for llvm-symbolizer).
// No reference port had a NaN trap (searched references\ for MXCSR unmasking, STATUS_FLOAT_*, "nan trap").

#include <rex/cvar.h>
#include <rex/logging.h>

#include <atomic>
#include <cstdint>

REXCVAR_DEFINE_BOOL(debug_nan_trap, false, "Debug",
                    "PC x64: trap and log the instructions that create a NaN in guest threads (slow when they are many)");

#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace rex::system {
namespace {

struct Site {
  std::atomic<uint64_t> rip{0};
  std::atomic<uint32_t> count{0};
  uint64_t first_ms = 0;
  uint32_t first_tid = 0;
  uint32_t mxcsr = 0;
};
constexpr uint32_t kSites = 1024;
Site g_sites[kSites];
std::atomic<uint32_t> g_overflow{0};
std::atomic<bool> g_installed{false};
uint64_t g_start_ms = 0;
thread_local bool t_rearm = false;

constexpr uint32_t kIM = 1u << 7;   // invalid-operation mask
constexpr uint32_t kFlags = 0x3Fu;  // sticky exception flags
constexpr uint32_t kTF = 0x100u;

void Record(uint64_t rip, uint32_t mxcsr) {
  uint32_t h = uint32_t((rip >> 2) * 2654435761u) % kSites;
  for (uint32_t probe = 0; probe < kSites; ++probe, h = (h + 1) % kSites) {
    Site& s = g_sites[h];
    uint64_t cur = s.rip.load(std::memory_order_acquire);
    if (cur == rip) {
      s.count.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    if (cur == 0) {
      uint64_t expected = 0;
      if (s.rip.compare_exchange_strong(expected, rip, std::memory_order_acq_rel)) {
        s.first_ms = GetTickCount64() - g_start_ms;
        s.first_tid = GetCurrentThreadId();
        s.mxcsr = mxcsr;
        s.count.fetch_add(1, std::memory_order_relaxed);
        return;
      }
      if (expected == rip) {
        s.count.fetch_add(1, std::memory_order_relaxed);
        return;
      }
    }
  }
  g_overflow.fetch_add(1, std::memory_order_relaxed);
}

LONG CALLBACK Handler(EXCEPTION_POINTERS* ep) {
  const DWORD code = ep->ExceptionRecord->ExceptionCode;
  CONTEXT* c = ep->ContextRecord;
  if (code == STATUS_FLOAT_MULTIPLE_TRAPS || code == STATUS_FLOAT_INVALID_OPERATION) {
    Record(c->Rip, c->MxCsr);
    // Re-run the instruction masked (it then gives the default NaN, as without the trap), trap after it to unmask.
    c->MxCsr = (c->MxCsr | kIM) & ~kFlags;
    c->FltSave.MxCsr = c->MxCsr;
    c->EFlags |= kTF;
    t_rearm = true;
    return EXCEPTION_CONTINUE_EXECUTION;
  }
  if (code == EXCEPTION_SINGLE_STEP && t_rearm) {
    t_rearm = false;
    c->MxCsr = (c->MxCsr & ~kIM) & ~kFlags;
    c->FltSave.MxCsr = c->MxCsr;
    c->EFlags &= ~kTF;
    return EXCEPTION_CONTINUE_EXECUTION;
  }
  return EXCEPTION_CONTINUE_SEARCH;
}

}  // namespace

uint32_t NanTrapAdjustCsr(uint32_t csr) {
  if (!REXCVAR_GET(debug_nan_trap)) return csr;
  bool expected = false;
  if (g_installed.compare_exchange_strong(expected, true)) {
    g_start_ms = GetTickCount64();
    AddVectoredExceptionHandler(1, Handler);
    REXLOG_WARN("[nan trap] on: guest threads run with the SSE invalid-operation exception unmasked");
  }
  return (csr & ~kIM) & ~kFlags;
}

void NanTrapReport(const char* why) {
  if (!g_installed.load()) return;
  const uint64_t now = GetTickCount64() - g_start_ms;
  uint32_t used = 0;
  for (uint32_t i = 0; i < kSites; ++i) used += g_sites[i].rip.load() != 0;
  REXLOG_WARN("[nan trap] report ({}) at {} ms: {} sites, {} not recorded (table full)", why, now, used,
              g_overflow.load());
  for (uint32_t i = 0; i < kSites; ++i) {
    const Site& s = g_sites[i];
    const uint64_t rip = s.rip.load();
    if (!rip) continue;
    HMODULE mod = nullptr;
    char name[MAX_PATH] = "?";
    uint64_t off = rip;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(rip), &mod) && mod) {
      GetModuleFileNameA(mod, name, MAX_PATH);
      off = rip - reinterpret_cast<uint64_t>(mod);
    }
    const char* base = name;
    for (const char* p = name; *p; ++p)
      if (*p == '\\' || *p == '/') base = p + 1;
    REXLOG_WARN("[nan trap] site {}+0x{:X} first {} ms tid {} count {} mxcsr {:04X}", base, off, s.first_ms,
                s.first_tid, s.count.load(), s.mxcsr);
  }
}

}  // namespace rex::system

#else

namespace rex::system {
uint32_t NanTrapAdjustCsr(uint32_t csr) { return csr; }
void NanTrapReport(const char*) {}
}  // namespace rex::system

#endif

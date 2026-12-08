// remember-me-nx (2026-12-08): test play (playbooks\PLAN.md, "Test play: god mode"). Off by default; only test settings
// turn these on, never a release. The game's own debug switches, which its debug menu (sub_82C243B0) sets: the fight
// manager is the guest pointer at 0x83A83374, its flag word at +108.
// Pattern: references/ArmyOfTwoRecompilation/aot/src/cheats.cpp:211 (SetGodFlag) and :228 (Tick).
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>

#include <atomic>
#include <cstdint>

REXCVAR_DEFINE_BOOL(rm_test_god_mode, false, "RememberMe/Test",
                    "Test runs only: the game's own GodMod switch (hits take no health)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(rm_test_one_hit, false, "RememberMe/Test",
                    "Test runs only: the game's own OneAttackKiller switch. Not for picture pairs or speed numbers")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(rm_test_log_damage, false, "RememberMe/Test",
                    "Test runs only: log the first 400 calls of the function that takes health (82BFEE98)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_82BFEE98);

namespace {
constexpr uint32_t kFightManagerPointer = 0x83A83374u;
constexpr uint32_t kFightFlags = 108;
constexpr uint32_t kGodMod = 0x02000000u;           // read by sub_82BFEE98
constexpr uint32_t kOneAttackKiller = 0x00040000u;  // read by sub_82B22288
constexpr uint32_t kPawnHealth = 892;

uint32_t Load(uint8_t* base, uint32_t address) {
  return __builtin_bswap32(__atomic_load_n(reinterpret_cast<uint32_t*>(base + address), __ATOMIC_RELAXED));
}
}  // namespace

// Every frame, from D3DDevice_Swap. That may not be the game thread, so the bits go in with an atomic OR: no other bit
// can be lost, and bits the game drops are back a frame later.
void RmTestPlayTick(uint8_t* base) {
  static const uint32_t wanted =
      (REXCVAR_GET(rm_test_god_mode) ? kGodMod : 0u) | (REXCVAR_GET(rm_test_one_hit) ? kOneAttackKiller : 0u);
  if (!wanted) return;
  const uint32_t manager = Load(base, kFightManagerPointer);
  if (!manager) return;  // before the first level
  const uint32_t flags = Load(base, manager + kFightFlags);
  if ((flags & wanted) == wanted) return;
  __atomic_fetch_or(reinterpret_cast<uint32_t*>(base + manager + kFightFlags), __builtin_bswap32(wanted),
                    __ATOMIC_RELAXED);
  static std::atomic<uint32_t> last{0};
  if (last.exchange(manager) != manager)
    REXLOG_INFO("[rm test] fight manager {:08X}: flags {:08X}, set {:08X} (god mode {}, one hit {})", manager, flags,
                wanted, (wanted & kGodMod) != 0, (wanted & kOneAttackKiller) != 0);
}

REX_HOOK_RAW(sub_82BFEE98) {
  static const bool log = REXCVAR_GET(rm_test_log_damage);
  if (!log) {
    __imp__sub_82BFEE98(ctx, base);
    return;
  }
  const uint32_t pawn = ctx.r3.u32;
  const int32_t amount = ctx.r4.s32;
  const int32_t before = int32_t(Load(base, pawn + kPawnHealth));
  __imp__sub_82BFEE98(ctx, base);
  static std::atomic<uint32_t> lines{0};
  if (lines.fetch_add(1) < 400)
    REXLOG_INFO("[rm test] damage: pawn {:08X} (class {:08X}) amount {}, health {} -> {}", pawn, Load(base, pawn), amount,
                before, int32_t(Load(base, pawn + kPawnHealth)));
}

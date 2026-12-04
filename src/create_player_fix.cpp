// create-a-pro "Apply Changes and Continue" soft-lock (github issue #4).
//
// the create-player manager (singleton at 0x83CFB4DC) runs one job at a time: mode at +12, busy byte
// at +4, stage at +1472. stage 0 of modes 2-8 and 10-13 won't start until byte +10 is set (and +8/+9
// are clear), which commands 5/6 (sub_836270A0) turn on and off. when a job finishes the manager
// posts {8, mode}; two queued subscribers answer it:
//   main thread (sub_83367B18): {6, 14}            clear +10
//   frontend thread (sub_82A7F780): {5, 14}, {0, 8} set +10, start mode 8 (the card capture)
// the game relies on the main thread's answer landing first. on a 360 the frontend's script is slow
// enough that it does; recompiled it answers within a few ms, before the main thread's next pump, so
// the queue reads {5} {0,8} {6} and mode 8 waits on +10 forever.
//
// a disable that arrives while a job is queued but hasn't left stage 0 is the late answer to the job
// before it, so drop it. in the 360's order it always arrives with the manager idle (+4 == 0). the
// create-player screen's own disable (sub_8299C7B8) also arrives idle, checked through a whole
// enter / discard / apply / back out run. only mode 8 is known to get stuck; 10-13 are left alone.

#include <cstdint>
#include <cstring>

#include <rex/ppc.h>
#include <rex/ppc/func.h>

REX_EXTERN(__imp__sub_836270A0);

namespace {

constexpr uint32_t kManagerPtr = 0x83CFB4DC;

uint32_t L32(const uint8_t* base, uint32_t a) {
  uint32_t v;
  std::memcpy(&v, base + a, 4);
  return __builtin_bswap32(v);
}

bool StaleDisable(const uint8_t* base, uint32_t cmd) {
  if (L32(base, cmd) != 6) return false;
  const uint32_t mgr = L32(base, kManagerPtr);
  if (!mgr) return false;
  const uint32_t mode = L32(base, mgr + 12);
  return base[mgr + 4] != 0 && mode >= 2 && mode <= 8 && L32(base, mgr + 1472) == 0;
}

}  // namespace

extern "C" REX_FUNC(sub_836270A0) {
  if (StaleDisable(base, ctx.r3.u32)) return;
  __imp__sub_836270A0(ctx, base);
}

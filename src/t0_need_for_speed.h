
#ifndef __T0_NEED_FOR_SPEED_H
#define __T0_NEED_FOR_SPEED_H 1


#include "daisy_seed.h"


// Defaulted here so that FIX_SYSCFG_CLK is always a usable *value* and not
// merely something '#if' can cope with.  Without this, a plain build leaves
// the symbol undefined -- which '#if' happily treats as 0, but which is a
// hard error the moment you try to pass it as an argument.  With it, the
// call site is just:
//     initDaisyMaxSpeed( hardware, FIX_SYSCFG_CLK );
//
//   ./build.sh clean && ./build.sh                                -> defect
//   ./build.sh clean && ./build.sh EXTRA_DEFS=-DFIX_SYSCFG_CLK=1  -> remedy
#ifndef FIX_SYSCFG_CLK
#define FIX_SYSCFG_CLK 0
#endif


// try to init the board at maximum speed supported by the mcu.  maybe with the fix included.
bool initDaisyMaxSpeed( daisy::DaisySeed& hardware, bool bWithFix );

#endif

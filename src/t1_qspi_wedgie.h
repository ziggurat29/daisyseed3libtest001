
#ifndef __T1_QSPI_WEDGIE_H
#define __T1_QSPI_WEDGIE_H 1

#include "daisy_seed.h"


// ---- which build is this? --------------------------------------------------
//
// FIX_QSPI_WEDGIE selects defect vs remedy, so that a proof and its fix are
// the same source built twice rather than an edit in between.  Run
// './build.sh clean' first, since changing a -D does not by itself invalidate
// the objects:
//   ./build.sh clean && ./build.sh                                -> defect
//   ./build.sh clean && ./build.sh EXTRA_DEFS=-DFIX_QSPI_WEDGIE=1 -> remedy
#ifndef FIX_QSPI_WEDGIE
#define FIX_QSPI_WEDGIE 0
#endif


// ES0392 2.7.5 can be reached by three different kinds of access, and they are
// not equally interesting, so pick one.  All three touch the last byte exactly
// twice -- measured, one touch alone is survivable, so two is the minimum that
// proves anything -- and all three then hand off to the same victim read.
//
//   SINGLE    Non-burst byte and word reads, D-cache off.  The literal wording
//             of the erratum.  Documents the symptom; not how real code gets
//             here.
//
//   BURST     Two ordinary 32-byte copies out of the last line, D-cache off,
//             so every access goes to the bus on its own account rather than
//             as a line fill.
//
//   LINEFILL  Two ordinary 16-byte copies from the end of the device, with the
//             D-cache left exactly as libDaisy sets it up.  Each copy misses,
//             each miss is serviced as a 32-byte line fill, and each line fill
//             is a burst ending on the last byte.  The default, because it is
//             what out-of-the-box code actually does.
//
// Select at build time, e.g.:
//   ./build.sh clean && ./build.sh EXTRA_DEFS=-DWEDGE_CASES=WEDGE_CASE_BURST
#define WEDGE_CASE_SINGLE   (1u << 0)
#define WEDGE_CASE_BURST    (1u << 1)
#define WEDGE_CASE_LINEFILL (1u << 2)

#ifndef WEDGE_CASES
#define WEDGE_CASES WEDGE_CASE_LINEFILL
#endif

// Measured, and the reason this is a hard error rather than a suggestion: the
// first access that reaches the last byte poisons the bus, and the transaction
// AFTER it is the one that never completes.  So whatever runs second measures
// the wreckage left by the first and tells you nothing about itself.  One case
// per build, or the numbers are fiction.
#if (WEDGE_CASES) != 0 && ((WEDGE_CASES) & ((WEDGE_CASES) - 1u)) != 0
#error "pick exactly one WEDGE_CASE_*: the first one poisons the bus for the rest"
#endif


// ---- test variables specially placed to survive a reset -----------------
// the test jig uses these to convey info across warm boots

// skid marks if we are rebooting after wedging the bus; the test will clear
// this up if it exited safely and the mark will be left otherwise
#define QSPI_WEDGE_MARK 0x08675309
extern volatile uint32_t g_nWedgeMark;

// Which case was in flight.  And interesting finding was that the AXI bus stall
// did not preclude the MCU from servicing HAL_SYSTICK_IRQHandler out of cache
// and so the PC, when locked, did not point to the offending code, but rather
// to the ISR, which was the last thing successfully running before returning
// to wherever it was and being wedged fer real.
// So we leave a breadcrumb in ram.
extern volatile uint32_t g_nWedgeCase;

// Whatever the case managed to read before it died, if anything:
//
//   [0..2]  readings taken by the selected case.  SINGLE fills all three
//           (line base, last word, last byte); BURST and LINEFILL fill the
//           first two with a checksum per pass.
//   [3]     the victim -- one byte read from 0x90000000, the FIRST byte of
//           the device, taken after the case has finished.  In the SINGLE
//           build this is the access that dies, which is the whole point: it
//           is eight megabytes from the erratum's byte and entirely
//           blameless.  In the copy-shaped builds the stall lands inside the
//           second copy, so this is never reached and result[1] is the word
//           to look at instead.
//
// Measured on the defect build, by case:
//   SINGLE    20 | 003a557a | 00 | deadbeef   <- the victim read never returned
//   BURST     7adaa090 | deadbeef | ...       <- the second copy never returned
//   LINEFILL  0007a090 | deadbeef | ...       <- ditto
//
// Left at WEDGE_UNREACHED so that 'we never got that far' stays
// distinguishable from a genuine reading of zero -- which matters here,
// because zero is the expected result for the last byte.
#define WEDGE_UNREACHED 0xDEADBEEF

extern volatile uint32_t g_nWedgeResult[4];


// Runs the selected case.  Returns false if we wedged: either on the previous
// boot, which we detect from the mark and then decline to repeat, or just now,
// in which case you will never see the return value because we do not come
// back.
bool wedgeMyQSPI(uint32_t nCases, bool bWithFix);

#endif

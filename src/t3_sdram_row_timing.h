#ifndef __T3_SDRAM_ROW_TIMING_H
#define __T3_SDRAM_ROW_TIMING_H 1

#include "daisy_seed.h"


// ---------------------------------------------------------------------------
// Build-time choice.  Same arrangement as t2
#ifndef FIX_SDRAM_ROW_TIMING
#define FIX_SDRAM_ROW_TIMING 0
#endif


// ---------------------------------------------------------------------------
// The two numbers under test, in SDCLK cycles (not in HAL units -- the HAL's
// RPDelay/RCDDelay are the same count, but the HAL subtracts one before it
// reaches the register, so a cycle count is the appropriate unit here).
//
// The fitted part asks for tRP = tRCD = 18 ns, and SDCLK is 100 MHz, so 1.8
// cycles rounds up to 2 for both.  libDaisy ships 16 and 10.
//
// TRP defaults to that 2.  TRCD defaults to 3. 3 is measurably FASTER than 2
// on this controller, because asking for 2 trips an FMC clamp that silently
// gives you 4.
//
// Overridable so the bench can revisit the corners by hand:
//   2,3  the measured optimum, and what the fix programs
//   2,2  the naive datasheet answer; about 5% slower than 2,3
//   2,4  identical to 2,2, which is the tell that 2,2 is being clamped
#ifndef SDRAM_ROW_TRP_CYCLES
#define SDRAM_ROW_TRP_CYCLES 2u
#endif

#ifndef SDRAM_ROW_TRCD_CYCLES
#define SDRAM_ROW_TRCD_CYCLES 3u
#endif

// Write recovery, in SDCLK cycles.  0 means 'leave libDaisy's value alone',
// which is what the fix does and what you want.
//
// It is a knob only because TWR is what drives the clamp above, so being able
// to move it is how you prove the clamp is the mechanism rather than an
// inference from the manual.  **DO NOT SHIP** a change to it: 2 looks legal
// from the datasheet alone (tWR is 15 ns) and breaks one of RM0433's internal
// consistency rules.
#ifndef SDRAM_ROW_TWR_CYCLES
#define SDRAM_ROW_TWR_CYCLES 0u
#endif


// ---------------------------------------------------------------------------
// Tweaks
//
// SDRAM_ROW_SWEEP_KB sizes the arena, and 1 MB is the interesting size for a
// reason beyond beating the 16 KB cache.  Per RM0433 Table 162, a 32-bit bus
// with a 9-bit column puts the column in ADDR[10:2], the row in ADDR[23:11]
// and the internal bank in ADDR[25:24].  So one row spans exactly 2 KB, and
// the bank index does not move until you cross 16 MB.  A 1 MB arena is
// therefore 512 consecutive rows of bank 0 and nothing else, which is what
// lets the row-crossing pattern below be a *deterministic* worst case rather
// than a statistical one: no bank interleaving can come to the rescue.
#ifndef SDRAM_ROW_SWEEP_KB
#define SDRAM_ROW_SWEEP_KB 1024u
#endif

// How many times the row-crossing pattern walks those 512 rows.  Each lap is
// offset by one 32-byte cache line, so lap N reads column N*8 of every row:
// a new row every access, and a new cache line every access, for
// 512 * LAPS accesses.  16 laps is ~8192 accesses, about 3 ms per pass before
// the fix and about 1.3 ms after -- comfortably inside a 32-bit DWT_CYCCNT at
// 480 MHz (8.9 s to wrap) and short enough to be deaf for.
// Must stay <= 64, or the lap offset would run past the end of a row.
#ifndef SDRAM_ROW_LAPS
#define SDRAM_ROW_LAPS 16u
#endif

// Timed passes per pattern per configuration.  Fewer than t2's 8 on purpose:
// t2 was chasing a 3% effect and needed the statistics, whereas this one is a
// factor of two and shows up on the first pass.  Reported figure is still the
// minimum over the passes, since noise can only ever add time.
#ifndef SDRAM_ROW_PASSES
#define SDRAM_ROW_PASSES 4u
#endif


// ---------------------------------------------------------------------------
// Gory detailed results, in DTCM, read out with the debugger, same as t1/t2.
// Not volatile: external linkage makes the stores observable, so the compiler
// cannot drop them, and a volatile struct is just tiresome to assign to.
typedef struct
{
    uint32_t nMagic;                 // +0x00  SDRAM_ROW_MAGIC once complete
    uint32_t nFlags;                 // +0x04  SDRAM_ROW_FLAG_* below

    uint32_t nSdclkHz;               // +0x08  measured, not assumed
    uint32_t nCoreHz;                // +0x0C  what DWT_CYCCNT ticks at

    uint32_t nSdtr1Default;          // +0x10  FMC_SDTR1 as libDaisy left it
    uint32_t nSdtr1Fixed;            // +0x14  FMC_SDTR1 as this test programs it
    uint32_t nSdrtrAtEntry;          // +0x18  whatever t2 left in FMC_SDRTR
    uint32_t nSdsr;                  // +0x1C  FMC_SDSR; bit 0 (RE) must be clear

    // Everything below in SDCLK cycles.  'Eff' is after RM0433's rule that
    // tRCD becomes TWR+1 cycles whenever the TWR field exceeds the TRCD field
    // -- which is exactly what happens once TRCD is tightened.  See the cpp.
    uint32_t nTrpDefault;            // +0x20  16  (160 ns)
    uint32_t nTrpFixed;              // +0x24   2  ( 20 ns)
    uint32_t nTrcdDefault;           // +0x28  10  (100 ns)
    uint32_t nTrcdFixed;             // +0x2C   2  as programmed
    uint32_t nTrcdEffDefault;        // +0x30  10  no clamp, TWR < TRCD
    uint32_t nTrcdEffFixed;          // +0x34   3  clamped to TWR+1
    uint32_t nTwr;                   // +0x38   3  untouched, and load-bearing
    uint32_t nTrc;                   // +0x3C   8  untouched, set by tRFC
    uint32_t nTras;                  // +0x40   5  untouched

    uint32_t nSweepBytes;            // +0x44
    uint32_t nRowBytes;              // +0x48  2048, from SDCR1 geometry
    uint32_t nRowAccesses;           // +0x4C  rows * laps, per timed pass
    uint32_t nPasses;                // +0x50
    uint32_t nChecksum;              // +0x54  identical every read pass

    // The headline six.  Minimum cycles over the passes.
    uint32_t nSeqReadDefault;        // +0x58  sequential: burst hides the bug
    uint32_t nSeqReadFixed;          // +0x5C
    uint32_t nRowReadDefault;        // +0x60  row-crossing read: the money pair
    uint32_t nRowReadFixed;          // +0x64
    uint32_t nRowWriteDefault;       // +0x68  row-crossing write
    uint32_t nRowWriteFixed;         // +0x6C

    // Derived, so the answers can be read without a calculator.  Gains are
    // x1000, i.e. 2310 means 2.310 times faster.
    uint32_t nSeqGainX1000;          // +0x70
    uint32_t nRowReadGainX1000;      // +0x74
    uint32_t nRowWriteGainX1000;     // +0x78

    uint32_t nRowReadNsDefault;      // +0x7C  ns per row-crossing read
    uint32_t nRowReadNsFixed;        // +0x80
    uint32_t nRowSavedNs;            // +0x84  the difference -- compare to 210
    uint32_t nPredictedSavedNs;      // +0x88  from the registers alone

    uint32_t nSeqKBPerSecDefault;    // +0x8C  sanity vs the ~400 MB/s ceiling
    uint32_t nSeqKBPerSecFixed;      // +0x90

    uint32_t nTwrFixed;              // +0x94  normally == nTwr; see the header knob
} SdramRowTimingResult;

// So a stray flash-loader scribble is not mistaken for a completed run.
#define SDRAM_ROW_MAGIC 0x0BAD5EEDu

#define SDRAM_ROW_FLAG_DCACHE_WAS_ON    (1u << 0)  // else we timed something else
#define SDRAM_ROW_FLAG_CHECKSUM_STABLE  (1u << 1)  // read passes agreed, both rates
#define SDRAM_ROW_FLAG_REFRESH_ERROR    (1u << 2)  // FMC_SDSR.RE -- a refresh was missed
#define SDRAM_ROW_FLAG_LEFT_FIXED       (1u << 3)  // which timing we left programmed
#define SDRAM_ROW_FLAG_SDTR_VERIFIED    (1u << 4)  // readback matched both writes
#define SDRAM_ROW_FLAG_TRCD_CLAMPED     (1u << 5)  // the TWR+1 rule is in effect
#define SDRAM_ROW_FLAG_TWR_LEGAL        (1u << 6)  // RM0433's two TWR inequalities hold
#define SDRAM_ROW_FLAG_UNSAFE_REQUEST   (1u << 7)  // asked for timing the part cannot meet

extern SdramRowTimingResult g_sdramRowResult;


// Returned when there is no trustworthy measurement -- cycle counter dead,
// D-cache off, data moved under us, a refresh error, or FMC_SDTR1 would not
// take the value we wrote.  Negative rather than zero or 1.0, because 1.0 is
// a real possible answer ('no difference') and must stay distinguishable from
// 'did not measure'.
#define SDRAM_ROW_GAIN_UNMEASURED (-1.0f)


// Measure what spec-compliant row timing gains.
//
// Returns the speed-up on the row-crossing read pattern as a multiple --
// 2.31f means the same row-thrashing work finishes 2.31 times sooner -- or
// SDRAM_ROW_GAIN_UNMEASURED if the run could not be trusted.  The sequential
// and write patterns are measured in the same run; they are in the result
// block, because the interesting thing about the sequential number is how
// boring it is, and that is a footnote rather than a headline.
float observeSDRAMrowTimingImplications( bool bLeaveFixInPlace );

#endif

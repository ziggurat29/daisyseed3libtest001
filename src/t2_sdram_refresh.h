#ifndef __T2_SDRAM_REFRESH_H
#define __T2_SDRAM_REFRESH_H 1

#include "daisy_seed.h"


// ---------------------------------------------------------------------------
// Build-time choice -- different from the others in that it doesn't select
// what is measured but rather what is left in place when we are done.
// The let's me set the context of the next fix, which is also SDRAM related,
// to be either with or without this fix.
#ifndef FIX_SDRAM_REFRESH
#define FIX_SDRAM_REFRESH 0
#endif


// ---------------------------------------------------------------------------
// Tuning.
//
// SDRAM_SWEEP_KB has to be far larger than the 16 KB L1 D-cache, or we would
// be timing the cache and not the SDRAM.  1 MB is 64x the cache, takes roughly
// 4 ms per pass, and so spans about 200 refreshes at libDaisy's rate and about
// 550 at spec -- enough that the +/-1-refresh phase quantisation (~340 ns, or
// 0.01% of a pass) disappears under the effect we are measuring.
#ifndef SDRAM_SWEEP_KB
#define SDRAM_SWEEP_KB 1024u
#endif

// Timed passes per configuration.  Each pass runs with interrupts off, so this
// also sets how long we are deaf in total: 2 * SDRAM_PASSES * ~4 ms.  The
// reported figure is the MINIMUM over the passes, not the mean -- minimum is
// the standard way to reject stall noise, since noise can only ever add time.
#ifndef SDRAM_PASSES
#define SDRAM_PASSES 8u
#endif


// ---------------------------------------------------------------------------
// Gory detailed results.
// Parked in DTCM and read out with the debugger, same as the QSPI test.
// Deliberately not volatile: the object has external linkage, so the stores
// are observable and the compiler cannot drop them, and a volatile struct just
// makes the assignments awkward to write.
typedef struct
{
    uint32_t nMagic;                 // +0x00  SDRAM_RESULT_MAGIC once complete
    uint32_t nFlags;                 // +0x04  SDRAM_FLAG_* below

    uint32_t nSdclkHz;               // +0x08  measured, not assumed
    uint32_t nCoreHz;                // +0x0C  what DWT_CYCCNT ticks at

    uint32_t nCountDefault;          // +0x10  FMC_SDRTR COUNT as libDaisy left it
    uint32_t nCountToSpec;           // +0x14  FMC_SDRTR COUNT computed from the part
    uint32_t nIntervalDefaultNs;     // +0x18  (COUNT+1)/SDCLK
    uint32_t nIntervalToSpecNs;      // +0x1C
    uint32_t nFullArrayDefaultUs;    // +0x20  rows * interval -- compare against 64000
    uint32_t nFullArrayToSpecUs;     // +0x24

    uint32_t nSweepBytes;            // +0x28
    uint32_t nPasses;                // +0x2C
    uint32_t nChecksum;              // +0x30  identical every pass, or we lost data
    uint32_t nSdsr;                  // +0x34  FMC_SDSR; bit 0 (RE) must be clear

    uint32_t nMinCyclesDefault;      // +0x38  the headline pair ...
    uint32_t nMaxCyclesDefault;      // +0x3C
    uint32_t nMinCyclesToSpec;       // +0x40
    uint32_t nMaxCyclesToSpec;       // +0x44

    uint32_t nKBytesPerSecDefault;   // +0x48  sanity check vs the ~400 MB/s ceiling
    uint32_t nKBytesPerSecToSpec;    // +0x4C

    uint32_t nCostPpm;               // +0x50  cost of compliance, ppm of elapsed
    uint32_t nNoisePpm;              // +0x54  worst within-config spread, same units

    uint32_t nSdtr1;                 // +0x58  captured for the NEXT test (TRP/TRCD)
    uint32_t nSdcr1;                 // +0x5C  geometry and the SDCLK divider
} SdramRefreshResult;

// avoid having a stray flash-loader scribble mistaken for a completed run.
#define SDRAM_RESULT_MAGIC 0x06060842u

#define SDRAM_FLAG_DCACHE_WAS_ON   (1u << 0)  // else we timed something else entirely
#define SDRAM_FLAG_CHECKSUM_STABLE (1u << 1)  // every pass read back identical data
#define SDRAM_FLAG_REFRESH_ERROR   (1u << 2)  // FMC_SDSR.RE set -- a refresh was missed
#define SDRAM_FLAG_LEFT_TO_SPEC    (1u << 3)  // which rate we left programmed
#define SDRAM_FLAG_COST_ABOVE_NOISE (1u << 4) // the number is believable

extern SdramRefreshResult g_sdramResult;


// Returned when there is no trustworthy measurement to report -- cycle counter
// dead, D-cache off, data changed under us, or a refresh error.  Negative
// rather than zero or NaN because a real cost can legitimately be 0.0 (too
// small to detect), and that is a different answer from 'did not measure'.
#define SDRAM_COST_UNMEASURED (-1.0f)


// Measure what spec-compliant refresh costs.
//
// Returns that cost as a percentage of elapsed time -- 3.03f means heeding the
// datasheet makes the same SDRAM-bound work take 3.03% longer -- or
// SDRAM_COST_UNMEASURED if the run could not be trusted.
float observeSDRAMrefreshImplications( bool bLeaveFixInPlace );

#endif

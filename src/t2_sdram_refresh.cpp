// The self refresh timing of the SDRAM is too long for the fitted part.
// My Daisy Seed 3 has an IS42SM32160E-6BLI.  This part has 8192 rows, 512
// columns.  IS42SM32160E (Rev. B.1, Table 12) specifies tREF = 64 ms for
// 8,192 rows, non-automotive grade (-40 to 85 C).  This means about 7.8 us per
// row, but as configured in libDaisy it is about 20.5 us, meaning a full
// refresh is about 170 ms, which is greater than 64 ms.
//
// What is the impact?  Well, specs are guarantees and chips often do better
// than the specs, and how much better depends on things like where on the
// wafer it came from.  But it's anyone's guess how far you can push it beyond
// the specs.
// In this case it's about DRAM refresh, which is also very temperature-
// dependent.  In my non-lab environment I made tests of data retention at
// room temperature and also at elevated temperatures up to 80 C (the part is
// rated up to 85 C).  At room temperature the worst cell on my chip retained
// data with refresh turned off up to 4 sec!  But at elevated temperature it
// about 250 ms!  Which in fairness is still within libDaisy's configured
// 168 ms, so I didn't see failures in practice **with my specific chip**.
// But why test fate?  Why not configure to spec and be done with it?
// There is a performance impact of having the chip do more self-refreshes,
// so instead of demonstrating failure here, I am demonstrating performance
// cost of doing it according to spec.  TL;DR it's 3.03%.

// Working libDaisy's numbers:
//
// The setting is a single literal, src/dev/sdram.cpp:155:
//
//     HAL_SDRAM_ProgramRefreshRate(&dsy_sdram.hsdram, 0x81A - 20);
//
// which the HAL writes straight into FMC_SDRTR.COUNT with no interpretation
// (stm32h7xx_ll_fmc.c:1013).  0x81A - 20 is 2054 decimal
//
// RM0433 Rev 9, section 22.9.5, FMC_SDRTR, verbatim:
//
//     Refresh rate = (COUNT + 1) x SDRAM clock frequency
//     COUNT = (SDRAM refresh period / Number of rows) - 20
//
//     ...The refresh rate must be increased by 20 SDRAM clock cycles to
//     obtain a safe margin if an internal refresh request occurs when a
//     read request has been accepted.
//
// So the whole thing turns on the SDRAM clock, and that is worth tracing
// because the FMC is NOT on HCLK.  system.cpp:497 selects PLL2:
//
//     HSE                                            16 MHz
//     PLL2 ref     PLL2M = 1                         16 MHz
//     PLL2 VCO     PLL2N = 12, PLL2FRACN = 4096      200 MHz   (x12.5)
//     pll2_r_ck    PLL2R = 1                         200 MHz   = FMC kernel
//     SDCLK        SDClockPeriod = ..._PERIOD_2       100 MHz   = 10.0 ns
//
// One consequence worth knowing: this is completely unaffected by the t0
// clock fix, because PLL2 is configured identically for 400 and 480 MHz.
// (QSPI is the opposite case -- it is on D1HCLK, so it *does* move.)
//
// Geometry is not in dispute either.  sdram.cpp asks for ROW_BITS_NUM_13 and
// COLUMN_BITS_NUM_9, i.e. 8192 rows and 512 columns, which is the part that
// is actually fitted.
//
// As configured:
//
//     COUNT      = 0x81A - 20       = 2054        (0x806)
//     interval   = (2054 + 1) x 10.0 ns           = 20.55 us
//     full array = 8192 x 20.55 us                = 168.3 ms   <-- 2.63x spec
//
// To spec:
//
//     per-row budget = 64 ms / 8192               = 7.8125 us
//     cycles         = 7.8125 us x 100 MHz        = 781.25 -> 781
//     COUNT          = 781 - 20                   = 761       (0x2F9)
//     interval       = 762 x 10.0 ns              = 7.620 us
//     full array     = 8192 x 7.620 us            = 62.42 ms   <-- 2.5% margin
//
// Note the truncation of 781.25 down to 781 rather than up to 782.  Rounding
// up would push the full-array time past tREF, which is the one direction
// that is not allowed.
//
// Two constraints RM0433 places on COUNT, so we can say we checked:
//
//   - "The COUNT value must be set at least to 41 SDRAM clock cycles", and
//     two paragraphs later, "It must be set at least to 58 SDRAM clock cycles
//     (0x34)".  ST states three mutually inconsistent minimums in one
//     register description -- 41, 58, and 0x34 which is 52.  761 clears all
//     three.
//   - "The programmed COUNT value must not be equal to the sum of the
//     following timings: TWR+TRP+TRC+TRCD+4 memory clock cycles."  With
//     libDaisy's timings that sum is 3+16+8+10+4 = 41, which is presumably
//     where the stray "41" above came from.  761 is not 41.
//
// There is no derivation recorded for 0x81A, and the commented-out predecessor
// on the line above it, 0x56A - 20, works out to 13.67 us and 112 ms which are
// also out of spec but maybe have historic explanations.  I'm sure things have
// evolved over time.
//
// This could be an argument for computing the value instead of replacing one
// literal with another.  The helpers below derive it from the live clock tree
// and the live FMC geometry instead of setting it to a new constant of 
// 0x030d - 20.

#include "t2_sdram_refresh.h"


// ---------------------------------------------------------------------------
// Datasheet facts.  Everything else is read from the hardware.

// IS42SM32160E Rev. B.1, Table 12: tREF = 64 ms for 8,192 rows.  Note 11 of
// that table is worth reading before quoting it as an industrial-grade
// number: the 64 ms applies to ALL temperature grades with TA <= +85 C, and
// only the A2 automotive grade goes above that, where it must be tightened to
// 16 ms.  So the stronger claim is "64 ms regardless of grade, at this
// temperature", not "64 ms for industrial".
static const uint32_t kSdramTrefMs = 64u;

// RM0433's "- 20" safety margin, which is part of the formula and not ours to
// choose.
static const uint32_t kSdrtrMargin = 20u;

// RM0433 FMC_SDRTR: the largest of the three stated minimums for COUNT.
static const uint32_t kSdrtrCountMin = 58u;


// ---------------------------------------------------------------------------
// Test results in sepcial section
#define kSweepBytes ((SDRAM_SWEEP_KB) * 1024u)
#define kSweepWords (kSweepBytes / 4u)

static uint32_t s_arSweep[kSweepWords] DSY_SDRAM_BSS;

SdramRefreshResult g_sdramResult __attribute__((section(".dtcmram_bss"), used));


// ---------------------------------------------------------------------------
// What is the SDRAM clock, really?

static uint32_t sdramGetSdclkHz(void)
{
    // Only trust PLL2 if the FMC is actually switched to it.  RCC_D1CCIPR
    // FMCSEL: 00 = hclk3, 01 = pll1_q, 10 = pll2_r, 11 = per_ck.
    const uint32_t nFmcSel
        = (RCC->D1CCIPR & RCC_D1CCIPR_FMCSEL) >> RCC_D1CCIPR_FMCSEL_Pos;
    if ( nFmcSel != 2u )
        return 0u;  // someone re-routed the FMC; the caller should not guess

    PLL2_ClocksTypeDef pll2;
    HAL_RCCEx_GetPLL2ClockFreq(&pll2);

    // FMC_SDCR1.SDCLK: 00 = disabled, 01 = reserved, 10 = /2, 11 = /3.
    const uint32_t nDiv
        = (FMC_Bank5_6_R->SDCR[0] & FMC_SDCRx_SDCLK) >> FMC_SDCRx_SDCLK_Pos;
    if ( nDiv < 2u )
        return 0u;

    return pll2.PLL2_R_Frequency / nDiv;
}

// Rows, taken from the FMC's own configuration rather than hard-coded, so
// that the computed COUNT follows the geometry if it is ever changed.
// FMC_SDCR1.NR: 00 = 11 bits, 01 = 12 bits, 10 = 13 bits, 11 = reserved.
static uint32_t sdramGetRows(void)
{
    const uint32_t nNr
        = (FMC_Bank5_6_R->SDCR[0] & FMC_SDCRx_NR) >> FMC_SDCRx_NR_Pos;
    if ( nNr > 2u )
        return 0u;
    return 1u << (11u + nNr);
}

// COUNT = (tREF / rows) * f_sdclk - 20, truncating toward zero because
// rounding up would overrun tREF.  64-bit intermediate: 100e6 * 64 overflows
// a uint32_t, and getting that wrong would silently produce a tiny COUNT.
static uint32_t sdramCountToSpec(uint32_t nSdclkHz, uint32_t nRows)
{
    if ( 0u == nSdclkHz || 0u == nRows )
        return 0u;

    const uint64_t nCycles
        = ((uint64_t)nSdclkHz * (uint64_t)kSdramTrefMs) / (1000ull * nRows);

    if ( nCycles <= (uint64_t)kSdrtrMargin )
        return 0u;

    return (uint32_t)(nCycles - kSdrtrMargin);
}


// ---------------------------------------------------------------------------
// Cycle counter.
static bool sdramStartCycleCounter(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->LAR = 0xC5ACCE55u;  // unlock; a no-op where it is not implemented

    if ( DWT->CTRL & DWT_CTRL_NOCYCCNT_Msk )
        return false;  // this part has no cycle counter

    DWT->CYCCNT = 0u;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

    // Prove it is actually running rather than assuming.  Two back-to-back
    // reads differ by the load latency, so equality means it is stuck.
    const uint32_t a = DWT->CYCCNT;
    const uint32_t b = DWT->CYCCNT;
    return b != a;
}

// DWT_CYCCNT ticks at the CPU clock, which is NOT HCLK.  SystemCoreClock is
// the right variable here, but only by a hair: stm32h7xx_hal_rcc.c:1231 sets
// it to SystemD2Clock (= HCLK, half the core clock on this board) when
// DUAL_CORE && CORE_CM4, and to the core clock otherwise.  We are the
// otherwise.  Mentioning it because picking HAL_RCC_GetHCLKFreq() here would
// halve every derived time while leaving the cycle counts correct.
static uint32_t sdramGetCoreHz(void)
{
    return SystemCoreClock;
}


// ---------------------------------------------------------------------------
// >>> THE FIX <<<
// (and its inverse).
static void sdramSetRefreshCount(uint32_t nCount)
{
    // just hte one field of the one register, so you don't have do a teardown and setup
    MODIFY_REG(FMC_Bank5_6_R->SDRTR,
               FMC_SDRTR_COUNT,
               nCount << FMC_SDRTR_COUNT_Pos);
    __DSB();
}

// FMC_SDSR.RE latches "a refresh was requested before the previous one was
// served".  Clear it before we start, so that anything we see afterwards is
// ours.  CRE is write-1-to-clear and reads back 0, so this read-modify-write
// cannot accidentally leave it set.
static void sdramClearRefreshError(void)
{
    FMC_Bank5_6_R->SDRTR |= FMC_SDRTR_CRE;
    __DSB();
}


// ---------------------------------------------------------------------------
// The measurement.

// Plain non-volatile loads on purpose: we want gcc to unroll this into
// multi-register loads so the core keeps the bus as busy as it can.  Nothing
// can be elided because the sum is returned and then stored to a global.
static uint32_t sdramSweepRead(void)
{
    uint32_t nSum = 0u;
    for ( uint32_t i = 0u; i < kSweepWords; ++i )
        nSum += s_arSweep[i];
    return nSum;
}

static uint32_t sdramTimeOneSweep(uint32_t *pChecksum)
{
    // Clean-and-invalidate, not plain invalidate: a plain invalidate would
    // discard any dirty line belonging to someone else.  (The stack is in
    // DTCM here -- _estack = 0x20020000 -- which never passes through L1, but
    // AXI SRAM globals do, so this is a real concern.)
    SCB_CleanInvalidateDCache();
    __DSB();
    __ISB();

    const uint32_t nPrimask = __get_PRIMASK();
    __disable_irq();

    const uint32_t nStart = DWT->CYCCNT;
    const uint32_t nSum   = sdramSweepRead();
    const uint32_t nEnd   = DWT->CYCCNT;

    __set_PRIMASK(nPrimask);

    *pChecksum = nSum;
    return nEnd - nStart;  // wrap-safe by construction
}

static uint32_t sdramPpm(uint32_t nDelta, uint32_t nBase)
{
    if ( 0u == nBase )
        return 0u;
    return (uint32_t)(((uint64_t)nDelta * 1000000ull) / (uint64_t)nBase);
}

static uint32_t sdramKBytesPerSec(uint32_t nBytes, uint32_t nCycles, uint32_t nCoreHz)
{
    if ( 0u == nCycles )
        return 0u;
    return (uint32_t)(((uint64_t)nBytes * (uint64_t)nCoreHz)
                      / ((uint64_t)nCycles * 1024ull));
}


// ---------------------------------------------------------------------------
// Reading the result out with the debugger
//
// The result block is in DTCM, so 'mdw <g_sdramResult> 24' is the whole
// report.  Check the build's .map for the address; the field offsets are in
// t2_sdram_refresh.h.  The three that matter:
//
//   +0x50  nCostPpm    what compliance costs, in ppm of elapsed time
//   +0x54  nNoisePpm   the floor it has to beat
//   +0x04  nFlags      bit4 set means it did
//
// And without any firmware cooperation at all, the config itself is visible:
//
//   mdw 0x52004140   FMC_SDCR1   expect 0x000019E9
//   mdw 0x52004148   FMC_SDTR1   expect 0x09F27361
//   mdw 0x52004154   FMC_SDRTR   expect 0x0000100C  (COUNT 2054, << 1)
//                                or    0x000005F2   (COUNT  761, << 1)
//
// Those three expected values are derived from the config above rather than
// read off the board, so confirm them with one mdw before leaning on them.

float observeSDRAMrefreshImplications( bool bLeaveFixInPlace )
{
    SdramRefreshResult * const pR = &g_sdramResult;

    // .dtcmram_bss is NOLOAD and therefore arrives holding whatever was there
    // before, so clear it rather than trusting it.  nMagic stays 0 until the
    // very end, which is how a partial run is recognised.
    {
        uint32_t * const p = (uint32_t *)pR;
        for ( uint32_t i = 0u; i < sizeof(*pR) / 4u; ++i )
            p[i] = 0u;
    }

    if ( !sdramStartCycleCounter() )
        return SDRAM_COST_UNMEASURED;

    const uint32_t nSdclkHz = sdramGetSdclkHz();
    const uint32_t nRows    = sdramGetRows();
    const uint32_t nCoreHz  = sdramGetCoreHz();

    const uint32_t nCountDefault = (FMC_Bank5_6_R->SDRTR & FMC_SDRTR_COUNT)
                                   >> FMC_SDRTR_COUNT_Pos;
    const uint32_t nCountToSpec  = sdramCountToSpec(nSdclkHz, nRows);

    pR->nSdclkHz      = nSdclkHz;
    pR->nCoreHz       = nCoreHz;
    pR->nCountDefault = nCountDefault;
    pR->nCountToSpec  = nCountToSpec;
    pR->nSweepBytes   = kSweepBytes;
    pR->nPasses       = SDRAM_PASSES;
    pR->nSdtr1        = FMC_Bank5_6_R->SDTR[0];
    pR->nSdcr1        = FMC_Bank5_6_R->SDCR[0];

    if ( 0u == nSdclkHz || 0u == nRows || nCountToSpec < kSdrtrCountMin )
        return SDRAM_COST_UNMEASURED;  // refuse to program a rate we cannot justify

    // (COUNT + 1) / f, in ns; and rows * that, in us.
    pR->nIntervalDefaultNs = (uint32_t)(((uint64_t)(nCountDefault + 1u)
                                         * 1000000000ull) / nSdclkHz);
    pR->nIntervalToSpecNs  = (uint32_t)(((uint64_t)(nCountToSpec + 1u)
                                         * 1000000000ull) / nSdclkHz);
    pR->nFullArrayDefaultUs = (uint32_t)(((uint64_t)nRows
                                          * pR->nIntervalDefaultNs) / 1000ull);
    pR->nFullArrayToSpecUs  = (uint32_t)(((uint64_t)nRows
                                          * pR->nIntervalToSpecNs) / 1000ull);

    const bool bDCacheWasOn = (0u != (SCB->CCR & SCB_CCR_DC_Msk));
    if ( bDCacheWasOn )
        pR->nFlags |= SDRAM_FLAG_DCACHE_WAS_ON;

    // Deterministic contents, then push them out of the cache -- the region
    // is write-back, so without this the timed passes would read their own
    // dirty lines and never touch the SDRAM at all.
    for ( uint32_t i = 0u; i < kSweepWords; ++i )
        s_arSweep[i] = i * 2654435761u;  // Knuth's multiplicative hash
    SCB_CleanDCache();
    __DSB();

    sdramClearRefreshError();

    uint32_t nMinDefault = 0xFFFFFFFFu, nMaxDefault = 0u;
    uint32_t nMinToSpec  = 0xFFFFFFFFu, nMaxToSpec  = 0u;
    uint32_t nChecksum   = 0u;
    uint32_t nScratch    = 0u;
    bool     bStable     = true;

    // Untimed warm-up at each rate: let the refresh timer reload at the new
    // COUNT, and let the branch predictor see the sweep loop once.
    sdramSetRefreshCount(nCountDefault);
    (void)sdramTimeOneSweep(&nChecksum);
    sdramSetRefreshCount(nCountToSpec);
    (void)sdramTimeOneSweep(&nScratch);
    if ( nScratch != nChecksum )
        bStable = false;

    for ( uint32_t nPass = 0u; nPass < SDRAM_PASSES; ++nPass )
    {
        uint32_t nCycles;

        sdramSetRefreshCount(nCountDefault);
        nCycles = sdramTimeOneSweep(&nScratch);
        if ( nCycles < nMinDefault ) nMinDefault = nCycles;
        if ( nCycles > nMaxDefault ) nMaxDefault = nCycles;
        if ( nScratch != nChecksum ) bStable = false;

        sdramSetRefreshCount(nCountToSpec);
        nCycles = sdramTimeOneSweep(&nScratch);
        if ( nCycles < nMinToSpec ) nMinToSpec = nCycles;
        if ( nCycles > nMaxToSpec ) nMaxToSpec = nCycles;
        if ( nScratch != nChecksum ) bStable = false;
    }

    // Leave the board in whichever configuration was asked for.
    sdramSetRefreshCount( bLeaveFixInPlace ? nCountToSpec : nCountDefault );
    if ( bLeaveFixInPlace )
        pR->nFlags |= SDRAM_FLAG_LEFT_TO_SPEC;

    pR->nSdsr     = FMC_Bank5_6_R->SDSR;
    pR->nChecksum = nChecksum;
    if ( bStable )
        pR->nFlags |= SDRAM_FLAG_CHECKSUM_STABLE;
    const bool bRefreshError = (0u != (pR->nSdsr & FMC_SDSR_RE));
    if ( bRefreshError )
        pR->nFlags |= SDRAM_FLAG_REFRESH_ERROR;

    pR->nMinCyclesDefault = nMinDefault;
    pR->nMaxCyclesDefault = nMaxDefault;
    pR->nMinCyclesToSpec  = nMinToSpec;
    pR->nMaxCyclesToSpec  = nMaxToSpec;

    pR->nKBytesPerSecDefault = sdramKBytesPerSec(kSweepBytes, nMinDefault, nCoreHz);
    pR->nKBytesPerSecToSpec  = sdramKBytesPerSec(kSweepBytes, nMinToSpec,  nCoreHz);

    // Cost of compliance: how much longer the same work takes at the spec
    // rate.  A ratio of cycle counts, so it does not depend on knowing the
    // core clock -- the one number here that cannot be wrong for a clock
    // reason.  Clamped at zero because a negative cost would mean the noise
    // beat us, and nNoisePpm says that better.
    pR->nCostPpm = (nMinToSpec > nMinDefault)
                       ? sdramPpm(nMinToSpec - nMinDefault, nMinDefault)
                       : 0u;

    // Noise floor: the worse of the two within-configuration spreads.  If
    // nCostPpm is not comfortably larger than this, the measurement has not
    // resolved anything and the honest answer is "too small to detect here".
    const uint32_t nSpreadDefault = sdramPpm(nMaxDefault - nMinDefault, nMinDefault);
    const uint32_t nSpreadToSpec  = sdramPpm(nMaxToSpec - nMinToSpec,  nMinToSpec);
    pR->nNoisePpm = (nSpreadDefault > nSpreadToSpec) ? nSpreadDefault
                                                     : nSpreadToSpec;

    if ( pR->nCostPpm > pR->nNoisePpm )
        pR->nFlags |= SDRAM_FLAG_COST_ABOVE_NOISE;

    pR->nMagic = SDRAM_RESULT_MAGIC;

    // nCostPpm is kept as an integer as well as returned as a float for debugger
    // convenience -- 'mdw' prints hex, and 0x762D is a number you can divide by
    // 10000 in your head, whereas a float would come out as 0x4041A36E and need
    // decoding.
    if ( !bDCacheWasOn || !bStable || bRefreshError )
        return SDRAM_COST_UNMEASURED;

    return (float)pR->nCostPpm / 10000.0f;
}

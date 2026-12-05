// The row timing of the SDRAM is much more conservative that what the
// datasheet specifies (like 8.9x and 5.6x).  This has a performance
// impact.
// libDaisy configures RPDelay to TRP as 16 (160 ns), spec needs 18 ns.
// Similarly RCDDelay to TRCD as 10 (100 ns), spec needs 18 ns.
// So settings could be as low as 2 and 2.
// What this gets you is much faster SDRAM performance **when you need to
// change rows**.  Burst access (majority case with sequential I/O) will mask
// the cost of the excessive delay away, so you won't notice it much there.
// But it is non-zero and in fact pays for the performance penalty incurred
// by the prior refresh timing fix.
// Empirically I found about a 2-3 x improvement in SDRAM performance with the
// the configuration of 2,2 and zero errors.  (for fun I did set it to 1,1 and
// did get another doubling in rate but it was all errors. maybe interesting as
// a noise source? lol)
// While 2,2 seems optimal from the spec's standpoint, it's actually not in the
// big picture when you also consider RM0433 p 874 (in the pdf at least)
// "SDRAM Timing registers for SDRAM memory bank x (FMC_SDTRx)".  The key thing:
// "Note: tRCD delay is replaced by (TWR[3:0]+1) cycles when TWR[3:0] > TRCD[3:0]."
// And it's the "+1" cycles that gets you.  So the 2,2 really becomes 2,4
// effectively.  So picking 2,3 actually gives better performance!  By about
// 5.2%!  Lol!

#include "t3_sdram_row_timing.h"
#include "dev/sdram.h"


// ---------------------------------------------------------------------------
// IS42/45SM/RM/VM32160E Rev. B.1, Table 12, -6 grade.
static const uint32_t kTrpNs  = 18u;   // PRECHARGE command period
static const uint32_t kTrcdNs = 18u;   // ACTIVE to READ or WRITE delay
static const uint32_t kTwrNs  = 15u;   // tDPL, data-in to PRECHARGE command

// Lap offset, in bytes.  One Cortex-M7 L1 cache line.
static const uint32_t kLapStrideBytes = 32u;


// ---------------------------------------------------------------------------
#define kArenaBytes ((SDRAM_ROW_SWEEP_KB) * 1024u)
#define kArenaWords (kArenaBytes / 4u)

// Aligned to a row so that arena offset and row index are the same thing.
// .sdram_bss happens to start at 0xC0000000, but t2 also lives there and the
// linker is under no obligation to order us first.
static uint32_t s_arArena[kArenaWords] DSY_SDRAM_BSS __attribute__((aligned(2048)));

SdramRowTimingResult g_sdramRowResult __attribute__((section(".dtcmram_bss"), used));

// Geometry, read out of FMC_SDCR1 at run time rather than assumed.
static uint32_t s_nRowWords;    // words per SDRAM row (512)
static uint32_t s_nArenaRows;   // rows the arena spans (512)


// ---------------------------------------------------------------------------
// Clocks.  Same derivation as t2: there is no FMC case in
// HAL_RCCEx_GetPeriphCLKFreq() on H7, so go at PLL2 directly and apply the
// SDCLK divider from FMC_SDCR1.
static uint32_t rowGetSdclkHz(void)
{
    // If anyone ever re-points the FMC kernel clock, the arithmetic below is
    // wrong and silence would be worse than zero.
    const uint32_t nSel = (RCC->D1CCIPR & RCC_D1CCIPR_FMCSEL) >> RCC_D1CCIPR_FMCSEL_Pos;
    if ( 2u != nSel )   // 2 = pll2_r_ck
        return 0u;

    PLL2_ClocksTypeDef sPll2 = {0};
    HAL_RCCEx_GetPLL2ClockFreq(&sPll2);

    const uint32_t nDiv = (FMC_Bank5_6_R->SDCR[0] & FMC_SDCRx_SDCLK) >> FMC_SDCRx_SDCLK_Pos;
    if ( 0u == nDiv )   // 0 = SDCLK disabled, 2 = /2, 3 = /3
        return 0u;

    return sPll2.PLL2_R_Frequency / nDiv;
}

static uint32_t rowGetCoreHz(void)
{
    // On a single-core H7, stm32h7xx_hal_rcc.c:1231 leaves SystemCoreClock as
    // the CPU clock (it only becomes SystemD2Clock under DUAL_CORE/CORE_CM4),
    // so this is what DWT_CYCCNT ticks at.  HAL_RCC_GetHCLKFreq() would not be.
    return SystemCoreClock;
}


// ---------------------------------------------------------------------------
// Geometry out of FMC_SDCR1.
static uint32_t rowGetRowBytes(void)
{
    const uint32_t nCols  = (FMC_Bank5_6_R->SDCR[0] & FMC_SDCRx_NC) >> FMC_SDCRx_NC_Pos;
    const uint32_t nWidth = (FMC_Bank5_6_R->SDCR[0] & FMC_SDCRx_MWID) >> FMC_SDCRx_MWID_Pos;

    // NC:   00 = 8 bits .. 11 = 11 bits of column address
    // MWID: 00 = 8 bit, 01 = 16 bit, 10 = 32 bit data bus
    if ( nWidth > 2u )
        return 0u;

    return ( 1u << ( 8u + nCols ) ) * ( 1u << nWidth );
}


// ---------------------------------------------------------------------------
// FMC_SDTR1 field access.  Every field is (value - 1) as the HAL wrote it and
// (field + 1) cycles as the RM reads it, except TRAS which is (field + 2).
static uint32_t rowField(uint32_t nSdtr, uint32_t nMsk, uint32_t nPos)
{
    return ( nSdtr & nMsk ) >> nPos;
}

// RM0433: tRCD is replaced when the TWR field exceeds the TRCD field.  The
// comparison is on fields; the replacement value is 'TWR[3:0]+1 cycles', which
// could be read as the field plus one or as the TWR timing plus one.  The
// bench ladder in the header block settles it: with WriteRecoveryTime = 3 the
// floor is 4 cycles, so it is the timing plus one.
static uint32_t rowEffectiveTrcd(uint32_t nTwrField, uint32_t nTrcdField)
{
    const uint32_t nTrcdCycles = nTrcdField + 1u;
    const uint32_t nTwrCycles  = nTwrField  + 1u;
    return ( nTwrField > nTrcdField ) ? ( nTwrCycles + 1u ) : nTrcdCycles;
}

// Assemble the word we intend to program.  TRP and TRCD always; TWR only if
// the bench explicitly asked, because moving it is a mechanism experiment and
// not part of the fix.
static uint32_t rowMakeSdtr(uint32_t nSdtrDefault, uint32_t nTrpCycles,
                            uint32_t nTrcdCycles, uint32_t nTwrCycles)
{
    uint32_t nSdtr = nSdtrDefault & ~( FMC_SDTRx_TRP | FMC_SDTRx_TRCD );
    nSdtr |= ( ( nTrpCycles  - 1u ) << FMC_SDTRx_TRP_Pos  ) & FMC_SDTRx_TRP;
    nSdtr |= ( ( nTrcdCycles - 1u ) << FMC_SDTRx_TRCD_Pos ) & FMC_SDTRx_TRCD;

    if ( 0u != nTwrCycles )
    {
        nSdtr &= ~FMC_SDTRx_TWR;
        nSdtr |= ( ( nTwrCycles - 1u ) << FMC_SDTRx_TWR_Pos ) & FMC_SDTRx_TWR;
    }
    return nSdtr;
}

// Returns false if the write did not stick.
static bool rowSetSdtr(uint32_t nSdtr)
{
    // Bank 1 must be in Normal mode (00); reprogramming out from under a
    // Self-refresh or Power-down state is not something we have reasoned about.
    if ( 0u != ( FMC_Bank5_6_R->SDSR & FMC_SDSR_MODES1 ) )
        return false;

    FMC_Bank5_6_R->SDTR[0] = nSdtr;
    __DSB();

    return ( nSdtr == FMC_Bank5_6_R->SDTR[0] );
}

static void rowClearRefreshError(void)
{
    // RE is cleared by writing 1 to CRE in FMC_SDRTR.  Preserve COUNT, which
    // may be either libDaisy's value or t2's, depending on how t2 was built.
    FMC_Bank5_6_R->SDRTR |= FMC_SDRTR_CRE;
    __DSB();
}


// ---------------------------------------------------------------------------
// The cycle counter.
static bool rowStartCycleCounter(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->LAR = 0xC5ACCE55u;              // unlock, harmless where not needed

    if ( 0u != ( DWT->CTRL & DWT_CTRL_NOCYCCNT_Msk ) )
        return false;                    // no cycle counter on this part

    DWT->CYCCNT = 0u;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

    // Prove it is actually running rather than trusting the enable bit.
    const uint32_t nA = DWT->CYCCNT;
    const uint32_t nB = DWT->CYCCNT;
    return ( nB != nA );
}


// ---------------------------------------------------------------------------
// The three access patterns.

// Sequential: every word, in order.  One row change per 64 cache line fills,
// so this is the pattern that hides the defect.
static uint32_t rowPatternSeqRead(void)
{
    uint32_t nSum = 0u;
    for ( uint32_t i = 0u; i < kArenaWords; ++i )
        nSum += s_arArena[i];
    return nSum;
}

// Row-crossing read: one word from every row, then again one cache line
// further along.  Every single access is a different row of bank 0, so every
// single access pays Precharge + tRP + Activate + tRCD in full.
static uint32_t rowPatternCrossRead(void)
{
    const uint32_t nRowWords = s_nRowWords;
    const uint32_t nRows     = s_nArenaRows;
    uint32_t       nSum      = 0u;

    for ( uint32_t nLap = 0u; nLap < (SDRAM_ROW_LAPS); ++nLap )
    {
        uint32_t nIdx = nLap * ( kLapStrideBytes / 4u );
        for ( uint32_t nRow = 0u; nRow < nRows; ++nRow )
        {
            nSum += s_arArena[nIdx];
            nIdx += nRowWords;
        }
    }
    return nSum;
}

// Row-crossing write: same addresses, stores instead of loads.  The MPU has
// 0xC0000000 as write-back NO-write-allocate (system.cpp:538-546), so a store
// to a line that is not resident does not pull it in -- it goes out as a
// single 4-byte bus write.  This is the useful probe: one
// Activate/Write/Precharge per store, and the write recovery path exercised.
//
// Through a volatile pointer so the stores cannot be coalesced or elided;
// the arena is read afterwards only by the sequential pattern, and we are not
// going to argue with the optimiser about whether that counts.
static void rowPatternCrossWrite(void)
{
    volatile uint32_t *pArena   = s_arArena;
    const uint32_t     nRowWords = s_nRowWords;
    const uint32_t     nRows     = s_nArenaRows;

    for ( uint32_t nLap = 0u; nLap < (SDRAM_ROW_LAPS); ++nLap )
    {
        uint32_t nIdx = nLap * ( kLapStrideBytes / 4u );
        for ( uint32_t nRow = 0u; nRow < nRows; ++nRow )
        {
            pArena[nIdx] = 0xA5A5A5A5u;
            nIdx += nRowWords;
        }
    }
    __DSB();    // stores are posted; drain before the caller reads the counter
}


// ---------------------------------------------------------------------------
// Timing harness.
static uint32_t rowTimeRead(uint32_t (*pfnPattern)(void), uint32_t *pChecksum)
{
    SCB_CleanInvalidateDCache();
    __DSB();
    __ISB();

    const uint32_t nPrimask = __get_PRIMASK();
    __disable_irq();

    const uint32_t nStart = DWT->CYCCNT;
    const uint32_t nSum   = pfnPattern();
    const uint32_t nEnd   = DWT->CYCCNT;

    __set_PRIMASK(nPrimask);

    *pChecksum = nSum;
    return nEnd - nStart;       // wrap-safe by construction
}

static uint32_t rowTimeWrite(void)
{
    SCB_CleanInvalidateDCache();
    __DSB();
    __ISB();

    const uint32_t nPrimask = __get_PRIMASK();
    __disable_irq();

    const uint32_t nStart = DWT->CYCCNT;
    rowPatternCrossWrite();
    const uint32_t nEnd   = DWT->CYCCNT;

    __set_PRIMASK(nPrimask);

    return nEnd - nStart;
}


// ---------------------------------------------------------------------------
// Small integer helpers, so the result block can be read without a calculator
// and without dragging in floating point for things that are not the answer.
static uint32_t rowGainX1000(uint32_t nSlowCycles, uint32_t nFastCycles)
{
    if ( 0u == nFastCycles )
        return 0u;
    return (uint32_t)( ( (uint64_t)nSlowCycles * 1000ull ) / (uint64_t)nFastCycles );
}

static uint32_t rowCyclesToNs(uint32_t nCycles, uint32_t nHz)
{
    if ( 0u == nHz )
        return 0u;
    return (uint32_t)( ( (uint64_t)nCycles * 1000000000ull ) / (uint64_t)nHz );
}

static uint32_t rowKBytesPerSec(uint32_t nBytes, uint32_t nCycles, uint32_t nCoreHz)
{
    if ( 0u == nCycles )
        return 0u;
    return (uint32_t)( ( (uint64_t)nBytes * (uint64_t)nCoreHz )
                       / ( (uint64_t)nCycles * 1024ull ) );
}

static uint32_t rowMin(uint32_t a, uint32_t b)
{
    return ( a < b ) ? a : b;
}


// ---------------------------------------------------------------------------
float observeSDRAMrowTimingImplications( bool bLeaveFixInPlace )
{
    SdramRowTimingResult *pR = &g_sdramRowResult;

    // Clear the block first, so a half-finished run looks half-finished
    // rather than like a successful one with odd numbers in it.
    {
        uint32_t *p = (uint32_t *)pR;
        for ( uint32_t i = 0u; i < ( sizeof(*pR) / 4u ); ++i )
            p[i] = 0u;
    }

    if ( !rowStartCycleCounter() )
        return SDRAM_ROW_GAIN_UNMEASURED;

    // ----- what the machine says it is ------------------------------------
    const uint32_t nSdclkHz  = rowGetSdclkHz();
    const uint32_t nCoreHz   = rowGetCoreHz();
    const uint32_t nRowBytes = rowGetRowBytes();

    pR->nSdclkHz       = nSdclkHz;
    pR->nCoreHz        = nCoreHz;
    pR->nRowBytes      = nRowBytes;
    pR->nSweepBytes    = kArenaBytes;
    pR->nPasses        = (SDRAM_ROW_PASSES);
    pR->nSdtr1Default  = FMC_Bank5_6_R->SDTR[0];
    pR->nSdrtrAtEntry  = FMC_Bank5_6_R->SDRTR;

    if ( 0u == nSdclkHz || 0u == nCoreHz || 0u == nRowBytes )
        return SDRAM_ROW_GAIN_UNMEASURED;

    // The arena has to hold whole rows, and a lap offset has to stay inside
    // one row or laps would start colliding with each other's rows.
    if ( nRowBytes > kArenaBytes )
        return SDRAM_ROW_GAIN_UNMEASURED;
    if ( ( (SDRAM_ROW_LAPS) * kLapStrideBytes ) > nRowBytes )
        return SDRAM_ROW_GAIN_UNMEASURED;

    s_nRowWords  = nRowBytes / 4u;
    s_nArenaRows = kArenaBytes / nRowBytes;
    pR->nRowAccesses = s_nArenaRows * (SDRAM_ROW_LAPS);

    // ----- decode what libDaisy left us, and what we intend --------------
    const uint32_t nSdtrDefault = pR->nSdtr1Default;

    const uint32_t nTwrField     = rowField(nSdtrDefault, FMC_SDTRx_TWR,  FMC_SDTRx_TWR_Pos);
    const uint32_t nTrcField     = rowField(nSdtrDefault, FMC_SDTRx_TRC,  FMC_SDTRx_TRC_Pos);
    const uint32_t nTrasField    = rowField(nSdtrDefault, FMC_SDTRx_TRAS, FMC_SDTRx_TRAS_Pos);
    const uint32_t nTrpFieldDef  = rowField(nSdtrDefault, FMC_SDTRx_TRP,  FMC_SDTRx_TRP_Pos);
    const uint32_t nTrcdFieldDef = rowField(nSdtrDefault, FMC_SDTRx_TRCD, FMC_SDTRx_TRCD_Pos);

    pR->nTwr  = nTwrField  + 1u;
    pR->nTrc  = nTrcField  + 1u;
    pR->nTras = nTrasField + 2u;    // the one field the RM counts from 2
    pR->nTrpDefault  = nTrpFieldDef  + 1u;
    pR->nTrcdDefault = nTrcdFieldDef + 1u;
    pR->nTrcdEffDefault = rowEffectiveTrcd(nTwrField, nTrcdFieldDef);

    const uint32_t nTrpFixed  = (SDRAM_ROW_TRP_CYCLES);
    const uint32_t nTrcdFixed = (SDRAM_ROW_TRCD_CYCLES);
    if ( 0u == nTrpFixed || nTrpFixed > 16u || 0u == nTrcdFixed || nTrcdFixed > 16u )
        return SDRAM_ROW_GAIN_UNMEASURED;

    // TWR is normally left alone (knob == 0); when the bench overrides it, the
    // clamp and both legality checks below have to see the new value.
    const uint32_t nTwrReq   = (SDRAM_ROW_TWR_CYCLES);
    if ( nTwrReq > 16u )
        return SDRAM_ROW_GAIN_UNMEASURED;
    const uint32_t nTwrFixed = ( 0u != nTwrReq ) ? nTwrReq : pR->nTwr;
    pR->nTwrFixed = nTwrFixed;

    pR->nTrpFixed    = nTrpFixed;
    pR->nTrcdFixed   = nTrcdFixed;
    pR->nTrcdEffFixed = rowEffectiveTrcd(nTwrFixed - 1u, nTrcdFixed - 1u);
    pR->nSdtr1Fixed  = rowMakeSdtr(nSdtrDefault, nTrpFixed, nTrcdFixed, nTwrReq);

    // Is what we are about to program actually legal for this part?  Two
    // independent questions: does it meet the datasheet, and does it meet
    // RM0433's internal consistency rules for TWR.
    const uint32_t nCycleNs = rowCyclesToNs(1u, nSdclkHz);   // 10 ns here
    bool bUnsafe = false;
    if ( ( nTrpFixed * nCycleNs ) < kTrpNs )
        bUnsafe = true;
    if ( ( pR->nTrcdEffFixed * nCycleNs ) < kTrcdNs )
        bUnsafe = true;
    if ( ( nTwrFixed * nCycleNs ) < kTwrNs )
        bUnsafe = true;

    // TWR >= TRAS - TRCD and TWR >= TRC - TRCD - TRP, in cycles, evaluated
    // against the EFFECTIVE tRCD because that is what the controller uses.
    bool bTwrLegal = true;
    {
        const uint32_t nTwr  = nTwrFixed;
        const uint32_t nEff  = pR->nTrcdEffFixed;
        const uint32_t nTrc  = pR->nTrc;
        const uint32_t nTras = pR->nTras;
        if ( nTras > nEff && nTwr < ( nTras - nEff ) )
            bTwrLegal = false;
        if ( nTrc > ( nEff + nTrpFixed ) && nTwr < ( nTrc - nEff - nTrpFixed ) )
            bTwrLegal = false;
    }

    // Predicted saving per row change, from the registers alone.  The point of
    // keeping this next to the measurement is that if they disagree, the model
    // is wrong and the measurement needs explaining before anyone believes it.
    pR->nPredictedSavedNs
        = ( ( pR->nTrpDefault + pR->nTrcdEffDefault )
            - ( nTrpFixed + pR->nTrcdEffFixed ) ) * nCycleNs;

    // ----- preconditions for the measurement meaning anything -------------
    const bool bDCacheWasOn = ( 0u != ( SCB->CCR & SCB_CCR_DC_Msk ) );

    for ( uint32_t i = 0u; i < kArenaWords; ++i )
        s_arArena[i] = i * 2654435761u;     // Knuth, so neighbours differ
    SCB_CleanDCache();
    __DSB();

    rowClearRefreshError();

    // Prove the register takes both values before timing anything with them.
    bool bSdtrOk = true;
    if ( !rowSetSdtr(pR->nSdtr1Fixed) )   bSdtrOk = false;
    if ( !rowSetSdtr(nSdtrDefault) )      bSdtrOk = false;
    if ( !bSdtrOk )
        return SDRAM_ROW_GAIN_UNMEASURED;

    // ----- read phases, interleaved ---------------------------------------
    uint32_t nSeqDef  = 0xFFFFFFFFu, nSeqFix  = 0xFFFFFFFFu;
    uint32_t nRowDef  = 0xFFFFFFFFu, nRowFix  = 0xFFFFFFFFu;
    uint32_t nSeqSum  = 0u,          nRowSum  = 0u;
    bool     bFirst   = true;
    bool     bStable  = true;

    // Untimed warm-up of both patterns at both timings, so that neither one
    // pays for whatever the very first touch of the arena costs.
    //
    // The store into the result block at the end is not bookkeeping, it is
    // load-bearing.  The arena is not volatile, so if nothing observable ever
    // consumes the checksum, GCC is entitled to delete the read loop as dead
    // code -- and it does.  The first version of this block compiled to two
    // DWT_CYCCNT reads back to back with nothing between them, warming
    // nothing at all.  Storing to an external-linkage object makes the sum
    // observable and the loops reappear.  nChecksum is overwritten with the
    // real value further down.
    {
        uint32_t nWarm = 0u;
        uint32_t nOne;

        (void)rowSetSdtr(nSdtrDefault);
        nWarm += rowTimeRead(rowPatternSeqRead,   &nOne); nWarm += nOne;
        nWarm += rowTimeRead(rowPatternCrossRead, &nOne); nWarm += nOne;

        (void)rowSetSdtr(pR->nSdtr1Fixed);
        nWarm += rowTimeRead(rowPatternSeqRead,   &nOne); nWarm += nOne;
        nWarm += rowTimeRead(rowPatternCrossRead, &nOne); nWarm += nOne;

        (void)rowSetSdtr(nSdtrDefault);
        pR->nChecksum = nWarm;
    }

    for ( uint32_t nPass = 0u; nPass < (SDRAM_ROW_PASSES); ++nPass )
    {
        uint32_t nSum;

        (void)rowSetSdtr(nSdtrDefault);
        nSeqDef = rowMin(nSeqDef, rowTimeRead(rowPatternSeqRead, &nSum));
        if ( bFirst ) nSeqSum = nSum; else if ( nSum != nSeqSum ) bStable = false;
        nRowDef = rowMin(nRowDef, rowTimeRead(rowPatternCrossRead, &nSum));
        if ( bFirst ) nRowSum = nSum; else if ( nSum != nRowSum ) bStable = false;

        (void)rowSetSdtr(pR->nSdtr1Fixed);
        nSeqFix = rowMin(nSeqFix, rowTimeRead(rowPatternSeqRead, &nSum));
        if ( nSum != nSeqSum ) bStable = false;
        nRowFix = rowMin(nRowFix, rowTimeRead(rowPatternCrossRead, &nSum));
        if ( nSum != nRowSum ) bStable = false;

        bFirst = false;
    }

    // ----- write phases, interleaved.  These party on the arena, so they go
    // after everything that checks its contents.
    uint32_t nWrDef = 0xFFFFFFFFu, nWrFix = 0xFFFFFFFFu;
    for ( uint32_t nPass = 0u; nPass < (SDRAM_ROW_PASSES); ++nPass )
    {
        (void)rowSetSdtr(nSdtrDefault);
        nWrDef = rowMin(nWrDef, rowTimeWrite());

        (void)rowSetSdtr(pR->nSdtr1Fixed);
        nWrFix = rowMin(nWrFix, rowTimeWrite());
    }

    // ----- leave the board in a known state -------------------------------
    // don't exit with a timing configuration that doesn't work regardless of
    // was asked for on the build line.
    const bool bLeaveFixed = bLeaveFixInPlace && !bUnsafe && bTwrLegal;
    (void)rowSetSdtr( bLeaveFixed ? pR->nSdtr1Fixed : nSdtrDefault );

    // ----- results ---------------------------------------------------------
    pR->nSdsr = FMC_Bank5_6_R->SDSR;
    const bool bRefreshError = ( 0u != ( pR->nSdsr & FMC_SDSR_RE ) );

    pR->nChecksum = nSeqSum;

    pR->nSeqReadDefault  = nSeqDef;
    pR->nSeqReadFixed    = nSeqFix;
    pR->nRowReadDefault  = nRowDef;
    pR->nRowReadFixed    = nRowFix;
    pR->nRowWriteDefault = nWrDef;
    pR->nRowWriteFixed   = nWrFix;

    pR->nSeqGainX1000      = rowGainX1000(nSeqDef, nSeqFix);
    pR->nRowReadGainX1000  = rowGainX1000(nRowDef, nRowFix);
    pR->nRowWriteGainX1000 = rowGainX1000(nWrDef, nWrFix);

    pR->nRowReadNsDefault = rowCyclesToNs(nRowDef, nCoreHz) / pR->nRowAccesses;
    pR->nRowReadNsFixed   = rowCyclesToNs(nRowFix, nCoreHz) / pR->nRowAccesses;
    pR->nRowSavedNs       = pR->nRowReadNsDefault - pR->nRowReadNsFixed;

    pR->nSeqKBPerSecDefault = rowKBytesPerSec(kArenaBytes, nSeqDef, nCoreHz);
    pR->nSeqKBPerSecFixed   = rowKBytesPerSec(kArenaBytes, nSeqFix, nCoreHz);

    pR->nFlags = 0u;
    if ( bDCacheWasOn )   pR->nFlags |= SDRAM_ROW_FLAG_DCACHE_WAS_ON;
    if ( bStable )        pR->nFlags |= SDRAM_ROW_FLAG_CHECKSUM_STABLE;
    if ( bRefreshError )  pR->nFlags |= SDRAM_ROW_FLAG_REFRESH_ERROR;
    if ( bLeaveFixed )    pR->nFlags |= SDRAM_ROW_FLAG_LEFT_FIXED;
    if ( bSdtrOk )        pR->nFlags |= SDRAM_ROW_FLAG_SDTR_VERIFIED;
    if ( ( nTwrFixed - 1u ) > ( nTrcdFixed - 1u ) )
                          pR->nFlags |= SDRAM_ROW_FLAG_TRCD_CLAMPED;
    if ( bTwrLegal )      pR->nFlags |= SDRAM_ROW_FLAG_TWR_LEGAL;
    if ( bUnsafe )        pR->nFlags |= SDRAM_ROW_FLAG_UNSAFE_REQUEST;

    pR->nMagic = SDRAM_ROW_MAGIC;

    // return the row-crossing read speed-up if we are confident
    if ( !bDCacheWasOn || !bStable || bRefreshError || bUnsafe )
        return SDRAM_ROW_GAIN_UNMEASURED;

    return (float)pR->nRowReadGainX1000 / 1000.0f;
}

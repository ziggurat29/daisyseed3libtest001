// ES0392 item 2.7.5 is "Memory-mapped read of last memory byte fails".
// 'fails' undersells it, as does 'repeated attempt to read that last
// byte causes the AXI bus to stall'.
// What it really means is that the last byte in the region as defined
// by FSIZE[4:0] bitfield of the QUADSPI_DCR will always read as '0' and
// if you read it twice then the MCU becomes locked up for all practical
// purposes since so much goes through the now stalled AXI bus.
// On the Daisy Seed 3, the QSPI is 8 MiB, and the libDaisy dutifully
// configures FSIZE = 22 (8 MiB) so the situation is latent.
// Out-of-box config will stimulate it if you were to, say, take a CRC of
// the full flash, maybe memcpy from something stored way up there, etc.
//
// The workarounds STM lists are: 'don't read that byte', 'if you read it,
// ignore it, but don't read it twice', and 'if you say the QSPI is
// bigger, so that the physical last byte is not at the end of the
// declared region, then it won't happen'.  I suggest the last, which
// means setting FSIZE = 23 indicating a 16 MiB part.  The side effect
// is that you can read an 8 MiB beyond the real end of the device and
// you'll get a repeated image of the first 8 MiB.  There will still be
// a trap at the end of that space, though.  So if you don't care about
// that because you're firmware is not going to read that aliased region,
// then you're safe.  If you're meticulous about not wanting even that
// latent trap there, then you can use the MPU to mask off that area.
// I have done before and verified it but I don't demonstrate that here.
// system.cpp:521:558 seems to be where MPU regions are set up in libDaisy.
//
// The unit of 'read' that matters is the AXI burst, not the C access.  That is
// why the D-cache changes everything: libDaisy sets no MPU region covering
// 0x90000000 (its three regions are 0x30000000, 0xC0000000 and 0x38800000, in
// system.cpp:523..556), so the region falls back to the ARMv7-M default for
// 0x80000000..0x9FFFFFFF -- normal memory, write-back write-allocate,
// *cacheable*.  A cache miss anywhere in the final 32-byte line is serviced as
// a 32-byte line fill, and that fill is a burst ending on the last byte.  So an
// ordinary byte read is all it takes.  No special instruction, no memcpy, no
// unaligned trickery.  Which is also why this is latent rather than constant:
// most of the time the line is already resident and the read never reaches the
// bus at all.  It needs a miss, and a full-flash CRC or a memcpy of data
// running to the end of the device supplies one.
//
// ---------------------------------------------------------------------------
// What was actually measured here, 2026-12-04/05:
//
//  1. 'Twice' is literal, and one touch really is safe.  Measured, all three
//     with FSIZE = 22 and the last byte included in the access:
//        a single uncached byte read      -> returns 0x00, no stall
//        a single uncached word read      -> returns 0x003a557a, no stall
//        one uncached 32-byte copy        -> returns, no stall
//        one cached 16-byte memcpy        -> returns, no stall
//     Every one of those reads the last byte exactly once, and every one of
//     them survived and ran on to blinky.  So ST's second workaround -- read
//     it if you must, but do not read it twice -- holds up.  Which also means
//     a single sweep of the device, a one-shot CRC or a one-shot image copy,
//     is not enough on its own.  It takes a second look at the tail.
//
//  2. The stall is not on the access that caused it.  The second touch itself
//     completes, and with good data; it is the transaction AFTER it that never
//     returns.  Which means the victim depends entirely on how touch two was
//     spelled, and all three cases here were measured:
//
//       SINGLE    result = 20 | 003a557a | 00 | deadbeef
//                 The word read (touch one) returns, the byte read (touch two)
//                 returns 0x00 and also completes -- and then the victim read,
//                 one byte from 0x90000000, never finishes.
//
//       BURST     result = 7adaa090 | deadbeef | deadbeef | deadbeef
//       LINEFILL  result = 0007a090 | deadbeef | deadbeef | deadbeef
//                 Here touch two is a copy, i.e. several bus transactions, so
//                 'the next transaction' falls inside the copy itself and the
//                 copy never returns.  The victim is never even reached.
//
//     So the second read that reaches the last byte poisons the bus, and the
//     next transaction after it dies -- whatever that happens to be.  In the
//     SINGLE case that is a read of the FIRST byte of the device, eight
//     megabytes from the erratum's byte and utterly blameless.  The code that
//     dies is not the code that did anything wrong.
//
//  3. The PC is useless.  While wedged, DWT_PCSR reads 0x080039e2 -- the
//     'pop {r3, pc}' ending HAL_SYSTICK_IRQHandler.  The core got far enough
//     to take a SysTick interrupt after the poisoning access and died on the
//     return from it.  Nobody debugging this from the PC would ever look at
//     the QSPI.
//
//  4. 'Locked up' is imprecise.  No fault is raised.HFSR, CFSR, DFSR, SHCSR
//     and ICSR are all zero, S_LOCKUP is clear and no exception was ever
//     entered.  What dies is every access that has to cross the bus matrix --
//     AXI SRAM, DTCM, even an RCC register all fail from the debugger --
//     while the private peripheral bus (DHCSR, DWT) keeps answering normally,
//     lol!  Either reset recovers it, NRST or SYSRESETREQ.  The trap is that
//     one failed system-bus read sets the DP's sticky error, and then every
//     later access fails too, so the part looks bricked when it is 'merely'
//     stalled.
// ---------------------------------------------------------------------------

#include "t1_qspi_wedgie.h"

#include <string.h>


// QSPI is memory-mapped at 0x90000000 (libDaisy src/per/qspi.cpp:88) and the
// IS25LP064A on the Seed 3 is 8 MiB, which libDaisy declares as FSIZE = 22 via
// POSITION_VAL(flash_size) - 1 (src/per/qspi.cpp:176 and again at :250).
static constexpr uint32_t kQspiBase = 0x90000000u;
static constexpr uint32_t kQspiSize = 0x00800000u; // 8 MiB
static constexpr uint32_t kQspiEnd  = kQspiBase + kQspiSize; // one past the end

static constexpr uint32_t kQspiLastByte = kQspiEnd - 1u; // 0x907FFFFF
static constexpr uint32_t kQspiLastWord = kQspiEnd - 4u; // 0x907FFFFC

// Base of the final cache line.  The Cortex-M7 D-cache line is 32 bytes, and
// 0x907FFFE0 is already line-aligned, so this line spans 0x907FFFE0..0x907FFFFF
// and therefore genuinely ends on the last byte.
static constexpr uint32_t kQspiLineSize = 32u;
static constexpr uint32_t kQspiLastLine = kQspiLastByte & ~(kQspiLineSize - 1u);


// These have to survive a reset, so we stick them here to avoid some things:
// crt0 clearing on boot
// D-cache does not write back dirty lines on reset!
//
// DTCM dodges both and doesn't require any config to set up.
// Downside is that it is indeterminate at power-up.  For this test jig I forwent
// cluttering the code in dealing with that and just did a hail mary that the
// QSPI_WEDGE_MARK is exquisitely unlikely to be that random initialized state.
//
// One host-side hazard, since it cost an afternoon: openocd's default work area
// for this part is 0x20000000 with -work-area-backup 0, i.e. right here and not
// preserved, so flashing silently overwrote all of this with bits of the flash
// loader.  debug/openocd.cfg moves it to 0x38000000.
#define WEDGE_PERSIST __attribute__((section(".dtcmram_bss"), used))

volatile uint32_t g_nWedgeMark WEDGE_PERSIST;
volatile uint32_t g_nWedgeCase WEDGE_PERSIST;
volatile uint32_t g_nWedgeResult[4] WEDGE_PERSIST;


// The copies below have to be consumed or -O2 deletes them, buffer and all.
// Folding every byte into a value that is then stored to volatile is the
// cheapest way to make the read observable without making the read itself look
// special -- which matters, because 'look how ordinary this code is' is the
// entire argument.
static uint32_t wedgeChecksum(const uint8_t *pData, uint32_t nLen)
{
    uint32_t nSum = 0u;
    for ( uint32_t i = 0u; i < nLen; ++i ) {
        nSum = (nSum << 1) ^ pData[i];
    }
    return nSum;
}

// The *pointer* is volatile, not the data behind it.  That is enough to stop
// -O2 folding the second copy of a pair into the first -- without it the
// compiler keeps the first copy's values in registers, the second read never
// reaches the bus, and the thing under test quietly does not happen.
//
// Worth noticing rather than hiding, because it is part of why this defect is
// so slippery in the field: the second read has to genuinely reach the bus,
// and a compiler, a cache or a resident line can each independently stop it.
static const void * volatile g_pWedgeTail = (const void *)kQspiLastLine;
static const void * volatile g_pWedgeEnd  = (const void *)(kQspiEnd - 16u);


// ---- case SINGLE -----------------------------------------------------------
// Non-burst accesses with the D-cache off.  Ordered deliberately: the line
// base first, because it does not involve the last byte at all; then the word,
// which touches it once; then the byte, which touches it a second time and is
// therefore the last reading we expect to survive.
//
// Measured: result[0] = 0x20 (real data), result[1] = 0x003a557a (three real
// bytes and a zeroed fourth, so it is only the last byte that reads as zero),
// result[2] = 0x00 and it returned.  The wedge then landed on the next access.
static void wedgeSingle(void)
{
    g_nWedgeResult[0] = *(volatile const uint8_t *)kQspiLastLine;
    g_nWedgeResult[1] = *(volatile const uint32_t *)kQspiLastWord;
    g_nWedgeResult[2] = *(volatile const uint8_t *)kQspiLastByte;
}


// ---- case BURST ------------------------------------------------------------
// Two ordinary 32-byte copies out of the last line, D-cache off so that every
// access reaches the bus on its own account rather than as one line fill.
//
// Whether the core merges a copy this size into a single 32-byte AXI burst is
// not architecturally guaranteed, and this does not claim that it does.  The
// claim is narrower and enough: the accesses are uncached, so each goes to the
// bus; the last of them reaches the last byte; and the pair of copies reaches
// it exactly twice.
static void wedgeBurst(void)
{
    uint8_t buf[kQspiLineSize];

    memcpy(buf, g_pWedgeTail, sizeof buf);
    g_nWedgeResult[0] = wedgeChecksum(buf, sizeof buf);

    memcpy(buf, g_pWedgeTail, sizeof buf);
    g_nWedgeResult[1] = wedgeChecksum(buf, sizeof buf);
}


// ---- case LINEFILL ---------------------------------------------------------
// This case is representative of how libDaisy leaves the QSPI configured.
//
// The one bit of skulduggery I do is to explicitly invalidate the cache line
// to make this test deterministic.  For the quick subsequent read done in this
// test, the cache bypasses the second access to the bus and masks the problem.
// But in real firmware you'd probably have invalidated that cache line before
// your second access, and then trigger the problem.
static void wedgeLineFill(void)
{
    uint8_t buf[16];

    for ( uint32_t i = 0u; i < 2u; ++i ) {
        SCB_InvalidateDCache_by_Addr((void *)kQspiLastLine, (int32_t)kQspiLineSize);

        memcpy(buf, g_pWedgeEnd, sizeof buf);

        g_nWedgeResult[i] = wedgeChecksum(buf, sizeof buf);
    }
}


bool wedgeMyQSPI(uint32_t nCases, bool bWithFix)
{
    // ---- have we been here before? -------------------------------------
    if ( QSPI_WEDGE_MARK == g_nWedgeMark ) {
        // We wedged on the previous run and something external reset us.
        // Decline to do it again and let main() get to blinky.  The mark is
        // deliberately left set, so NRST is 'recover and inspect' and stays
        // repeatable; g_nWedgeCase and g_nWedgeResult are left exactly as the
        // run that died left them, which is the post-mortem.
        //
        // To re-arm, either power cycle (DTCM comes up as garbage) or clear it
        // over SWD:
        //     ./debug.sh -ex "set var g_nWedgeMark = 0" -ex "monitor reset run"
        return false;
    }

    g_nWedgeCase      = 0u;
    g_nWedgeResult[0] = WEDGE_UNREACHED;
    g_nWedgeResult[1] = WEDGE_UNREACHED;
    g_nWedgeResult[2] = WEDGE_UNREACHED;
    g_nWedgeResult[3] = WEDGE_UNREACHED;

    // ---- the fix --------------------------------------------------------
    // The fix is to declare the 8 MiB part as 16 MiB, thereby moving the
    // problematic spot out beyond the physical end of QSPI.
    // so that the last byte of the *declared* region is no longer a real byte
    // of the device.  Upstream it is a one-line change in
    // QSPIHandle::Impl::PreInit.
    //
    // I expected this to need a full teardown since the documented behaviour
    // is that QUADSPI_DCR is writable only while BUSY = 0, and since libDaisy
    // leaves the peripheral in memory-mapped mode you should pull it out of
    // memory-mapped and then reconfigure and go back in.
    // Turns out you actually can fiddle with this setting without all that
    // rigmarole, and I am exploiting that undocumented behaviour in the
    // interest of brevity for this test jig.
    // Just know that the real-world fix is not this, but rather to use a
    // different FSIZE value when you set it up to begin with.
    if ( bWithFix ) {
        MODIFY_REG(QUADSPI->DCR,
                   QUADSPI_DCR_FSIZE_Msk,
                   23u << QUADSPI_DCR_FSIZE_Pos);
        __DSB();
    }

    // ---- armed from here on; (at first I was afraid) --------------------
    const bool bDCacheWasOn = (0u != (SCB->CCR & SCB_CCR_DC_Msk));

    g_nWedgeMark = QSPI_WEDGE_MARK;
    __DSB();

    // The header refuses to build with more than one case selected, so in
    // practice exactly one of these runs.  If you call this directly with
    // several, only the first one's reading means anything.
    if ( 0u != (nCases & WEDGE_CASE_SINGLE) ) {
        g_nWedgeCase = WEDGE_CASE_SINGLE;
        __DSB();
        // SCB_DisableDCache() clears CCR.DC and *then* cleans and invalidates,
        // so nothing dirty is lost.  (SCB_EnableDCache() is the dangerous one
        // of the pair: it invalidates without cleaning, so calling it on an
        // already-enabled cache discards dirty lines.)
        SCB_DisableDCache();
        wedgeSingle();
    }

    if ( 0u != (nCases & WEDGE_CASE_BURST) ) {
        g_nWedgeCase = WEDGE_CASE_BURST;
        __DSB();
        SCB_DisableDCache();
        wedgeBurst();
    }

    if ( 0u != (nCases & WEDGE_CASE_LINEFILL) ) {
        g_nWedgeCase = WEDGE_CASE_LINEFILL;
        __DSB();
        // Deliberately no cache maintenance of the line itself: the cache is
        // meant to be in whatever state libDaisy left it, which is on.  This
        // guard fires only if it is off, and in both ways that can happen the
        // unconditional invalidate inside SCB_EnableDCache() has nothing to
        // lose -- either a case above turned it off (and SCB_DisableDCache()
        // cleaned on the way out), or libDaisy never enabled it and there is
        // nothing in it.
        if ( 0u == (SCB->CCR & SCB_CCR_DC_Msk) ) {
            SCB_EnableDCache();
        }
        wedgeLineFill();
    }

    // ---- the victim; (I was petrified) ----------------------------------
    // One byte from 0x90000000: the FIRST byte of the device, eight megabytes
    // from the end and from anything the case above went near.
    //
    // In the SINGLE case this is the access that dies, and result[3] staying
    // at WEDGE_UNREACHED is the proof -- an unremarkable read of an
    // unremarkable address, nowhere near the erratum's byte, hung the part.
    //
    // In the copy-shaped cases we never get here at all, because touch two is
    // itself several transactions and the stall lands inside it.  result[3]
    // reading WEDGE_UNREACHED in those builds means 'did not reach', not 'read
    // and hung', which is why the sentinel exists and why result[1] is the
    // word to look at there.
    g_nWedgeResult[3] = *(volatile const uint8_t *)kQspiBase;

    // ---- but I survived... ----------------------------------------------
    // Put the cache back the way we found it, so a remedy build behaves like
    // an ordinary one from here on.
    if ( bDCacheWasOn && 0u == (SCB->CCR & SCB_CCR_DC_Msk) ) {
        SCB_EnableDCache();
    }

    g_nWedgeMark = 0u;
    __DSB();

    return true;
}

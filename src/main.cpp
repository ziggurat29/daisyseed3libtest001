/** tests to reproduce some issues with libDaisy's configuration of peripherals
 *
 *  tests stimulate the problem and provide solutions
 *  this application is a bench exercise
 *  
 */
#include "daisy_seed.h"

#include "t0_need_for_speed.h"           // a bug in DaisySeed::Init(true)
#include "t1_qspi_wedgie.h"              // QSPI memory mapped can wedge the system
#include "t2_sdram_refresh.h"            // SDRAM refresh period too long for chip




using namespace daisy;

DaisySeed hardware;

// At file scope rather than a local in main() for two reasons: nothing reads
// it yet, and -Wall rightly complains about a set-but-unused local (volatile
// does not exempt it); and at file scope it is a symbol, so the debugger can
// read the answer straight out of it.
float fRefreshCostPct;


int main()
{
    bool bSpeedSetOK;
    bool bQSPIOK;


    //-----------------------------------------------------
    // init the lib; choose the highest speed if possible.  BUT... there is a
    // missing step to make it work correctly.

    // TL;DR: for 480 MHz you're meant to set VOS0, but we aren't doing that correctly
    bSpeedSetOK = initDaisyMaxSpeed( hardware, FIX_SYSCFG_CLK );


    //-----------------------------------------------------
    // Try to wedge the qspi.  Which access does the wedging is a build-time
    // choice (WEDGE_CASES, default WEDGE_CASE_LINEFILL -- see the header).  The
    // 'did we already wedge, and should we decline to do it again' decision
    // lives inside the module, next to the thing being marked.  Net effect
    // here: a reset after a wedge still gets us to blinky.

    // TL;DR: QSPI has an erratum, where touching the end twice will wedge the
    // board.  Workaround is to configure the QSPI to be next size up, which
    // puts the dangerous end from the peripheral's standpoint beyond the
    // physical end of the chip.
    bQSPIOK = wedgeMyQSPI( WEDGE_CASES, FIX_QSPI_WEDGIE );


    //-----------------------------------------------------
    // The SDRAM as configured by libDaisy has a refresh interval for all rows
    // of 168 ms, but the chip's spec is 64 ms.  Too slow if you want honor the
    // datasheet.
    
    // TL;DR: at 200 MHz FMC clock (100 MHz SDCLK, FMC_SDRAM_CLOCK_PERIOD_2),
    // COUNT should be 761
    //      (computing: 64 ms / 8192 rows * 100 MHz - 20)
    // but libDaisy presently sets it to 2054 (about 168 ms)
    // Unlike the other two, this one always measures BOTH configurations in a
    // single run -- 1% is too small to resolve across two builds.  So the flag
    // only picks which rate is left programmed afterwards, and the return is
    // the answer rather than a pass/fail: the cost of compliance in percent,
    // or SDRAM_COST_UNMEASURED if it could not be trusted.
    fRefreshCostPct = observeSDRAMrefreshImplications( FIX_SDRAM_REFRESH );



    const uint32_t half_period_ms = bSpeedSetOK && bQSPIOK ? 500 : 100;
    // 
    while(true)
    {
        hardware.SetLed(true);
        hardware.DelayMs(half_period_ms);
        hardware.SetLed(false);
        hardware.DelayMs(half_period_ms);
    }
}

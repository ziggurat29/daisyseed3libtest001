/** tests to reproduce some issues with libDaisy's configuration of peripherals
 *
 *  tests stimulate the problem and provide solutions
 *  this application is a bench exercise
 *  
 */
#include "daisy_seed.h"

#include "t0_need_for_speed.h"           // a bug in DaisySeed::Init(true)
#include "t1_qspi_wedgie.h"              // QSPI memory mapped can wedge the system




using namespace daisy;

DaisySeed hardware;


int main()
{
    bool bSpeedSetOK;
    bool bQSPIOK;

    // init the lib; choose the highest speed if possible.  BUT... there is a
    // missing step to make it work correctly.

    // TL;DR: for 480 MHz you're meant to set VOS0, but we aren't doing that correctly
    bSpeedSetOK = initDaisyMaxSpeed( hardware, FIX_SYSCFG_CLK );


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

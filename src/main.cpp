/** 
 *
 *  
 *  
 *  
 */
#include "daisy_seed.h"

#include "0_need_for_speed.h"			// a bug in DaisySeed::Init(true)




using namespace daisy;

DaisySeed hardware;


int main()
{
    bool bSpeedSetOK;

    // init the lib; choose the highest speed if possible.  BUT... there is a
    // missing step to make it work correctly.
    bSpeedSetOK = initDaisyMaxSpeed( hardware,
#if FIX_SYSCFG_CLK
        true
#else
        false
#endif
    );

    const uint32_t half_period_ms = bSpeedSetOK ? 500 : 100;
    // 
    while(true)
    {
        hardware.SetLed(true);
        hardware.DelayMs(half_period_ms);
        hardware.SetLed(false);
        hardware.DelayMs(half_period_ms);
    }
}

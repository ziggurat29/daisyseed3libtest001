
#include "t0_need_for_speed.h"


// Captured after Init() for readout over SWD ("print evidence" in gdb).
struct BoostEvidence
{
    uint32_t rev_id;       // DBGMCU_IDCODE >> 16; 0x2003 = rev V
    uint32_t syscfg_pwrcr; // bit 0 ODEN: 1 = VOS0 overdrive active
    uint32_t pwr_d3cr;     // VOS     in bits 15:14; 0b11 = scale 1
    uint32_t pwr_csr1;     // ACTVOS  in bits 15:14; the scale in effect
    uint32_t pll1divr;     // DIVN1   in bits 8:0 = N - 1; 239 -> 480 MHz
    uint32_t flash_acr;    // LATENCY in bits 3:0
    uint32_t apb4enr;      // bit 1 SYSCFGEN
    bool     boost_requested;
    bool     vos0_active;  // the headline: false with boost = 480 MHz on VOS1
};
// volatile so that -O2 cannot discard stores nobody reads on-target.
volatile BoostEvidence evidence_clockspeed;


bool canGoFast() {
    // One dynamic way of testing if this chip supports it is to check the
    // silicon revision from the DBGMCU, which is safe to do early.

    // ST's revision codes seem a bit quirky.  E.g.
    // the current rev V is 0x2003, which can go fast.  Rev Z is 0x1001,
    // Rev Y is 0x1003, and rev X is 0x2001, which cannot.
    // Here I'm doing an exact match of supported versions and fail safe on others.
    static constexpr uint32_t kRevIdRevV = 0x20030000u;
    const bool is_rev_v = (DBGMCU->IDCODE & 0xFFFF0000u) == kRevIdRevV;
    return is_rev_v;
}


bool initDaisyMaxSpeed(daisy::DaisySeed& hardware, bool bWithFix) {

    // Have to make your choice before Init() as there is no apparent way
    // to change it later.  Which is fine, you just have to know beforehand.
    // A key bit is applying voltage scaling of VOS0 and then setting PLLN
    // and flash latency.
    bool bCanGoFast = canGoFast();

    // BUT... SYSCFG has to be clocked before libDaisy writes SYSCFG->PWRCR,
    // which it does from inside Init().
    // If you don't, then the request to enter VOS0 will fail.  The later
    // guard in system.cpp:415 
    //     while(!__HAL_PWR_GET_FLAG(PWR_FLAG_VOSRDY)) {}
    // still passed because VOS is indeed ready, just still at scale 1.
    if ( bWithFix ) {
        // (this can be done before HAL_Init() )
        __HAL_RCC_SYSCFG_CLK_ENABLE();
    }

    // true -> 480 MHz boost; false -> the 400 MHz default.
    hardware.Init(bCanGoFast);

    // gather the evidence to see if it worked out.  If you set a breakpoint you
    // print this out in the debugger to see what's going on.
    evidence_clockspeed.rev_id          = DBGMCU->IDCODE >> 16;
    evidence_clockspeed.syscfg_pwrcr    = SYSCFG->PWRCR;
    evidence_clockspeed.pwr_d3cr        = PWR->D3CR;
    evidence_clockspeed.pwr_csr1        = PWR->CSR1;
    evidence_clockspeed.pll1divr        = RCC->PLL1DIVR;
    evidence_clockspeed.flash_acr       = FLASH->ACR;
    evidence_clockspeed.apb4enr         = RCC->APB4ENR;
    evidence_clockspeed.boost_requested = bCanGoFast;
    evidence_clockspeed.vos0_active     = (SYSCFG->PWRCR & SYSCFG_PWRCR_ODEN) != 0u;

    // OK if we didn't want it, or if we did want it, we got it at VOS0 as per spec
    bool bOK = ! bCanGoFast || evidence_clockspeed.vos0_active;

    return bOK;
}

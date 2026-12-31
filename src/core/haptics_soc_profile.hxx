// SPDX-License-Identifier: MIT
//
// Declarative SoC / PMIC hardware profile table for spacewar-haptics (EpiHaptics).
// Pure C++17 POD/constexpr header: no WDK headers, zero floating-point, host-test-safe.
//
// SM7325 (Kodiak) / PM8350B / Nothing Phone (1) "spacewar" values match the live-verified constants
// from PM8350B_HAPTICS_SPEC.md, spmi_arb.hxx, pm8350b.hxx, play_plan.hxx, haptics_hw.hxx, and driver.cxx.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace epi {
namespace haptics {

enum HapticsSocId : uint32_t {
    kHapticsSocUnknown = 0u,
    kHapticsSocSm7325  = 1u,   // Qualcomm SM7325 (Kodiak) / PM8350B - Nothing Phone (1) "spacewar" [LIVE-VERIFIED]
};

struct HapticsSocProfile {
    // Identity
    uint32_t    socId;
    const char* socName;

    // SPMI PMIC Arbiter v5 memory map & execution environments
    uint64_t    spmiCorePhys;
    uint32_t    spmiCoreSize;
    uint64_t    spmiChnlsPhys;
    uint32_t    spmiChnlsSize;
    uint64_t    spmiObsrvrPhys;
    uint32_t    spmiObsrvrSize;
    uint64_t    spmiCnfgPhys;
    uint32_t    spmiArbVersionMajor;
    uint32_t    spmiAppsEe;         // EE0: APPS execution environment (writes HAP_CFG & HAP_PTN)
    uint32_t    spmiBoostEe;        // EE3: expected owner of HAP_BOOST on SM7325 (read-only from EE0)
    uint32_t    spmiPollLimitUs;

    // PM8350B slave ID, PPIDs, and expected TYPE<<8 | SUBTYPE peripheral IDs
    uint32_t    pmicSid;
    uint32_t    ppidCfg;            // (SID << 8) | 0xF0
    uint32_t    ppidPtn;            // (SID << 8) | 0xF1
    uint32_t    ppidBoost;          // (SID << 8) | 0xF2
    uint16_t    cfgId;
    uint16_t    ptnId;
    uint16_t    boostId;

    // LRA resonant parameters & braking
    uint32_t    lraResonantHz;
    uint32_t    lraPeriodUs;        // qcom,lra-period-us
    uint32_t    vmaxStepMv;
    uint8_t     brakePattern[8];    // qcom,brake-pattern
    uint32_t    brakePeriods;

    // Max / safe Vmax, Vrms, thermal step-down (duty guard), and watchdog limits
    uint32_t    directMaxVrmsMv;    // qcom,Vrms_mv
    uint32_t    directMaxMs;
    uint32_t    safeEffectVmaxMv;   // qcom,wf-vmax-mv
    uint32_t    clampVmaxMv;        // Boost 5 V clamp ceiling
    uint32_t    absoluteMaxVmaxMv;  // qcom,vmax-mv
    uint32_t    boostedMaxUs;       // Max pulse duration above safeEffectVmaxMv
    uint32_t    boostedRestFactor;  // Thermal cooldown rest multiplier in pulse lengths
    uint32_t    shortMaxUs;         // Max pulse duration at or below safeEffectVmaxMv
    uint32_t    fifoMaxSamples;
    uint32_t    backstopMarginMs;   // Watchdog backstop margin past drive deadline
    uint32_t    stopRetryMs;
    uint32_t    faultCheckUs;
    uint32_t    stopAttempts;
    uint32_t    enableDelayUs;
    uint32_t    boostWaitUs;
    uint32_t    boostPollUs;
};

// ---- SM7325 (Kodiak) / PM8350B - LIVE-PROVEN on Nothing Phone (1) "spacewar" ----
constexpr HapticsSocProfile kHapticsSocProfileSm7325 = {
    kHapticsSocSm7325,
    "SM7325",

    0x0C440000ULL,
    0x1100u,
    0x0C600000ULL,
    0x2000000u,
    0x0E600000ULL,
    0x100000u,
    0x0C40A000ULL,
    5u,
    0u,
    3u,
    1000u,

    3u,
    0x3F0u,
    0x3F1u,
    0x3F2u,
    0x150Au,
    0x150Bu,
    0x3101u,

    170u,
    5880u,
    50u,
    {0xFFu, 0x3Fu, 0x1Fu, 0u, 0u, 0u, 0u, 0u},
    3u,

    1270u,
    2000u,
    3600u,
    5000u,
    9150u,
    50000u,
    20u,
    500000u,
    256u,
    400u,
    50u,
    500u,
    3u,
    100u,
    20000u,
    200u,
};

static_assert((kHapticsSocProfileSm7325.pmicSid << 8 | 0xF0u) == kHapticsSocProfileSm7325.ppidCfg, "HAP_CFG PPID");
static_assert((kHapticsSocProfileSm7325.pmicSid << 8 | 0xF1u) == kHapticsSocProfileSm7325.ppidPtn, "HAP_PTN PPID");
static_assert((kHapticsSocProfileSm7325.pmicSid << 8 | 0xF2u) == kHapticsSocProfileSm7325.ppidBoost, "HAP_BOOST PPID");
static_assert(1000000u / kHapticsSocProfileSm7325.lraPeriodUs == kHapticsSocProfileSm7325.lraResonantHz, "LRA 170 Hz");
static_assert(kHapticsSocProfileSm7325.directMaxVrmsMv <= kHapticsSocProfileSm7325.safeEffectVmaxMv, "Vrms <= safe Vmax");
static_assert(kHapticsSocProfileSm7325.safeEffectVmaxMv <= kHapticsSocProfileSm7325.clampVmaxMv, "safe Vmax <= clamp Vmax");
static_assert(kHapticsSocProfileSm7325.clampVmaxMv <= kHapticsSocProfileSm7325.absoluteMaxVmaxMv, "clamp Vmax <= max Vmax");
static_assert(kHapticsSocProfileSm7325.boostedMaxUs <= kHapticsSocProfileSm7325.shortMaxUs, "boosted max <= short max");

constexpr const HapticsSocProfile* kHapticsSocProfiles[] = {
    &kHapticsSocProfileSm7325,
};
constexpr size_t kHapticsSocProfileCount = sizeof(kHapticsSocProfiles) / sizeof(kHapticsSocProfiles[0]);

constexpr const HapticsSocProfile* FindHapticsSocProfile(uint32_t socId) noexcept
{
    if (socId == kHapticsSocUnknown) return nullptr;
    for (size_t i = 0; i < kHapticsSocProfileCount; ++i) {
        if (kHapticsSocProfiles[i]->socId == socId) return kHapticsSocProfiles[i];
    }
    return nullptr;
}

constexpr const HapticsSocProfile& kActiveHapticsSocProfile = kHapticsSocProfileSm7325;

} // namespace haptics
} // namespace epi

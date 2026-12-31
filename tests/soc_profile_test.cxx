// SPDX-License-Identifier: MIT
//
// Host unit tests for HapticsSocProfile lookup table, SM7325 constants, and header wiring.
#include "check.hxx"
#include "../src/core/haptics_soc_profile.hxx"
#include "../src/core/play_plan.hxx"
#include <cstring>

using namespace epi::haptics;

static_assert(kHapticsSocProfileCount == 1u, "SM7325 profile registered");
static_assert(FindHapticsSocProfile(kHapticsSocSm7325) == &kHapticsSocProfileSm7325, "constexpr lookup SM7325");
static_assert(FindHapticsSocProfile(kHapticsSocUnknown) == nullptr, "constexpr lookup unknown");
static_assert(FindHapticsSocProfile(0xDEADu) == nullptr, "constexpr lookup invalid");
static_assert(&kActiveHapticsSocProfile == &kHapticsSocProfileSm7325, "active profile is SM7325");

static void ProfileLookup()
{
    CHECK(kHapticsSocProfileCount == 1u);
    CHECK(kHapticsSocProfiles[0] == &kHapticsSocProfileSm7325);
    CHECK(&kActiveHapticsSocProfile == &kHapticsSocProfileSm7325);
    CHECK(FindHapticsSocProfile(kHapticsSocSm7325) == &kHapticsSocProfileSm7325);
    CHECK(FindHapticsSocProfile(kHapticsSocUnknown) == nullptr);
    CHECK(FindHapticsSocProfile(999u) == nullptr);
    CHECK(FindHapticsSocProfile(0xFFFFFFFFu) == nullptr);
}

static void Sm7325ExactValues()
{
    const HapticsSocProfile& p = kActiveHapticsSocProfile;
    CHECK(p.socId == kHapticsSocSm7325);
    CHECK(std::strcmp(p.socName, "SM7325") == 0);

    // SPMI Arbiter v5
    CHECK(p.spmiCorePhys == 0x0C440000ULL && p.spmiCoreSize == 0x1100u);
    CHECK(p.spmiChnlsPhys == 0x0C600000ULL && p.spmiChnlsSize == 0x2000000u);
    CHECK(p.spmiObsrvrPhys == 0x0E600000ULL && p.spmiObsrvrSize == 0x100000u);
    CHECK(p.spmiCnfgPhys == 0x0C40A000ULL);
    CHECK(p.spmiArbVersionMajor == 5u);
    CHECK(p.spmiAppsEe == 0u && p.spmiBoostEe == 3u);
    CHECK(p.spmiPollLimitUs == 1000u);

    // PM8350B SID & peripherals
    CHECK(p.pmicSid == 3u);
    CHECK(p.ppidCfg == 0x3F0u && p.ppidPtn == 0x3F1u && p.ppidBoost == 0x3F2u);
    CHECK(p.cfgId == 0x150Au && p.ptnId == 0x150Bu && p.boostId == 0x3101u);

    // LRA resonant frequency & braking
    CHECK(p.lraResonantHz == 170u && p.lraPeriodUs == 5880u && p.vmaxStepMv == 50u);
    const uint8_t brake[8] = {0xFFu, 0x3Fu, 0x1Fu, 0u, 0u, 0u, 0u, 0u};
    CHECK(std::memcmp(p.brakePattern, brake, sizeof(brake)) == 0);
    CHECK(p.brakePeriods == 3u);

    // Max / safe Vmax, Vrms, watchdog & thermal step-down limits
    CHECK(p.directMaxVrmsMv == 1270u && p.directMaxMs == 2000u);
    CHECK(p.safeEffectVmaxMv == 3600u && p.clampVmaxMv == 5000u && p.absoluteMaxVmaxMv == 9150u);
    CHECK(p.boostedMaxUs == 50000u && p.boostedRestFactor == 20u && p.shortMaxUs == 500000u);
    CHECK(p.fifoMaxSamples == 256u);
    CHECK(p.backstopMarginMs == 400u && p.stopRetryMs == 50u);
    CHECK(p.faultCheckUs == 500u && p.stopAttempts == 3u && p.enableDelayUs == 100u);
    CHECK(p.boostWaitUs == 20000u && p.boostPollUs == 200u);
}

static void WiredConstantsMatchProfile()
{
    const HapticsSocProfile& p = kActiveHapticsSocProfile;
    CHECK(kCorePhys == p.spmiCorePhys && kCoreSize == p.spmiCoreSize);
    CHECK(kChnlsPhys == p.spmiChnlsPhys && kChnlsSize == p.spmiChnlsSize);
    CHECK(kObsrvrPhys == p.spmiObsrvrPhys && kObsrvrSize == p.spmiObsrvrSize);
    CHECK(kCnfgPhys == p.spmiCnfgPhys && kEe == p.spmiAppsEe && kPollLimitUs == p.spmiPollLimitUs);
    CHECK(kPpid[kCfg] == p.ppidCfg && kPpid[kPtn] == p.ppidPtn && kPpid[kBoost] == p.ppidBoost);
    CHECK(kCfgId == p.cfgId && kPtnId == p.ptnId && kBoostId == p.boostId);
    CHECK(kLraPeriodUs == p.lraPeriodUs && kVmaxStepMv == p.vmaxStepMv);
    CHECK(std::memcmp(kBrakePattern, p.brakePattern, sizeof(kBrakePattern)) == 0);
    CHECK(kBrakeUs == p.brakePeriods * p.lraPeriodUs);
    CHECK(kDirectMaxMv == p.directMaxVrmsMv && kDirectMaxMs == p.directMaxMs);
    CHECK(kShortMv == p.safeEffectVmaxMv && kAbsoluteMaxMv == p.absoluteMaxVmaxMv);
    CHECK(kBoostedMaxUs == p.boostedMaxUs && kBoostedRestFactor == p.boostedRestFactor && kShortMaxUs == p.shortMaxUs);
    CHECK(kFifoMaxSamples == p.fifoMaxSamples);
    CHECK(IsVersion5(0x50020000u) && !IsVersion5(0x40000000u) && !IsVersion5(0x60000000u));
}

int main()
{
    ProfileLookup();
    Sm7325ExactValues();
    WiredConstantsMatchProfile();
    std::printf("soc_profile_test: %d checks\n", g_checks);
    return 0;
}

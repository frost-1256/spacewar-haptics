// SPDX-License-Identifier: MIT
//
// Registers of the PM8350B high-voltage haptics block. See PM8350B_HAPTICS_SPEC.md, section 2.
#pragma once
#include "spmi_arb.hxx"

namespace epi {
namespace haptics {

inline constexpr uint32_t kRegRevision1 = 0x00, kRegRevision2 = 0x01, kRegType = 0x04, kRegSubtype = 0x05;

// Type << 8 | subtype, read from a Nothing Phone (1) on 2026-12-27.
inline constexpr uint16_t kCfgId = kActiveHapticsSocProfile.cfgId;
inline constexpr uint16_t kPtnId = kActiveHapticsSocProfile.ptnId;
inline constexpr uint16_t kBoostId = kActiveHapticsSocProfile.boostId;

namespace cfg {
inline constexpr uint32_t kStatusMsb = 0x09, kFaultStatus = 0x0C, kEnCtl = 0x46, kVmax = 0x48, kDrvWfSel = 0x49, kAutoShutdown = 0x4A,
                          kSpmiPlay = 0x4C, kSwrAccess = 0x4E, kBrakeMode = 0x50, kTlraOlHigh = 0x5C, kTlraOlLow = 0x5D,
                          kAutoresCfg = 0x63, kFaultClear = 0x66, kVmaxHeadroom = 0x67, kVsetCfg = 0x68, kModStatusSel = 0x70,
                          kModStatusXt = 0x71, kCalEn = 0x72;
inline constexpr uint8_t kEnable = 0x80, kPlayEnable = 0x80, kBrakeEnable = 0x08, kAutoresEnable = 0x80, kForceVregReady = 0x01;
inline constexpr uint8_t kDrvWfMask = 0x13, kDrvWfSine = 0x01;                      // bit 4 = 0: two's complement
inline constexpr uint8_t kBrakeModeMask = 0xCF, kBrakeClosedLoopSine = 0x41;        // gain x1
inline constexpr uint8_t kCalRcMask = 0x0C, kCalRcAuto = 0x04;
inline constexpr uint8_t kFaultClearAll = 0x07, kFaultShort = 0x04, kFaultAutores = 0x02, kFaultPower = 0x01;
}
namespace ptn {
inline constexpr uint32_t kDirectPlay = 0x26, kPattern1Tlra = 0x30, kPattern1 = 0x34, kBrakeAmp = 0x70;
inline constexpr uint32_t kV1DinMsb = 0x20, kV1DinLsb = 0x21, kV1Rate = 0x22, kV1Empty = 0x23;
inline constexpr uint32_t kV2Din = 0x20, kV2Rate = 0x24, kV2Empty = 0x2A;
inline constexpr uint8_t kRateMask = 0x0F, kEmptyMask = 0x0F;
inline constexpr uint32_t kV1Depth = 104, kV2Depth = 640;
}
namespace boost {
inline constexpr uint32_t kStatus4 = 0x0B, kHwFollow = 0x41, kVregEnable = 0x46, kV0Clamp = 0xF1, kV1Clamp = 0x70;
inline constexpr uint8_t kStatus4Busy = 0x01, kFollowEnable = 0x80, kVregOn = 0x80, kClamp5V = 0x01;
}

enum Source : uint8_t { kSrcFifo = 0, kSrcDirect = 1, kSrcPattern1 = 2 };

// The only registers that this driver ever writes.
constexpr bool WriteListed(uint32_t slot, uint32_t reg)
{
    if (slot == kCfg)
        return reg == cfg::kEnCtl || reg == cfg::kVmax || reg == cfg::kDrvWfSel || reg == cfg::kSpmiPlay || reg == cfg::kBrakeMode ||
               reg == cfg::kTlraOlHigh || reg == cfg::kTlraOlLow || reg == cfg::kAutoresCfg || reg == cfg::kFaultClear ||
               reg == cfg::kVsetCfg || reg == cfg::kModStatusSel || reg == cfg::kModStatusXt || reg == cfg::kCalEn;
    if (slot == kPtn)
        return (reg >= 0x20 && reg <= 0x24) || reg == ptn::kDirectPlay || reg == ptn::kV2Empty || reg == ptn::kPattern1Tlra ||
               reg == ptn::kPattern1Tlra + 1 || (reg >= ptn::kPattern1 && reg < ptn::kPattern1 + 24) ||
               (reg >= ptn::kBrakeAmp && reg < ptn::kBrakeAmp + 8);
    return false;
}

inline constexpr uint32_t kLraPeriodUs = kActiveHapticsSocProfile.lraPeriodUs;              // qcom,lra-period-us
inline constexpr uint32_t kVmaxStepMv = kActiveHapticsSocProfile.vmaxStepMv;
constexpr uint8_t EncodeVmax(uint32_t mv) { return static_cast<uint8_t>(mv / kVmaxStepMv); }    // rounds down

// 5 us per count. With automatic calibration the clock runs 1024/1000 fast.
constexpr uint32_t EncodePeriod(uint32_t us, bool autoCalibration)
{
    return (autoCalibration ? us * 1024 / 1000 : us) / 5 & 0xFFF;
}
static_assert(EncodePeriod(kLraPeriodUs, false) == 1176 && EncodePeriod(kLraPeriodUs, true) == 1204, "170 Hz");

inline constexpr uint8_t kBrakePattern[8] = {                                       // qcom,brake-pattern
    kActiveHapticsSocProfile.brakePattern[0], kActiveHapticsSocProfile.brakePattern[1],
    kActiveHapticsSocProfile.brakePattern[2], kActiveHapticsSocProfile.brakePattern[3],
    kActiveHapticsSocProfile.brakePattern[4], kActiveHapticsSocProfile.brakePattern[5],
    kActiveHapticsSocProfile.brakePattern[6], kActiveHapticsSocProfile.brakePattern[7],
};
inline constexpr uint32_t kBrakeUs = kActiveHapticsSocProfile.brakePeriods * kLraPeriodUs;

} // namespace haptics
} // namespace epi

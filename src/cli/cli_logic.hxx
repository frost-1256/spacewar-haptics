// SPDX-License-Identifier: MIT
//
// Arguments and texts of epihaptics.exe, without I/O. epihaptics_ioctl.h has to be included first.
#pragma once
#include <stdio.h>
#include <string.h>

namespace epi {
namespace haptics {
namespace cli {

enum class Verb { Usage, Probe, Status, Stop, Effect, Buzz, Demo };

struct Request {
    Verb What;
    unsigned Effect;        // EPIHAP_EFFECT_*
    unsigned Ms;
    unsigned Strength;
};

inline constexpr const char* kPresets[] = {"tick", "click", "heavy", "double", "thud"};
static_assert(sizeof(kPresets) / sizeof(kPresets[0]) == EPIHAP_EFFECT_DTS0, "presets");

// Decimal digits only.
inline bool ParseNumber(const char* text, unsigned low, unsigned high, unsigned* value)
{
    if (!text || !*text) return false;
    unsigned result = 0;
    for (; *text; ++text) {
        if (*text < '0' || *text > '9') return false;
        result = result * 10 + static_cast<unsigned>(*text - '0');
        if (result > high) return false;
    }
    *value = result;
    return result >= low;
}

// argv without the program name. Anything that is not understood completely is Usage: the motor
// must not start because of a typing mistake.
inline Request Parse(int argc, const char* const* argv)
{
    const Request usage = {Verb::Usage, 0, 0, 0};
    Request r = {Verb::Usage, 0, 0, 100};
    if (argc < 1) return usage;
    const char* verb = argv[0];
    int next = 1;
    bool strength = false;
    if (strcmp(verb, "probe") == 0) r.What = Verb::Probe;
    else if (strcmp(verb, "status") == 0) r.What = Verb::Status;
    else if (strcmp(verb, "stop") == 0) r.What = Verb::Stop;
    else if (strcmp(verb, "demo") == 0) r.What = Verb::Demo;
    else if (strcmp(verb, "buzz") == 0) {
        if (argc < 2 || !ParseNumber(argv[1], 1, 2000, &r.Ms)) return usage;
        r.What = Verb::Buzz;
        next = 2;
        if (argc > 2) {
            char number[4] = {};                    // "60" or "60%"
            size_t length = strlen(argv[2]);
            if (length > 0 && argv[2][length - 1] == '%') --length;
            if (length > 3) return usage;
            memcpy(number, argv[2], length);
            if (!ParseNumber(number, 1, 100, &r.Strength)) return usage;
            next = 3;
        }
    } else if (strcmp(verb, "effect") == 0) {
        if (argc < 2 || !ParseNumber(argv[1], 0, 5, &r.Effect)) return usage;
        r.Effect += EPIHAP_EFFECT_DTS0;
        r.What = Verb::Effect;
        next = 2;
        strength = true;
    } else {
        for (unsigned i = 0; i < EPIHAP_EFFECT_DTS0; ++i) {
            if (strcmp(verb, kPresets[i]) != 0) continue;
            r.What = Verb::Effect;
            r.Effect = i;
            strength = true;
        }
    }
    if (strength && next < argc) {
        if (strcmp(argv[next], "--strength") != 0 || next + 1 >= argc || !ParseNumber(argv[next + 1], 1, 100, &r.Strength)) return usage;
        next += 2;
    }
    return next == argc ? r : usage;
}

struct BlockText { unsigned Bit; const char* Text; };
inline constexpr BlockText kBlockTexts[] = {
    {EPIHAP_BLOCK_NOT_PROBED, "not probed since the driver was started"},
    {EPIHAP_BLOCK_MAP, "registers of the arbiter could not be mapped"},
    {EPIHAP_BLOCK_VERSION, "the PMIC arbiter is not version 5"},
    {EPIHAP_BLOCK_NO_APID, "a peripheral has no APID"},
    {EPIHAP_BLOCK_OWNER, "HAP_CFG or HAP_PTN is not owned by EE 0 (APPS)"},
    {EPIHAP_BLOCK_AMBIGUOUS, "a peripheral has several APIDs to choose from"},
    {EPIHAP_BLOCK_READ, "a peripheral could not be read"},
    {EPIHAP_BLOCK_CFG_ID, "HAP_CFG does not have the ID of the PM8350B (0x15/0x0A)"},
    {EPIHAP_BLOCK_PTN_ID, "HAP_PTN does not have the expected ID"},
    {EPIHAP_BLOCK_BOOST_ID, "HAP_BOOST does not have the expected ID"},
    {EPIHAP_BLOCK_BAD_OVERRIDE, "PatternId or BoostId in the registry is not a valid ID"},
    {EPIHAP_BLOCK_REVISION, "unknown revision"},
    {EPIHAP_BLOCK_BOOST_FOLLOW, "the boost converter does not follow HAP_CFG"},
};
inline const char* Verdict(unsigned blocked) { return blocked == 0 ? "SAFE_TO_DRIVE" : "BLOCKED"; }

inline const char* ErrorText(unsigned error)
{
    static constexpr const char* kTexts[] = {
        "none", "the device is not powered", "mapping failed", "the write gate is closed", "SPMI", "the boost converter is busy",
        "HAP_CFG is already playing for somebody else ('epihaptics stop' ends that)", "the FIFO is not empty", "the FIFO is too short",
        "short circuit reported by HAP_CFG", "THE MOTOR COULD NOT BE STOPPED", "a limit", "the motor has to rest", "stopped by the watchdog",
        "the boost converter stayed on after a stop, HAP_CFG was switched off"};
    return error < sizeof(kTexts) / sizeof(kTexts[0]) ? kTexts[error] : "?";
}
inline const char* BusText(unsigned status)
{
    static constexpr const char* kTexts[] = {"none", "refused by the driver", "not mapped", "busy", "timeout", "failure", "denied", "dropped", "bad status"};
    return status < sizeof(kTexts) / sizeof(kTexts[0]) ? kTexts[status] : "?";
}

struct RegisterName { unsigned Slot, Offset; const char* Name; };
inline constexpr RegisterName kKeyRegisters[] = {
    {0, 0x09, "STATUS_DATA_MSB"}, {0, 0x0A, "STATUS_DATA_LSB"}, {0, 0x0C, "FAULT_STATUS"}, {0, 0x46, "EN_CTL"}, {0, 0x48, "VMAX"}, {0, 0x49, "DRV_WF_SEL"}, {0, 0x4A, "AUTO_SHUTDOWN_CFG"},
    {0, 0x4C, "SPMI_PLAY"}, {0, 0x4E, "SWR_ACCESS"}, {0, 0x50, "BRAKE_MODE_CFG"}, {0, 0x5C, "TLRA_OL_HIGH"}, {0, 0x5D, "TLRA_OL_LOW"},
    {0, 0x63, "AUTORES_CFG"}, {0, 0x67, "VMAX_HDRM"}, {0, 0x68, "VSET_CFG"}, {0, 0x72, "CAL_EN"},
    {1, 0x08, "FIFO_READY_STS"}, {1, 0x24, "V2_FIFO_PLAY_RATE"}, {1, 0x26, "DIRECT_PLAY"}, {1, 0x30, "PTRN1_TLRA_MSB"}, {1, 0x31, "PTRN1_TLRA_LSB"},
    {2, 0x0B, "STATUS4"}, {2, 0x41, "HW_CTRL_FOLLOW"}, {2, 0x46, "VREG_EN"}, {2, 0x70, "V0P1_CLAMP"},
};

// 16 registers as text; "--" for what could not be read.
inline void FormatRow(const unsigned char* registers, unsigned valid, unsigned row, char (&line)[64])
{
    int n = snprintf(line, sizeof(line), "%02X:", row * 16);
    for (unsigned i = row * 16; i < row * 16 + 16; ++i)
        n += (valid >> (i / 8) & 1) != 0 ? snprintf(line + n, sizeof(line) - static_cast<size_t>(n), " %02X", registers[i])
                                         : snprintf(line + n, sizeof(line) - static_cast<size_t>(n), " --");
}

} // namespace cli
} // namespace haptics
} // namespace epi

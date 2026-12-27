// SPDX-License-Identifier: MIT
//
// Arguments and texts of epihaptics.exe.
#include <windows.h>
#include <winioctl.h>
#include "check.hxx"
#include "../src/epihaptics_ioctl.h"
#include "../src/core/haptics_hw.hxx"
#include "../src/cli/cli_logic.hxx"
#include <vector>
using namespace epi::haptics::cli;

static Request P(std::vector<const char*> args) { return Parse(static_cast<int>(args.size()), args.data()); }
static bool Bad(std::vector<const char*> args) { return P(args).What == Verb::Usage; }

int main()
{
    CHECK(P({"probe"}).What == Verb::Probe && P({"status"}).What == Verb::Status && P({"stop"}).What == Verb::Stop && P({"demo"}).What == Verb::Demo);
    const char* names[] = {"tick", "click", "heavy", "double", "thud"};
    for (unsigned i = 0; i < 5; ++i) {
        const Request r = P({names[i]});
        CHECK(r.What == Verb::Effect && r.Effect == i && r.Strength == 100);
        CHECK(strcmp(names[i], epi::haptics::kEffects[i].Name) == 0);
    }
    Request r = P({"thud", "--strength", "35"});
    CHECK(r.What == Verb::Effect && r.Effect == 4 && r.Strength == 35);
    r = P({"effect", "0"});
    CHECK(r.What == Verb::Effect && r.Effect == EPIHAP_EFFECT_DTS0 && strcmp(epi::haptics::kEffects[r.Effect].Name, "dts0") == 0);
    r = P({"effect", "5", "--strength", "1"});
    CHECK(r.Effect == 10 && r.Strength == 1);
    r = P({"buzz", "2000"});
    CHECK(r.What == Verb::Buzz && r.Ms == 2000 && r.Strength == 100);
    CHECK(P({"buzz", "1", "60%"}).Strength == 60 && P({"buzz", "1", "100"}).Strength == 100);

    CHECK(Bad({}) && Bad({"PROBE"}) && Bad({""}) && Bad({"probe", "x"}) && Bad({"stop", "now"}) && Bad({"demo", "--strength", "5"}));
    CHECK(Bad({"tick", "50"}) && Bad({"tick", "--strength"}) && Bad({"tick", "--strength", "0"}) && Bad({"tick", "--strength", "101"}));
    CHECK(Bad({"tick", "--strength", "50", "x"}) && Bad({"tick", "--strength", "5x"}) && Bad({"tick", "--strength", "-5"}));
    CHECK(Bad({"effect"}) && Bad({"effect", "6"}) && Bad({"effect", "a"}) && Bad({"effect", "99999999999"}));
    CHECK(Bad({"buzz"}) && Bad({"buzz", "0"}) && Bad({"buzz", "2001"}) && Bad({"buzz", "4294967297"}) && Bad({"buzz", "10", "0"}));
    CHECK(Bad({"buzz", "10", "%"}) && Bad({"buzz", "10", "101%"}) && Bad({"buzz", "10", "50", "50"}) && Bad({"buzz", "10", "50000"}) && Bad({"buzz", "10ms"}));

    CHECK(strcmp(Verdict(0), "SAFE_TO_DRIVE") == 0);
    unsigned all = 0;
    for (const BlockText& t : kBlockTexts) {                // every reason has a text
        CHECK((all & t.Bit) == 0);
        all |= t.Bit;
        CHECK(strcmp(Verdict(t.Bit), "BLOCKED") == 0);
    }
    CHECK(all == 0x1FFF);
    CHECK(strcmp(ErrorText(static_cast<unsigned>(epi::haptics::HwError::Killed)), "stopped by the watchdog") == 0 && strcmp(ErrorText(15), "?") == 0);
    CHECK(strcmp(ErrorText(static_cast<unsigned>(epi::haptics::HwError::Gate)), "the write gate is closed") == 0);
    CHECK(strcmp(BusText(static_cast<unsigned>(epi::haptics::SpmiStatus::BadStatus)), "bad status") == 0 && strcmp(BusText(9), "?") == 0);

    unsigned char regs[256];
    for (unsigned i = 0; i < 256; ++i) regs[i] = static_cast<unsigned char>(i);
    char line[64];
    FormatRow(regs, ~0u, 15, line);
    CHECK(strcmp(line, "F0: F0 F1 F2 F3 F4 F5 F6 F7 F8 F9 FA FB FC FD FE FF") == 0);
    FormatRow(regs, 0x4, 1, line);
    CHECK(strcmp(line, "10: 10 11 12 13 14 15 16 17 -- -- -- -- -- -- -- --") == 0);
    CHECK(sizeof(EPIHAP_FIFO) == 16 + 256 && sizeof(EPIHAP_PROBE_RESULT) == sizeof(EPIHAP_STATUS) + 12 + 768);
    std::printf("cli_test: %d checks\n", g_checks);
}

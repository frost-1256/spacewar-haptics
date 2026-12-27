// SPDX-License-Identifier: MIT
//
// epihaptics.exe: the vibration motor through \\.\EpiHaptics. 
// Exit codes: 0 success, 1 failure, 2 wrong usage, 3 probe: BLOCKED.
#include <windows.h>
#include <winioctl.h>
#include "../epihaptics_ioctl.h"
#include "cli_logic.hxx"

using namespace epi::haptics::cli;

namespace {

HANDLE g_device = INVALID_HANDLE_VALUE;
constexpr const char* kPeripheralNames[] = {"HAP_CFG", "HAP_PTN", "HAP_BOOST"};

int Usage()
{
    fputs("epihaptics probe                       read-only check of the hardware, SAFE_TO_DRIVE or BLOCKED\n"
          "epihaptics status                      state and counters of the driver, no hardware access\n"
          "epihaptics stop                        stops the motor\n"
          "epihaptics tick|click|heavy|double|thud [--strength 1..100]\n"
          "epihaptics effect <0..5> [--strength 1..100]   effects of the device tree\n"
          "epihaptics buzz <1..2000 ms> [strength 1..100%]\n"
          "epihaptics demo                        tick, click, heavy, double, thud\n", stderr);
    return 2;
}

bool Send(DWORD code, void* in, DWORD inSize, void* out, DWORD outSize, DWORD* error)
{
    DWORD written = 0;
    const bool ok = DeviceIoControl(g_device, code, in, inSize, out, outSize, &written, nullptr) != 0;
    *error = ok ? 0 : GetLastError();
    return ok && written == outSize;
}

void PrintBlocked(ULONG blocked)
{
    for (const BlockText& text : kBlockTexts)
        if ((blocked & text.Bit) != 0) printf("  - %s\n", text.Text);
}

void PrintStatus(const EPIHAP_STATUS& s)
{
    printf("powered         %s, %s\n", (s.Flags & EPIHAP_FLAG_POWERED) != 0 ? "yes" : "no", (s.Flags & EPIHAP_FLAG_PLAYING) != 0 ? "PLAYING" : "idle");
    printf("PMIC arbiter    0x%08lX%s\n", s.ArbiterVersion, s.ArbiterVersion >> 28 == 5 ? " (v5)" : "");
    for (unsigned i = 0; i < EPIHAP_PERIPHERALS; ++i) {
        const EPIHAP_PERIPHERAL& p = s.Peripherals[i];
        printf("%-10s      PPID 0x%03lX ", kPeripheralNames[i], p.Ppid);
        if (p.Apid == EPIHAP_NO_APID) {
            printf("not found\n");
            continue;
        }
        printf("APID %lu, owner EE%lu (%lu mapped, %lu owned), type 0x%02lX subtype 0x%02lX (", p.Apid, p.Owner, p.MapEntries, p.OwnedEntries,
               p.Id >> 8, p.Id & 0xFF);
        if (p.ExpectedId == 0) printf("bad override");
        else printf(p.Id == p.ExpectedId ? "as expected" : "EXPECTED 0x%04lX", p.ExpectedId);
        printf("), revision %lu.%lu\n", p.Revision >> 8, p.Revision & 0xFF);
    }
    printf("last error      %s", ErrorText(s.LastError));
    if (s.LastLimit != 0) printf(", limit %lu, retry in %lu ms", s.LastLimit, s.RetryMs);
    printf("\nlast bus error  %s", BusText(s.LastBusError));
    if (s.LastBusError != 0) printf(" at 0x%04lX", s.LastBusRegister);
    printf("\nlast fault      0x%02lX\n", s.LastFault);
    printf("played          %lu, stopped %lu by time, %lu on request, %lu by the watchdog\n", s.Plays, s.TimedStops, s.RequestedStops, s.WatchdogStops);
    printf("SPMI            %lu reads, %lu writes, %lu errors\n", s.BusReads, s.BusWrites, s.BusErrors);
    printf("verdict         %s\n", Verdict(s.Blocked));
    PrintBlocked(s.Blocked);
}

int Fail(DWORD error)
{
    EPIHAP_STATUS s = {};
    DWORD ignored = 0;
    fprintf(stderr, "epihaptics: request failed, error %lu\n", error);
    if (!Send(IOCTL_EPIHAP_STATUS, nullptr, 0, &s, sizeof(s), &ignored)) return 1;
    fprintf(stderr, "last error: %s\n", ErrorText(s.LastError));
    if (error == ERROR_BUSY) fprintf(stderr, "try again in %lu ms\n", s.RetryMs);
    if (error == ERROR_ACCESS_DENIED) {
        printf("%s\n", Verdict(s.Blocked));
        PrintBlocked(s.Blocked);
    }
    return 1;
}

int Probe()
{
    static EPIHAP_PROBE_RESULT r;
    DWORD error = 0;
    if (!Send(IOCTL_EPIHAP_PROBE, nullptr, 0, &r, sizeof(r), &error)) return Fail(error);
    PrintStatus(r.Status);
    printf("\nkey registers\n");
    for (const RegisterName& name : kKeyRegisters) {
        if ((r.Valid[name.Slot] >> (name.Offset / 8) & 1) == 0) continue;
        printf("  0x%04X  %-18s 0x%02X\n", 0xF000 + name.Slot * 0x100 + name.Offset, name.Name, r.Registers[name.Slot][name.Offset]);
    }
    for (unsigned slot = 0; slot < EPIHAP_PERIPHERALS; ++slot) {
        printf("\n%s (0x%04X)\n", kPeripheralNames[slot], 0xF000 + slot * 0x100);
        for (unsigned row = 0; row < 16; ++row) {
            char line[64];
            FormatRow(r.Registers[slot], r.Valid[slot], row, line);
            printf("  %s\n", line);
        }
    }
    printf("\n%s\n", Verdict(r.Status.Blocked));
    PrintBlocked(r.Status.Blocked);
    return r.Status.Blocked == 0 ? 0 : 3;
}

bool PlayEffect(unsigned effect, unsigned strength, DWORD* error)
{
    EPIHAP_EFFECT in = {effect, strength, 0};
    return Send(IOCTL_EPIHAP_PLAY_EFFECT, &in, sizeof(in), nullptr, 0, error);
}

} // namespace

int main(int argc, char** argv)
{
    const Request request = Parse(argc - 1, argv + 1);
    if (request.What == Verb::Usage) return Usage();
    g_device = CreateFileW(EPIHAPTICS_USER_PATH, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (g_device == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        fprintf(stderr, "epihaptics: cannot open \\\\.\\EpiHaptics, error %lu%s\n", error,
                error == ERROR_ACCESS_DENIED ? " (only for the user at the device)" : error == ERROR_FILE_NOT_FOUND ? " (driver not started)" : "");
        return 1;
    }
    DWORD error = 0;
    switch (request.What) {
    case Verb::Probe: return Probe();
    case Verb::Status: {
        EPIHAP_STATUS s = {};
        if (!Send(IOCTL_EPIHAP_STATUS, nullptr, 0, &s, sizeof(s), &error)) return Fail(error);
        PrintStatus(s);
        return 0;
    }
    case Verb::Stop:
        if (!Send(IOCTL_EPIHAP_STOP, nullptr, 0, nullptr, 0, &error)) return Fail(error);
        break;
    case Verb::Effect:
        if (!PlayEffect(request.Effect, request.Strength, &error)) return Fail(error);
        break;
    case Verb::Buzz: {
        EPIHAP_DIRECT in = {request.Ms, request.Strength};
        if (!Send(IOCTL_EPIHAP_PLAY_DIRECT, &in, sizeof(in), nullptr, 0, &error)) return Fail(error);
        break;
    }
    case Verb::Demo:
        for (unsigned effect = 0; effect < EPIHAP_EFFECT_DTS0; ++effect) {
            printf("%s\n", kPresets[effect]);
            if (!PlayEffect(effect, 100, &error)) return Fail(error);
            Sleep(900);
        }
        break;
    default:
        return Usage();
    }
    printf("ok\n");
    return 0;
}

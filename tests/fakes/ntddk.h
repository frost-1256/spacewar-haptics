// SPDX-License-Identifier: MIT
//
// The part of the WDK that driver.cxx uses, for driver_test.cxx. The fakes check IRQL, locks,
// mappings and lifetime; hardware access ends in the board model. Time only passes in the waits
// of the driver and in System::Run().
#pragma once
#define WIN32_NO_STATUS
#include <windows.h>
#include <winioctl.h>
#include <winternl.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <functional>
#include <map>
#include <string>
#include "../board_model.hxx"

struct FakeKernel {
    Board Hw;
    int Irql = 0, WaitLocks = 0, SpinLocks = 0, OpenKeys = 0;
    std::multimap<ULONGLONG, std::pair<size_t, ULONG>> Mapped;   // the same page may be mapped twice
    int Maps = 0, FailMap = 0;                      // fail the n-th mapping
    std::map<std::wstring, ULONG> Parameters;
    std::function<void()> DuringSleep, AfterSpinLock;
};
inline FakeKernel* g_k;
#define PASSIVE() CHECK(g_k->Irql == 0 && g_k->SpinLocks == 0)

using PHYSICAL_ADDRESS = LARGE_INTEGER;
constexpr ULONGLONG kFakeVa = 0x7A0000000000ull;
inline void* MmMapIoSpaceEx(PHYSICAL_ADDRESS address, size_t size, ULONG protect)
{
    PASSIVE();
    const ULONGLONG pa = static_cast<ULONGLONG>(address.QuadPart);
    const bool arbiter = pa == 0x0C440000 || pa == 0x0C40A000;
    CHECK(protect == static_cast<ULONG>((arbiter ? PAGE_READONLY : PAGE_READWRITE) | PAGE_NOCACHE) && pa % 0x1000 == 0);
    CHECK(size == (pa == 0x0C440000 ? 0x2000u : 0x1000u));
    CHECK(!(pa >= 0x0E700000 && pa < 0x0E7A0000));                          // intr
    CHECK(g_k->Mapped.size() < 7);                  // no leak
    ++g_k->Maps;
    if (g_k->FailMap && --g_k->FailMap == 0) return nullptr;
    g_k->Mapped.insert({pa, {size, protect}});
    return reinterpret_cast<void*>(kFakeVa + pa);
}
inline void MmUnmapIoSpace(void* va, size_t size)
{
    PASSIVE();
    const auto it = g_k->Mapped.find(reinterpret_cast<ULONGLONG>(va) - kFakeVa);
    CHECK(it != g_k->Mapped.end() && it->second.first == size);
    g_k->Mapped.erase(it);
}
inline ULONGLONG FakePa(const volatile ULONG* reg, bool write)
{
    const ULONGLONG pa = reinterpret_cast<ULONGLONG>(reg) - kFakeVa;
    bool ok = false;
    for (const auto& m : g_k->Mapped)
        ok = ok || (pa >= m.first && pa + 4 <= m.first + m.second.first && (!write || (m.second.second & PAGE_READWRITE) != 0));
    CHECK(ok);
    // The arbiter under HwLock, channels under BusLock.
    CHECK(pa >= 0x0C600000 ? g_k->SpinLocks == 1 : g_k->WaitLocks == 1);
    return pa;
}
inline ULONG READ_REGISTER_ULONG(volatile ULONG* reg) { return g_k->Hw.Read32(FakePa(reg, false)); }
inline void WRITE_REGISTER_ULONG(volatile ULONG* reg, ULONG value) { g_k->Hw.Write32(FakePa(reg, true), value); }
inline void KeStallExecutionProcessor(ULONG us) { CHECK(us <= 50); g_k->Hw.Advance(us); }
inline LARGE_INTEGER KeQueryPerformanceCounter(LARGE_INTEGER* frequency)
{
    LARGE_INTEGER now;
    frequency->QuadPart = 19200000;
    now.QuadPart = static_cast<LONGLONG>(g_k->Hw.Now * 96 / 5);
    return now;
}
enum { KernelMode };
inline NTSTATUS KeDelayExecutionThread(int, BOOLEAN, LARGE_INTEGER* due)
{
    PASSIVE();
    CHECK(due->QuadPart < 0);
    g_k->Hw.Advance(static_cast<uint64_t>(-due->QuadPart / 10));
    if (g_k->DuringSleep) g_k->DuringSleep();
    return STATUS_SUCCESS;
}

#ifndef DECLARE_CONST_UNICODE_STRING
#define DECLARE_CONST_UNICODE_STRING(name, text) \
    const UNICODE_STRING name = {sizeof(text) - sizeof(wchar_t), sizeof(text), const_cast<wchar_t*>(text)}
#endif
struct DRIVER_OBJECT;
using PDRIVER_OBJECT = DRIVER_OBJECT*;
using DRIVER_INITIALIZE = NTSTATUS(PDRIVER_OBJECT, PUNICODE_STRING);

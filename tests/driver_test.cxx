// SPDX-License-Identifier: MIT
//
// The driver itself (driver.cxx) on fakes of KMDF, down to the registers of the arbiter.
#include "fakes/ntddk.h"
#include "../src/driver/driver.cxx"
#include <memory>

struct System {
    FakeKernel Kernel;
    std::unique_ptr<FakeDevice> Device = std::make_unique<FakeDevice>();
    Board& B = Kernel.Hw;
    bool StopTimerLost = false;

    System()
    {
        g_k = &Kernel;
        g_device = Device.get();
    }
    FakeTimer& Backstop() { return Device->Timers[0]; }
    FakeTimer& StopTimer() { return Device->Timers[1]; }

    void Load()
    {
        CHECK(DriverEntry(nullptr, nullptr) == STATUS_SUCCESS);
        FakeInit init;
        CHECK(g_add(nullptr, &init) == STATUS_SUCCESS);
        CHECK(Device->Init.Name == L"\\Device\\EpiHaptics" && Device->Link == L"\\DosDevices\\EpiHaptics" && Device->Init.Secure);
        CHECK(Device->Init.Sddl == L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;IU)");     // nobody else, and no full access
        CHECK(!Backstop().Passive && StopTimer().Passive && Device->TimerCount == 2);
        Wake();
        CHECK(B.MmioReads == 0 && B.MmioWrites == 0 && Kernel.Maps == 0);
    }
    void Wake() { CHECK(Device->Init.Power.EvtDeviceD0Entry(g_device, WdfPowerDeviceD3) == STATUS_SUCCESS); Idle(); }
    void Sleep(WDF_POWER_DEVICE_STATE state = WdfPowerDeviceD3)
    {
        CHECK(Device->Init.Power.EvtDeviceD0Exit(g_device, state) == STATUS_SUCCESS);
        Idle();
        CHECK(!Backstop().Armed && !StopTimer().Armed);
    }
    void Release()
    {
        CHECK(Device->Init.Power.EvtDeviceReleaseHardware(g_device, nullptr) == STATUS_SUCCESS);
        Idle();
        CHECK(Kernel.Mapped.empty() && !Backstop().Armed && !StopTimer().Armed);
    }
    void Idle() const { CHECK(Kernel.Irql == 0 && Kernel.WaitLocks == 0 && Kernel.SpinLocks == 0 && Kernel.OpenKeys == 0); }

    void FireBackstop()
    {
        const int irql = Kernel.Irql;
        Kernel.Irql = 2;
        Backstop().Armed = false;
        Backstop().Run(&Backstop());
        Kernel.Irql = irql;
    }
    void FireStopTimer() { StopTimer().Armed = false; StopTimer().Run(&StopTimer()); Idle(); }
    // Lets time pass and runs what is due, in order.
    void Run(uint64_t us)
    {
        const uint64_t end = B.Now + us;
        for (;;) {
            FakeTimer* next = nullptr;
            for (FakeTimer& t : Device->Timers)
                if (t.Armed && t.Due <= end && !(&t == &StopTimer() && StopTimerLost) && (!next || t.Due < next->Due)) next = &t;
            if (!next) break;
            if (next->Due > B.Now) B.Now = next->Due;
            if (next == &Backstop()) FireBackstop();
            else FireStopTimer();
        }
        if (B.Now < end) B.Now = end;
    }

    NTSTATUS Ioctl(ULONG code, void* in, size_t inSize, void* out, size_t outSize, ULONG_PTR* written = nullptr)
    {
        FakeRequest r = {in, inSize, out, outSize, 0, 0, 0};
        Device->Queue.Io(&Device->Queue, &r, outSize, inSize, code);
        CHECK(r.Completed == 1);
        Idle();
        if (written) *written = r.Written;
        return r.Status;
    }
    EPIHAP_STATUS Status()
    {
        EPIHAP_STATUS s;
        ULONG_PTR written = 0;
        const uint32_t before = B.MmioReads + B.MmioWrites;
        CHECK(Ioctl(IOCTL_EPIHAP_STATUS, nullptr, 0, &s, sizeof(s), &written) == STATUS_SUCCESS && written == sizeof(s) && s.Version == 1);
        CHECK(before == B.MmioReads + B.MmioWrites);
        return s;
    }
    NTSTATUS Probe(EPIHAP_PROBE_RESULT* r)
    {
        ULONG_PTR written = 0;
        const uint32_t writes = B.SpmiWrites;
        const NTSTATUS status = Ioctl(IOCTL_EPIHAP_PROBE, nullptr, 0, r, sizeof(*r), &written);
        CHECK(B.SpmiWrites == writes && (status != STATUS_SUCCESS || written == sizeof(*r)));
        return status;
    }
    NTSTATUS Direct(ULONG ms, ULONG strength = 100) { EPIHAP_DIRECT in = {ms, strength}; return Ioctl(IOCTL_EPIHAP_PLAY_DIRECT, &in, sizeof(in), nullptr, 0); }
    NTSTATUS Effect(ULONG e, ULONG strength = 100, ULONG mv = 0) { EPIHAP_EFFECT in = {e, strength, mv}; return Ioctl(IOCTL_EPIHAP_PLAY_EFFECT, &in, sizeof(in), nullptr, 0); }
    NTSTATUS Stop() { return Ioctl(IOCTL_EPIHAP_STOP, nullptr, 0, nullptr, 0); }
};

static void LoadAndProbe()
{
    System s;
    s.B.WritesForbidden = true;
    s.Load();
    CHECK(s.Status().Blocked == EPIHAP_BLOCK_NOT_PROBED && s.Kernel.Maps == 0);
    auto r = std::make_unique<EPIHAP_PROBE_RESULT>();
    CHECK(s.Probe(r.get()) == STATUS_SUCCESS && r->Status.Blocked == 0 && r->Status.BusWrites == 0);
    CHECK(r->Status.ArbiterVersion == 0x50020000 && r->Valid[0] == ~0u && r->Valid[2] == ~0u);
    CHECK(memcmp(r->Registers[0], s.B.Regs[0], 256) == 0 && memcmp(r->Registers[1], s.B.Regs[1], 256) == 0);
    const EPIHAP_PERIPHERAL& p = r->Status.Peripherals[0];
    CHECK(p.Ppid == 0x3F0 && p.Apid == 161 && p.Owner == 0 && p.MapEntries == 1 && p.OwnedEntries == 1 && p.Id == 0x150A && p.ExpectedId == 0x150A);
    CHECK(r->Status.Peripherals[2].ExpectedId == 0x3101 && r->Status.Peripherals[2].Owner == 3 && r->Status.Peripherals[1].ExpectedId == 0x150B && r->Status.Peripherals[2].Revision == 1);
    // Only our own pages. 161 and 162 share a page of obsrvr, which is mapped once per peripheral.
    const std::vector<ULONGLONG> pages = {0x0C40A000, 0x0C440000, 0x0C600000 + 161 * 0x10000, 0x0C600000 + 162 * 0x10000, 0x0E605000, 0x0E601000};
    CHECK(s.Kernel.Mapped.size() == 7);
    for (ULONGLONG page : pages) CHECK(s.Kernel.Mapped.count(page) == (page == 0x0E605000 ? 2u : 1u));
    // Twice, too short, unknown request
    CHECK(s.Probe(r.get()) == STATUS_SUCCESS && s.Kernel.Mapped.size() == 7);
    char tiny[64];
    CHECK(s.Ioctl(IOCTL_EPIHAP_PROBE, nullptr, 0, tiny, sizeof(tiny)) == STATUS_BUFFER_TOO_SMALL);
    CHECK(s.Ioctl(IOCTL_EPIHAP_STATUS, nullptr, 0, tiny, sizeof(tiny)) == STATUS_BUFFER_TOO_SMALL);
    CHECK(s.Ioctl(IOCTL_EPIHAP_PLAY_FIFO, tiny, sizeof(tiny), nullptr, 0) == STATUS_BUFFER_TOO_SMALL);
    CHECK(s.Ioctl(EPIHAP_CODE(6, FILE_WRITE_ACCESS), nullptr, 0, nullptr, 0) == STATUS_INVALID_DEVICE_REQUEST);
    s.Sleep(WdfPowerDeviceD3Final);
    s.Release();
    CHECK(s.B.SpmiWrites == 0);
}

static void ClosedGate()
{
    System s;
    s.Kernel.Parameters = {{L"PatternId", 0x150C}, {L"BoostId", 0x13101}};
    s.B.WritesForbidden = true;
    s.Load();
    EPIHAP_FIFO f = {};
    f.Rate = 8; f.StrengthPct = 100; f.Count = 4;
    CHECK(s.Direct(100) == STATUS_ACCESS_DENIED && s.Effect(0) == STATUS_ACCESS_DENIED && s.Stop() == STATUS_ACCESS_DENIED);
    CHECK(s.Ioctl(IOCTL_EPIHAP_PLAY_FIFO, &f, sizeof(f), nullptr, 0) == STATUS_ACCESS_DENIED);
    EPIHAP_STATUS st = s.Status();
    CHECK(st.Blocked == (EPIHAP_BLOCK_PTN_ID | EPIHAP_BLOCK_BAD_OVERRIDE) && st.BusWrites == 0 && st.Plays == 0 && st.Peripherals[1].Id == 0x150B && st.Peripherals[1].ExpectedId == 0x150C && st.Peripherals[2].ExpectedId == 0);
    CHECK(!s.Backstop().Armed && !s.StopTimer().Armed);
    s.Kernel.Parameters = {{L"BoostId", 0x3102}};
    CHECK(s.Effect(0) == STATUS_ACCESS_DENIED);
    s.Kernel.Parameters = {{L"PatternId", 0x1150B}};
    CHECK(s.Effect(0) == STATUS_ACCESS_DENIED);
    s.B.WritesForbidden = false;                            // the zeros of 1.0.0.1; works without a restart
    s.Kernel.Parameters = {{L"PatternId", 0}, {L"BoostId", 0}};
    CHECK(s.Effect(0) == STATUS_SUCCESS);
    s.Run(1000000);
    CHECK(s.B.Idle());
    for (int n = 1; n <= 7; ++n) {                          // any mapping fails
        System m;
        m.B.WritesForbidden = true;
        m.Load();
        m.Kernel.FailMap = n;
        CHECK(m.Effect(0) == STATUS_ACCESS_DENIED && (m.Status().Blocked & EPIHAP_BLOCK_MAP) != 0);
        m.Sleep();
        m.Release();
    }
}

static void TimedPlay()
{
    System s;
    s.Load();
    CHECK(s.Direct(200, 100) == STATUS_SUCCESS && s.B.MotorOn());
    CHECK((s.Status().Flags & EPIHAP_FLAG_PLAYING) != 0);
    s.Run(190000);
    CHECK(s.B.MotorOn());
    s.Run(300000);
    CHECK(s.B.Idle() && s.B.LastOnUs >= 199000 && s.B.LastOnUs <= 202000);
    EPIHAP_STATUS st = s.Status();
    CHECK(st.TimedStops == 1 && st.WatchdogStops == 0 && st.Plays == 1 && st.Flags == EPIHAP_FLAG_POWERED && st.LastError == 0);
    CHECK(!s.Backstop().Armed && !s.StopTimer().Armed);
    for (ULONG e = 0; e < EPIHAP_EFFECT_COUNT; ++e) {
        CHECK(s.Effect(e) == STATUS_SUCCESS && s.B.MotorOn() && s.B.StartVmaxMv <= 3600);
        s.Run(400000);
        CHECK(s.B.Idle());
    }
    EPIHAP_FIFO f = {};
    f.Rate = EPIHAP_RATE_8KHZ; f.StrengthPct = 50; f.Count = 5;
    for (int i = 0; i < 5; ++i) f.Samples[i] = static_cast<signed char>(-i);
    CHECK(s.Ioctl(IOCTL_EPIHAP_PLAY_FIFO, &f, sizeof(f), nullptr, 0) == STATUS_SUCCESS && s.B.Fifo.size() == 8 && s.B.Fifo[4] == -4 && s.B.StartVmaxMv == 1800);
    s.Run(100000);
    CHECK(s.B.Idle());
    f.Rate = 0; f.Count = 86;
    CHECK(s.Ioctl(IOCTL_EPIHAP_PLAY_FIFO, &f, sizeof(f), nullptr, 0) == STATUS_INVALID_PARAMETER);
    f.Count = 0xFFFFFFFF;
    CHECK(s.Ioctl(IOCTL_EPIHAP_PLAY_FIFO, &f, sizeof(f), nullptr, 0) == STATUS_INVALID_PARAMETER);
    CHECK(s.Direct(2001) == STATUS_INVALID_PARAMETER && s.Direct(0) == STATUS_INVALID_PARAMETER && s.Direct(10, 101) == STATUS_INVALID_PARAMETER);
    CHECK(s.Effect(EPIHAP_EFFECT_COUNT) == STATUS_INVALID_PARAMETER && s.Effect(3, 100, 5000) == STATUS_INVALID_PARAMETER && s.Effect(1, 100, 9151) == STATUS_INVALID_PARAMETER);
    s.Run(5000000);
    CHECK(s.Effect(1, 100, 9150) == STATUS_SUCCESS);
    s.Run(60000);
    CHECK(s.B.Idle() && s.Effect(1, 100, 9150) == STATUS_DEVICE_BUSY && s.Status().RetryMs > 0 && !s.Backstop().Armed);
    CHECK(s.Status().WatchdogStops == 0);
}

static void StopAndReplace()
{
    System s;
    s.Load();
    CHECK(s.Direct(2000) == STATUS_SUCCESS);
    s.Run(100000);
    CHECK(s.Stop() == STATUS_SUCCESS && s.B.Idle() && !s.Backstop().Armed && s.Status().RequestedStops == 1);
    s.Run(3000000);
    CHECK(s.Status().TimedStops == 0);
    // A refused request leaves the motor and its timers alone.
    CHECK(s.Direct(1000) == STATUS_SUCCESS);
    const ULONGLONG due = s.StopTimer().Due, backstop = s.Backstop().Due;
    CHECK(s.Direct(5000) == STATUS_INVALID_PARAMETER && s.Effect(99) == STATUS_INVALID_PARAMETER && s.B.MotorOn());
    CHECK(s.Effect(3, 100, 5000) == STATUS_INVALID_PARAMETER && s.B.MotorOn());     // refused later than the others
    CHECK(s.StopTimer().Due == due && s.Backstop().Due == backstop && s.StopTimer().Armed);
    // A new one gets its own time; the callback of the old one comes too late and does nothing.
    s.Run(990000);
    CHECK(s.B.MotorOn() && s.Direct(1500) == STATUS_SUCCESS && s.B.Starts == 3);
    s.FireStopTimer();
    CHECK(s.B.MotorOn() && s.StopTimer().Armed);
    s.Run(1400000);
    CHECK(s.B.MotorOn());
    s.Run(200000);
    CHECK(s.B.Idle() && s.B.LastOnUs <= 1502000 && s.Status().WatchdogStops == 0);
    s.FireStopTimer();                                      // and after the end
    CHECK(s.B.Idle() && s.Status().TimedStops == 1);
}

static void Watchdog()
{
    // The thread that should stop the motor never runs.
    System s;
    s.Load();
    CHECK(s.Direct(2000) == STATUS_SUCCESS);
    s.StopTimerLost = true;
    s.Run(10000000);
    CHECK(!s.B.MotorOn() && s.B.Regs[0][0x4C] == 0 && s.B.Regs[0][0x46] == 0 && s.B.LastOnUs <= 2500000);
    CHECK(s.Status().WatchdogStops == 1);
    s.StopTimerLost = false;
    s.Run(10);
    CHECK(s.B.Dead() && !s.StopTimer().Armed && !s.Backstop().Armed);
    CHECK(s.Effect(1) == STATUS_SUCCESS && s.B.MotorOn());  // usable again
    s.Run(1000000);
    CHECK(s.B.Idle());

    // The bus fails when the time is up: tried until it works.
    CHECK(s.Direct(100) == STATUS_SUCCESS);
    s.B.FailWrites = 2;
    s.Run(1500000);
    CHECK(s.B.MotorOn() && s.StopTimer().Armed && s.Backstop().Armed && s.Status().LastError == static_cast<ULONG>(HwError::StopFailed));
    s.B.FailWrites = 0;
    s.Run(100000);
    CHECK(s.B.Idle() && !s.StopTimer().Armed && !s.Backstop().Armed);

    // Armed before the motor starts: the backstop strikes after any bus transaction of a play.
    int total = 0;
    {
        System c;
        c.Load();
        CHECK(c.Effect(0) == STATUS_SUCCESS);
        c.Run(1000000);
        c.Kernel.AfterSpinLock = [&] { ++total; if (c.B.MotorOn()) CHECK(c.Backstop().Armed); };
        CHECK(c.Direct(500) == STATUS_SUCCESS);
        c.Kernel.AfterSpinLock = nullptr;
        c.Run(3000000);
    }
    CHECK(total >= 15);
    for (int at = 1; at <= total; ++at) {
        System c;
        c.Load();
        CHECK(c.Effect(0) == STATUS_SUCCESS);
        c.Run(1000000);
        int n = 0;
        c.Kernel.AfterSpinLock = [&] {
            if (++n != at) return;
            c.FireBackstop();
            CHECK(!c.B.MotorOn());
        };
        const NTSTATUS status = c.Direct(500);
        c.Kernel.AfterSpinLock = nullptr;
        CHECK(!c.B.MotorOn() || status == STATUS_SUCCESS);
        c.Run(3000000);
        CHECK(c.B.Quiet() && !c.StopTimer().Armed && !c.Backstop().Armed);
    }
}

// After a boot nobody runs "probe": the first play checks the hardware by itself, and only plays if all is well.
static void FirstPlay()
{
    for (const bool blocked : {false, true}) for (int first = 0; first < 3; ++first) for (const bool slept : {false, true}) {
        System s;
        if (blocked) s.B.Owner[162] = 1;
        s.B.WritesForbidden = blocked;
        s.Load();
        if (slept) { if (!blocked) CHECK(s.Effect(0) == STATUS_SUCCESS); s.Sleep(); s.Wake(); }
        CHECK(s.Status().Blocked == EPIHAP_BLOCK_NOT_PROBED);
        const uint32_t starts = s.B.Starts;
        EPIHAP_FIFO f = {};
        f.Rate = 8; f.StrengthPct = 100; f.Count = 4;
        const NTSTATUS status = first == 0 ? s.Effect(1) : first == 1 ? s.Direct(50) : s.Ioctl(IOCTL_EPIHAP_PLAY_FIFO, &f, sizeof(f), nullptr, 0);
        CHECK(status == (blocked ? STATUS_ACCESS_DENIED : STATUS_SUCCESS) && s.B.Starts == starts + (blocked ? 0 : 1));
        CHECK(s.Status().Blocked == (blocked ? EPIHAP_BLOCK_OWNER : 0u));
        s.Run(1000000);
        CHECK(!s.B.MotorOn());
    }
}

static void PowerAndRemoval()
{
    System s;
    s.Load();
    CHECK(s.Direct(2000) == STATUS_SUCCESS);
    s.Sleep();
    CHECK(s.B.Idle());
    const uint32_t accesses = s.B.MmioReads + s.B.MmioWrites;
    s.FireStopTimer();                                      // a callback that was already on its way
    s.FireBackstop();
    CHECK(accesses == s.B.MmioReads + s.B.MmioWrites);
    CHECK(s.Effect(0) == STATUS_DEVICE_NOT_READY && s.Stop() == STATUS_IO_DEVICE_ERROR);
    s.Wake();
    CHECK(s.Status().Blocked == EPIHAP_BLOCK_NOT_PROBED);
    CHECK(s.Effect(2) == STATUS_SUCCESS && s.B.MotorOn());
    s.Sleep(WdfPowerDeviceD3Final);
    s.Release();
    CHECK(s.B.Idle());
    s.FireBackstop();
    // Surprise: released without leaving D0
    System r;
    r.Load();
    CHECK(r.Direct(2000) == STATUS_SUCCESS);
    r.Release();
    CHECK(r.B.Idle());
    // The bus is dead when the system goes to sleep: no hang, no timer left behind.
    System d;
    d.Load();
    CHECK(d.Direct(2000) == STATUS_SUCCESS);
    d.B.HangWrites = true;
    const uint64_t start = d.B.Now;
    d.Sleep(WdfPowerDeviceD3Final);
    CHECK(d.B.Now - start < 100000);
    d.Release();
    // Never used: sleep and removal do not write.
    System n;
    n.B.WritesForbidden = true;
    n.Load();
    n.Sleep();
    n.Wake();
    n.Sleep(WdfPowerDeviceD3Final);
    n.Release();
    CHECK(n.B.MmioReads == 0 && n.B.MmioWrites == 0);
    // Stop on request also ends what an earlier driver left behind.
    System f;
    f.B.Regs[0][0x46] = 0x80;
    f.B.Regs[0][0x4C] = 0x89;
    f.Load();
    CHECK(f.Direct(100) == STATUS_IO_DEVICE_ERROR && f.B.MotorOn() && f.Stop() == STATUS_SUCCESS && f.B.Idle());
}

int main()
{
    LoadAndProbe();
    ClosedGate();
    TimedPlay();
    StopAndReplace();
    Watchdog();
    FirstPlay();
    PowerAndRemoval();
    std::printf("driver_test: %d checks\n", g_checks);
}

// SPDX-License-Identifier: MIT
//
// EpiHaptics.sys: KMDF driver for the vibration motor (PM8350B HV haptics) of the Nothing Phone (1).
//
// Loading the driver touches no hardware: not even the arbiter is mapped before the first request.
//
// HwLock (wait lock) covers Hw and the counters. BusLock (spin lock) covers one SPMI transaction
// and the mapped pages. Order: HwLock, BusLock.
//
// The motor is stopped by StopTimer, at PASSIVE_LEVEL. If that does not happen in time (a stuck
// worker thread, a lost timer), Backstop does it at DISPATCH_LEVEL with BusLock alone. It is armed
// before the motor starts.
#include <ntddk.h>
#include <wdf.h>
#include "../core/haptics_hw.hxx"
#include "../epihaptics_ioctl.h"

using namespace epi::haptics;

static_assert(EPIHAP_PERIPHERALS == kSlots && EPIHAP_FIFO_MAX == kFifoMaxSamples && EPIHAP_EFFECT_COUNT == kEffectCount &&
              EPIHAP_BLOCK_NOT_PROBED == kBlockNotProbed && EPIHAP_BLOCK_MAP == kBlockMap && EPIHAP_BLOCK_VERSION == kBlockVersion &&
              EPIHAP_BLOCK_NO_APID == kBlockNoApid && EPIHAP_BLOCK_OWNER == kBlockOwner && EPIHAP_BLOCK_AMBIGUOUS == kBlockAmbiguous &&
              EPIHAP_BLOCK_READ == kBlockRead && EPIHAP_BLOCK_CFG_ID == kBlockCfgId && EPIHAP_BLOCK_PTN_ID == kBlockPtnId &&
              EPIHAP_BLOCK_BOOST_ID == kBlockBoostId && EPIHAP_BLOCK_BAD_OVERRIDE == kBlockBadOverride &&
              EPIHAP_BLOCK_REVISION == kBlockRevision && EPIHAP_BLOCK_BOOST_FOLLOW == kBlockBoostFollow && EPIHAP_NO_APID == kNoApid &&
              EPIHAP_RATE_8KHZ == kRate8kHz && EPIHAP_RATE_PERIOD_8 == kTDiv8, "interface header");

#ifdef _KERNEL_MODE
inline void* operator new(size_t, void* where) noexcept { return where; }
#else
#include <new>                  // tests/driver_test.cxx
#endif

namespace {

constexpr ULONG kPage = 0x1000;
constexpr ULONG kBackstopMarginMs = kActiveHapticsSocProfile.backstopMarginMs;    // preparation, braking and a late StopTimer
constexpr ULONG kStopRetryMs = kActiveHapticsSocProfile.stopRetryMs;

// ---------------------------------------------------------------------------------------
// Hardware access
// ---------------------------------------------------------------------------------------

// Maps core and cnfg for reading, and single 4 KiB pages: in obsrvr those of our APIDs, in chnls
// those of our two writable APIDs. The interrupt registers are never mapped.
class KernelIo {
public:
    WDFSPINLOCK BusLock = nullptr;

    bool MapArbiter()
    {
        if (!core_) core_ = MapPages(kCorePhys, kCoreBytes, PAGE_READONLY);
        if (!cnfg_) cnfg_ = MapPages(kCnfgPhys, kPage, PAGE_READONLY);
        return core_ && cnfg_;
    }
    bool MapObserver(uint32_t slot, uint32_t apid) { return MapWindow(&observer_[slot], kObsrvrPhys + ObserverOffset(apid)); }
    bool MapChannel(uint32_t slot, uint32_t apid) { return MapWindow(&channel_[slot], kChnlsPhys + ChannelOffset(apid)); }
    void Unmap()
    {
        if (core_) MmUnmapIoSpace(core_, kCoreBytes);
        if (cnfg_) MmUnmapIoSpace(cnfg_, kPage);
        core_ = cnfg_ = nullptr;
        for (ULONG slot = 0; slot < kSlots; ++slot) {
            (void)Replace(&observer_[slot], {});
            (void)Replace(&channel_[slot], {});
        }
    }

    uint32_t Core32(uint32_t offset) { return Read(core_, offset, kCoreSize); }
    uint32_t Cnfg32(uint32_t offset) { return Read(cnfg_, offset, kPage); }
    uint32_t Obs32(uint32_t slot, uint32_t reg) { return Read(observer_[slot].Registers(), reg, kChannelBytes); }
    uint32_t Chan32(uint32_t slot, uint32_t reg) { return Read(channel_[slot].Registers(), reg, kChannelBytes); }
    void ObsWrite32(uint32_t slot, uint32_t reg, uint32_t value) { Write(observer_[slot].Registers(), reg, value); }
    void ChanWrite32(uint32_t slot, uint32_t reg, uint32_t value) { Write(channel_[slot].Registers(), reg, value); }

    void Lock() { WdfSpinLockAcquire(BusLock); }
    void Unlock() { WdfSpinLockRelease(BusLock); }
    void StallUs(uint32_t us) { KeStallExecutionProcessor(us); }
    // Below 1 ms without giving up the processor: a wait would take up to a clock tick of 15.6 ms.
    void SleepUs(uint32_t us)
    {
        if (us < 1000) {
            for (; us > 50; us -= 50) KeStallExecutionProcessor(50);
            KeStallExecutionProcessor(us);
            return;
        }
        LARGE_INTEGER due;
        due.QuadPart = -static_cast<LONGLONG>(us) * 10;
        (void)KeDelayExecutionThread(KernelMode, FALSE, &due);
    }
    uint64_t NowUs()
    {
        LARGE_INTEGER frequency;
        const ULONGLONG now = static_cast<ULONGLONG>(KeQueryPerformanceCounter(&frequency).QuadPart);
        const ULONGLONG hz = static_cast<ULONGLONG>(frequency.QuadPart);
        return now / hz * 1000000 + now % hz * 1000000 / hz;
    }
    static uint32_t Exchange(volatile uint32_t* target, uint32_t value)
    {
        return static_cast<uint32_t>(InterlockedExchange(reinterpret_cast<volatile LONG*>(target), static_cast<LONG>(value)));
    }

private:
    static constexpr ULONG kCoreBytes = 2 * kPage;
    static constexpr ULONG kChannelBytes = 0x20;

    struct Window {
        UCHAR* Page = nullptr;
        ULONGLONG Physical = 0;             // of the registers, not of the page
        UCHAR* Registers() const { return Page ? Page + Physical % kPage : nullptr; }
    };

    static UCHAR* MapPages(ULONGLONG physical, ULONG bytes, ULONG protection)
    {
        PHYSICAL_ADDRESS address;
        address.QuadPart = static_cast<LONGLONG>(physical);
        return static_cast<UCHAR*>(MmMapIoSpaceEx(address, bytes, protection | PAGE_NOCACHE));
    }
    bool MapWindow(Window* window, ULONGLONG physical)
    {
        if (window->Page && window->Physical == physical) return true;
        Window next;
        next.Page = MapPages(physical - physical % kPage, kPage, PAGE_READWRITE);
        next.Physical = physical;
        return Replace(window, next);
    }
    // The backstop may look at the window at any time.
    bool Replace(Window* window, Window next)
    {
        Lock();
        const Window old = *window;
        *window = next;
        Unlock();
        if (old.Page) MmUnmapIoSpace(old.Page, kPage);
        return next.Page != nullptr;
    }
    static uint32_t Read(UCHAR* base, uint32_t offset, uint32_t size)
    {
        return base && offset < size ? READ_REGISTER_ULONG(reinterpret_cast<volatile ULONG*>(base + offset)) : 0xFFFFFFFF;
    }
    static void Write(UCHAR* base, uint32_t offset, uint32_t value)
    {
        if (base && offset < kChannelBytes) WRITE_REGISTER_ULONG(reinterpret_cast<volatile ULONG*>(base + offset), value);
    }

    UCHAR* core_ = nullptr;
    UCHAR* cnfg_ = nullptr;
    Window observer_[kSlots];
    Window channel_[kSlots];
};

struct DeviceContext {
    KernelIo Io;
    HapticsHw<KernelIo> Hw{Io};
    Plan Next;                          // too large for the stack; under HwLock
    WDFWAITLOCK HwLock = nullptr;
    WDFTIMER StopTimer = nullptr;
    WDFTIMER Backstop = nullptr;
    ULONGLONG DeadlineUs = 0;           // when StopTimer has something to do; under HwLock
    ULONG TimedStops = 0;
    ULONG RequestedStops = 0;
    volatile LONG WatchdogStops = 0;
};
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DeviceContext, GetContext)

// ---------------------------------------------------------------------------------------
// HKLM\SYSTEM\CurrentControlSet\Services\EpiHaptics\Parameters: PatternId and BoostId, only for
// hardware that differs. Missing or 0, as version 1.0.0.1 left them: the IDs of the phone.
// ---------------------------------------------------------------------------------------
void ApplyOverride(ULONG value, uint16_t* id)
{
    if (value != 0) *id = value <= 0xFFFF ? static_cast<uint16_t>(value) : static_cast<uint16_t>(0);
}

ExpectedIds ReadExpectedIds()
{
    ExpectedIds ids;
    WDFKEY key;
    if (!NT_SUCCESS(WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &key))) return ids;
    DECLARE_CONST_UNICODE_STRING(patternName, L"PatternId");
    DECLARE_CONST_UNICODE_STRING(boostName, L"BoostId");
    ULONG value = 0;
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &patternName, &value))) ApplyOverride(value, &ids.Pattern);
    value = 0;
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &boostName, &value))) ApplyOverride(value, &ids.Boost);
    WdfRegistryClose(key);
    return ids;
}

// ---------------------------------------------------------------------------------------
// Requests. HwLock is held.
// ---------------------------------------------------------------------------------------
void FillStatus(DeviceContext* context, const ExpectedIds& expected, EPIHAP_STATUS* status)
{
    const auto& hw = context->Hw;
    RtlZeroMemory(status, sizeof(*status));
    status->Version = EPIHAP_VERSION;
    if (hw.Powered()) status->Flags |= EPIHAP_FLAG_POWERED;
    if (hw.Armed()) status->Flags |= EPIHAP_FLAG_PLAYING;
    status->Blocked = hw.Blocked();
    status->ArbiterVersion = hw.Version();
    const ULONG ids[kSlots] = {kCfgId, expected.Pattern, expected.Boost};
    for (ULONG slot = 0; slot < kSlots; ++slot) {
        EPIHAP_PERIPHERAL& p = status->Peripherals[slot];
        p.Ppid = kPpid[slot];
        p.Apid = hw.Found(slot).Apid;
        p.Owner = hw.Found(slot).Owner;
        p.MapEntries = hw.Found(slot).MapEntries;
        p.OwnedEntries = hw.Found(slot).OwnedEntries;
        p.Id = hw.Id(slot);
        p.ExpectedId = ids[slot];
        p.Revision = hw.Revision(slot);
    }
    status->LastError = static_cast<ULONG>(hw.LastError());
    status->LastLimit = static_cast<ULONG>(hw.LastPlanError());
    status->LastBusError = static_cast<ULONG>(hw.LastBusError());
    status->LastBusRegister = hw.LastBusRegister();
    status->LastFault = hw.LastFault();
    status->RetryMs = hw.RetryMs();
    status->Plays = hw.Plays();
    status->TimedStops = context->TimedStops;
    status->RequestedStops = context->RequestedStops;
    status->WatchdogStops = static_cast<ULONG>(context->WatchdogStops);
    status->BusReads = hw.BusCounters().Reads;
    status->BusWrites = hw.BusCounters().Writes;
    status->BusErrors = hw.BusCounters().Errors;
}

void ArmStopTimer(DeviceContext* context, ULONGLONG deadlineUs)
{
    const ULONGLONG now = context->Io.NowUs();
    context->DeadlineUs = deadlineUs;
    (void)WdfTimerStart(context->StopTimer, deadlineUs > now ? -static_cast<LONGLONG>(deadlineUs - now) * 10 : -1);
}

// Not while its callback may still be running: that would stop the next play.
void ArmBackstop(DeviceContext* context, ULONG ms)
{
    (void)WdfTimerStop(context->Backstop, TRUE);        // it never takes HwLock
    (void)WdfTimerStart(context->Backstop, WDF_REL_TIMEOUT_IN_MS(ms));
}

// If the motor could not be stopped, StopTimer keeps trying and the backstop stays armed.
void AfterStop(DeviceContext* context)
{
    if (context->Hw.Armed()) {
        ArmStopTimer(context, context->Io.NowUs() + kStopRetryMs * 1000);
        ArmBackstop(context, kBackstopMarginMs);
        return;
    }
    (void)WdfTimerStop(context->StopTimer, FALSE);      // a callback that is already waiting finds nothing to do
    (void)WdfTimerStop(context->Backstop, TRUE);
}

NTSTATUS Play(DeviceContext* context)
{
    const Plan& plan = context->Next;
    // A refused request does not disturb what is playing.
    HwError error = context->Hw.Check(plan);
    if (error == HwError::None) {
        ArmBackstop(context, plan.DriveUs / 1000 + kBackstopMarginMs);
        error = context->Hw.Play(plan, ReadExpectedIds());
        if (error == HwError::None) ArmStopTimer(context, context->Hw.StartUs() + plan.DriveUs);
        else AfterStop(context);
    }
    switch (error) {
    case HwError::None: return STATUS_SUCCESS;
    case HwError::Limit:
    case HwError::FifoTooLong: return STATUS_INVALID_PARAMETER;
    case HwError::Cooldown: return STATUS_DEVICE_BUSY;
    case HwError::Gate: return STATUS_ACCESS_DENIED;
    case HwError::NotPowered: return STATUS_DEVICE_NOT_READY;
    default: return STATUS_IO_DEVICE_ERROR;
    }
}

// Copies the input: the output of the request shares its buffer.
template <class T>
NTSTATUS GetInput(WDFREQUEST request, T* value)
{
    void* input = nullptr;
    const NTSTATUS status = WdfRequestRetrieveInputBuffer(request, sizeof(T), &input, nullptr);
    if (NT_SUCCESS(status)) *value = *static_cast<const T*>(input);
    return status;
}

NTSTATUS PlayRequest(DeviceContext* context, WDFREQUEST request, ULONG code)
{
    PlanError error = PlanError::None;
    NTSTATUS status;
    if (code == IOCTL_EPIHAP_PLAY_DIRECT) {
        EPIHAP_DIRECT in;
        status = GetInput(request, &in);
        if (NT_SUCCESS(status)) error = MakeDirect(in.DurationMs, in.StrengthPct, &context->Next);
    } else if (code == IOCTL_EPIHAP_PLAY_EFFECT) {
        EPIHAP_EFFECT in;
        status = GetInput(request, &in);
        if (NT_SUCCESS(status)) error = MakeEffect(in.Effect, in.StrengthPct, in.VmaxMv, &context->Next);
    } else {
        void* input = nullptr;
        status = WdfRequestRetrieveInputBuffer(request, sizeof(EPIHAP_FIFO), &input, nullptr);
        if (NT_SUCCESS(status)) {
            const EPIHAP_FIFO* in = static_cast<const EPIHAP_FIFO*>(input);
            error = MakeFifo(in->Samples, in->Count, in->Rate, in->VmaxMv, in->StrengthPct, &context->Next);
        }
    }
    if (!NT_SUCCESS(status)) return status;
    return error == PlanError::None ? Play(context) : STATUS_INVALID_PARAMETER;
}

EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL EvtDeviceControl;
void EvtDeviceControl(WDFQUEUE Queue, WDFREQUEST Request, size_t, size_t, ULONG IoControlCode)
{
    DeviceContext* context = GetContext(WdfIoQueueGetDevice(Queue));
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR written = 0;
    void* output = nullptr;
    WdfWaitLockAcquire(context->HwLock, nullptr);
    switch (IoControlCode) {
    case IOCTL_EPIHAP_PROBE: {
        status = WdfRequestRetrieveOutputBuffer(Request, sizeof(EPIHAP_PROBE_RESULT), &output, nullptr);
        if (!NT_SUCCESS(status)) break;
        EPIHAP_PROBE_RESULT* result = static_cast<EPIHAP_PROBE_RESULT*>(output);
        // Valid and Registers of the result are laid out like RegisterDump.
        static_assert(sizeof(RegisterDump) == sizeof(result->Valid) + sizeof(result->Registers) &&
                      offsetof(RegisterDump, Data) == sizeof(result->Valid), "dump");
        const ExpectedIds expected = ReadExpectedIds();
        (void)context->Hw.Probe(expected, reinterpret_cast<RegisterDump*>(result->Valid));
        FillStatus(context, expected, &result->Status);
        written = sizeof(EPIHAP_PROBE_RESULT);
        break;
    }
    case IOCTL_EPIHAP_STATUS:
        status = WdfRequestRetrieveOutputBuffer(Request, sizeof(EPIHAP_STATUS), &output, nullptr);
        if (!NT_SUCCESS(status)) break;
        FillStatus(context, ReadExpectedIds(), static_cast<EPIHAP_STATUS*>(output));
        written = sizeof(EPIHAP_STATUS);
        break;
    case IOCTL_EPIHAP_STOP: {
        const bool stopped = context->Hw.StopAlways(ReadExpectedIds());
        AfterStop(context);
        if (stopped) ++context->RequestedStops;
        status = stopped                                       ? STATUS_SUCCESS
                 : context->Hw.LastError() == HwError::Gate ? STATUS_ACCESS_DENIED
                                                            : STATUS_IO_DEVICE_ERROR;
        break;
    }
    case IOCTL_EPIHAP_PLAY_DIRECT:
    case IOCTL_EPIHAP_PLAY_EFFECT:
    case IOCTL_EPIHAP_PLAY_FIFO:
        status = PlayRequest(context, Request, IoControlCode);
        break;
    default:
        break;
    }
    WdfWaitLockRelease(context->HwLock);
    WdfRequestCompleteWithInformation(Request, status, written);
}

// ---------------------------------------------------------------------------------------
// Watchdog
// ---------------------------------------------------------------------------------------
EVT_WDF_TIMER EvtStopTimer;
void EvtStopTimer(WDFTIMER Timer)
{
    DeviceContext* context = GetContext(WdfTimerGetParentObject(Timer));
    WdfWaitLockAcquire(context->HwLock, nullptr);
    if (context->Hw.Armed()) {
        // A newer request may have moved the deadline while this callback waited for the lock.
        const ULONGLONG now = context->Io.NowUs();
        if (now < context->DeadlineUs) {
            ArmStopTimer(context, context->DeadlineUs);
        } else {
            if (context->Hw.Finish()) ++context->TimedStops;
            AfterStop(context);
        }
    }
    WdfWaitLockRelease(context->HwLock);
}

// DISPATCH_LEVEL. StopTimer still has to read back that the motor is off; if it fails, it arms this again.
EVT_WDF_TIMER EvtBackstop;
void EvtBackstop(WDFTIMER Timer)
{
    DeviceContext* context = GetContext(WdfTimerGetParentObject(Timer));
    context->Hw.Kill();
    InterlockedIncrement(&context->WatchdogStops);
}

// ---------------------------------------------------------------------------------------
// PnP and power
// ---------------------------------------------------------------------------------------
// The framework has stopped the queue. After this neither timer runs or is pending.
void StopEverything(DeviceContext* context)
{
    WdfWaitLockAcquire(context->HwLock, nullptr);
    if (!context->Hw.Stop()) context->Hw.Kill();
    context->Hw.PowerDown();                            // now StopTimer finds nothing to do
    WdfWaitLockRelease(context->HwLock);
    (void)WdfTimerStop(context->StopTimer, TRUE);       // its callback needs HwLock
    (void)WdfTimerStop(context->Backstop, TRUE);
}

EVT_WDF_DEVICE_D0_ENTRY EvtD0Entry;
NTSTATUS EvtD0Entry(WDFDEVICE Device, WDF_POWER_DEVICE_STATE)
{
    DeviceContext* context = GetContext(Device);
    WdfWaitLockAcquire(context->HwLock, nullptr);
    context->Hw.PowerUp();
    WdfWaitLockRelease(context->HwLock);
    return STATUS_SUCCESS;
}

// Sleep, shutdown, disable, removal.
EVT_WDF_DEVICE_D0_EXIT EvtD0Exit;
NTSTATUS EvtD0Exit(WDFDEVICE Device, WDF_POWER_DEVICE_STATE)
{
    StopEverything(GetContext(Device));
    return STATUS_SUCCESS;
}

EVT_WDF_DEVICE_RELEASE_HARDWARE EvtReleaseHardware;
NTSTATUS EvtReleaseHardware(WDFDEVICE Device, WDFCMRESLIST)
{
    DeviceContext* context = GetContext(Device);
    StopEverything(context);                            // again, in case D0 was never left properly
    context->Io.Unmap();
    return STATUS_SUCCESS;
}

EVT_WDF_DRIVER_DEVICE_ADD EvtDeviceAdd;
NTSTATUS EvtDeviceAdd(WDFDRIVER, PWDFDEVICE_INIT DeviceInit)
{
    // The fixed name also keeps a second device node from driving the same motor.
    DECLARE_CONST_UNICODE_STRING(name, EPIHAPTICS_DEVICE_NAME);
    DECLARE_CONST_UNICODE_STRING(link, EPIHAPTICS_LINK_NAME);
    // SYSTEM and administrators: all; the user at the device: read and write. Every limit is in here,
    // so no program can do more than play, stop and look.
    DECLARE_CONST_UNICODE_STRING(sddl, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;IU)");
    NTSTATUS status = WdfDeviceInitAssignName(DeviceInit, &name);
    if (NT_SUCCESS(status)) status = WdfDeviceInitAssignSDDLString(DeviceInit, &sddl);
    if (!NT_SUCCESS(status)) return status;
    WdfDeviceInitSetCharacteristics(DeviceInit, FILE_DEVICE_SECURE_OPEN, TRUE);

    WDF_PNPPOWER_EVENT_CALLBACKS power;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&power);
    power.EvtDeviceReleaseHardware = EvtReleaseHardware;
    power.EvtDeviceD0Entry = EvtD0Entry;
    power.EvtDeviceD0Exit = EvtD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &power);

    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, DeviceContext);
    WDFDEVICE device;
    status = WdfDeviceCreate(&DeviceInit, &attributes, &device);
    if (!NT_SUCCESS(status)) return status;
    DeviceContext* context = GetContext(device);
    new (context) DeviceContext();

    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.ParentObject = device;
    status = WdfWaitLockCreate(&attributes, &context->HwLock);
    if (NT_SUCCESS(status)) status = WdfSpinLockCreate(&attributes, &context->Io.BusLock);
    if (!NT_SUCCESS(status)) return status;

    WDF_TIMER_CONFIG timer;
    WDF_TIMER_CONFIG_INIT(&timer, EvtBackstop);
    timer.AutomaticSerialization = FALSE;
    status = WdfTimerCreate(&timer, &attributes, &context->Backstop);
    if (!NT_SUCCESS(status)) return status;
    WDF_TIMER_CONFIG_INIT(&timer, EvtStopTimer);
    timer.AutomaticSerialization = FALSE;
    timer.UseHighResolutionTimer = TRUE;                // a click is shorter than the usual 15.6 ms
    attributes.ExecutionLevel = WdfExecutionLevelPassive;
    status = WdfTimerCreate(&timer, &attributes, &context->StopTimer);
    if (!NT_SUCCESS(status)) return status;

    WDF_IO_QUEUE_CONFIG queue;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queue, WdfIoQueueDispatchSequential);
    queue.EvtIoDeviceControl = EvtDeviceControl;
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.ExecutionLevel = WdfExecutionLevelPassive;
    status = WdfIoQueueCreate(device, &queue, &attributes, WDF_NO_HANDLE);
    if (NT_SUCCESS(status)) status = WdfDeviceCreateSymbolicLink(device, &link);
    return status;
}

} // namespace

extern "C" DRIVER_INITIALIZE DriverEntry;
extern "C" NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, EvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
}

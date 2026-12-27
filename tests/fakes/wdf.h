// SPDX-License-Identifier: MIT
//
// The part of KMDF that driver.cxx uses, for one driver with one device. See ntddk.h.
#pragma once
#include "ntddk.h"

using WDFOBJECT = void*;
using WDFDRIVER = struct FakeDriver*;
using WDFDEVICE = struct FakeDevice*;
using WDFWAITLOCK = struct FakeWaitLock*;
using WDFSPINLOCK = struct FakeSpinLock*;
using WDFTIMER = struct FakeTimer*;
using WDFQUEUE = struct FakeQueue*;
using WDFREQUEST = struct FakeRequest*;
using WDFKEY = struct FakeKey*;
using WDFCMRESLIST = void*;
using PWDFDEVICE_INIT = struct FakeInit*;
enum WDF_POWER_DEVICE_STATE { WdfPowerDeviceD0 = 1, WdfPowerDeviceD3 = 4, WdfPowerDeviceD3Final = 5 };
enum WDF_EXECUTION_LEVEL { WdfExecutionLevelInheritFromParent, WdfExecutionLevelPassive };
enum { WdfIoQueueDispatchSequential = 1 };

using EVT_WDF_TIMER = void(WDFTIMER);
using EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL = void(WDFQUEUE, WDFREQUEST, size_t, size_t, ULONG);
using EVT_WDF_DEVICE_RELEASE_HARDWARE = NTSTATUS(WDFDEVICE, WDFCMRESLIST);
using EVT_WDF_DEVICE_D0_ENTRY = NTSTATUS(WDFDEVICE, WDF_POWER_DEVICE_STATE);
using EVT_WDF_DEVICE_D0_EXIT = NTSTATUS(WDFDEVICE, WDF_POWER_DEVICE_STATE);
using EVT_WDF_DRIVER_DEVICE_ADD = NTSTATUS(WDFDRIVER, PWDFDEVICE_INIT);

struct WDF_OBJECT_ATTRIBUTES { WDF_EXECUTION_LEVEL ExecutionLevel; void* ParentObject; size_t ContextSize; };
struct WDF_PNPPOWER_EVENT_CALLBACKS {
    EVT_WDF_DEVICE_RELEASE_HARDWARE* EvtDeviceReleaseHardware;
    EVT_WDF_DEVICE_D0_ENTRY* EvtDeviceD0Entry;
    EVT_WDF_DEVICE_D0_EXIT* EvtDeviceD0Exit;
};
struct WDF_TIMER_CONFIG { EVT_WDF_TIMER* Run; BOOLEAN AutomaticSerialization, UseHighResolutionTimer; };
struct WDF_IO_QUEUE_CONFIG { int Dispatch; EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL* EvtIoDeviceControl; };
struct WDF_DRIVER_CONFIG { EVT_WDF_DRIVER_DEVICE_ADD* Add; };

struct FakeInit { std::wstring Name, Sddl; bool Secure = false; WDF_PNPPOWER_EVENT_CALLBACKS Power = {}; };
struct FakeTimer { EVT_WDF_TIMER* Run = nullptr; bool Passive = false, Armed = false; ULONGLONG Due = 0; int Starts = 0; };
struct FakeWaitLock { bool Held = false; };
struct FakeSpinLock { bool Held = false; int OldIrql = 0; };
struct FakeQueue { EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL* Io; };
struct FakeRequest { void* In; size_t InSize; void* Out; size_t OutSize; NTSTATUS Status; ULONG_PTR Written; int Completed; };
struct FakeDevice {
    FakeInit Init;
    ULONGLONG Context[1024] = {};
    FakeWaitLock Wait;
    FakeSpinLock Spin;
    FakeTimer Timers[2];                            // in the order of their creation: backstop, stop
    int TimerCount = 0;
    FakeQueue Queue = {};
    std::wstring Link;
};
inline FakeDevice* g_device;
inline EVT_WDF_DRIVER_DEVICE_ADD* g_add;

#define WDF_NO_OBJECT_ATTRIBUTES nullptr
#define WDF_NO_HANDLE nullptr
#define WDF_REL_TIMEOUT_IN_MS(ms) (-(static_cast<LONGLONG>(ms)) * 10000)
#define WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(type, getter)                          \
    inline type* getter(void* object)                                             \
    {                                                                             \
        CHECK(object == g_device);                                                \
        static_assert(sizeof(type) <= sizeof(FakeDevice::Context), "context");    \
        return reinterpret_cast<type*>(g_device->Context);                        \
    }
#define WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(a, type) (WDF_OBJECT_ATTRIBUTES_INIT(a), (a)->ContextSize = sizeof(type))
inline void WDF_OBJECT_ATTRIBUTES_INIT(WDF_OBJECT_ATTRIBUTES* a) { *a = {}; }
inline void WDF_PNPPOWER_EVENT_CALLBACKS_INIT(WDF_PNPPOWER_EVENT_CALLBACKS* c) { *c = {}; }
inline void WDF_TIMER_CONFIG_INIT(WDF_TIMER_CONFIG* c, EVT_WDF_TIMER* f) { *c = {f, TRUE, FALSE}; }
inline void WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(WDF_IO_QUEUE_CONFIG* c, int dispatch) { *c = {dispatch, nullptr}; }
inline void WDF_DRIVER_CONFIG_INIT(WDF_DRIVER_CONFIG* c, EVT_WDF_DRIVER_DEVICE_ADD* f) { *c = {f}; }

inline NTSTATUS WdfDriverCreate(PDRIVER_OBJECT, PUNICODE_STRING, void*, WDF_DRIVER_CONFIG* c, void*) { g_add = c->Add; return STATUS_SUCCESS; }
inline WDFDRIVER WdfGetDriver() { return nullptr; }
inline NTSTATUS WdfDriverOpenParametersRegistryKey(WDFDRIVER, ULONG, void*, WDFKEY* key)
{
    PASSIVE();
    ++g_k->OpenKeys;
    *key = nullptr;
    return STATUS_SUCCESS;
}
inline NTSTATUS WdfRegistryQueryULong(WDFKEY, const UNICODE_STRING* name, ULONG* value)
{
    const auto it = g_k->Parameters.find(name->Buffer);
    if (it == g_k->Parameters.end()) return STATUS_OBJECT_NAME_NOT_FOUND;
    *value = it->second;
    return STATUS_SUCCESS;
}
inline void WdfRegistryClose(WDFKEY) { --g_k->OpenKeys; }

inline NTSTATUS WdfDeviceInitAssignName(PWDFDEVICE_INIT i, const UNICODE_STRING* n) { i->Name = n->Buffer; return STATUS_SUCCESS; }
inline NTSTATUS WdfDeviceInitAssignSDDLString(PWDFDEVICE_INIT i, const UNICODE_STRING* n) { i->Sddl = n->Buffer; return STATUS_SUCCESS; }
#ifndef FILE_DEVICE_SECURE_OPEN
#define FILE_DEVICE_SECURE_OPEN 0x100
#endif
inline void WdfDeviceInitSetCharacteristics(PWDFDEVICE_INIT i, ULONG c, BOOLEAN) { i->Secure = c == FILE_DEVICE_SECURE_OPEN; }
inline void WdfDeviceInitSetPnpPowerEventCallbacks(PWDFDEVICE_INIT i, WDF_PNPPOWER_EVENT_CALLBACKS* c) { i->Power = *c; }
inline NTSTATUS WdfDeviceCreate(PWDFDEVICE_INIT* init, WDF_OBJECT_ATTRIBUTES* a, WDFDEVICE* device)
{
    CHECK(a->ContextSize != 0);
    g_device->Init = **init;
    *init = nullptr;
    *device = g_device;
    return STATUS_SUCCESS;
}
inline NTSTATUS WdfDeviceCreateSymbolicLink(WDFDEVICE d, const UNICODE_STRING* n) { d->Link = n->Buffer; return STATUS_SUCCESS; }

inline NTSTATUS WdfWaitLockCreate(WDF_OBJECT_ATTRIBUTES* a, WDFWAITLOCK* l) { CHECK(a->ParentObject == g_device); *l = &g_device->Wait; return STATUS_SUCCESS; }
inline NTSTATUS WdfWaitLockAcquire(WDFWAITLOCK l, LONGLONG*)
{
    PASSIVE();
    CHECK(l && !l->Held);
    l->Held = true;
    ++g_k->WaitLocks;
    return STATUS_SUCCESS;
}
inline void WdfWaitLockRelease(WDFWAITLOCK l) { PASSIVE(); CHECK(l->Held); l->Held = false; --g_k->WaitLocks; }
inline NTSTATUS WdfSpinLockCreate(WDF_OBJECT_ATTRIBUTES* a, WDFSPINLOCK* l) { CHECK(a->ParentObject == g_device); *l = &g_device->Spin; return STATUS_SUCCESS; }
inline void WdfSpinLockAcquire(WDFSPINLOCK l)
{
    CHECK(l && !l->Held);
    l->Held = true;
    l->OldIrql = g_k->Irql;
    g_k->Irql = 2;
    ++g_k->SpinLocks;
}
inline void WdfSpinLockRelease(WDFSPINLOCK l)
{
    CHECK(l->Held);
    l->Held = false;
    g_k->Irql = l->OldIrql;
    --g_k->SpinLocks;
    if (g_k->AfterSpinLock) g_k->AfterSpinLock();
}

inline NTSTATUS WdfTimerCreate(WDF_TIMER_CONFIG* c, WDF_OBJECT_ATTRIBUTES* a, WDFTIMER* t)
{
    CHECK(a->ParentObject == g_device && !c->AutomaticSerialization && g_device->TimerCount < 2);
    *t = &g_device->Timers[g_device->TimerCount++];
    (*t)->Run = c->Run;
    (*t)->Passive = a->ExecutionLevel == WdfExecutionLevelPassive;
    return STATUS_SUCCESS;
}
inline BOOLEAN WdfTimerStart(WDFTIMER t, LONGLONG due)
{
    CHECK(due < 0);
    t->Armed = true;
    t->Due = g_k->Hw.Now + static_cast<ULONGLONG>(-due) / 10;
    ++t->Starts;
    return FALSE;
}
inline BOOLEAN WdfTimerStop(WDFTIMER t, BOOLEAN wait)
{
    if (wait) PASSIVE();
    // Waiting for a callback that needs the lock which the caller holds would never end.
    if (wait && t->Passive) CHECK(g_k->WaitLocks == 0);
    const BOOLEAN armed = t->Armed;
    t->Armed = false;
    return armed;
}
inline WDFOBJECT WdfTimerGetParentObject(WDFTIMER) { return g_device; }

inline NTSTATUS WdfIoQueueCreate(WDFDEVICE d, WDF_IO_QUEUE_CONFIG* c, WDF_OBJECT_ATTRIBUTES* a, void*)
{
    CHECK(c->Dispatch == WdfIoQueueDispatchSequential && a->ExecutionLevel == WdfExecutionLevelPassive);
    d->Queue = {c->EvtIoDeviceControl};
    return STATUS_SUCCESS;
}
inline WDFDEVICE WdfIoQueueGetDevice(WDFQUEUE) { return g_device; }
inline NTSTATUS WdfRequestRetrieveInputBuffer(WDFREQUEST r, size_t min, void** p, size_t*)
{
    if (r->InSize < min) return STATUS_BUFFER_TOO_SMALL;
    *p = r->In;
    return STATUS_SUCCESS;
}
inline NTSTATUS WdfRequestRetrieveOutputBuffer(WDFREQUEST r, size_t min, void** p, size_t*)
{
    if (r->OutSize < min) return STATUS_BUFFER_TOO_SMALL;
    *p = r->Out;
    return STATUS_SUCCESS;
}
inline void WdfRequestCompleteWithInformation(WDFREQUEST r, NTSTATUS s, ULONG_PTR written)
{
    CHECK(g_k->WaitLocks == 0 && g_k->SpinLocks == 0);
    r->Status = s;
    r->Written = written;
    ++r->Completed;
}

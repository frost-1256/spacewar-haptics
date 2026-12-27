// SPDX-License-Identifier: MIT
//
// \\.\EpiHaptics as an IDevice. Used by the player thread; the window thread only calls
// OnQueryRemove(), so that an open program does not keep the driver from being updated.
#pragma once
#include <windows.h>
#include <dbt.h>
#include <mutex>
#include "player.hxx"

namespace epi {
namespace studio {

class DriverDevice final : public IDevice {
public:
    ~DriverDevice() override { Close(); }
    void SetWindow(HWND window) { window_ = window; }

    bool Open() override
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (handle_ != INVALID_HANDLE_VALUE) return true;
        if (GetTickCount64() < pausedUntil_) return false;
        handle_ = CreateFileW(EPIHAPTICS_USER_PATH, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        openError_ = handle_ == INVALID_HANDLE_VALUE ? GetLastError() : 0;
        if (handle_ == INVALID_HANDLE_VALUE) return false;
        DEV_BROADCAST_HANDLE filter = {};
        filter.dbch_size = sizeof(filter);
        filter.dbch_devicetype = DBT_DEVTYP_HANDLE;
        filter.dbch_handle = handle_;
        notify_ = RegisterDeviceNotificationW(window_, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
        return true;
    }
    void Close() override
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        CloseLocked();
    }
    // The device is about to be removed or updated: let go, and stay away for a moment.
    void OnQueryRemove()
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        CloseLocked();
        pausedUntil_ = GetTickCount64() + 5000;
    }
    // Driver 1.0.0.2 and earlier only let administrators in.
    bool Refused()
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return openError_ == ERROR_ACCESS_DENIED;
    }

    DevResult Status(DevStatus* out) override
    {
        EPIHAP_STATUS s = {};
        const DevResult result = Request(IOCTL_EPIHAP_STATUS, nullptr, 0, &s, sizeof(s));
        if (result != DevResult::Ok) return result;
        out->Playing = (s.Flags & EPIHAP_FLAG_PLAYING) != 0;
        out->Blocked = s.Blocked;
        out->Plays = s.Plays;
        out->Fault = s.LastFault;
        out->LastError = s.LastError;
        out->BusErrors = s.BusErrors;
        out->WatchdogStops = s.WatchdogStops;
        return result;
    }
    DevResult Send(const Hit& hit) override
    {
        const ULONG strength = static_cast<ULONG>(hit.Strength);
        if (hit.What == Hit::Kind::Stop) return Request(IOCTL_EPIHAP_STOP, nullptr, 0, nullptr, 0);
        if (hit.What == Hit::Kind::Buzz) {
            const EPIHAP_DIRECT in = {hit.Ms, strength};
            return Request(IOCTL_EPIHAP_PLAY_DIRECT, &in, sizeof(in), nullptr, 0);
        }
        const EPIHAP_EFFECT in = {hit.Effect, strength, 0};
        return Request(IOCTL_EPIHAP_PLAY_EFFECT, &in, sizeof(in), nullptr, 0);
    }

private:
    DevResult Request(DWORD code, const void* in, DWORD inSize, void* out, DWORD outSize)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (handle_ == INVALID_HANDLE_VALUE) return DevResult::Gone;
        DWORD written = 0;
        if (DeviceIoControl(handle_, code, const_cast<void*>(in), inSize, out, outSize, &written, nullptr)) return written == outSize ? DevResult::Ok : DevResult::Failed;
        switch (GetLastError()) {
        case ERROR_BUSY: return DevResult::Busy;
        case ERROR_ACCESS_DENIED: return DevResult::Denied;
        case ERROR_IO_DEVICE:
        case ERROR_NOT_READY:
        case ERROR_INVALID_PARAMETER: return DevResult::Failed;
        default: return DevResult::Gone;
        }
    }
    void CloseLocked()
    {
        if (notify_) UnregisterDeviceNotification(notify_);
        if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
        notify_ = nullptr;
        handle_ = INVALID_HANDLE_VALUE;
    }

    std::mutex mutex_;
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    HDEVNOTIFY notify_ = nullptr;
    HWND window_ = nullptr;
    ULONGLONG pausedUntil_ = 0;
    DWORD openError_ = 0;
};

} // namespace studio
} // namespace epi
